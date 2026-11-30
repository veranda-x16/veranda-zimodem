/* vpic: the pipeline (vpic.h): decoder rows -> area-average scaler ->
   colours (pass 1: counted; pass 2: mapped, diffused) -> tiles -> reply.
   Integers only, so the modem and a PC give the same bytes.
   MIT licence (see LICENSE.vpic). */
#include "vp_int.h"
#include <stdlib.h>

size_t vp_peak;

/*---------------------------------------------------------------- memory */
typedef union {
    size_t n;
    double align_;
    void *p_;
} vp_hd;

void *vp_alloc(vp_mem *m, size_t n)
{
    vp_hd *h;
    if (m->limit && m->used + n + sizeof(vp_hd) > m->limit) {
        if (m->used + n + sizeof(vp_hd) > m->want)
            m->want = m->used + n + sizeof(vp_hd);
        return NULL;
    }
    h = (vp_hd *)calloc(1, n + sizeof(vp_hd));
    if (!h) {
        if (m->used + n > m->want)
            m->want = m->used + n;
        return NULL;
    }
    h->n = n;
    m->used += n + sizeof(vp_hd);
    if (m->used > m->peak)
        m->peak = m->used;
    return h + 1;
}

void vp_free(vp_mem *m, void *p)
{
    vp_hd *h;
    if (!p)
        return;
    h = (vp_hd *)p - 1;
    m->used -= h->n + sizeof(vp_hd);
    free(h);
}

/*---------------------------------------------------------------- CRC-32 (zlib's) */
static const uint32_t crcnib[16] = {
    0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
    0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
};

uint32_t vp_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ crcnib[crc & 15];
        crc = (crc >> 4) ^ crcnib[crc & 15];
    }
    return ~crc;
}

/*---------------------------------------------------------------- the request */
static int num(const char **s, long lo, long hi, long *v, int hex)
{
    long x = 0;
    int any = 0;
    for (;;) {
        char c = **s;
        int d;
        if (c >= '0' && c <= '9')
            d = c - '0';
        else if (hex && c >= 'a' && c <= 'f')
            d = c - 'a' + 10;
        else if (hex && c >= 'A' && c <= 'F')
            d = c - 'A' + 10;
        else
            break;
        x = x * (hex ? 16 : 10) + d;
        if (x > 1000000)
            return -1;
        ++*s;
        any = 1;
    }
    if (!any || x < lo || x > hi)
        return -1;
    *v = x;
    return 0;
}

static int comma(const char **s)
{
    if (**s != ',')
        return -1;
    ++*s;
    return 0;
}

int vp_parse_params(const char *s, vp_params *p)
{
    long w, h, t, n, bg;
    memset(p, 0, sizeof *p);
    if (num(&s, 1, VP_MAXBOX, &w, 0) || comma(&s) || num(&s, 0, VP_MAXBOX, &h, 0) || comma(&s)
        || num(&s, 0, 65535, &t, 0) || comma(&s) || num(&s, 1, 15, &n, 0) || comma(&s))
        return VP_E_ARGS;
    if ((s[0] != 'T' && s[0] != 't') || s[1] != '4')
        return VP_E_ARGS;
    s += 2;
    if (comma(&s) || num(&s, 0, 0xFFF, &bg, 1) || comma(&s))
        return VP_E_ARGS;
    if (*s == 'S' || *s == 's')
        p->shrink = 1;
    else if (*s != 'R' && *s != 'r')
        return VP_E_ARGS;
    if (s[1])
        return VP_E_ARGS;
    p->maxw = (int)w;
    p->maxh = (int)h;
    p->maxtiles = (int)t;
    p->ncol = (int)n;
    p->bg = (unsigned)bg;
    return 0;
}

/*---------------------------------------------------------------- the size */
static unsigned long tiles(unsigned long w, unsigned long h)
{
    return ((w + 7) >> 3) * ((h + 7) >> 3);
}

