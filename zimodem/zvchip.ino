/*
   Veranda: AT+VCHIP, chip music made ready for the Commander X16 by the
   modem (VCHIP.md describes the command; src/vchip the conversion).

     AT+VCHIP?                      VCHIP 1.0 VGM VGZ ZSM ZIP YM2151
                                    SN76489, then OK
     AT+VCHIP"?:0"                  CONNECT <id>: a connection whose data
                                    is that line (CR LF), then NO CARRIER
     AT+VCHIP"rate,loops,track:len" CONNECT <id> (current): its first len
                                    bytes written (ATT) are the song's URL
                                    (http or https); then the modem
                                    fetches it (a ZIP's track by Range),
                                    and the connection's data is the
                                    reply (src/vchip/vchip.h), made as the
                                    X16 reads it, then NO CARRIER. ATH<id>
                                    stops it. ERROR: the numbers are
                                    wrong, no Wi-Fi, or another song is
                                    being sent.

   The work runs in a FreeRTOS task of its own, so the modem goes on
   answering (an XON gets "[ id 0 0 ]" until the reply comes); the reply
   goes through a 4 KB ring, and the task waits while the ring is full:
   the stream is made only as fast as the X16 reads it.

   Copyright 2026 Marcin Spoczynski; licensed under the Apache License,
   Version 2.0 (as Zimodem). The conversion (src/vchip) is MIT.
*/
#if INCLUDE_VCHIP

#define VCHIP_RING 4096
#define VCHIP_STACK 16384   // (1.1: 14336, and 2 KB for the certificate check)
#define VCHIP_IDLE_MS 20000     // a server sending nothing this long: VC_E_TIMEOUT
#define VCHIP_CACHE_MINFILE 32768  // a file's room less than this with the ZIP cache held: the cache let go

static volatile bool vchipBusy = false;

class VchipJob
{
  public:
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    int refs = 2;               // the client and the task
    volatile int cancel = 0;
    volatile bool done = false; // the reply is all in the ring
    bool started = false;
    bool ident = false;
    vc_params p;
    char url[VC_MODEM_URLMAX + 1];
    size_t urln = 0, urlwant = 0;
    uint8_t ring[VCHIP_RING];
    volatile size_t head = 0, tail = 0;   // written, read (counts; the ring is mod VCHIP_RING)

    size_t used()
    {
      portENTER_CRITICAL(&mux);
      size_t n = head - tail;
      portEXIT_CRITICAL(&mux);
      return n;
    }
    void release()
    {
      bool last;
      portENTER_CRITICAL(&mux);
      last = --refs == 0;
      portEXIT_CRITICAL(&mux);
      if(last)
      {
        vchipBusy = false;
        delete this;
      }
    }
};

/* the reply's bytes into the ring (the task waits while it is full: the X16's pace) */
static int vchipOut(void *ctx, const uint8_t *p, size_t n)
{
  VchipJob *j = (VchipJob *)ctx;
  while(n > 0)
  {
    if(j->cancel)
      return 1;
    size_t room = VCHIP_RING - j->used();
    if(room == 0)
    {
      vTaskDelay(1);
      continue;
    }
    size_t k = n < room ? n : room;
    size_t at = j->head % VCHIP_RING;
    size_t k1 = k < VCHIP_RING - at ? k : VCHIP_RING - at;
    memcpy(j->ring + at, p, k1);
    if(k > k1)
      memcpy(j->ring, p + k1, k - k1);
    portENTER_CRITICAL(&j->mux);
    j->head += k;
    portEXIT_CRITICAL(&j->mux);
    p += k;
    n -= k;
  }
  return 0;
}

