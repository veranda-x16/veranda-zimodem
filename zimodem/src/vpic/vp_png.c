/* vpic: PNG, every colour type and depth (1-16 bits), its palette and
   tRNS, Adam7 (its passes' pixels as they come: the pipeline bands them),
   alpha over the background. The zlib stream: miniz's tinfl (32 KB of
   window, about 11 KB of tables), fed IDAT by IDAT.
   MIT licence (see LICENSE.vpic). */
#include "vp_int.h"
#include "miniz/miniz.h"

typedef struct {
    int depth, ctype, lace;
    const uint8_t *plte;
    int nplte;
    const uint8_t *trns;
    int ntrns;
    int chans;
} png_st;

static const uint8_t a7x[7] = { 0, 4, 0, 2, 0, 1, 0 }, a7y[7] = { 0, 0, 4, 0, 2, 0, 1 };
static const uint8_t a7dx[7] = { 8, 8, 4, 4, 2, 2, 1 }, a7dy[7] = { 8, 8, 8, 4, 4, 2, 2 };

typedef struct {
    vp_src *s;
    png_st *g;
    vp_row_fn row;
    void *ctx;
    uint8_t *cur, *prev, *rgb;
    size_t rb;                  /* the pass's row bytes (no filter byte) */
    size_t have;                /* bytes of cur so far (with its filter byte) */
    int pass, py, pw, ph, bpp;
    int done;                   /* every pass's rows */
    int r;
} png_rows;

static void pass_begin(png_rows *o)
{
    png_st *g = o->g;
    for (;;) {
        if (!g->lace) {
            if (o->pass > 0) {
                o->done = 1;
                return;
            }
            o->pw = o->s->w;
            o->ph = o->s->h;
        } else {
            if (o->pass > 6) {
                o->done = 1;
                return;
            }
            o->pw = (o->s->w - a7x[o->pass] + a7dx[o->pass] - 1) / a7dx[o->pass];
            o->ph = (o->s->h - a7y[o->pass] + a7dy[o->pass] - 1) / a7dy[o->pass];
            if (o->s->w <= a7x[o->pass])
                o->pw = 0;
            if (o->s->h <= a7y[o->pass])
                o->ph = 0;
        }
        if (o->pw > 0 && o->ph > 0)
            break;
        o->pass++;
    }
    o->rb = ((size_t)o->pw * g->chans * g->depth + 7) / 8;
    o->py = 0;
    o->have = 0;
    memset(o->prev, 0, o->rb + 1);
}

static unsigned paeth(int a, int b, int c)
{
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc)
        return (unsigned)a;
    return (unsigned)(pb <= pc ? b : c);
}

static unsigned sample(const uint8_t *line, int i, int depth)
{
    if (depth == 8)
        return line[i];
    if (depth == 16)
        return (unsigned)line[2 * i] << 8 | line[2 * i + 1];
    return (line[(i * depth) >> 3] >> (8 - depth - ((i * depth) & 7))) & ((1u << depth) - 1);
}

static uint8_t to8(unsigned v, int depth)
{
    if (depth == 16)
        return (uint8_t)(v >> 8);
    if (depth == 8)
        return (uint8_t)v;
    return (uint8_t)(v * 255 / ((1u << depth) - 1));
}

