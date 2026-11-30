/* vpic: JPEG, Huffman coded: baseline and extended (SOF0, SOF1) and
   progressive (SOF2), greyscale or YCbCr (or Adobe's RGB), any sampling,
   restart intervals.

   Decoded smaller when the picture is shown smaller: each 8x8 block's
   K x K lowest frequencies through a K-point inverse DCT (K 8, 4, 2 or 1,
   the smallest whose picture is still as large as the size shown; the
   area-average scaler then does the rest). A baseline picture with one
   scan is decoded a row of MCUs at a time; a progressive one (or one of
   several scans) keeps K x K coefficients a block (and a 64-bit mask of
   which are not zero, which the refining scans need) until its last scan,
   then makes its rows from them: a 440 x 293 4:2:0 picture at K 4 holds
   about 130 KB, at K 2 50 KB. Integers only (the same bytes anywhere).
   MIT licence (see LICENSE.vpic). */
#include "vp_int.h"
#ifdef VP_DEBUG
#include <stdio.h>
#endif

static const uint8_t zz2nat[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/* round(4096 C(u) / 2 cos((2x + 1) u pi / 2K)), [x][u] */
static const int16_t idct8[64] = { 1448, 2009, 1892, 1703, 1448, 1138, 784, 400, 1448, 1703, 784, -400, -1448, -2009, -1892, -1138, 1448, 1138, -784, -2009, -1448, 400, 1892, 1703, 1448, 400, -1892, -1138, 1448, 1703, -784, -2009, 1448, -400, -1892, 1138, 1448, -1703, -784, 2009, 1448, -1138, -784, 2009, -1448, -400, 1892, -1703, 1448, -1703, 784, 400, -1448, 2009, -1892, 1138, 1448, -2009, 1892, -1703, 1448, -1138, 784, -400 };
static const int16_t idct4[16] = { 1448, 1892, 1448, 784, 1448, 784, -1448, -1892, 1448, -784, -1448, 1892, 1448, -1892, 1448, -784 };
static const int16_t idct2[4] = { 1448, 1448, 1448, -1448 };
static const int16_t idct1[1] = { 1448 };

typedef struct {
    uint8_t bits[17];
    uint8_t val[256];
    int32_t maxcode[18];
    int16_t valptr[17];
    uint16_t mincode[17];
    uint16_t look[512];         /* 9 bits ahead: len << 8 | value (0: longer) */
    int ok;
} huff;

typedef struct {
    int id, h, v, tq, td, ta;
    int bw, bh;                 /* blocks across and down (the MCUs' grid) */
    int pred;
    int16_t *coef;              /* (stored) K * K a block */
    uint64_t *nz;               /* (progressive) which coefficients are not zero */
    uint8_t *plane;             /* a row of MCUs: bw * K x v * K samples */
} jcomp;

typedef struct {
    const uint8_t *p, *e;
    uint32_t buf;
    int cnt, marker, bad;
} jbits;

typedef struct {
    uint16_t q[4][64];          /* (zigzag order) */
    huff dc[4], ac[4];
    int ncomp;
    jcomp c[3];
    int hmax, vmax, mcux, mcuy;
    int prog, adobe, rgb, ri;
    int K, store;
    size_t scan0;               /* the first SOS */
    int stored;
    int eobrun;
    jbits b;
    /* the scan */
    int ns, sc[3], ss, se, ah, al;
} jpg;

/*---------------------------------------------------------------- Huffman */
static int huff_build(huff *h)
{
    int l, i, k = 0, code = 0;
    for (l = 1; l <= 16; ++l) {
        h->valptr[l] = (int16_t)k;
        h->mincode[l] = (uint16_t)code;
        code += h->bits[l];
        k += h->bits[l];
        h->maxcode[l] = h->bits[l] ? code - 1 : -1;
        if (code > (1 << l))
            return -1;
        code <<= 1;
    }
    h->maxcode[17] = 0x7FFFFFFF;
    memset(h->look, 0, sizeof h->look);
    k = 0;
    code = 0;
    for (l = 1; l <= 9; ++l) {
        for (i = 0; i < h->bits[l]; ++i, ++k, ++code) {
            int s = code << (9 - l), n = 1 << (9 - l), j;
            for (j = 0; j < n; ++j)
                h->look[s + j] = (uint16_t)(l << 8 | h->val[k]);
        }
        code <<= 1;
    }
    h->ok = 1;
    return 0;
}

static void fill(jbits *b)
{
    while (b->cnt <= 24) {
        unsigned c = 0;
        if (!b->marker && b->p < b->e) {
            c = *b->p;
            if (c == 0xFF) {
                unsigned d = b->p + 1 < b->e ? b->p[1] : 0xD9;
                if (d == 0)
                    b->p += 2;
                else {
                    b->marker = 1;
                    c = 0;
                }
            } else
                b->p++;
        }
        b->buf |= c << (24 - b->cnt);
        b->cnt += 8;
    }
}

static int bits(jbits *b, int n)
{
    int v;
    if (!n)
        return 0;
    if (b->cnt < n)
        fill(b);
    v = (int)(b->buf >> (32 - n));
    b->buf <<= n;
    b->cnt -= n;
    return v;
}

static int bit(jbits *b)
{
    return bits(b, 1);
}

static int extend(int v, int s)
{
    return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v;
}

static int decode(jbits *b, const huff *h)
{
    unsigned e;
    int l, code;
    if (!h->ok) {
        b->bad = 1;
        return 0;
    }
    if (b->cnt < 16)
        fill(b);
    e = h->look[b->buf >> 23];
    if (e) {
        l = e >> 8;
        b->buf <<= l;
        b->cnt -= l;
        return e & 0xFF;
    }
    code = bits(b, 9);
    for (l = 10; l <= 16; ++l) {
        code = code << 1 | bit(b);
        if (code <= h->maxcode[l])
            return h->val[h->valptr[l] + code - h->mincode[l]];
    }
    b->bad = 1;
    return 0;
}

/* (a restart) the bits dropped, past the next RSTn */
static void restart(jpg *j)
{
    jbits *b = &j->b;
    int i;
    b->buf = 0;
    b->cnt = 0;
    b->marker = 0;
    while (b->p + 1 < b->e && !(b->p[0] == 0xFF && b->p[1] >= 0xD0 && b->p[1] <= 0xD7)) {
        if (b->p[0] == 0xFF && b->p[1] != 0 && b->p[1] != 0xFF)
            return;             /* (another marker: the data ended) */
        b->p++;
    }
    if (b->p + 1 < b->e)
        b->p += 2;
    for (i = 0; i < 3; ++i)
        j->c[i].pred = 0;
    j->eobrun = 0;
}

/*---------------------------------------------------------------- a block */
/* (sequential) a block's 64 coefficients, zigzag order */
static void block_seq(jpg *j, jcomp *c, int16_t *zz)
{
    jbits *b = &j->b;
    int t, k, s, r;
    memset(zz, 0, 64 * sizeof *zz);
    t = decode(b, &j->dc[c->td]);
    if (t > 11) {
        b->bad = 1;
        return;
    }
    c->pred += t ? extend(bits(b, t), t) : 0;
    zz[0] = (int16_t)c->pred;
    for (k = 1; k < 64;) {
        int rs = decode(b, &j->ac[c->ta]);
        r = rs >> 4;
        s = rs & 15;
        if (!s) {
            if (r != 15)
                break;
            k += 16;
            continue;
        }
        k += r;
        if (k > 63) {
            b->bad = 1;
            return;
        }
        zz[k++] = (int16_t)extend(bits(b, s), s);
    }
}

/* the K x K samples of a block (zz: its dequantised coefficients, zigzag) */
static void idct(int K, const int32_t *F, uint8_t *out, int stride)
{
    const int16_t *T = K == 8 ? idct8 : K == 4 ? idct4 : K == 2 ? idct2 : idct1;
    int32_t tmp[64];
    int x, y, u, v;
    /* down: tmp[y][u] = sum_v T[y][v] F[v][u] */
    for (u = 0; u < K; ++u)
        for (y = 0; y < K; ++y) {
            int32_t s = 0;
            for (v = 0; v < K; ++v)
                s += T[y * K + v] * F[v * K + u];
            tmp[y * K + u] = s;
        }
    for (y = 0; y < K; ++y)
        for (x = 0; x < K; ++x) {
            int64_t s = 0;
            int p;
            for (u = 0; u < K; ++u)
                s += (int64_t)T[x * K + u] * tmp[y * K + u];
            p = (int)((s + ((int64_t)1 << 23) + ((int64_t)1 << 40)) >> 24) - (1 << 16) + 128;
            out[y * stride + x] = (uint8_t)(p < 0 ? 0 : p > 255 ? 255 : p);
        }
}

static int32_t clampq(int32_t v)
{
    return v > 32767 ? 32767 : v < -32767 ? -32767 : v;
}

/* a block's zigzag coefficients, dequantised, into the plane */
static void put_zz(jpg *j, jcomp *c, const int16_t *zz, int bx, int by)
{
    int32_t F[64];
    int k, K = j->K;
    memset(F, 0, sizeof F);
    for (k = 0; k < 64; ++k) {
        int n = zz2nat[k], u = n & 7, v = n >> 3;
        if (u < K && v < K && zz[k])
            F[v * K + u] = clampq((int32_t)zz[k] * j->q[c->tq][k]);
    }
    idct(K, F, c->plane + (size_t)by * K * (c->bw * K) + (size_t)bx * K, c->bw * K);
}

/* a stored block (natural, K x K) into the plane */
static void put_stored(jpg *j, jcomp *c, const int16_t *st, int bx, int by)
{
    int32_t F[64];
    int u, v, K = j->K;
    static const uint8_t nat2zz[64] = {
        0, 1, 5, 6, 14, 15, 27, 28, 2, 4, 7, 13, 16, 26, 29, 42,
        3, 8, 12, 17, 25, 30, 41, 43, 9, 11, 18, 24, 31, 40, 44, 53,
        10, 19, 23, 32, 39, 45, 52, 54, 20, 22, 33, 38, 46, 51, 55, 60,
        21, 34, 37, 47, 50, 56, 59, 61, 35, 36, 48, 49, 57, 58, 62, 63
    };
    for (v = 0; v < K; ++v)
        for (u = 0; u < K; ++u)
            F[v * K + u] = clampq((int32_t)st[v * K + u] * j->q[c->tq][nat2zz[v * 8 + u]]);
    idct(K, F, c->plane + (size_t)by * K * (c->bw * K) + (size_t)bx * K, c->bw * K);
}

/*---------------------------------------------------------------- rows */
static int shr16(int32_t x)
{
    return ((x + 32768 + (256 << 16)) >> 16) - 256;
}

static uint8_t cl(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* the MCU row my's samples (in the planes) to rows */
static int emit(vp_src *s, jpg *j, int my, uint8_t *rgb, vp_row_fn row, void *ctx)
{
    int K = j->K, ry, x, n = j->vmax * K;
    for (ry = 0; ry < n; ++ry) {
        int y = my * n + ry, r;
        if (y >= s->dh)
            return 0;
        for (x = 0; x < s->dw; ++x) {
            uint8_t *o = rgb + x * 3;
            if (j->ncomp == 1) {
                jcomp *c = &j->c[0];
                o[0] = o[1] = o[2] = c->plane[(size_t)(ry * c->v / j->vmax) * (c->bw * K) + x * c->h / j->hmax];
            } else {
                int v[3], k;
                for (k = 0; k < 3; ++k) {
                    jcomp *c = &j->c[k];
                    v[k] = c->plane[(size_t)(ry * c->v / j->vmax) * (c->bw * K) + x * c->h / j->hmax];
                }
                if (j->rgb) {
                    o[0] = (uint8_t)v[0];
                    o[1] = (uint8_t)v[1];
                    o[2] = (uint8_t)v[2];
                } else {
                    int Y = v[0], cb = v[1] - 128, cr = v[2] - 128;
                    o[0] = cl(Y + shr16(91881 * cr));
                    o[1] = cl(Y + shr16(-22554 * cb - 46802 * cr));
                    o[2] = cl(Y + shr16(116130 * cb));
                }
            }
        }
        r = row(ctx, y, 0, 1, s->dw, rgb);
        if (r)
            return r;
    }
    return 0;
}

/*---------------------------------------------------------------- markers */
static int seg_len(const uint8_t *p, const uint8_t *e)
{
    if (p + 4 > e)
        return -1;
    return (int)vp_be16(p + 2);
}

static int read_dqt(jpg *j, const uint8_t *p, int len)
{
    const uint8_t *e = p + len;
    p += 2;
    while (p < e) {
        int pq = *p >> 4, tq = *p & 3, k;
        ++p;
        if (p + (pq ? 128 : 64) > e)
            return VP_E_DAMAGED;
        for (k = 0; k < 64; ++k)
            j->q[tq][k] = pq ? (uint16_t)vp_be16(p + 2 * k) : p[k];
        p += pq ? 128 : 64;
    }
    return 0;
}

static int read_dht(jpg *j, const uint8_t *p, int len)
{
    const uint8_t *e = p + len;
    p += 2;
    while (p + 17 <= e) {
        int tc = *p >> 4, th = *p & 3, l, n = 0;
        huff *h = tc ? &j->ac[th] : &j->dc[th];
        h->bits[0] = 0;
        for (l = 1; l <= 16; ++l)
            n += h->bits[l] = p[l];
        p += 17;
        if (n > 256 || p + n > e)
            return VP_E_DAMAGED;
        memcpy(h->val, p, (size_t)n);
        p += n;
        if (huff_build(h))
            return VP_E_DAMAGED;
    }
    return 0;
}

static int read_sos(jpg *j, const uint8_t *p, int len)
{
    int i, k;
    j->ns = p[4];
    if (j->ns < 1 || j->ns > 3 || len < 6 + 2 * j->ns)
        return VP_E_DAMAGED;
    for (i = 0; i < j->ns; ++i) {
        int id = p[5 + 2 * i];
        for (k = 0; k < j->ncomp && j->c[k].id != id; ++k)
            ;
        if (k == j->ncomp)
            return VP_E_DAMAGED;
        j->sc[i] = k;
        j->c[k].td = p[6 + 2 * i] >> 4 & 3;
        j->c[k].ta = p[6 + 2 * i] & 3;
    }
    p += 5 + 2 * j->ns;
    j->ss = p[0];
    j->se = p[1];
    j->ah = p[2] >> 4;
    j->al = p[2] & 15;
    if (j->ss > 63 || j->se > 63 || j->ss > j->se)
        return VP_E_DAMAGED;
    return 0;
}

/*---------------------------------------------------------------- the scans (stored) */
static int16_t *sblk(jpg *j, jcomp *c, int bx, int by, uint64_t **nz)
{
    size_t i = (size_t)by * c->bw + bx;
    *nz = c->nz ? c->nz + i : NULL;
    return c->coef + i * j->K * j->K;
}

static void st_set(jpg *j, int16_t *blk, uint64_t *nz, int k, int v)
{
    int n = zz2nat[k], u = n & 7, w = n >> 3;
    if (u < j->K && w < j->K)
        blk[w * j->K + u] = (int16_t)v;
    if (nz && v)
        *nz |= (uint64_t)1 << n;
}

static int st_nonzero(jpg *j, const int16_t *blk, const uint64_t *nz, int k)
{
    int n = zz2nat[k], u = n & 7, w = n >> 3;
    if (nz)
        return (int)((*nz >> n) & 1);
    return u < j->K && w < j->K && blk[w * j->K + u];
}

static void st_refine(jpg *j, int16_t *blk, int k, int b)
{
    int n = zz2nat[k], u = n & 7, w = n >> 3;
    int16_t *p;
    if (u >= j->K || w >= j->K)
        return;
    p = &blk[w * j->K + u];
    if ((*p & b) == 0)
        *p = (int16_t)(*p > 0 ? *p + b : *p - b);
}

static void scan_block(jpg *j, jcomp *c, int bx, int by)
{
    jbits *b = &j->b;
    uint64_t *nz;
    int16_t *blk = sblk(j, c, bx, by, &nz);
    int k;
    if (!j->prog) {
        int16_t zz[64];
        block_seq(j, c, zz);
        for (k = 0; k < 64; ++k)
            st_set(j, blk, nz, k, zz[k]);
        return;
    }
    if (j->ss == 0) {           /* DC */
        if (!j->ah) {
            int t = decode(b, &j->dc[c->td]);
            if (t > 11) {
                b->bad = 1;
                return;
            }
            c->pred += t ? extend(bits(b, t), t) : 0;
            blk[0] = (int16_t)(c->pred * (1 << j->al));
            if (nz && blk[0])
                *nz |= 1;
        } else if (bit(b))
            blk[0] = (int16_t)(blk[0] | (1 << j->al));
        return;
    }
    if (!j->ah) {               /* AC, first */
        if (j->eobrun) {
            --j->eobrun;
            return;
        }
        for (k = j->ss; k <= j->se;) {
            int rs = decode(b, &j->ac[c->ta]), r = rs >> 4, s = rs & 15;
            if (!s) {
                if (r < 15) {
                    j->eobrun = (1 << r) - 1;
                    if (r)
                        j->eobrun += bits(b, r);
                    break;
                }
                k += 16;
            } else {
                k += r;
                if (k > 63) {
                    b->bad = 1;
                    return;
                }
                st_set(j, blk, nz, k++, extend(bits(b, s), s) * (1 << j->al));
            }
        }
        return;
    }
    /* AC, refining */
    {
        int pb = 1 << j->al;
        if (j->eobrun) {
            --j->eobrun;
            for (k = j->ss; k <= j->se; ++k)
                if (st_nonzero(j, blk, nz, k) && bit(b))
                    st_refine(j, blk, k, pb);
            return;
        }
        k = j->ss;
        do {
            int rs = decode(b, &j->ac[c->ta]), r = rs >> 4, s = rs & 15, sv = 0;
            if (!s) {
                if (r < 15) {
                    j->eobrun = (1 << r) - 1;
                    if (r)
                        j->eobrun += bits(b, r);
                    r = 64;
                }
            } else {
                if (s != 1) {
                    b->bad = 1;
                    return;
                }
                sv = bit(b) ? pb : -pb;
            }
            while (k <= j->se) {
                int kk = k++;
                if (st_nonzero(j, blk, nz, kk)) {
                    if (bit(b))
                        st_refine(j, blk, kk, pb);
                } else {
                    if (r == 0) {
                        if (sv)
                            st_set(j, blk, nz, kk, sv);
                        break;
                    }
                    --r;
                }
            }
        } while (k <= j->se && !b->bad);
    }
}

static int do_scan(vp_src *s, jpg *j)
{
    int mx, my, i, n = 0, h, v;
    for (i = 0; i < 3; ++i)
        j->c[i].pred = 0;
    j->eobrun = 0;
    if (j->ns == 1) {
        jcomp *c = &j->c[j->sc[0]];
        int cw = (int)(((long)s->w * c->h + j->hmax - 1) / j->hmax), ch = (int)(((long)s->h * c->v + j->vmax - 1) / j->vmax);
        int bw = (cw + 7) / 8, bh = (ch + 7) / 8;
        for (my = 0; my < bh; ++my)
            for (mx = 0; mx < bw; ++mx) {
                if (j->ri && n && n % j->ri == 0)
                    restart(j);
                scan_block(j, c, mx, my);
                ++n;
                if (j->b.bad)
                    return VP_E_DAMAGED;
            }
        if (s->cancel && *s->cancel)
            return VP_E_CANCEL;
        return 0;
    }
    for (my = 0; my < j->mcuy; ++my) {
        for (mx = 0; mx < j->mcux; ++mx) {
            if (j->ri && n && n % j->ri == 0)
                restart(j);
            for (i = 0; i < j->ns; ++i) {
                jcomp *c = &j->c[j->sc[i]];
                for (v = 0; v < c->v; ++v)
                    for (h = 0; h < c->h; ++h)
                        scan_block(j, c, mx * c->h + h, my * c->v + v);
            }
            ++n;
            if (j->b.bad)
                return VP_E_DAMAGED;
        }
        if (s->cancel && *s->cancel)
            return VP_E_CANCEL;
    }
    return 0;
}

/* every scan from the first SOS to EOI into the store */
static int all_scans(vp_src *s, jpg *j)
{
    const uint8_t *p = s->in + j->scan0, *e = s->in + s->n;
    int r, nscan = 0;
    while (p + 4 <= e) {
        int m, len;
        if (p[0] != 0xFF) {
            ++p;
            continue;
        }
        m = p[1];
        if (m == 0xFF) {
            ++p;
            continue;
        }
        if (m == 0xD9 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) {
            if (m == 0xD9)
                break;
            p += 2;
            continue;
        }
        len = seg_len(p, e);
        if (len < 2 || p + 2 + len > e)
            break;
        if (m == 0xC4)
            r = read_dht(j, p + 2, len);
        else if (m == 0xDB)
            r = read_dqt(j, p + 2, len);
        else if (m == 0xDD) {
            j->ri = (int)vp_be16(p + 4);
            r = 0;
        } else if (m == 0xDA) {
            r = read_sos(j, p, len);
            if (r)
                return r;
            memset(&j->b, 0, sizeof j->b);
            j->b.p = p + 2 + len;
            j->b.e = e;
            r = do_scan(s, j);
#ifdef VP_DEBUG
            fprintf(stderr, "scan %d: ns %d comp %d ss %d se %d ah %d al %d: %d (at %ld)\n", nscan, j->ns, j->sc[0], j->ss, j->se, j->ah, j->al, r, (long)(j->b.p - s->in));
#endif
            if (r && r != VP_E_DAMAGED)
                return r;
            ++nscan;
            if (r)
                break;          /* (a damaged scan: the picture as it is so far) */
            p = j->b.p;
            /* (to the next marker) */
            while (p + 1 < e && !(p[0] == 0xFF && p[1] != 0 && !(p[1] >= 0xD0 && p[1] <= 0xD7)))
                ++p;
            continue;
        } else
            r = 0;
        if (r)
            return r;
        p += 2 + len;
    }
    return nscan ? 0 : VP_E_DAMAGED;
}

/*---------------------------------------------------------------- the decoder */
static int alloc_planes(vp_src *s, jpg *j)
{
    int i;
    for (i = 0; i < j->ncomp; ++i) {
        jcomp *c = &j->c[i];
        vp_free(s->mem, c->plane);
        c->plane = (uint8_t *)vp_alloc(s->mem, (size_t)c->bw * j->K * c->v * j->K);
        if (!c->plane)
            return VP_E_NOMEM;
    }
    return 0;
}

static size_t store_bytes(jpg *j, int K)
{
    size_t n = 0;
    int i;
    for (i = 0; i < j->ncomp; ++i)
        n += (size_t)j->c[i].bw * j->c[i].bh * ((size_t)K * K * 2 + (j->prog ? 8 : 0));
    return n;
}

static int jpeg_scale(vp_src *s, int ow, int oh)
{
    jpg *j = (jpg *)s->st;
    int K = 1, i;
    while (K < 8 && ((s->w * K + 7) / 8 < ow || (s->h * K + 7) / 8 < oh))
        K <<= 1;
    if (K < 8)
        K <<= 1;                /* (twice the size shown, so the scaler averages: sharper than the reduced IDCT alone) */
    if (j->store) {
        /* the coefficients must fit beside the planes and the pipeline's
           buffers (vpic.c's, for ow): fewer of them (a blurrier picture,
           made the same size) until they do */
        size_t need = (size_t)ow * 3 * 4 * 3 + (size_t)ow * 3 + 4096 * 5 + (size_t)(ow + 2) * 12 + (size_t)((ow + 7) / 8) * 64
                      + 2048, left;
        for (;;) {
            size_t planes = 0;
            for (i = 0; i < j->ncomp; ++i)
                planes += (size_t)j->c[i].bw * K * j->c[i].v * K;
            planes += (size_t)((s->w * K + 7) / 8) * 3;
            left = s->mem->limit ? (s->mem->limit > s->mem->used + planes + need ? s->mem->limit - s->mem->used - planes - need : 0)
                                 : (size_t)-1;
            if (store_bytes(j, K) <= left || K == 1)
                break;
            K >>= 1;
        }
        if (store_bytes(j, K) > left) {
            s->mem->want = s->mem->limit + store_bytes(j, K) - left;
            return VP_E_NOMEM;
        }
    }
    j->K = K;
    s->dw = (s->w * K + 7) / 8;
    s->dh = (s->h * K + 7) / 8;
    if (j->store)
        for (i = 0; i < j->ncomp; ++i) {
            jcomp *c = &j->c[i];
            size_t nb = (size_t)c->bw * c->bh;
            c->coef = (int16_t *)vp_alloc(s->mem, nb * K * K * 2);
            if (!c->coef)
                return VP_E_NOMEM;
            if (j->prog) {
                c->nz = (uint64_t *)vp_alloc(s->mem, nb * 8);
                if (!c->nz)
                    return VP_E_NOMEM;
            }
        }
    return alloc_planes(s, j);
}

static int jpeg_run(vp_src *s, vp_row_fn row, void *ctx)
{
    jpg *j = (jpg *)s->st;
    uint8_t *rgb = (uint8_t *)vp_alloc(s->mem, (size_t)s->dw * 3);
    int mx, my, i, h, v, r = 0, n = 0;
    if (!rgb)
        return VP_E_NOMEM;
    if (j->store) {
        if (!j->stored) {
            r = all_scans(s, j);
            j->stored = 1;
            if (r)
                goto done;
        }
        for (my = 0; my < j->mcuy && !r; ++my) {
            for (i = 0; i < j->ncomp; ++i) {
                jcomp *c = &j->c[i];
                for (v = 0; v < c->v; ++v)
                    for (mx = 0; mx < c->bw; ++mx) {
                        uint64_t *nz;
                        put_stored(j, c, sblk(j, c, mx, my * c->v + v, &nz), mx, v);
                    }
            }
            r = emit(s, j, my, rgb, row, ctx);
        }
        goto done;
    }
    /* one interleaved scan, a row of MCUs at a time */
    {
        const uint8_t *p = s->in + j->scan0;
        int len = seg_len(p, s->in + s->n);
        r = read_sos(j, p, len);
        if (r)
            goto done;
        memset(&j->b, 0, sizeof j->b);
        j->b.p = p + 2 + len;
        j->b.e = s->in + s->n;
        for (i = 0; i < 3; ++i)
            j->c[i].pred = 0;
        for (my = 0; my < j->mcuy && !r; ++my) {
            for (mx = 0; mx < j->mcux; ++mx) {
                if (j->ri && n && n % j->ri == 0)
                    restart(j);
                ++n;
                for (i = 0; i < j->ns; ++i) {
                    jcomp *c = &j->c[j->sc[i]];
                    for (v = 0; v < c->v; ++v)
                        for (h = 0; h < c->h; ++h) {
                            int16_t zz[64];
                            block_seq(j, c, zz);
                            put_zz(j, c, zz, mx * c->h + h, v);
                        }
                }
                if (j->b.bad) {
                    /* (damaged from here: the rest grey) */
                    j->b.bad = 0;
                    j->b.p = j->b.e;
                }
            }
            r = emit(s, j, my, rgb, row, ctx);
            if (!r && s->cancel && *s->cancel)
                r = VP_E_CANCEL;
        }
    }
done:
    vp_free(s->mem, rgb);
    return r;
}

static void jpeg_close(vp_src *s)
{
    jpg *j = (jpg *)s->st;
    int i;
    if (j)
        for (i = 0; i < 3; ++i) {
            vp_free(s->mem, j->c[i].coef);
            vp_free(s->mem, j->c[i].nz);
            vp_free(s->mem, j->c[i].plane);
        }
    vp_free(s->mem, j);
    s->st = NULL;
}

int vp_jpeg_open(vp_src *s)
{
    jpg *j = (jpg *)vp_alloc(s->mem, sizeof *j);
    const uint8_t *p = s->in + 2, *e = s->in + s->n;
    int sof = 0, r, i;
    s->close = jpeg_close;
    if (!j)
        return VP_E_NOMEM;
    s->st = j;
    j->adobe = -1;
    while (p + 4 <= e) {
        int m, len;
        if (p[0] != 0xFF)
            return VP_E_DAMAGED;
        m = p[1];
        if (m == 0xFF) {
            ++p;
            continue;
        }
        len = seg_len(p, e);
        if (len < 2 || p + 2 + len > e)
            return VP_E_DAMAGED;
        switch (m) {
        case 0xC0:
        case 0xC1:
        case 0xC2:
            j->prog = m == 0xC2;
            if (len < 8 || p[4] != 8)
                return VP_E_UNSUP;      /* (12-bit) */
            s->h = (int)vp_be16(p + 5);
            s->w = (int)vp_be16(p + 7);
            j->ncomp = p[9];
            if (j->ncomp != 1 && j->ncomp != 3)
                return VP_E_UNSUP;      /* (CMYK, YCCK) */
            if (len < 8 + 3 * j->ncomp)
                return VP_E_DAMAGED;
            for (i = 0; i < j->ncomp; ++i) {
                jcomp *c = &j->c[i];
                c->id = p[10 + 3 * i];
                c->h = p[11 + 3 * i] >> 4;
                c->v = p[11 + 3 * i] & 15;
                c->tq = p[12 + 3 * i] & 3;
                if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4)
                    return VP_E_DAMAGED;
                if (c->h > j->hmax)
                    j->hmax = c->h;
                if (c->v > j->vmax)
                    j->vmax = c->v;
            }
            sof = 1;
            break;
        case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB:
        case 0xCD: case 0xCE: case 0xCF:
            return VP_E_UNSUP;          /* (lossless, hierarchical, arithmetic) */
        case 0xC4:
            if ((r = read_dht(j, p + 2, len)) != 0)
                return r;
            break;
        case 0xDB:
            if ((r = read_dqt(j, p + 2, len)) != 0)
                return r;
            break;
        case 0xDD:
            j->ri = (int)vp_be16(p + 4);
            break;
        case 0xEE:
            if (len >= 12 && !memcmp(p + 4, "Adobe", 5))
                j->adobe = p[15];
            break;
        case 0xDA:
            if (!sof || s->w <= 0 || s->h <= 0)
                return VP_E_DAMAGED;
            if (s->w > VP_MAXDIM || s->h > VP_MAXDIM)
                return VP_E_DIMS;
            if (j->ncomp == 1)          /* (one component: its sampling means nothing) */
                j->c[0].h = j->c[0].v = j->hmax = j->vmax = 1;
            j->scan0 = (size_t)(p - s->in);
            if ((r = read_sos(j, p, len)) != 0)
                return r;
            j->mcux = (s->w + 8 * j->hmax - 1) / (8 * j->hmax);
            j->mcuy = (s->h + 8 * j->vmax - 1) / (8 * j->vmax);
            for (i = 0; i < j->ncomp; ++i) {
                j->c[i].bw = j->mcux * j->c[i].h;
                j->c[i].bh = j->mcuy * j->c[i].v;
            }
            j->store = j->prog || j->ns != j->ncomp;
            j->rgb = j->ncomp == 3 && (j->adobe == 0 || (j->adobe < 0 && j->c[0].id == 'R' && j->c[1].id == 'G' && j->c[2].id == 'B'));
            s->flags = j->prog ? VP_F_INTERLACED : 0;
            s->scale = jpeg_scale;
            s->run = jpeg_run;
            return 0;
        case 0xD9:
            return VP_E_DAMAGED;
        default:
            break;
        }
        p += 2 + len;
    }
    return VP_E_DAMAGED;
}