int vp_fit(int sw, int sh, const vp_params *p, int *pw, int *ph)
{
    /* Veranda Web's fit() (apps/web/pic.c), integer for integer */
    unsigned long ow = (unsigned)sw, oh = (unsigned)sh;
    unsigned long mw = (unsigned)p->maxw, mh = p->maxh ? (unsigned)p->maxh : 0xFFFFu;
    if (ow > mw) {
        oh = (unsigned long)sh * mw / (unsigned)sw;
        ow = mw;
    }
    if (oh > mh) {
        ow = (unsigned long)sw * mh / (unsigned)sh;
        oh = mh;
    }
    if (p->maxtiles && p->shrink)
        while (tiles(ow, oh) > (unsigned long)p->maxtiles) {
            ow = ow * 15 / 16;
            oh = (unsigned long)sh * ow / (unsigned)sw;
        }
    if (!ow)
        ow = 1;
    if (!oh)
        oh = 1;
    *pw = (int)ow;
    *ph = (int)oh;
    if (p->maxtiles && tiles(ow, oh) > (unsigned long)p->maxtiles)
        return VP_E_TILES;
    if (ow > VP_MAXBOX || oh > VP_MAXBOX)
        return VP_E_TILES;
    return 0;
}

int vp_sniff(const uint8_t *in, size_t n)
{
    if (n >= 6 && in[0] == 'G' && in[1] == 'I' && in[2] == 'F' && in[3] == '8')
        return VP_K_GIF;
    if (n >= 3 && in[0] == 0xFF && in[1] == 0xD8 && in[2] == 0xFF)
        return VP_K_JPEG;
    if (n >= 8 && !memcmp(in, "\x89PNG\r\n\x1a\n", 8))
        return VP_K_PNG;
    if (n >= 26 && in[0] == 'B' && in[1] == 'M')
        return VP_K_BMP;
    return 0;
}

/*---------------------------------------------------------------- the reply */
typedef struct {
    vp_out_fn out;
    void *ctx;
    uint32_t crc;
    int stop;
} vp_reply;

static void put(vp_reply *r, const uint8_t *p, size_t n)
{
    if (r->stop || !n)
        return;
    r->crc = vp_crc32(r->crc, p, n);
    if (r->out(r->ctx, p, n))
        r->stop = 1;
}

static void put_end(vp_reply *r)
{
    uint8_t b[4];
    uint32_t c = r->crc;
    b[0] = (uint8_t)c;
    b[1] = (uint8_t)(c >> 8);
    b[2] = (uint8_t)(c >> 16);
    b[3] = (uint8_t)(c >> 24);
    if (!r->stop)
        r->out(r->ctx, b, 4);
}

static void w16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void w32(uint8_t *p, uint32_t v)
{
    w16(p, v & 0xFFFF);
    w16(p + 2, v >> 16);
}

static void header(uint8_t *h, int status, int kind, int flags, int sw, int sh, int ow, int oh,
                   int ncol, unsigned http, uint32_t bytes, unsigned detail, const uint8_t (*pal)[3])
{
    int i, tw = status == VP_OK ? (ow + 7) >> 3 : 0, th = status == VP_OK ? (oh + 7) >> 3 : 0;
    memset(h, 0, VP_HDR);
    h[0] = 'V';
    h[1] = 'P';
    h[2] = VP_VERSION;
    h[3] = (uint8_t)status;
    h[4] = (uint8_t)kind;
    h[5] = (uint8_t)flags;
    w16(h + 6, (unsigned)sw);
    w16(h + 8, (unsigned)sh);
    w16(h + 10, (unsigned)ow);
    w16(h + 12, (unsigned)oh);
    h[14] = (uint8_t)tw;
    h[15] = (uint8_t)th;
    h[16] = (uint8_t)ncol;
    w16(h + 18, http);
    w32(h + 20, bytes);
    w32(h + 24, (uint32_t)tw * th * 32);
    w16(h + 28, detail);
    if (pal)
        for (i = 0; i < ncol; ++i) {
            h[32 + 2 * i] = (uint8_t)(pal[i][1] << 4 | pal[i][2]);
            h[33 + 2 * i] = pal[i][0];
        }
}

