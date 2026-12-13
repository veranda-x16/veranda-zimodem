/*
   VFILE on a PC (host/vfile.c): the firmware's core (zimodem/src/vfile)
   with sockets in place of the ESP32's Wi-Fi and serial port.

     vfile unit                     the pieces, checked (test_vfile.py runs it)
     vfile card [options]           a stand-in for the Wi-Fi card: a Zimodem
                                    of a few commands (AT, ATE, ATB, ATH,
                                    ATI, AT+VFILE) on the serial line, and in
                                    AT+VFILE's mode the core with a real web
                                    server. The X16's serial line is a TCP
                                    socket: the emulator's -uart 9FE0
                                    tcp:127.0.0.1:<port> connects to it.
       --serial <port>              the serial line's port (0: any)
       --http <port>                the web server's port (0: any)
       --portfile <file>            "<serial> <http>" written there once listening
       --log <file>                 the commands and the core's lines
       --maxbaud <rate>             AT+VFILE? says it (default 921600)
       --failabove <rate>           a link that does not work above this rate:
                                    in the mode, the X16's bytes are dropped
       --nowifi                     AT+VFILE= answers ERROR (no network)
       --nofirmware                 AT+VFILE... answers ERROR (stock Zimodem)
       --late <n>                   every n-th answer to the X16 70 ms late
       --noise <n>                  every n-th frame byte from the X16 is
                                    damaged (the CRC and the resending)
       --once                       exit when the first session is over (and 3 s
                                    without a byte from the X16 have passed)

   Copyright (c) 2026 Marcin Spoczynski. MIT licence (LICENSE.vpic).
*/
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <signal.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include "../zimodem/src/vfile/vfile.h"

static int bad;

static void check(const char *what, int ok)
{
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if(!ok)
    bad++;
}

static uint32_t now_ms(void)
{
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}

/*------------------------------------------------------------ unit */
static uint8_t sent[8192];
static size_t sentn;
static void u_ser(void *ctx, const uint8_t *b, size_t n)
{
  (void)ctx;
  if(sentn + n <= sizeof sent)
  {
    memcpy(sent + sentn, b, n);
    sentn += n;
  }
}
static int u_accept(void *ctx) { (void)ctx; return -1; }
static int u_read(void *ctx, int h, uint8_t *b, size_t n) { (void)ctx; (void)h; (void)b; (void)n; return 0; }
static int u_write(void *ctx, int h, const uint8_t *b, size_t n) { (void)ctx; (void)h; (void)b; (void)n; return 0; }
static void u_close(void *ctx, int h) { (void)ctx; (void)h; }

