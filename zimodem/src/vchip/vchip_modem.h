/* vchip: what the modem's AT+VCHIP and its PC stand-in (host/vchip.c)
   share: the identify line, the requests' headers, the memory a song may
   have. MIT licence (see LICENSE.vpic). */
#ifndef VCHIP_MODEM_H
#define VCHIP_MODEM_H

/* AT+VCHIP? and AT+VCHIP"?:0" */
#define VC_MODEM_IDENT "VCHIP " VC_VERSION_S " VGM VGZ ZSM ZIP YM2151 SN76489"

/* after "GET <path> HTTP/1.1" and "Host:" (and before a Range:) */
#define VC_MODEM_HEADERS \
    "User-Agent: VerandaRadio/1.0 (Commander X16; chip music by the modem)\r\n" \
    "Accept-Encoding: identity\r\n" \
    "Connection: close\r\n"

/* the largest file (or ZIP entry) held; the firmware also keeps it under
   what the heap leaves (zvchip.ino) */
#define VC_MODEM_FILEMAX (112UL * 1024)
/* a gzip's inflating: tinfl's state and its 32 KB window (about) */
#define VC_MODEM_INFLATE (44UL * 1024)
#define VC_MODEM_RESERVE (24UL * 1024)
/* a ZIP's end asked first, and its central directory at most */
#define VC_ZIP_TAIL 8192
#define VC_ZIP_CDMAX (64UL * 1024)
/* the ZIP cache between songs at most (a pack's central directory and its
   next track's entry), and the most between a track's data and the next
   track's local header for the next to come with it */
#define VC_ZIP_CACHEMAX (40UL * 1024)
#define VC_ZIP_GAP 4096

/* the URL's length at most */
#define VC_MODEM_URLMAX 1024

#endif
