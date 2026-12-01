/* vchip: chip music made ready for the Commander X16 (vchip.h; the
   command and the reply: ../../../VCHIP.md).

   A VGM (or a gzipped one, VGZ: inflated as it is read, a 32 KB window),
   a ZSM or one track of a ZIP of them -> a first pass (the chips, the
   length, the loop, the GD3 tags at the file's end) -> the header and the
   tags -> a second pass: ZSM's commands, the YM2151's writes (pitch
   corrected for the X16's 3,579,545 Hz chip) and the SN76489's tones on
   VERA's PSG, in ticks of the X16's rate; through the loops.

   MIT licence (see LICENSE.vpic). */
#include "vchip.h"
#include "vchip_modem.h"
#include "../vpic/miniz/miniz.h"
#include <stdlib.h>
#include <string.h>

size_t vc_peak;

/*---------------------------------------------------------------- memory */
static size_t held, cheld;      /* (this song's, the ZIP cache's: zc) */

static void *vmalloc(size_t n)
{
    size_t *p = (size_t *)malloc(n + sizeof(size_t));
    if (!p)
        return NULL;
    *p = n;
    held += n;
    if (held + cheld > vc_peak)
        vc_peak = held + cheld;
    return p + 1;
}

static void vfree(void *q)
{
    size_t *p;
    if (!q)
        return;
    p = (size_t *)q - 1;
    held -= *p;
    free(p);
}

static unsigned le16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t le24(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/*---------------------------------------------------------------- text */
/* ISO-8859-16's 0xA0-0xFF */
static const uint16_t iso16[96] = {
    0x00A0, 0x0104, 0x0105, 0x0141, 0x20AC, 0x201E, 0x0160, 0x00A7, 0x0161, 0x00A9, 0x0218, 0x00AB, 0x0179, 0x00AD, 0x017A, 0x017B,
    0x00B0, 0x00B1, 0x010C, 0x0142, 0x017D, 0x201D, 0x00B6, 0x00B7, 0x017E, 0x010D, 0x0219, 0x00BB, 0x0152, 0x0153, 0x0178, 0x017C,
    0x00C0, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0106, 0x00C6, 0x00C7, 0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
    0x0110, 0x0143, 0x00D2, 0x00D3, 0x00D4, 0x0150, 0x00D6, 0x015A, 0x0170, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x0118, 0x021A, 0x00DF,
    0x00E0, 0x00E1, 0x00E2, 0x0103, 0x00E4, 0x0107, 0x00E6, 0x00E7, 0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
    0x0111, 0x0144, 0x00F2, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x015B, 0x0171, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x0119, 0x021B, 0x00FF };

/* a character as Veranda's (ISO-8859-16): controls a space, others '?' */
static uint8_t to_iso(uint32_t c)
{
    int i;
    if (c < 0x20 || c == 0x7F)
        return ' ';
    if (c < 0x7F)
        return (uint8_t)c;
    for (i = 0; i < 96; ++i)
        if (iso16[i] == c)
            return (uint8_t)(0xA0 + i);
    return '?';
}

typedef struct {
    char s[6][VC_TAGMAX + 1];   /* title, game, system, composer, date, name */
} vc_tags;

static void tag_add(char *t, uint32_t c)
{
    size_t l = strlen(t);
    if (l < VC_TAGMAX) {
        t[l] = (char)to_iso(c);
        t[l + 1] = 0;
    }
}

/* UTF-8 bytes (n, or to a 0 when n is (size_t)-1) into t */
static void tag_utf8(char *t, const uint8_t *s, size_t n)
{
    size_t i = 0;
    t[0] = 0;
    while (i < n && s[i]) {
        uint8_t b = s[i];
        int k = 0;
        uint32_t c;
        if (b < 0x80) {
            tag_add(t, b);
            ++i;
            continue;
        }
        if (b >= 0xC2 && b <= 0xDF) {
            k = 1;
            c = b & 0x1F;
        } else if (b >= 0xE0 && b <= 0xEF) {
            k = 2;
            c = b & 0x0F;
        } else if (b >= 0xF0 && b <= 0xF4) {
            k = 3;
            c = b & 0x07;
        } else {
            tag_add(t, '?');
            ++i;
            continue;
        }
        {
            int j, ok = 1;
            for (j = 1; j <= k; ++j)
                if (i + j >= n || (s[i + j] & 0xC0) != 0x80) {
                    ok = 0;
                    break;
                }
            if (!ok) {
                tag_add(t, '?');
                ++i;
                continue;
            }
            for (j = 1; j <= k; ++j)
                c = c << 6 | (s[i + j] & 0x3F);
            tag_add(t, c);
            i += (size_t)k + 1;
        }
    }
}

static int hexv(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = lower(c);
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

/* a URL's last part (before ? or #), %XX decoded, into t */
static void url_name(char *t, const char *url)
{
    const char *e = url, *b;
    uint8_t tmp[256];
    size_t n = 0;
    while (*e && *e != '?' && *e != '#')
        ++e;
    b = e;
    while (b > url && b[-1] != '/')
        --b;
    while (b < e && n < sizeof tmp) {
        if (*b == '%' && b + 2 < e && hexv(b[1]) >= 0 && hexv(b[2]) >= 0) {
            tmp[n++] = (uint8_t)(hexv(b[1]) << 4 | hexv(b[2]));
            b += 3;
        } else
            tmp[n++] = (uint8_t)*b++;
    }
    tag_utf8(t, tmp, n);
}

/*---------------------------------------------------------------- the output */
typedef struct {
    vc_out_fn out;
    void *ctx;
    volatile int *cancel;
    int err;
    uint8_t buf[256];
    size_t n;
    uint64_t cur, want;         /* the tick written to; the next event's */
    uint8_t grp[1 + 2 * 63];    /* YM2151 writes of this tick, not yet out */
    int gn;
    int hdr;                    /* the header went out */
} em_t;

static void em_flushbuf(em_t *e)
{
    if (e->err) {
        e->n = 0;
        return;
    }
    if (e->cancel && *e->cancel)
        e->err = VC_E_CANCEL;
    else if (e->n && e->out(e->ctx, e->buf, e->n))
        e->err = VC_E_CANCEL;
    e->n = 0;
}

static void em_put(em_t *e, uint8_t b)
{
    if (e->n == sizeof e->buf)
        em_flushbuf(e);
    e->buf[e->n++] = b;
}

static void em_bytes(em_t *e, const uint8_t *p, size_t n)
{
    while (n--)
        em_put(e, *p++);
}

static void em_group(em_t *e)
{
    if (e->gn) {
        e->grp[0] = (uint8_t)(0x40 | e->gn);
        em_bytes(e, e->grp, 1 + 2 * (size_t)e->gn);
        e->gn = 0;
    }
}

/* the waits up to the next event's tick */
static void em_sync(em_t *e)
{
    if (e->want > e->cur) {
        uint64_t d = e->want - e->cur;
        em_group(e);
        while (d > 127) {
            em_put(e, 0xFF);
            d -= 127;
        }
        em_put(e, (uint8_t)(0x80 | d));
        e->cur = e->want;
    }
}

static void em_ym(em_t *e, unsigned r, unsigned v)
{
    em_sync(e);
    e->grp[1 + 2 * e->gn] = (uint8_t)r;
    e->grp[2 + 2 * e->gn] = (uint8_t)v;
    if (++e->gn == 63)
        em_group(e);
}

static void em_psg(em_t *e, unsigned r, unsigned v)
{
    em_sync(e);
    em_group(e);
    em_put(e, (uint8_t)r);
    em_put(e, (uint8_t)v);
}

static void em_loop(em_t *e)
{
    em_sync(e);
    em_group(e);
    em_put(e, 0x40);
    em_put(e, 0xC1);
    em_put(e, 'L');
}

static int em_end(em_t *e, int status)
{
    em_sync(e);
    em_group(e);
    em_put(e, 0x80);
    em_put(e, (uint8_t)status);
    em_flushbuf(e);
    return e->err ? e->err : status;
}

/*---------------------------------------------------------------- the header */
typedef struct {
    int status, kind, chips;
    uint32_t ymclk, snclk;
    uint64_t ticks, loopt;
    int track, tracks, psgv;
    unsigned http;
    uint32_t detail;
} vc_head;

static int head_out(em_t *e, const vc_params *p, const vc_head *h, const vc_tags *t)
{
    uint8_t b[VC_HDR];
    uint8_t tb[6 * (VC_TAGMAX + 1)];
    size_t tn = 0;
    int i;
    uint32_t ticks = h->status ? h->detail : (h->ticks > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)h->ticks);
    uint32_t lt = h->loopt > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)h->loopt;
    if (t && !h->status)
        for (i = 0; i < 6; ++i) {
            size_t l = strlen(t->s[i]);
            memcpy(tb + tn, t->s[i], l + 1);
            tn += l + 1;
        }
    memset(b, 0, sizeof b);
    b[0] = 'V';
    b[1] = 'C';
    b[2] = VC_VERSION;
    b[3] = (uint8_t)h->status;
    b[4] = (uint8_t)h->kind;
    b[5] = (uint8_t)h->chips;
#define W32(o, v) (b[o] = (uint8_t)(v), b[o + 1] = (uint8_t)((v) >> 8), b[o + 2] = (uint8_t)((v) >> 16), b[o + 3] = (uint8_t)((v) >> 24))
    W32(6, h->ymclk);
    W32(10, h->snclk);
    b[14] = (uint8_t)p->rate;
    b[15] = (uint8_t)(p->rate >> 8);
    W32(16, ticks);
    W32(20, lt);
#undef W32
    b[24] = (uint8_t)p->loops;
    b[25] = (uint8_t)h->track;
    b[26] = (uint8_t)h->tracks;
    b[27] = (uint8_t)h->psgv;
    b[28] = (uint8_t)h->http;
    b[29] = (uint8_t)(h->http >> 8);
    b[30] = (uint8_t)tn;
    b[31] = (uint8_t)(tn >> 8);
    em_bytes(e, b, sizeof b);
    em_bytes(e, tb, tn);
    e->hdr = 1;
    return 0;
}