static int unit(void)
{
  char out[256];
  uint8_t f[64];
  check("crc32 of 123456789 is cbf43926", vf_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u);
  check("crc32 in two parts", vf_crc32(vf_crc32(0, (const uint8_t *)"1234", 4), (const uint8_t *)"56789", 5) == 0xCBF43926u);
  size_t n = vf_frame(f, 'P', 7, NULL, 0);
  check("an empty frame is 9 bytes", n == 9 && f[0] == 'V' && f[1] == 'P' && f[2] == 7 && f[3] == 0 && f[4] == 0);
  check("its CRC covers type .. payload", (f[5] | f[6] << 8 | (uint32_t)f[7] << 16 | (uint32_t)f[8] << 24) == vf_crc32(0, f + 1, 4));
  /* names */
  check("192.168.1.20, 10.0.0.5, 172.20.1.1, 127.0.0.1, fe80::1 are local", vf_local("192.168.1.20") && vf_local("10.0.0.5")
        && vf_local("172.20.1.1") && vf_local("127.0.0.1") && vf_local("fe80::1") && vf_local("::ffff:192.168.0.2"));
  check("8.8.8.8, 172.32.0.1, 2001:db8::1, \"\" are not", !vf_local("8.8.8.8") && !vf_local("172.32.0.1")
        && !vf_local("2001:db8::1") && !vf_local("") && !vf_local("192.168.1"));
  check("a plain path", vf_cardpath("/DOCUMENTS/Letter.txt", out, sizeof out, 0) == 0 && strcmp(out, "/DOCUMENTS/Letter.txt") == 0);
  check("slashes collapsed", vf_cardpath("//A///b/", out, sizeof out, 0) == 0 && strcmp(out, "/A/b") == 0);
  check("the root for a listing", vf_cardpath("/", out, sizeof out, 1) == 0 && strcmp(out, "/") == 0);
  check("the root refused for a file", vf_cardpath("/", out, sizeof out, 0) == VF_EBADPATH);
  check("relative refused", vf_cardpath("A/B", out, sizeof out, 0) == VF_EBADPATH);
  check(".. refused", vf_cardpath("/A/../B", out, sizeof out, 0) == VF_EBADPATH);
  check(". refused", vf_cardpath("/A/./B", out, sizeof out, 0) == VF_EBADPATH);
  check("':' refused", vf_cardpath("/A:B", out, sizeof out, 0) == VF_EBADPATH);
  check("',' refused", vf_cardpath("/A,P", out, sizeof out, 0) == VF_EBADPATH);
  check("'*' refused", vf_cardpath("/A*", out, sizeof out, 0) == VF_EBADPATH);
  check("'=' refused", vf_cardpath("/A=B", out, sizeof out, 0) == VF_EBADPATH);
  check("a leading '$' refused", vf_cardpath("/$X", out, sizeof out, 0) == VF_EBADPATH);
  check("a leading '@' refused", vf_cardpath("/@X", out, sizeof out, 0) == VF_EBADPATH);
  check("a trailing space refused", vf_cardpath("/A ", out, sizeof out, 0) == VF_EBADPATH);
  check("a trailing dot refused", vf_cardpath("/A.", out, sizeof out, 0) == VF_EBADPATH);
  check("a control character refused", vf_cardpath("/A\tB", out, sizeof out, 0) == VF_EBADPATH);
  check("spaces inside kept", vf_cardpath("/Music and Video/My song.zsm", out, sizeof out, 0) == 0 && strcmp(out, "/Music and Video/My song.zsm") == 0);
  check("a name of 63 bytes", vf_cardpath("/123456789012345678901234567890123456789012345678901234567890123", out, sizeof out, 0) == 0);
  check("a name of 64 bytes refused", vf_cardpath("/1234567890123456789012345678901234567890123456789012345678901234", out, sizeof out, 0) == VF_ETOOLONG);
  check("e-acute as ISO-8859-16 E9", vf_cardpath("/caf\xc3\xa9", out, sizeof out, 0) == 0 && strcmp(out, "/caf\xe9") == 0);
  check("the euro as ISO-8859-16 A4", vf_cardpath("/\xe2\x82\xac", out, sizeof out, 0) == 0 && (uint8_t)out[1] == 0xA4);
  check("Latin-1's currency sign refused (not in ISO-8859-16)", vf_cardpath("/\xc2\xa4", out, sizeof out, 0) == VF_EBADPATH);
  check("Polish: l-stroke o-acute d z-acute as B3 F3 64 AE", vf_cardpath("/\xc5\x82\xc3\xb3" "d\xc5\xba", out, sizeof out, 0) == 0
        && strcmp(out, "/\xb3\xf3" "d\xae") == 0);
  check("Polish capitals: Z-dot L-stroke A-ogonek S-acute as AF A3 A1 D7", vf_cardpath("/\xc5\xbb\xc5\x81\xc4\x84\xc5\x9a", out, sizeof out, 0) == 0
        && strcmp(out, "/\xaf\xa3\xa1\xd7") == 0);
  check("a letter outside ISO-8859-16 refused (r-caron)", vf_cardpath("/\xc5\x99", out, sizeof out, 0) == VF_EBADPATH);
  check("a no-break space refused (GEOS's padding)", vf_cardpath("/a\xc2\xa0" "b", out, sizeof out, 0) == VF_EBADPATH);
  check("bad UTF-8 refused", vf_cardpath("/\xc3", out, sizeof out, 0) == VF_EBADPATH);
  check("an overlong UTF-8 '/' refused", vf_cardpath("/a\xc0\xaf" "b", out, sizeof out, 0) == VF_EBADPATH);
  check("a C1 control refused", vf_cardpath("/\xc2\x85", out, sizeof out, 0) == VF_EBADPATH);
  vf_utf8("caf\xe9 \xa4", out, sizeof out);
  check("back to UTF-8", strcmp(out, "caf\xc3\xa9 \xe2\x82\xac") == 0);
  vf_utf8("Za\xbf\xf3\xb3\xe5", out, sizeof out);
  check("Veranda's bytes for Zazolc (Polish letters) back to UTF-8", strcmp(out, "Za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87") == 0);
  {
    char a[300];
    int k = sprintf(a, "/");
    for(int i = 0; i < 4; i++)
      k += sprintf(a + k, "%s123456789012345678901234567890123456789012345678901234", i ? "/" : "");
    check("a path past 200 bytes refused", vf_cardpath(a, out, sizeof out, 0) == VF_ETOOLONG);
  }
  /* queries */
  check("a query value decoded", vf_query("/api/ls?pin=1&path=%2FA%20B+c", "path", out, sizeof out) == 0 && strcmp(out, "/A B c") == 0);
  check("a missing key", vf_query("/api/ls?pin=1", "path", out, sizeof out) != 0);
  check("a key's prefix is not the key", vf_query("/api/ls?paths=x", "path", out, sizeof out) != 0);
  check("%00 cannot cut a name", vf_query("/x?path=%2Fa%00b", "path", out, sizeof out) == 0 && strcmp(out, "/a?b") == 0
        && vf_cardpath(out, out, sizeof out, 0) == VF_EBADPATH);
  /* the listing */
  vf_entry e;
  check("a file's line", vf_dosline("KB  \"LETTER.TXT\"   PRG  2026-11-16 10:42:07 20 0000ABCD", 43, &e) == 1 && !e.dir
        && e.exact && e.size == 0xABCD && strcmp(e.name, "LETTER.TXT") == 0 && strcmp(e.date, "2026-11-16 10:42:07") == 0);
  check("a folder's line", vf_dosline("KB  \"DOCUMENTS\"   DIR  2026-11-16 10:42:07 10 00000000", 0, &e) == 1 && e.dir && e.size == 0);
  check("a line without a date: the KB count", vf_dosline("KB  \"OLD.PRG\"   PRG", 12, &e) == 1 && !e.exact && e.size == 12 * 1024);
  check("MB", vf_dosline("MB  \"BIG.BIN\"   PRG", 3, &e) == 1 && e.size == 3u << 20);
  check("a long name with spaces", vf_dosline("KB  \"Veranda File Share.cvt\"   PRG  2026-12-13 09:00:00 20 00002000", 8, &e) == 1
        && strcmp(e.name, "Veranda File Share.cvt") == 0 && e.size == 0x2000);
  check(". is not an entry", vf_dosline("KB  \".\"   DIR", 0, &e) == 0);
  check("the footer is not an entry", vf_dosline("MB FREE.", 1234, &e) == 0);
  /* the session: hello, a frame sent again, a damaged frame */
  {
    static vf_state st;
    vf_io io = { NULL, u_ser, u_accept, u_read, u_write, u_close, NULL, NULL };
    uint8_t fr[64], hello[16] = { 1, 0x00, 0x04, '1', '2', '3', '4', '5', '6' };
    vf_init(&st, &io, 460800, "192.168.1.23", 80, 0);
    sentn = 0;
    n = vf_frame(fr, 'P', 1, NULL, 0);
    vf_serial(&st, fr, n, 1);
    check("nothing before the hello", sentn == 0);
    n = vf_frame(fr, 'H', 2, hello, 9);
    vf_serial(&st, fr, n, 2);
    check("the hello answered", sentn >= 9 && sent[1] == 'h' && sent[2] == 2 && sent[5] == 1 && (sent[6] | sent[7] << 8) == 1024
          && memcmp(sent + 10, "192.168.1.23", 12) == 0 && strcmp(st.pin, "123456") == 0);
    size_t first = sentn;
    vf_serial(&st, fr, n, 3);
    check("the same frame again: the same answer", sentn == 2 * first && memcmp(sent, sent + first, first) == 0 && st.frames_again == 1);
    sentn = 0;
    n = vf_frame(fr, 'P', 3, NULL, 0);
    fr[2] ^= 1;
    vf_serial(&st, fr, n, 4);
    check("a damaged frame: no answer", sentn == 0 && st.frames_bad == 1);
    fr[2] ^= 1;
    vf_serial(&st, (const uint8_t *)"\x00\xffjunk", 6, 5);
    vf_serial(&st, fr, 4, 5);
    vf_serial(&st, fr + 4, n - 4, 6);
    check("junk, then a frame in two parts: 'n'", sentn == 9 && sent[1] == 'n' && sent[2] == 3);
    sentn = 0;
    vf_serial(&st, fr, 3, 10);
    n = vf_frame(fr, 'P', 4, NULL, 0);
    vf_serial(&st, fr, n, 500);
    check("a frame cut short is dropped after 200 ms", sentn == 9 && sent[2] == 4);
    uint8_t big[5] = { 'V', 'P', 5, 0xFF, 0x7F };
    sentn = 0;
    vf_serial(&st, big, 5, 600);
    vf_serial(&st, fr, n, 600);
    check("a length past the most: resynchronised", st.frames_bad >= 2);
    check("silent 10 s: over", vf_poll(&st, 600 + VF_IDLE_MS + 1) == 1);
  }
  printf("unit: %s\n", bad ? "FAILED" : "ok");
  return bad ? 1 : 0;
}

