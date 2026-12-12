/*
   Veranda Zimodem 1.1: TLS with the server's certificate checked, for
   every TLS connection of the modem (ATCS, ATDS, the web and gopher
   fetches, AT+VPIC, AT+VCHIP), STARTTLS on a plain connection, and
   AT+VTLS (zvtls.ino; the description: ../TLS.md).

   Licensed under the Apache License, Version 2.0 (as Zimodem); the TLS
   itself (src/vtls) under the MIT licence.
*/
#ifndef ZIMODEM_ZVTLS
#define ZIMODEM_ZVTLS
#include <WiFi.h>
#include "src/vtls/vtls.h"

#define VTLS_SETTINGS_FILE "/zveranda.txt"  // "tlsverify=0|1" (AT&W)
#define VTLS_CONNECT_MS   10000   // the TCP connection
#define VTLS_HANDSHAKE_MS 20000   // the TLS handshake
#define VTLS_WRITE_MS     15000   // a write
#define VTLS_CLOCK_WAIT_MS 4000   // the first connection's wait for the clock (SNTP)

static bool vtlsVerify = true;    // AT+VTLS=1 (the default), AT+VTLS=0
static bool vtlsNextOff = false;  // AT+VTLS=NEXT0: the next ATCS/ATDS/STARTTLS not checked (never saved)

// a TLS connection: the socket is the WiFiClient's own (a plain one until
// startTls, or made by connect), the TLS on it src/vtls's
class VTlsClient : public WiFiClient
{
  private:
    vt_conn *tls = NULL;
    String name;              // what the certificate must be for (the name dialled)
    bool nameFixed = false;   // (setTlsName: an FTP data connection, dialled by its IP)
    bool once = false;        // (AT+VTLS=NEXT0: this one connection not checked)
    int handshake();
  public:
    VTlsClient();
    VTlsClient(const VTlsClient &) = delete;
    VTlsClient &operator=(const VTlsClient &) = delete;
    ~VTlsClient();
    void setTlsName(const char *n);
    const char *tlsName() { return name.c_str(); }
    int startTls(WiFiClient *plain, const char *host); // VT_OK or VT_E_*
    int plainSend(const unsigned char *buf, size_t n);
    int plainRecv(unsigned char *buf, size_t n);

    int connect(IPAddress ip, uint16_t port);
    int connect(IPAddress ip, uint16_t port, int32_t timeout);
    int connect(const char *host, uint16_t port);
    int connect(const char *host, uint16_t port, int32_t timeout);
    size_t write(uint8_t c);
    size_t write(const uint8_t *buf, size_t size);
    int available();
    int read();
    int read(uint8_t *buf, size_t size);
    int peek();
    void flush() {}           // (WiFiClient's would throw the TLS records away)
    void stop();
    uint8_t connected();
    operator bool() { return connected(); }
    using Print::write;
};

void vtlsStartClock();
void vtlsLoadSettings();
bool vtlsSaveSettings();
uint32_t vtlsSeqNow();
bool vtlsArmOnce(bool tls);
void vtlsDisarm();
#endif