static void line_done(png_rows *o)
{
    png_st *g = o->g;
    uint8_t *c = o->cur + 1, *p = o->prev + 1;
    size_t i, bpp = (size_t)o->bpp;
    int x, f = o->cur[0];
    vp_src *s = o->s;
    switch (f) {
    case 0: break;
    case 1: for (i = bpp; i < o->rb; ++i) c[i] = (uint8_t)(c[i] + c[i - bpp]); break;
    case 2: for (i = 0; i < o->rb; ++i) c[i] = (uint8_t)(c[i] + p[i]); break;
    case 3:
        for (i = 0; i < o->rb; ++i)
            c[i] = (uint8_t)(c[i] + (((i >= bpp ? c[i - bpp] : 0) + p[i]) >> 1));
        break;
    case 4:
        for (i = 0; i < o->rb; ++i)
            c[i] = (uint8_t)(c[i] + paeth(i >= bpp ? c[i - bpp] : 0, p[i], i >= bpp ? p[i - bpp] : 0));
        break;
    default:
        o->r = VP_E_DAMAGED;
        return;
    }
    for (x = 0; x < o->pw; ++x) {
        unsigned R, G, B, A = 255;
        uint8_t *d = o->rgb + x * 3;
        switch (g->ctype) {
        case 0: {
            unsigned v = sample(c, x, g->depth);
            R = G = B = to8(v, g->depth);
            if (g->ntrns >= 2 && v == vp_be16(g->trns))
                A = 0;
            break;
        }
        case 2: {
            unsigned r = sample(c, 3 * x, g->depth), gg = sample(c, 3 * x + 1, g->depth), b = sample(c, 3 * x + 2, g->depth);
            R = to8(r, g->depth);
            G = to8(gg, g->depth);
            B = to8(b, g->depth);
            if (g->ntrns >= 6 && r == vp_be16(g->trns) && gg == vp_be16(g->trns + 2) && b == vp_be16(g->trns + 4))
                A = 0;
            break;
        }
        case 3: {
            unsigned v = sample(c, x, g->depth);
            if ((int)v < g->nplte) {
                R = g->plte[v * 3];
                G = g->plte[v * 3 + 1];
                B = g->plte[v * 3 + 2];
            } else
                R = G = B = 0;
            if ((int)v < g->ntrns)
                A = g->trns[v];
            break;
        }
        case 4:
            R = G = B = to8(sample(c, 2 * x, g->depth), g->depth);
            A = to8(sample(c, 2 * x + 1, g->depth), g->depth);
            break;
        default:
            R = to8(sample(c, 4 * x, g->depth), g->depth);
            G = to8(sample(c, 4 * x + 1, g->depth), g->depth);
            B = to8(sample(c, 4 * x + 2, g->depth), g->depth);
            A = to8(sample(c, 4 * x + 3, g->depth), g->depth);
            break;
        }
        if (A != 255) {
            d[0] = vp_over(R, A, s->bg[0]);
            d[1] = vp_over(G, A, s->bg[1]);
            d[2] = vp_over(B, A, s->bg[2]);
        } else {
            d[0] = (uint8_t)R;
            d[1] = (uint8_t)G;
            d[2] = (uint8_t)B;
        }
    }
    if (g->lace)
        o->r = o->row(o->ctx, a7y[o->pass] + o->py * a7dy[o->pass], a7x[o->pass], a7dx[o->pass], o->pw, o->rgb);
    else
        o->r = o->row(o->ctx, o->py, 0, 1, o->pw, o->rgb);
    {
        uint8_t *t = o->prev;
        o->prev = o->cur;
        o->cur = t;
    }
    o->have = 0;
    if (++o->py == o->ph) {
        o->pass++;
        pass_begin(o);
    }
}

static void feed(png_rows *o, const uint8_t *b, size_t n)
{
    while (n && !o->done && !o->r) {
        size_t k = o->rb + 1 - o->have;
        if (k > n)
            k = n;
        memcpy(o->cur + o->have, b, k);
        o->have += k;
        b += k;
        n -= k;
        if (o->have == o->rb + 1)
            line_done(o);
    }
}

