/* vpic's insides: the memory it holds, the decoders' common face.
   MIT licence (see LICENSE.vpic). */
#ifndef VP_INT_H
#define VP_INT_H
#include "vpic.h"
#include <setjmp.h>
#include <string.h>

/* memory: counted against the request's limit */
typedef struct {
    size_t limit, used, peak, want;
} vp_mem;
void *vp_alloc(vp_mem *m, size_t n);            /* zeroed; NULL when over the limit */
void vp_free(vp_mem *m, void *p);

/* a decoder's rows: n pixels (RGB, 3 bytes each) of row y, at x0, x0 + dx,
   x0 + 2 dx ... (dx 1 and x0 0: a whole row). Rows come in order from the
   top unless the source is interlaced. Return 0 to go on. */
typedef int (*vp_row_fn)(void *ctx, int y, int x0, int dx, int n, const uint8_t *rgb);

typedef struct vp_src vp_src;
struct vp_src {
    int kind, flags;
    int w, h;                   /* the picture's size */
    int dw, dh;                 /* the size its rows come at (a JPEG decoded smaller: its scale) */
    int interlaced;             /* rows out of order */
    const uint8_t *in;
    size_t n;
    vp_mem *mem;
    uint8_t bg[3];
    /* (JPEG) the reduction wanted before run: rows at w * k / 8 (k 1, 2, 4, 8) */
    int (*scale)(vp_src *s, int ow, int oh);
    /* the whole picture's rows to row(): 0, or VP_E_* */
    int (*run)(vp_src *s, vp_row_fn row, void *ctx);
    void (*close)(vp_src *s);
    void *st;                   /* the decoder's own */
    volatile int *cancel;
};

/* open: header read, s->w, s->h set: 0 or VP_E_* */
int vp_gif_open(vp_src *s);
int vp_jpeg_open(vp_src *s);
int vp_png_open(vp_src *s);
int vp_bmp_open(vp_src *s);

static inline unsigned vp_le16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static inline uint32_t vp_le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline unsigned vp_be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static inline uint32_t vp_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* alpha a (0-255) of colour v over b */
static inline uint8_t vp_over(unsigned v, unsigned a, unsigned b)
{
    return (uint8_t)((v * a + b * (255 - a) + 127) / 255);
}
#endif
