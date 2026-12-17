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
#include "src/vmp3/vmlink.h"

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

#define VMP3_SWITCH_MS 20         // after OK has left: the new rate

// (VMP3 1.1) AT+VMP3=<rate>: the fast link's mode (src/vmp3/vmlink.h), as
// AT+VFILE's: the X16 asks, the modem answers, at the new serial rate
class ZVmp3Mode : public ZMode
{
  private:
    int phase = 0;                // 0 OK to send, then the new rate; 1 the session
    uint32_t newBaud = 0, oldBaud = 0;
    void back();
  public:
    bool start(uint32_t baud);
    void serialIncoming();
    void loop();
};
#endif
