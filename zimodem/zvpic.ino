/*
   Veranda: AT+VPIC, a picture made ready for the Commander X16 by the
   modem (VPIC.md describes the command; src/vpic the conversion).

     AT+VPIC?                       VPIC 1.1 GIF JPEG PNG BMP T4 T8, then OK
     AT+VPIC"?:0"                   CONNECT <id>: a connection whose data
                                    is that line (CR LF), then NO CARRIER
     AT+VPIC"w,h,t,n,T4,bg,f:len"   CONNECT <id> (current): its first len
                                    bytes written (ATT) are the picture's
                                    URL (http or https); then the modem
                                    fetches it, converts it (src/vpic) and
                                    the connection's data is the reply
                                    (src/vpic/vpic.h), then NO CARRIER.
                                    ATH<id> stops it. ERROR: the numbers
                                    are wrong, no Wi-Fi, or another
                                    picture is being made.
     (1.1) AT+VPIC"w,h,t,n,T4,bg,f,p:len"   p palettes (1-15) in the reply
     (1.1) AT+VPIC"w,h,t,n,T8,bg,f,m:len"   one byte a pixel, the w x h box
                                    (m: its margin's colour)

   The work runs in a FreeRTOS task of its own, so the modem goes on
   answering (an XON gets "[ id 0 0 ]" until the reply comes), and the
   reply goes through an 8 KB ring as it is made.

   Copyright 2026 Marcin Spoczynski; licensed under the Apache License,
   Version 2.0 (as Zimodem). The conversion (src/vpic) is MIT.
*/
#if INCLUDE_VPIC

#define VPIC_RING 8192
#define VPIC_STACK 14336    // (1.1: 12288, and 2 KB for the certificate check)
#define VPIC_IDLE_MS 20000      // a server sending nothing this long: VP_E_TIMEOUT

static volatile bool vpicBusy = false;

class VpicJob
{
  public:
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    int refs = 2;               // the client and the task
    volatile int cancel = 0;
    volatile bool done = false; // the reply is all in the ring
    bool started = false;
    bool ident = false;
    vp_params p;
    char url[VP_MODEM_URLMAX + 1];
    size_t urln = 0, urlwant = 0;
    uint8_t ring[VPIC_RING];
    volatile size_t head = 0, tail = 0;   // written, read (counts; the ring is mod VPIC_RING)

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
        vpicBusy = false;
        delete this;
      }
    }
};

/* the reply's bytes into the ring (the task waits while it is full) */
static int vpicOut(void *ctx, const uint8_t *p, size_t n)
{
  VpicJob *j = (VpicJob *)ctx;
  while(n > 0)
  {
    if(j->cancel)
      return 1;
    size_t room = VPIC_RING - j->used();
    if(room == 0)
    {
      vTaskDelay(1);
      continue;
    }
    size_t k = n < room ? n : room;
    size_t at = j->head % VPIC_RING;
    size_t k1 = k < VPIC_RING - at ? k : VPIC_RING - at;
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
static bool vpicSplit(const char *url, bool *tls, String &host, int *port, String &path)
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

/* a line of the answer's head (CR LF taken off); false: the connection ended */
static bool vpicLine(WiFiClient *c, String &ln, VpicJob *j)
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
      if(!c->connected() || millis() - t > VPIC_IDLE_MS)
        return false;
      vTaskDelay(1);
    }
  }
  return false;
}

/* n bytes of the body (or to the end, n < 0) into buf at *have; 0, VP_E_* */
static int vpicBody(WiFiClient *c, uint8_t *buf, size_t cap, size_t *have, long n, VpicJob *j)
{
  unsigned long t = millis();
  while(n != 0 && !j->cancel)
  {
    int a = c->available();
    if(a > 0)
    {
      if(*have >= cap)
        return VP_E_FILEBIG;
      size_t k = (size_t)a;
      if(k > cap - *have)
        k = cap - *have;
      if(n > 0 && k > (size_t)n)
        k = (size_t)n;
      int r = c->read(buf + *have, k);
      if(r > 0)
      {
        *have += r;
        if(n > 0)
          n -= r;
        t = millis();
      }
    }
    else
    {
      if(!c->connected())
        return n < 0 ? 0 : VP_E_TIMEOUT;
      if(millis() - t > VPIC_IDLE_MS)
        return VP_E_TIMEOUT;
      vTaskDelay(1);
    }
  }
  return j->cancel ? VP_E_CANCEL : 0;
}