int vp_error_reply(int status, unsigned http_status, uint32_t file_bytes, unsigned detail, vp_out_fn out, void *ctx)
{
    vp_reply r = { out, ctx, 0, 0 };
    uint8_t h[VP_HDR];
    header(h, status, 0, 0, 0, 0, 0, 0, 0, http_status, file_bytes, detail, NULL);
    put(&r, h, VP_HDR);
    put_end(&r);
    return status;
}

/*---------------------------------------------------------------- the pipeline */
typedef struct {
    vp_src *s;
    const vp_params *p;
    vp_mem *mem;
    int ow, oh, dw, dh, pass;
    /* the scaler */
    uint32_t *hsum, *acc[2];
    int sy;                     /* the next source row */
    int done;                   /* output rows made */
    uint8_t *orow;              /* an output row (RGB) */
    /* (interlaced) the band of source rows by0 .. by0 + bn - 1 */
    uint8_t *band;
    int by0, bn;
    /* pass 1 */
    uint32_t *hist;             /* 4096 cells: 4 bits a channel */
    uint16_t ex[15];
    int nex, over;
    /* the palette */
    uint8_t pal[15][3];         /* 4-bit levels */
    int npal, exact;
    uint8_t *lut;               /* cell -> entry */
    /* pass 2 */
    int16_t *err[2];
    uint8_t *tb;                /* 8 rows of tw * 8 pixels */
    int tw;
    vp_reply *rep;
    int status;
    void (*rowcb)(void *, int, int, const uint8_t *);
    void *rowctx;
} vp_pipe;

static unsigned lev(int v)
{
    return (unsigned)((v * 15 + 127) / 255);
}

/* pass 1: count */
static void count_row(vp_pipe *q, const uint8_t *rgb)
{
    int x, i;
    for (x = 0; x < q->ow; ++x, rgb += 3) {
        unsigned c = lev(rgb[0]) << 8 | lev(rgb[1]) << 4 | lev(rgb[2]);
        q->hist[c]++;
        if (q->over)
            continue;
        for (i = 0; i < q->nex && q->ex[i] != c; ++i)
            ;
        if (i == q->nex) {
            if (q->nex == q->p->ncol)
                q->over = 1;
            else
                q->ex[q->nex++] = (uint16_t)c;
        }
    }
}

/* pass 2: a row's pixels, diffused, into the tiles; each band of 8 rows out */
static void tiles_out(vp_pipe *q, int rows)
{
    uint8_t t[32];
    int tx, y, x, W = q->tw * 8;
    for (tx = 0; tx < q->tw; ++tx) {
        for (y = 0; y < 8; ++y)
            for (x = 0; x < 4; ++x) {
                const uint8_t *s = q->tb + y * W + tx * 8 + 2 * x;
                t[y * 4 + x] = y < rows ? (uint8_t)(s[0] << 4 | s[1]) : 0;
            }
        put(q->rep, t, 32);
    }
}

static void map_row(vp_pipe *q, const uint8_t *rgb)
{
    int x, c, r = q->done, W = q->tw * 8;
    uint8_t *o = q->tb + (r & 7) * W;
    int16_t *e0 = q->err[r & 1], *e1 = q->err[(r + 1) & 1];
    if (q->exact) {
        for (x = 0; x < q->ow; ++x, rgb += 3)
            o[x] = (uint8_t)(1 + q->lut[lev(rgb[0]) << 8 | lev(rgb[1]) << 4 | lev(rgb[2])]);
    } else {
        memset(e1, 0, (size_t)(q->ow + 2) * 3 * sizeof *e1);
        for (x = 0; x < q->ow; ++x, rgb += 3) {
            int v[3], k;
            for (c = 0; c < 3; ++c) {
                v[c] = rgb[c] + e0[(x + 1) * 3 + c];
                v[c] = v[c] < 0 ? 0 : v[c] > 255 ? 255 : v[c];
            }
            k = q->lut[lev(v[0]) << 8 | lev(v[1]) << 4 | lev(v[2])];
            o[x] = (uint8_t)(1 + k);
            for (c = 0; c < 3; ++c) {
                int e = v[c] - q->pal[k][c] * 17;
                int e7 = e * 7 / 16, e3 = e * 3 / 16, e5 = e * 5 / 16, e1_ = e - e7 - e3 - e5;
                e0[(x + 2) * 3 + c] += (int16_t)e7;
                e1[x * 3 + c] += (int16_t)e3;
                e1[(x + 1) * 3 + c] += (int16_t)e5;
                e1[(x + 2) * 3 + c] += (int16_t)e1_;
            }
        }
    }
    if ((r & 7) == 7 || r == q->oh - 1)
        tiles_out(q, (r & 7) + 1);
}

