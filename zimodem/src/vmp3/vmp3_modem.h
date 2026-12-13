/* vmp3: what the modem's AT+VMP3 and its PC stand-in (host/vmp3.c) share.
   MIT licence (see LICENSE.vpic). */
#ifndef VMP3_MODEM_H
#define VMP3_MODEM_H

/* AT+VMP3? and AT+VMP3"?:0" */
#define VM_MODEM_IDENT "VMP3 " VM_VERSION_S " MP3 ICY PLS M3U IMA4 PCM8"

/* the reply's ring in the modem: what is made ahead of the X16's reading
   (16 KB: 2 s of IMA4 at 16 kHz, 4 s at 8 kHz) */
#define VM_MODEM_RING 16384
/* the heap left after the session's own (the TLS session's 40 KB is in it) */
#define VM_MODEM_RESERVE (48UL * 1024)

#endif
