/* vchip: chip music made ready for the Commander X16 (Veranda Radio), by
   the Wi-Fi modem's ESP32: a VGM or VGZ (YM2151, SN76489), a ZSM, or one
   track of a ZIP of them, as ZSM's commands for the X16's own YM2151 and
   VERA PSG, retimed to the X16's tick (../../../VCHIP.md).

   Portable C99, integers only, no Arduino: the same code runs in the
   modem (Zimodem's AT+VCHIP, zvchip.ino) and on a PC (host/vchip.c: the
   tests, the Veranda gates' modem stand-in), so both give the same bytes.

   MIT licence (see LICENSE.vpic). */
#ifndef VCHIP_H
#define VCHIP_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VC_VERSION   1
#define VC_VERSION_S "1.0"
#define VC_HDR       32
#define VC_TAGMAX    63         /* a tag's bytes at most */

/* status (the reply's offset 3) */
#define VC_OK        0
#define VC_E_HTTP    1          /* the server's status was not 200 or 206 (offset 28) */
#define VC_E_NET     2
#define VC_E_FILEBIG 3          /* larger than the modem holds (detail: KB) */
#define VC_E_FORMAT  4          /* not VGM, VGZ, ZSM or ZIP */
#define VC_E_NOCHIP  5          /* nothing it can play (no YM2151, no SN76489; a ZIP entry's method) */
#define VC_E_DAMAGED 6
#define VC_E_NOMEM   7          /* (detail: KB wanted) */
#define VC_E_NOTRACK 8          /* the ZIP has fewer tracks */
#define VC_E_ARGS    9
#define VC_E_TIMEOUT 11
#define VC_E_CANCEL  13

/* kind (offset 4) */
#define VC_K_VGM  1
#define VC_K_VGZ  2
#define VC_K_ZSM  3
#define VC_K_ZIP  0x40

/* chips (offset 5) */
#define VC_C_YM     0x01
#define VC_C_SN     0x02
#define VC_C_OTHER  0x10
#define VC_C_SECOND 0x20
#define VC_C_PCM    0x40

typedef struct {
    unsigned rate;              /* centi-Hz, 1000-24000 */
    int loops;                  /* 0-255 (0: for ever) */
    int track;                  /* in a ZIP: 1-255 (0 is 1) */
    size_t filemax;             /* the most a file (or a ZIP's entry) may be (0: VC_MODEM_FILEMAX) */
    size_t cachemax;            /* the most the ZIP cache keeps between songs: a pack's central
                                   directory and its next track's entry (0: VC_ZIP_CACHEMAX; 1:
                                   only the pack's size and its server's ways) */
    volatile int *cancel;       /* non-zero: stop (VC_E_CANCEL); may be NULL */
} vc_params;

/* the reply's bytes as they are made (may wait: the modem's ring): 0 to go on, else stop */
typedef int (*vc_out_fn)(void *ctx, const uint8_t *p, size_t n);

/* an HTTP answer's body, given to the library as it comes */
typedef struct vc_sink vc_sink;
struct vc_sink {
    /* the answer's head: its status, partial (206), the file's whole size
       (Content-Range's, else Content-Length's; -1 not known): 0 read the
       body, 1 not wanted (close) */
    int (*begin)(vc_sink *s, unsigned status, int partial, long total);
    /* body bytes: 0 more, 1 enough (close), else a VC_E_* */
    int (*data)(vc_sink *s, const uint8_t *p, size_t n);
};

/* one GET of url (redirects followed), with "Range: <range>" when range is
   not NULL ("bytes=-8192"); the answer to the sink: 0, or VC_E_NET,
   VC_E_TIMEOUT, VC_E_CANCEL, or the sink's error */
typedef int (*vc_get_fn)(void *ctx, const char *url, const char *range, vc_sink *sink);

/* "rate,loops,track": 0, else VC_E_ARGS */
int vc_parse_params(const char *s, vc_params *p);

/* the song at url: fetched (a ZIP's one track by Range), converted, the
   reply to out: its status. A ZIP's facts are kept for the next song of
   the same URL (its size, its server's ways, its central directory, the
   next track's entry when it came with this one's: vc_cache_*) */
int vc_play_url(const char *url, const vc_params *p, vc_get_fn get, void *gctx, vc_out_fn out, void *octx);

/* the ZIP cache: all of it let go; what url's track does not need let go
   (another URL: all; another track: the next track's entry); its bytes */
void vc_cache_free(void);
void vc_cache_trim(const char *url, int track);
size_t vc_cache_held(void);

/* a file in memory (a VGM, VGZ, ZSM or ZIP): name its file name for the
   tags, http the HTTP status for the header */
int vc_play_mem(const uint8_t *in, size_t n, const char *name, unsigned http, const vc_params *p,
                vc_out_fn out, void *octx);

/* a reply with a status only */
int vc_error_reply(const vc_params *p, int status, unsigned http, uint32_t detail, vc_out_fn out, void *octx);

/* the pitch's correction for a YM2151 clock: round(768 x log2(clock / 3,579,545)) */
int vc_ym_delta(uint32_t clock);

/* (measurements) the most the last conversion held at once */
extern size_t vc_peak;

#ifdef __cplusplus
}
#endif
#endif
