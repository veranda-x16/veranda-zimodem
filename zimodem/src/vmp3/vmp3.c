/* vmp3: an MP3 radio stream made into what the Commander X16 plays through
   VERA's PCM FIFO (vmp3.h; ../../../MP3.md). MIT licence (see LICENSE.vpic). */
#include "vmp3.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define MINIMP3_NO_SIMD
#include "minimp3/minimp3.h"

size_t vm_peak = 0;
long vm_frames = 0;
static size_t held = 0;

static void *vm_alloc(size_t n)
{
    size_t *p = (size_t *)malloc(n + sizeof(size_t));
    if (p == NULL)
        return NULL;
    *p = n;
    held += n;
    if (held > vm_peak)
        vm_peak = held;
    return p + 1;
}

static void vm_release(void *q)
{
    size_t *p;
    if (q == NULL)
        return;
    p = (size_t *)q - 1;
    held -= *p;
    free(p);
}

static void le16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t *p, uint32_t v) { le16(p, v & 0xFFFF); le16(p + 2, v >> 16); }
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* a in s (any case) */
static int has(const char *s, const char *a)
{
    size_t n = strlen(a), i;
    if (s == NULL)
        return 0;
    for (; *s; ++s) {
        for (i = 0; i < n && s[i] && lower((unsigned char)s[i]) == a[i]; ++i)
            ;
        if (i == n)
            return 1;
    }
    return 0;
}

/* floor(a / b), b > 0 (C's division truncates; Python's model floors) */
static int64_t fdiv(int64_t a, int64_t b)
{
    int64_t q = a / b;
    if ((a % b) != 0 && a < 0)
        --q;
    return q;
}

int vm_parse_params(const char *s, vm_params *p)
{
    char *e;
    long v = strtol(s, &e, 10), f;
    if (e == s || *e != ',' || v < VM_VRATE_MIN || v > VM_VRATE_MAX)
        return VM_E_ARGS;
    s = e + 1;
    f = strtol(s, &e, 10);
    if (e == s || *e != 0 || !vm_params_ok((unsigned)v, (int)f))
        return VM_E_ARGS;
    p->vrate = (unsigned)v;
    p->fmt = (int)f;
    return 0;
}

/* 25,000,000 / 512 x vrate / 128 Hz = 390,625 x vrate / 1024 */
unsigned long vm_out_centihz(unsigned vrate)
{
    return (unsigned long)(((uint64_t)39062500 * vrate + 512) / 1024);
}

