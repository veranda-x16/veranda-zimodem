/* vmp3 on a PC: the modem's internet radio (zimodem/src/vmp3) as a
   command, for tests and for Veranda's gates (their modem stand-in runs
   "vmp3 fetch" for AT+VMP3).

     vmp3 info                           the identify line (AT+VMP3?)
     vmp3 convert FILE PARAMS [-m METAINT] [-n NAME] [-c TYPE] [-s HTTP]
                                         FILE as a station's body (ICY
                                         metadata in it every METAINT bytes):
                                         the reply (MP3.md) on stdout
     vmp3 fetch URL PARAMS [-l LOG] [-t SECONDS]
                                         the URL fetched as the modem does
                                         (http; https as plain TCP, as the
                                         emulator's ATCS), redirects,
                                         playlists, reconnects; the reply on
                                         stdout (-t: stopped after that much
                                         audio)
     vmp3 play REPLY OUT.wav             what the X16 plays from a reply (its
                                         IMA ADPCM decoded, 16-bit, as Veranda
                                         Radio feeds VERA), as a WAV at the
                                         output rate; the records on stderr
     vmp3 pcm FILE OUT.raw               minimp3's samples, mono (as vmp3.c
                                         mixes them), 16-bit; "hz frames"
     vmp3 resample IN.raw HZ VRATE OUT.raw   the resampler alone
     vmp3 playlist FILE [TYPE]           a playlist's first address

   PARAMS as AT+VMP3's: "vrate,fmt", e.g. "42,1" (VERA's rate 42, 16,021.7
   Hz; IMA4). MIT licence (see LICENSE.vpic). */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "../zimodem/src/vmp3/vmp3.h"
#include "../zimodem/src/vmp3/vmp3_modem.h"
#include "../zimodem/src/vmp3/minimp3/minimp3.h"

static FILE *logf_;
static volatile int stop_;
static double secs_max = 0, secs_out = 0, out_hz = 0;
static int blk_n = 504;

static int to_stdout(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    if (n == 1 + VM_BLOCK && p[0] == VM_R_AUDIO && out_hz > 0) {
        secs_out += blk_n / out_hz;
        if (secs_max > 0 && secs_out >= secs_max)
            stop_ = 1;
    }
    if (fwrite(p, 1, n, stdout) != n)
        return 1;
    fflush(stdout);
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

/*---------------------------------------------------------------- the network (plain TCP) */
static void *n_dial(void *ctx, const char *host, int port, int tls)
{
    struct addrinfo hints, *res;
    char ps[16];
    int fd, *p;
    (void)ctx;
    (void)tls;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res))
        return NULL;
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen)) {
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0)
        return NULL;
    p = malloc(sizeof *p);
    *p = fd;
    return p;
}

static int n_send(void *ctx, void *c, const uint8_t *b, size_t n)
{
    (void)ctx;
    return send(*(int *)c, b, n, 0) == (ssize_t)n ? 0 : -1;
}

static int n_recv(void *ctx, void *c, uint8_t *b, size_t cap)
{
    struct pollfd p;
    ssize_t k;
    int waited = 0;
    (void)ctx;
    p.fd = *(int *)c;
    p.events = POLLIN;
    for (;;) {
        int r;
        if (stop_)
            return -2;
        p.revents = 0;
        r = poll(&p, 1, 200);
        if (r > 0)
            break;
        if ((waited += 200) >= 20000)
            return -1;
    }
    k = recv(*(int *)c, b, cap, 0);
    return k > 0 ? (int)k : 0;
}

static void n_hang(void *ctx, void *c)
{
    (void)ctx;
    close(*(int *)c);
    free(c);
}

static int n_pause(void *ctx, unsigned ms)
{
    (void)ctx;
    while (ms && !stop_) {
        struct timespec t = { 0, 50000000 };
        nanosleep(&t, NULL);
        ms = ms > 50 ? ms - 50 : 0;
    }
    return stop_;
}

static void n_log(void *ctx, const char *s)
{
    (void)ctx;
    if (logf_) {
        fprintf(logf_, "%s\n", s);
        fflush(logf_);
    }
}

static void on_term(int s)
{
    (void)s;
    stop_ = 1;
}

/*---------------------------------------------------------------- the reply read back */
static void put16(FILE *f, unsigned v) { fputc(v & 255, f); fputc(v >> 8 & 255, f); }
static void put32(FILE *f, unsigned long v) { put16(f, v & 0xFFFF); put16(f, v >> 16); }