static void out_row(vp_pipe *q)
{
    if (q->pass == 3)
        q->rowcb(q->rowctx, q->done, q->ow, q->orow);
    else if (q->pass == 1)
        count_row(q, q->orow);
    else
        map_row(q, q->orow);
    q->done++;
}

/* a whole source row (dw pixels, in order) into the scaler */
static void src_row(vp_pipe *q, const uint8_t *rgb)
{
    int i, x, c;
    uint32_t *hs = q->hsum;
    unsigned long s0, s1;
    if (q->done >= q->oh)
        return;
    /* across: hs[x] = the row's mean over output pixel x's span, times 256 */
    if (q->dw == q->ow) {
        for (i = 0; i < q->dw * 3; ++i)
            hs[i] = (uint32_t)rgb[i] << 8;
    } else {
        memset(hs, 0, (size_t)q->ow * 3 * sizeof *hs);
        x = 0;
        for (i = 0; i < q->dw; ++i) {
            unsigned long st = (unsigned long)i * q->ow, en = st + q->ow;
            while (st < en) {
                unsigned long xe = (unsigned long)(x + 1) * q->dw, seg = (en < xe ? en : xe) - st;
                for (c = 0; c < 3; ++c)
                    hs[x * 3 + c] += rgb[i * 3 + c] * (uint32_t)seg;
                st += seg;
                if (st == xe)
                    ++x;
            }
        }
        for (i = 0; i < q->ow * 3; ++i)
            hs[i] = (uint32_t)(((unsigned long)hs[i] * 256 + q->dw / 2) / q->dw);
    }
    /* down */
    s0 = (unsigned long)q->sy * q->oh;
    s1 = s0 + q->oh;
    q->sy++;
    while (s0 < s1) {
        int r = q->done;
        unsigned long re = (unsigned long)(r + 1) * q->dh, seg = (s1 < re ? s1 : re) - s0;
        uint32_t *a = q->acc[r & 1];
        for (i = 0; i < q->ow * 3; ++i)
            a[i] += hs[i] * (uint32_t)seg;
        s0 += seg;
        if (s0 == re) {
            unsigned long d = (unsigned long)q->dh * 256;
            for (i = 0; i < q->ow * 3; ++i) {
                q->orow[i] = (uint8_t)((a[i] + d / 2) / d);
                a[i] = 0;
            }
            out_row(q);
            if (q->done >= q->oh)
                return;
        }
    }
}

static int row_direct(void *ctx, int y, int x0, int dx, int n, const uint8_t *rgb)
{
    vp_pipe *q = (vp_pipe *)ctx;
    (void)x0;
    (void)dx;
    (void)n;
    if (q->p->cancel && *q->p->cancel)
        return VP_E_CANCEL;
    if (y != q->sy)
        return VP_E_DAMAGED;        /* (a decoder's rows not in order) */
    src_row(q, rgb);
    return q->rep && q->rep->stop ? VP_E_CANCEL : 0;
}

static int row_band(void *ctx, int y, int x0, int dx, int n, const uint8_t *rgb)
{
    vp_pipe *q = (vp_pipe *)ctx;
    uint8_t *d;
    if (q->p->cancel && *q->p->cancel)
        return VP_E_CANCEL;
    if (y < q->by0 || y >= q->by0 + q->bn)
        return 0;
    d = q->band + (size_t)(y - q->by0) * q->dw * 3 + (size_t)x0 * 3;
    while (n--) {
        d[0] = rgb[0];
        d[1] = rgb[1];
        d[2] = rgb[2];
        d += dx * 3;
        rgb += 3;
    }
    return 0;
}

