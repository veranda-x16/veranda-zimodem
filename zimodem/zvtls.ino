/*
   Veranda Zimodem 1.1: TLS with the server's certificate checked
   (TLS.md describes it; src/vtls the TLS itself).

     AT+VTLS?               VTLS 1.1 VERIFY=<0|1> CLOCK=<0|1> ROOTS=<n> <date> STARTTLS
                            LAST <code> <host> <text>     (the last TLS connection)
                            then OK
     AT+VTLS=1              check certificates (the default); AT&W saves it
     AT+VTLS=0              do not (servers with a private certificate)
     AT+VTLS=NEXT0          the next ATCS/ATDS (or AT+VTLS=STARTTLS) alone not
                            checked, then checking as set again; never saved
     AT+VTLS=NEXT1          that cancelled
     AT+VTLS=STARTTLS       the current connection, plain until now, made TLS
     AT+VTLS=STARTTLS,<id>  connection <id> made TLS
                            OK, or "TLS ERROR <code> <text>" then ERROR

   Every TLS connection of the modem (createWiFiClient(true): ATCS, ATDS,
   the web and gopher fetches, AT+VPIC, AT+VCHIP, FTPS) is a VTlsClient:
   the chain checked against the roots of src/vtls/vt_roots.c (Mozilla's),
   the name dialled checked against the certificate and sent as SNI, the
   dates checked when the clock is known (SNTP, started at boot). A failed
   ATC/ATD prints "TLS ERROR <code> <text>" before NO ANSWER.

   Copyright 2026 Marcin Spoczynski; licensed under the Apache License,
   Version 2.0 (as Zimodem). src/vtls is MIT.
*/
#if INCLUDE_VTLS
#include <time.h>
#include <sys/time.h>

/*------------------------------------------------------------ src/vtls's hooks */
extern "C" unsigned long vt_ms(void)
{
  return millis();
}

extern "C" void vt_idle(void)
{
  vTaskDelay(2);
}

extern "C" const char vt_roots_date[];
extern "C" const int vt_roots_count;

/*------------------------------------------------------------ the last result */
static portMUX_TYPE vtlsMux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t vtlsSeq = 0;
static int vtlsLastCode = -1;     // (-1: no TLS connection yet)
static char vtlsLastHost[64];
static bool vtlsLastDates = false;
static bool vtlsLastVerify = true;
static bool vtlsLastOnce = false;

static void vtlsRecord(int code, const char *host, bool dates, bool verify, bool once = false)
{
  portENTER_CRITICAL(&vtlsMux);
  vtlsLastCode = code;
  strncpy(vtlsLastHost, (host != NULL && host[0] != 0) ? host : "-", sizeof vtlsLastHost - 1);
  vtlsLastHost[sizeof vtlsLastHost - 1] = 0;
  vtlsLastDates = dates;
  vtlsLastVerify = verify;
  vtlsLastOnce = once;
  vtlsSeq++;
  portEXIT_CRITICAL(&vtlsMux);
}

uint32_t vtlsSeqNow()
{
  return vtlsSeq;
}

/*------------------------------------------------------------ AT+VTLS=NEXT0 */
// the one connection AT+VTLS=NEXT0 lets through unchecked is the one the
// command's own task makes next (ATCS/ATDS, STARTTLS): a VTlsClient made
// meanwhile by AT+VPIC's or AT+VCHIP's task is checked as set
static TaskHandle_t vtlsOnceTask = NULL;

// before an ATCS/ATDS (tls: a TLS one, not SSH) or a STARTTLS: true when
// AT+VTLS=NEXT0 was given (it is used up now)
bool vtlsArmOnce(bool tls)
{
  if(!tls || !vtlsNextOff)
    return false;
  vtlsNextOff = false;
  vtlsOnceTask = xTaskGetCurrentTaskHandle();
  return true;
}

void vtlsDisarm()
{
  vtlsOnceTask = NULL;
}

