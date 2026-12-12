/* vtls_test: the firmware's TLS (zimodem/src/vtls: the roots, the verify
   callback, the dates, STARTTLS's handshake on a connection that was plain)
   on a PC, with the PC's mbedtls 3 (the card's is 2.28; both held to TLS 1.2).

     vtls_test unit                                 the pieces without a network
     vtls_test roots                                every root of the bundle parsed by mbedtls
     vtls_test connect <host> <port> <verify> [now]  TLS from the start (as ATCS)
     vtls_test smtp <host> <port> <verify> [now]     plain, EHLO, STARTTLS, TLS, EHLO again
     vtls_test imap <host> <port> <verify> [now]     plain, STARTTLS, TLS, CAPABILITY

   now: the clock the dates are checked against (seconds since 1970; 0 an
   unknown clock: the dates are not checked; default the PC's clock).
   Prints "RESULT <code> <text> ..." (vtls.h's VT_* codes).

   Copyright (c) 2026 Marcin Spoczynski. MIT licence (LICENSE.vpic).
*/
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/time.h>
#include "../zimodem/src/vtls/vtls.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/pk.h"
#include "psa/crypto.h"

extern const uint8_t vt_roots[];
extern const int vt_roots_count;
extern const size_t vt_roots_size;
extern const char vt_roots_date[];