static void em_init(em_t *e, const vc_params *p, vc_out_fn out, void *ctx)
{
    memset(e, 0, sizeof *e);
    e->out = out;
    e->ctx = ctx;
    e->cancel = p->cancel;
}

int vc_error_reply(const vc_params *p, int status, unsigned http, uint32_t detail, vc_out_fn out, void *octx)
{
    em_t e;
    vc_head h;
    vc_params q = *p;
    em_init(&e, &q, out, octx);
    memset(&h, 0, sizeof h);
    h.status = status;
    h.http = http;
    h.detail = detail;
    head_out(&e, &q, &h, NULL);
    em_end(&e, status);
    return status;
}

/*---------------------------------------------------------------- the parameters */
int vc_parse_params(const char *s, vc_params *p)
{
    long v[3];
    int i;
    memset(p, 0, sizeof *p);
    for (i = 0; i < 3; ++i) {
        long x = 0;
        int d = 0;
        while (*s >= '0' && *s <= '9' && d < 6) {
            x = x * 10 + (*s++ - '0');
            ++d;
        }
        if (!d)
            return VC_E_ARGS;
        v[i] = x;
        if (i < 2) {
            if (*s++ != ',')
                return VC_E_ARGS;
        } else if (*s)
            return VC_E_ARGS;
    }
    if (v[0] < 1000 || v[0] > 24000 || v[1] > 255 || v[2] > 255)
        return VC_E_ARGS;
    p->rate = (unsigned)v[0];
    p->loops = (int)v[1];
    p->track = (int)v[2];
    return 0;
}

/*---------------------------------------------------------------- the pitch */
int vc_ym_delta(uint32_t clock)
{
    uint64_t r;
    int n = 0, i;
    int64_t f = 0, l, v;
    if (!clock)
        return 0;
    r = ((uint64_t)clock << 30) / 3579545u;
    if (!r)
        return 0;
    while (r >= ((uint64_t)1 << 31)) {
        r >>= 1;
        ++n;
    }
    while (r < ((uint64_t)1 << 30)) {
        r <<= 1;
        --n;
    }
    for (i = 0; i < 16; ++i) {
        r = (r * r) >> 30;
        f <<= 1;
        if (r >= ((uint64_t)1 << 31)) {
            r >>= 1;
            f |= 1;
        }
    }
    l = (int64_t)n * 65536 + f;
    v = 768 * l + 32768;
    return (int)(v >= 0 ? v / 65536 : -((-v + 65535) / 65536));
}

/*---------------------------------------------------------------- a VGM's bytes, inflated as they are read */
#define DICT TINFL_LZ_DICT_SIZE

typedef struct {
    const uint8_t *m;
    size_t n;
    int gz;
    size_t d0;                  /* (gz) the deflate data's start */
    tinfl_decompressor *inf;
    uint8_t *dict;
    size_t dofs, rd, avail, inpos;
    int done, bad;
    uint32_t pos;               /* the uncompressed position */
} src_t;

static void src_rewind(src_t *s)
{
    s->pos = 0;
    if (s->gz) {
        tinfl_init(s->inf);
        s->inpos = s->d0;
        s->dofs = s->rd = s->avail = 0;
        s->done = s->bad = 0;
    }
}

/* a byte, -1 the end, -2 damaged */
static int src_byte(src_t *s)
{
    int b;
    if (!s->gz) {
        if (s->pos >= s->n)
            return -1;
        return s->m[s->pos++];
    }
    while (!s->avail) {
        size_t inb, outb;
        tinfl_status st;
        if (s->done)
            return s->bad ? -2 : -1;
        inb = s->n - s->inpos;
        outb = DICT - s->dofs;
        st = tinfl_decompress(s->inf, s->m + s->inpos, &inb, s->dict, s->dict + s->dofs, &outb, 0);
        s->inpos += inb;
        s->rd = s->dofs;
        s->avail = outb;
        s->dofs = (s->dofs + outb) & (DICT - 1);
        if (st < 0) {
            s->done = 1;
            s->bad = 1;
        } else if (st == TINFL_STATUS_DONE)
            s->done = 1;
    }
    b = s->dict[s->rd];
    s->rd = (s->rd + 1) & (DICT - 1);
    --s->avail;
    ++s->pos;
    return b;
}

static int src_skip_to(src_t *s, uint32_t to)
{
    if (to < s->pos)
        src_rewind(s);
    while (s->pos < to) {
        int b = src_byte(s);
        if (b < 0)
            return b;
    }
    return 0;
}

/* n bytes into p: 0, -1, -2 */
static int src_read(src_t *s, uint8_t *p, size_t n)
{
    while (n--) {
        int b = src_byte(s);
        if (b < 0)
            return b;
        *p++ = (uint8_t)b;
    }
    return 0;
}

/* a gzip's member: its deflate data's start, 0 not a gzip */
static size_t gz_start(const uint8_t *m, size_t n)
{
    size_t o = 10;
    uint8_t fl;
    if (n < 18 || m[0] != 0x1F || m[1] != 0x8B || m[2] != 8)
        return 0;
    fl = m[3];
    if (fl & 4) {
        if (o + 2 > n)
            return 0;
        o += 2 + le16(m + o);
    }
    if (fl & 8) {
        while (o < n && m[o])
            ++o;
        ++o;
    }
    if (fl & 16) {
        while (o < n && m[o])
            ++o;
        ++o;
    }
    if (fl & 2)
        o += 2;
    return o < n ? o : 0;
}

/*---------------------------------------------------------------- the conversion's state */
typedef struct {
    const vc_params *p;
    em_t *e;
    src_t s;
    uint64_t smp;               /* VGM: samples, ZSM: its ticks, through the loops */
    int zrate;                  /* ZSM: its rate (Hz) */
    int dedupe;
    int delta;                  /* the pitch's correction (64ths of a semitone) */
    uint8_t ys[256], ps[64];    /* the registers as last written */
    uint8_t kc[8], kf[8];       /* the source's KC and KF */
    /* SN76489 */
    uint32_t snclk;
    unsigned N[3], att[4], noise;
    int lch, lvol;
    int ym_on, sn_on;           /* the chips played */
    /* the first pass's findings */
    int chips, psgv, sawym, sawsn;
} cv_t;

static uint64_t tick_of(const cv_t *c, uint64_t s)
{
    if (c->zrate)
        return (s * c->p->rate + (uint64_t)c->zrate * 50) / ((uint64_t)c->zrate * 100);
    return (s * c->p->rate + 2205000u) / 4410000u;
}

static void at_now(cv_t *c)
{
    c->e->want = tick_of(c, c->smp);
}

