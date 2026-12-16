/*
   VFILE: the core (vfile.h; the protocol: ../../../FILES.md).

   The X16 starts every exchange: it sends a frame, the modem answers it
   with one frame at once (never later, never unasked: the X16 reads the
   line only while it waits for that answer). A frame sent again (the same
   seq and type: its answer was lost or damaged) gets the same answer again,
   and nothing is done twice.

   Portable C99. Copyright (c) 2026 Marcin Spoczynski. MIT licence
   (LICENSE.vpic).
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include "vfile.h"
#include "vf_page.h"

/* client states */
enum { CL_FREE = 0, CL_HEAD, CL_WAIT, CL_OP };
/* the operation's states */
enum { OP_NONE = 0, OP_QUEUED, OP_SENT, OP_STREAM, OP_GONE };

/*------------------------------------------------------------ CRC-32, frames */
static uint32_t crctab[256];
static int crcready;

uint32_t vf_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
  if(!crcready)
  {
    for(uint32_t i = 0; i < 256; i++)
    {
      uint32_t c = i;
      for(int k = 0; k < 8; k++)
        c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      crctab[i] = c;
    }
    crcready = 1;
  }
  crc = ~crc;
  while(n--)
    crc = crctab[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

static void put32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
  return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

size_t vf_frame(uint8_t *out, uint8_t type, uint8_t seq, const uint8_t *p, size_t n)
{
  out[0] = VF_SOF;
  out[1] = type;
  out[2] = seq;
  out[3] = (uint8_t)n;
  out[4] = (uint8_t)(n >> 8);
  if(n > 0)
    memmove(out + 5, p, n);
  put32(out + 5 + n, vf_crc32(0, out + 1, 4 + n));
  return n + VF_OVERHEAD;
}

/*------------------------------------------------------------ names */
/* The card's names are Veranda's character set, ISO-8859-16 (geos
   DECISIONS V140: Veranda's Save boxes type Polish into names as these
   bytes). CMDR-DOS keeps a long name's bytes on the card as UCS-2 through
   its own ISO-8859-15 table, and gives the same bytes back; so the bytes
   are what Veranda shows, and this is the table that turns them into the
   letters a Veranda user typed. $80-$9F are not characters (refused); $A0
   (no-break space) is GEOS's name padding (refused too). */
static const uint16_t vf_l10[96] =
{
  0x00A0, 0x0104, 0x0105, 0x0141, 0x20AC, 0x201E, 0x0160, 0x00A7,
  0x0161, 0x00A9, 0x0218, 0x00AB, 0x0179, 0x00AD, 0x017A, 0x017B,
  0x00B0, 0x00B1, 0x010C, 0x0142, 0x017D, 0x201D, 0x00B6, 0x00B7,
  0x017E, 0x010D, 0x0219, 0x00BB, 0x0152, 0x0153, 0x0178, 0x017C,
  0x00C0, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0106, 0x00C6, 0x00C7,
  0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
  0x0110, 0x0143, 0x00D2, 0x00D3, 0x00D4, 0x0150, 0x00D6, 0x015A,
  0x0170, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x0118, 0x021A, 0x00DF,
  0x00E0, 0x00E1, 0x00E2, 0x0103, 0x00E4, 0x0107, 0x00E6, 0x00E7,
  0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
  0x0111, 0x0144, 0x00F2, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x015B,
  0x0171, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x0119, 0x021B, 0x00FF,
};

/* a Unicode code point in ISO-8859-16, or -1 */
static int toset(uint32_t u)
{
  if(u < 0x80)
    return (int)u;
  for(int i = 1; i < 96; i++)
    if(vf_l10[i] == u)
      return 0xA0 + i;
  return -1;
}

static uint32_t fromset(uint8_t c)
{
  return c >= 0xA0 ? vf_l10[c - 0xA0] : c;
}

/* the next code point of a UTF-8 string, or -1 (not UTF-8) */
static long utf8next(const char **ps)
{
  const uint8_t *s = (const uint8_t *)*ps;
  uint32_t u;
  int k;
  if(s[0] < 0x80)
  {
    *ps += 1;
    return s[0];
  }
  if((s[0] & 0xE0) == 0xC0)
  {
    u = s[0] & 0x1F;
    k = 1;
  }
  else
  if((s[0] & 0xF0) == 0xE0)
  {
    u = s[0] & 0x0F;
    k = 2;
  }
  else
  if((s[0] & 0xF8) == 0xF0)
  {
    u = s[0] & 0x07;
    k = 3;
  }
  else
    return -1;
  for(int i = 1; i <= k; i++)
  {
    if((s[i] & 0xC0) != 0x80)
      return -1;
    u = u << 6 | (s[i] & 0x3F);
  }
  if((k == 1 && u < 0x80) || (k == 2 && u < 0x800) || (k == 3 && u < 0x10000))
    return -1;          /* (overlong) */
  *ps += k + 1;
  return (long)u;
}

/* a name of n bytes (the card's) by Veranda's and CMDR-DOS's rules */
static int okname(const char *b, size_t n)
{
  if(n == 0)
    return VF_EBADPATH;
  if(n > VF_NAMEMAX)
    return VF_ETOOLONG;
  if((n == 1 && b[0] == '.') || (n == 2 && b[0] == '.' && b[1] == '.'))
    return VF_EBADPATH;
  if(b[0] == '$' || b[0] == '@' || b[0] == '#' || b[0] == ' ')
    return VF_EBADPATH;  /* (a listing, CMDR-DOS's replace, a buffer; FAT drops the spaces) */
  if(b[n - 1] == ' ' || b[n - 1] == '.')
    return VF_EBADPATH;  /* (FAT drops them: another name than asked) */
  for(size_t i = 0; i < n; i++)
  {
    uint8_t c = (uint8_t)b[i];
    if(c < 0x20 || (c >= 0x7F && c < 0xA0) || strchr("\"*,:<=>?\\|/", c) != NULL)
      return VF_EBADPATH;
  }
  return 0;
}

int vf_cardname(const char *utf8, char *out, size_t outn)
{
  size_t n = 0;
  const char *s = utf8;
  while(*s)
  {
    long u = utf8next(&s);
    int c = u < 0 ? -1 : toset((uint32_t)u);
    if(c <= 0)
      return VF_EBADPATH;
    if(n + 1 >= outn)
      return VF_ETOOLONG;
    out[n++] = (char)c;
  }
  out[n] = 0;
  return okname(out, n);
}

int vf_cardpath(const char *utf8, char *out, size_t outn, int root)
{
  char name[VF_NAMEMAX * 2 + 8];
  size_t n = 0;
  const char *s = utf8;
  if(*s != '/' || outn < 2)
    return VF_EBADPATH;
  out[0] = 0;
  while(*s)
  {
    while(*s == '/')
      s++;
    if(!*s)
      break;
    size_t k = 0;
    while(*s && *s != '/')
    {
      if(k + 1 >= sizeof name)
        return VF_ETOOLONG;
      name[k++] = *s++;
    }
    name[k] = 0;
    char card[VF_NAMEMAX * 2 + 8];
    int e = vf_cardname(name, card, sizeof card);
    if(e)
      return e;
    size_t cl = strlen(card);
    if(n + 1 + cl + 1 > outn || n + 1 + cl > VF_PATHMAX)
      return VF_ETOOLONG;
    out[n++] = '/';
    memcpy(out + n, card, cl);
    n += cl;
    out[n] = 0;
  }
  if(n == 0)
  {
    if(!root)
      return VF_EBADPATH;
    strcpy(out, "/");
  }
  return 0;
}

void vf_utf8(const char *card, char *out, size_t outn)
{
  size_t n = 0;
  for(const uint8_t *p = (const uint8_t *)card; *p; p++)
  {
    uint32_t u = fromset(*p);
    if(u < 0x80)
    {
      if(n + 2 > outn)
        break;
      out[n++] = (char)u;
    }
    else
    if(u < 0x800)
    {
      if(n + 3 > outn)
        break;
      out[n++] = (char)(0xC0 | u >> 6);
      out[n++] = (char)(0x80 | (u & 0x3F));
    }
    else
    {
      if(n + 4 > outn)
        break;
      out[n++] = (char)(0xE0 | u >> 12);
      out[n++] = (char)(0x80 | ((u >> 6) & 0x3F));
      out[n++] = (char)(0x80 | (u & 0x3F));
    }
  }
  if(outn > 0)
    out[n] = 0;
}

static int hexv(int c)
{
  if(c >= '0' && c <= '9')
    return c - '0';
  if(c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if(c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

void vf_urldecode(char *s)
{
  char *o = s;
  while(*s)
  {
    if(*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0)
    {
      int c = hexv(s[1]) * 16 + hexv(s[2]);
      s += 3;
      *o++ = c == 0 ? '?' : (char)c;      /* (a NUL would cut the name: refused later as '?') */
    }
    else
    if(*s == '+')
    {
      *o++ = ' ';
      s++;
    }
    else
      *o++ = *s++;
  }
  *o = 0;
}

int vf_query(const char *target, const char *key, char *out, size_t outn)
{
  const char *q = strchr(target, '?');
  size_t kl = strlen(key);
  if(q == NULL)
    return -1;
  q++;
  while(*q)
  {
    const char *e = strchr(q, '&');
    size_t l = e ? (size_t)(e - q) : strlen(q);
    if(l > kl && strncmp(q, key, kl) == 0 && q[kl] == '=')
    {
      size_t vl = l - kl - 1;
      if(vl >= outn)
        return -2;
      memcpy(out, q + kl + 1, vl);
      out[vl] = 0;
      vf_urldecode(out);
      return 0;
    }
    if(l == kl && strncmp(q, key, kl) == 0)
    {
      out[0] = 0;
      return 0;
    }
    if(!e)
      break;
    q = e + 1;
  }
  return -1;
}

/*------------------------------------------------------------ CMDR-DOS's long listing */
/* (Veranda FTP's local_line, apps/ftp/local.c, proven on the card)
       KB  "NAME"   PRG  2026-11-16 10:42:07 20 0000ABCD */
int vf_dosline(const char *text, unsigned blocks, vf_entry *e)
{
  const char *q = strchr(text, '"'), *n;
  memset(e, 0, sizeof *e);
  if(q == NULL)
    return 0;
  n = ++q;
  q = strchr(q, '"');
  if(q == NULL)
    return 0;
  size_t l = (size_t)(q - n);
  if(l == 0 || l >= sizeof e->name)
    return 0;
  memcpy(e->name, n, l);
  e->name[l] = 0;
  if(strcmp(e->name, ".") == 0 || strcmp(e->name, "..") == 0)
    return 0;
  q++;
  while(*q == ' ')
    q++;
  if(q[0] == 'D' && q[1] == 'I' && q[2] == 'R')
    e->dir = 1;
  if(*q)
    q += strlen(q) >= 3 ? 3 : strlen(q);
  while(*q == ' ' || *q == '<')
    q++;
  if(isdigit((unsigned char)q[0]) && strlen(q) >= 19 && q[4] == '-' && q[7] == '-' && q[13] == ':')
  {
    memcpy(e->date, q, 19);
    e->date[19] = 0;
    q += 19;
    while(*q == ' ')
      q++;
  }
  if(q[0] && q[1] && q[2] == ' ')
  {
    uint32_t v = 0;
    int i, ok = 0;
    q += 3;
    for(i = 0; i < 8 && q[i] > ' '; i++)
    {
      int h = hexv(q[i]);
      if(h < 0)
        break;
      v = v << 4 | (uint32_t)h;
      ok = 1;
    }
    if(ok)
    {
      e->size = v;
      e->exact = 1;
    }
  }
  if(!e->exact)
    e->size = (uint32_t)blocks << (text[0] == 'M' ? 20 : 10);
  if(e->dir)
  {
    e->size = 0;
    e->exact = 1;
  }
  return 1;
}

/*------------------------------------------------------------ texts */
static const char *const errtext[VF_E_COUNT] = {
  "ok", "not found", "already there", "a name the card cannot take", "in use by Veranda, not changed",
  "the card refused", "the data came damaged", "stopped", "the folder is not empty", "the card is full",
  "the name is too long", "busy", "not a folder", "a folder"
};

const char *vf_errtext(int st)
{
  return st >= 0 && st < VF_E_COUNT ? errtext[st] : "error";
}

int vf_httpstatus(int st)
{
  static const short code[VF_E_COUNT] = { 200, 404, 409, 400, 403, 500, 422, 500, 409, 507, 414, 503, 400, 400 };
  return st >= 0 && st < VF_E_COUNT ? code[st] : 500;
}

/*------------------------------------------------------------ helpers */
static void logf_(vf_state *s, const char *fmt, ...)
#if defined(__GNUC__)
  __attribute__((format(printf, 2, 3)))
#endif
  ;
#include <stdarg.h>
static void logf_(vf_state *s, const char *fmt, ...)
{
  char b[160];
  va_list ap;
  if(s->io.log == NULL)
    return;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  s->io.log(s->io.ctx, b);
}

static void event(vf_state *s, const char *fmt, const char *arg)
{
  snprintf(s->event, sizeof s->event, fmt, arg);
}

static int cwrite(vf_state *s, vf_client *c, const void *b, size_t n)
{
  if(c->h < 0)
    return -1;
  return s->io.cl_write(s->io.ctx, c->h, (const uint8_t *)b, n);
}

static int cputs(vf_state *s, vf_client *c, const char *t)
{
  return cwrite(s, c, t, strlen(t));
}

static void cclose(vf_state *s, vf_client *c)
{
  if(c->h >= 0)
    s->io.cl_close(s->io.ctx, c->h);
  c->h = -1;
  c->state = CL_FREE;
  c->headn = 0;
}

static const char *reason(int code)
{
  switch(code)
  {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 422: return "Unprocessable Entity";
    case 429: return "Too Many Requests";
    case 503: return "Service Unavailable";
    case 507: return "Insufficient Storage";
  }
  return "Internal Server Error";
}

static void head(vf_state *s, vf_client *c, int code, const char *type, long len, const char *extra)
{
  char b[512];
  int n = snprintf(b, sizeof b, "HTTP/1.1 %d %s\r\nServer: Veranda-VFILE/" VF_VERSION_S "\r\n"
                   "Content-Type: %s\r\nCache-Control: no-store\r\nConnection: close\r\n", code, reason(code), type);
  if(len >= 0)
    n += snprintf(b + n, sizeof b - n, "Content-Length: %ld\r\n", len);
  if(extra != NULL)
    n += snprintf(b + n, sizeof b - n, "%s", extra);
  snprintf(b + n, sizeof b - n, "\r\n");
  cputs(s, c, b);
}

/* a whole JSON answer, then the connection closed */
static void answer(vf_state *s, vf_client *c, int code, const char *json)
{
  head(s, c, code, "application/json", (long)strlen(json), NULL);
  cputs(s, c, json);
  cclose(s, c);
}

static void jstr(char *o, size_t on, const char *utf8)
{
  size_t n = 0;
  for(const uint8_t *p = (const uint8_t *)utf8; *p && n + 8 < on; p++)
  {
    if(*p == '"' || *p == '\\')
    {
      o[n++] = '\\';
      o[n++] = (char)*p;
    }
    else
    if(*p < 0x20)
      n += (size_t)snprintf(o + n, on - n, "\\u%04x", *p);
    else
      o[n++] = (char)*p;
  }
  o[n] = 0;
}

static void fail(vf_state *s, vf_client *c, int st, int dos, const char *msg)
{
  char b[400], m[200];
  jstr(m, sizeof m, msg ? msg : "");
  snprintf(b, sizeof b, "{\"ok\":false,\"status\":%d,\"error\":\"%s\",\"dos\":%d,\"message\":\"%s\"}",
           st, vf_errtext(st), dos, m);
  answer(s, c, vf_httpstatus(st), b);
}

/*------------------------------------------------------------ the session */
void vf_init(vf_state *s, const vf_io *io, uint32_t baud, const char *ip, unsigned port, uint32_t now)
{
  memset(s, 0, sizeof *s);
  s->io = *io;
  s->baud = baud;
  snprintf(s->ip, sizeof s->ip, "%s", ip ? ip : "0.0.0.0");
  s->port = port;
  s->started = s->lastframe = now;
  s->lastseq = -1;
  s->op = -1;
  s->maxpay = 256;
  s->lockms = VF_LOCK_MS;
  for(int i = 0; i < VF_CLIENTS; i++)
    s->cl[i].h = -1;
}

static void opend(vf_state *s)
{
  if(s->op >= 0 && s->cl[s->op].state == CL_OP)
    cclose(s, &s->cl[s->op]);
  s->op = -1;
  s->opstate = OP_NONE;
}

void vf_stop(vf_state *s)
{
  for(int i = 0; i < VF_CLIENTS; i++)
  {
    vf_client *c = &s->cl[i];
    if(c->h < 0)
      continue;
    if(c->state == CL_WAIT || (c->state == CL_OP && i == s->op && s->opstate < OP_STREAM))
      answer(s, c, 503, "{\"ok\":false,\"error\":\"the X16 stopped sharing\"}");
    else
      cclose(s, c);
  }
  s->op = -1;
  s->opstate = OP_NONE;
}

static void reply(vf_state *s, uint8_t type, uint8_t seq, const uint8_t *p, size_t n)
{
  s->txn = vf_frame(s->tx, type, seq, p, n);
  s->io.ser_write(s->io.ctx, s->tx, s->txn);
}

/* the operation's client, or NULL when it has gone */
static vf_client *opclient(vf_state *s)
{
  if(s->op < 0 || s->opstate == OP_GONE)
    return NULL;
  vf_client *c = &s->cl[s->op];
  return c->state == CL_OP && c->h >= 0 ? c : NULL;
}

static void opgone(vf_state *s)
{
  if(s->op >= 0)
    cclose(s, &s->cl[s->op]);
  s->opstate = OP_GONE;
}

/* the request as the X16's operation ('q'): its length, or 0 when it was
   answered here (a wrong path) */
static size_t opmake(vf_state *s, vf_client *c, uint8_t *q, char kind)
{
  char a[VF_HEADMAX + 1], path[VF_PATHMAX + 8], to[VF_NAMEMAX + 8];
  size_t n = 0;
  int e;
  if(vf_query(c->target, "path", a, sizeof a))
    a[0] = 0;
  e = vf_cardpath(a, path, sizeof path, kind == 'l');
  if(e)
  {
    fail(s, c, e, 0, a);
    return 0;
  }
  q[n++] = s->opid;
  q[n++] = (uint8_t)kind;
  if(kind == 'g')
  {
    uint32_t off = 0;
    if(vf_query(c->target, "offset", a, 16) == 0)
      off = (uint32_t)strtoul(a, NULL, 10);
    put32(q + n, off);
    n += 4;
  }
  else
  if(kind == 'p')
  {
    uint32_t crc = 0;
    uint8_t fl = 0;
    if(vf_query(c->target, "crc", a, 16) == 0 && a[0])
    {
      crc = (uint32_t)strtoul(a, NULL, 16);
      fl |= 2;
    }
    if(vf_query(c->target, "replace", a, 8) != 0 || strcmp(a, "0") != 0)
      fl |= 1;
    put32(q + n, (uint32_t)c->clen);
    put32(q + n + 4, crc);
    q[n + 8] = fl;
    n += 9;
    s->optotal = (uint32_t)c->clen;
    s->opdone = 0;
    s->opcrc = 0;
  }
  size_t pl = strlen(path);
  memcpy(q + n, path, pl + 1);
  n += pl + 1;
  if(kind == 'n')
  {
    if(vf_query(c->target, "to", a, sizeof a))
      a[0] = 0;
    e = vf_cardname(a, to, sizeof to);
    if(e)
    {
      fail(s, c, e, 0, a);
      return 0;
    }
    size_t tl = strlen(to);
    memcpy(q + n, to, tl + 1);
    n += tl + 1;
  }
  return n;
}

static char kindof(const char *route)
{
  if(strcmp(route, "/api/ls") == 0)
    return 'l';
  if(strcmp(route, "/api/get") == 0)
    return 'g';
  if(strcmp(route, "/api/put") == 0)
    return 'p';
  if(strcmp(route, "/api/mkdir") == 0)
    return 'm';
  if(strcmp(route, "/api/rm") == 0)
    return 'r';
  if(strcmp(route, "/api/mv") == 0)
    return 'n';
  if(strcmp(route, "/api/sum") == 0)
    return 's';
  return 0;
}

/* the next waiting request becomes the X16's operation */
static void opnext(vf_state *s)
{
  int best = -1;
  if(s->op >= 0 || s->session != 1)
    return;
  for(int i = 0; i < VF_CLIENTS; i++)
    if(s->cl[i].state == CL_WAIT && (best < 0 || (int32_t)(s->cl[i].t - s->cl[best].t) < 0))
      best = i;
  if(best < 0)
    return;
  s->op = best;
  s->cl[best].state = CL_OP;
  s->opstate = OP_QUEUED;
}

/* the listing: one record ([length, blocks lo, hi, text]) as JSON */
static void listrec(vf_state *s, vf_client *c, const uint8_t *r, size_t n)
{
  char text[160], name[VF_NAMEMAX * 3 + 64], js[VF_NAMEMAX * 6 + 64], out[VF_NAMEMAX * 6 + 160];
  unsigned blocks = r[0] | r[1] << 8;
  if(n > sizeof text - 1)
    n = sizeof text - 1;
  memcpy(text, r + 2, n);
  text[n] = 0;
  if(s->opdone++ == 0)
  {
    /* the header: the card's name in quotes */
    const char *a = strchr(text, '"'), *b = a ? strchr(a + 1, '"') : NULL;
    if(a && b && (size_t)(b - a - 1) < 40)
    {
      char v[48];
      memcpy(v, a + 1, (size_t)(b - a - 1));
      v[b - a - 1] = 0;
      vf_utf8(v, name, sizeof name);
      jstr(s->volume, sizeof s->volume, name);
    }
    return;
  }
  vf_entry e;
  if(!vf_dosline(text, blocks, &e))
  {
    if(strchr(text, '"') == NULL && strstr(text, "FREE") != NULL)
    {
      /* the footer: "123 MB FREE." */
      char *t = text;
      while(*t == ' ')
        t++;
      snprintf(name, sizeof name, "%u %s", blocks, t);
      jstr(s->freetext, sizeof s->freetext, name);
    }
    return;
  }
  if(strcmp(e.name, "~SHARE.TMP") == 0)
    return;     /* (an upload not finished) */
  vf_utf8(e.name, name, sizeof name);
  jstr(js, sizeof js, name);
  snprintf(out, sizeof out, "%s{\"name\":\"%s\",\"dir\":%s,\"size\":%lu,\"exact\":%s,\"date\":\"%s\"}",
           s->jfirst ? "" : ",", js, e.dir ? "true" : "false", (unsigned long)e.size, e.exact ? "true" : "false", e.date);
  s->jfirst = 0;
  if(cputs(s, c, out) < 0)
    opgone(s);
}

static void liststart(vf_state *s, vf_client *c)
{
  /* (the heap, not the stack: 6.3 KB of buffers here under frame()'s 3.7
     overflowed the ESP32 loop task's 8 KB at every listing's first frame) */
  const size_t na = VF_HEADMAX + 1, nj = VF_HEADMAX + 64, nb = VF_HEADMAX + 128;
  char *a = (char *)malloc(na + nj + nb);
  if(a == NULL)
  {
    opgone(s);
    return;
  }
  char *js = a + na, *b = js + nj;
  if(vf_query(c->target, "path", a, na))
    a[0] = 0;
  head(s, c, 200, "application/json; charset=utf-8", -1, NULL);
  jstr(js, nj, a);
  snprintf(b, nb, "{\"path\":\"%s\",\"entries\":[", js);
  int r = cputs(s, c, b);
  free(a);
  s->jfirst = 1;
  s->opstate = OP_STREAM;
  if(r < 0)
    opgone(s);
}

/* GET: the answer's head, once the X16 knows the file's size */
static void getstart(vf_state *s, vf_client *c, uint32_t size, uint32_t off)
{
  char a[VF_HEADMAX + 1], ex[1200], asc[256], pct[800];
  if(vf_query(c->target, "path", a, sizeof a))
    a[0] = 0;
  const char *base = strrchr(a, '/');
  base = base ? base + 1 : a;
  size_t k = 0, m = 0;
  for(const uint8_t *p = (const uint8_t *)base; *p && k + 2 < sizeof asc && m + 4 < sizeof pct; p++)
  {
    asc[k++] = (*p >= 0x20 && *p < 0x7F && *p != '"' && *p != '\\') ? (char)*p : '_';
    if(isalnum(*p) || strchr("-._~", *p))
      pct[m++] = (char)*p;
    else
      m += (size_t)snprintf(pct + m, sizeof pct - m, "%%%02X", *p);
  }
  asc[k] = 0;
  pct[m] = 0;
  snprintf(ex, sizeof ex, "Content-Disposition: attachment; filename=\"%s\"; filename*=UTF-8''%s\r\n"
           "X-Veranda-Size: %lu\r\n", asc, pct, (unsigned long)size);
  head(s, c, 200, "application/octet-stream", (long)(size > off ? size - off : 0), ex);
  s->opstate = OP_STREAM;
}

static void result(vf_state *s, const uint8_t *p, size_t n)
{
  vf_client *c = opclient(s);
  int st = n > 1 ? p[1] : VF_ECARD, dos = n > 2 ? p[2] : 0;
  char msg[128] = "";
  size_t at = 3;
  uint32_t size = 0, crc = 0;
  if((s->opkind == 'p' || s->opkind == 's') && n >= 11)
  {
    size = get32(p + 3);
    crc = get32(p + 7);
    at = 11;
  }
  if(n > at)
  {
    size_t l = n - at < sizeof msg - 1 ? n - at : sizeof msg - 1;
    char raw[128];
    memcpy(raw, p + at, l);
    raw[l] = 0;
    vf_utf8(raw, msg, sizeof msg);
  }
  logf_(s, "vfile: op %c status %d dos %d", s->opkind, st, dos);
  if(c == NULL)
  {
    opend(s);
    return;
  }
  if(s->opstate == OP_STREAM)
  {
    if(s->opkind == 'l')
    {
      char b[300];
      if(st == VF_OK)
        snprintf(b, sizeof b, "],\"volume\":\"%s\",\"free\":\"%s\",\"ok\":true}", s->volume, s->freetext);
      else
        snprintf(b, sizeof b, "],\"ok\":false,\"error\":\"%s\",\"dos\":%d}", vf_errtext(st), dos);
      cputs(s, c, b);
    }
    opend(s);   /* (a GET: Content-Length said how much; a short one is seen by the client) */
    return;
  }
  if(st != VF_OK)
    fail(s, c, st, dos, msg);
  else
  if(s->opkind == 'l')
  {
    liststart(s, c);
    char b[300];
    snprintf(b, sizeof b, "],\"volume\":\"%s\",\"free\":\"%s\",\"ok\":true}", s->volume, s->freetext);
    cputs(s, c, b);
  }
  else
  if(s->opkind == 'p' || s->opkind == 's')
  {
    char b[120];
    snprintf(b, sizeof b, "{\"ok\":true,\"size\":%lu,\"crc\":\"%08lx\"}", (unsigned long)size, (unsigned long)crc);
    answer(s, c, 200, b);
  }
  else
  if(s->opkind == 'g')
  {
    getstart(s, c, 0, 0);       /* (an empty file: no S came) */
  }
  else
    answer(s, c, 200, "{\"ok\":true}");
  opend(s);
}

/* one frame from the X16, its CRC good */
static void frame(vf_state *s, uint8_t type, uint8_t seq, const uint8_t *p, size_t n, uint32_t now)
{
  uint8_t out[VF_MAXPAY];
  vf_client *c;
  s->frames_in++;
  s->lastframe = now;
  if(s->session == 0 && type != 'H')
    return;
  if(s->session >= 2)
    return;
  if(s->lastseq == seq && s->lasttype == type && s->txn > 0)
  {
    s->frames_again++;
    s->io.ser_write(s->io.ctx, s->tx, s->txn);
    return;
  }
  s->lastseq = seq;
  s->lasttype = type;
  switch(type)
  {
    case 'H':
    {
      /* ver, maxpay (2), the PIN */
      unsigned mp = n >= 3 ? (unsigned)(p[1] | p[2] << 8) : 256;
      size_t pl = n > 3 ? n - 3 : 0;
      if(mp > VF_MAXPAY)
        mp = VF_MAXPAY;
      if(mp < VF_MINPAY)
        mp = VF_MINPAY;
      if(pl > sizeof s->pin - 1)
        pl = sizeof s->pin - 1;
      if(s->session == 1)
        vf_stop(s);     /* (the X16 began again) */
      memcpy(s->pin, p + 3, pl);
      s->pin[pl] = 0;
      s->maxpay = mp;
      s->session = 1;
      s->badpins = 0;
      out[0] = VF_PROTO;
      out[1] = (uint8_t)mp;
      out[2] = (uint8_t)(mp >> 8);
      out[3] = (uint8_t)s->port;
      out[4] = (uint8_t)(s->port >> 8);
      size_t il = strlen(s->ip);
      memcpy(out + 5, s->ip, il);
      logf_(s, "vfile: hello, payload %u", mp);
      reply(s, 'h', seq, out, 5 + il);
      return;
    }
    case 'P':
      if(s->op >= 0 && s->opstate != OP_QUEUED)
      {
        /* (the X16 has forgotten it: it is not done) */
        if((c = opclient(s)) != NULL && s->opstate < OP_STREAM)
          fail(s, c, VF_EABORTED, 0, "the X16 did not finish it");
        opend(s);
      }
      opnext(s);
      if(s->op >= 0 && s->opstate == OP_QUEUED)
      {
        c = &s->cl[s->op];
        const char *route = c->target;
        char r[32];
        size_t k = strcspn(route, "?");
        if(k >= sizeof r)
          k = sizeof r - 1;
        memcpy(r, route, k);
        r[k] = 0;
        s->opid = (uint8_t)(s->opid + 1 ? s->opid + 1 : 1);
        s->opkind = kindof(r);
        s->opdone = 0;
        s->volume[0] = s->freetext[0] = 0;
        size_t qn = opmake(s, c, out, s->opkind);
        if(qn == 0)
        {
          s->op = -1;
          s->opstate = OP_NONE;
          reply(s, 'n', seq, NULL, 0);
          return;
        }
        if(c->expect100)
          cputs(s, c, "HTTP/1.1 100 Continue\r\n\r\n");
        s->opstate = OP_SENT;
        logf_(s, "vfile: op %c to the X16", s->opkind);
        reply(s, 'q', seq, out, qn);
        return;
      }
      {
        size_t el = strlen(s->event);
        memcpy(out, s->event, el);
        s->event[0] = 0;
        reply(s, 'n', seq, out, el);
      }
      return;
    case 'S':           /* id, size, offset: a GET's head */
      if(n >= 5 && s->op >= 0 && p[0] == s->opid && (c = opclient(s)) != NULL && s->opkind == 'g')
      {
        getstart(s, c, get32(p + 1), n >= 9 ? get32(p + 5) : 0);
        reply(s, 'k', seq, p, 1);
      }
      else
        reply(s, 'x', seq, p, n ? 1 : 0);
      return;
    case 'D':           /* id, data */
      if(n >= 1 && s->op >= 0 && p[0] == s->opid && (c = opclient(s)) != NULL)
      {
        if(s->opkind == 'l')
        {
          if(s->opstate != OP_STREAM)
            liststart(s, c);
          size_t at = 1;
          while(at + 3 <= n && s->opstate != OP_GONE)
          {
            size_t rl = p[at];
            if(at + 3 + rl > n)
              break;
            listrec(s, c, p + at + 1, rl);
            at += 3 + rl;
          }
        }
        else
        if(s->opkind == 'g' && s->opstate == OP_STREAM)
        {
          if(n > 1 && cwrite(s, c, p + 1, n - 1) < 0)
            opgone(s);
          s->bytes_down += (uint32_t)(n - 1);
        }
        if(s->opstate != OP_GONE)
        {
          c->t = now;
          reply(s, 'k', seq, p, 1);
          return;
        }
      }
      reply(s, 'x', seq, p, n ? 1 : 0);
      return;
    case 'G':           /* id (, at most (2)): a PUT's next bytes */
      if(n >= 1 && s->op >= 0 && p[0] == s->opid && s->opkind == 'p' && (c = opclient(s)) != NULL)
      {
        out[0] = p[0];
        if(s->opdone >= s->optotal)
        {
          out[1] = 'E';
          put32(out + 2, s->opcrc);
          put32(out + 6, s->opdone);
          reply(s, 'd', seq, out, 10);
          return;
        }
        size_t room = s->maxpay - 2, k = 0;
        if(n >= 3)
        {
          /* (the X16 asks for less: after damaged frames) */
          size_t want = p[1] | p[2] << 8;
          if(want >= 16 && want < room)
            room = want;
        }
        if(room > s->optotal - s->opdone)
          room = s->optotal - s->opdone;
        if(c->bodyat < c->headn)
        {
          k = c->headn - c->bodyat;
          if(k > room)
            k = room;
          memcpy(out + 2, c->head + c->bodyat, k);
          c->bodyat += k;
        }
        if(k < room)
        {
          int r = s->io.cl_read(s->io.ctx, c->h, out + 2 + k, room - k);
          if(r < 0 && k == 0)
          {
            opgone(s);
            reply(s, 'x', seq, p, 1);
            return;
          }
          if(r > 0)
            k += (size_t)r;
        }
        if(k == 0)
        {
          out[1] = 'W';
          reply(s, 'd', seq, out, 2);
          return;
        }
        out[1] = 'D';
        s->opcrc = vf_crc32(s->opcrc, out + 2, k);
        s->opdone += (uint32_t)k;
        s->bytes_up += (uint32_t)k;
        c->t = now;
        reply(s, 'd', seq, out, 2 + k);
        return;
      }
      reply(s, 'x', seq, p, n ? 1 : 0);
      return;
    case 'W':           /* id: still working */
      if(n >= 1 && s->op >= 0 && p[0] == s->opid && opclient(s) != NULL)
        reply(s, 'k', seq, p, 1);
      else
        reply(s, 'x', seq, p, n ? 1 : 0);
      return;
    case 'R':           /* id, status, dos, ...: the operation's end */
      if(n >= 2 && s->op >= 0 && p[0] == s->opid)
        result(s, p, n);
      reply(s, 'k', seq, p, n ? 1 : 0);
      opnext(s);
      return;
    case 'B':
      logf_(s, "vfile: goodbye");
      reply(s, 'b', seq, NULL, 0);
      vf_stop(s);
      s->session = 2;
      return;
  }
}

void vf_serial(vf_state *s, const uint8_t *b, size_t n, uint32_t now)
{
  if(s->rxn > 0 && now - s->rxt > 200)
  {
    s->rxn = 0;         /* (a frame cut short: the X16 sends it again) */
    s->frames_bad++;
  }
  for(size_t i = 0; i < n; i++)
  {
    uint8_t c = b[i];
    if(s->rxn == 0)
    {
      if(c != VF_SOF)
        continue;
      s->rxt = now;
    }
    s->rx[s->rxn++] = c;
    if(s->rxn == 5)
    {
      size_t l = s->rx[3] | s->rx[4] << 8;
      if(l > VF_MAXPAY)
      {
        s->rxn = 0;
        s->frames_bad++;
        continue;
      }
      s->rxwant = 5 + l + 4;
    }
    if(s->rxn >= 5 && s->rxn == s->rxwant)
    {
      size_t l = s->rxwant - VF_OVERHEAD;
      s->rxn = 0;
      if(vf_crc32(0, s->rx + 1, 4 + l) != get32(s->rx + 5 + l))
      {
        s->frames_bad++;
        continue;
      }
      frame(s, s->rx[1], s->rx[2], s->rx + 5, l, now);
    }
  }
}

/*------------------------------------------------------------ the web side */
static int pinok(vf_state *s, vf_client *c, uint32_t now)
{
  char q[16];
  const char *given = c->xpin;
  if(!given[0] && vf_query(c->target, "pin", q, sizeof q) == 0)
    given = q;
  if(s->lockuntil && (int32_t)(now - s->lockuntil) < 0)
    return -1;
  if(s->pin[0] && strcmp(given, s->pin) == 0)
  {
    s->badpins = 0;
    return 1;
  }
  if(given[0])
  {
    char who[48] = "a PC";
    if(s->io.cl_peer)
      s->io.cl_peer(s->io.ctx, c->h, who, sizeof who);
    if(++s->badpins >= VF_BADPINS)
    {
      s->badpins = 0;
      s->lockuntil = now + s->lockms;
      if(s->lockuntil == 0)
        s->lockuntil = 1;
      s->lockms = s->lockms * 2 > 300000 ? 300000 : s->lockms * 2;
      event(s, "Wrong PIN from %s: locked a while", who);
    }
    else
      event(s, "Wrong PIN from %s", who);
  }
  return 0;
}

/* a peer the card answers: the local network's addresses only (RFC 1918,
   link-local, loopback; IPv6 link-local and unique local), not one that a
   router's port forwarding brings in from the internet */
int vf_local(const char *ip)
{
  unsigned v[4] = { 0, 0, 0, 0 };
  int k = 0, digits = 0;
  const char *p = ip;
  for(;; p++)
  {
    if(*p >= '0' && *p <= '9' && digits < 3)
    {
      v[k] = v[k] * 10 + (unsigned)(*p - '0');
      digits++;
    }
    else
    if(*p == '.' && digits && k < 3)
    {
      k++;
      digits = 0;
    }
    else
      break;
  }
  if(*p == 0 && k == 3 && digits && v[0] < 256 && v[1] < 256 && v[2] < 256 && v[3] < 256)
  {
    unsigned a = v[0], b = v[1];
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254);
  }
  if(strncasecmp(ip, "::ffff:", 7) == 0)
    return vf_local(ip + 7);
  if(strcmp(ip, "::1") == 0)
    return 1;
  if(strncasecmp(ip, "fe8", 3) == 0 || strncasecmp(ip, "fe9", 3) == 0 || strncasecmp(ip, "fea", 3) == 0
     || strncasecmp(ip, "feb", 3) == 0 || strncasecmp(ip, "fc", 2) == 0 || strncasecmp(ip, "fd", 2) == 0)
    return 1;
  return 0;
}

/* the request's head is in: answer it here, or wait for the X16 */
static void request(vf_state *s, vf_client *c, uint32_t now)
{
  char route[64];
  size_t k = strcspn(c->target, "?");
  if(k >= sizeof route)
  {
    answer(s, c, 404, "{\"ok\":false,\"error\":\"no such page\"}");
    return;
  }
  memcpy(route, c->target, k);
  route[k] = 0;
  if(strcmp(route, "/") == 0 || strcmp(route, "/index.html") == 0)
  {
    head(s, c, 200, "text/html; charset=utf-8", (long)(sizeof vf_page - 1), NULL);
    if(strcmp(c->method, "HEAD") != 0)
      cwrite(s, c, vf_page, sizeof vf_page - 1);
    cclose(s, c);
    return;
  }
  if(strncmp(route, "/api/", 5) != 0)
  {
    answer(s, c, 404, "{\"ok\":false,\"error\":\"no such page\"}");
    return;
  }
  int ok = pinok(s, c, now);
  if(ok < 0)
  {
    answer(s, c, 429, "{\"ok\":false,\"error\":\"too many wrong PINs: wait a while\"}");
    return;
  }
  if(!ok)
  {
    answer(s, c, 401, "{\"ok\":false,\"error\":\"the PIN shown on the X16 is needed\"}");
    return;
  }
  if(strcmp(route, "/api/info") == 0)
  {
    char b[200];
    snprintf(b, sizeof b, "{\"ok\":true,\"firmware\":\"VFILE " VF_VERSION_S "\",\"proto\":%d,\"baud\":%lu,\"maxpay\":%u}",
             VF_PROTO, (unsigned long)s->baud, s->maxpay);
    answer(s, c, 200, b);
    return;
  }
  char kind = kindof(route);
  if(kind == 0)
  {
    answer(s, c, 404, "{\"ok\":false,\"error\":\"no such call\"}");
    return;
  }
  int get = strcmp(c->method, "GET") == 0, post = strcmp(c->method, "POST") == 0;
  if(((kind == 'l' || kind == 'g' || kind == 's') && !get) || (kind == 'p' && !post && strcmp(c->method, "PUT") != 0)
     || ((kind == 'm' || kind == 'r' || kind == 'n') && !post))
  {
    answer(s, c, 405, "{\"ok\":false,\"error\":\"not with this method\"}");
    return;
  }
  if(kind == 'p' && (c->clen < 0 || c->chunked))
  {
    answer(s, c, 411, "{\"ok\":false,\"error\":\"the length is needed (Content-Length)\"}");
    return;
  }
  if(kind == 'p' && c->clen > 0xFFFFFFFFL)
  {
    answer(s, c, 413, "{\"ok\":false,\"error\":\"too large\"}");
    return;
  }
  c->state = CL_WAIT;
  c->t = now;
  opnext(s);
}

/* the head parsed: 0 ok, -1 a bad request */
static int parsehead(vf_client *c)
{
  char *p = c->head, *e = strstr(p, "\r\n");
  if(e == NULL)
    return -1;
  *e = 0;
  char *sp1 = strchr(p, ' '), *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
  if(sp1 == NULL || sp2 == NULL || (size_t)(sp1 - p) >= sizeof c->method)
    return -1;
  memcpy(c->method, p, (size_t)(sp1 - p));
  c->method[sp1 - p] = 0;
  *sp2 = 0;
  snprintf(c->target, sizeof c->target, "%s", sp1 + 1);
  c->clen = -1;
  c->expect100 = c->chunked = 0;
  c->xpin[0] = 0;
  p = e + 2;
  while((e = strstr(p, "\r\n")) != NULL && e != p)
  {
    *e = 0;
    char *colon = strchr(p, ':');
    if(colon)
    {
      *colon = 0;
      char *v = colon + 1;
      while(*v == ' ' || *v == '\t')
        v++;
      for(char *t = p; *t; t++)
        *t = (char)tolower((unsigned char)*t);
      if(strcmp(p, "content-length") == 0)
        c->clen = strtol(v, NULL, 10);
      else
      if(strcmp(p, "x-pin") == 0)
        snprintf(c->xpin, sizeof c->xpin, "%s", v);
      else
      if(strcmp(p, "expect") == 0)
        c->expect100 = strncasecmp(v, "100-continue", 12) == 0;
      else
      if(strcmp(p, "transfer-encoding") == 0)
        c->chunked = strstr(v, "chunked") != NULL;
    }
    p = e + 2;
  }
  return 0;
}

int vf_poll(vf_state *s, uint32_t now)
{
  if(s->session >= 2)
  {
    vf_stop(s);
    return 1;
  }
  if((s->session == 0 && now - s->started > VF_HELLO_MS) || (s->session == 1 && now - s->lastframe > VF_IDLE_MS))
  {
    logf_(s, "vfile: the X16 is silent: over");
    vf_stop(s);
    s->session = 3;
    return 1;
  }
  if(s->session == 0)
    return 0;
  /* new connections */
  for(int i = 0; i < VF_CLIENTS; i++)
  {
    if(s->cl[i].h >= 0)
      continue;
    int h = s->io.cl_accept(s->io.ctx);
    if(h < 0)
      break;
    vf_client *c = &s->cl[i];
    memset(c, 0, sizeof *c);
    c->h = h;
    c->state = CL_HEAD;
    c->t = now;
    if(s->io.cl_peer)
    {
      char who[48] = "";
      s->io.cl_peer(s->io.ctx, h, who, sizeof who);
      if(!vf_local(who))
      {
        event(s, "Refused %s: not on this network", who);
        answer(s, c, 403, "{\"ok\":false,\"error\":\"only a computer on the X16's own network\"}");
      }
    }
  }
  /* heads */
  for(int i = 0; i < VF_CLIENTS; i++)
  {
    vf_client *c = &s->cl[i];
    if(c->h < 0)
      continue;
    if(c->state == CL_HEAD)
    {
      if(c->headn < VF_HEADMAX)
      {
        int r = s->io.cl_read(s->io.ctx, c->h, (uint8_t *)c->head + c->headn, VF_HEADMAX - c->headn);
        if(r < 0)
        {
          cclose(s, c);
          continue;
        }
        c->headn += (size_t)r;
        c->head[c->headn] = 0;
      }
      char *e = strstr(c->head, "\r\n\r\n");
      if(e == NULL)
      {
        if(c->headn >= VF_HEADMAX)
          answer(s, c, 414, "{\"ok\":false,\"error\":\"the request is too long\"}");
        else
        if(now - c->t > VF_HEAD_MS)
          cclose(s, c);
        continue;
      }
      c->bodyat = (size_t)(e + 4 - c->head);
      e[2] = 0;
      /* (the body's first bytes stay where they are: head[bodyat..headn)) */
      if(parsehead(c) < 0)
      {
        answer(s, c, 400, "{\"ok\":false,\"error\":\"not HTTP\"}");
        continue;
      }
      request(s, c, now);
    }
    else
    if(c->state == CL_WAIT && now - c->t > VF_WAIT_MS)
      answer(s, c, 503, "{\"ok\":false,\"error\":\"the X16 is busy\"}");
  }
  opnext(s);
  return 0;
}