static int play(const char *in, const char *out)
{
    size_t n, i;
    uint8_t *b = slurp(in, &n);
    FILE *f;
    unsigned long hz, ns = 0, blocks = 0;
    int fmt;
    if (!b || n < VM_HDR || b[0] != 'V' || b[1] != 'M') {
        fprintf(stderr, "vmp3: %s: not a reply\n", in);
        return 1;
    }
    fmt = b[4];
    hz = (unsigned long)(b[6] | b[7] << 8 | b[8] << 16 | (unsigned long)b[9] << 24);
    fprintf(stderr, "HEADER status %d fmt %d vrate %d out %.2f Hz src %lu Hz ch %d layer %d %d kbps http %d detail %d\n",
            b[3], fmt, b[5], hz / 100.0, (unsigned long)(b[10] | b[11] << 8 | b[12] << 16), b[14], b[15],
            b[16] | b[17] << 8, b[24] | b[25] << 8, b[26]);
    f = fopen(out, "wb");
    if (!f)
        return 1;
    fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 1);
    put32(f, (hz + 50) / 100);
    put32(f, (hz + 50) / 100 * 2);
    put16(f, 2);
    put16(f, 16);
    fwrite("data\0\0\0\0", 1, 8, f);
    for (i = VM_HDR; i < n;) {
        int t = b[i];
        if (t == VM_R_AUDIO && i + 1 + VM_BLOCK <= n) {
            const uint8_t *p = b + i + 1;
            if (fmt == VM_F_IMA4) {
                int16_t x[VM_IMA_N];
                vm_ima s;
                int k;
                s.pred = (int16_t)(p[0] | p[1] << 8);
                s.index = p[2];
                vm_ima_decode(&s, p + 4, VM_IMA_N, x);
                for (k = 0; k < VM_IMA_N; ++k)
                    put16(f, (unsigned)x[k] & 0xFFFF);
                ns += VM_IMA_N;
            } else if (fmt == VM_F_PCM16) {
                int k;
                for (k = 0; k < VM_PCM16_N; ++k)
                    put16(f, p[2 * k] | (unsigned)p[2 * k + 1] << 8);
                ns += VM_PCM16_N;
            } else {
                int k;
                for (k = 0; k < VM_BLOCK; ++k)
                    put16(f, (unsigned)p[k] << 8);
                ns += VM_BLOCK;
            }
            ++blocks;
            i += 1 + VM_BLOCK;
        } else if ((t == VM_R_TITLE || t == VM_R_NAME) && i + 2 <= n && i + 2 + b[i + 1] <= n) {
            fprintf(stderr, "%s at %.2f s: %.*s\n", t == VM_R_TITLE ? "TITLE" : "NAME", ns * 100.0 / hz,
                    b[i + 1], (const char *)b + i + 2);
            i += 2 + b[i + 1];
        } else if ((t == VM_R_RECONN || t == VM_R_END) && i + 2 <= n) {
            fprintf(stderr, "%s %d at %.2f s\n", t == VM_R_END ? "END" : "RECONNECT", b[i + 1], ns * 100.0 / hz);
            i += 2;
        } else {
            fprintf(stderr, "vmp3: a record cut short or unknown at %lu\n", (unsigned long)i);
            break;
        }
    }
    fprintf(stderr, "AUDIO %lu blocks, %lu samples, %.2f s\n", blocks, ns, ns * 100.0 / hz);
    fseek(f, 4, SEEK_SET);
    put32(f, 36 + ns * 2);
    fseek(f, 40, SEEK_SET);
    put32(f, ns * 2);
    fclose(f);
    return 0;
}

static int pcm(const char *in, const char *out)
{
    size_t n, i = 0;
    uint8_t *b = slurp(in, &n);
    static mp3dec_t d;
    int16_t x[MINIMP3_MAX_SAMPLES_PER_FRAME];
    FILE *f;
    int hz = 0;
    long frames = 0;
    if (!b)
        return 1;
    f = fopen(out, "wb");
    if (!f)
        return 1;
    mp3dec_init(&d);
    while (i < n) {
        mp3dec_frame_info_t fi;
        int ns = mp3dec_decode_frame(&d, b + i, (int)(n - i), x, &fi), k;
        if (fi.frame_bytes <= 0)
            break;
        i += (size_t)fi.frame_bytes;
        if (ns <= 0)
            continue;
        ++frames;
        hz = fi.hz;
        for (k = 0; k < ns; ++k) {
            int v = fi.channels == 2 ? (x[2 * k] + x[2 * k + 1]) >> 1 : x[k];
            fputc(v & 255, f);
            fputc(v >> 8 & 255, f);
        }
    }
    fclose(f);
    printf("%d %ld\n", hz, frames);
    return 0;
}