/*------------------------------------------------------------ HTTP */
static bool vchipSplit(const char *url, bool *tls, String &host, int *port, String &path)
{
  const char *p = url;
  *tls = false;
  if(strncasecmp(p, "http://", 7) == 0)
    p += 7;
  else
  if(strncasecmp(p, "https://", 8) == 0)
  {
    p += 8;
    *tls = true;
  }
  else
    return false;
  const char *h = p;
  while(*p && *p != '/' && *p != ':' && *p != '?')
    p++;
  if(p == h)
    return false;
  host = String(h).substring(0, p - h);
  *port = *tls ? 443 : 80;
  if(*p == ':')
  {
    *port = atoi(p + 1);
    while(*p && *p != '/' && *p != '?')
      p++;
  }
  path = *p == '/' ? String(p) : String("/") + String(p);
  return *port > 0 && *port < 65536;
}

/* a line of the answer's head (CR LF taken off); false: the connection ended or went silent */
static bool vchipLine(WiFiClient *c, String &ln, VchipJob *j)
{
  unsigned long t = millis();
  ln = "";
  while(!j->cancel)
  {
    if(c->available() > 0)
    {
      int ch = c->read();
      t = millis();
      if(ch == '\n')
        return true;
      if(ch != '\r' && ln.length() < 1100)
        ln += (char)ch;
    }
    else
    {
      if(!c->connected() || millis() - t > VCHIP_IDLE_MS)
        return false;
      vTaskDelay(1);
    }
  }
  return false;
}

/* n bytes of the body (or to the close, n < 0) to the sink: 0, 1 enough, VC_E_* */
static int vchipBody(WiFiClient *c, long n, vc_sink *s, VchipJob *j)
{
  uint8_t b[512];
  unsigned long t = millis();
  while(n != 0)
  {
    if(j->cancel)
      return VC_E_CANCEL;
    int a = c->available();
    if(a > 0)
    {
      size_t k = (size_t)a < sizeof b ? (size_t)a : sizeof b;
      if(n > 0 && k > (size_t)n)
        k = (size_t)n;
      int r = c->read(b, k);
      if(r > 0)
      {
        int x = s->data(s, b, (size_t)r);
        if(n > 0)
          n -= r;
        t = millis();
        if(x)
          return x;
      }
    }
    else
    {
      if(!c->connected())
        return n < 0 ? 0 : VC_E_NET;
      if(millis() - t > VCHIP_IDLE_MS)
        return VC_E_TIMEOUT;
      vTaskDelay(1);
    }
  }
  return 0;
}

/* (src/vchip's vc_get_fn) one GET, redirects followed, its body to the sink */
static int vchipGet(void *ctx, const char *url, const char *range, vc_sink *sink)
{
  VchipJob *j = (VchipJob *)ctx;
  String cur = url;
  for(int hop = 0; hop < 6; hop++)
  {
    bool tls;
    String host, path, ln, loc;
    int port;
    if(!vchipSplit(cur.c_str(), &tls, host, &port, path))
      return VC_E_ARGS;
    WiFiClient *c = createWiFiClient(tls);
    if(!c->connect(host.c_str(), port))
    {
      delete c;
      return VC_E_NET;
    }
    c->printf("GET %s HTTP/1.1\r\nHost: %s\r\n" VC_MODEM_HEADERS, path.c_str(), host.c_str());
    if(range != NULL)
      c->printf("Range: %s\r\n", range);
    c->print("\r\n");
    long clen = -1, total = -1;
    bool chunked = false;
    if(!vchipLine(c, ln, j))
    {
      c->stop();
      delete c;
      return j->cancel ? VC_E_CANCEL : VC_E_NET;
    }
    int sp = ln.indexOf(' ');
    unsigned status = sp > 0 ? atoi(ln.c_str() + sp + 1) : 0;
    while(vchipLine(c, ln, j) && ln.length() > 0)
    {
      int x = ln.indexOf(':');
      if(x <= 0)
        continue;
      String k = ln.substring(0, x), v = ln.substring(x + 1);
      k.toLowerCase();
      v.trim();
      if(k == "content-length")
        clen = atol(v.c_str());
      else
      if(k == "transfer-encoding")
      {
        v.toLowerCase();
        chunked = v.indexOf("chunked") >= 0;
      }
      else
      if(k == "location")
        loc = v;
      else
      if(k == "content-range")
      {
        int sl = v.indexOf('/');
        if(sl >= 0 && v.charAt(sl + 1) != '*')
          total = atol(v.c_str() + sl + 1);
      }
    }
    if(status >= 300 && status < 400 && loc.length() > 0 && loc.length() <= VC_MODEM_URLMAX)
    {
      c->stop();
      delete c;
      if(loc.startsWith("/"))
        cur = String(tls ? "https://" : "http://") + host + ":" + String(port) + loc;
      else
      if(loc.indexOf("://") < 0)
      {
        int sl = path.lastIndexOf('/');
        cur = String(tls ? "https://" : "http://") + host + ":" + String(port) + path.substring(0, sl + 1) + loc;
      }
      else
        cur = loc;
      continue;
    }
    bool partial = status == 206;
    if(!partial && total < 0)
      total = clen;
    int r = sink->begin(sink, status, partial ? 1 : 0, total);
    if(r == 0)
    {
      if(chunked)
      {
        for(;;)
        {
          if(!vchipLine(c, ln, j))
          {
            r = j->cancel ? VC_E_CANCEL : VC_E_TIMEOUT;
            break;
          }
          long cs = strtol(ln.c_str(), NULL, 16);
          if(cs <= 0)
          {
            r = 0;
            break;
          }
          r = vchipBody(c, cs, sink, j);
          if(r)
            break;
          vchipLine(c, ln, j);
        }
      }
      else
        r = vchipBody(c, clen, sink, j);
    }
    c->stop();
    delete c;
    return r == 1 ? 0 : r;
  }
  return VC_E_NET;
}

