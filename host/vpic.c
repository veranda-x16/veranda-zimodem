/* vpic on a PC: the modem's picture conversion (zimodem/src/vpic) as a
   command, for tests and for Veranda's gates (the emulator's modem
   stand-in runs "vpic fetch" for AT+VPIC; the gates' model runs "vpic
   convert" on the bytes the stand-in server sent, so both are exact).

     vpic info                              the identify line (AT+VPIC?)
     vpic convert FILE PARAMS [-m BYTES] [-s STATUS]
                                            the reply (vpic.h) on stdout
     vpic fetch URL PARAMS [-m BYTES] [-l LOG]
                                            the URL fetched (http; https as
                                            plain TCP, as the emulator's
                                            ATCS), then the reply on stdout
     vpic scaled FILE PARAMS                decoded and made smaller: a PPM
     vpic time FILE PARAMS [-n N]           the conversion's time and memory

   PARAMS as AT+VPIC's: "maxw,maxh,maxtiles,colours,T4,bg,S|R", e.g.
   "368,0,912,15,T4,FFF,R". -m: the memory the modem has for a picture
   (default: the firmware's, VP_MODEM_POOL less the file). Errors in the reply as the
   firmware gives them. MIT licence (see LICENSE.vpic). */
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
#include "../zimodem/src/vpic/vpic.h"
#include "../zimodem/src/vpic/vpic_modem.h"

static int to_stdout(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    return fwrite(p, 1, n, stdout) != n;
}

static int to_null(void *ctx, const uint8_t *p, size_t n)
{
    (void)p;
    *(size_t *)ctx += n;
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

/*---------------------------------------------------------------- HTTP (the stand-in's: plain TCP) */
static FILE *logf_;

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

/* (get_raw) the answer is whole: its head, and the body its Content-Length
   gives or its last chunk ends (a server that keeps the connection) */
static int whole(const uint8_t *b, size_t n)
{
    const uint8_t *p, *e = NULL;
    long clen = -1;
    int chunked = 0;
    for (p = b; p + 3 < b + n; ++p)
        if (!memcmp(p, "\r\n\r\n", 4)) {
            e = p + 4;
            break;
        }
    if (!e)
        return 0;
    for (p = b; p < e;) {
        const uint8_t *le = (const uint8_t *)memchr(p, '\n', (size_t)(e - p));
        if (!le)
            break;
        if (!strncasecmp((const char *)p, "content-length:", 15))
            clen = atol((const char *)p + 15);
        else if (!strncasecmp((const char *)p, "transfer-encoding:", 18))
            chunked = 1;
        p = le + 1;
    }
    if (chunked)
        return n >= 5 && !memcmp(b + n - 5, "0\r\n\r\n", 5);
    return clen >= 0 && (size_t)(b + n - e) >= (size_t)clen;
}

/* the whole answer (headers and body) of one GET; its length, -1 */
static long get_raw(int fd, uint8_t **out)
{
    size_t cap = 65536, n = 0;
    uint8_t *b = malloc(cap);
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        ssize_t k;
        if (poll(&p, 1, 20000) <= 0)
            break;
        if (n == cap) {
            cap *= 2;
            b = realloc(b, cap);
        }
        k = recv(fd, b + n, cap - n, 0);
        if (k <= 0)
            break;
        n += (size_t)k;
        if (whole(b, n))
            break;
    }
    *out = b;
    return (long)n;
}

static int split_url(const char *url, int *tls, char *host, size_t hl, int *port, const char **path)
{
    const char *p = url, *h, *e;
    *tls = 0;
    if (!strncmp(p, "http://", 7))
        p += 7;
    else if (!strncmp(p, "https://", 8)) {
        p += 8;
        *tls = 1;
    } else
        return -1;
    h = p;
    while (*p && *p != '/' && *p != ':')
        ++p;
    if ((size_t)(p - h) >= hl || p == h)
        return -1;
    memcpy(host, h, (size_t)(p - h));
    host[p - h] = 0;
    *port = *tls ? 443 : 80;
    if (*p == ':') {
        *port = atoi(p + 1);
        while (*p && *p != '/')
            ++p;
    }
    e = p;
    *path = *e ? e : "/";
    return 0;
}

