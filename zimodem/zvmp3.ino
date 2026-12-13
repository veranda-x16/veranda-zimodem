/*
   Veranda: AT+VMP3, internet radio made ready for the Commander X16 by the
   modem (MP3.md describes the command; src/vmp3 the decoding).

     AT+VMP3?                       VMP3 1.0 MP3 ICY PLS M3U IMA4 PCM8,
                                    then OK
     AT+VMP3"?:0"                   CONNECT <id>: a connection whose data
                                    is that line (CR LF), then NO CARRIER
     AT+VMP3"vrate,fmt:len"         CONNECT <id> (current): its first len
                                    bytes written (ATT) are the station's
                                    URL (http or https; a PLS or M3U
                                    playlist followed); then the modem
                                    plays it, and the connection's data is
                                    the reply (src/vmp3/vmp3.h: a header,
                                    then records: audio blocks, titles),
                                    made as the X16 reads it, until ATH<id>
                                    or the station ends. ERROR: the
                                    numbers are wrong, no Wi-Fi, or another
                                    stream is being sent.

   The work runs in a FreeRTOS task of its own (the MP3 decoder wants some
   17 KB of stack), so the modem goes on answering; the reply goes through
   a 16 KB ring, and the task waits while the ring is full: the station is
   read only as fast as the X16 plays it (TCP holds the rest back).

   Copyright 2026 Marcin Spoczynski; licensed under the Apache License,
   Version 2.0 (as Zimodem). The decoding (src/vmp3) is MIT; minimp3 CC0.
*/
#if INCLUDE_VMP3

#define VMP3_STACK 26624        // minimp3's scratch (16.3 KB), TLS's handshake, the session
#define VMP3_IDLE_MS 20000      // a server sending nothing this long: VM_E_TIMEOUT

static volatile bool vmp3Busy = false;

class Vmp3Job
{
  public:
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    int refs = 2;               // the client and the task
    volatile int cancel = 0;
    volatile bool done = false; // the reply is all in the ring
    bool started = false;
    bool ident = false;
    vm_params p;
    char url[VM_URLMAX + 1];
    size_t urln = 0, urlwant = 0;
    uint8_t *ring = NULL;       // VM_MODEM_RING
    volatile size_t head = 0, tail = 0;   // written, read (counts)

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
        vmp3Busy = false;
        if(ring != NULL)
          free(ring);
        delete this;
      }
    }
};

/* the reply's bytes into the ring (the task waits while it is full: the X16's pace) */
static int vmp3Out(void *ctx, const uint8_t *p, size_t n)
{
  Vmp3Job *j = (Vmp3Job *)ctx;
  while(n > 0)
  {
    if(j->cancel)
      return 1;
    size_t room = VM_MODEM_RING - j->used();
    if(room == 0)
    {
      vTaskDelay(1);
      continue;
    }
    size_t k = n < room ? n : room;
    size_t at = j->head % VM_MODEM_RING;
    size_t k1 = k < VM_MODEM_RING - at ? k : VM_MODEM_RING - at;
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

/*------------------------------------------------------------ the network, for src/vmp3 */
static void *vmp3Dial(void *ctx, const char *host, int port, int tls)
{
  WiFiClient *c = createWiFiClient(tls != 0);
  if(c == NULL)
    return NULL;
  if(!c->connect(host, port))
  {
    delete c;
    return NULL;
  }
  return c;
}

static int vmp3Send(void *ctx, void *c, const uint8_t *p, size_t n)
{
  return ((WiFiClient *)c)->write(p, n) == n ? 0 : -1;
}

static int vmp3Recv(void *ctx, void *cv, uint8_t *b, size_t cap)
{
  Vmp3Job *j = (Vmp3Job *)ctx;
  WiFiClient *c = (WiFiClient *)cv;
  unsigned long t = millis();
  while(!j->cancel)
  {
    int a = c->available();
    if(a > 0)
    {
      int r = c->read(b, (size_t)a < cap ? (size_t)a : cap);
      if(r > 0)
        return r;
    }
    else
    {
      if(!c->connected())
        return 0;
      if(millis() - t > VMP3_IDLE_MS)
        return -1;
      vTaskDelay(1);
    }
  }
  return -2;
}

static void vmp3Hang(void *ctx, void *c)
{
  ((WiFiClient *)c)->stop();
  delete (WiFiClient *)c;
}

static int vmp3Pause(void *ctx, unsigned ms)
{
  Vmp3Job *j = (Vmp3Job *)ctx;
  unsigned long t = millis();
  while(millis() - t < ms)
  {
    if(j->cancel)
      return 1;
    vTaskDelay(10);
  }
  return j->cancel ? 1 : 0;
}

static void vmp3Log(void *ctx, const char *s)
{
  debugPrintf("vmp3: %s\r\n", s);
}

static const vm_net vmp3Net = { vmp3Dial, vmp3Send, vmp3Recv, vmp3Hang, vmp3Pause, vmp3Log };

/*------------------------------------------------------------ the task */
static void vmp3Task(void *arg)
{
  Vmp3Job *j = (Vmp3Job *)arg;
  if(j->ident)
  {
    const char *s = VM_MODEM_IDENT "\r\n";
    vmp3Out(j, (const uint8_t *)s, strlen(s));
  }
  else
  {
    unsigned long t0 = millis();
    j->p.cancel = &j->cancel;
    int r = vm_play_url(j->url, &j->p, &vmp3Net, j, vmp3Out, j);
    debugPrintf("vmp3: %s: status %d, %lu ms, %ld frames, peak %u, heap %u\r\n", j->url, r, millis() - t0,
                vm_frames, (unsigned)vm_peak, (unsigned)ESP.getFreeHeap());
  }
  j->done = true;
  j->release();
  vTaskDelete(NULL);
}

/*------------------------------------------------------------ the client */
Vmp3Client::Vmp3Client(Vmp3Job *j) : job(j) {}

Vmp3Client::~Vmp3Client()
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

void Vmp3Client::stop()
{
  if(job != NULL)
    job->cancel = 1;
}

size_t Vmp3Client::write(uint8_t c)
{
  return write(&c, 1);
}

size_t Vmp3Client::write(const uint8_t *buf, size_t size)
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
#if INCLUDE_VCHIP
    vchipCacheDrop();   // (the last chip music pack's cache: its memory for the radio)
#endif
    if(!job->ident && ESP.getMaxAllocHeap() < vm_need(job->p.vrate) + 4096)
    {
      vm_error_reply(&job->p, VM_E_NOMEM, 0, vmp3Out, job);
      job->done = true;
      job->release();
    }
    else
    if(xTaskCreatePinnedToCore(vmp3Task, "vmp3", job->ident ? 4096 : VMP3_STACK, job, 1, NULL, 0) != pdPASS)
    {
      // (no task: the reply is an error, made here)
      vm_error_reply(&job->p, VM_E_NOMEM, 0, vmp3Out, job);
      job->done = true;
      job->release();
    }
  }
  return size;
}

