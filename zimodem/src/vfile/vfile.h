/*
   VFILE: file transfer between a PC on the network and the Commander X16's
   SD card, through the Wi-Fi card (../../../FILES.md). The modem runs a
   small web server; the X16 does the card's work. This is the part with no
   Arduino in it: the frames on the serial line, the session, the HTTP
   requests and answers, the names. zvfile.ino (the card) and host/vfile.c
   (a PC) give it the serial line, the sockets and the clock.

   Portable C99. Copyright (c) 2026 Marcin Spoczynski. MIT licence
   (LICENSE.vpic).
*/
#ifndef VFILE_H
#define VFILE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define VF_VERSION_S "1.0"
#define VF_PROTO     1
#define VF_MAXPAY    1024       /* a frame's payload at most (the X16 may ask less) */
#define VF_MINPAY    64
#define VF_CLIENTS   4          /* HTTP connections at once */
#define VF_HEADMAX   2048       /* a request's line and headers */
#define VF_PATHMAX   200        /* a path on the card, in its bytes */
#define VF_NAMEMAX   63         /* a name (Veranda's LONG_MAX) */
#define VF_HELLO_MS  3000       /* after AT+VFILE=: the X16's first frame */
#define VF_IDLE_MS   10000      /* no frame from the X16 this long: the session is over */
#define VF_HEAD_MS   15000      /* a request's head not all in */
#define VF_WAIT_MS   60000      /* a request waiting for the X16's turn */
#define VF_BADPINS   5          /* wrong PINs before the lock */
#define VF_LOCK_MS   30000      /* the first lock (doubled each time, 5 minutes at most) */

/* the frame: 'V', type, seq, length (2, low first), payload, CRC-32 (4,
   low first) of type .. payload (zlib's CRC-32) */
#define VF_SOF       0x56
#define VF_OVERHEAD  9

/* the X16's operation results (R) */
enum
{
  VF_OK = 0, VF_ENOTFOUND, VF_EEXISTS, VF_EBADPATH, VF_EPROTECTED, VF_ECARD,
  VF_ECRC, VF_EABORTED, VF_ENOTEMPTY, VF_EFULL, VF_ETOOLONG, VF_EBUSY, VF_ENOTDIR,
  VF_ISDIR, VF_E_COUNT
};

/* what the glue gives the core */
typedef struct vf_io
{
  void *ctx;
  /* bytes to the X16 (all of them; the glue waits while its buffer is full) */
  void (*ser_write)(void *ctx, const uint8_t *b, size_t n);
  /* a new HTTP connection: its handle (>= 0), or -1 none */
  int (*cl_accept)(void *ctx);
  /* up to n bytes: the count, 0 none yet, -1 closed */
  int (*cl_read)(void *ctx, int h, uint8_t *b, size_t n);
  /* all n bytes (the glue waits): 0, or -1 the connection failed */
  int (*cl_write)(void *ctx, int h, const uint8_t *b, size_t n);
  void (*cl_close)(void *ctx, int h);
  /* the other end's address as text (for the X16's log); may be NULL */
  void (*cl_peer)(void *ctx, int h, char *buf, size_t n);
  /* a line for the modem's debug log; may be NULL */
  void (*log)(void *ctx, const char *s);
} vf_io;

typedef struct vf_client
{
  int h;                        /* the glue's handle, -1 free */
  int state;
  uint32_t t;                   /* when it came, or its last progress */
  char head[VF_HEADMAX + 1];
  size_t headn;
  size_t bodyat;                /* where the body begins in head (bytes read with it) */
  /* the request */
  char method[8];
  char target[VF_HEADMAX + 1];  /* the path and query, decoded later */
  long clen;
  int expect100, pinok, chunked;
  char xpin[16];
} vf_client;

typedef struct vf_state
{
  vf_io io;
  int session;                  /* 0 waiting for H, 1 on, 2 over (by B), 3 over (lost) */
  uint32_t started, lastframe;
  uint32_t baud;
  char ip[48];
  unsigned port;
  char pin[12];
  unsigned maxpay;
  /* the serial line in */
  uint8_t rx[VF_MAXPAY + VF_OVERHEAD];
  size_t rxn, rxwant;
  uint32_t rxt;
  /* the last answer, sent again for a frame sent again */
  uint8_t tx[VF_MAXPAY + VF_OVERHEAD];
  size_t txn;
  int lastseq;
  uint8_t lasttype;
  /* the HTTP side */
  vf_client cl[VF_CLIENTS];
  int op;                       /* the client whose request the X16 works on, -1 */
  int opstate;
  uint8_t opid;
  char opkind;
  uint32_t optotal, opdone, opcrc;
  int jfirst;                   /* (a listing: the first entry not yet written) */
  char volume[80], freetext[48];
  int badpins;
  uint32_t lockuntil, lockms;
  char event[96];               /* for the X16's log, with the next 'n' */
  /* counters */
  uint32_t frames_in, frames_bad, frames_again, bytes_up, bytes_down;
} vf_state;

/* the core in a state the glue allocated (it is some 14 KB) */
void vf_init(vf_state *s, const vf_io *io, uint32_t baud, const char *ip, unsigned port, uint32_t now);
/* bytes from the X16 */
void vf_serial(vf_state *s, const uint8_t *b, size_t n, uint32_t now);
/* the web side and the timeouts, often. 0 the session goes on, 1 it is
   over (the X16 said goodbye or went silent): every connection closed */
int vf_poll(vf_state *s, uint32_t now);
/* every connection closed */
void vf_stop(vf_state *s);

/*------------------------------------------------------------ the pieces (tested on a PC) */
uint32_t vf_crc32(uint32_t crc, const uint8_t *p, size_t n);   /* crc: 0 to begin */
/* a frame into out (VF_OVERHEAD + n bytes): its length */
size_t vf_frame(uint8_t *out, uint8_t type, uint8_t seq, const uint8_t *p, size_t n);
/* a path from the web (UTF-8, '%' already decoded) as the card's bytes
   (ISO-8859-16, Veranda's set, which CMDR-DOS keeps as they are): "/" then names joined by "/";
   0 ok, else VF_EBADPATH or VF_ETOOLONG. root: "/" alone allowed */
int vf_cardpath(const char *utf8, char *out, size_t outn, int root);
/* one name (no '/'): the same rules; 0 ok */
int vf_cardname(const char *utf8, char *out, size_t outn);
/* the card's bytes as UTF-8 (out: 3 bytes each at most) */
void vf_utf8(const char *card, char *out, size_t outn);
/* %xx and '+' decoded in place */
void vf_urldecode(char *s);
/* a query's value (decoded) into out; 0 found */
int vf_query(const char *target, const char *key, char *out, size_t outn);

/* a line of CMDR-DOS's long listing ("$=L"): an entry */
typedef struct vf_entry
{
  char name[VF_NAMEMAX + 20];
  int dir;
  uint32_t size;
  int exact;                    /* the size in bytes (else from the KB/MB count) */
  char date[20];                /* "2026-11-16 10:42:07" or "" */
} vf_entry;
/* 1 an entry, 0 not one (., .., the footer) */
int vf_dosline(const char *text, unsigned blocks, vf_entry *e);

/* 1 a peer on the local network (private, link-local, loopback), 0 not */
int vf_local(const char *ip);

const char *vf_errtext(int status);
int vf_httpstatus(int status);
#ifdef __cplusplus
}
#endif
#endif
