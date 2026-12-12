/* Veranda Zimodem 1.1: TLS with the server's certificate checked
   (vtls.c; the commands: ../../zvtls.ino; TLS.md).

   A TLS client session on any byte stream the caller moves (a socket of
   its own, or a connection that was plain until STARTTLS): mbedtls with
   the roots of vt_roots.c (ESP-IDF's certificate bundle form, searched by
   the esp32 core's esp_crt_bundle.c), the name the user gave checked
   against the certificate (and sent as SNI), and the certificate's dates
   checked against the clock when the clock is known.

   Portable C99 on mbedtls 2.28 (the esp32 core 2.0.17's) and 3.x (the
   host tests, host/vtls_test.c). The caller provides vt_ms() and
   vt_idle().

   Copyright (c) 2026 Marcin Spoczynski. MIT licence (LICENSE.vpic).
*/
#ifndef VTLS_H
#define VTLS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define VT_VERSION_S "1.1"      /* AT+VTLS?'s first line: VTLS 1.1 ... */

/* results (AT+VTLS?'s LAST line, the TLS ERROR line) */
#define VT_OK           0
#define VT_E_NET        1       /* no TCP connection (the name not found, refused, no answer) */
#define VT_E_HANDSHAKE  2       /* the TLS handshake failed (no common cipher, the server closed) */
#define VT_E_UNTRUSTED  3       /* the certificate is not signed by a known root (or self-signed) */
#define VT_E_NAME       4       /* the certificate is not for the name dialled */
#define VT_E_EXPIRED    5       /* a certificate of the chain has expired */
#define VT_E_NOTYET     6       /* a certificate of the chain is not valid yet */
#define VT_E_TIMEOUT    7       /* the handshake took too long */
#define VT_E_MEMORY     8       /* not enough memory for a TLS session */
#define VT_E_STATE      9       /* STARTTLS: no such connection, not a plain outgoing one */
#define VT_E_CLOSED     10      /* the connection closed */
#define VT_E_COUNT      11

const char *vt_error_text(int e);

/* the transport: send returns the bytes taken (> 0), 0 (try again), or < 0
   (closed); recv the bytes read (> 0), 0 (nothing now), or < 0 (closed) */
typedef int (*vt_send_fn)(void *io, const unsigned char *buf, size_t n);
typedef int (*vt_recv_fn)(void *io, unsigned char *buf, size_t n);

typedef struct vt_conn vt_conn;

/* provided by the caller */
unsigned long vt_ms(void);      /* a millisecond clock */
void vt_idle(void);             /* let other work run a moment (the handshake's wait) */

vt_conn *vt_new(void);          /* NULL: no memory */
void vt_free(vt_conn *c);

/* the session set up for the server name (SNI; and the name checked when
   verify) over the transport: VT_OK, VT_E_MEMORY or VT_E_HANDSHAKE */
int vt_setup(vt_conn *c, const char *name, int verify, vt_send_fn send, vt_recv_fn recv, void *io);

/* the handshake, within timeout_ms; then (verify, and now >= 0: the UTC
   time in seconds since 1970) the server's chain's dates: VT_OK or VT_E_* */
int vt_handshake(vt_conn *c, unsigned long timeout_ms, long long now);

int vt_read(vt_conn *c, unsigned char *buf, size_t n);   /* > 0 bytes, 0 none now, < 0 closed */
int vt_pending(vt_conn *c);     /* bytes ready to read without the transport (after vt_pump) */
int vt_pump(vt_conn *c);        /* one record taken from the transport if it has one: vt_pending() */
int vt_peek(vt_conn *c);        /* the next byte, or -1 */
int vt_write(vt_conn *c, const unsigned char *buf, size_t n, unsigned long timeout_ms); /* n, or < 0 */
int vt_closed(vt_conn *c);      /* the server ended the session (or it failed) */
void vt_close(vt_conn *c);      /* close_notify sent (best effort) */

int vt_mbedtls_error(vt_conn *c);       /* the last mbedtls error (0: none) */
uint32_t vt_verify_flags(vt_conn *c);   /* mbedtls's verify flags of the handshake */
const char *vt_cipher(vt_conn *c);      /* the cipher suite, after the handshake */
int vt_dates_checked(vt_conn *c);       /* the handshake checked the dates (the clock was known) */

/* -- the pieces without mbedtls (host-tested on their own) -- */

/* seconds since 1970-01-01 00:00 UTC of a calendar time (no leap seconds) */
long long vt_epoch(int year, int mon, int day, int hour, int min, int sec);

/* VT_OK, VT_E_NOTYET (now < from) or VT_E_EXPIRED (now > to) */
int vt_check_validity(long long now, long long from, long long to);

/* a clock that can be believed: after 2025-01-01 (the ESP32 starts at 1970) */
int vt_clock_known(long long now);

/* the error a failed handshake means: its mbedtls code and verify flags */
int vt_classify(int mbedtls_ret, uint32_t flags);

/* AT+VTLS's arguments (what follows "VTLS", case ignored):
     "" or "?"              VT_CMD_QUERY
     "=0", "=1"             VT_CMD_SET, *arg 0 or 1
     "=STARTTLS"            VT_CMD_START, *arg 0 (the current connection)
     "=STARTTLS,<id>"       VT_CMD_START, *arg the connection's id (> 0)
     "=NEXT0", "=NEXT1"     VT_CMD_NEXT, *arg 0 (the next ATCS/ATDS/STARTTLS
                            not checked) or 1 (that cancelled)
   anything else: VT_CMD_BAD */
#define VT_CMD_BAD    (-1)
#define VT_CMD_QUERY  0
#define VT_CMD_SET    1
#define VT_CMD_START  2
#define VT_CMD_NEXT   3
int vt_parse_cmd(const char *s, size_t n, int *arg);

/* the saved settings file's text ("tlsverify=0" or "=1", a line):
   1 and *verify set when it says, else 0 (*verify untouched) */
int vt_parse_settings(const char *text, size_t n, int *verify);

#ifdef __cplusplus
}
#endif
#endif