static int png_run(vp_src *s, vp_row_fn row, void *ctx)
{
    png_st *g = (png_st *)s->st;
    vp_mem *m = s->mem;
    size_t lmax = ((size_t)s->w * g->chans * g->depth + 7) / 8 + 1;
    tinfl_decompressor *z = (tinfl_decompressor *)vp_alloc(m, sizeof *z);
    uint8_t *dict = (uint8_t *)vp_alloc(m, TINFL_LZ_DICT_SIZE);
    png_rows o;
    const uint8_t *p = s->in + 8, *e = s->in + s->n;
    size_t dofs = 0;
    int r = 0, zend = 0;
    memset(&o, 0, sizeof o);
    o.cur = (uint8_t *)vp_alloc(m, lmax);
    o.prev = (uint8_t *)vp_alloc(m, lmax);
    o.rgb = (uint8_t *)vp_alloc(m, (size_t)s->w * 3);
    if (!z || !dict || !o.cur || !o.prev || !o.rgb) {
        r = VP_E_NOMEM;
        goto done;
    }
    o.s = s;
    o.g = g;
    o.row = row;
    o.ctx = ctx;
    o.bpp = (g->chans * g->depth + 7) / 8;
    pass_begin(&o);
    tinfl_init(z);
    while (p + 12 <= e && !zend && !o.done && !o.r) {
        uint32_t len = vp_be32(p);
        const uint8_t *d = p + 8;
        if (len > (size_t)(e - p) - 12) {
            len = (uint32_t)(e - p - 12);       /* (cut short: what there is) */
        }
        if (!memcmp(p + 4, "IDAT", 4)) {
            size_t left = len;
            const uint8_t *nx = d + len + 4;
            /* (more input: another IDAT follows) */
            int more = nx + 8 <= e && !memcmp(nx + 4, "IDAT", 4);
            while (!zend && !o.done && !o.r) {
                size_t in_n = left, out_n = TINFL_LZ_DICT_SIZE - dofs;
                tinfl_status st = tinfl_decompress(z, d, &in_n, dict, dict + dofs, &out_n,
                                                   TINFL_FLAG_PARSE_ZLIB_HEADER | (more ? TINFL_FLAG_HAS_MORE_INPUT : 0));
                d += in_n;
                left -= in_n;
                if (out_n)
                    feed(&o, dict + dofs, out_n);
                dofs = (dofs + out_n) & (TINFL_LZ_DICT_SIZE - 1);
                if (s->cancel && *s->cancel) {
                    r = VP_E_CANCEL;
                    goto done;
                }
                if (st == TINFL_STATUS_DONE || st == TINFL_STATUS_ADLER32_MISMATCH) {
                    zend = 1;
                    break;
                }
                if (st < 0) {
                    zend = 1;
                    if (!o.done)
                        r = VP_E_DAMAGED;
                    break;
                }
                if (st == TINFL_STATUS_NEEDS_MORE_INPUT && !left)
                    break;
                if (st == TINFL_STATUS_NEEDS_MORE_INPUT && !more && !left)
                    break;
            }
        } else if (!memcmp(p + 4, "IEND", 4))
            break;
        p += 12 + len;
    }
    if (o.r)
        r = o.r;
done:
    vp_free(m, z);
    vp_free(m, dict);
    vp_free(m, o.cur);
    vp_free(m, o.prev);
    vp_free(m, o.rgb);
    return r;
}

static void png_close(vp_src *s)
{
    vp_free(s->mem, s->st);
    s->st = NULL;
}

int vp_png_open(vp_src *s)
{
    png_st *g = (png_st *)vp_alloc(s->mem, sizeof *g);
    const uint8_t *p = s->in + 8, *e = s->in + s->n;
    s->close = png_close;
    if (!g)
        return VP_E_NOMEM;
    s->st = g;
    if (s->n < 33 || memcmp(p + 4, "IHDR", 4))
        return VP_E_DAMAGED;
    s->w = (int)vp_be32(p + 8) > 0 && vp_be32(p + 8) <= VP_MAXDIM ? (int)vp_be32(p + 8) : 0;
    s->h = (int)vp_be32(p + 12) > 0 && vp_be32(p + 12) <= VP_MAXDIM ? (int)vp_be32(p + 12) : 0;
    if (!s->w || !s->h)
        return VP_E_DIMS;
    g->depth = p[16];
    g->ctype = p[17];
    g->lace = p[20] == 1;
    if (p[18] || p[19] || p[20] > 1)
        return VP_E_UNSUP;
    switch (g->ctype) {
    case 0: g->chans = 1; if (g->depth != 1 && g->depth != 2 && g->depth != 4 && g->depth != 8 && g->depth != 16) return VP_E_DAMAGED; break;
    case 2: g->chans = 3; if (g->depth != 8 && g->depth != 16) return VP_E_DAMAGED; break;
    case 3: g->chans = 1; if (g->depth != 1 && g->depth != 2 && g->depth != 4 && g->depth != 8) return VP_E_DAMAGED; break;
    case 4: g->chans = 2; if (g->depth != 8 && g->depth != 16) return VP_E_DAMAGED; break;
    case 6: g->chans = 4; if (g->depth != 8 && g->depth != 16) return VP_E_DAMAGED; break;
    default: return VP_E_DAMAGED;
    }
    /* its palette and tRNS (before the first IDAT) */
    while (p + 12 <= e) {
        uint32_t len = vp_be32(p);
        if (len > (size_t)(e - p) - 12)
            break;
        if (!memcmp(p + 4, "PLTE", 4)) {
            g->plte = p + 8;
            g->nplte = (int)(len / 3);
        } else if (!memcmp(p + 4, "tRNS", 4)) {
            g->trns = p + 8;
            g->ntrns = (int)len;
        } else if (!memcmp(p + 4, "IDAT", 4))
            break;
        p += 12 + len;
    }
    if (g->ctype == 3 && !g->plte)
        return VP_E_DAMAGED;
    s->interlaced = g->lace;
    s->flags = (g->lace ? VP_F_INTERLACED : 0) | (g->ctype >= 4 || g->trns ? VP_F_ALPHA : 0);
    s->run = png_run;
    return 0;
}