/* fetched: the body, its HTTP status (0 no answer) */
static int http_get(const char *url, uint8_t **body, size_t *bn, unsigned *status, size_t maxbytes)
{
    int hops;
    char cur[2048];
    snprintf(cur, sizeof cur, "%s", url);
    *body = NULL;
    *bn = 0;
    *status = 0;
    for (hops = 0; hops < 6; ++hops) {
        char host[256], req[2600], loc[2048] = "";
        const char *path;
        int tls, port, fd, chunked = 0;
        long n, clen = -1;
        uint8_t *raw, *hdr_end, *p;
        if (split_url(cur, &tls, host, sizeof host, &port, &path))
            return VP_E_ARGS;
        fd = dial(host, port);
        if (logf_)
            fprintf(logf_, "VPIC GET %s%s\n", cur, fd < 0 ? " (no connection)" : "");
        if (fd < 0)
            return VP_E_NET;
        snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\n" VP_MODEM_HEADERS "\r\n", path, host);
        if (send(fd, req, strlen(req), 0) < 0) {
            close(fd);
            return VP_E_NET;
        }
        n = get_raw(fd, &raw);
        close(fd);
        hdr_end = NULL;
        for (p = raw; p + 3 < raw + n; ++p)
            if (!memcmp(p, "\r\n\r\n", 4)) {
                hdr_end = p + 4;
                break;
            }
        if (!hdr_end || n < 12) {
            free(raw);
            return n ? VP_E_DAMAGED : VP_E_NET;
        }
        *status = (unsigned)atoi((char *)raw + 9);
        for (p = raw; p < hdr_end; ) {
            uint8_t *le = (uint8_t *)memchr(p, '\n', (size_t)(hdr_end - p));
            if (!le)
                break;
            if (!strncasecmp((char *)p, "content-length:", 15))
                clen = atol((char *)p + 15);
            else if (!strncasecmp((char *)p, "transfer-encoding:", 18) && strstr((char *)p, "chunked") && (uint8_t *)strstr((char *)p, "chunked") < le)
                chunked = 1;
            else if (!strncasecmp((char *)p, "location:", 9)) {
                char *s = (char *)p + 9;
                size_t k;
                while (*s == ' ')
                    ++s;
                k = (size_t)((char *)le - s);
                while (k && (s[k - 1] == '\r' || s[k - 1] == ' '))
                    --k;
                if (k < sizeof loc) {
                    memcpy(loc, s, k);
                    loc[k] = 0;
                }
            }
            p = le + 1;
        }
        if (*status >= 300 && *status < 400 && loc[0]) {
            if (loc[0] == '/') {
                char base[2048];
                snprintf(base, sizeof base, "%s://%s:%d%s", tls ? "https" : "http", host, port, loc);
                snprintf(cur, sizeof cur, "%s", base);
            } else
                snprintf(cur, sizeof cur, "%s", loc);
            free(raw);
            continue;
        }
        {
            size_t blen = (size_t)(raw + n - hdr_end);
            uint8_t *b = malloc(blen + 1);
            size_t o = 0;
            if (chunked) {
                uint8_t *q = hdr_end, *e = raw + n;
                while (q < e) {
                    unsigned long cs = strtoul((char *)q, NULL, 16);
                    uint8_t *le = (uint8_t *)memchr(q, '\n', (size_t)(e - q));
                    if (!le || !cs)
                        break;
                    q = le + 1;
                    if (cs > (size_t)(e - q))
                        cs = (size_t)(e - q);
                    memcpy(b + o, q, cs);
                    o += cs;
                    q += cs + 2;
                }
            } else {
                o = blen;
                if (clen >= 0 && (size_t)clen < o)
                    o = (size_t)clen;
                memcpy(b, hdr_end, o);
            }
            free(raw);
            *body = b;
            *bn = o;
            if (*status == 200 && o > maxbytes)
                return VP_E_FILEBIG;
            return clen >= 0 && o < (size_t)clen ? VP_E_TIMEOUT : 0;
        }
    }
    return VP_E_NET;
}

/*---------------------------------------------------------------- the commands */
static int params(const char *s, vp_params *p, size_t mem)
{
    if (vp_parse_params(s, p)) {
        fprintf(stderr, "vpic: bad parameters \"%s\"\n", s);
        return -1;
    }
    p->mem_limit = mem;
    return 0;
}

static void ppm_row(void *ctx, int y, int w, const uint8_t *rgb)
{
    (void)ctx;
    (void)y;
    fwrite(rgb, 3, (size_t)w, stdout);
}