void vchipCacheDrop()
{
  if(!vchipBusy)
    vc_cache_free();
}

/*------------------------------------------------------------ the task */
static void vchipTask(void *arg)
{
  VchipJob *j = (VchipJob *)arg;
  if(j->ident)
  {
    const char *s = VC_MODEM_IDENT "\r\n";
    vchipOut(j, (const uint8_t *)s, strlen(s));
  }
  else
  {
    /* the last ZIP's cache: what this song cannot use let go (another
       URL: all of it; another track: the next track's entry); all of it
       when the heap is short */
    vc_cache_trim(j->url, j->p.track);
    size_t maxa = ESP.getMaxAllocHeap();
    if(vc_cache_held() > 0 && maxa < VC_MODEM_RESERVE + VC_MODEM_INFLATE + VCHIP_CACHE_MINFILE)
    {
      vc_cache_free();
      maxa = ESP.getMaxAllocHeap();
    }
    /* a file (or a ZIP's entry) at most VC_MODEM_FILEMAX, and what the heap
       leaves after the reserve and a gzip's inflating */
    size_t fm = VC_MODEM_FILEMAX;
    if(maxa < VC_MODEM_RESERVE + VC_MODEM_INFLATE + 4096)
      fm = 4096;
    else
    if(fm > maxa - VC_MODEM_RESERVE - VC_MODEM_INFLATE)
      fm = maxa - VC_MODEM_RESERVE - VC_MODEM_INFLATE;
    j->p.filemax = fm;
    /* the cache kept for the next song: at most half a file's room (and
       VC_ZIP_CACHEMAX); a pack's next track kept only if this one's
       playing still has fm (src/vchip) */
    size_t cm = fm / 2 < VC_ZIP_CACHEMAX ? fm / 2 : VC_ZIP_CACHEMAX;
    j->p.cachemax = cm < 4096 ? 1 : cm;
    j->p.cancel = &j->cancel;
    unsigned long t0 = millis();
    int r = vc_play_url(j->url, &j->p, vchipGet, j, vchipOut, j);
    debugPrintf("vchip: %s: status %d, %lu ms, peak %u, file max %u, cache %u\r\n", j->url, r, millis() - t0,
                (unsigned)vc_peak, (unsigned)fm, (unsigned)vc_cache_held());
  }
  j->done = true;
  j->release();
  vTaskDelete(NULL);
}

/*------------------------------------------------------------ the client */
VchipClient::VchipClient(VchipJob *j) : job(j) {}

