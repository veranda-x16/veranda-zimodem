/* Veranda Zimodem 1.1: TLS with the server's certificate checked (vtls.h).

   Copyright (c) 2026 Marcin Spoczynski. MIT licence (LICENSE.vpic).
*/
#include "vtls.h"
#include <stdlib.h>
#include <string.h>
#include "mbedtls/version.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/error.h"

#ifndef MBEDTLS_ERR_NET_CONN_RESET
# define MBEDTLS_ERR_NET_CONN_RESET -0x0050
#endif

#include "mbedtls/md.h"
#include "mbedtls/pk.h"

/* the roots (vt_roots.c: ESP-IDF's certificate bundle form) */
extern const uint8_t vt_roots[];
extern const int vt_roots_count;

/* one verification's state, across mbedtls's calls of vt_verify_cb (the
   chain's top first, the server's own certificate, depth 0, last) */
typedef struct vt_vstate
{
  int started;
  int pending;          /* the top was not trusted: a root must sign some certificate below */
  int anchored;         /* a certificate of the chain is signed by a root of the bundle */
} vt_vstate;

struct vt_conn
{
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  vt_send_fn send;
  vt_recv_fn recv;
  void *io;
  int verify;
  int setup;            /* mbedtls_ssl_setup done */
  int ready;            /* the handshake done */
  int closed;
  int err;              /* the last mbedtls error */
  uint32_t flags;
  int peek;             /* a byte read ahead (vt_pump), or -1 */
  int dates;            /* the dates checked */
  mbedtls_x509_crt dummy_ca;    /* (mbedtls wants a CA chain: an empty one; the roots are the callback's) */
  vt_vstate vs;
};

static const char *const vt_texts[VT_E_COUNT] = {
  "OK",
  "no connection",
  "TLS handshake failed",
  "certificate not trusted",
  "certificate is for another name",
  "certificate expired",
  "certificate not valid yet",
  "TLS handshake timed out",
  "not enough memory for TLS",
  "no plain connection to secure",
  "connection closed",
};

const char *vt_error_text(int e)
{
  return (e >= 0 && e < VT_E_COUNT) ? vt_texts[e] : "unknown";
}

/*------------------------------------------------------------ the roots */
/* the bundle's entry whose subject is this name: its public key (DER), or
   NULL. (The entries are sorted by subject, of varying length: a walk.) */
static const uint8_t *vt_roots_key(const unsigned char *name, size_t len, size_t *keylen)
{
  const uint8_t *p = vt_roots + 2;
  int n = vt_roots_count, i;
  for(i = 0; i < n; i++)
  {
    size_t nl = ((size_t)p[0] << 8) | p[1];
    size_t kl = ((size_t)p[2] << 8) | p[3];
    if(nl == len && memcmp(p + 4, name, len) == 0)
    {
      *keylen = kl;
      return p + 4 + nl;
    }
    p += 4 + nl + kl;
  }
  return NULL;
}

/* this certificate is signed by a root of the bundle (its issuer's name
   found, its signature checked with that root's key) */
static int vt_signed_by_root(const mbedtls_x509_crt *crt)
{
  size_t kl = 0;
  const uint8_t *key = vt_roots_key(crt->issuer_raw.p, crt->issuer_raw.len, &kl);
  const mbedtls_md_info_t *md;
  unsigned char hash[MBEDTLS_MD_MAX_SIZE];
  mbedtls_pk_context pk;
  int ok = 0;
  if(key == NULL)
    return 0;
  md = mbedtls_md_info_from_type(crt->sig_md);
  if(md == NULL)
    return 0;
  mbedtls_pk_init(&pk);
  if(mbedtls_pk_parse_public_key(&pk, key, kl) == 0
  && mbedtls_pk_can_do(&pk, crt->sig_pk)
  && mbedtls_md(md, crt->tbs.p, crt->tbs.len, hash) == 0
  && mbedtls_pk_verify_ext(crt->sig_pk, crt->sig_opts, &pk, crt->sig_md, hash,
                           mbedtls_md_get_size(md), crt->sig.p, crt->sig.len) == 0)
    ok = 1;
  mbedtls_pk_free(&pk);
  return ok;
}

/* mbedtls's verify callback, for each certificate of the chain it built
   from the server's (the top first). mbedtls has checked each child's
   signature with its parent in the chain, the name (CN_MISMATCH on the
   server's own, depth 0) and, where it can, the dates; its trust store is
   empty, so the top is always NOT_TRUSTED. The chain is trusted when a
   root of the bundle signed one of its certificates: the top (as ESP-IDF's
   esp_crt_bundle.c does), or one below it, when the server sent a cross
   certificate of a root (e.g. "GTS Root R4" signed by the old "GlobalSign
   Root CA", which Mozilla no longer has) above the root's own child. The
   certificates above that one are not on the path: their flags are not
   counted. No root found: NOT_TRUSTED on depth 0. */