/*---------------------------------------------------------------- IMA ADPCM */
static const int16_t ima_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
static const int8_t ima_index[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

/* the difference a magnitude m (0-7) makes at a step, at most 32767 (so
   that the X16's 16-bit sum overflows only into its clamp) */
static int ima_diff(int step, int m)
{
    int d = step >> 3;
    if (m & 4)
        d += step;
    if (m & 2)
        d += step >> 1;
    if (m & 1)
        d += step >> 2;
    return d > 32767 ? 32767 : d;
}

static int ima_one(vm_ima *s, int nib)
{
    int d = ima_diff(ima_step[s->index], nib & 7);
    s->pred += nib & 8 ? -d : d;
    if (s->pred > 32767)
        s->pred = 32767;
    else if (s->pred < -32768)
        s->pred = -32768;
    s->index += ima_index[nib & 7];
    if (s->index < 0)
        s->index = 0;
    else if (s->index > 88)
        s->index = 88;
    return s->pred;
}

/* the nibble whose step lands nearest x (IMA's own choice: the magnitude
   bits from the top, each taken while the rest still reaches) */
static int ima_pick(const vm_ima *s, int x)
{
    int step = ima_step[s->index], diff = x - s->pred, nib = 0;
    if (diff < 0) {
        nib = 8;
        diff = -diff;
    }
    if (diff >= step) {
        nib |= 4;
        diff -= step;
    }
    step >>= 1;
    if (diff >= step) {
        nib |= 2;
        diff -= step;
    }
    step >>= 1;
    if (diff >= step)
        nib |= 1;
    return nib;
}

void vm_ima_encode(vm_ima *s, const int16_t *x, size_t n, uint8_t *out)
{
    size_t i;
    for (i = 0; i < n; ++i) {
        int nib = ima_pick(s, x[i]);
        ima_one(s, nib);
        if (i & 1)
            out[i >> 1] |= (uint8_t)(nib << 4);
        else
            out[i >> 1] = (uint8_t)nib;
    }
}

void vm_ima_decode(vm_ima *s, const uint8_t *in, size_t n, int16_t *x)
{
    size_t i;
    for (i = 0; i < n; ++i)
        x[i] = (int16_t)ima_one(s, i & 1 ? in[i >> 1] >> 4 : in[i >> 1] & 15);
}

/*---------------------------------------------------------------- the resampler */
/* A polyphase windowed sinc: the prototype (vm_proto.c, 8 zero crossings
   of 64 points) stretched to the lower rate's Nyquist x 0.9, 64 phases and
   a 65th, each normalised to a gain of exactly 1 (Q14), the output between
   two phases by linear interpolation. All integers. */
#define RS_P    64
#define RS_Z    8
extern const int16_t vm_proto[RS_Z * 64 + 1];

struct vm_rs {
    int k;                      /* taps each side: an output at input i + f uses i - k + 1 .. i + k */
    size_t cap, hn;
    uint64_t pos, step;         /* 32.32, input samples from h[0] */
    int16_t *c;                 /* (RS_P + 1) x 2k */
    int16_t *h;                 /* the input kept */
};

static uint32_t rs_d(unsigned long src, unsigned vrate)
{
    uint64_t r = ((uint64_t)src << 26) / ((uint64_t)390625 * vrate);       /* src / out, Q16 */
    if (r < 65536)
        r = 65536;
    return (uint32_t)(r * 10 / 9);
}

static int rs_k(uint32_t d)
{
    return (int)(((uint64_t)RS_Z * d + 65535) >> 16);
}

size_t vm_rs_bytes(unsigned long src, unsigned vrate)
{
    int k = rs_k(rs_d(src, vrate));
    return sizeof(vm_rs) + (size_t)(RS_P + 1) * 2 * k * 2 + (size_t)(2 * k + 1152 + 2) * 2;
}

vm_rs *vm_rs_new(unsigned long src, unsigned vrate)
{
    uint32_t d = rs_d(src, vrate);
    int k = rs_k(d), n = 2 * k, p, j;
    vm_rs *r = n > 320 ? NULL : (vm_rs *)vm_alloc(sizeof(vm_rs));
    if (r == NULL)
        return NULL;
    memset(r, 0, sizeof *r);
    r->k = k;
    r->cap = (size_t)n + 1152 + 2;
    r->c = (int16_t *)vm_alloc((size_t)(RS_P + 1) * n * 2);
    r->h = (int16_t *)vm_alloc(r->cap * 2);
    if (r->c == NULL || r->h == NULL) {
        vm_rs_free(r);
        return NULL;
    }
    r->step = ((uint64_t)src << 42) / ((uint64_t)390625 * vrate);
    for (p = 0; p <= RS_P; ++p) {
        int32_t v[2 * 160];
        int64_t sum = 0, got = 0;
        int16_t *c = r->c + (size_t)p * n;
        int big = 0;
        for (j = 0; j < n; ++j) {
            int64_t t = (int64_t)(j - k + 1) * RS_P - p;
            uint64_t x;
            if (t < 0)
                t = -t;
            x = ((uint64_t)t << 24) / d;            /* the prototype's index, Q8 */
            if (x >= (uint64_t)RS_Z * 64 * 256)
                v[j] = 0;
            else {
                int a = (int)(x >> 8), f = (int)(x & 255);
                v[j] = (vm_proto[a] * (256 - f) + vm_proto[a + 1] * f + 128) >> 8;
            }
            sum += v[j];
        }
        for (j = 0; j < n; ++j) {
            c[j] = (int16_t)fdiv((int64_t)v[j] * 32768 + sum, 2 * sum);
            got += c[j];
            if (c[j] > c[big])
                big = j;
        }
        c[big] = (int16_t)(c[big] + (16384 - got));
    }
    r->hn = (size_t)k - 1;
    memset(r->h, 0, r->hn * 2);
    r->pos = (uint64_t)(k - 1) << 32;
    return r;
}

void vm_rs_free(vm_rs *r)
{
    if (r == NULL)
        return;
    vm_release(r->c);
    vm_release(r->h);
    vm_release(r);
}

/* outputs while the input kept reaches, at most cap */
static size_t rs_make(vm_rs *r, int16_t *y, size_t cap)
{
    size_t m = 0, n = (size_t)r->k * 2;
    while (m < cap) {
        size_t i = (size_t)(r->pos >> 32);
        uint32_t f = (uint32_t)r->pos;
        const int16_t *x, *c0, *c1;
        int64_t a0 = 0, a1 = 0, v;
        int p = (int)(f >> 26), j;
        int64_t al = (f >> 10) & 0xFFFF;
        if (i + r->k >= r->hn)
            break;
        x = r->h + i - r->k + 1;
        c0 = r->c + (size_t)p * n;
        c1 = c0 + n;
        for (j = 0; j < (int)n; ++j) {
            a0 += (int32_t)c0[j] * x[j];
            a1 += (int32_t)c1[j] * x[j];
        }
        v = (a0 * (65536 - al) + a1 * al + ((int64_t)1 << 29)) >> 30;
        y[m++] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        r->pos += r->step;
    }
    return m;
}

static size_t rs_feed(vm_rs *r, const int16_t *x, size_t n)
{
    size_t lo = (size_t)(r->pos >> 32) + 1 - (size_t)r->k, k;
    if (lo > 0 && lo <= r->hn) {        /* what no output needs any more */
        memmove(r->h, r->h + lo, (r->hn - lo) * 2);
        r->hn -= lo;
        r->pos -= (uint64_t)lo << 32;
    }
    k = r->cap - r->hn;
    if (k > n)
        k = n;
    memcpy(r->h + r->hn, x, k * 2);
    r->hn += k;
    return k;
}

size_t vm_rs_run(vm_rs *r, const int16_t *x, size_t n, int16_t *y, size_t cap)
{
    size_t m = 0;
    for (;;) {
        m += rs_make(r, y + m, cap - m);
        if (m == cap || n == 0)
            return m;
        {
            size_t k = rs_feed(r, x, n);
            x += k;
            n -= k;
        }
    }
}

/*---------------------------------------------------------------- text */
static const uint16_t iso16[96] = {
    0x00A0, 0x0104, 0x0105, 0x0141, 0x20AC, 0x201E, 0x0160, 0x00A7, 0x0161, 0x00A9, 0x0218, 0x00AB, 0x0179, 0x00AD, 0x017A, 0x017B,
    0x00B0, 0x00B1, 0x010C, 0x0142, 0x017D, 0x201D, 0x00B6, 0x00B7, 0x017E, 0x010D, 0x0219, 0x00BB, 0x0152, 0x0153, 0x0178, 0x017C,
    0x00C0, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0106, 0x00C6, 0x00C7, 0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
    0x0110, 0x0143, 0x00D2, 0x00D3, 0x00D4, 0x0150, 0x00D6, 0x015A, 0x0170, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x0118, 0x021A, 0x00DF,
    0x00E0, 0x00E1, 0x00E2, 0x0103, 0x00E4, 0x0107, 0x00E6, 0x00E7, 0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
    0x0111, 0x0144, 0x00F2, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x015B, 0x0171, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x0119, 0x021B, 0x00FF };

static uint8_t to_iso(uint32_t c)
{
    int i;
    if (c < 0x20 || c == 0x7F)
        return ' ';
    if (c < 0x7F)
        return (uint8_t)c;
    if (c == 0x2019 || c == 0x2018)
        return '\'';
    if (c == 0x201C)
        return '"';
    if (c == 0x2013 || c == 0x2014)
        return '-';
    for (i = 0; i < 96; ++i)
        if (iso16[i] == c)
            return (uint8_t)(0xA0 + i);
    return '?';
}

/* 1 if s is UTF-8 */
static int utf8_ok(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t b = s[i];
        int k, j;
        if (b < 0x80) {
            ++i;
            continue;
        }
        k = (b & 0xE0) == 0xC0 ? 1 : (b & 0xF0) == 0xE0 ? 2 : (b & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0 || i + k >= n)
            return 0;
        for (j = 1; j <= k; ++j)
            if ((s[i + j] & 0xC0) != 0x80)
                return 0;
        i += k + 1;
    }
    return 1;
}