VchipClient::~VchipClient()
{
  if(job != NULL)
  {
    job->cancel = 1;
    if(!job->started)
      job->release();   // (the task's share: it never ran)
    job->release();
    job = NULL;
  }
}

void VchipClient::stop()
{
  if(job != NULL)
    job->cancel = 1;
}

size_t VchipClient::write(uint8_t c)
{
  return write(&c, 1);
}

size_t VchipClient::write(const uint8_t *buf, size_t size)
{
  if(job == NULL || job->started)
    return size;        // (more than the URL: ignored)
  size_t k = job->urlwant - job->urln;
  if(k > size)
    k = size;
  memcpy(job->url + job->urln, buf, k);
  job->urln += k;
  if(job->urln == job->urlwant)
  {
    job->url[job->urln] = 0;
    job->started = true;
    if(xTaskCreatePinnedToCore(vchipTask, "vchip", VCHIP_STACK, job, 1, NULL, 0) != pdPASS)
    {
      // (no task: the reply is an error, made here)
      vc_error_reply(&job->p, VC_E_NOMEM, 0, 0, vchipOut, job);
      job->done = true;
      job->release();
    }
  }
  return size;
}

int VchipClient::available()
{
  return job == NULL ? 0 : (int)job->used();
}

int VchipClient::read()
{
  uint8_t b;
  return read(&b, 1) == 1 ? b : -1;
}

int VchipClient::read(uint8_t *buf, size_t size)
{
  if(job == NULL)
    return 0;
  size_t n = job->used();
  if(n > size)
    n = size;
  for(size_t i = 0; i < n; i++)
    buf[i] = job->ring[(job->tail + i) % VCHIP_RING];
  portENTER_CRITICAL(&job->mux);
  job->tail += n;
  portEXIT_CRITICAL(&job->mux);
  return (int)n;
}

int VchipClient::peek()
{
  if(job == NULL || job->used() == 0)
    return -1;
  return job->ring[job->tail % VCHIP_RING];
}

uint8_t VchipClient::connected()
{
  if(job == NULL)
    return 0;
  return !(job->done && job->used() == 0);
}

/*------------------------------------------------------------ the command */
ZResult ZCommand::doVchipCommand(uint8_t *vbuf, int vlen)
{
  char a[64];
  if(vlen == 1 && vbuf[0] == '?')
  {
    serial.prints(VC_MODEM_IDENT);
    serial.prints(EOLN);
    return ZOK;
  }
  if(vlen < 5 || vbuf[0] != '"' || vbuf[vlen - 1] != '"' || vlen - 2 >= (int)sizeof a)
    return ZERROR;
  memcpy(a, vbuf + 1, vlen - 2);
  a[vlen - 2] = 0;
  char *colon = strrchr(a, ':');
  if(colon == NULL)
    return ZERROR;
  *colon = 0;
  long want = atol(colon + 1);
  bool ident = strcmp(a, "?") == 0;
  vc_params p;
  memset(&p, 0, sizeof p);
  if(!ident && (vc_parse_params(a, &p) || want < 8 || want > VC_MODEM_URLMAX))
    return ZERROR;
  if(!ident && WiFi.status() != WL_CONNECTED)
    return ZERROR;
  if(vchipBusy)
    return ZERROR;
  VchipJob *j = new VchipJob();
  if(j == NULL)
    return ZERROR;
  vchipBusy = true;
  j->p = p;
  j->ident = ident;
  j->urlwant = ident ? 0 : (size_t)want;
  VchipClient *cl = new VchipClient(j);
  int flagsBitmap = 0;
  {
    ConnSettings flags("");
    flagsBitmap = flags.getBitmap(serial.getFlowControlType());
  }
  WiFiClientNode *c = new WiFiClientNode(cl, ident ? "vchip?" : "vchip", flagsBitmap);
  if(ident)
    cl->write((const uint8_t *)"", 0);  // (the line at once)
  current = c;
  connectionArgs(c);
  return ZCONNECT;
}
#endif