static int vt_verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
  vt_vstate *vs = (vt_vstate *)ctx;
  if(!vs->started)
  {
    vs->started = 1;
    vs->pending = 0;
    vs->anchored = 0;
    /* the top: not trusted by mbedtls (its store is empty) */
    if(*flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
    {
      if(vt_signed_by_root(crt))
      {
        vs->anchored = 1;
        *flags &= ~(uint32_t)(MBEDTLS_X509_BADCERT_NOT_TRUSTED | MBEDTLS_X509_BADCERT_BAD_MD);
      }
      else
      {
        vs->pending = 1;
        *flags = 0;     /* (counted only if no root signs a certificate below) */
      }
    }
  }
  else
  if(vs->pending && !vs->anchored)
  {
    if(vt_signed_by_root(crt))
    {
      vs->anchored = 1;
      /* (its NOT_TRUSTED, if any, was about its parent in the chain: the cross certificate) */
      *flags &= ~(uint32_t)MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    }
    else
      *flags = 0;       /* (above the path, or no path at all: decided at depth 0) */
  }
  if(depth == 0)
  {
    if(vs->pending && !vs->anchored)
      *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    vs->started = 0;    /* (the next verification starts afresh) */
  }
  return 0;
}

/*------------------------------------------------------------ pieces without mbedtls */
static long long vt_days(int y, int m, int d)
{
  /* days from 1970-01-01 of a proleptic Gregorian date (H. Hinnant's) */
  long long yy = y - (m <= 2);
  long long era = (yy >= 0 ? yy : yy - 399) / 400;
  long long yoe = yy - era * 400;
  long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

long long vt_epoch(int year, int mon, int day, int hour, int min, int sec)
{
  return vt_days(year, mon, day) * 86400LL + hour * 3600LL + min * 60LL + sec;
}

int vt_check_validity(long long now, long long from, long long to)
{
  if(now < from)
    return VT_E_NOTYET;
  if(now > to)
    return VT_E_EXPIRED;
  return VT_OK;
}

int vt_clock_known(long long now)
{
  return now >= 1735689600LL;   /* 2025-01-01 00:00:00 UTC */
}

int vt_classify(int ret, uint32_t flags)
{
  if(ret == MBEDTLS_ERR_X509_FATAL_ERROR)
    return VT_E_UNTRUSTED;      /* (a verify callback's refusal) */
  if(ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED || ret == MBEDTLS_ERR_SSL_CA_CHAIN_REQUIRED)
  {
    if(flags == 0xFFFFFFFFu || (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED))
      return VT_E_UNTRUSTED;
    if(flags & MBEDTLS_X509_BADCERT_EXPIRED)
      return VT_E_EXPIRED;
    if(flags & MBEDTLS_X509_BADCERT_FUTURE)
      return VT_E_NOTYET;
    if(flags & MBEDTLS_X509_BADCERT_CN_MISMATCH)
      return VT_E_NAME;
    return VT_E_UNTRUSTED;      /* (a bad key, a key usage, a revoked one...) */
  }
  if(ret == MBEDTLS_ERR_SSL_ALLOC_FAILED)
    return VT_E_MEMORY;
  return VT_E_HANDSHAKE;
}

static int vt_lc(int c)
{
  return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int vt_word(const char *s, size_t n, size_t *i, const char *w)
{
  size_t k = 0;
  while(w[k] != 0)
  {
    if(*i + k >= n || vt_lc((unsigned char)s[*i + k]) != w[k])
      return 0;
    k++;
  }
  *i += k;
  return 1;
}

int vt_parse_cmd(const char *s, size_t n, int *arg)
{
  size_t i = 0;
  *arg = 0;
  while(n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\r' || s[n - 1] == '\n'))
    n--;
  if(n == 0 || (n == 1 && s[0] == '?'))
    return VT_CMD_QUERY;
  if(s[i++] != '=')
    return VT_CMD_BAD;
  if(n == 2 && (s[1] == '0' || s[1] == '1'))
  {
    *arg = s[1] - '0';
    return VT_CMD_SET;
  }
  if(vt_word(s, n, &i, "next"))
  {
    if(i + 1 == n && (s[i] == '0' || s[i] == '1'))
    {
      *arg = s[i] - '0';
      return VT_CMD_NEXT;
    }
    return VT_CMD_BAD;
  }
  if(!vt_word(s, n, &i, "starttls"))
    return VT_CMD_BAD;
  if(i == n)
    return VT_CMD_START;
  if(s[i++] != ',' || i == n)
    return VT_CMD_BAD;
  {
    long id = 0;
    for(; i < n; i++)
    {
      if(s[i] < '0' || s[i] > '9' || id > 100000)
        return VT_CMD_BAD;
      id = id * 10 + (s[i] - '0');
    }
    if(id <= 0)
      return VT_CMD_BAD;
    *arg = (int)id;
  }
  return VT_CMD_START;
}

int vt_parse_settings(const char *text, size_t n, int *verify)
{
  size_t i = 0;
  int found = 0;
  while(i < n)
  {
    size_t e = i, k;
    while(e < n && text[e] != '\n' && text[e] != '\r')
      e++;
    k = i;
    if(vt_word(text, e, &k, "tlsverify=") && k + 1 == e && (text[k] == '0' || text[k] == '1'))
    {
      *verify = text[k] - '0';
      found = 1;
    }
    i = e + 1;
  }
  return found;
}

/*------------------------------------------------------------ the session */
static int vt_bio_send(void *ctx, const unsigned char *buf, size_t n)
{
  vt_conn *c = (vt_conn *)ctx;
  int r = c->send(c->io, buf, n);
  if(r > 0)
    return r;
  return r == 0 ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_CONN_RESET;
}

static int vt_bio_recv(void *ctx, unsigned char *buf, size_t n)
{
  vt_conn *c = (vt_conn *)ctx;
  int r = c->recv(c->io, buf, n);
  if(r > 0)
    return r;
  return r == 0 ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_CONN_RESET;
}

vt_conn *vt_new(void)
{
  vt_conn *c = (vt_conn *)calloc(1, sizeof(vt_conn));
  if(c == NULL)
    return NULL;
  mbedtls_ssl_init(&c->ssl);
  mbedtls_ssl_config_init(&c->conf);
  mbedtls_entropy_init(&c->entropy);
  mbedtls_ctr_drbg_init(&c->drbg);
  mbedtls_x509_crt_init(&c->dummy_ca);
  c->peek = -1;
  return c;
}

void vt_free(vt_conn *c)
{
  if(c == NULL)
    return;
  mbedtls_ssl_free(&c->ssl);
  mbedtls_ssl_config_free(&c->conf);
  mbedtls_ctr_drbg_free(&c->drbg);
  mbedtls_entropy_free(&c->entropy);
  mbedtls_x509_crt_free(&c->dummy_ca);
  free(c);
}

int vt_setup(vt_conn *c, const char *name, int verify, vt_send_fn send, vt_recv_fn recv, void *io)
{
  static const char pers[] = "veranda-zimodem-vtls";
  int ret;
  c->send = send;
  c->recv = recv;
  c->io = io;
  c->verify = verify;
  c->closed = 1;
  if(verify && (name == NULL || name[0] == 0))
    return VT_E_NAME;           /* (no name: nothing to check the certificate against) */
  if((ret = mbedtls_ctr_drbg_seed(&c->drbg, mbedtls_entropy_func, &c->entropy,
                                  (const unsigned char *)pers, sizeof pers - 1)) != 0
  || (ret = mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) != 0)
  {
    c->err = ret;
    return vt_classify(ret, 0);
  }
  /* TLS 1.2 (the core's mbedtls 2.28 has no 1.3; 1.0 and 1.1 refused) */
#if MBEDTLS_VERSION_MAJOR >= 3
  mbedtls_ssl_conf_min_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_2);
#else
  mbedtls_ssl_conf_min_version(&c->conf, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
#endif
  mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &c->drbg);
  if(verify)
  {
    mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&c->conf, &c->dummy_ca, NULL);
    mbedtls_ssl_conf_verify(&c->conf, vt_verify_cb, &c->vs);
  }
  else
    mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_NONE);
  if((ret = mbedtls_ssl_setup(&c->ssl, &c->conf)) != 0)
  {
    c->err = ret;
    return vt_classify(ret, 0);
  }
  c->setup = 1;
  /* the name the user gave: SNI, and what the certificate must be for */
  if((ret = mbedtls_ssl_set_hostname(&c->ssl, (name != NULL && name[0] != 0) ? name : NULL)) != 0)
  {
    c->err = ret;
    return vt_classify(ret, 0);
  }
  mbedtls_ssl_set_bio(&c->ssl, c, vt_bio_send, vt_bio_recv, NULL);
  c->closed = 0;
  return VT_OK;
}