/*------------------------------------------------------------ the clock */
static bool vtlsClockStarted = false;
static char vtlsNtpHost[64];

static long long vtlsNow()
{
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (long long)tv.tv_sec;
}

// the ESP32's own clock set by SNTP (lwIP's), apart from Zimodem's ATI7
// clock (zclock: its own NTP, local time, can be switched off): UTC, for
// the certificates' dates. From zclock's NTP server and pool.ntp.org.
void vtlsStartClock()
{
  if(vtlsClockStarted)
    return;
  vtlsClockStarted = true;
  String h = zclock.getNtpServerHost();
  int colon = h.indexOf(':');
  if(colon > 0)
    h = h.substring(0, colon);
  if(h.length() == 0 || h.length() >= (int)sizeof vtlsNtpHost)
    h = "time.nist.gov";
  strcpy(vtlsNtpHost, h.c_str());       // (SNTP keeps the pointer)
  configTime(0, 0, vtlsNtpHost, "pool.ntp.org");
}

// the time to check the dates against: the clock, after a wait for SNTP
// when it is not known yet (a fresh boot); still unknown: the dates are
// not checked (vt_handshake), the rest is
static long long vtlsClockForTls()
{
  long long now = vtlsNow();
  if(vt_clock_known(now))
    return now;
  vtlsStartClock();
  unsigned long t0 = millis();
  while(!vt_clock_known(now = vtlsNow()) && (millis() - t0 < VTLS_CLOCK_WAIT_MS))
    vTaskDelay(pdMS_TO_TICKS(50));
  return now;
}

/*------------------------------------------------------------ the settings */
void vtlsLoadSettings()
{
  int v = 1;
  if(SPIFFS.exists(VTLS_SETTINGS_FILE))
  {
    File f = SPIFFS.open(VTLS_SETTINGS_FILE, "r");
    String s = f.readString();
    f.close();
    vt_parse_settings(s.c_str(), s.length(), &v);
  }
  vtlsVerify = (v != 0);
  vtlsNextOff = false;  // (ATZ, AT&F, a restart: no one-shot left)
}

bool vtlsSaveSettings()
{
  File f = SPIFFS.open(VTLS_SETTINGS_FILE, "w");
  if(!f)
    return false;
  f.printf("tlsverify=%d\n", vtlsVerify ? 1 : 0);
  f.close();
  return true;
}

/*------------------------------------------------------------ the client */
static int vtlsSend(void *io, const unsigned char *buf, size_t n)
{
  return ((VTlsClient *)io)->plainSend(buf, n);
}

static int vtlsRecv(void *io, unsigned char *buf, size_t n)
{
  return ((VTlsClient *)io)->plainRecv(buf, n);
}

VTlsClient::VTlsClient() : WiFiClient()
{
  _timeout = VTLS_CONNECT_MS;
  if((vtlsOnceTask != NULL) && (vtlsOnceTask == xTaskGetCurrentTaskHandle()))
  {
    once = true;
    vtlsOnceTask = NULL;
  }
}

VTlsClient::~VTlsClient()
{
  stop();
}

void VTlsClient::setTlsName(const char *n)
{
  name = (n != NULL) ? n : "";
  nameFixed = (name.length() > 0);
}

int VTlsClient::plainSend(const unsigned char *buf, size_t n)
{
  if(!WiFiClient::connected())
    return -1;
  size_t w = WiFiClient::write(buf, n);
  if(w > 0)
    return (int)w;
  return WiFiClient::connected() ? 0 : -1;
}

int VTlsClient::plainRecv(unsigned char *buf, size_t n)
{
  int a = WiFiClient::available();
  if(a > 0)
  {
    int r = WiFiClient::read(buf, (size_t)a < n ? (size_t)a : n);
    return r > 0 ? r : 0;
  }
  return WiFiClient::connected() ? 0 : -1;
}