unsigned long vt_ms(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (unsigned long)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void vt_idle(void)
{
  struct timespec ts = { 0, 2000000 };
  nanosleep(&ts, NULL);
}

/*------------------------------------------------------------ the unit tests */
static int fails = 0;
#define CHECK(c) do { if(!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while(0)

static void unit(void)
{
  int a;
  /* the calendar */
  CHECK(vt_epoch(1970, 1, 1, 0, 0, 0) == 0);
  CHECK(vt_epoch(2000, 3, 1, 0, 0, 0) == 951868800LL);
  CHECK(vt_epoch(2025, 1, 1, 0, 0, 0) == 1735689600LL);
  CHECK(vt_epoch(2026, 12, 12, 13, 14, 15) == 1797081255LL);
  CHECK(vt_epoch(2038, 1, 19, 3, 14, 8) == 2147483648LL);
  CHECK(vt_epoch(2050, 12, 31, 23, 59, 59) == 2556143999LL);
  CHECK(vt_epoch(1999, 12, 31, 23, 59, 59) == 946684799LL);
  CHECK(vt_epoch(2024, 2, 29, 12, 0, 0) == 1709208000LL);
  /* the dates */
  CHECK(vt_check_validity(100, 50, 200) == VT_OK);
  CHECK(vt_check_validity(50, 50, 200) == VT_OK);
  CHECK(vt_check_validity(200, 50, 200) == VT_OK);
  CHECK(vt_check_validity(49, 50, 200) == VT_E_NOTYET);
  CHECK(vt_check_validity(201, 50, 200) == VT_E_EXPIRED);
  CHECK(!vt_clock_known(0));
  CHECK(!vt_clock_known(1000000));
  CHECK(!vt_clock_known(1735689599LL));
  CHECK(vt_clock_known(1735689600LL));
  CHECK(vt_clock_known(1797081255LL));
  /* a failed handshake's meaning */
  CHECK(vt_classify(MBEDTLS_ERR_X509_FATAL_ERROR, 0xFFFFFFFFu) == VT_E_UNTRUSTED);
  CHECK(vt_classify(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED, MBEDTLS_X509_BADCERT_NOT_TRUSTED) == VT_E_UNTRUSTED);
  CHECK(vt_classify(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED, MBEDTLS_X509_BADCERT_CN_MISMATCH) == VT_E_NAME);
  CHECK(vt_classify(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED, MBEDTLS_X509_BADCERT_CN_MISMATCH | MBEDTLS_X509_BADCERT_NOT_TRUSTED) == VT_E_UNTRUSTED);
  CHECK(vt_classify(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED, MBEDTLS_X509_BADCERT_EXPIRED) == VT_E_EXPIRED);
  CHECK(vt_classify(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED, MBEDTLS_X509_BADCERT_FUTURE) == VT_E_NOTYET);
  CHECK(vt_classify(MBEDTLS_ERR_SSL_CA_CHAIN_REQUIRED, 0xFFFFFFFFu) == VT_E_UNTRUSTED);
  CHECK(vt_classify(MBEDTLS_ERR_SSL_ALLOC_FAILED, 0) == VT_E_MEMORY);
  CHECK(vt_classify(MBEDTLS_ERR_SSL_HANDSHAKE_FAILURE, 0) == VT_E_HANDSHAKE);
  CHECK(vt_classify(-0x0050, 0) == VT_E_HANDSHAKE);
  /* AT+VTLS's arguments */
  CHECK(vt_parse_cmd("", 0, &a) == VT_CMD_QUERY);
  CHECK(vt_parse_cmd("?", 1, &a) == VT_CMD_QUERY);
  CHECK(vt_parse_cmd("=0", 2, &a) == VT_CMD_SET && a == 0);
  CHECK(vt_parse_cmd("=1", 2, &a) == VT_CMD_SET && a == 1);
  CHECK(vt_parse_cmd("=1 ", 3, &a) == VT_CMD_SET && a == 1);
  CHECK(vt_parse_cmd("=2", 2, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=10", 3, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=", 1, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("1", 1, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("??", 2, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=STARTTLS", 9, &a) == VT_CMD_START && a == 0);
  CHECK(vt_parse_cmd("=starttls", 9, &a) == VT_CMD_START && a == 0);
  CHECK(vt_parse_cmd("=StartTLS,3", 11, &a) == VT_CMD_START && a == 3);
  CHECK(vt_parse_cmd("=STARTTLS,12", 12, &a) == VT_CMD_START && a == 12);
  CHECK(vt_parse_cmd("=STARTTLS,", 10, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=STARTTLS,0", 11, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=STARTTLS,x", 11, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=STARTTLS3", 10, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=START", 6, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=STARTTLS,99999999999", 21, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=NEXT0", 6, &a) == VT_CMD_NEXT && a == 0);
  CHECK(vt_parse_cmd("=next0", 6, &a) == VT_CMD_NEXT && a == 0);
  CHECK(vt_parse_cmd("=Next1", 6, &a) == VT_CMD_NEXT && a == 1);
  CHECK(vt_parse_cmd("=NEXT0\r", 7, &a) == VT_CMD_NEXT && a == 0);
  CHECK(vt_parse_cmd("=NEXT", 5, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=NEXT2", 6, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=NEXT00", 7, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("=NEXT,0", 7, &a) == VT_CMD_BAD);
  CHECK(vt_parse_cmd("NEXT0", 5, &a) == VT_CMD_BAD);
  /* the settings file */
  a = 7;
  CHECK(vt_parse_settings("", 0, &a) == 0 && a == 7);
  CHECK(vt_parse_settings("tlsverify=0\n", 12, &a) == 1 && a == 0);
  CHECK(vt_parse_settings("tlsverify=1", 11, &a) == 1 && a == 1);
  CHECK(vt_parse_settings("x=1\r\ntlsverify=0\r\n", 18, &a) == 1 && a == 0);
  a = 1;
  CHECK(vt_parse_settings("tlsverify=2\n", 12, &a) == 0 && a == 1);
  CHECK(vt_parse_settings("tlsverify=00\n", 13, &a) == 0 && a == 1);
  CHECK(vt_parse_settings("TLSVERIFY=0", 11, &a) == 1 && a == 0);
  /* the texts */
  CHECK(strcmp(vt_error_text(VT_E_UNTRUSTED), "certificate not trusted") == 0);
  CHECK(strcmp(vt_error_text(99), "unknown") == 0);
  /* verification without a name is refused */
  {
    vt_conn *c = vt_new();
    CHECK(c != NULL && vt_setup(c, "", 1, NULL, NULL, NULL) == VT_E_NAME);
    vt_free(c);
  }
  printf("unit: %s (%d failed)\n", fails ? "FAIL" : "ok", fails);
}

/* every entry of the bundle: its key parsed as the card's callback parses it */
static void roots(void)
{
  const uint8_t *p = vt_roots + 2;
  int n = (vt_roots[0] << 8) | vt_roots[1], i, bad = 0;
  size_t prevl = 0;
  const uint8_t *prev = NULL;
  CHECK(n == vt_roots_count);
  for(i = 0; i < n; i++)
  {
    size_t nl = ((size_t)p[0] << 8) | p[1], kl = ((size_t)p[2] << 8) | p[3];
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    if(mbedtls_pk_parse_public_key(&pk, p + 4 + nl, kl) != 0)
      bad++;
    mbedtls_pk_free(&pk);
    if(prev != NULL)
    {
      size_t m = prevl < nl ? prevl : nl;
      int cmp = memcmp(prev, p + 4, m);
      CHECK(cmp < 0 || (cmp == 0 && prevl <= nl));   /* (sorted: the search's order) */
    }
    prev = p + 4;
    prevl = nl;
    p += 4 + nl + kl;
  }
  CHECK((size_t)(p - vt_roots) == vt_roots_size);
  CHECK(bad == 0);
  printf("roots: %d, %zu bytes, Mozilla's of %s, keys unparsed: %d: %s\n", n, vt_roots_size, vt_roots_date, bad, fails ? "FAIL" : "ok");
}

/*------------------------------------------------------------ the network */
static int sock_send(void *io, const unsigned char *buf, size_t n)
{
  ssize_t r = send(*(int *)io, buf, n, MSG_NOSIGNAL);
  if(r >= 0)
    return (int)r;
  return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
}

static int sock_recv(void *io, unsigned char *buf, size_t n)
{
  ssize_t r = recv(*(int *)io, buf, n, MSG_DONTWAIT);
  if(r > 0)
    return (int)r;
  if(r == 0)
    return -1;
  return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
}

static int tcp(const char *host, const char *port)
{
  struct addrinfo hints, *res, *ai;
  int fd = -1;
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  if(getaddrinfo(host, port, &hints, &res) != 0)
    return -1;
  for(ai = res; ai != NULL; ai = ai->ai_next)
  {
    struct timeval tv = { 15, 0 };
    fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if(fd < 0)
      continue;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if(connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
      break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  return fd;
}

/* a line of the plain stream (blocking, with the socket's timeout) */
static int plain_line(int fd, char *ln, size_t cap)
{
  size_t n = 0;
  for(;;)
  {
    char ch;
    ssize_t r = recv(fd, &ch, 1, 0);
    if(r <= 0)
      return -1;
    if(ch == '\n')
      break;
    if(ch != '\r' && n + 1 < cap)
      ln[n++] = ch;
  }
  ln[n] = 0;
  return (int)n;
}

/* a line of the TLS stream */
static int tls_line(vt_conn *c, char *ln, size_t cap)
{
  size_t n = 0;
  unsigned long t0 = vt_ms();
  for(;;)
  {
    unsigned char ch;
    int r = vt_read(c, &ch, 1);
    if(r < 0)
      return -1;
    if(r == 0)
    {
      if(vt_ms() - t0 > 15000)
        return -1;
      vt_idle();
      continue;
    }
    if(ch == '\n')
      break;
    if(ch != '\r' && n + 1 < cap)
      ln[n++] = (char)ch;
  }
  ln[n] = 0;
  return (int)n;
}

static void tls_say(vt_conn *c, const char *s)
{
  vt_write(c, (const unsigned char *)s, strlen(s), 15000);
}

static int result(vt_conn *c, int r, const char *what)
{
  printf("RESULT %d %s (%s) mbedtls=-0x%04x flags=0x%08x dates=%d cipher=%s\n", r, vt_error_text(r), what,
         (unsigned)-vt_mbedtls_error(c), (unsigned)vt_verify_flags(c), vt_dates_checked(c), vt_cipher(c));
  return r;
}

static int run(const char *mode, const char *host, const char *port, int verify, long long now)
{
  char ln[600];
  int fd = tcp(host, port), r, ok = 0;
  vt_conn *c;
  if(fd < 0)
  {
    printf("RESULT %d %s\n", VT_E_NET, vt_error_text(VT_E_NET));
    return VT_E_NET;
  }
  if(strcmp(mode, "smtp") == 0)
  {
    /* 220, EHLO, its 250s, STARTTLS, 220: then TLS on the same connection */
    do { if(plain_line(fd, ln, sizeof ln) < 0) goto lost; printf("S: %s\n", ln); } while(ln[3] == '-');
    send(fd, "EHLO veranda.invalid\r\n", 22, 0);
    do { if(plain_line(fd, ln, sizeof ln) < 0) goto lost; printf("S: %s\n", ln); } while(ln[3] == '-');
    send(fd, "STARTTLS\r\n", 10, 0);
    if(plain_line(fd, ln, sizeof ln) < 0 || strncmp(ln, "220", 3) != 0)
      goto lost;
    printf("S: %s\n", ln);
  }
  else
  if(strcmp(mode, "imap") == 0)
  {
    if(plain_line(fd, ln, sizeof ln) < 0)
      goto lost;
    printf("S: %s\n", ln);
    send(fd, "a1 STARTTLS\r\n", 13, 0);
    do { if(plain_line(fd, ln, sizeof ln) < 0) goto lost; printf("S: %s\n", ln); } while(strncmp(ln, "a1 ", 3) != 0);
    if(strncmp(ln, "a1 OK", 5) != 0)
      goto lost;
  }
  c = vt_new();
  r = vt_setup(c, host, verify, sock_send, sock_recv, &fd);
  if(r == VT_OK)
    r = vt_handshake(c, 20000, now);
  result(c, r, mode);
  if(r == VT_OK)
  {
    if(strcmp(mode, "connect") == 0)
    {
      snprintf(ln, sizeof ln, "HEAD / HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
      tls_say(c, ln);
      if(tls_line(c, ln, sizeof ln) >= 0)
      {
        printf("S: %s\n", ln);
        ok = strncmp(ln, "HTTP/", 5) == 0;
      }
    }
    else
    if(strcmp(mode, "smtp") == 0)
    {
      tls_say(c, "EHLO veranda.invalid\r\n");
      do { if(tls_line(c, ln, sizeof ln) < 0) break; printf("S(tls): %s\n", ln); ok = strncmp(ln, "250", 3) == 0; } while(ln[3] == '-');
      tls_say(c, "QUIT\r\n");
    }
    else
    {
      tls_say(c, "a2 CAPABILITY\r\n");
      do { if(tls_line(c, ln, sizeof ln) < 0) break; printf("S(tls): %s\n", ln); } while(strncmp(ln, "a2 ", 3) != 0);
      ok = strncmp(ln, "a2 OK", 5) == 0;
      tls_say(c, "a3 LOGOUT\r\n");
    }
    printf("DATA %s\n", ok ? "ok" : "none");
    vt_close(c);
  }
  vt_free(c);
  close(fd);
  return r;
lost:
  printf("RESULT %d plain part failed\n", VT_E_CLOSED);
  close(fd);
  return VT_E_CLOSED;
}

int main(int argc, char **argv)
{
  psa_crypto_init();
  if(argc >= 2 && strcmp(argv[1], "unit") == 0)
  {
    unit();
    return fails ? 1 : 0;
  }
  if(argc >= 2 && strcmp(argv[1], "roots") == 0)
  {
    roots();
    return fails ? 1 : 0;
  }
  if(argc >= 5)
  {
    long long now = argc >= 6 ? atoll(argv[5]) : (long long)time(NULL);
    run(argv[1], argv[2], argv[3], atoi(argv[4]), now);
    return 0;
  }
  fprintf(stderr, "usage: vtls_test unit | roots | connect|smtp|imap <host> <port> <verify> [now]\n");
  return 2;
}