static void ym_out(cv_t *c, unsigned r, unsigned v)
{
    if (c->dedupe && r != 0x01 && r != 0x08 && r != 0x19 && c->ys[r] == v)
        return;
    c->ys[r] = (uint8_t)v;
    at_now(c);
    em_ym(c->e, r, v);
}

/* a VGM's YM2151 write */
static void ym_write(cv_t *c, unsigned r, unsigned v)
{
    if (r >= 0x10 && r <= 0x14)
        return;
    if (r == 0x1B)
        v &= 3;
    if (c->delta && r >= 0x28 && r < 0x38) {
        unsigned ch = r & 7, code, idx, oct;
        long L;
        if (r < 0x30)
            c->kc[ch] = (uint8_t)v;
        else
            c->kf[ch] = (uint8_t)v;
        code = c->kc[ch] & 15;
        oct = (c->kc[ch] >> 4) & 7;
        L = (long)((oct * 12 + code - code / 4) * 64 + (c->kf[ch] >> 2)) + c->delta;
        if (L < 0)
            L = 0;
        if (L > 6143)
            L = 6143;
        oct = (unsigned)(L / 768);
        idx = (unsigned)(L % 768) / 64;
        ym_out(c, 0x28 + ch, oct << 4 | (idx + idx / 3));
        ym_out(c, 0x30 + ch, (unsigned)(L % 64) << 2 | (c->kf[ch] & 3));
        return;
    }
    ym_out(c, r, v);
}

static void psg_out(cv_t *c, unsigned r, unsigned v)
{
    if (c->dedupe && c->ps[r] == v)
        return;
    c->ps[r] = (uint8_t)v;
    at_now(c);
    em_psg(c->e, r, v);
}

static unsigned sn_word(const cv_t *c, unsigned n)
{
    uint64_t w;
    if (!n)
        n = 1024;
    w = ((uint64_t)c->snclk * 65536 + (uint64_t)n * 390625) / ((uint64_t)2 * n * 390625);
    return w > 65535 ? 65535 : (unsigned)w;
}

static void sn_voice(cv_t *c, int v)
{
    unsigned vol = c->att[v] == 15 ? 0 : 63 - 4 * c->att[v], w, wave;
    if (v < 3) {
        w = sn_word(c, c->N[v]);
        wave = 0x3F;
    } else {
        unsigned rt = c->noise & 3;
        w = sn_word(c, rt < 3 ? 16u << rt : c->N[2]);
        if (c->noise & 4)
            wave = 0xC0;
        else {
            w >>= 4;
            wave = 7;
        }
    }
    psg_out(c, 4 * v, w & 255);
    psg_out(c, 4 * v + 1, w >> 8);
    psg_out(c, 4 * v + 2, 0xC0 | vol);
    psg_out(c, 4 * v + 3, wave);
}

static void sn_write(cv_t *c, unsigned b)
{
    int ch;
    if (b & 0x80) {
        unsigned d = b & 15;
        ch = (b >> 5) & 3;
        c->lch = ch;
        c->lvol = (b >> 4) & 1;
        if (c->lvol)
            c->att[ch] = d;
        else if (ch < 3)
            c->N[ch] = (c->N[ch] & 0x3F0) | d;
        else
            c->noise = d & 7;
    } else {
        ch = c->lch;
        if (c->lvol)
            c->att[ch] = b & 15;
        else if (ch < 3)
            c->N[ch] = (c->N[ch] & 15) | (b & 0x3F) << 4;
        else
            c->noise = b & 7;
    }
    sn_voice(c, ch);
    if (ch == 2 && (c->noise & 3) == 3)
        sn_voice(c, 3);
}

static int cancelled(const cv_t *c)
{
    return c->p->cancel && *c->p->cancel;
}

/*---------------------------------------------------------------- VGM */
typedef struct {
    uint32_t data, loop, gd3, eof;
    int loopok;
    uint64_t sls, send;         /* samples at the loop's start, at the end */
} vgm_t;

/* the commands to the end ($66, the file's end, the GD3): 0, or VC_E_*.
   emit 0: the first pass (what is in it, the loop's start) */
static int vgm_run(cv_t *c, vgm_t *g, int emit)
{
    unsigned cnt = 0;
    for (;;) {
        int b, k;
        uint8_t a[11];
        if (!emit && g->loop && c->s.pos == g->loop && !g->loopok) {
            g->loopok = 1;
            g->sls = c->smp;
        }
        if (g->gd3 > g->data && c->s.pos >= g->gd3)
            return 0;
        if (!(++cnt & 4095) && cancelled(c))
            return VC_E_CANCEL;
        if (emit && c->e->err)
            return c->e->err;
        b = src_byte(&c->s);
        if (b == -1)
            return 0;
        if (b < 0)
            return VC_E_DAMAGED;
        k = 0;
        switch (b >> 4) {
        case 0x3:
            k = 1;
            if (b == 0x30 || b == 0x3F)
                c->chips |= VC_C_SECOND;
            else
                c->chips |= VC_C_OTHER;
            break;
        case 0x4:
            if (b == 0x40) {
                k = 2;
                c->chips |= VC_C_OTHER;
            } else if (b == 0x4F)
                k = 1;
            else {
                k = 2;
                c->chips |= VC_C_OTHER;
            }
            break;
        case 0x5:
            if (b == 0x50) {
                int d = src_byte(&c->s);
                if (d < 0)
                    return d == -1 ? 0 : VC_E_DAMAGED;
                c->sawsn = 1;
                if (emit && c->sn_on)
                    sn_write(c, (unsigned)d);
                continue;
            }
            if (b == 0x54) {
                if ((k = src_read(&c->s, a, 2)) != 0)
                    return k == -1 ? 0 : VC_E_DAMAGED;
                c->sawym = 1;
                if (emit && c->ym_on)
                    ym_write(c, a[0], a[1]);
                continue;
            }
            k = 2;
            c->chips |= VC_C_OTHER;
            break;
        case 0x6:
            if (b == 0x61) {
                if ((k = src_read(&c->s, a, 2)) != 0)
                    return k == -1 ? 0 : VC_E_DAMAGED;
                c->smp += le16(a);
                continue;
            }
            if (b == 0x62) {
                c->smp += 735;
                continue;
            }
            if (b == 0x63) {
                c->smp += 882;
                continue;
            }
            if (b == 0x66)
                return 0;
            if (b == 0x67) {
                uint32_t sz, i;
                if ((k = src_read(&c->s, a, 6)) != 0)
                    return k == -1 ? 0 : VC_E_DAMAGED;
                sz = le32(a + 2) & 0x7FFFFFFF;
                c->chips |= VC_C_OTHER;
                for (i = 0; i < sz; ++i)
                    if ((k = src_byte(&c->s)) < 0)
                        return k == -1 ? 0 : VC_E_DAMAGED;
                continue;
            }
            if (b == 0x68) {
                k = 11;
                c->chips |= VC_C_OTHER;
                break;
            }
            return VC_E_DAMAGED;
        case 0x7:
            c->smp += (unsigned)(b & 15) + 1;
            continue;
        case 0x8:
            c->smp += (unsigned)(b & 15);
            c->chips |= VC_C_OTHER;
            continue;
        case 0x9:
            {
                static const uint8_t dl[6] = { 4, 4, 5, 10, 1, 4 };
                if (b > 0x95)
                    return VC_E_DAMAGED;
                k = dl[b - 0x90];
                c->chips |= VC_C_OTHER;
            }
            break;
        case 0xA:
            k = 2;
            c->chips |= b == 0xA4 ? VC_C_SECOND : VC_C_OTHER;
            break;
        case 0xB:
            k = 2;
            c->chips |= VC_C_OTHER;
            break;
        case 0xC:
        case 0xD:
            k = 3;
            c->chips |= VC_C_OTHER;
            break;
        case 0xE:
        case 0xF:
            k = 4;
            c->chips |= VC_C_OTHER;
            break;
        default:
            return VC_E_DAMAGED;
        }
        if ((k = src_read(&c->s, a, (size_t)k)) != 0)
            return k == -1 ? 0 : VC_E_DAMAGED;
    }
}