/* the picture fetched into a buffer of the heap: 0, or VP_E_* (status: the server's) */
static int vpicFetch(VpicJob *j, uint8_t **file, size_t *fn, unsigned *status)
{
  String cur = j->url;
  *file = NULL;
  *fn = 0;
  *status = 0;
  for(int hop = 0; hop < 6; hop++)
  {
    bool tls;
    String host, path, ln, loc;
    int port;
    if(!vpicSplit(cur.c_str(), &tls, host, &port, path))
      return VP_E_ARGS;
    WiFiClient *c = createWiFiClient(tls);
    if(!c->connect(host.c_str(), port))
    {
      delete c;
      return VP_E_NET;
    }
    c->printf("GET %s HTTP/1.1\r\nHost: %s\r\n" VP_MODEM_HEADERS "\r\n", path.c_str(), host.c_str());
    long clen = -1;
    bool chunked = false;
    if(!vpicLine(c, ln, j))
    {
      c->stop();
      delete c;
      return j->cancel ? VP_E_CANCEL : VP_E_NET;
    }
    int sp = ln.indexOf(' ');
    *status = sp > 0 ? atoi(ln.c_str() + sp + 1) : 0;
    while(vpicLine(c, ln, j) && ln.length() > 0)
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
    }
    if(*status >= 300 && *status < 400 && loc.length() > 0 && loc.length() <= VP_MODEM_URLMAX)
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
    if(*status != 200)
    {
      c->stop();
      delete c;
      return VP_E_HTTP;
    }
    /* the file: as much as the heap can give one block, at most VP_MODEM_FILEMAX */
    size_t cap = VP_MODEM_FILEMAX;
    size_t maxa = ESP.getMaxAllocHeap();
    if(maxa < VP_MODEM_RESERVE + 4096)
      cap = 0;
    else
    if(cap > maxa - VP_MODEM_RESERVE)
      cap = maxa - VP_MODEM_RESERVE;
    if(clen >= 0 && (size_t)clen > cap)
    {
      *fn = (size_t)clen;
      c->stop();
      delete c;
      return VP_E_FILEBIG;
    }
    if(clen == 0)
    {
      c->stop();
      delete c;
      return VP_E_FORMAT;
    }
    if(clen > 0)
      cap = (size_t)clen;
    uint8_t *b = cap ? (uint8_t *)malloc(cap ? cap : 1) : NULL;
    if(b == NULL)
    {
      c->stop();
      delete c;
      return VP_E_NOMEM;
    }
    size_t have = 0;
    int r = 0;
    if(chunked)
    {
      for(;;)
      {
        if(!vpicLine(c, ln, j))
        {
          r = VP_E_TIMEOUT;
          break;
        }
        long cs = strtol(ln.c_str(), NULL, 16);
        if(cs <= 0)
          break;
        r = vpicBody(c, b, cap, &have, cs, j);
        if(r)
          break;
        vpicLine(c, ln, j);
      }
    }
    else
      r = vpicBody(c, b, cap, &have, clen, j);
    c->stop();
    delete c;
    if(r)
    {
      free(b);
      *fn = have;
      return r;
    }
    *file = b;
    *fn = have;
    return 0;
  }
  return VP_E_NET;
}

