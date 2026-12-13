/*
   Veranda Zimodem 1.2: AT+VFILE, file sharing between a PC on the network
   and the Commander X16's SD card (zvfile.ino; the description:
   ../FILES.md). The modem runs a small web server while the X16's program
   (Veranda File Share) asks for its requests over the serial line in
   frames and does the card's work.

   Licensed under the Apache License, Version 2.0 (as Zimodem); the core
   (src/vfile) under the MIT licence.
*/
#ifndef ZIMODEM_ZVFILE
#define ZIMODEM_ZVFILE
#include "src/vfile/vfile.h"

#define VFILE_MAXBAUD 921600      // the most AT+VFILE= takes (the X16's UART: 14.7456 MHz / 16)
#define VFILE_SWITCH_MS 20        // after OK has left: the new rate

class ZVfileMode : public ZMode
{
  private:
    int phase = 0;                // 0 OK to send, then the new rate; 1 the session
    uint32_t newBaud = 0, oldBaud = 0;
    unsigned port = 80;
    void back();
  public:
    bool start(uint32_t baud, unsigned port);
    void serialIncoming();
    void loop();
};
#endif
