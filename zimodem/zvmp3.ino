/*
   Veranda: AT+VMP3, internet radio made ready for the Commander X16 by the
   modem (MP3.md describes the command; src/vmp3 the decoding).

     AT+VMP3?                       VMP3 1.2 MP3 ICY PLS M3U IMA4 PCM8
                                    PCM16 RATE128 LINK 921600, then OK
     AT+VMP3"?:0"                   CONNECT <id>: a connection whose data
                                    is that line (CR LF), then NO CARRIER
     AT+VMP3"vrate,fmt:len"         (vrate 16-128, fmt 1 IMA4, 2 PCM8,
                                    3 PCM16 (1.2))
                                    CONNECT <id> (current): its first len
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
     AT+VMP3=<rate>                 (1.1) OK at this rate; then the serial
                                    line at <rate> (9600-921600) and frames
                                    only (src/vmp3/vmlink.h): the X16's
                                    hello with the station's URL within 3 s,
                                    then the reply in answers to its
                                    questions, until its goodbye or 5 s
                                    without a frame; then the old rate and
                                    commands again. ERROR: no Wi-Fi, a rate
                                    it cannot take, a stream still being
                                    sent or ending, not enough memory.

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

/* the stream's job and its client (its URL, want bytes, then written to it);
   NULL: another stream is sent or ending, or no memory */
static Vmp3Client *vmp3Open(const vm_params *p, bool ident, size_t want)
{
  if(vmp3Busy)
    return NULL;
  Vmp3Job *j = new Vmp3Job();
  if(j == NULL)
    return NULL;
  j->ring = (uint8_t *)malloc(VM_MODEM_RING);
  if(j->ring == NULL)
  {
    delete j;
    return NULL;
  }
  vmp3Busy = true;
  j->p = *p;
  j->ident = ident;
  j->urlwant = want;
  return new Vmp3Client(j);
}

/*------------------------------------------------------------ the fast link (1.1) */
static vl_state *vlS = NULL;      // (on the heap: 2.2 KB)
static Vmp3Client *vlCl = NULL;

static void vlSer(void *ctx, const uint8_t *b, size_t n)
{
  HWSerial.write(b, n);
}

static int vlStart(void *ctx, const char *url, const vm_params *p)
{
  if(WiFi.status() != WL_CONNECTED)
    return VM_E_NET;
  vlCl = vmp3Open(p, false, strlen(url));
  if(vlCl == NULL)
    return VM_E_NOMEM;
  vlCl->write((const uint8_t *)url, strlen(url));
  return VM_OK;
}

static size_t vlReady(void *ctx)
{
  return vlCl == NULL ? 0 : (size_t)vlCl->available();
}

static size_t vlRead(void *ctx, uint8_t *b, size_t n)
{
  return vlCl == NULL ? 0 : (size_t)vlCl->read(b, n);
}

static int vlOver(void *ctx)
{
  return vlCl == NULL || !vlCl->connected();
}

bool ZVmp3Mode::start(uint32_t baud)
{
  if(vlS == NULL)
    vlS = (vl_state *)malloc(sizeof(vl_state));
  if(vlS == NULL)
    return false;
  newBaud = baud;
  oldBaud = baudRate;
  if(baudState == BS_SWITCHED_TEMP && tempBaud > 0)
    oldBaud = tempBaud;
  phase = 0;
  currMode = &vmp3Mode;
  return true;
}

void ZVmp3Mode::back()
{
  if(vlCl != NULL)
  {
    delete vlCl;        // (the task stops by itself; AT+VMP3 is ERROR until it has)
    vlCl = NULL;
  }
  if(vlS != NULL)
  {
    debugPrintf("vmp3: the link over (%d): frames %u, bad %u, again %u, empty %u, bytes %u\r\n", vlS->session,
                vlS->frames_in, vlS->frames_bad, vlS->frames_again, vlS->empties, vlS->bytes_out);
    debugPrintf("vmp3: the loop task's stack: %u bytes never used; heap %u, the least %u\r\n",
                (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
    free(vlS);
    vlS = NULL;
  }
  HWSerial.flush();
  delay(VMP3_SWITCH_MS);
  HWSerial.updateBaudRate(oldBaud);
  while(HWSerial.available())
    HWSerial.read();
  currMode = &commandMode;
}

void ZVmp3Mode::serialIncoming()
{
  uint8_t b[128];
  if(phase == 0 || vlS == NULL)
    return;
  while(HWSerial.available() > 0)
  {
    int n = HWSerial.read(b, sizeof b);
    if(n <= 0)
      break;
    vl_serial(vlS, b, (size_t)n, millis());
  }
}

void ZVmp3Mode::loop()
{
  if(phase == 0)
  {
    /* the OK at the old rate, all of it, then the new rate */
    flushSerial();
    HWSerial.flush();
    delay(VMP3_SWITCH_MS);
    HWSerial.updateBaudRate(newBaud);
    while(HWSerial.available())
      HWSerial.read();
    static const vl_io io = { NULL, vlSer, vlStart, vlReady, vlRead, vlOver };
    vl_init(vlS, &io, millis());
    phase = 1;
    debugPrintf("vmp3: %u baud, waiting for the X16\r\n", newBaud);
    return;
  }
  if(vl_poll(vlS, millis()))
    back();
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
  if(vlen > 1 && vlen < 16 && vbuf[0] == '=')
  {
    memcpy(a, vbuf + 1, vlen - 1);
    a[vlen - 1] = 0;
    long baud = atol(a);
    if(baud < 9600 || baud > VM_MODEM_MAXBAUD || WiFi.status() != WL_CONNECTED || vmp3Busy)
      return ZERROR;
    if(ESP.getMaxAllocHeap() < sizeof(vl_state) + VM_MODEM_RING + 8192)
      return ZERROR;
    if(!vmp3Mode.start((uint32_t)baud))
      return ZERROR;
    return ZOK;   // (printed now, at the old rate; the mode's loop then switches)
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
  Vmp3Client *cl = vmp3Open(&p, ident, ident ? 0 : (size_t)want);
  if(cl == NULL)
    return ZERROR;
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
