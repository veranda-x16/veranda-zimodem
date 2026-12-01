/*
   Veranda: AT+VCHIP, chip music made ready for the Commander X16 by the
   modem (zvchip.ino; the command's description: ../VCHIP.md).

   Licensed under the Apache License, Version 2.0 (as Zimodem); the
   conversion (src/vchip) under the MIT licence.
*/
#ifndef ZIMODEM_ZVCHIP
#define ZIMODEM_ZVCHIP
#include "src/vchip/vchip.h"
#include "src/vchip/vchip_modem.h"

// one song at a time: its request, the work's state, the reply's ring
class VchipJob;

// the last ZIP's cache (src/vchip) let go when no song is being made (for
// AT+VPIC, which wants the memory)
void vchipCacheDrop();

// the client a node of AT+VCHIP holds: its URL written to it (ATT), its
// reply read from it (the packets) as it is made, then closed (NO CARRIER)
class VchipClient : public WiFiClient
{
  private:
    VchipJob *job;
  public:
    VchipClient(VchipJob *j);
    ~VchipClient();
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
