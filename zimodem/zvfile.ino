/*
   Veranda Zimodem 1.2: AT+VFILE (FILES.md describes it; src/vfile is the
   core, the same C the tests run on a PC: host/vfile.c).

     AT+VFILE?                  VFILE 1.0 921600, then OK
     AT+VFILE=<rate>[,<port>]   OK at this rate; then, once it has left, the
                                serial line at <rate> (9600-921600) and
                                frames only: the X16's hello within 3 s
                                (else back to the old rate and to commands),
                                then the web server on <port> (80) until
                                the X16 says goodbye or is silent for 10 s;
                                then the old rate and commands again.
                                ERROR: no Wi-Fi, a rate it cannot take, or
                                not enough memory.

   While the mode lasts nothing else is written to the X16 (no RING, no
   NO CARRIER): every byte it reads is an answer to a frame of its own.
   Connections opened before stay open; their news comes after the mode.

   Copyright 2026 Marcin Spoczynski; licensed under the Apache License,
   Version 2.0 (as Zimodem). The core (src/vfile) is MIT.
*/
#if INCLUDE_VFILE

static vf_state *vfS = NULL;
static WiFiServer *vfServer = NULL;
static WiFiClient vfCl[VF_CLIENTS];

static void vfSer(void *ctx, const uint8_t *b, size_t n)
{
  HWSerial.write(b, n);
}

/* (V1062) a slot is the core's from its accept to its close: WiFiClient's
   bool (connected()) is not asked, because in arduino-esp32 2.0.17 it
   reads errno after a recv of 0 bytes, which may be left from another
   socket: a connection still in use could look free, be replaced by the
   next one, and its socket closed under the core's handle */
static bool vfUsed[VF_CLIENTS];

static int vfAccept(void *ctx)
{
  if(vfServer == NULL || !vfServer->hasClient())
    return -1;
  for(int i = 0; i < VF_CLIENTS; i++)
    if(!vfUsed[i])
    {
      vfCl[i] = vfServer->available();
      vfCl[i].setNoDelay(true);
      vfUsed[i] = true;
      return i;
    }
  return -1;
}

static int vfRead(void *ctx, int h, uint8_t *b, size_t n)
{
  int a = vfCl[h].available();
  if(a > 0)
    return vfCl[h].read(b, (size_t)a < n ? (size_t)a : n);
  return vfCl[h].fd() >= 0 && vfCl[h].connected() ? 0 : -1;
}

/* (V1062) the core writes to the PC before it answers the X16's frame, and
   nothing reads the serial line meanwhile: a write that makes no progress
   is given up 3 s after the X16's last frame (the core then answers 'x':
   the operation stopped), well inside the X16's 8 s for an answer and the
   core's 10 s of silence (VF_IDLE_MS, counted from that frame) */
#define VFILE_WRITE_MS 3000

static int vfWrite(void *ctx, int h, const uint8_t *b, size_t n)
{
  while(n > 0)
  {
    if(vfCl[h].fd() < 0)
      return -1;
    size_t w = vfCl[h].write(b, n);
    if(w > 0)
    {
      b += w;
      n -= w;
      continue;
    }
    if(vfCl[h].fd() < 0 || millis() - vfS->lastframe > VFILE_WRITE_MS)
    {
      debugPrintf("vfile: a write to the PC given up (%u bytes left)\r\n", (unsigned)n);
      return -1;
    }
    delay(1);
  }
  return 0;
}

static void vfClose(void *ctx, int h)
{
  vfCl[h].stop();
  vfUsed[h] = false;
}

static void vfPeer(void *ctx, int h, char *buf, size_t n)
{
  snprintf(buf, n, "%s", vfCl[h].remoteIP().toString().c_str());
}

static void vfLog(void *ctx, const char *s)
{
  debugPrintf("%s\r\n", s);
}