/* one pass: the decoder run (once, or once a band) */
static int run_pass(vp_pipe *q, int pass)
{
    int r, y;
    q->pass = pass;
    q->sy = q->done = 0;
    memset(q->acc[0], 0, (size_t)q->ow * 3 * sizeof(uint32_t));
    memset(q->acc[1], 0, (size_t)q->ow * 3 * sizeof(uint32_t));
    if (pass == 2 && q->err[0]) {
        memset(q->err[0], 0, (size_t)(q->ow + 2) * 3 * sizeof(int16_t));
        memset(q->err[1], 0, (size_t)(q->ow + 2) * 3 * sizeof(int16_t));
    }
    if (!q->s->interlaced) {
        r = q->s->run(q->s, row_direct, q);
        if (r)
            return r;
    } else {
        for (q->by0 = 0; q->by0 < q->dh; q->by0 += q->bn) {
            int n = q->dh - q->by0 < q->bn ? q->dh - q->by0 : q->bn;
            for (y = 0; y < n; ++y)     /* (rows a damaged file never gives: the background) */
                for (r = 0; r < q->dw; ++r)
                    memcpy(q->band + ((size_t)y * q->dw + r) * 3, q->s->bg, 3);
            r = q->s->run(q->s, row_band, q);
            if (r)
                return r;
            for (y = 0; y < n; ++y)
                src_row(q, q->band + (size_t)y * q->dw * 3);
            if (q->p->cancel && *q->p->cancel)
                return VP_E_CANCEL;
        }
    }
    if (q->done < q->oh)
        return VP_E_DAMAGED;
    return 0;
}

/* median cut of the histogram to ncol colours */
typedef struct {
    uint8_t lo[3], hi[3];
    uint32_t n;
} vp_box;

static void shrink(const uint32_t *hist, vp_box *b)
{
    int r, g, bl;
    uint8_t lo[3] = { 15, 15, 15 }, hi[3] = { 0, 0, 0 };
    uint32_t n = 0;
    for (r = b->lo[0]; r <= b->hi[0]; ++r)
        for (g = b->lo[1]; g <= b->hi[1]; ++g)
            for (bl = b->lo[2]; bl <= b->hi[2]; ++bl) {
                uint32_t k = hist[r << 8 | g << 4 | bl];
                if (!k)
                    continue;
                n += k;
                if (r < lo[0]) lo[0] = (uint8_t)r;
                if (r > hi[0]) hi[0] = (uint8_t)r;
                if (g < lo[1]) lo[1] = (uint8_t)g;
                if (g > hi[1]) hi[1] = (uint8_t)g;
                if (bl < lo[2]) lo[2] = (uint8_t)bl;
                if (bl > hi[2]) hi[2] = (uint8_t)bl;
            }
    b->n = n;
    if (n) {
        memcpy(b->lo, lo, 3);
        memcpy(b->hi, hi, 3);
    }
}

static uint32_t plane(const uint32_t *hist, const vp_box *b, int axis, int v)
{
    int lo[3], hi[3], r, g, bl;
    uint32_t n = 0;
    for (r = 0; r < 3; ++r) {
        lo[r] = b->lo[r];
        hi[r] = b->hi[r];
    }
    lo[axis] = hi[axis] = v;
    for (r = lo[0]; r <= hi[0]; ++r)
        for (g = lo[1]; g <= hi[1]; ++g)
            for (bl = lo[2]; bl <= hi[2]; ++bl)
                n += hist[r << 8 | g << 4 | bl];
    return n;
}

