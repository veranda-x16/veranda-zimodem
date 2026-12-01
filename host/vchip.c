/* vchip on a PC: the modem's chip music conversion (zimodem/src/vchip) as
   a command, for tests and for Veranda's gates (the emulator's modem
   stand-in runs "vchip fetch" for AT+VCHIP).

     vchip info                          the identify line (AT+VCHIP?)
     vchip convert FILE PARAMS [-m BYTES] [-s HTTP] [-u NAME]
                                         the reply (VCHIP.md) on stdout; a ZIP
                                         in memory (its track by PARAMS)
     vchip fetch URL PARAMS [-m BYTES] [-c BYTES] [-l LOG]
                                         the URL fetched as the modem does
                                         (http; https as plain TCP, as the
                                         emulator's ATCS; a ZIP's track by
                                         Range), the reply on stdout
     vchip stats FILE PARAMS             the stream's numbers (bytes a
                                         second, the most writes in a tick)

   With loops 0 (for ever) the reply is cut after 16 MB (as if stopped).
   PARAMS as AT+VCHIP's: "rate,loops,track", e.g. "5952,2,1". -m: the most
   a file may be (default the firmware's, VC_MODEM_FILEMAX); -c: the most
   the ZIP cache keeps between songs (default VC_ZIP_CACHEMAX). MIT licence
   (see LICENSE.vpic). */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "../zimodem/src/vchip/vchip.h"
#include "../zimodem/src/vchip/vchip_modem.h"

static FILE *logf_;

/* (loops 0 plays for ever: the PC's reply stops after VC_PC_MAX bytes, as
   if stopped) */
#define VC_PC_MAX (16UL << 20)
static size_t sent;

static int to_stdout(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    if (sent + n > VC_PC_MAX)
        return 1;
    sent += n;
    return fwrite(p, 1, n, stdout) != n;
}

typedef struct {
    uint8_t *b;
    size_t n, cap;
} mem_t;

static int to_mem(void *ctx, const uint8_t *p, size_t n)
{
    mem_t *m = (mem_t *)ctx;
    if (m->n + n > m->cap) {
        m->cap = (m->n + n) * 2 + 65536;
        m->b = realloc(m->b, m->cap);
    }
    memcpy(m->b + m->n, p, n);
    m->n += n;
    return 0;
}

static uint8_t *slurp(const char *f, size_t *n)
{
    FILE *fp = fopen(f, "rb");
    uint8_t *b = NULL;
    size_t cap = 0;
    *n = 0;
    if (!fp)
        return NULL;
    for (;;) {
        size_t k;
        if (*n == cap) {
            cap = cap ? cap * 2 : 65536;
            b = realloc(b, cap);
        }
        k = fread(b + *n, 1, cap - *n, fp);
        if (!k)
            break;
        *n += k;
    }
    fclose(fp);
    return b;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

/*---------------------------------------------------------------- HTTP (plain TCP), the body as it comes */
static int dial(const char *host, int port)
{
    struct addrinfo hints, *res;
    char ps[16];
    int fd;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res))
        return -1;
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen)) {
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

static int split_url(const char *url, int *tls, char *host, size_t hl, int *port, const char **path)
{
    const char *p = url, *h;
    *tls = 0;
    if (!strncasecmp(p, "http://", 7))
        p += 7;
    else if (!strncasecmp(p, "https://", 8)) {
        p += 8;
        *tls = 1;
    } else
        return -1;
    h = p;
    while (*p && *p != '/' && *p != ':' && *p != '?')
        ++p;
    if ((size_t)(p - h) >= hl || p == h)
        return -1;
    memcpy(host, h, (size_t)(p - h));
    host[p - h] = 0;
    *port = *tls ? 443 : 80;
    if (*p == ':') {
        *port = atoi(p + 1);
        while (*p && *p != '/' && *p != '?')
            ++p;
    }
    *path = *p ? p : "/";
    return 0;
}

/* a buffered reader of the socket */
typedef struct {
    int fd;
    uint8_t b[8192];
    size_t i, n;
    int eof;
} rd_t;

static int rd_fill(rd_t *r)
{
    struct pollfd p;
    ssize_t k;
    if (r->eof)
        return 0;
    p.fd = r->fd;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, 20000) <= 0)
        return -1;
    k = recv(r->fd, r->b, sizeof r->b, 0);
    if (k <= 0) {
        r->eof = 1;
        return 0;
    }
    r->i = 0;
    r->n = (size_t)k;
    return 1;
}

