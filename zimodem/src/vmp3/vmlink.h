/* vmlink: AT+VMP3's fast link (VMP3 1.1; ../../../MP3.md): a station's
   reply (vmp3.h: the header, then the records) carried to the X16 in
   answers to its own questions, at a serial rate far above the packets'.

   The frames are VFILE's (../vfile/vfile.h: 'V', type, seq, length (2,
   low first), payload, CRC-32), and so is the rule that makes the fast
   rate possible: the X16 begins every exchange and the modem answers each
   frame with one frame at once, never on its own. A frame sent again (the
   same seq and type: its answer was lost or damaged) gets the same answer
   again: no byte of the reply is lost or sent twice.

   Portable C99, no Arduino: zvmp3.ino gives it the serial line, the
   stream and the clock; host/vmlink.c builds it as a library for the
   tests and for Veranda's gates (their stand-in for the modem).

   MIT licence (see LICENSE.vpic). */
#ifndef VMLINK_H
#define VMLINK_H
#include <stddef.h>
#include <stdint.h>
#include "vmp3.h"
#include "../vfile/vfile.h"     /* vf_frame, vf_crc32, VF_SOF, VF_OVERHEAD */

#ifdef __cplusplus
extern "C" {
#endif

#define VL_PROTO    1
#define VL_MAXPAY   1024        /* an answer's payload at most (the X16 asks less) */
#define VL_MINPAY   64
#define VL_HEAD     5           /* H's bytes before the address */
#define VL_RXPAY    (VL_HEAD + VM_URLMAX)
#define VL_HELLO_MS 3000        /* after AT+VMP3=: the X16's first frame */
#define VL_IDLE_MS  5000        /* no frame from the X16 this long: the session is over */
#define VL_CUT_MS   200         /* a frame not complete this long after its first byte: dropped */

/* the X16's frames:
     H  version, payload max (2), vrate, fmt, the address   the station
          (vrate 16-128, fmt 1 IMA4, 2 PCM8, 3 PCM16: vmp3.h)
     G  max (2)    the reply's next bytes, at most max of payload (0: none, only "still here")
     B             goodbye
   the modem's answers:
     h  version, status (VM_OK, or a VM_E_*: nothing begun), payload max (2)
     d  waiting (1: what is left ready in the modem, in units of 128 bytes, 255 at most), bytes
     k  waiting (1)     nothing ready (or none asked for)
     e             the reply is over and all of it was sent
     b             goodbye: the old rate and commands 20 ms later */

typedef struct {
    void *ctx;
    /* bytes to the X16 (all of them) */
    void (*ser_write)(void *ctx, const uint8_t *b, size_t n);
    /* the station begun: VM_OK, or why not (VM_E_*) */
    int (*start)(void *ctx, const char *url, const vm_params *p);
    size_t (*ready)(void *ctx);                         /* the reply's bytes made and not read */
    size_t (*read)(void *ctx, uint8_t *b, size_t n);
    int (*over)(void *ctx);                             /* 1: no more will be made */
} vl_io;

typedef struct {
    vl_io io;
    int session;                /* 0 waiting for H, 1 on, 2 over (by B), 3 over (lost) */
    int begun;                  /* a station was started */
    uint32_t started, lastframe;
    unsigned maxpay;
    uint8_t rx[VL_RXPAY + VF_OVERHEAD + 1];
    size_t rxn, rxwant;
    uint32_t rxt;
    uint8_t tx[VL_MAXPAY + VF_OVERHEAD];        /* the last answer, sent again when asked again */
    size_t txn;
    int lastseq;
    uint8_t lasttype;
    uint32_t frames_in, frames_bad, frames_again, bytes_out, empties;
} vl_state;

void vl_init(vl_state *s, const vl_io *io, uint32_t now);
/* bytes from the X16 */
void vl_serial(vl_state *s, const uint8_t *b, size_t n, uint32_t now);
/* the timeouts, often: 1 when the session is over */
int vl_poll(vl_state *s, uint32_t now);

#ifdef __cplusplus
}
#endif
#endif