static void median_cut(vp_pipe *q)
{
    vp_box bx[15];
    int nb = 1, i, c;
    static const int order[3] = { 1, 0, 2 };   /* (equal sides: green, red, blue) */
    bx[0].lo[0] = bx[0].lo[1] = bx[0].lo[2] = 0;
    bx[0].hi[0] = bx[0].hi[1] = bx[0].hi[2] = 15;
    shrink(q->hist, &bx[0]);
    while (nb < q->p->ncol) {
        int best = -1, axis = 0, len = -1, v;
        uint32_t half, sum = 0;
        for (i = 0; i < nb; ++i)
            if ((bx[i].lo[0] != bx[i].hi[0] || bx[i].lo[1] != bx[i].hi[1] || bx[i].lo[2] != bx[i].hi[2])
                && (best < 0 || bx[i].n > bx[best].n))
                best = i;
        if (best < 0)
            break;
        for (i = 0; i < 3; ++i) {
            int a = order[i], l = bx[best].hi[a] - bx[best].lo[a];
            if (l > len) {
                len = l;
                axis = a;
            }
        }
        half = (bx[best].n + 1) / 2;
        for (v = bx[best].lo[axis]; v < bx[best].hi[axis]; ++v) {
            sum += plane(q->hist, &bx[best], axis, v);
            if (sum >= half)
                break;
        }
        if (v == bx[best].hi[axis])
            --v;
        bx[nb] = bx[best];
        bx[best].hi[axis] = (uint8_t)v;
        bx[nb].lo[axis] = (uint8_t)(v + 1);
        shrink(q->hist, &bx[best]);
        shrink(q->hist, &bx[nb]);
        ++nb;
    }
    /* each box's colour: the mean of its cells, weighted by their pixels */
    for (i = 0; i < nb; ++i) {
        unsigned long s[3] = { 0, 0, 0 };
        int r, g, bl;
        for (r = bx[i].lo[0]; r <= bx[i].hi[0]; ++r)
            for (g = bx[i].lo[1]; g <= bx[i].hi[1]; ++g)
                for (bl = bx[i].lo[2]; bl <= bx[i].hi[2]; ++bl) {
                    uint32_t k = q->hist[r << 8 | g << 4 | bl];
                    s[0] += (unsigned long)r * k;
                    s[1] += (unsigned long)g * k;
                    s[2] += (unsigned long)bl * k;
                }
        for (c = 0; c < 3; ++c)
            q->pal[i][c] = (uint8_t)(bx[i].n ? (s[c] + bx[i].n / 2) / bx[i].n : 0);
    }
    q->npal = nb;
    /* each cell's nearest colour */
    for (i = 0; i < 4096; ++i) {
        int r = i >> 8, g = (i >> 4) & 15, bl = i & 15, k, bestk = 0;
        long bd = -1;
        for (k = 0; k < nb; ++k) {
            long dr = r - q->pal[k][0], dg = g - q->pal[k][1], db = bl - q->pal[k][2];
            long d = 3 * dr * dr + 4 * dg * dg + 2 * db * db;
            if (bd < 0 || d < bd) {
                bd = d;
                bestk = k;
            }
        }
        q->lut[i] = (uint8_t)bestk;
    }
}

