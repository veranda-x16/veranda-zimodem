/* vpic: what the modem's AT+VPIC and its PC stand-in (host/vpic.c)
   share: the identify line, the request's headers, the memory a picture
   may have. MIT licence (see LICENSE.vpic). */
#ifndef VPIC_MODEM_H
#define VPIC_MODEM_H

/* AT+VPIC? and AT+VPIC"?:0" */
#define VP_MODEM_IDENT "VPIC " VP_VERSION_S " GIF JPEG PNG BMP T4 T8"

/* after "GET <path> HTTP/1.1" and "Host:" */
#define VP_MODEM_HEADERS \
    "User-Agent: VerandaWeb/1.0 (Commander X16; pictures by the modem)\r\n" \
    "Accept: image/gif, image/jpeg, image/png, image/bmp\r\n" \
    "Accept-Encoding: identity\r\n" \
    "Connection: close\r\n"

/* the largest file held (bytes); the firmware also keeps it under what
   the heap has free (zvpic.ino) */
#define VP_MODEM_FILEMAX (96UL * 1024)
/* the memory for a picture: its file and the conversion together (the
   conversion has what the file leaves). The firmware: at most this, and
   at most what the heap has free less VP_MODEM_RESERVE (an ESP32 with no
   PSRAM, connected to Wi-Fi, has about 200 KB free) */
#define VP_MODEM_POOL (168UL * 1024)
#define VP_MODEM_RESERVE (24UL * 1024)

/* the URL's length at most */
#define VP_MODEM_URLMAX 1024

#endif