/* bytes in UTF-8 (or, when they are not, Latin-1) as Veranda's: the length */
static size_t text_iso(const uint8_t *s, size_t n, uint8_t *t, size_t cap)
{
    size_t i = 0, m = 0;
    int utf = utf8_ok(s, n);
    while (i < n && m < cap) {
        uint32_t c = s[i++];
        if (utf && c >= 0xC0) {
            int k = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : 3;
            c &= k == 1 ? 0x1F : k == 2 ? 0x0F : 0x07;
            while (k-- && i < n)
                c = c << 6 | (s[i++] & 0x3F);
        }
        t[m++] = to_iso(c);
    }
    while (m && t[m - 1] == ' ')
        --m;
    return m;
}

/*---------------------------------------------------------------- the stream */
#define VM_IN     4096          /* the MP3 bytes kept */
#define VM_MININ  (2 * 1441 + 4)        /* a frame and the next one's header, at most */
#define VM_META   512           /* the ICY metadata kept (the rest dropped) */
#define VM_RSOUT  512
#define VM_NOFR0  65536L        /* bytes without a frame before the first: not MP3 */
#define VM_NOFR1  262144L       /* ... after it: damaged */

struct vm_dec {
    vm_params p;
    vm_out_fn out;
    void *ctx;
    mp3dec_t mp3;
    uint8_t in[VM_IN];
    size_t inn;
    long metaint, icyleft;
    int mstate;                 /* 0 audio, 1 metadata */
    size_t mlen, mpos;
    uint8_t meta[VM_META];
    int started, title_new;
    unsigned http;
    unsigned long srchz;
    int chans, layer, kbps;
    long nofr;
    vm_rs *rs;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int16_t rsout[VM_RSOUT];
    int16_t blk[VM_IMA_N];
    size_t blkn;
    vm_ima ima;
    uint8_t title[VM_TEXTMAX], name[VM_TEXTMAX];
    size_t titlen, namen;
    int detail;
};