int vp_convert(const uint8_t *in, size_t n, const vp_params *p, unsigned http, vp_out_fn out, void *ctx)
{
    vp_mem mem;
    vp_src s;
    vp_pipe q;
    vp_reply rep = { out, ctx, 0, 0 };
    uint8_t h[VP_HDR];
    int r, i, flags;
    memset(&mem, 0, sizeof mem);
    memset(&s, 0, sizeof s);
    memset(&q, 0, sizeof q);
    mem.limit = p->mem_limit;
    vp_peak = 0;
    s.in = in;
    s.n = n;
    s.mem = &mem;
    s.cancel = p->cancel;
    s.bg[0] = (uint8_t)(((p->bg >> 8) & 15) * 17);
    s.bg[1] = (uint8_t)(((p->bg >> 4) & 15) * 17);
    s.bg[2] = (uint8_t)((p->bg & 15) * 17);
    s.kind = vp_sniff(in, n);
    switch (s.kind) {
    case VP_K_GIF: r = vp_gif_open(&s); break;
    case VP_K_JPEG: r = vp_jpeg_open(&s); break;
    case VP_K_PNG: r = vp_png_open(&s); break;
    case VP_K_BMP: r = vp_bmp_open(&s); break;
    default: r = VP_E_FORMAT; break;
    }
    if (!r && (s.w <= 0 || s.h <= 0 || s.w > VP_MAXDIM || s.h > VP_MAXDIM))
        r = VP_E_DIMS;
    if (r) {
        unsigned detail = r == VP_E_NOMEM ? (unsigned)((mem.want + 1023) >> 10) : 0;
        if (s.close)
            s.close(&s);
        vp_peak = mem.peak;
        header(h, r, s.kind, 0, s.w, s.h, 0, 0, 0, http, (uint32_t)n, detail, NULL);
        put(&rep, h, VP_HDR);
        put_end(&rep);
        return r;
    }
    r = vp_fit(s.w, s.h, p, &q.ow, &q.oh);
    if (r) {
        s.close(&s);
        vp_peak = mem.peak;
        header(h, r, s.kind, s.flags, s.w, s.h, q.ow, q.oh, 0, http, (uint32_t)n, 0, NULL);
        put(&rep, h, VP_HDR);
        put_end(&rep);
        return r;
    }
    s.dw = s.w;
    s.dh = s.h;
    if (s.scale)
        r = s.scale(&s, q.ow, q.oh);
    q.s = &s;
    q.p = p;
    q.mem = &mem;
    q.dw = s.dw;
    q.dh = s.dh;
    q.tw = (q.ow + 7) >> 3;
    if (!r) {
        q.hsum = (uint32_t *)vp_alloc(&mem, (size_t)q.ow * 3 * 4);
        q.acc[0] = (uint32_t *)vp_alloc(&mem, (size_t)q.ow * 3 * 4);
        q.acc[1] = (uint32_t *)vp_alloc(&mem, (size_t)q.ow * 3 * 4);
        q.orow = (uint8_t *)vp_alloc(&mem, (size_t)q.ow * 3);
        q.hist = (uint32_t *)vp_alloc(&mem, 4096 * 4);
        q.lut = (uint8_t *)vp_alloc(&mem, 4096);
        q.err[0] = (int16_t *)vp_alloc(&mem, (size_t)(q.ow + 2) * 3 * 2);
        q.err[1] = (int16_t *)vp_alloc(&mem, (size_t)(q.ow + 2) * 3 * 2);
        q.tb = (uint8_t *)vp_alloc(&mem, (size_t)q.tw * 64);
        if (!q.hsum || !q.acc[0] || !q.acc[1] || !q.orow || !q.hist || !q.lut || !q.err[0] || !q.err[1] || !q.tb)
            r = VP_E_NOMEM;
    }
    if (!r && s.interlaced) {
        /* the band: as many source rows as the memory left holds (a run each) */
        size_t row = (size_t)q.dw * 3, left = mem.limit ? (mem.limit > mem.used + 4096 ? mem.limit - mem.used - 4096 : 0) : (size_t)1 << 30;
        size_t k = left / row;
        if (k > (size_t)q.dh)
            k = (size_t)q.dh;
        if (k > 4096 && mem.limit == 0)
            k = 4096 < (size_t)q.dh ? 4096 : (size_t)q.dh;
        q.bn = (int)k;
        q.band = q.bn ? (uint8_t *)vp_alloc(&mem, row * (size_t)q.bn) : NULL;
        if (!q.band) {
            mem.want = mem.used + row * 8;
            r = VP_E_NOMEM;
        }
    }
    if (!r)
        r = run_pass(&q, 1);
    if (!r) {
        if (!q.over) {
            q.exact = 1;
            q.npal = q.nex;
            for (i = 0; i < q.nex; ++i) {
                q.pal[i][0] = (uint8_t)(q.ex[i] >> 8);
                q.pal[i][1] = (uint8_t)((q.ex[i] >> 4) & 15);
                q.pal[i][2] = (uint8_t)(q.ex[i] & 15);
                q.lut[q.ex[i]] = (uint8_t)i;
            }
        } else
            median_cut(&q);
        flags = s.flags | (q.exact ? VP_F_EXACT : 0);
        header(h, VP_OK, s.kind, flags, s.w, s.h, q.ow, q.oh, q.npal, http, (uint32_t)n, 0,
               (const uint8_t (*)[3])q.pal);
        put(&rep, h, VP_HDR);
        q.rep = &rep;
        r = run_pass(&q, 2);
        if (!r && rep.stop)
            r = VP_E_CANCEL;
        if (!r)
            put_end(&rep);
        /* (a failure now: the reply stops short; the X16 sees it) */
    } else {
        unsigned detail = r == VP_E_NOMEM ? (unsigned)((mem.want + 1023) >> 10) : 0;
        header(h, r, s.kind, s.flags, s.w, s.h, q.ow, q.oh, 0, http, (uint32_t)n, detail, NULL);
        put(&rep, h, VP_HDR);
        put_end(&rep);
    }
    vp_free(&mem, q.hsum);
    vp_free(&mem, q.acc[0]);
    vp_free(&mem, q.acc[1]);
    vp_free(&mem, q.orow);
    vp_free(&mem, q.hist);
    vp_free(&mem, q.lut);
    vp_free(&mem, q.err[0]);
    vp_free(&mem, q.err[1]);
    vp_free(&mem, q.tb);
    vp_free(&mem, q.band);
    s.close(&s);
    vp_peak = mem.peak;
    return r;
}

