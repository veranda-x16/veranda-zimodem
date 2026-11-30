/* vpic: GIF (87a, 89a), its first frame on its logical screen, a
   transparent colour over the background; interlaced frames' rows as they
   come (the pipeline bands them). LZW: 4,096 codes' tables (12 KB).
   MIT licence (see LICENSE.vpic). */
#include "vp_int.h"

typedef struct {
    const uint8_t *ct;          /* the colour table used */
    int nct;
    int trans;                  /* the transparent index, -1 none */
    int fx, fy, fw, fh;         /* the frame on the screen */
    int lace;
    size_t data;                /* the frame's LZW minimum code size */
} gif_st;

static int gif_parse(vp_src *s, gif_st *g)
{
    const uint8_t *p = s->in, *e = s->in + s->n;
    const uint8_t *gct = NULL;
    int ngct = 0;
    if (s->n < 13)
        return VP_E_DAMAGED;
    s->w = (int)vp_le16(p + 6);
    s->h = (int)vp_le16(p + 8);
    if (p[10] & 0x80) {
        gct = p + 13;
        ngct = 2 << (p[10] & 7);
    }
    p += 13 + ngct * 3;
    g->trans = -1;
    while (p < e) {
        if (*p == 0x21) {
            if (p + 2 > e)
                return VP_E_DAMAGED;
            if (p[1] == 0xF9 && p + 8 <= e && p[2] >= 4) {
                if (p[3] & 1)
                    g->trans = p[6];
            }
            p += 2;
            while (p < e && *p) {
                p += 1 + *p;
            }
            ++p;
        } else if (*p == 0x2C) {
            if (p + 10 > e)
                return VP_E_DAMAGED;
            g->fx = (int)vp_le16(p + 1);
            g->fy = (int)vp_le16(p + 3);
            g->fw = (int)vp_le16(p + 5);
            g->fh = (int)vp_le16(p + 7);
            g->lace = (p[9] & 0x40) != 0;
            if (p[9] & 0x80) {
                g->nct = 2 << (p[9] & 7);
                g->ct = p + 10;
                p += 10 + g->nct * 3;
            } else {
                g->ct = gct;
                g->nct = ngct;
                p += 10;
            }
            if (p >= e)
                return VP_E_DAMAGED;
            g->data = (size_t)(p - s->in);
            if (!s->w || !s->h) {
                s->w = g->fx + g->fw;
                s->h = g->fy + g->fh;
            }
            return 0;
        } else if (*p == 0x3B) {
            break;
        } else
            return VP_E_DAMAGED;
    }
    return VP_E_DAMAGED;            /* (no frame) */
}

typedef struct {
    const uint8_t *p, *e;
    int left;                   /* bytes left in the sub-block */
    uint32_t bits;
    int nb;
    int end;
} gif_bits;

static int gbits(gif_bits *b, int n)
{
    int v;
    while (b->nb < n) {
        if (!b->left) {
            if (b->p >= b->e || !*b->p) {
                b->end = 1;
                return -1;
            }
            b->left = *b->p++;
        }
        if (b->p >= b->e) {
            b->end = 1;
            return -1;
        }
        b->bits |= (uint32_t)*b->p++ << b->nb;
        b->nb += 8;
        b->left--;
    }
    v = (int)(b->bits & ((1u << n) - 1));
    b->bits >>= n;
    b->nb -= n;
    return v;
}

typedef struct {
    vp_src *s;
    gif_st *g;
    vp_row_fn row;
    void *ctx;
    uint8_t *rgb;               /* a screen row */
    int fy;                     /* the frame's row being filled (in its order) */
    int pass, py;               /* interlace: its pass and row */
    int x;
    int r;
} gif_out;

static int frame_row(gif_out *o)
{
    static const int start[4] = { 0, 4, 2, 1 }, step[4] = { 8, 8, 4, 2 };
    int y = o->g->lace ? o->py : o->fy, sy = o->g->fy + y;
    int r = 0;
    if (sy < o->s->h)
        r = o->row(o->ctx, sy, 0, 1, o->s->w, o->rgb);
    o->fy++;
    if (o->g->lace) {
        o->py += step[o->pass];
        while (o->pass < 4 && o->py >= o->g->fh) {
            if (++o->pass < 4)
                o->py = start[o->pass];
        }
    }
    o->x = 0;
    /* the row's frame part reset to the background */
    {
        int i;
        for (i = 0; i < o->g->fw && o->g->fx + i < o->s->w; ++i)
            memcpy(o->rgb + (o->g->fx + i) * 3, o->s->bg, 3);
    }
    return r;
}

