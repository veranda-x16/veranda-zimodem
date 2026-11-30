/* vpic: BMP (Windows' 1, 4, 8, 16, 24 and 32 bits a pixel, BI_RGB and
   BI_BITFIELDS, top-down or bottom-up; OS/2's 12-byte header). RLE is
   refused (VP_E_UNSUP). The file is in memory, so its rows are read in
   the order the pipeline wants them.
   MIT licence (see LICENSE.vpic). */
#include "vp_int.h"

typedef struct {
    size_t off;
    int bpp, topdown, core, alpha;
    const uint8_t *pal;
    int npal, pstep;
    uint32_t mask[4];
    size_t stride;
} bmp_st;

static int shift_of(uint32_t m)
{
    int s = 0;
    if (!m)
        return 0;
    while (!(m & 1)) {
        m >>= 1;
        ++s;
    }
    return s;
}

static int bits_of(uint32_t m)
{
    int n = 0;
    m >>= shift_of(m);
    while (m & 1) {
        m >>= 1;
        ++n;
    }
    return n;
}

static unsigned chan(uint32_t v, uint32_t m)
{
    int s = shift_of(m), n = bits_of(m);
    uint32_t x;
    if (!m || !n)
        return 0;
    x = (v & m) >> s;
    if (n >= 8)
        return (unsigned)(x >> (n - 8));
    return (unsigned)((x * 255 + ((1u << n) - 1) / 2) / ((1u << n) - 1));
}

static int bmp_run(vp_src *s, vp_row_fn row, void *ctx)
{
    bmp_st *b = (bmp_st *)s->st;
    uint8_t *rgb = (uint8_t *)vp_alloc(s->mem, (size_t)s->w * 3);
    int y, x, r = 0;
    if (!rgb)
        return VP_E_NOMEM;
    for (y = 0; y < s->h && !r; ++y) {
        int fy = b->topdown ? y : s->h - 1 - y;
        const uint8_t *p = s->in + b->off + (size_t)fy * b->stride;
        for (x = 0; x < s->w; ++x) {
            unsigned R, G, B, A = 255;
            uint8_t *o = rgb + x * 3;
            if (b->bpp <= 8) {
                int sh = 8 - b->bpp - (x * b->bpp) % 8;
                unsigned i = (p[(x * b->bpp) / 8] >> sh) & ((1u << b->bpp) - 1);
                const uint8_t *c = i < (unsigned)b->npal ? b->pal + i * b->pstep : NULL;
                B = c ? c[0] : 0;
                G = c ? c[1] : 0;
                R = c ? c[2] : 0;
            } else if (b->bpp == 24) {
                B = p[x * 3];
                G = p[x * 3 + 1];
                R = p[x * 3 + 2];
            } else {
                uint32_t v = b->bpp == 16 ? vp_le16(p + x * 2) : vp_le32(p + x * 4);
                R = chan(v, b->mask[0]);
                G = chan(v, b->mask[1]);
                B = chan(v, b->mask[2]);
                if (b->alpha)
                    A = chan(v, b->mask[3]);
            }
            if (A != 255) {
                o[0] = vp_over(R, A, s->bg[0]);
                o[1] = vp_over(G, A, s->bg[1]);
                o[2] = vp_over(B, A, s->bg[2]);
            } else {
                o[0] = (uint8_t)R;
                o[1] = (uint8_t)G;
                o[2] = (uint8_t)B;
            }
        }
        r = row(ctx, y, 0, 1, s->w, rgb);
    }
    vp_free(s->mem, rgb);
    return r;
}

static void bmp_close(vp_src *s)
{
    vp_free(s->mem, s->st);
    s->st = NULL;
}

int vp_bmp_open(vp_src *s)
{
    const uint8_t *p = s->in;
    bmp_st *b = (bmp_st *)vp_alloc(s->mem, sizeof *b);
    uint32_t hs, comp = 0, clr = 0;
    int32_t h;
    s->close = bmp_close;
    if (!b)
        return VP_E_NOMEM;
    s->st = b;
    b->off = vp_le32(p + 10);
    hs = vp_le32(p + 14);
    if (hs == 12) {
        b->core = 1;
        s->w = (int)vp_le16(p + 18);
        h = (int16_t)vp_le16(p + 20);
        b->bpp = (int)vp_le16(p + 24);
    } else if (hs >= 40 && s->n >= 14 + 40) {
        s->w = (int)(int32_t)vp_le32(p + 18);
        h = (int32_t)vp_le32(p + 22);
        b->bpp = (int)vp_le16(p + 28);
        comp = vp_le32(p + 30);
        clr = vp_le32(p + 46);
    } else
        return VP_E_DAMAGED;
    if (s->w <= 0 || h == 0)
        return VP_E_DAMAGED;
    b->topdown = h < 0;
    s->h = h < 0 ? -h : h;
    if (s->w > VP_MAXDIM || s->h > VP_MAXDIM)
        return VP_E_DIMS;
    if (comp == 1 || comp == 2 || comp == 4 || comp == 5)
        return VP_E_UNSUP;      /* (RLE8, RLE4, JPEG, PNG inside) */
    if (comp != 0 && comp != 3 && comp != 6)
        return VP_E_UNSUP;
    if (b->bpp != 1 && b->bpp != 2 && b->bpp != 4 && b->bpp != 8 && b->bpp != 16 && b->bpp != 24 && b->bpp != 32)
        return VP_E_UNSUP;
    b->stride = (((size_t)s->w * b->bpp + 31) / 32) * 4;
    if (b->off > s->n || b->stride * s->h > s->n - b->off)
        return VP_E_DAMAGED;
    if (b->bpp <= 8) {
        b->pstep = b->core ? 3 : 4;
        b->pal = p + 14 + hs;
        b->npal = clr ? (int)clr : 1 << b->bpp;
        if (b->npal > 256)
            b->npal = 256;
        if (b->pal + (size_t)b->npal * b->pstep > s->in + b->off)
            b->npal = (int)((s->in + b->off - b->pal) / b->pstep);
        if (b->npal < 0)
            b->npal = 0;
    } else if (b->bpp == 16 || b->bpp == 32) {
        if (comp == 3 || comp == 6) {
            const uint8_t *m = hs >= 52 ? p + 54 : p + 14 + hs;   /* (V2+: in the header; else after it) */
            if (hs >= 52 || m + 12 <= s->in + s->n) {
                b->mask[0] = vp_le32(m);
                b->mask[1] = vp_le32(m + 4);
                b->mask[2] = vp_le32(m + 8);
            }
            if (hs >= 56 || comp == 6) {
                b->mask[3] = vp_le32(m + 12);
                b->alpha = b->mask[3] != 0;
            }
        } else if (b->bpp == 16) {
            b->mask[0] = 0x7C00;
            b->mask[1] = 0x03E0;
            b->mask[2] = 0x001F;
        } else {
            b->mask[0] = 0xFF0000;
            b->mask[1] = 0xFF00;
            b->mask[2] = 0xFF;
        }
    }
    if (b->alpha)
        s->flags |= VP_F_ALPHA;
    s->run = bmp_run;
    return 0;
}