/* a line (CR LF off): 0, -1 the end or silence */
static int rd_line(rd_t *r, char *s, size_t cap)
{
    size_t l = 0;
    for (;;) {
        int c;
        if (r->i == r->n) {
            int k = rd_fill(r);
            if (k <= 0)
                return -1;
        }
        c = r->b[r->i++];
        if (c == '\n') {
            while (l && s[l - 1] == '\r')
                --l;
            s[l] = 0;
            return 0;
        }
        if (l + 1 < cap)
            s[l++] = (char)c;
    }
}

/* n bytes (or to the end, n < 0) to the sink: 0, 1 enough, VC_E_* */
static int rd_body(rd_t *r, long n, vc_sink *s)
{
    while (n) {
        size_t k;
        int x;
        if (r->i == r->n) {
            int f = rd_fill(r);
            if (f < 0)
                return VC_E_TIMEOUT;
            if (f == 0)
                return n < 0 ? 0 : VC_E_NET;
        }
        k = r->n - r->i;
        if (n > 0 && (size_t)n < k)
            k = (size_t)n;
        x = s->data(s, r->b + r->i, k);
        r->i += k;
        if (n > 0)
            n -= (long)k;
        if (x)
            return x;
    }
    return 0;
}

static int http_get(void *ctx, const char *url, const char *range, vc_sink *sink)
{
    char cur[2200];
    int hop;
    (void)ctx;
    snprintf(cur, sizeof cur, "%s", url);
    for (hop = 0; hop < 6; ++hop) {
        char host[256], req[2800], ln[2100], loc[2048] = "";
        const char *path;
        int tls, port, chunked = 0, partial;
        long clen = -1, total = -1;
        unsigned status;
        rd_t r;
        int x;
        if (split_url(cur, &tls, host, sizeof host, &port, &path))
            return VC_E_ARGS;
        memset(&r, 0, sizeof r);
        r.fd = dial(host, port);
        if (logf_)
            fprintf(logf_, "VCHIP GET %s%s%s%s\n", cur, range ? " Range: " : "", range ? range : "",
                    r.fd < 0 ? " (no connection)" : "");
        if (r.fd < 0)
            return VC_E_NET;
        snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\n" VC_MODEM_HEADERS "%s%s%s\r\n", path, host,
                 range ? "Range: " : "", range ? range : "", range ? "\r\n" : "");
        if (send(r.fd, req, strlen(req), 0) < 0) {
            close(r.fd);
            return VC_E_NET;
        }
        if (rd_line(&r, ln, sizeof ln)) {
            close(r.fd);
            return VC_E_NET;
        }
        status = (unsigned)atoi(strchr(ln, ' ') ? strchr(ln, ' ') + 1 : "0");
        while (!rd_line(&r, ln, sizeof ln) && ln[0]) {
            char *v = strchr(ln, ':');
            if (!v)
                continue;
            *v++ = 0;
            while (*v == ' ')
                ++v;
            if (!strcasecmp(ln, "content-length"))
                clen = atol(v);
            else if (!strcasecmp(ln, "transfer-encoding") && strstr(v, "chunked"))
                chunked = 1;
            else if (!strcasecmp(ln, "location"))
                snprintf(loc, sizeof loc, "%s", v);
            else if (!strcasecmp(ln, "content-range")) {
                char *sl = strchr(v, '/');
                if (sl && sl[1] != '*')
                    total = atol(sl + 1);
            }
        }
        if (status >= 300 && status < 400 && loc[0]) {
            close(r.fd);
            if (loc[0] == '/') {
                char b[2100];
                snprintf(b, sizeof b, "%s://%s:%d%s", tls ? "https" : "http", host, port, loc);
                snprintf(cur, sizeof cur, "%s", b);
            } else
                snprintf(cur, sizeof cur, "%s", loc);
            continue;
        }
        partial = status == 206;
        if (!partial && total < 0)
            total = clen;
        if (logf_)
            fprintf(logf_, "VCHIP ANSWER %u%s total %ld\n", status, partial ? " (part)" : "", total);
        x = sink->begin(sink, status, partial, total);
        if (x) {
            close(r.fd);
            return 0;
        }
        if (chunked) {
            for (;;) {
                long cs;
                if (rd_line(&r, ln, sizeof ln)) {
                    x = VC_E_TIMEOUT;
                    break;
                }
                cs = strtol(ln, NULL, 16);
                if (cs <= 0) {
                    x = 0;
                    break;
                }
                x = rd_body(&r, cs, sink);
                if (x)
                    break;
                rd_line(&r, ln, sizeof ln);
            }
        } else
            x = rd_body(&r, clen, sink);
        close(r.fd);
        if (logf_ && x == 1)
            fprintf(logf_, "VCHIP CLOSED (enough)\n");
        return x == 1 ? 0 : x;
    }
    return VC_E_NET;
}

