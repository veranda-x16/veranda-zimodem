/* vmp3: internet radio made ready for the Commander X16 (Veranda Radio) by
   the Wi-Fi modem's ESP32: an MP3 stream (Icecast, SHOUTcast; its ICY
   metadata) decoded, made mono, filtered and resampled to a rate of VERA's
   PCM FIFO, and sent as 4-bit IMA ADPCM blocks (or 8-bit or, 1.2, 16-bit
   PCM) in records
   the X16 plays (../../../MP3.md).

   Portable C99, no Arduino: the same code runs in the modem (AT+VMP3,
   zvmp3.ino) and on a PC (host/vmp3.c: the tests, the Veranda gates' modem
   stand-in). The MP3 decoder is minimp3 (minimp3/, CC0); everything after
   it (the mono mix, the resampler, the ADPCM encoder, the records) is in
   integers, so the PC and the modem give the same bytes for the same
   decoded samples, and host/vmp3model.py the same again.

   MIT licence (see LICENSE.vpic). */
#ifndef VMP3_H
#define VMP3_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VM_VERSION   1
#define VM_VERSION_S "1.2"
#define VM_HDR       32         /* the reply's header */
#define VM_BLOCK     256        /* an audio record's payload */
#define VM_IMA_N     504        /* samples in an IMA4 block (4 header bytes, 252 of nibbles) */
#define VM_PCM16_N   128        /* (1.2) samples in a PCM16 block (2 bytes each, the low byte first) */
#define VM_VRATE_MIN 16         /* VERA's AUDIO_RATE taken: 6,103.5 Hz ... */
#define VM_VRATE_MAX 128        /* ... (1.2; 1.1: 64) 48,828.1 Hz */
#define VM_TEXTMAX   127        /* a text record's bytes at most */

/* status (the header's offset 3, an end record's byte) */
#define VM_OK        0
#define VM_E_HTTP    1          /* the server's status was not 200 (offset 24) */
#define VM_E_NET     2
#define VM_E_FORMAT  4          /* not MP3 (offset 26: 1 AAC, 2 Ogg, 3 HLS, 4 no MP3 frames, 5 a playlist without an address) */
#define VM_E_DAMAGED 6
#define VM_E_NOMEM   7
#define VM_E_ARGS    9
#define VM_E_TIMEOUT 11         /* the server silent 20 s */
#define VM_E_CANCEL  13

/* format (offset 4) */
#define VM_F_IMA4    1          /* 4-bit IMA ADPCM, 504 samples a block */
#define VM_F_PCM8    2          /* 8-bit signed PCM, 256 samples a block */
#define VM_F_PCM16   3          /* (1.2) 16-bit signed PCM, little-endian (VERA's 16-bit
                                   order: the low byte first), 128 samples a block: the
                                   audio record stays VM_BLOCK bytes for every format */

/* records after the header: a type byte, then */
#define VM_R_AUDIO   0x41       /* 'A': VM_BLOCK bytes */
#define VM_R_TITLE   0x54       /* 'T': n, n bytes: now playing (ICY StreamTitle) */
#define VM_R_NAME    0x4E       /* 'N': n, n bytes: the station's name (icy-name) */
#define VM_R_RECONN  0x52       /* 'R': n: the stream broke, connecting again (try n) */
#define VM_R_END     0x45       /* 'E': the status: the end */

typedef struct {
    unsigned vrate;             /* VERA's AUDIO_RATE, 1-128: out = 25 MHz / 512 x vrate / 128 */
    int fmt;                    /* VM_F_* */
    volatile int *cancel;       /* non-zero: stop; may be NULL */
} vm_params;

/* "<vrate>,<fmt>" (e.g. "42,1"; vrate VM_VRATE_MIN-VM_VRATE_MAX, fmt 1-3): 0, or VM_E_ARGS */
int vm_parse_params(const char *s, vm_params *p);
/* 1: vrate and fmt are ones the modem makes (inline: vmlink.c needs no more of vmp3.c) */
static inline int vm_params_ok(unsigned vrate, int fmt)
{
    return vrate >= VM_VRATE_MIN && vrate <= VM_VRATE_MAX
        && (fmt == VM_F_IMA4 || fmt == VM_F_PCM8 || fmt == VM_F_PCM16);
}
/* the samples in an audio record of fmt (504, 256, 128) */
static inline unsigned vm_block_samples(int fmt)
{
    return fmt == VM_F_IMA4 ? VM_IMA_N : fmt == VM_F_PCM16 ? VM_PCM16_N : VM_BLOCK;
}
/* the output rate in hundredths of a hertz (42: 1,602,173) */
unsigned long vm_out_centihz(unsigned vrate);

