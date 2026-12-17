/* vmlink: AT+VMP3's fast link (zimodem/src/vmp3/vmlink.c, the firmware's
   own code) as a library for Python's ctypes: host/test_vmp3.py's test of
   the link, and Veranda's tests/zimreal.py, where it is the modem of gate
   radio. The stream is a ring as the firmware's (VM_MODEM_RING bytes), fed
   by the caller (vmp3 fetch's output); what the modem writes to the X16 is
   gathered and taken by vlh_out.

       cc -shared -fPIC ...      (make -C host vmlink.so)

   MIT licence (see LICENSE.vpic). */
#include <stdlib.h>
#include <string.h>
#include "../zimodem/src/vmp3/vmlink.h"
#include "../zimodem/src/vmp3/vmp3_modem.h"

typedef struct {
    vl_state s;
    uint8_t ring[VM_MODEM_RING];
    size_t head, tail;
    int ended, starts, refuse;
    char url[VM_URLMAX + 1];
    vm_params p;
    uint8_t out[16384];
    size_t outn;
} vlh;

static void ser(void *c, const uint8_t *b, size_t n)
{
    vlh *h = c;
    if (h->outn + n <= sizeof h->out) {
        memcpy(h->out + h->outn, b, n);
        h->outn += n;
    }
}

static int start(void *c, const char *url, const vm_params *p)
{
    vlh *h = c;
    if (h->refuse)
        return h->refuse;
    h->starts++;
    strcpy(h->url, url);
    h->p = *p;
    return VM_OK;
}

static size_t ready(void *c)
{
    vlh *h = c;
    return h->head - h->tail;
}

static size_t rd(void *c, uint8_t *b, size_t n)
{
    vlh *h = c;
    size_t i;
    if (n > h->head - h->tail)
        n = h->head - h->tail;
    for (i = 0; i < n; ++i)
        b[i] = h->ring[h->tail++ % VM_MODEM_RING];
    return n;
}

static int over(void *c)
{
    vlh *h = c;
    return h->ended && h->head == h->tail;
}

vlh *vlh_new(uint32_t now)
{
    vlh *h = calloc(1, sizeof *h);
    vl_io io = { h, ser, start, ready, rd, over };
    vl_init(&h->s, &io, now);
    return h;
}

void vlh_free(vlh *h) { free(h); }
void vlh_refuse(vlh *h, int st) { h->refuse = st; }
void vlh_serial(vlh *h, const uint8_t *b, size_t n, uint32_t now) { vl_serial(&h->s, b, n, now); }
int vlh_poll(vlh *h, uint32_t now) { return vl_poll(&h->s, now); }
int vlh_session(vlh *h) { return h->s.session; }
int vlh_starts(vlh *h) { return h->starts; }
const char *vlh_url(vlh *h) { return h->url; }
int vlh_vrate(vlh *h) { return h->p.vrate; }
int vlh_fmt(vlh *h) { return h->p.fmt; }
void vlh_end(vlh *h) { h->ended = 1; }
size_t vlh_ready(vlh *h) { return h->head - h->tail; }

/* the reply's bytes into the ring: how many it took */
size_t vlh_feed(vlh *h, const uint8_t *b, size_t n)
{
    size_t i, room = VM_MODEM_RING - (h->head - h->tail);
    if (n > room)
        n = room;
    for (i = 0; i < n; ++i)
        h->ring[h->head++ % VM_MODEM_RING] = b[i];
    return n;
}

size_t vlh_out(vlh *h, uint8_t *b, size_t cap)
{
    size_t n = h->outn < cap ? h->outn : cap;
    memcpy(b, h->out, n);
    memmove(h->out, h->out + n, h->outn - n);
    h->outn -= n;
    return n;
}

/* frames, bad, again, empty, bytes */
void vlh_stats(vlh *h, uint32_t *v)
{
    v[0] = h->s.frames_in;
    v[1] = h->s.frames_bad;
    v[2] = h->s.frames_again;
    v[3] = h->s.empties;
    v[4] = h->s.bytes_out;
}

size_t vlh_statesize(void) { return sizeof(vl_state); }
uint32_t vlh_crc(const uint8_t *b, size_t n) { return vf_crc32(0, b, n); }
