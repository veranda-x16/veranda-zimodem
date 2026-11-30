/* vpic: a picture made ready for the Commander X16's tile mode (Veranda
   Web's pictures), by the Wi-Fi modem's ESP32 instead of the X16.

   Portable C99, no Arduino: the same code runs in the modem (Zimodem's
   AT+VPIC, zvpic.ino) and on a PC (host/vpic.c: the tests, and the
   Veranda gates' modem stand-in), so both give the same bytes.

   A picture file (GIF's first frame, JPEG baseline or progressive, PNG
   with or without Adam7, BMP) in memory -> decoded a row at a time ->
   made smaller to fit a box (the mean of the source pixels each output
   pixel covers: an area average; never larger) -> its colours: when it
   has `ncol` or fewer (rounded to the X16's 12-bit colours) exactly
   those, else median cut to `ncol` and Floyd-Steinberg diffusion -> 4 bpp
   8x8 tiles, the X16's tile mode's layout. The picture is decoded twice
   (the first pass counts its colours, the second makes its pixels), so
   only a few rows are ever held: no PSRAM is needed.

   The reply (VP_HDR bytes, then the tiles, then a CRC-32):
     0  'V' 'P'
     2  VP_VERSION
     3  status: VP_OK or VP_E_*
     4  kind: VP_K_* (0 not known)
     5  flags: VP_F_*
     6  source width, 8 source height     (16 bits, low byte first)
     10 width shown, 12 height shown
     14 tiles across, 15 tiles down       (tw = (width + 7) / 8, th the same)
     16 colours used (1-15)
     17 0
     18 the HTTP status (0: none asked: a file)
     20 the file's bytes                  (32 bits)
     24 the tiles' bytes: tw * th * 32    (0 when status is not VP_OK)
     28 detail (VP_E_*: which limit; 16 bits), 30 0
     32 the palette: 15 colours, VERA's 12-bit, 2 bytes each (G << 4 | B,
        then R): the X16's palette entries 1-15 of the picture's row
        (entry 0 is the page's paper)
     62 the tiles, tile row by tile row from the top, each tile row's tiles
        left to right, each tile 32 bytes: its 8 pixel rows of 4 bytes, the
        first pixel in the high nibble. A pixel is 1-15 (its palette entry);
        0 outside the picture (the last tiles' right and bottom edges)
     62 + tiles: CRC-32 (zlib's) of every byte before it, low byte first

   (1.1) A request with an eighth field ("...,R,9": 9 palettes; T8's
   margin) or of form T8 has a reply of form 2 (../../../VPIC.md): version
   2, offset 30 the form (4, 8), 17 the palettes used (T4), 24 the bytes
   between the header and the CRC; T4: the other palettes (30 bytes each),
   each tile's palette (a byte a tile), the tiles; T8: the colours (2
   bytes each), the box's pixels (a byte each: the X16's entry 16 for
   colour 0, 20 + c for colour c).

   MIT licence (see LICENSE.vpic). */
#ifndef VPIC_H
#define VPIC_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VP_VERSION   1          /* a 1.0 request's reply */
#define VP_VERSION2  2          /* (1.1) a reply to a request with an eighth field, or of form T8 */
#define VP_VERSION_S "1.1"
#define VP_MAXPAL    15         /* (1.1) T4: palettes at most */
#define VP_MAXCOL8   236        /* (1.1) T8: colours at most (the X16's entries 16 and 21-255) */
#define VP_HDR       62
#define VP_MAXDIM    16384      /* a source's width or height at most */
#define VP_MAXBOX    2040       /* a box's width or height at most (tw, th fit a byte) */