/* the GD3 tags (from the file's end) */
static void gd3_read(cv_t *c, vgm_t *g, vc_tags *t)
{
    uint8_t h[12];
    static const int pick[5][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 8, 8 } };
    char raw[9][VC_TAGMAX + 1];
    uint32_t len, used = 0;
    int i;
    memset(raw, 0, sizeof raw);
    if (!g->gd3 || g->gd3 < c->s.pos || src_skip_to(&c->s, g->gd3) || src_read(&c->s, h, 12) || memcmp(h, "Gd3 ", 4))
        return;
    len = le32(h + 8);
    for (i = 0; i < 9; ++i) {
        raw[i][0] = 0;
        for (;;) {
            uint8_t u[2];
            uint32_t ch;
            if (used + 2 > len || src_read(&c->s, u, 2)) {
                i = 9;
                break;
            }
            used += 2;
            ch = le16(u);
            if (!ch)
                break;
            if (ch >= 0xD800 && ch < 0xDC00) {
                uint8_t v[2];
                if (used + 2 > len || src_read(&c->s, v, 2)) {
                    i = 9;
                    break;
                }
                used += 2;
                if (le16(v) >= 0xDC00 && le16(v) < 0xE000)
                    ch = 0x10000;
                else {
                    tag_add(raw[i], '?');
                    ch = le16(v);
                    if (!ch)
                        break;
                }
            }
            if (ch >= 0xDC00 && ch < 0xE000)
                ch = '?';
            tag_add(raw[i], ch);
        }
    }
    for (i = 0; i < 5; ++i)
        strcpy(t->s[i], raw[pick[i][0]][0] ? raw[pick[i][0]] : raw[pick[i][1]]);
}

static int conv_vgm(cv_t *c, em_t *e, vc_head *h, vc_tags *t)
{
    uint8_t hb[256];
    uint32_t ver, lim;
    vgm_t g;
    int r, pass;
    memset(hb, 0, sizeof hb);
    memset(&g, 0, sizeof g);
    if (src_read(&c->s, hb, 0x40) || memcmp(hb, "Vgm ", 4))
        return VC_E_FORMAT;
    ver = le32(hb + 8);
    g.data = (ver >= 0x150 && le32(hb + 0x34)) ? 0x34 + le32(hb + 0x34) : 0x40;
    if (g.data < 0x40)
        return VC_E_DAMAGED;
    lim = g.data < 256 ? g.data : 256;
    if (lim > 0x40 && src_read(&c->s, hb + 0x40, lim - 0x40))
        return VC_E_DAMAGED;
    if (src_skip_to(&c->s, g.data))
        return VC_E_DAMAGED;
    g.eof = 4 + le32(hb + 4);
    g.gd3 = le32(hb + 0x14) ? 0x14 + le32(hb + 0x14) : 0;
    g.loop = le32(hb + 0x1C) ? 0x1C + le32(hb + 0x1C) : 0;
    if (g.loop < g.data)
        g.loop = 0;
    c->snclk = le32(hb + 0x0C) & 0x3FFFFFFF;
    h->snclk = c->snclk;
    h->ymclk = (ver >= 0x110 ? le32(hb + 0x30) : le32(hb + 0x10)) & 0x3FFFFFFF;
    /* the first pass */
    r = vgm_run(c, &g, 0);
    if (r)
        return r;
    g.send = c->smp;
    if (!g.loopok || g.sls >= g.send)
        g.loopok = 0;
    gd3_read(c, &g, t);
    c->ym_on = c->sawym && h->ymclk;
    c->sn_on = c->sawsn && c->snclk;
    if (!c->ym_on && !c->sn_on)
        return VC_E_NOCHIP;
    h->chips = c->chips | (c->ym_on ? VC_C_YM : 0) | (c->sn_on ? VC_C_SN : 0);
    if (!c->ym_on)
        h->ymclk = 0;
    if (!c->sn_on)
        h->snclk = 0;
    h->psgv = c->sn_on ? 4 : 0;
    {
        int lp = c->p->loops ? c->p->loops : 1;
        uint64_t tot = g.send + (g.loopok ? (uint64_t)(lp - 1) * (g.send - g.sls) : 0);
        h->ticks = tick_of(c, tot);
        h->loopt = g.loopok ? tick_of(c, g.send - g.sls) : 0;
    }
    c->delta = c->ym_on ? vc_ym_delta(h->ymclk) : 0;
    /* the stream */
    head_out(e, c->p, h, t);
    c->smp = 0;
    c->dedupe = 1;
    memset(c->att, 0, sizeof c->att);
    c->att[0] = c->att[1] = c->att[2] = c->att[3] = 15;
    src_rewind(&c->s);
    if (src_skip_to(&c->s, g.data))
        return em_end(e, VC_E_DAMAGED);
    for (pass = 1;; ++pass) {
        r = vgm_run(c, &g, 1);
        if (r)
            return em_end(e, r);
        if (g.loopok && (!c->p->loops || pass < c->p->loops)) {
            at_now(c);
            em_loop(e);
            if (src_skip_to(&c->s, g.loop))
                return em_end(e, VC_E_DAMAGED);
            continue;
        }
        break;
    }
    at_now(c);
    return em_end(e, 0);
}

/*---------------------------------------------------------------- ZSM */
/* the commands from pos to the end ($80 or the file's): 0, or VC_E_* */
static int zsm_run(cv_t *c, const uint8_t *m, size_t n, size_t *pos, uint32_t loop, int *loopok, uint64_t *tl, int emit)
{
    size_t i = *pos;
    unsigned cnt = 0;
    while (i < n) {
        uint8_t b;
        if (!emit && loop && i == loop && !*loopok) {
            *loopok = 1;
            *tl = c->smp;
        }
        if (!(++cnt & 4095) && cancelled(c))
            return VC_E_CANCEL;
        if (emit && c->e->err)
            return c->e->err;
        b = m[i++];
        if (b < 0x40) {
            if (i >= n)
                break;
            if (emit)
                psg_out(c, b, m[i]);
            else if (b / 4 + 1 > c->psgv)
                c->psgv = b / 4 + 1;
            ++i;
        } else if (b == 0x40) {
            unsigned k;
            if (i >= n)
                break;
            k = m[i] & 0x3F;
            if ((m[i] >> 6) == 0)
                c->chips |= VC_C_PCM;
            i += 1 + k;
        } else if (b < 0x80) {
            unsigned k = b & 0x3F, j;
            if (i + 2 * k > n)
                break;
            for (j = 0; j < k; ++j)
                if (emit)
                    ym_out(c, m[i + 2 * j], m[i + 2 * j + 1]);
            if (k)
                c->sawym = 1;
            i += 2 * k;
        } else if (b == 0x80)
            break;
        else
            c->smp += b & 0x7F;
    }
    *pos = i;
    return 0;
}

static int conv_zsm(cv_t *c, const uint8_t *m, size_t n, em_t *e, vc_head *h, vc_tags *t)
{
    uint32_t loop;
    int loopok = 0, r, pass;
    uint64_t tl = 0, te;
    size_t pos = 16;
    (void)t;
    if (n < 16 || m[0] != 'z' || m[1] != 'm')
        return VC_E_FORMAT;
    if (m[2] != 1)
        return VC_E_FORMAT;
    loop = le24(m + 3);
    if (loop < 16 || loop >= n)
        loop = 0;
    c->zrate = (int)le16(m + 12);
    if (!c->zrate)
        c->zrate = 60;
    r = zsm_run(c, m, n, &pos, loop, &loopok, &tl, 0);
    if (r)
        return r;
    te = c->smp;
    if (tl >= te)
        loopok = 0;
    if (!c->sawym && !c->psgv)
        return VC_E_NOCHIP;
    h->chips = c->chips | (c->sawym ? VC_C_YM : 0);
    h->ymclk = c->sawym ? 3579545u : 0;
    h->psgv = c->psgv;
    {
        int lp = c->p->loops ? c->p->loops : 1;
        uint64_t tot = te + (loopok ? (uint64_t)(lp - 1) * (te - tl) : 0);
        h->ticks = tick_of(c, tot);
        h->loopt = loopok ? tick_of(c, te - tl) : 0;
    }
    head_out(e, c->p, h, t);
    c->smp = 0;
    c->dedupe = 0;
    pos = 16;
    for (pass = 1;; ++pass) {
        r = zsm_run(c, m, n, &pos, 0, &loopok, &tl, 1);
        if (r)
            return em_end(e, r);
        if (loopok && (!c->p->loops || pass < c->p->loops)) {
            at_now(c);
            em_loop(e);
            pos = loop;
            continue;
        }
        break;
    }
    at_now(c);
    return em_end(e, 0);
}