int VTlsClient::handshake()
{
  bool verify = vtlsVerify && !once;
  if(tls != NULL)
    vt_free(tls);
  tls = vt_new();
  if(tls == NULL)
  {
    vtlsRecord(VT_E_MEMORY, name.c_str(), false, verify, once);
    WiFiClient::stop();
    return VT_E_MEMORY;
  }
  long long now = verify ? vtlsClockForTls() : vtlsNow();
  int r = vt_setup(tls, name.c_str(), verify ? 1 : 0, vtlsSend, vtlsRecv, this);
  if(r == VT_OK)
    r = vt_handshake(tls, VTLS_HANDSHAKE_MS, now);
  vtlsRecord(r, name.c_str(), vt_dates_checked(tls) != 0, verify, once);
  if(r != VT_OK)
  {
    debugPrintf("TLS %s: %d %s (mbedtls -0x%04x, flags 0x%08x)\r\n", name.c_str(), r, vt_error_text(r),
                (unsigned)-vt_mbedtls_error(tls), (unsigned)vt_verify_flags(tls));
    vt_free(tls);
    tls = NULL;
    WiFiClient::stop();
  }
  return r;
}

int VTlsClient::connect(const char *host, uint16_t port, int32_t timeout)
{
  stop();
  if(!nameFixed)
    name = (host != NULL) ? host : "";
  IPAddress ip;
  if((host == NULL) || !WiFi.hostByName(host, ip) || !WiFiClient::connect(ip, port, timeout))
  {
    vtlsRecord(VT_E_NET, name.c_str(), false, vtlsVerify && !once, once);
    return 0;
  }
  return handshake() == VT_OK ? 1 : 0;
}

int VTlsClient::connect(const char *host, uint16_t port)
{
  return connect(host, port, _timeout);
}

int VTlsClient::connect(IPAddress ip, uint16_t port, int32_t timeout)
{
  stop();
  if(!nameFixed)
    name = ip.toString();
  if(!WiFiClient::connect(ip, port, timeout))
  {
    vtlsRecord(VT_E_NET, name.c_str(), false, vtlsVerify && !once, once);
    return 0;
  }
  return handshake() == VT_OK ? 1 : 0;
}

int VTlsClient::connect(IPAddress ip, uint16_t port)
{
  return connect(ip, port, _timeout);
}

// a plain connection's socket taken over (the plain client keeps nothing
// to read: what it had buffered is read here, as the server's TLS), then
// the handshake on it
int VTlsClient::startTls(WiFiClient *plain, const char *host)
{
  stop();
  WiFiClient::operator=(*plain);
  if(!nameFixed)
    name = (host != NULL) ? host : "";
  if(!WiFiClient::connected())
  {
    vtlsRecord(VT_E_CLOSED, name.c_str(), false, vtlsVerify && !once, once);
    return VT_E_CLOSED;
  }
  return handshake();
}

size_t VTlsClient::write(uint8_t c)
{
  return write(&c, 1);
}

size_t VTlsClient::write(const uint8_t *buf, size_t size)
{
  if(tls == NULL)
    return 0;
  int r = vt_write(tls, buf, size, VTLS_WRITE_MS);
  return r > 0 ? (size_t)r : 0;
}

int VTlsClient::available()
{
  if(tls == NULL)
    return 0;
  return vt_pump(tls);
}

int VTlsClient::read()
{
  uint8_t b;
  return read(&b, 1) == 1 ? b : -1;
}

int VTlsClient::read(uint8_t *buf, size_t size)
{
  if(tls == NULL || size == 0)
    return -1;
  int r = vt_read(tls, buf, size);
  return r > 0 ? r : -1;
}

int VTlsClient::peek()
{
  if(tls == NULL)
    return -1;
  return vt_peek(tls);
}

void VTlsClient::stop()
{
  if(tls != NULL)
  {
    vt_close(tls);
    vt_free(tls);
    tls = NULL;
  }
  WiFiClient::stop();
}

