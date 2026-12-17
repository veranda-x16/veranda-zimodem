/* vmlink: AT+VMP3's fast link (vmlink.h; the protocol: ../../../MP3.md).
   Portable C99. MIT licence (see LICENSE.vpic). */
#include <string.h>
#include "vmlink.h"

void vl_init(vl_state *s, const vl_io *io, uint32_t now)
{
    memset(s, 0, sizeof *s);
    s->io = *io;
    s->started = s->lastframe = now;
    s->maxpay = 256;
    s->lastseq = -1;
}

/* the answer, its n bytes of payload already at tx + 5 */
static void answer(vl_state *s, uint8_t type, size_t n)
{
    s->txn = vf_frame(s->tx, type, (uint8_t)s->lastseq, s->tx + 5, n);
    s->io.ser_write(s->io.ctx, s->tx, s->txn);
}

static uint8_t waiting(vl_state *s)
{
    size_t n = s->io.ready(s->io.ctx) >> 7;
    return (uint8_t)(n > 255 ? 255 : n);
}

static void hello(vl_state *s, uint8_t *p, size_t n)
{
    vm_params v;
    int st = VM_E_ARGS;
    memset(&v, 0, sizeof v);
    if (n >= VL_HEAD + 8 && p[0] == VL_PROTO && !s->begun) {
        s->maxpay = p[1] | (unsigned)p[2] << 8;
        if (s->maxpay > VL_MAXPAY)
            s->maxpay = VL_MAXPAY;
        if (s->maxpay < VL_MINPAY)
            s->maxpay = VL_MINPAY;
        v.vrate = p[3];
        v.fmt = p[4];
        p[n] = 0;                       /* (rx has the room) */
        if (vm_params_ok(v.vrate, v.fmt)     /* (1.2: VERA 16-128, IMA4, PCM8, PCM16) */
            && strlen((char *)p + VL_HEAD) == n - VL_HEAD)
            st = s->io.start(s->io.ctx, (char *)p + VL_HEAD, &v);
        if (st == VM_OK)
            s->begun = 1;
    }
    s->session = 1;
    s->tx[5] = VL_PROTO;
    s->tx[6] = (uint8_t)st;
    s->tx[7] = (uint8_t)s->maxpay;
    s->tx[8] = (uint8_t)(s->maxpay >> 8);
    answer(s, 'h', 4);
}

static void get(vl_state *s, const uint8_t *p, size_t n)
{
    size_t max = n >= 2 ? (size_t)(p[0] | p[1] << 8) : s->maxpay, k = 0;
    if (max > s->maxpay)
        max = s->maxpay;
    if (s->begun && max > 1) {
        k = s->io.ready(s->io.ctx);
        if (k == 0 && s->io.over(s->io.ctx) && s->io.ready(s->io.ctx) == 0) {
            answer(s, 'e', 0);          /* (over asked before ready again: what came between is not lost) */
            return;
        }
        if (k > max - 1)
            k = max - 1;
        if (k)
            k = s->io.read(s->io.ctx, s->tx + 6, k);
    }
    s->tx[5] = waiting(s);
    s->bytes_out += k;
    if (!k)
        s->empties++;
    answer(s, k ? 'd' : 'k', k + 1);
}

static void frame(vl_state *s, uint8_t type, uint8_t seq, uint8_t *p, size_t n, uint32_t now)
{
    s->frames_in++;
    s->lastframe = now;
    if (seq == s->lastseq && type == s->lasttype && s->txn) {
        s->frames_again++;              /* (its answer was lost: the same once more) */
        s->io.ser_write(s->io.ctx, s->tx, s->txn);
        return;
    }
    if (type != 'H' && type != 'G' && type != 'B')
        return;
    s->lastseq = seq;
    s->lasttype = type;
    if (type == 'H')
        hello(s, p, n);
    else if (type == 'G')
        get(s, p, n);
    else {
        answer(s, 'b', 0);
        s->session = 2;
    }
}

void vl_serial(vl_state *s, const uint8_t *b, size_t n, uint32_t now)
{
    size_t i, l;
    if (s->rxn && now - s->rxt > VL_CUT_MS) {
        s->rxn = 0;                     /* (a frame cut short: the X16 sends it again) */
        s->frames_bad++;
    }
    for (i = 0; i < n && s->session < 2; ++i) {
        if (!s->rxn) {
            if (b[i] != VF_SOF)
                continue;
            s->rxt = now;
        }
        s->rx[s->rxn++] = b[i];
        if (s->rxn == 5) {
            l = s->rx[3] | (size_t)s->rx[4] << 8;
            /* (after the hello's answer only short frames: a damaged length does
               not swallow the frames after it) */
            if (l > (s->rx[1] == 'H' ? VL_RXPAY : 16)) {
                s->rxn = 0;
                s->frames_bad++;
                continue;
            }
            s->rxwant = l + VF_OVERHEAD;
        }
        if (s->rxn >= 5 && s->rxn == s->rxwant) {
            const uint8_t *c;
            l = s->rxwant - VF_OVERHEAD;
            c = s->rx + 5 + l;
            s->rxn = 0;
            if (vf_crc32(0, s->rx + 1, 4 + l) != (c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | (uint32_t)c[3] << 24)) {
                s->frames_bad++;
                continue;
            }
            frame(s, s->rx[1], s->rx[2], s->rx + 5, l, now);
        }
    }
}

int vl_poll(vl_state *s, uint32_t now)
{
    if (s->session == 0 && now - s->started > VL_HELLO_MS)
        s->session = 3;
    if (s->session == 1 && now - s->lastframe > VL_IDLE_MS)
        s->session = 3;
    return s->session >= 2;
}