size_t vm_need(unsigned vrate)
{
    return sizeof(vm_dec) + vm_rs_bytes(48000, vrate) + 64;
}

int vm_started(const vm_dec *d) { return d->started; }

vm_dec *vm_new(const vm_params *p, vm_out_fn out, void *ctx)
{
    vm_dec *d = (vm_dec *)vm_alloc(sizeof(vm_dec));
    if (d == NULL)
        return NULL;
    memset(d, 0, sizeof *d);
    d->p = *p;
    d->out = out;
    d->ctx = ctx;
    mp3dec_init(&d->mp3);
    vm_frames = 0;
    return d;
}

void vm_free(vm_dec *d)
{
    if (d == NULL)
        return;
    vm_rs_free(d->rs);
    vm_release(d);
}

static int put(vm_dec *d, const uint8_t *p, size_t n)
{
    if (d->p.cancel != NULL && *d->p.cancel)
        return VM_E_CANCEL;
    return d->out(d->ctx, p, n) ? VM_E_CANCEL : 0;
}

static int header(vm_dec *d, int st)
{
    uint8_t h[VM_HDR];
    memset(h, 0, sizeof h);
    h[0] = 'V';
    h[1] = 'M';
    h[2] = VM_VERSION;
    h[3] = (uint8_t)st;
    h[4] = (uint8_t)d->p.fmt;
    h[5] = (uint8_t)d->p.vrate;
    le32(h + 6, (uint32_t)vm_out_centihz(d->p.vrate));
    le32(h + 10, (uint32_t)d->srchz);
    h[14] = (uint8_t)d->chans;
    h[15] = (uint8_t)d->layer;
    le16(h + 16, (unsigned)d->kbps);
    le16(h + 18, vm_block_samples(d->p.fmt));
    le32(h + 20, (uint32_t)d->metaint);
    le16(h + 24, d->http);
    h[26] = (uint8_t)d->detail;
    d->started = 1;
    return put(d, h, sizeof h);
}

static int text_rec(vm_dec *d, int type, const uint8_t *s, size_t n)
{
    uint8_t h[2];
    int r;
    h[0] = (uint8_t)type;
    h[1] = (uint8_t)n;
    if ((r = put(d, h, 2)) != 0)
        return r;
    return n ? put(d, s, n) : 0;
}

/* (no vm_dec here: it is 18 KB, and the modem calls this from its loop task,
   whose whole stack is less) */
int vm_error_reply(const vm_params *p, int st, int detail, vm_out_fn out, void *ctx)
{
    uint8_t h[VM_HDR + 2];
    if (p->cancel != NULL && *p->cancel)
        return VM_E_CANCEL;
    memset(h, 0, sizeof h);
    h[0] = 'V';
    h[1] = 'M';
    h[2] = VM_VERSION;
    h[3] = (uint8_t)st;
    h[4] = (uint8_t)p->fmt;
    h[5] = (uint8_t)p->vrate;
    le32(h + 6, (uint32_t)vm_out_centihz(p->vrate));
    le16(h + 18, vm_block_samples(p->fmt));
    h[26] = (uint8_t)detail;
    h[VM_HDR] = VM_R_END;
    h[VM_HDR + 1] = (uint8_t)st;
    return out(ctx, h, sizeof h) ? VM_E_CANCEL : 0;
}

int vm_begin(vm_dec *d, unsigned status, long metaint, const char *name, const char *ctype)
{
    d->http = status;
    d->metaint = metaint > 0 ? metaint : 0;
    d->icyleft = d->metaint;
    d->mstate = 0;
    d->inn = 0;
    d->nofr = 0;
    mp3dec_init(&d->mp3);
    if (status != 200)
        return VM_E_HTTP;
    if (has(ctype, "aac") || has(ctype, "mp4"))
        return d->detail = 1, VM_E_FORMAT;
    if (has(ctype, "ogg") || has(ctype, "opus") || has(ctype, "flac"))
        return d->detail = 2, VM_E_FORMAT;
    if (name != NULL && !d->namen) {
        d->namen = text_iso((const uint8_t *)name, strlen(name), d->name, 63);
        if (d->started && d->namen)
            return text_rec(d, VM_R_NAME, d->name, d->namen);
    }
    return 0;
}

int vm_reconnect(vm_dec *d, int n)
{
    uint8_t r[2];
    d->inn = 0;
    if (!d->started)
        return 0;
    r[0] = VM_R_RECONN;
    r[1] = (uint8_t)n;
    return put(d, r, 2);
}

