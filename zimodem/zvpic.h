/*
   Veranda: AT+VPIC, a picture made ready for the Commander X16 by the
   modem (zvpic.ino; the command's description: ../VPIC.md).

   Licensed under the Apache License, Version 2.0 (as Zimodem); the
   conversion (src/vpic) under the MIT licence.
*/
#ifndef ZIMODEM_ZVPIC
#define ZIMODEM_ZVPIC
#include "src/vpic/vpic.h"
#include "src/vpic/vpic_modem.h"

// one picture at a time: its request, the work's state, the reply's ring
class VpicJob;

// the client a node of AT+VPIC holds: its URL written to it (ATT), its
// reply read from it (the packets), then closed (NO CARRIER)
class VpicClient : public WiFiClient
{
  private:
    VpicJob *job;
  public:
    VpicClient(VpicJob *j);
    ~VpicClient();
    int connect(IPAddress ip, uint16_t port) { return 0; }
    int connect(const char *host, uint16_t port) { return 0; }
    size_t write(uint8_t c);
    size_t write(const uint8_t *buf, size_t size);
    int available();
    int read();
    int read(uint8_t *buf, size_t size);
    int peek();
    void flush() {}
    void stop();
    uint8_t connected();
    operator bool() { return connected(); }
};
#endif