/* (tests) the picture decoded and made smaller, without its colours: each
   output row (RGB) to cb; its status */
int vp_scaled(const uint8_t *in, size_t n, const vp_params *p, int *ow, int *oh,
              void (*cb)(void *ctx, int y, int w, const uint8_t *rgb), void *ctx)
{
    vp_mem mem;
    vp_src s;
    vp_pipe q;
    int r;
    memset(&mem, 0, sizeof mem);
    memset(&s, 0, sizeof s);
    memset(&q, 0, sizeof q);
    mem.limit = p->mem_limit;
    s.in = in;
    s.n = n;
    s.mem = &mem;
    s.bg[0] = (uint8_t)(((p->bg >> 8) & 15) * 17);
    s.bg[1] = (uint8_t)(((p->bg >> 4) & 15) * 17);
    s.bg[2] = (uint8_t)((p->bg & 15) * 17);
    s.kind = vp_sniff(in, n);
    r = s.kind == VP_K_GIF ? vp_gif_open(&s) : s.kind == VP_K_JPEG ? vp_jpeg_open(&s)
        : s.kind == VP_K_PNG ? vp_png_open(&s) : s.kind == VP_K_BMP ? vp_bmp_open(&s) : VP_E_FORMAT;
    if (!r)
        r = vp_fit(s.w, s.h, p, &q.ow, &q.oh);
    s.dw = s.w;
    s.dh = s.h;
    if (!r && s.scale)
        r = s.scale(&s, q.ow, q.oh);
    q.s = &s;
    q.p = p;
    q.dw = s.dw;
    q.dh = s.dh;
    q.rowcb = cb;
    q.rowctx = ctx;
    *ow = q.ow;
    *oh = q.oh;
    if (!r) {
        q.hsum = (uint32_t *)vp_alloc(&mem, (size_t)q.ow * 3 * 4);
        q.acc[0] = (uint32_t *)vp_alloc(&mem, (size_t)q.ow * 3 * 4);
        q.acc[1] = (uint32_t *)vp_alloc(&mem, (size_t)q.ow * 3 * 4);
        q.orow = (uint8_t *)vp_alloc(&mem, (size_t)q.ow * 3);
        if (s.interlaced) {
            q.bn = q.dh;
            q.band = (uint8_t *)vp_alloc(&mem, (size_t)q.dw * 3 * q.dh);
        }
        if (!q.hsum || !q.acc[0] || !q.acc[1] || !q.orow || (s.interlaced && !q.band))
            r = VP_E_NOMEM;
    }
    if (!r)
        r = run_pass(&q, 3);
    vp_free(&mem, q.hsum);
    vp_free(&mem, q.acc[0]);
    vp_free(&mem, q.acc[1]);
    vp_free(&mem, q.orow);
    vp_free(&mem, q.band);
    if (s.close)
        s.close(&s);
    return r;
}