/*------------------------------------------------------------ the task */
static void vpicTask(void *arg)
{
  VpicJob *j = (VpicJob *)arg;
  if(j->ident)
  {
    const char *s = VP_MODEM_IDENT "\r\n";
    vpicOut(j, (const uint8_t *)s, strlen(s));
  }
  else
  {
    uint8_t *file = NULL;
    size_t fn = 0;
    unsigned status = 0;
    j->p.cancel = &j->cancel;
    int r = vpicFetch(j, &file, &fn, &status);
    if(r)
      vp_error_reply_p(&j->p, r, status, (uint32_t)fn, r == VP_E_FILEBIG ? (unsigned)(VP_MODEM_FILEMAX >> 10) : 0, vpicOut, j);
    else
    {
      /* the conversion has what the file leaves of the pool, and at most what is free */
      size_t pool = VP_MODEM_POOL;
      size_t freeh = ESP.getFreeHeap();
      if(freeh < pool + VP_MODEM_RESERVE)
        pool = freeh > VP_MODEM_RESERVE + fn ? freeh - VP_MODEM_RESERVE : fn + 1;
      j->p.mem_limit = pool > fn ? pool - fn : 1;
      unsigned long t0 = millis();
      r = vp_convert(file, fn, &j->p, status, vpicOut, j);
      debugPrintf("vpic: %s: status %d, %u bytes, %lu ms, peak %u\r\n", j->url, r, (unsigned)fn, millis() - t0, (unsigned)vp_peak);
    }
    if(file != NULL)
      free(file);
  }
  j->done = true;
  j->release();
  vTaskDelete(NULL);
}

/*------------------------------------------------------------ the client */
VpicClient::VpicClient(VpicJob *j) : job(j) {}

VpicClient::~VpicClient()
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

void VpicClient::stop()
{
  if(job != NULL)
    job->cancel = 1;
}

size_t VpicClient::write(uint8_t c)
{
  return write(&c, 1);
}

size_t VpicClient::write(const uint8_t *buf, size_t size)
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
    if(xTaskCreatePinnedToCore(vpicTask, "vpic", VPIC_STACK, job, 1, NULL, 0) != pdPASS)
    {
      // (no task: the reply is an error, made here)
      vp_error_reply_p(&job->p, VP_E_NOMEM, 0, 0, 0, vpicOut, job);
      job->done = true;
      job->release();
    }
  }
  return size;
}

int VpicClient::available()
{
  return job == NULL ? 0 : (int)job->used();
}

int VpicClient::read()
{
  uint8_t b;
  return read(&b, 1) == 1 ? b : -1;
}

int VpicClient::read(uint8_t *buf, size_t size)
{
  if(job == NULL)
    return 0;
  size_t n = job->used();
  if(n > size)
    n = size;
  for(size_t i = 0; i < n; i++)
    buf[i] = job->ring[(job->tail + i) % VPIC_RING];
  portENTER_CRITICAL(&job->mux);
  job->tail += n;
  portEXIT_CRITICAL(&job->mux);
  return (int)n;
}

int VpicClient::peek()
{
  if(job == NULL || job->used() == 0)
    return -1;
  return job->ring[job->tail % VPIC_RING];
}

uint8_t VpicClient::connected()
{
  if(job == NULL)
    return 0;
  return !(job->done && job->used() == 0);
}

/*------------------------------------------------------------ the command */
ZResult ZCommand::doVpicCommand(uint8_t *vbuf, int vlen)
{
  char a[128];
  if(vlen == 1 && vbuf[0] == '?')
  {
    serial.prints(VP_MODEM_IDENT);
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
  vp_params p;
  if(!ident && (vp_parse_params(a, &p) || want < 8 || want > VP_MODEM_URLMAX))
    return ZERROR;
  if(!ident && WiFi.status() != WL_CONNECTED)
    return ZERROR;
  if(vpicBusy)
    return ZERROR;
#if INCLUDE_VCHIP
  if(!ident)
    vchipCacheDrop();   // (Veranda Radio's pack cache: the picture's memory first)
#endif
  VpicJob *j = new VpicJob();
  if(j == NULL)
    return ZERROR;
  vpicBusy = true;
  j->p = p;
  j->ident = ident;
  j->urlwant = ident ? 0 : (size_t)want;
  VpicClient *cl = new VpicClient(j);
  int flagsBitmap = 0;
  {
    ConnSettings flags("");
    flagsBitmap = flags.getBitmap(serial.getFlowControlType());
  }
  WiFiClientNode *c = new WiFiClientNode(cl, ident ? "vpic?" : "vpic", flagsBitmap);
  if(ident)
    cl->write((const uint8_t *)"", 0);  // (the line at once)
  current = c;
  connectionArgs(c);
  return ZCONNECT;
}
#endif