/*---------------------------------------------------------------- the stream's numbers */
static void stats(const uint8_t *b, size_t n, unsigned rate)
{
    size_t i;
    unsigned long ticks = 0, most = 0, intick = 0, ym = 0, psg = 0, loops = 0;
    unsigned tn;
    if (n < VC_HDR || b[3]) {
        printf("status %d\n", n >= 4 ? b[3] : -1);
        return;
    }
    tn = b[30] | b[31] << 8;
    i = VC_HDR + tn;
    while (i < n) {
        uint8_t c = b[i++];
        if (c < 0x40) {
            ++psg;
            ++intick;
            i += 1;
        } else if (c == 0x40) {
            if (b[i] == 0xC1 && b[i + 1] == 'L')
                ++loops;
            i += 1 + (b[i] & 0x3F);
        } else if (c < 0x80) {
            ym += c & 0x3F;
            intick += c & 0x3F;
            i += 2 * (c & 0x3F);
        } else if (c == 0x80)
            break;
        else {
            if (intick > most)
                most = intick;
            intick = 0;
            ticks += c & 0x7F;
        }
    }
    if (intick > most)
        most = intick;
    printf("kind %d chips %02x ym %u Hz sn %u Hz ticks %lu (%.1f s, header %lu) loop %lu  stream %lu bytes, %.2f KB/s  "
           "writes %lu (ym %lu, psg %lu), most in a tick %lu, loops %lu, psg voices %d  [%s | %s | %s | %s]\n",
           b[4], b[5], b[6] | b[7] << 8 | b[8] << 16 | (unsigned)b[9] << 24,
           b[10] | b[11] << 8 | b[12] << 16 | (unsigned)b[13] << 24, ticks, ticks * 100.0 / rate,
           (unsigned long)(b[16] | b[17] << 8 | b[18] << 16 | (unsigned long)b[19] << 24),
           (unsigned long)(b[20] | b[21] << 8 | b[22] << 16 | (unsigned long)b[23] << 24), (unsigned long)n,
           ticks ? (n / 1024.0) / (ticks * 100.0 / rate) : 0, ym + psg, ym, psg, most, loops, b[27],
           (const char *)b + VC_HDR, (const char *)b + VC_HDR + strlen((const char *)b + VC_HDR) + 1,
           "", "");
}