/*------------------------------------------------------------ the card's stand-in */
static FILE *logf;
static int ser = -1, httpl = -1;
static int cls[VF_CLIENTS * 2];
static long noise, noisecount, late, latecount;
static uint32_t failabove;

static void lg(const char *fmt, ...)
{
  va_list ap;
  if(!logf)
    return;
  va_start(ap, fmt);
  fprintf(logf, "%10.3f ", now_ms() / 1000.0);
  vfprintf(logf, fmt, ap);
  fputc('\n', logf);
  fflush(logf);
  va_end(ap);
}

static void writeall(int fd, const uint8_t *b, size_t n)
{
  while(n > 0)
  {
    ssize_t w = write(fd, b, n);
    if(w < 0)
    {
      if(errno == EAGAIN || errno == EINTR)
      {
        struct pollfd p = { fd, POLLOUT, 0 };
        poll(&p, 1, 1000);
        continue;
      }
      return;
    }
    b += w;
    n -= (size_t)w;
  }
}

static void h_ser(void *ctx, const uint8_t *b, size_t n)
{
  (void)ctx;
  if(late && ++latecount % late == 0)
    usleep(70000);      /* (--late: this answer 70 ms late, as a busy ESP32's) */
  if(ser >= 0)
    writeall(ser, b, n);
}