int Vmp3Client::available()
{
  return job == NULL ? 0 : (int)job->used();
}

int Vmp3Client::read()
{
  uint8_t b;
  return read(&b, 1) == 1 ? b : -1;
}

int Vmp3Client::read(uint8_t *buf, size_t size)
{
  if(job == NULL)
    return 0;
  size_t n = job->used();
  if(n > size)
    n = size;
  size_t at = job->tail % VM_MODEM_RING;
  size_t k1 = n < VM_MODEM_RING - at ? n : VM_MODEM_RING - at;
  memcpy(buf, job->ring + at, k1);
  if(n > k1)
    memcpy(buf + k1, job->ring, n - k1);
  portENTER_CRITICAL(&job->mux);
  job->tail += n;
  portEXIT_CRITICAL(&job->mux);
  return (int)n;
}

int Vmp3Client::peek()
{
  if(job == NULL || job->used() == 0)
    return -1;
  return job->ring[job->tail % VM_MODEM_RING];
}

uint8_t Vmp3Client::connected()
{
  if(job == NULL)
    return 0;
  return !(job->done && job->used() == 0);
}

/*------------------------------------------------------------ the command */
ZResult ZCommand::doVmp3Command(uint8_t *vbuf, int vlen)
{
  char a[64];
  if(vlen == 1 && vbuf[0] == '?')
  {
    serial.prints(VM_MODEM_IDENT);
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
  vm_params p;
  memset(&p, 0, sizeof p);
  if(!ident && (vm_parse_params(a, &p) || want < 8 || want > VM_URLMAX))
    return ZERROR;
  if(!ident && WiFi.status() != WL_CONNECTED)
    return ZERROR;
  if(vmp3Busy)
    return ZERROR;
  Vmp3Job *j = new Vmp3Job();
  if(j == NULL)
    return ZERROR;
  j->ring = (uint8_t *)malloc(VM_MODEM_RING);
  if(j->ring == NULL)
  {
    delete j;
    return ZERROR;
  }
  vmp3Busy = true;
  j->p = p;
  j->ident = ident;
  j->urlwant = ident ? 0 : (size_t)want;
  Vmp3Client *cl = new Vmp3Client(j);
  int flagsBitmap = 0;
  {
    ConnSettings flags("");
    flagsBitmap = flags.getBitmap(serial.getFlowControlType());
  }
  WiFiClientNode *c = new WiFiClientNode(cl, ident ? "vmp3?" : "vmp3", flagsBitmap);
  if(ident)
    cl->write((const uint8_t *)"", 0);  // (the line at once)
  current = c;
  connectionArgs(c);
  return ZCONNECT;
}
#endif