int main(int argc, char **argv)
{
    size_t mem = 0, cmax = 0, n;
    unsigned st = 0;
    int i;
    const char *logn = NULL, *name = NULL;
    vc_params p;
    uint8_t *in;
    for (i = 4; i + 1 < argc; ++i) {
        if (!strcmp(argv[i], "-m"))
            mem = (size_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-s"))
            st = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-l"))
            logn = argv[++i];
        else if (!strcmp(argv[i], "-u"))
            name = argv[++i];
        else if (!strcmp(argv[i], "-c"))
            cmax = (size_t)strtoul(argv[++i], NULL, 0);
    }
    if (argc >= 2 && !strcmp(argv[1], "session")) {
        size_t cm = 0;
        char ln[2200];
        for (i = 2; i + 1 < argc; ++i) {
            if (!strcmp(argv[i], "-m"))
                mem = (size_t)strtoul(argv[++i], NULL, 0);
            else if (!strcmp(argv[i], "-c"))
                cm = (size_t)strtoul(argv[++i], NULL, 0);
            else if (!strcmp(argv[i], "-l"))
                logn = argv[++i];
        }
        if (logn)
            logf_ = fopen(logn, "a");
        while (fgets(ln, sizeof ln, stdin)) {
            char *sp = strchr(ln, ' '), *nl;
            mem_t m = { 0, 0, 0 };
            uint8_t len[4];
            double t0 = now();
            int r;
            if ((nl = strchr(ln, '\n')) != NULL)
                *nl = 0;
            if (!strcmp(ln, "free")) {
                vc_cache_free();
                continue;
            }
            if (!sp)
                continue;
            *sp++ = 0;
            memset(&p, 0, sizeof p);
            if (vc_parse_params(sp, &p)) {
                fprintf(stderr, "vchip: bad parameters \"%s\"\n", sp);
                return 2;
            }
            p.filemax = mem;
            p.cachemax = cm;
            if (logf_)
                fprintf(logf_, "VCHIP JOB %s %s\n", ln, sp);
            r = vc_play_url(ln, &p, http_get, NULL, to_mem, &m);
            if (logf_) {
                fprintf(logf_, "VCHIP END %d %.3f s peak %lu cache %lu\n", r, now() - t0, (unsigned long)vc_peak,
                        (unsigned long)vc_cache_held());
                fflush(logf_);
            }
            len[0] = (uint8_t)m.n;
            len[1] = (uint8_t)(m.n >> 8);
            len[2] = (uint8_t)(m.n >> 16);
            len[3] = (uint8_t)(m.n >> 24);
            fwrite(len, 1, 4, stdout);
            fwrite(m.b, 1, m.n, stdout);
            fflush(stdout);
            free(m.b);
        }
        vc_cache_free();
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "info")) {
        printf("%s\n", VC_MODEM_IDENT);
        return 0;
    }
    if (argc < 4) {
        fprintf(stderr, "usage: vchip info | convert FILE PARAMS | fetch URL PARAMS | stats FILE PARAMS | session\n");
        return 2;
    }
    if (vc_parse_params(argv[3], &p)) {
        fprintf(stderr, "vchip: bad parameters \"%s\"\n", argv[3]);
        return 2;
    }
    p.filemax = mem;
    p.cachemax = cmax;
    if (!strcmp(argv[1], "fetch")) {
        int r;
        double t0 = now();
        if (logn)
            logf_ = fopen(logn, "a");
        r = vc_play_url(argv[2], &p, http_get, NULL, to_stdout, NULL);
        if (logf_) {
            fprintf(logf_, "VCHIP END %d %.3f s peak %lu\n", r, now() - t0, (unsigned long)vc_peak);
            fclose(logf_);
        }
        return 0;
    }
    in = slurp(argv[2], &n);
    if (!in) {
        fprintf(stderr, "vchip: cannot read %s\n", argv[2]);
        return 2;
    }
    if (!strcmp(argv[1], "convert")) {
        int r = vc_play_mem(in, n, name ? name : argv[2], st, &p, to_stdout, NULL);
        fprintf(stderr, "vchip: status %d, peak %lu bytes\n", r, (unsigned long)vc_peak);
        return 0;
    }
    if (!strcmp(argv[1], "stats")) {
        mem_t m = { 0, 0, 0 };
        double t0 = now();
        int r = vc_play_mem(in, n, name ? name : argv[2], st, &p, to_mem, &m);
        printf("status %d, %.1f ms, peak %lu: ", r, (now() - t0) * 1000, (unsigned long)vc_peak);
        stats(m.b, m.n, p.rate);
        return 0;
    }
    fprintf(stderr, "vchip: unknown command %s\n", argv[1]);
    return 2;
}