bool ZVfileMode::start(uint32_t baud, unsigned p)
{
  if(vfS == NULL)
    vfS = (vf_state *)malloc(sizeof(vf_state));
  if(vfS == NULL)
    return false;
  newBaud = baud;
  oldBaud = baudRate;
  if(baudState == BS_SWITCHED_TEMP && tempBaud > 0)
    oldBaud = tempBaud;
  port = p;
  phase = 0;
  currMode = &vfileMode;
  return true;
}

void ZVfileMode::back()
{
  if(vfS != NULL)
  {
    vf_stop(vfS);
    debugPrintf("vfile: over: frames %u, bad %u, again %u, up %u, down %u\r\n", vfS->frames_in, vfS->frames_bad,
                vfS->frames_again, vfS->bytes_up, vfS->bytes_down);
    debugPrintf("vfile: the loop task's stack: %u bytes never used\r\n", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    free(vfS);
    vfS = NULL;
  }
  for(int i = 0; i < VF_CLIENTS; i++)
  {
    vfCl[i].stop();
    vfUsed[i] = false;
  }
  if(vfServer != NULL)
  {
    vfServer->end();
    delete vfServer;
    vfServer = NULL;
  }
  HWSerial.flush();
  delay(VFILE_SWITCH_MS);
  HWSerial.updateBaudRate(oldBaud);
  while(HWSerial.available())
    HWSerial.read();
  currMode = &commandMode;
}

void ZVfileMode::serialIncoming()
{
  uint8_t b[256];
  if(phase == 0 || vfS == NULL)
    return;
  while(HWSerial.available() > 0)
  {
    int n = HWSerial.read(b, sizeof b);
    if(n <= 0)
      break;
    vf_serial(vfS, b, (size_t)n, millis());
  }
}

void ZVfileMode::loop()
{
  if(phase == 0)
  {
    /* the OK at the old rate, all of it, then the new rate */
    flushSerial();
    HWSerial.flush();
    delay(VFILE_SWITCH_MS);
    HWSerial.updateBaudRate(newBaud);
    while(HWSerial.available())
      HWSerial.read();
    static const vf_io io = { NULL, vfSer, vfAccept, vfRead, vfWrite, vfClose, vfPeer, vfLog };
    vf_init(vfS, &io, newBaud, WiFi.localIP().toString().c_str(), port, millis());
    phase = 1;
    debugPrintf("vfile: %u baud, waiting for the X16\r\n", newBaud);
    return;
  }
  if(vfS->session == 1 && vfServer == NULL)
  {
    vfServer = new WiFiServer((uint16_t)port);
    vfServer->begin();
    vfServer->setNoDelay(true);
  }
  if(vf_poll(vfS, millis()))
    back();
}

/*------------------------------------------------------------ the command */
ZResult ZCommand::doVfileCommand(uint8_t *vbuf, int vlen)
{
  char a[32];
  if(vlen == 1 && vbuf[0] == '?')
  {
    serial.printf("VFILE %s %u", VF_VERSION_S, (unsigned)VFILE_MAXBAUD);
    serial.prints(EOLN);
    return ZOK;
  }
  if(vlen < 2 || vbuf[0] != '=' || vlen - 1 >= (int)sizeof a)
    return ZERROR;
  memcpy(a, vbuf + 1, vlen - 1);
  a[vlen - 1] = 0;
  char *comma = strchr(a, ',');
  unsigned port = 80;
  if(comma != NULL)
  {
    *comma = 0;
    port = (unsigned)atoi(comma + 1);
  }
  long baud = atol(a);
  if(baud < 9600 || baud > VFILE_MAXBAUD || port == 0 || port > 65535)
    return ZERROR;
  if(WiFi.status() != WL_CONNECTED)
    return ZERROR;
  if(ESP.getMaxAllocHeap() < sizeof(vf_state) + 24576)
    return ZERROR;
  if(!vfileMode.start((uint32_t)baud, port))
    return ZERROR;
  return ZOK;     // (printed now, at the old rate; the mode's loop then switches)
}
#endif