static void pixel(gif_out *o, int idx)
{
    int sx;
    if (o->fy >= o->g->fh)
        return;
    sx = o->g->fx + o->x;
    if (sx < o->s->w && idx != o->g->trans && idx < o->g->nct)
        memcpy(o->rgb + sx * 3, o->g->ct + idx * 3, 3);
    if (++o->x == o->g->fw && !o->r)
        o->r = frame_row(o);
}

static int gif_run(vp_src *s, vp_row_fn row, void *ctx)
{
    gif_st *g = (gif_st *)s->st;
    vp_mem *m = s->mem;
    uint16_t *prefix = (uint16_t *)vp_alloc(m, 4096 * 2);
    uint8_t *suffix = (uint8_t *)vp_alloc(m, 4096), *first = (uint8_t *)vp_alloc(m, 4096);
    uint8_t *stack = (uint8_t *)vp_alloc(m, 4097);
    uint8_t *rgb = (uint8_t *)vp_alloc(m, (size_t)s->w * 3);
    gif_bits b;
    gif_out o;
    int mcs, clear, eoi, cs, next, prev = -1, code, i, r = 0, y;
    if (!prefix || !suffix || !first || !stack || !rgb) {
        r = VP_E_NOMEM;
        goto done;
    }
    for (i = 0; i < s->w; ++i)
        memcpy(rgb + i * 3, s->bg, 3);
    /* the screen's rows outside the frame: the background */
    for (y = 0; y < s->h && !r; ++y)
        if (y < g->fy || y >= g->fy + g->fh)
            if (s->interlaced || y < g->fy)
                r = row(ctx, y, 0, 1, s->w, rgb);
    if (r)
        goto done;
    memset(&o, 0, sizeof o);
    o.s = s;
    o.g = g;
    o.row = row;
    o.ctx = ctx;
    o.rgb = rgb;
    mcs = s->in[g->data];
    if (mcs < 2 || mcs > 11) {
        r = VP_E_DAMAGED;
        goto done;
    }
    memset(&b, 0, sizeof b);
    b.p = s->in + g->data + 1;
    b.e = s->in + s->n;
    clear = 1 << mcs;
    eoi = clear + 1;
    cs = mcs + 1;
    next = clear + 2;
    for (i = 0; i < clear; ++i) {
        suffix[i] = first[i] = (uint8_t)i;
        prefix[i] = 0xFFFF;
    }
    while (!o.r && o.fy < g->fh) {
        int sp = 0, c;
        code = gbits(&b, cs);
        if (code < 0 || code == eoi)
            break;
        if (code == clear) {
            cs = mcs + 1;
            next = clear + 2;
            prev = -1;
            continue;
        }
        if (prev < 0) {
            if (code >= clear)
                break;
            pixel(&o, code);
            prev = code;
            continue;
        }
        if (code > next || (code == next && next >= 4096))
            break;              /* (damaged) */
        c = code;
        if (code == next) {
            stack[sp++] = first[prev];
            c = prev;
        }
        while (c >= clear && sp < 4096) {
            stack[sp++] = suffix[c];
            c = prefix[c];
        }
        stack[sp++] = (uint8_t)c;
        if (next < 4096) {
            prefix[next] = (uint16_t)prev;
            suffix[next] = (uint8_t)c;      /* (the string's first byte) */
            first[next] = first[prev];      /* (first[]: a code's string's first byte) */
            ++next;
            if (next == (1 << cs) && cs < 12)
                ++cs;
        }
        while (sp)
            pixel(&o, stack[--sp]);
        prev = code;
    }
    if (o.r)
        r = o.r;
    else {
        /* (cut short: the rest of the frame as it is, the background) */
        while (!r && o.fy < g->fh)
            r = frame_row(&o);
        for (i = 0; i < s->w; ++i)
            memcpy(rgb + i * 3, s->bg, 3);
        if (!s->interlaced)
            for (y = g->fy + g->fh; y < s->h && !r; ++y)
                r = row(ctx, y, 0, 1, s->w, rgb);
    }
done:
    vp_free(m, prefix);
    vp_free(m, suffix);
    vp_free(m, first);
    vp_free(m, stack);
    vp_free(m, rgb);
    return r;
}

static void gif_close(vp_src *s)
{
    vp_free(s->mem, s->st);
    s->st = NULL;
}

int vp_gif_open(vp_src *s)
{
    gif_st *g = (gif_st *)vp_alloc(s->mem, sizeof *g);
    int r;
    s->close = gif_close;
    if (!g)
        return VP_E_NOMEM;
    s->st = g;
    r = gif_parse(s, g);
    if (r)
        return r;
    if (!g->ct)
        return VP_E_DAMAGED;
    s->run = gif_run;
    s->interlaced = g->lace;
    s->flags = (g->lace ? VP_F_INTERLACED : 0) | (g->trans >= 0 ? VP_F_ALPHA : 0);
    return 0;
}