int main(int argc, char **argv)
{
    size_t mem = (size_t)-1, n;
    unsigned st = 0;
    int i, reps = 1;
    const char *logn = NULL;
    vp_params p;
    uint8_t *in;
    for (i = 3; i + 1 < argc; ++i) {
        if (!strcmp(argv[i], "-m"))
            mem = (size_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-s"))
            st = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-n"))
            reps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-l"))
            logn = argv[++i];
    }
    if (argc >= 2 && !strcmp(argv[1], "info")) {
        printf("%s\n", VP_MODEM_IDENT);
        return 0;
    }
    if (argc < 4) {
        fprintf(stderr, "usage: vpic info | convert FILE PARAMS | fetch URL PARAMS | scaled FILE PARAMS | time FILE PARAMS\n");
        return 2;
    }
    if (params(argv[3], &p, mem == (size_t)-1 ? 0 : mem))
        return 2;
    if (!strcmp(argv[1], "fetch")) {
        uint8_t *body;
        int r;
        double t0 = now(), t1;
        if (logn)
            logf_ = fopen(logn, "a");
        r = http_get(argv[2], &body, &n, &st, VP_MODEM_FILEMAX);
        t1 = now();
        if (r || st != 200) {
            vp_error_reply_p(&p, r ? r : VP_E_HTTP, st, (uint32_t)n, r == VP_E_FILEBIG ? (unsigned)(VP_MODEM_FILEMAX >> 10) : 0,
                           to_stdout, NULL);
            if (logf_)
                fprintf(logf_, "VPIC END %d status %u bytes %lu\n", r ? r : VP_E_HTTP, st, (unsigned long)n);
        } else {
            if (mem == (size_t)-1)
                p.mem_limit = VP_MODEM_POOL - n;
            r = vp_convert(body, n, &p, st, to_stdout, NULL);
            if (logf_)
                fprintf(logf_, "VPIC END %d status %u bytes %lu fetch %.3f s convert %.3f s peak %lu\n", r, st,
                        (unsigned long)n, t1 - t0, now() - t1, (unsigned long)vp_peak);
        }
        free(body);
        if (logf_)
            fclose(logf_);
        return 0;
    }
    in = slurp(argv[2], &n);
    if (!in) {
        fprintf(stderr, "vpic: cannot read %s\n", argv[2]);
        return 2;
    }
    if (mem == (size_t)-1)
        p.mem_limit = n < VP_MODEM_POOL ? VP_MODEM_POOL - n : 1;
    if (!strcmp(argv[1], "convert")) {
        int r;
        if (n > VP_MODEM_FILEMAX) {     /* (as the firmware: not held) */
            vp_error_reply_p(&p, VP_E_FILEBIG, st, (uint32_t)n, (unsigned)(VP_MODEM_FILEMAX >> 10), to_stdout, NULL);
            return 0;
        }
        r = vp_convert(in, n, &p, st, to_stdout, NULL);
        fprintf(stderr, "vpic: status %d, peak %lu bytes\n", r, (unsigned long)vp_peak);
        return 0;
    }
    if (!strcmp(argv[1], "scaled")) {
        int ow, oh, r;
        uint8_t *buf;
        /* (to a buffer first: the header needs the size) */
        FILE *keep = stdout;
        size_t bl = 0;
        stdout = open_memstream((char **)&buf, &bl);
        r = vp_scaled(in, n, &p, &ow, &oh, ppm_row, NULL);
        fclose(stdout);
        stdout = keep;
        if (r) {
            fprintf(stderr, "vpic: status %d\n", r);
            return 1;
        }
        printf("P6\n%d %d\n255\n", ow, oh);
        fwrite(buf, 1, bl, stdout);
        return 0;
    }
    if (!strcmp(argv[1], "time")) {
        double t0 = now();
        size_t out = 0;
        int r = 0;
        for (i = 0; i < reps; ++i)
            r = vp_convert(in, n, &p, 200, to_null, &out);
        printf("status %d, %.2f ms a picture, peak %lu bytes, reply %lu bytes\n", r, (now() - t0) * 1000 / reps,
               (unsigned long)vp_peak, (unsigned long)(out / reps));
        return 0;
    }
    fprintf(stderr, "vpic: unknown command %s\n", argv[1]);
    return 2;
}
