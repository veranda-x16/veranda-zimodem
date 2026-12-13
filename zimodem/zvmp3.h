/*
   Veranda: AT+VMP3, internet radio made ready for the Commander X16 by the
   modem (zvmp3.ino; the command's description: ../MP3.md).

   Licensed under the Apache License, Version 2.0 (as Zimodem); the
   decoding and conversion (src/vmp3) under the MIT licence, minimp3
   (src/vmp3/minimp3) CC0.
*/
#ifndef ZIMODEM_ZVMP3
#define ZIMODEM_ZVMP3
#include "src/vmp3/vmp3.h"
#include "src/vmp3/vmp3_modem.h"

// one stream at a time: its request, the work's state, the reply's ring
class Vmp3Job;

// the client a node of AT+VMP3 holds: its URL written to it (ATT), its
// reply read from it (the packets) as it is made, then closed (NO CARRIER)
class Vmp3Client : public WiFiClient
{
  private:
    Vmp3Job *job;
  public:
    Vmp3Client(Vmp3Job *j);
    ~Vmp3Client();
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