static long long vt_x509_time(const mbedtls_x509_time *t)
{
  return vt_epoch(t->year, t->mon, t->day, t->hour, t->min, t->sec);
}

/* the dates of the chain the server sent, up to the first certificate a
   root of the bundle signed (what comes after it is not on the path) */
static int vt_check_chain_dates(vt_conn *c, long long now)
{
  const mbedtls_x509_crt *p = mbedtls_ssl_get_peer_cert(&c->ssl);
  for(; p != NULL && p->raw.len > 0; p = p->next)
  {
    int r = vt_check_validity(now, vt_x509_time(&p->valid_from), vt_x509_time(&p->valid_to));
    if(r != VT_OK)
      return r;
    {
      size_t kl;
      if(vt_roots_key(p->issuer_raw.p, p->issuer_raw.len, &kl) != NULL)
        break;
    }
  }
  return VT_OK;
}

int vt_handshake(vt_conn *c, unsigned long timeout_ms, long long now)
{
  unsigned long t0 = vt_ms();
  int ret;
  if(!c->setup || c->closed)
    return VT_E_HANDSHAKE;
  while((ret = mbedtls_ssl_handshake(&c->ssl)) != 0)
  {
    if(ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE)
    {
      c->err = ret;
      c->flags = mbedtls_ssl_get_verify_result(&c->ssl);
      c->closed = 1;
      return vt_classify(ret, c->flags);
    }
    if(vt_ms() - t0 > timeout_ms)
    {
      c->closed = 1;
      return VT_E_TIMEOUT;
    }
    vt_idle();
  }
  c->flags = mbedtls_ssl_get_verify_result(&c->ssl);
  if(c->verify && vt_clock_known(now))
  {
    int r = vt_check_chain_dates(c, now);
    if(r != VT_OK)
    {
      vt_close(c);
      c->closed = 1;
      return r;
    }
    c->dates = 1;
  }
  c->ready = 1;
  return VT_OK;
}

