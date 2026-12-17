/* vmp3: what the modem's AT+VMP3 and its PC stand-in (host/vmp3.c) share.
   MIT licence (see LICENSE.vpic). */
#ifndef VMP3_MODEM_H
#define VMP3_MODEM_H

/* AT+VMP3? and AT+VMP3"?:0"; (1.1) LINK and the fastest serial rate
   AT+VMP3=<rate> takes: how a program knows the fast link is there;
   (1.2) PCM16: format 3 taken; RATE128: VERA's rates up to 128 (48,828 Hz)
   taken for every format. LINK stays last, so a program looking for
   "LINK " or the line's end finds it as before */
#define VM_MODEM_MAXBAUD 921600
#define VM_MODEM_IDENT "VMP3 " VM_VERSION_S " MP3 ICY PLS M3U IMA4 PCM8 PCM16 RATE128 LINK 921600"

/* the reply's ring in the modem: what is made ahead of the X16's reading
   (16 KB: 2 s of IMA4 at 16 kHz, 4 s at 8 kHz; 0.17 s of PCM16 at 48 kHz:
   the X16's own buffer, not this, rides out the network) */
#define VM_MODEM_RING 16384
/* the heap left after the session's own (the TLS session's 40 KB is in it) */
#define VM_MODEM_RESERVE (48UL * 1024)

#endif