/*---------------------------------------------------------------- one file */
/* a VGM, VGZ or ZSM in memory: its reply; an error before the header: the
   error reply */
static int play_one(const uint8_t *in, size_t n, const char *name, unsigned http, int zip, int track, int tracks,
                    const vc_params *p, vc_out_fn out, void *octx)
{
    cv_t c;
    vc_head h;
    vc_tags t;
    em_t e;
    int r;
    em_init(&e, p, out, octx);
    memset(&c, 0, sizeof c);
    memset(&h, 0, sizeof h);
    memset(&t, 0, sizeof t);
    c.p = p;
    c.e = &e;
    h.http = http;
    h.track = zip ? track : 0;
    h.tracks = zip ? tracks : 0;
    if (zip)
        tag_utf8(t.s[5], (const uint8_t *)name, (size_t)-1);
    else
        url_name(t.s[5], name);
    c.s.m = in;
    c.s.n = n;
    if (n >= 2 && in[0] == 'z' && in[1] == 'm') {
        h.kind = VC_K_ZSM | zip;
        r = conv_zsm(&c, in, n, &e, &h, &t);
    } else {
        size_t d0 = gz_start(in, n);
        if (d0) {
            c.s.gz = 1;
            c.s.d0 = d0;
            c.s.inf = (tinfl_decompressor *)vmalloc(sizeof(tinfl_decompressor));
            c.s.dict = (uint8_t *)vmalloc(DICT);
            if (!c.s.inf || !c.s.dict) {
                vfree(c.s.inf);
                vfree(c.s.dict);
                return vc_error_reply(p, VC_E_NOMEM, http, (uint32_t)((sizeof(tinfl_decompressor) + DICT) >> 10) + 1,
                                      out, octx);
            }
            src_rewind(&c.s);
            h.kind = VC_K_VGZ | zip;
        } else
            h.kind = VC_K_VGM | zip;
        r = conv_vgm(&c, &e, &h, &t);
        if (c.s.gz) {
            vfree(c.s.inf);
            vfree(c.s.dict);
        }
    }
    if (r && !e.hdr)
        return r == VC_E_CANCEL ? r : vc_error_reply(p, r, http, 0, out, octx);
    return r;
}

static size_t filemax(const vc_params *p)
{
    return p->filemax ? p->filemax : VC_MODEM_FILEMAX;
}

static int is_music(const uint8_t *m, size_t n)
{
    return n >= 4 && (!memcmp(m, "Vgm ", 4) || (m[0] == 'z' && m[1] == 'm') || gz_start(m, n));
}

static int is_zip(const uint8_t *m, size_t n)
{
    return n >= 4 && (le32(m) == 0x04034B50 || le32(m) == 0x06054B50);
}

/*---------------------------------------------------------------- ZIP */
static int playable(const uint8_t *nm, unsigned l)
{
    static const char x[3][5] = { ".vgm", ".vgz", ".zsm" };
    int i, j;
    if (l < 5)
        return 0;
    for (i = 0; i < 3; ++i) {
        for (j = 0; j < 4 && lower(nm[l - 4 + j]) == x[i][j]; ++j)
            ;
        if (j == 4)
            return 1;
    }
    return 0;
}

typedef struct {
    uint32_t off, csize, usize, crc;
    unsigned method, flags, nlen, elen;
    char name[256];
} zent;

/* an entry's name without its folders */
static void zname(zent *z, const uint8_t *nm, unsigned nl)
{
    unsigned b = 0, j, k;
    for (j = 0; j < nl; ++j)
        if (nm[j] == '/')
            b = j + 1;
    k = nl - b;
    if (k > 255)
        k = 255;
    memcpy(z->name, nm + b, k);
    z->name[k] = 0;
}

/* the central directory: its playable entries counted (at most 255),
   track's into z: the count, or -1 damaged */
static int zip_index(const uint8_t *cd, size_t n, unsigned entries, int track, zent *z, int *found)
{
    size_t o = 0;
    unsigned i;
    int cnt = 0;
    *found = 0;
    for (i = 0; i < entries; ++i) {
        unsigned nl, el, cl;
        if (o + 46 > n || le32(cd + o) != 0x02014B50)
            return -1;
        nl = le16(cd + o + 28);
        el = le16(cd + o + 30);
        cl = le16(cd + o + 32);
        if (o + 46 + nl > n)
            return -1;
        if (playable(cd + o + 46, nl) && cnt < 255) {
            ++cnt;
            if (cnt == track) {
                zname(z, cd + o + 46, nl);
                z->flags = le16(cd + o + 8);
                z->method = le16(cd + o + 10);
                z->csize = le32(cd + o + 20);
                z->usize = le32(cd + o + 24);
                z->crc = le32(cd + o + 16);
                z->nlen = nl;
                z->elen = el;
                z->off = le32(cd + o + 42);
                *found = 1;
            }
        }
        o += 46 + nl + el + cl;
    }
    return cnt;
}

/* the end of central directory record in the last n bytes: its offset, -1 */
static long zip_eocd(const uint8_t *m, size_t n)
{
    long i;
    if (n < 22)
        return -1;
    for (i = (long)n - 22; i >= 0 && i >= (long)n - 65557; --i)
        if (le32(m + i) == 0x06054B50)
            return i;
    return -1;
}

/* an entry's data (at d, csize bytes) as the file: stored, or inflated
   into a buffer of ours (*own) */
static int zip_data(const uint8_t *d, const zent *z, const vc_params *p, const uint8_t **f, size_t *fn, uint8_t **own)
{
    *own = NULL;
    if (z->usize > filemax(p) || z->csize > filemax(p))
        return VC_E_FILEBIG;
    if (z->method == 0) {
        *f = d;
        *fn = z->csize;
        return 0;
    }
    if (z->method != 8)
        return VC_E_NOCHIP;
    *own = (uint8_t *)vmalloc(z->usize ? z->usize : 1);
    if (!*own)
        return VC_E_NOMEM;
    *fn = vp_tinfl_decompress_mem_to_mem(*own, z->usize, d, z->csize, 0);
    if (*fn != z->usize) {
        vfree(*own);
        *own = NULL;
        return VC_E_DAMAGED;
    }
    *f = *own;
    return 0;
}

static int play_entry(const uint8_t *d, const zent *z, unsigned http, int track, int tracks, const vc_params *p,
                      vc_out_fn out, void *octx)
{
    const uint8_t *f;
    size_t fn;
    uint8_t *own;
    int r = zip_data(d, z, p, &f, &fn, &own);
    if (r)
        return vc_error_reply(p, r, http, r == VC_E_FILEBIG ? (uint32_t)(filemax(p) >> 10) : 0, out, octx);
    if (!is_music(f, fn))
        r = vc_error_reply(p, VC_E_FORMAT, http, 0, out, octx);
    else
        r = play_one(f, fn, z->name, http, VC_K_ZIP, track, tracks, p, out, octx);
    vfree(own);
    return r;
}

/* a ZIP wholly in memory */
static int play_zip_mem(const uint8_t *m, size_t n, unsigned http, const vc_params *p, vc_out_fn out, void *octx)
{
    long e = zip_eocd(m, n);
    uint32_t cdo, cds;
    unsigned ents;
    zent z;
    int found, cnt, track = p->track ? p->track : 1;
    size_t lo, d;
    if (e < 0)
        return vc_error_reply(p, VC_E_DAMAGED, http, 0, out, octx);
    ents = le16(m + e + 10);
    cds = le32(m + e + 12);
    cdo = le32(m + e + 16);
    if ((size_t)cdo + cds > n)
        return vc_error_reply(p, VC_E_DAMAGED, http, 0, out, octx);
    cnt = zip_index(m + cdo, cds, ents, track, &z, &found);
    if (cnt < 0)
        return vc_error_reply(p, VC_E_DAMAGED, http, 0, out, octx);
    if (!found)
        return vc_error_reply(p, VC_E_NOTRACK, http, 0, out, octx);
    lo = z.off;
    if (lo + 30 > n || le32(m + lo) != 0x04034B50)
        return vc_error_reply(p, VC_E_DAMAGED, http, 0, out, octx);
    d = lo + 30 + le16(m + lo + 26) + le16(m + lo + 28);
    if (d + z.csize > n)
        return vc_error_reply(p, VC_E_DAMAGED, http, 0, out, octx);
    return play_entry(m + d, &z, http, track, cnt, p, out, octx);
}