static int h_accept(void *ctx)
{
  (void)ctx;
  int fd = accept(httpl, NULL, NULL);
  if(fd < 0)
    return -1;
  fcntl(fd, F_SETFL, O_NONBLOCK);
  for(int i = 0; i < (int)(sizeof cls / sizeof cls[0]); i++)
    if(cls[i] < 0)
    {
      cls[i] = fd;
      return i;
    }
  close(fd);
  return -1;
}

static int h_read(void *ctx, int h, uint8_t *b, size_t n)
{
  (void)ctx;
  ssize_t r = read(cls[h], b, n);
  if(r > 0)
    return (int)r;
  if(r == 0)
    return -1;
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
}

static int h_write(void *ctx, int h, const uint8_t *b, size_t n)
{
  (void)ctx;
  while(n > 0)
  {
    ssize_t w = send(cls[h], b, n, MSG_NOSIGNAL);
    if(w < 0)
    {
      if(errno == EAGAIN || errno == EINTR)
      {
        struct pollfd p = { cls[h], POLLOUT, 0 };
        if(poll(&p, 1, 15000) <= 0)
          return -1;
        continue;
      }
      return -1;
    }
    b += w;
    n -= (size_t)w;
  }
  return 0;
}

static void h_close(void *ctx, int h)
{
  (void)ctx;
  if(cls[h] >= 0)
  {
    shutdown(cls[h], SHUT_WR);
    close(cls[h]);
  }
  cls[h] = -1;
}