/* a block of samples out */
static int block(vm_dec *d)
{
    uint8_t b[1 + VM_BLOCK];
    size_t i;
    b[0] = VM_R_AUDIO;
    if (d->p.fmt == VM_F_IMA4) {
        b[1] = (uint8_t)d->ima.pred;
        b[2] = (uint8_t)((unsigned)d->ima.pred >> 8);
        b[3] = (uint8_t)d->ima.index;
        b[4] = 0;
        vm_ima_encode(&d->ima, d->blk, VM_IMA_N, b + 5);
    } else if (d->p.fmt == VM_F_PCM16)
        for (i = 0; i < VM_PCM16_N; ++i) {
            b[1 + 2 * i] = (uint8_t)d->blk[i];
            b[2 + 2 * i] = (uint8_t)((uint16_t)d->blk[i] >> 8);
        }
    else
        for (i = 0; i < VM_BLOCK; ++i)
            b[1 + i] = (uint8_t)(d->blk[i] >> 8);
    d->blkn = 0;
    return put(d, b, sizeof b);
}

static int samples(vm_dec *d, const int16_t *x, size_t n)
{
    size_t want = vm_block_samples(d->p.fmt);
    int r;
    while (n) {
        size_t k = want - d->blkn;
        if (k > n)
            k = n;
        memcpy(d->blk + d->blkn, x, k * 2);
        d->blkn += k;
        x += k;
        n -= k;
        if (d->blkn == want && (r = block(d)) != 0)
            return r;
    }
    return 0;
}

static int frame(vm_dec *d, int ns, const mp3dec_frame_info_t *fi)
{
    size_t i, used = 0;
    int r;
    if (fi->channels == 2)
        for (i = 0; i < (size_t)ns; ++i)
            d->pcm[i] = (int16_t)((d->pcm[2 * i] + d->pcm[2 * i + 1]) >> 1);
    if (d->rs == NULL || (unsigned long)fi->hz != d->srchz) {
        vm_rs_free(d->rs);
        d->rs = vm_rs_new((unsigned long)fi->hz, d->p.vrate);
        if (d->rs == NULL)
            return VM_E_NOMEM;
        d->srchz = (unsigned long)fi->hz;
    }
    if (!d->started) {
        d->chans = fi->channels;
        d->layer = fi->layer;
        d->kbps = fi->bitrate_kbps;
        if ((r = header(d, VM_OK)) != 0)
            return r;
        if (d->namen && (r = text_rec(d, VM_R_NAME, d->name, d->namen)) != 0)
            return r;
    }
    if (d->title_new) {
        d->title_new = 0;
        if ((r = text_rec(d, VM_R_TITLE, d->title, d->titlen)) != 0)
            return r;
    }
    while (used < (size_t)ns) {
        size_t k = rs_feed(d->rs, d->pcm + used, (size_t)ns - used), m;
        used += k;
        while ((m = rs_make(d->rs, d->rsout, VM_RSOUT)) > 0)
            if ((r = samples(d, d->rsout, m)) != 0)
                return r;
        if (k == 0)
            break;
    }
    return 0;
}

static int decode(vm_dec *d, int last)
{
    while (d->inn >= VM_MININ || (last && d->inn > 0)) {
        mp3dec_frame_info_t fi;
        int ns, r;
        if (d->p.cancel != NULL && *d->p.cancel)
            return VM_E_CANCEL;
        memset(&fi, 0, sizeof fi);
        ns = mp3dec_decode_frame(&d->mp3, d->in, (int)d->inn, d->pcm, &fi);
        if (fi.frame_bytes <= 0) {
            if (last || d->inn < VM_IN)
                return 0;
            fi.frame_bytes = (int)d->inn - 3;           /* nothing like a frame: dropped */
        }
        memmove(d->in, d->in + fi.frame_bytes, d->inn - (size_t)fi.frame_bytes);
        d->inn -= (size_t)fi.frame_bytes;
        if (ns > 0 && fi.hz >= 8000) {
            d->nofr = 0;
            ++vm_frames;
            if ((r = frame(d, ns, &fi)) != 0)
                return r;
        } else {
            d->nofr += fi.frame_bytes;
            if (d->nofr > (d->started ? VM_NOFR1 : VM_NOFR0))
                return d->started ? VM_E_DAMAGED : (d->detail = 4, VM_E_FORMAT);
        }
    }
    return 0;
}

static int audio(vm_dec *d, const uint8_t *p, size_t n)
{
    int r;
    while (n) {
        size_t k = VM_IN - d->inn;
        if (k > n)
            k = n;
        memcpy(d->in + d->inn, p, k);
        d->inn += k;
        p += k;
        n -= k;
        if ((r = decode(d, 0)) != 0)
            return r;
    }
    return 0;
}

/* StreamTitle='...'; out of the metadata */
static void meta(vm_dec *d)
{
    const uint8_t *m = d->meta, *e = d->meta + d->mpos, *s;
    static const char key[] = "streamtitle='";
    uint8_t t[VM_TEXTMAX];
    size_t n;
    for (; m + 13 <= e; ++m) {
        size_t i;
        for (i = 0; i < 13 && lower(m[i]) == key[i]; ++i)
            ;
        if (i == 13)
            break;
    }
    if (m + 13 > e)
        return;
    s = m += 13;
    while (m < e && *m && !(m[0] == '\'' && (m + 1 == e || m[1] == ';' || m[1] == 0)))
        ++m;
    n = text_iso(s, (size_t)(m - s), t, VM_TEXTMAX);
    if (n != d->titlen || memcmp(t, d->title, n)) {
        memcpy(d->title, t, n);
        d->titlen = n;
        d->title_new = 1;
    }
}