int vc_play_mem(const uint8_t *in, size_t n, const char *name, unsigned http, const vc_params *p, vc_out_fn out,
                void *octx)
{
    held = 0;
    vc_peak = 0;
    if (is_zip(in, n))
        return play_zip_mem(in, n, http, p, out, octx);
    if (n > filemax(p))
        return vc_error_reply(p, VC_E_FILEBIG, http, (uint32_t)(filemax(p) >> 10), out, octx);
    if (!is_music(in, n))
        return vc_error_reply(p, VC_E_FORMAT, http, 0, out, octx);
    return play_one(in, n, name, http, 0, 0, 0, p, out, octx);
}

/*---------------------------------------------------------------- by URL */
/* a body into a buffer of at most cap bytes */
typedef struct {
    vc_sink s;
    unsigned status;
    int partial, over;
    long total;
    uint8_t *b;
    size_t n, cap, have, want;      /* (want: a Range's length, else 0) */
} col_t;

static int col_begin(vc_sink *s, unsigned status, int partial, long total)
{
    col_t *c = (col_t *)s;
    c->status = status;
    c->partial = partial;
    c->total = total;
    if (status != 200 && status != 206)
        return 1;
    if (!partial && total >= 0 && (size_t)total > c->cap) {
        c->over = 1;
        return 1;
    }
    return 0;
}

static int col_data(vc_sink *s, const uint8_t *p, size_t n)
{
    col_t *c = (col_t *)s;
    /* a Range asked by its numbers: its bytes only, then done (vgmrips.net's
       server sends from the start to the file's end whatever the Range says) */
    if (c->partial && c->want) {
        if (c->n >= c->want)
            return 1;
        if (c->n + n > c->want)
            n = c->want - c->n;
    }
    if (c->n + n > c->cap) {
        c->over = 1;
        return 1;
    }
    if (c->n + n > c->have) {
        /* (the size known: that; else 16 KB, then twice as much, at most cap) */
        size_t want = c->total >= 0 && !c->partial && (size_t)c->total <= c->cap ? (size_t)c->total
                    : c->partial ? c->cap : c->have ? c->have * 2 : 16384;
        uint8_t *nb;
        if (want < c->n + n)
            want = c->n + n;
        if (want > c->cap)
            want = c->cap;
        nb = (uint8_t *)vmalloc(want ? want : 1);
        if (!nb)
            return VC_E_NOMEM;
        if (c->b) {
            memcpy(nb, c->b, c->n);
            vfree(c->b);
        }
        c->b = nb;
        c->have = want;
    }
    memcpy(c->b + c->n, p, n);
    c->n += n;
    return c->partial && c->want && c->n >= c->want ? 1 : 0;
}

static void col_init(col_t *c, size_t cap)
{
    memset(c, 0, sizeof *c);
    c->s.begin = col_begin;
    c->s.data = col_data;
    c->cap = cap;
    c->total = -1;
}

/* (a server that answers 200 to a Range: the ZIP walked from its start by
   its local headers, the track's entry kept, then the connection closed) */
typedef struct {
    vc_sink s;
    unsigned status;
    int track, idx, err, done;
    uint8_t h[30 + 1024];
    size_t hn, need;
    int state;                  /* 0 a local header, 1 its name, 2 the extra and data passed over, 3 the data kept */
    uint32_t left;
    zent z;
    uint8_t *b;
    size_t bn;
    const vc_params *p;
} zwalk_t;

static int zw_begin(vc_sink *s, unsigned status, int partial, long total)
{
    zwalk_t *w = (zwalk_t *)s;
    (void)partial;
    (void)total;
    w->status = status;
    return status == 200 ? 0 : 1;
}

static int zw_data(vc_sink *s, const uint8_t *p, size_t n)
{
    zwalk_t *w = (zwalk_t *)s;
    while (n) {
        if (w->state < 2) {
            size_t k = w->need - w->hn;
            if (k > n)
                k = n;
            memcpy(w->h + w->hn, p, k);
            w->hn += k;
            p += k;
            n -= k;
            if (w->hn < w->need)
                return 0;
            if (w->state == 0) {
                uint32_t sig = le32(w->h);
                unsigned nl;
                if (sig == 0x02014B50 || sig == 0x06054B50) {
                    w->err = VC_E_NOTRACK;
                    return 1;
                }
                if (sig != 0x04034B50) {
                    w->err = VC_E_DAMAGED;
                    return 1;
                }
                nl = le16(w->h + 26);
                if (30 + nl > sizeof w->h) {
                    w->err = VC_E_DAMAGED;
                    return 1;
                }
                w->z.flags = le16(w->h + 6);
                w->z.method = le16(w->h + 8);
                w->z.csize = le32(w->h + 18);
                w->z.usize = le32(w->h + 22);
                w->z.nlen = nl;
                w->z.elen = le16(w->h + 28);
                w->need = 30 + nl;
                w->state = 1;
                continue;
            }
            {
                int mine;
                if ((w->z.flags & 8) && !w->z.csize) {
                    w->err = VC_E_DAMAGED;
                    return 1;
                }
                mine = playable(w->h + 30, w->z.nlen) && ++w->idx == w->track;
                zname(&w->z, w->h + 30, w->z.nlen);
                if (mine) {
                    if (w->z.usize > filemax(w->p) || w->z.csize > filemax(w->p)) {
                        w->err = VC_E_FILEBIG;
                        return 1;
                    }
                    w->b = (uint8_t *)vmalloc(w->z.csize ? w->z.csize : 1);
                    if (!w->b) {
                        w->err = VC_E_NOMEM;
                        return 1;
                    }
                    w->bn = 0;
                }
                w->state = mine ? 3 : 2;
                w->left = w->z.elen;
                w->need = w->z.csize;
                continue;
            }
        }
        if (w->left) {
            size_t k = w->left < n ? w->left : n;
            w->left -= (uint32_t)k;
            p += k;
            n -= k;
            continue;
        }
        if (w->need) {
            size_t k = w->need < n ? w->need : n;
            if (w->state == 3) {
                memcpy(w->b + w->bn, p, k);
                w->bn += k;
            }
            w->need -= k;
            p += k;
            n -= k;
        }
        if (!w->need) {
            if (w->state == 3) {
                w->done = 1;
                return 1;
            }
            w->state = 0;
            w->hn = 0;
            w->need = 30;
        }
    }
    if (w->state == 3 && !w->need && !w->left) {
        w->done = 1;
        return 1;
    }
    return 0;
}

static int play_zip_walk(const char *url, const vc_params *p, vc_get_fn get, void *gctx, vc_out_fn out, void *octx)
{
    zwalk_t w;
    int r, track = p->track ? p->track : 1;
    memset(&w, 0, sizeof w);
    w.s.begin = zw_begin;
    w.s.data = zw_data;
    w.track = track;
    w.need = 30;
    w.p = p;
    r = get(gctx, url, NULL, &w.s);
    if (w.done) {
        r = play_entry(w.b, &w.z, w.status, track, 0, p, out, octx);
        vfree(w.b);
        return r;
    }
    vfree(w.b);
    if (w.err)
        return vc_error_reply(p, w.err, w.status, w.err == VC_E_FILEBIG ? (uint32_t)(filemax(p) >> 10) : 0, out, octx);
    if (w.status != 200)
        return vc_error_reply(p, w.status ? VC_E_HTTP : (r ? r : VC_E_NET), w.status, 0, out, octx);
    return vc_error_reply(p, r ? r : VC_E_NOTRACK, w.status, 0, out, octx);
}

static void range_of(char *s, unsigned long a, unsigned long b)
{
    /* "bytes=a-b" without the C library's printf */
    char t[24];
    int i, k;
    unsigned long v[2];
    v[0] = a;
    v[1] = b;
    memcpy(s, "bytes=", 6);
    s += 6;
    for (k = 0; k < 2; ++k) {
        i = 0;
        do {
            t[i++] = (char)('0' + v[k] % 10);
            v[k] /= 10;
        } while (v[k]);
        while (i)
            *s++ = t[--i];
        *s++ = k ? 0 : '-';
    }
}

/* The last ZIP's facts, kept between songs (each song is a request of its
   own, AT+VCHIP's): its size, how its server answers Range, its central
   directory, and the next track's entry when it came with this one's; so
   a pack's next track costs one request, or none. One URL at a time, at
   most p->cachemax bytes (the central directory and the next entry), let
   go for another URL (vc_cache_trim, vc_cache_free). The size is checked
   against each answer's Content-Range; facts the file no longer has: the
   cache dropped and the track asked again from the start (ZR_STALE). */