/* the reply's bytes as they are made (may wait: the modem's ring): 0 to go on, else stop */
typedef int (*vm_out_fn)(void *ctx, const uint8_t *p, size_t n);

typedef struct vm_dec vm_dec;

/* the decoder (about 26 KB with the resampler's taps: vm_need) */
vm_dec *vm_new(const vm_params *p, vm_out_fn out, void *ctx);
void vm_free(vm_dec *d);
size_t vm_need(unsigned vrate);         /* the heap it may hold at most (but the MP3 decoder's stack) */

/* a response's head, read: its HTTP status, its icy-metaint (0 none), its
   icy-name (NULL none), its Content-Type (NULL none): 0 read the body; else
   a VM_E_* (the header with it then sent, and the end) */
int vm_begin(vm_dec *d, unsigned status, long metaint, const char *name, const char *ctype);
/* the body's bytes: 0 more; else a VM_E_* or the out function's stop */
int vm_data(vm_dec *d, const uint8_t *p, size_t n);
/* the connection broke (try n of the reconnects): a record 'R' n; the
   MP3's and ICY's state reset for the next vm_begin */
int vm_reconnect(vm_dec *d, int n);
/* the end: an error before the header (the header with it), then 'E' st */
int vm_end(vm_dec *d, int st);
/* 1 once the header went out (the stream has played) */
int vm_started(const vm_dec *d);

/* the playlist kinds a Content-Type (or a body's start) names: 0 none, 1 PLS, 2 M3U, 3 HLS */
int vm_playlist_kind(const char *ctype, const uint8_t *body, size_t n);
/* a playlist's first stream address (PLS: File1=; M3U: the first line not '#')
   into url (cap bytes): 0, or -1 none */
int vm_playlist_url(int kind, const uint8_t *body, size_t n, char *url, size_t cap);

/* the whole session: url fetched (HTTP/1.0 with Icy-MetaData; redirects,
   PLS and M3U playlists followed, 6 at most), decoded and sent; when a
   stream that has played breaks, connected again (5 tries, 1-8 s apart;
   the count starts again after 64 KB). The network through net (the
   modem's WiFiClient and TLS; a PC's sockets). Returns the end's status */
typedef struct {
    void *(*dial)(void *ctx, const char *host, int port, int tls);     /* NULL: no connection */
    int (*send)(void *ctx, void *c, const uint8_t *p, size_t n);        /* 0, or -1 */
    int (*recv)(void *ctx, void *c, uint8_t *b, size_t cap);    /* > 0 bytes, 0 closed, -1 silent 20 s, -2 stopped */
    void (*hang)(void *ctx, void *c);
    int (*pause)(void *ctx, unsigned ms);       /* 0, or 1 stopped */
    void (*log)(void *ctx, const char *s);      /* may be NULL */
} vm_net;
int vm_play_url(const char *url, const vm_params *p, const vm_net *net, void *nctx, vm_out_fn out, void *octx);
#define VM_URLMAX 1024
#define VM_UA "VerandaRadio/1.1 (Commander X16; internet radio by the modem)"

/* an error reply without a decoder (no memory for one) */
int vm_error_reply(const vm_params *p, int st, int detail, vm_out_fn out, void *ctx);

/* the parts on their own (the tests, host/vmp3.c) ------------------- */
typedef struct {
    int pred, index;
} vm_ima;
/* n samples into n / 2 bytes, low nibble first */
void vm_ima_encode(vm_ima *s, const int16_t *x, size_t n, uint8_t *out);
void vm_ima_decode(vm_ima *s, const uint8_t *in, size_t n, int16_t *x);

typedef struct vm_rs vm_rs;
vm_rs *vm_rs_new(unsigned long srchz, unsigned vrate);
void vm_rs_free(vm_rs *r);
/* n input samples in; up to cap output samples into y: the count made */
size_t vm_rs_run(vm_rs *r, const int16_t *x, size_t n, int16_t *y, size_t cap);
size_t vm_rs_bytes(unsigned long srchz, unsigned vrate);

extern size_t vm_peak;          /* the most held at once (bytes) */
extern long vm_frames;          /* MP3 frames decoded (the last stream) */

#ifdef __cplusplus
}
#endif
#endif