/* status */
#define VP_OK        0
#define VP_E_HTTP    1          /* the server's status was not 200 (field 18) */
#define VP_E_NET     2          /* no connection, a name not found, the connection lost */
#define VP_E_FILEBIG 3          /* the file is larger than the modem can hold (detail: KB) */
#define VP_E_FORMAT  4          /* not a picture this knows */
#define VP_E_UNSUP   5          /* a kind it can't decode (CMYK or arithmetic JPEG, RLE BMP...) */
#define VP_E_DAMAGED 6          /* the file is damaged or cut short */
#define VP_E_NOMEM   7          /* not enough memory for this picture (detail: KB wanted) */
#define VP_E_TILES   8          /* more tiles than allowed (fit R); the sizes are given */
#define VP_E_DIMS    9          /* larger than VP_MAXDIM pixels */
#define VP_E_ARGS    10         /* the request's numbers make no sense */
#define VP_E_TIMEOUT 11         /* the server stopped sending */
#define VP_E_BUSY    12         /* another picture is being made */
#define VP_E_CANCEL  13         /* stopped (ATH) */

/* kind */
#define VP_K_GIF  1
#define VP_K_JPEG 2
#define VP_K_PNG  3
#define VP_K_BMP  4

/* flags */
#define VP_F_INTERLACED 1       /* progressive JPEG, Adam7 PNG, interlaced GIF */
#define VP_F_EXACT      2       /* its own colours (ncol or fewer): no diffusion */
#define VP_F_ALPHA      4       /* it had transparency (made over bg) */

typedef struct {
    int maxw, maxh;             /* the box (maxh 0: no limit) */
    int maxtiles;               /* 0: no limit */
    int shrink;                 /* more tiles than maxtiles: 1 made smaller (by 15/16 until they fit), 0 VP_E_TILES */
    int ncol;                   /* colours, 1-15 (T8: 1-236) */
    unsigned bg;                /* 12-bit RGB ($RGB) under transparent pixels */
    int form;                   /* (1.1) 4: T4, 8 bpp tiles; 8: T8, one byte a pixel, the whole box */
    int npal;                   /* (1.1) T4: palettes, 1-15 (1: one, as 1.0) */
    unsigned margin;            /* (1.1) T8: 12-bit RGB of the box outside the picture */
    int v2;                     /* (1.1) the reply's form 2 (an eighth field, or T8) */
    size_t mem_limit;           /* bytes the conversion may allocate (0: no limit) */
    volatile int *cancel;       /* non-zero: stop (VP_E_CANCEL); may be NULL */
} vp_params;

/* the reply's bytes as they are made: 0 to go on, else stop */
typedef int (*vp_out_fn)(void *ctx, const uint8_t *p, size_t n);

/* the numbers of the request ("368,0,912,15,T4,FFF,R"; 1.1: "368,512,912,15,T4,FFF,R,9",
   "320,240,0,236,T8,FFF,S,223"): 0, else VP_E_ARGS */
int vp_parse_params(const char *s, vp_params *p);

/* the picture in (n bytes) converted, the reply given to out: its status.
   http_status and file_bytes are copied into the header. */
int vp_convert(const uint8_t *in, size_t n, const vp_params *p, unsigned http_status, vp_out_fn out, void *ctx);

/* a reply with only a status (an error before there is a picture) */
int vp_error_reply(int status, unsigned http_status, uint32_t file_bytes, unsigned detail, vp_out_fn out, void *ctx);
/* (1.1) the same in the request's form (p->v2: version 2) */
int vp_error_reply_p(const vp_params *p, int status, unsigned http_status, uint32_t file_bytes, unsigned detail,
                     vp_out_fn out, void *ctx);

/* the size shown for a source of sw x sh (Veranda Web's pic.c fit()); 0, or VP_E_TILES */
int vp_fit(int sw, int sh, const vp_params *p, int *ow, int *oh);

/* the file's kind by its first bytes (VP_K_*, 0 none) */
int vp_sniff(const uint8_t *in, size_t n);

/* zlib's CRC-32, continued from crc (0 at the start) */
uint32_t vp_crc32(uint32_t crc, const uint8_t *p, size_t n);

/* (tests) decoded and made smaller only: each row's RGB to cb */
int vp_scaled(const uint8_t *in, size_t n, const vp_params *p, int *ow, int *oh,
              void (*cb)(void *ctx, int y, int w, const uint8_t *rgb), void *ctx);

/* (measurements) the most the last vp_convert held at once, in bytes */
extern size_t vp_peak;

#ifdef __cplusplus
}
#endif
#endif