static struct {
    char *url;
    long total;                 /* the file's size */
    int bad;                    /* "bytes=-n" answered with the file's start (vgmrips.net) */
    int norange;                /* Range answered 200 (the ZIP walked) */
    uint8_t *cd;                /* its central directory (NULL: not kept) */
    uint32_t cds;
    unsigned ents;
    int ptrack;                 /* the track whose entry is in pb (0: none) */
    uint32_t poff;              /* (its local header's offset) */
    uint8_t *pb;                /* its local header and data (and up to 63 bytes more) */
    size_t pn;
} zc;

#define ZR_STALE (-100)         /* (not a status: the cache's facts are not the file's) */
#define ZR_WALK  (-101)         /* (not a status: a server without Range) */

static void *zc_malloc(size_t n)
{
    size_t *q = (size_t *)malloc(n + sizeof(size_t));
    if (!q)
        return NULL;
    *q = n;
    cheld += n;
    if (held + cheld > vc_peak)
        vc_peak = held + cheld;
    return q + 1;
}

static void zc_free(void *q)
{
    size_t *p;
    if (!q)
        return;
    p = (size_t *)q - 1;
    cheld -= *p;
    free(p);
}

/* a buffer of ours (vmalloc's) given to the cache, made n bytes */
static uint8_t *to_cache(uint8_t *b, size_t n)
{
    size_t *p = (size_t *)b - 1, *q;
    held -= *p;
    if (n < *p && (q = (size_t *)realloc(p, n + sizeof(size_t))) != NULL)
        p = q;
    if (n < *p)
        *p = n;
    cheld += *p;
    return (uint8_t *)(p + 1);
}

static void cache_pf_free(void)
{
    zc_free(zc.pb);
    zc.pb = NULL;
    zc.pn = 0;
    zc.ptrack = 0;
    zc.poff = 0;
}

void vc_cache_free(void)
{
    cache_pf_free();
    zc_free(zc.cd);
    zc_free(zc.url);
    memset(&zc, 0, sizeof zc);
}

void vc_cache_trim(const char *url, int track)
{
    if (zc.url && (!url || strcmp(zc.url, url)))
        vc_cache_free();
    if (zc.ptrack && zc.ptrack != (track ? track : 1))
        cache_pf_free();
}

size_t vc_cache_held(void)
{
    return cheld;
}

static size_t cachemax(const vc_params *p)
{
    return p->cachemax ? p->cachemax : VC_ZIP_CACHEMAX;
}

static void cache_set(const char *url, long total, int bad, int norange)
{
    if (!zc.url || strcmp(zc.url, url)) {
        size_t l = strlen(url);
        vc_cache_free();
        zc.url = (char *)zc_malloc(l + 1);
        if (!zc.url)
            return;
        memcpy(zc.url, url, l + 1);
    }
    zc.total = total;
    zc.bad = bad;
    zc.norange = norange;
}

/* a ZIP's central directory, from its end (cached: the size and the
   server's ways known, the end asked by its numbers): *cdb (vmalloc's, the
   central directory at its start), 0; else a VC_E_* (*http, *detail for
   its reply), ZR_WALK or ZR_STALE */
static int zip_cd(const char *url, vc_get_fn get, void *gctx, int cached, uint8_t **cdb, uint32_t *cdsp,
                  unsigned *entsp, long *totalp, int *badp, unsigned *http, uint32_t *detail)
{
    col_t t, cd;
    char rg[64];
    int r;
    long e, base, tot;
    uint32_t cdo, cds;
    unsigned ents;
    *cdb = NULL;
    *http = 206;
    *detail = 0;
    *badp = 0;
    int numbers = cached;       /* (the end asked by its numbers) */
    col_init(&t, VC_ZIP_TAIL + 1024);
    if (!cached) {
        r = get(gctx, url, "bytes=-8192", &t.s);
        if (!r && t.status == 200) {
            vfree(t.b);
            *http = 200;
            return ZR_WALK;
        }
        if (r || t.status != 206) {
            vfree(t.b);
            *http = t.status;
            return r ? r : VC_E_HTTP;
        }
        if (t.total < 0 || (!t.b && !t.over)) {
            vfree(t.b);
            return VC_E_DAMAGED;
        }
        tot = t.total;
        e = t.over || !t.b ? -1 : zip_eocd(t.b, t.n);
        if (t.over || ((e < 0 || (size_t)e + 22 + le16(t.b + e + 20) != t.n) && t.total > (long)t.n)) {
            /* a server that answers "bytes=-8192" with the file's start
               (vgmrips.net's: "bytes 0-8192/total"): the end asked again
               by its numbers, now that the size is known */
            vfree(t.b);
            *badp = 1;
            numbers = 1;
        }
    } else {
        tot = zc.total;
        *badp = zc.bad;
    }
    if (numbers) {
        col_init(&t, VC_ZIP_TAIL + 1024);
        t.want = (size_t)(tot > 8192 ? 8192 : tot);
        range_of(rg, (unsigned long)(tot - (long)t.want), (unsigned long)tot - 1);
        r = get(gctx, url, rg, &t.s);
        if (r || t.status != 206) {
            vfree(t.b);
            *http = t.status;
            return !r && cached ? ZR_STALE : r ? r : VC_E_HTTP;
        }
        if (t.over || t.total != tot || !t.b || t.n != t.want) {
            vfree(t.b);
            return cached ? ZR_STALE : VC_E_DAMAGED;
        }
        e = zip_eocd(t.b, t.n);
    }
    base = tot - (long)t.n;
    if (e < 0) {
        vfree(t.b);
        return cached ? ZR_STALE : VC_E_FORMAT;
    }
    ents = le16(t.b + e + 10);
    cds = le32(t.b + e + 12);
    cdo = le32(t.b + e + 16);
    if ((long)cdo >= base && (long)cdo + (long)cds <= tot) {
        memmove(t.b, t.b + (cdo - base), cds);
        *cdb = t.b;
    } else {
        vfree(t.b);
        if (cds > VC_ZIP_CDMAX) {
            *detail = (uint32_t)(cds >> 10) + 1;
            return VC_E_NOMEM;
        }
        col_init(&cd, cds);
        cd.want = cds;
        range_of(rg, cdo, (unsigned long)cdo + cds - 1);
        r = get(gctx, url, rg, &cd.s);
        if (r || cd.status != 206 || cd.n != cds || (cd.total >= 0 && cd.total != tot)) {
            vfree(cd.b);
            *http = cd.status;
            if (!r && cached)
                return ZR_STALE;
            return r ? r : cd.status == 206 ? VC_E_DAMAGED : VC_E_HTTP;
        }
        *cdb = cd.b;
    }
    *cdsp = cds;
    *entsp = ents;
    *totalp = tot;
    return 0;
}

/* a ZIP's entry (and the next's) by Range: its bytes from the start in b
   (n1), then the next's in b2 (n2), then done */
typedef struct {
    vc_sink s;
    unsigned status;
    long total;
    uint8_t *b, *b2;
    size_t n, n1, n2;
} ent_t;

static int ent_begin(vc_sink *s, unsigned status, int partial, long total)
{
    ent_t *c = (ent_t *)s;
    (void)partial;
    c->status = status;
    c->total = total;
    return status == 206 ? 0 : 1;
}

static int ent_data(vc_sink *s, const uint8_t *p, size_t n)
{
    ent_t *c = (ent_t *)s;
    while (n && c->n < c->n1 + c->n2) {
        size_t k;
        if (c->n < c->n1) {
            k = c->n1 - c->n < n ? c->n1 - c->n : n;
            memcpy(c->b + c->n, p, k);
        } else {
            k = c->n1 + c->n2 - c->n < n ? c->n1 + c->n2 - c->n : n;
            memcpy(c->b2 + (c->n - c->n1), p, k);
        }
        c->n += k;
        p += k;
        n -= k;
    }
    /* (vgmrips.net's server sends to the file's end whatever the Range
       says: what was asked, then closed) */
    return c->n >= c->n1 + c->n2 ? 1 : 0;
}

/* a local header at b (n bytes) whose data (z's csize) is all there: the
   data's offset, else 0; strict: its method, name's length, CRC and sizes
   z's too (the central directory's: the cache's, perhaps not the file's) */