int vm_data(vm_dec *d, const uint8_t *p, size_t n)
{
    int r;
    if (d->metaint == 0)
        return audio(d, p, n);
    while (n) {
        if (d->mstate == 0 && d->icyleft > 0) {
            size_t k = (size_t)d->icyleft < n ? (size_t)d->icyleft : n;
            if ((r = audio(d, p, k)) != 0)
                return r;
            d->icyleft -= (long)k;
            p += k;
            n -= k;
        } else if (d->mstate == 0) {
            d->mlen = (size_t)*p++ * 16;
            --n;
            d->mpos = 0;
            if (d->mlen)
                d->mstate = 1;
            else
                d->icyleft = d->metaint;
        } else {
            size_t k = d->mlen < n ? d->mlen : n, c = k;
            if (d->mpos + c > VM_META)
                c = VM_META - d->mpos;
            memcpy(d->meta + d->mpos, p, c);
            d->mpos += c;
            d->mlen -= k;
            p += k;
            n -= k;
            if (d->mlen == 0) {
                meta(d);
                d->mstate = 0;
                d->icyleft = d->metaint;
            }
        }
    }
    return 0;
}

int vm_end(vm_dec *d, int st)
{
    uint8_t e[2];
    int r;
    if (st == VM_OK && d->started) {        /* (a file's end: its last frames, the last block filled with silence) */
        if ((r = decode(d, 1)) != 0)
            st = r;
        else if (d->blkn) {
            size_t want = vm_block_samples(d->p.fmt);
            memset(d->blk + d->blkn, 0, (want - d->blkn) * 2);
            d->blkn = want;
            if (block(d))
                return VM_E_CANCEL;
        }
    }
    if (!d->started && st == VM_OK) {
        d->detail = 4;
        st = VM_E_FORMAT;
    }
    if (!d->started && header(d, st))
        return VM_E_CANCEL;
    e[0] = VM_R_END;
    e[1] = (uint8_t)st;
    return d->out(d->ctx, e, 2) ? VM_E_CANCEL : 0;     /* (even when stopped) */
}

/*---------------------------------------------------------------- playlists */
int vm_playlist_kind(const char *ctype, const uint8_t *body, size_t n)
{
    size_t i;
    int hls = 0;
    for (i = 0; i + 7 <= n; ++i)
        if (memcmp(body + i, "#EXT-X-", 7) == 0)
            hls = 1;
    if (has(ctype, "scpls") || has(ctype, "pls+xml") || (n >= 10 && lower(body[0]) == '[' && lower(body[1]) == 'p' && lower(body[2]) == 'l'))
        return 1;
    if (has(ctype, "mpegurl") || (n >= 7 && memcmp(body, "#EXTM3U", 7) == 0))
        return hls ? 3 : 2;
    return 0;
}

int vm_playlist_url(int kind, const uint8_t *body, size_t n, char *url, size_t cap)
{
    size_t i = 0;
    while (i < n) {
        size_t a = i, e, b;
        while (i < n && body[i] != '\n' && body[i] != '\r')
            ++i;
        e = i;
        while (i < n && (body[i] == '\n' || body[i] == '\r'))
            ++i;
        while (a < e && (body[a] == ' ' || body[a] == '\t'))
            ++a;
        while (e > a && (body[e - 1] == ' ' || body[e - 1] == '\t'))
            --e;
        b = a;
        if (kind == 1) {
            if (e - a < 6 || lower(body[a]) != 'f' || lower(body[a + 1]) != 'i' || lower(body[a + 2]) != 'l' || lower(body[a + 3]) != 'e')
                continue;
            for (b = a + 4; b < e && body[b] >= '0' && body[b] <= '9'; ++b)
                ;
            if (b == a + 4 || b >= e || body[b] != '=')
                continue;
            ++b;
        } else if (a == e || body[a] == '#')
            continue;
        if (e - b < 8 || e - b >= cap || (memcmp(body + b, "http://", 7) && memcmp(body + b, "https://", 8)))
            continue;
        memcpy(url, body + b, e - b);
        url[e - b] = 0;
        return 0;
    }
    return -1;
}

/*---------------------------------------------------------------- the session */
typedef struct {
    const vm_net *net;
    void *ctx, *c;
    uint8_t b[1024];
    size_t i, n;
    int err;                    /* the last recv's: 0 closed, -1 silent, -2 stopped */
} vm_rd;