static int vt_fail(vt_conn *c, int ret)
{
  c->err = ret;
  c->closed = 1;
  return -1;
}

static int vt_ok_retry(int ret)
{
  if(ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE)
    return 1;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
  if(ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
    return 1;
#endif
  return 0;
}

int vt_read(vt_conn *c, unsigned char *buf, size_t n)
{
  int got = 0, ret;
  if(n == 0)
    return 0;
  if(c->peek >= 0)
  {
    buf[got++] = (unsigned char)c->peek;
    c->peek = -1;
    if((size_t)got == n || mbedtls_ssl_get_bytes_avail(&c->ssl) == 0)
      return got;
  }
  if(!c->ready || c->closed)
    return got > 0 ? got : -1;
  ret = mbedtls_ssl_read(&c->ssl, buf + got, n - got);
  if(ret > 0)
    return got + ret;
  if(ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
  {
    c->closed = 1;
    return got > 0 ? got : -1;
  }
  if(vt_ok_retry(ret))
    return got;
  vt_fail(c, ret);
  return got > 0 ? got : -1;
}

int vt_pending(vt_conn *c)
{
  int n = c->ready ? (int)mbedtls_ssl_get_bytes_avail(&c->ssl) : 0;
  return n + (c->peek >= 0 ? 1 : 0);
}

int vt_pump(vt_conn *c)
{
  if(vt_pending(c) == 0 && c->ready && !c->closed)
  {
    unsigned char b;
    int ret = mbedtls_ssl_read(&c->ssl, &b, 1);
    if(ret == 1)
      c->peek = b;
    else
    if(ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
      c->closed = 1;
    else
    if(!vt_ok_retry(ret))
      vt_fail(c, ret);
  }
  return vt_pending(c);
}

int vt_peek(vt_conn *c)
{
  if(vt_pump(c) == 0)
    return -1;
  if(c->peek < 0)
  {
    unsigned char b;
    if(mbedtls_ssl_read(&c->ssl, &b, 1) != 1)
      return -1;
    c->peek = b;
  }
  return c->peek;
}

int vt_write(vt_conn *c, const unsigned char *buf, size_t n, unsigned long timeout_ms)
{
  size_t done = 0;
  unsigned long t0 = vt_ms();
  if(!c->ready || c->closed)
    return -1;
  while(done < n)
  {
    int ret = mbedtls_ssl_write(&c->ssl, buf + done, n - done);
    if(ret > 0)
    {
      done += (size_t)ret;
      continue;
    }
    if(!vt_ok_retry(ret))
      return vt_fail(c, ret);
    if(vt_ms() - t0 > timeout_ms)
      return done > 0 ? (int)done : -1;
    vt_idle();
  }
  return (int)done;
}

int vt_closed(vt_conn *c)
{
  return c->closed;
}

void vt_close(vt_conn *c)
{
  if(c->ready && !c->closed)
    mbedtls_ssl_close_notify(&c->ssl);
  c->closed = 1;
}

int vt_mbedtls_error(vt_conn *c)
{
  return c->err;
}

uint32_t vt_verify_flags(vt_conn *c)
{
  return c->flags;
}

const char *vt_cipher(vt_conn *c)
{
  return c->ready ? mbedtls_ssl_get_ciphersuite(&c->ssl) : "";
}

int vt_dates_checked(vt_conn *c)
{
  return c->dates;
}