uint8_t VTlsClient::connected()
{
  if(tls == NULL)
    return 0;
  if(vt_pending(tls) > 0)
    return 1;
  if(vt_closed(tls))
    return 0;
  return WiFiClient::connected();
}

/*------------------------------------------------------------ STARTTLS */
// this connection, plain until now, made TLS in place: VT_OK or VT_E_*
int WiFiClientNode::startTls()
{
  if((host == null) || serverClient || (clientPtr == null) || (port <= 0)
  || ((flagsBitmap & FLAG_SECURE) == FLAG_SECURE) || !isConnected())
    return VT_E_STATE;
  VTlsClient *t = new VTlsClient();
  if(t == null)
    return VT_E_MEMORY;
  int r = t->startTls(clientPtr, host);
  delete clientPtr;     // (its socket is t's now, and the node's copy's)
  clientPtr = t;        // (failed: closed; the X16 sees NO CARRIER)
  if(r == VT_OK)
    flagsBitmap |= FLAG_SECURE;
  return r;
}

/*------------------------------------------------------------ the command */
// "TLS ERROR <code> <text>" when the connection attempt since seq failed in
// its TLS (not printed with Q1 or numeric responses)
void ZCommand::vtlsReportFailure(uint32_t seq)
{
  int code;
  portENTER_CRITICAL(&vtlsMux);
  code = (vtlsSeq != seq) ? vtlsLastCode : VT_OK;
  portEXIT_CRITICAL(&vtlsMux);
  if((code >= VT_E_HANDSHAKE) && !suppressResponses && !numericResponses)
  {
    serial.printf("TLS ERROR %d %s", code, vt_error_text(code));
    serial.prints(EOLN);
  }
}

ZResult ZCommand::doVtlsCommand(uint8_t *vbuf, int vlen)
{
  int arg = 0;
  switch(vt_parse_cmd((const char *)vbuf, vlen, &arg))
  {
    case VT_CMD_QUERY:
    {
      int code;
      char host[sizeof vtlsLastHost];
      bool dates, verify, once;
      portENTER_CRITICAL(&vtlsMux);
      code = vtlsLastCode;
      memcpy(host, vtlsLastHost, sizeof host);
      dates = vtlsLastDates;
      verify = vtlsLastVerify;
      once = vtlsLastOnce;
      portEXIT_CRITICAL(&vtlsMux);
      serial.printf("VTLS %s VERIFY=%d CLOCK=%d ROOTS=%d %s STARTTLS%s", VT_VERSION_S, vtlsVerify ? 1 : 0,
                    vt_clock_known(vtlsNow()) ? 1 : 0, vt_roots_count, vt_roots_date, vtlsNextOff ? " NEXT0" : "");
      serial.prints(EOLN);
      if(code < 0)
        serial.prints("LAST 0 - no TLS connection yet");
      else
      if(code != VT_OK)
        serial.printf("LAST %d %s %s", code, host, vt_error_text(code));
      else
        serial.printf("LAST 0 %s OK%s", host, once ? ", not checked (one connection)"
                      : (!verify ? ", not checked" : (dates ? "" : ", dates not checked")));
      serial.prints(EOLN);
      return ZOK;
    }
    case VT_CMD_SET:
      vtlsVerify = (arg != 0);
      return ZOK;
    case VT_CMD_NEXT:
      vtlsNextOff = (arg == 0);
      return ZOK;
    case VT_CMD_START:
    {
      WiFiClientNode *c = current;
      if(arg > 0)
      {
        c = conns;
        while((c != null) && (c->id != arg))
          c = c->next;
      }
      int r = VT_E_STATE;
      if(c != null)
      {
        vtlsArmOnce(true);
        r = c->startTls();
        vtlsDisarm();
      }
      if(r == VT_OK)
        return ZOK;
      if(!suppressResponses && !numericResponses)
      {
        serial.printf("TLS ERROR %d %s", r, vt_error_text(r));
        serial.prints(EOLN);
      }
      return ZERROR;
    }
    default:
      return ZERROR;
  }
}
#endif