static int rd_fill(vm_rd *r)
{
    int k = r->net->recv(r->ctx, r->c, r->b, sizeof r->b);
    if (k <= 0) {
        r->err = k;
        return k;
    }
    r->i = 0;
    r->n = (size_t)k;
    return k;
}

/* a line, CR LF off (cut at cap - 1): 0, or not 0 (r->err says why) */
static int rd_line(vm_rd *r, char *s, size_t cap)
{
    size_t l = 0;
    for (;;) {
        int c;
        if (r->i == r->n && rd_fill(r) <= 0)
            return -1;
        c = r->b[r->i++];
        if (c == '\n') {
            while (l && s[l - 1] == '\r')
                --l;
            s[l] = 0;
            return 0;
        }
        if (l + 1 < cap)
            s[l++] = (char)c;
    }
}

static int net_st(int k)
{
    return k == -2 ? VM_E_CANCEL : k == -1 ? VM_E_TIMEOUT : VM_E_NET;
}

static int split(const char *url, int *tls, char *host, size_t hl, int *port, const char **path)
{
    const char *p = url, *h;
    *tls = 0;
    if (!strncmp(p, "http://", 7) || !strncmp(p, "HTTP://", 7))
        p += 7;
    else if (!strncmp(p, "https://", 8) || !strncmp(p, "HTTPS://", 8)) {
        p += 8;
        *tls = 1;
    } else
        return -1;
    h = p;
    while (*p && *p != '/' && *p != ':' && *p != '?')
        ++p;
    if ((size_t)(p - h) >= hl || p == h)
        return -1;
    memcpy(host, h, (size_t)(p - h));
    host[p - h] = 0;
    *port = *tls ? 443 : 80;
    if (*p == ':') {
        *port = atoi(p + 1);
        while (*p && *p != '/' && *p != '?')
            ++p;
    }
    *path = *p == '/' ? p : NULL;
    return *port > 0 && *port < 65536 ? 0 : -1;
}

/* the body, chunked or not, into the decoder until it ends: the status */
static int body(vm_rd *r, vm_dec *d, int chunked, long *got)
{
    char ln[24];
    long left = -1;
    int x;
    for (;;) {
        size_t k;
        if (chunked && left <= 0) {
            if (left == 0 && rd_line(r, ln, sizeof ln))
                return net_st(r->err);
            if (rd_line(r, ln, sizeof ln))
                return net_st(r->err);
            left = strtol(ln, NULL, 16);
            if (left <= 0)
                return VM_E_NET;            /* (a stream's end) */
        }
        if (r->i == r->n && rd_fill(r) <= 0)
            return net_st(r->err);
        k = r->n - r->i;
        if (chunked && (size_t)left < k)
            k = (size_t)left;
        x = vm_data(d, r->b + r->i, k);
        r->i += k;
        *got += (long)k;
        if (chunked)
            left -= (long)k;
        if (x)
            return x;
    }
}

/* one connection's head read: 0 and the stream's begun (or a hop: *hop
   set, url the next), else the status */