static int resample(const char *in, unsigned long hz, unsigned vrate, const char *out)
{
    size_t n, i;
    uint8_t *b = slurp(in, &n);
    int16_t *x, y[4096];
    vm_rs *r;
    FILE *f;
    if (!b)
        return 1;
    x = malloc(n + 2);
    for (i = 0; i < n / 2; ++i)
        x[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8);
    r = vm_rs_new(hz, vrate);
    f = fopen(out, "wb");
    if (!r || !f)
        return 1;
    for (i = 0; i < n / 2;) {
        size_t k = n / 2 - i < 1000 ? n / 2 - i : 1000, m, j;
        m = vm_rs_run(r, x + i, k, y, 4096);
        for (j = 0; j < m; ++j) {
            fputc(y[j] & 255, f);
            fputc(y[j] >> 8 & 255, f);
        }
        i += k;
    }
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    vm_params p;
    memset(&p, 0, sizeof p);
    if (argc >= 2 && !strcmp(argv[1], "info")) {
        printf("%s\n", VM_MODEM_IDENT);
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "play"))
        return play(argv[2], argv[3]);
    if (argc >= 4 && !strcmp(argv[1], "pcm"))
        return pcm(argv[2], argv[3]);
    if (argc >= 6 && !strcmp(argv[1], "resample"))
        return resample(argv[2], strtoul(argv[3], NULL, 10), (unsigned)atoi(argv[4]), argv[5]);
    if (argc >= 3 && !strcmp(argv[1], "playlist")) {
        size_t n;
        uint8_t *b = slurp(argv[2], &n);
        char url[VM_URLMAX + 1];
        int k = b ? vm_playlist_kind(argc > 3 ? argv[3] : "", b, n) : 0;
        if (k && k != 3 && !vm_playlist_url(k, b, n, url, sizeof url))
            printf("%d %s\n", k, url);
        else
            printf("%d none\n", k);
        return 0;
    }
    if (argc >= 4 && (!strcmp(argv[1], "convert") || !strcmp(argv[1], "fetch"))) {
        int i, r;
        long metaint = 0;
        const char *name = NULL, *ctype = "audio/mpeg";
        unsigned http = 200;
        if (vm_parse_params(argv[3], &p)) {
            fprintf(stderr, "vmp3: bad parameters %s\n", argv[3]);
            return 2;
        }
        out_hz = vm_out_centihz(p.vrate) / 100.0;
        blk_n = (int)vm_block_samples(p.fmt);
        for (i = 4; i + 1 < argc; i += 2) {
            if (!strcmp(argv[i], "-m"))
                metaint = atol(argv[i + 1]);
            else if (!strcmp(argv[i], "-n"))
                name = argv[i + 1];
            else if (!strcmp(argv[i], "-c"))
                ctype = argv[i + 1];
            else if (!strcmp(argv[i], "-s"))
                http = (unsigned)atoi(argv[i + 1]);
            else if (!strcmp(argv[i], "-l"))
                logf_ = fopen(argv[i + 1], "a");
            else if (!strcmp(argv[i], "-t"))
                secs_max = atof(argv[i + 1]);
        }
        p.cancel = (volatile int *)&stop_;
        signal(SIGTERM, on_term);
        signal(SIGINT, on_term);
        signal(SIGPIPE, SIG_IGN);
        if (!strcmp(argv[1], "convert")) {
            size_t n, k;
            uint8_t *b = slurp(argv[2], &n);
            vm_dec *d;
            if (!b) {
                fprintf(stderr, "vmp3: %s?\n", argv[2]);
                return 1;
            }
            d = vm_new(&p, to_stdout, NULL);
            r = vm_begin(d, http, metaint, name, ctype);
            for (k = 0; !r && k < n; k += 1000)
                r = vm_data(d, b + k, n - k < 1000 ? n - k : 1000);
            vm_end(d, r);
            fprintf(stderr, "vmp3: status %d, %ld frames, peak %lu bytes\n", r, vm_frames, (unsigned long)vm_peak);
            vm_free(d);
            return 0;
        } else {
            static const vm_net net = { n_dial, n_send, n_recv, n_hang, n_pause, n_log };
            r = vm_play_url(argv[2], &p, &net, NULL, to_stdout, NULL);
            fprintf(stderr, "vmp3: status %d, %ld frames, peak %lu bytes\n", r, vm_frames, (unsigned long)vm_peak);
            return 0;
        }
    }
    fprintf(stderr, "usage: vmp3 info | convert FILE PARAMS [-m METAINT] [-n NAME] [-c TYPE] [-s HTTP]\n"
            "       | fetch URL PARAMS [-l LOG] [-t SECONDS] | play REPLY OUT.wav | pcm FILE OUT.raw\n"
            "       | resample IN.raw HZ VRATE OUT.raw | playlist FILE [TYPE]\n");
    return 2;
}