static size_t local_data(const uint8_t *b, size_t n, const zent *z, int strict)
{
    size_t d;
    if (n < 30 || le32(b) != 0x04034B50)
        return 0;
    if (strict && (le16(b + 8) != z->method || le16(b + 26) != z->nlen ||
                   (!(le16(b + 6) & 8) && (le32(b + 14) != z->crc || le32(b + 18) != z->csize || le32(b + 22) != z->usize))))
        return 0;
    d = 30 + le16(b + 26) + le16(b + 28);
    return d + z->csize <= n ? d : 0;
}

/* a ZIP's track by Range; cached: from the cache's facts (ZR_STALE: they
   are not the file's, nothing sent yet) */
static int zip_try(const char *url, const vc_params *p, vc_get_fn get, void *gctx, vc_out_fn out, void *octx,
                   int cached)
{
    uint8_t *cdb = NULL;
    const uint8_t *cdp;
    uint32_t cds, detail;
    unsigned ents, http;
    long total;
    int r, bad = 0, found, found2 = 0, cnt, track = p->track ? p->track : 1;
    zent z, z2;
    if (cached && zc.norange)
        return play_zip_walk(url, p, get, gctx, out, octx);
    if (cached && zc.cd) {
        cdp = zc.cd;
        cds = zc.cds;
        ents = zc.ents;
        total = zc.total;
    } else {
        r = zip_cd(url, get, gctx, cached, &cdb, &cds, &ents, &total, &bad, &http, &detail);
        if (r == ZR_WALK) {
            cache_set(url, -1, 0, 1);
            return play_zip_walk(url, p, get, gctx, out, octx);
        }
        if (r == ZR_STALE)
            return r;
        if (r)
            return vc_error_reply(p, r, http, detail, out, octx);
        cdp = cdb;
    }
    cnt = zip_index(cdp, cds, ents, track, &z, &found);
    if (cnt < 0 || !found) {
        vfree(cdb);
        if (cached)
            return ZR_STALE;
        return vc_error_reply(p, cnt < 0 ? VC_E_DAMAGED : VC_E_NOTRACK, 206, 0, out, octx);
    }
    if (cnt > track)
        zip_index(cdp, cds, ents, track + 1, &z2, &found2);
    if (cdb) {
        /* the facts kept, and the central directory if it fits */
        cache_set(url, total, bad, 0);
        if (zc.url && !zc.cd && cds <= cachemax(p)) {
            zc.cd = to_cache(cdb, cds);
            zc.cds = cds;
            zc.ents = ents;
        } else
            vfree(cdb);
        cdb = NULL;
    }
    if (z.csize > filemax(p) || z.usize > filemax(p))
        return vc_error_reply(p, VC_E_FILEBIG, 206, (uint32_t)(filemax(p) >> 10), out, octx);
    if (zc.ptrack == track && zc.pb) {
        /* fetched with the track before it: no request */
        size_t d = zc.poff == z.off ? local_data(zc.pb, zc.pn, &z, 1) : 0;
        if (d) {
            r = play_entry(zc.pb + d, &z, 206, track, cnt, p, out, octx);
            cache_pf_free();
            return r;
        }
        cache_pf_free();
    }
    {
        /* the entry (its local header's name and extra may be longer than
           the central directory's: 64 bytes more); and the next track's
           when it follows (its local header within VC_ZIP_GAP of this
           data's end), both fit the cache, and this one's playing still
           has filemax: then kept for it */
        unsigned long a = z.off, b = a + 30 + z.nlen + z.elen + z.csize + 64 - 1, a2 = 0, b2 = 0;
        char rg[64];
        size_t d, keep = zc.cd ? zc.cds : 0, own = z.method == 8 ? z.usize : 0;
        ent_t en;
        if ((long)a + 30 > total)
            return cached ? ZR_STALE : vc_error_reply(p, VC_E_DAMAGED, 206, 0, out, octx);
        if ((long)b >= total)
            b = (unsigned long)total - 1;
        memset(&en, 0, sizeof en);
        en.s.begin = ent_begin;
        en.s.data = ent_data;
        en.total = -1;
        en.n1 = b - a + 1;
        if (found2 && zc.url && z2.off >= a + 30 + z.nlen + z.csize && z2.off - (a + 30 + z.nlen + z.csize) <= VC_ZIP_GAP &&
            (z2.method == 0 || z2.method == 8) && z2.csize <= filemax(p) && z2.usize <= filemax(p)) {
            a2 = z2.off;
            b2 = a2 + 30 + z2.nlen + z2.elen + z2.csize + 64 - 1;
            if ((long)b2 >= total)
                b2 = (unsigned long)total - 1;
            if (a2 <= b2 && keep + (b2 - a2 + 1) <= cachemax(p) && (a2 - a) + (b2 - a2 + 1) + own + keep <= filemax(p)) {
                en.n1 = a2 - a;
                en.n2 = b2 - a2 + 1;
            }
        }
        en.b = (uint8_t *)vmalloc(en.n1);
        if (!en.b)
            return vc_error_reply(p, VC_E_NOMEM, 206, (uint32_t)(en.n1 >> 10) + 1, out, octx);
        if (en.n2 && (en.b2 = (uint8_t *)zc_malloc(en.n2)) == NULL)
            en.n2 = 0;
        range_of(rg, a, a + en.n1 + en.n2 - 1);
        r = get(gctx, url, rg, &en.s);
        if (r || en.status != 206) {
            vfree(en.b);
            zc_free(en.b2);
            if (cached && !r)
                return ZR_STALE;
            return vc_error_reply(p, r ? r : VC_E_HTTP, en.status, 0, out, octx);
        }
        d = local_data(en.b, en.n < en.n1 ? en.n : en.n1, &z, cached);
        if (!d || (en.total >= 0 && en.total != total)) {
            vfree(en.b);
            zc_free(en.b2);
            return cached ? ZR_STALE : vc_error_reply(p, VC_E_DAMAGED, 206, 0, out, octx);
        }
        if (en.n2 && en.n == en.n1 + en.n2 && local_data(en.b2, en.n2, &z2, 1)) {
            zc.ptrack = track + 1;
            zc.poff = (uint32_t)a2;
            zc.pb = en.b2;
            zc.pn = en.n2;
        } else
            zc_free(en.b2);
        r = play_entry(en.b + d, &z, 206, track, cnt, p, out, octx);
        vfree(en.b);
        return r;
    }
}

static int play_zip_url(const char *url, const vc_params *p, vc_get_fn get, void *gctx, vc_out_fn out, void *octx)
{
    int r;
    vc_cache_trim(url, p->track);
    if (zc.url) {
        r = zip_try(url, p, get, gctx, out, octx, 1);
        if (r != ZR_STALE)
            return r;
        /* (the file changed: from the start, once) */
        vc_cache_free();
    }
    r = zip_try(url, p, get, gctx, out, octx, 0);
    return r == ZR_STALE ? vc_error_reply(p, VC_E_DAMAGED, 206, 0, out, octx) : r;
}

static int is_zip_url(const char *url)
{
    const char *e = url;
    while (*e && *e != '?' && *e != '#')
        ++e;
    return e - url > 4 && e[-4] == '.' && lower(e[-3]) == 'z' && lower(e[-2]) == 'i' && lower(e[-1]) == 'p';
}

int vc_play_url(const char *url, const vc_params *p, vc_get_fn get, void *gctx, vc_out_fn out, void *octx)
{
    col_t c;
    int r;
    held = 0;
    vc_peak = cheld;
    if (is_zip_url(url))
        return play_zip_url(url, p, get, gctx, out, octx);
    vc_cache_free();
    col_init(&c, filemax(p));
    r = get(gctx, url, NULL, &c.s);
    if (c.over) {
        vfree(c.b);
        return vc_error_reply(p, VC_E_FILEBIG, c.status, (uint32_t)(filemax(p) >> 10), out, octx);
    }
    if (r || c.status != 200) {
        vfree(c.b);
        return vc_error_reply(p, r ? r : VC_E_HTTP, c.status, 0, out, octx);
    }
    if (is_zip(c.b, c.n))
        r = play_zip_mem(c.b, c.n, c.status, p, out, octx);
    else if (!is_music(c.b, c.n))
        r = vc_error_reply(p, VC_E_FORMAT, c.status, 0, out, octx);
    else
        r = play_one(c.b, c.n, url, c.status, 0, 0, 0, p, out, octx);
    vfree(c.b);
    return r;
}