static int head(vm_rd *r, vm_dec *d, char *url, char *ln, int *hop, int *chunked)
{
    const vm_net *net = r->net;
    void *nctx = r->ctx;
    char host[128], ctype[64] = "", name[96] = "";
    const char *path;
    int tls, port, kind, x;
    unsigned status;
    long metaint = 0, clen = -1;
    *hop = 0;
    *chunked = 0;
    if (split(url, &tls, host, sizeof host, &port, &path))
        return VM_E_ARGS;
    if (net->log != NULL) {
        snprintf(ln, VM_URLMAX + 128, "VMP3 GET %s", url);
        net->log(nctx, ln);
    }
    r->c = net->dial(nctx, host, port, tls);
    if (r->c == NULL)
        return VM_E_NET;
    snprintf(ln, VM_URLMAX + 128, "GET %s HTTP/1.0\r\nHost: %s", path ? path : "/", host);
    if (port != (tls ? 443 : 80))
        snprintf(ln + strlen(ln), 16, ":%d", port);
    snprintf(ln + strlen(ln), 256, "\r\nUser-Agent: " VM_UA "\r\nIcy-MetaData: 1\r\nAccept: */*\r\n"
             "Accept-Encoding: identity\r\nConnection: close\r\n\r\n");
    if (net->send(nctx, r->c, (const uint8_t *)ln, strlen(ln)))
        return VM_E_NET;
    if (rd_line(r, ln, VM_URLMAX + 128))
        return net_st(r->err);
    status = (unsigned)atoi(strchr(ln, ' ') ? strchr(ln, ' ') + 1 : "0");
    d->http = status;
    url[VM_URLMAX] = 0;
    for (;;) {
        char *v, *k;
        if (rd_line(r, ln, VM_URLMAX + 128))
            return net_st(r->err);
        if (!ln[0])
            break;
        if ((v = strchr(ln, ':')) == NULL)
            continue;
        *v++ = 0;
        while (*v == ' ' || *v == '\t')
            ++v;
        for (k = ln; *k; ++k)
            *k = (char)lower((unsigned char)*k);
        if (!strcmp(ln, "content-type"))
            snprintf(ctype, sizeof ctype, "%s", v);
        else if (!strcmp(ln, "icy-metaint"))
            metaint = atol(v);
        else if (!strcmp(ln, "icy-name"))
            snprintf(name, sizeof name, "%s", v);
        else if (!strcmp(ln, "content-length"))
            clen = atol(v);
        else if (!strcmp(ln, "transfer-encoding") && has(v, "chunked"))
            *chunked = 1;
        else if (!strcmp(ln, "location") && status >= 300 && status < 400 && strlen(v) <= VM_URLMAX) {
            if (v[0] == '/') {
                if (strlen(v) + strlen(host) + 16 > VM_URLMAX)
                    continue;
                snprintf(url, VM_URLMAX + 1, "%s://%s:%d%.*s", tls ? "https" : "http", host, port, VM_URLMAX - 160, v);
                *hop = 1;
            } else if (strstr(v, "://")) {
                snprintf(url, VM_URLMAX + 1, "%s", v);
                *hop = 1;
            }
        }
    }
    if (*hop)
        return 0;
    if (status != 200)
        return VM_E_HTTP;
    /* a playlist (its type, or its first bytes): its first address next */
    kind = vm_playlist_kind(ctype, NULL, 0);
    if (kind || !(has(ctype, "audio") || has(ctype, "octet"))) {
        size_t n = 0;
        uint8_t *pl = (uint8_t *)ln;
        while (n < VM_URLMAX + 127 && (clen < 0 || (long)n < clen)) {
            if (r->i == r->n && rd_fill(r) <= 0)
                break;
            pl[n++] = r->b[r->i++];
            if (!kind && n == 16 && !vm_playlist_kind(ctype, pl, n) && memcmp(pl, "http", 4))
                break;              /* (not text: the stream itself) */
        }
        kind = vm_playlist_kind(ctype, pl, n);
        if (!kind && n >= 8 && !memcmp(pl, "http", 4))
            kind = 2;
        if (kind) {
            if (kind == 3 || vm_playlist_url(kind, pl, n, url, VM_URLMAX + 1)) {
                d->detail = kind == 3 ? 3 : 5;
                return VM_E_FORMAT;
            }
            *hop = 1;
            return 0;
        }
        if ((x = vm_begin(d, status, metaint, name[0] ? name : NULL, ctype)) != 0)
            return x;
        return vm_data(d, pl, n);
    }
    return vm_begin(d, status, metaint, name[0] ? name : NULL, ctype);
}

int vm_play_url(const char *url0, const vm_params *p, const vm_net *net, void *nctx, vm_out_fn out, void *octx)
{
    vm_dec *d = vm_new(p, out, octx);
    vm_rd *r = (vm_rd *)vm_alloc(sizeof(vm_rd));
    char *url = (char *)vm_alloc(VM_URLMAX + 1), *ln = (char *)vm_alloc(VM_URLMAX + 128);
    int tries = 0, st = VM_E_NET;
    if (d == NULL || r == NULL || url == NULL || ln == NULL) {
        vm_release(r);
        vm_release(url);
        vm_release(ln);
        vm_free(d);
        vm_error_reply(p, VM_E_NOMEM, 0, out, octx);
        return VM_E_NOMEM;
    }
    snprintf(url, VM_URLMAX + 1, "%s", url0);
    for (;;) {
        int hops, x = VM_E_NET, chunked = 0, hop = 0;
        long got = 0;
        for (hops = 0; hops < 7; ++hops) {
            memset(r, 0, sizeof *r);
            r->net = net;
            r->ctx = nctx;
            x = hops == 6 ? VM_E_NET : head(r, d, url, ln, &hop, &chunked);
            if (x == 0 && !hop)
                x = body(r, d, chunked, &got);
            if (r->c != NULL)
                net->hang(nctx, r->c);
            if (x || !hop)
                break;
        }
        st = x;
        if (net->log != NULL) {
            snprintf(ln, 128, "VMP3 END %d after %ld bytes, %ld frames", x, got, vm_frames);
            net->log(nctx, ln);
        }
        if (got >= 65536)
            tries = 0;
        if (!vm_started(d) || (x != VM_E_NET && x != VM_E_TIMEOUT && x != VM_E_DAMAGED && x != VM_E_HTTP) || tries >= 5)
            break;
        ++tries;
        if (vm_reconnect(d, tries) || net->pause(nctx, tries == 1 ? 1000 : tries == 2 ? 2000 : tries == 3 ? 4000 : 8000)) {
            st = VM_E_CANCEL;
            break;
        }
        snprintf(url, VM_URLMAX + 1, "%s", url0);
    }
    vm_end(d, st);
    vm_release(r);
    vm_release(url);
    vm_release(ln);
    vm_free(d);
    return st;
}