static void h_peer(void *ctx, int h, char *buf, size_t n)
{
  (void)ctx;
  struct sockaddr_in a;
  socklen_t l = sizeof a;
  if(getpeername(cls[h], (struct sockaddr *)&a, &l) == 0)
    snprintf(buf, n, "%s", inet_ntoa(a.sin_addr));
}

static void h_log(void *ctx, const char *s)
{
  (void)ctx;
  lg("%s", s);
}

static int listen_on(int port)
{
  int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  struct sockaddr_in a;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons((uint16_t)port);
  if(bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 8) < 0)
  {
    perror("vfile: listen");
    exit(2);
  }
  return fd;
}

static int portof(int fd)
{
  struct sockaddr_in a;
  socklen_t l = sizeof a;
  getsockname(fd, (struct sockaddr *)&a, &l);
  return ntohs(a.sin_port);
}

static void say(const char *t)
{
  lg("-> %s", t);
  writeall(ser, (const uint8_t *)t, strlen(t));
  writeall(ser, (const uint8_t *)"\r\n", 2);
}

static int card(int argc, char **argv)
{
  int sport = 0, hport = 0, once = 0, nowifi = 0, nofw = 0;
  const char *portfile = NULL;
  uint32_t maxbaud = 921600, baud = 115200;
  for(int i = 2; i < argc; i++)
  {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "0";
    if(!strcmp(a, "--serial")) { sport = atoi(v); i++; }
    else if(!strcmp(a, "--http")) { hport = atoi(v); i++; }
    else if(!strcmp(a, "--portfile")) { portfile = v; i++; }
    else if(!strcmp(a, "--log")) { logf = fopen(v, "w"); i++; }
    else if(!strcmp(a, "--maxbaud")) { maxbaud = (uint32_t)atol(v); i++; }
    else if(!strcmp(a, "--failabove")) { failabove = (uint32_t)atol(v); i++; }
    else if(!strcmp(a, "--noise")) { noise = atol(v); i++; }
    else if(!strcmp(a, "--late")) { late = atol(v); i++; }
    else if(!strcmp(a, "--nowifi")) nowifi = 1;
    else if(!strcmp(a, "--nofirmware")) nofw = 1;
    else if(!strcmp(a, "--once")) once = 1;
    else { fprintf(stderr, "vfile card: %s?\n", a); return 2; }
  }
  signal(SIGPIPE, SIG_IGN);
  for(size_t i = 0; i < sizeof cls / sizeof cls[0]; i++)
    cls[i] = -1;
  int sl = listen_on(sport);
  httpl = listen_on(hport);
  fcntl(httpl, F_SETFL, O_NONBLOCK);
  if(portfile)
  {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", portfile);
    FILE *f = fopen(tmp, "w");
    fprintf(f, "%d %d\n", portof(sl), portof(httpl));
    fclose(f);
    rename(tmp, portfile);
  }
  lg("listening: serial %d, http %d", portof(sl), portof(httpl));
  ser = accept(sl, NULL, NULL);
  if(ser < 0)
    return 2;
  int one = 1;
  setsockopt(ser, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
  lg("the X16 is connected");
  static vf_state st;
  vf_io io = { NULL, h_ser, h_accept, h_read, h_write, h_close, h_peer, h_log };
  char line[256];
  size_t ln = 0;
  int echo = 1, mode = 0, sessions = 0;
  uint32_t vbaud = 0, endby = 0;
  for(;;)
  {
    if(endby && (int32_t)(now_ms() - endby) > 0)
      break;            /* (--once: the X16's commands after its session answered, then silence) */
    struct pollfd p = { ser, POLLIN, 0 };
    poll(&p, 1, mode ? 2 : 50);
    uint8_t b[4096];
    ssize_t r = 0;
    if(p.revents & (POLLIN | POLLHUP | POLLERR))
    {
      r = read(ser, b, sizeof b);
      if(r <= 0)
      {
        lg("the X16's line closed");
        break;
      }
      if(endby)
        endby = now_ms() + 3000;
    }
    if(mode)
    {
      if(r > 0)
      {
        if(failabove && vbaud > failabove)
          r = 0;        /* (the link does not work at this rate) */
        for(ssize_t i = 0; i < r && noise; i++)
          if(++noisecount % noise == 0)
            b[i] ^= 0x10;
        if(r > 0)
          vf_serial(&st, b, (size_t)r, now_ms());
      }
      if(vf_poll(&st, now_ms()))
      {
        lg("the session is over (%s): frames %u, bad %u, again %u, up %u, down %u; back to %u baud",
           st.session == 2 ? "goodbye" : "silent", st.frames_in, st.frames_bad, st.frames_again, st.bytes_up,
           st.bytes_down, baud);
        mode = 0;
        sessions++;
        if(once && st.frames_in > 0)
          endby = now_ms() + 3000;      /* (a mode that never had the X16's hello is not the session) */
      }
      continue;
    }
    for(ssize_t i = 0; i < r; i++)
    {
      uint8_t c = b[i];
      if(echo)
        writeall(ser, &c, 1);
      if(c == '\n')
        continue;
      if(c != '\r')
      {
        if(ln < sizeof line - 1)
          line[ln++] = (char)c;
        continue;
      }
      line[ln] = 0;
      ln = 0;
      char *at = strstr(line, "AT");
      if(at == NULL)
        at = strstr(line, "at");
      if(at == NULL)
        continue;
      lg("<- %s", at);
      char *cmd = at + 2;
      if(strncasecmp(cmd, "+VFILE", 6) == 0)
      {
        if(nofw)
          say("ERROR");
        else
        if(strcmp(cmd + 6, "?") == 0)
        {
          char t[64];
          snprintf(t, sizeof t, "VFILE " VF_VERSION_S " %u", maxbaud);
          say(t);
          say("OK");
        }
        else
        if(cmd[6] == '=')
        {
          uint32_t want = (uint32_t)atol(cmd + 7);
          if(nowifi || want < 9600 || want > maxbaud)
            say("ERROR");
          else
          {
            say("OK");
            vbaud = want;
            vf_init(&st, &io, want, "127.0.0.1", (unsigned)portof(httpl), now_ms());
            mode = 1;
            lg("the mode at %u baud%s", want, failabove && want > failabove ? " (a link that fails here)" : "");
            /* (bytes after the command's CR in this read: the mode's) */
            if(i + 1 < r)
              vf_serial(&st, b + i + 1, (size_t)(r - i - 1), now_ms());
            break;
          }
        }
        else
          say("ERROR");
      }
      else
      if(toupper((unsigned char)cmd[0]) == 'B' && cmd[1] >= '0' && cmd[1] <= '9')
      {
        baud = (uint32_t)atol(cmd + 1);
        say("OK");
      }
      else
      if(toupper((unsigned char)cmd[0]) == 'I')
      {
        say("Zimodem stand-in (host/vfile.c)");
        say("OK");
      }
      else
      {
        for(char *q = cmd; *q; q++)
          if((*q == 'E' || *q == 'e') && (q[1] == '0' || q[1] == '1'))
            echo = q[1] == '1';
        say("OK");
      }
    }
  }
  (void)sessions;
  return 0;
}

int main(int argc, char **argv)
{
  if(argc >= 2 && !strcmp(argv[1], "unit"))
    return unit();
  if(argc >= 2 && !strcmp(argv[1], "card"))
    return card(argc, argv);
  fprintf(stderr, "usage: vfile unit | vfile card [--serial p] [--http p] [--portfile f] [--log f] ...\n");
  return 2;
}
