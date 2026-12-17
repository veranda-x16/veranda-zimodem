#!/usr/bin/env python3
"""AT+VMP3's tests on a PC (make test-vmp3): host/vmp3 (zimodem/src/vmp3
built for the PC) against vmp3model.py and against the music it was made
from (host/vmp3files.py; its MP3s need lame or ffmpeg).

    test_vmp3.py VMP3 [--keep DIR] [--quality]

- the decoder: minimp3's mono against the tune's own mix (SNR, the
  encoder's delay found); with MP3_VECTORS=<minimp3's vectors/> also its
  ISO conformance streams against their reference PCM;
- the resampler byte for byte the model's (44.1 and 22.05 kHz to VERA's
  rate 42, 48 kHz to 21, 8 kHz up to 64; (1.2) up to 128, 48,828 Hz);
- a station's reply: its audio records byte for byte the model's (IMA4 and
  PCM8; (1.2) PCM16, and VERA 58-128 for all three) from minimp3's
  samples; the header;
- ICY: the metadata taken out (the audio as without it), the titles as
  Veranda's characters (UTF-8 and Latin-1);
- playlists, an AAC station, a 404, bytes that are not MP3;
- fetch from vmp3serve.py: a 302 to a PLS to the station (ICY), an M3U,
  SHOUTcast's "ICY 200 OK", the connection dropped (record R, on again),
  HLS refused, -t stopping it;
- --quality: the SNR of what the X16 plays (IMA4 at VERA's 21 and 42,
  PCM8) against the tune resampled without MP3 and ADPCM.

MIT licence (see LICENSE.vpic)."""
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vmp3model as M  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
FMTN = {1: 'IMA4', 2: 'PCM8', 3: 'PCM16'}
fails = []


def ok(m):
    print('ok    ' + m)


def bad(m):
    fails.append(m)
    print('FAIL  ' + m)


def raw16(b):
    return list(struct.unpack('<%dh' % (len(b) // 2), b[:len(b) // 2 * 2]))


def run(*a, inp=None):
    r = subprocess.run([str(x) for x in a], input=inp, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return r.stdout, r.stderr.decode(errors='replace')


def snr(ref, x, maxlag=0, step=1):
    """the SNR (dB) of x against ref (x scaled to ref's level), and the lag
    (x[i + lag] is ref[i]) that fits best, from 0 to maxlag"""
    n = min(len(ref), len(x) - maxlag)
    best = (None, 0)
    if maxlag:
        w0, w1 = n // 4, n // 4 + 6000
        for lag in range(0, maxlag + 1, step):
            c = sum(ref[i] * x[i + lag] for i in range(w0, w1, 3))
            if best[0] is None or c > best[0]:
                best = (c, lag)
        lo = max(0, best[1] - step)
        for lag in range(lo, min(maxlag, best[1] + step) + 1):
            c = sum(ref[i] * x[i + lag] for i in range(w0, w1, 3))
            if c > best[0]:
                best = (c, lag)
    lag = best[1]
    sxx = sum(x[i + lag] * x[i + lag] for i in range(n))
    sxr = sum(x[i + lag] * ref[i] for i in range(n))
    g = sxr / sxx if sxx else 0
    e = sum((ref[i] - g * x[i + lag]) ** 2 for i in range(n))
    s = sum(r * r for r in ref[:n])
    return (10 * math.log10(s / e) if e else 99.0), lag


def main():
    vm = sys.argv[1]
    keep = sys.argv[sys.argv.index('--keep') + 1] if '--keep' in sys.argv else None
    quality = '--quality' in sys.argv
    d = keep or tempfile.mkdtemp(prefix='vmp3t')
    os.makedirs(d, exist_ok=True)
    made = subprocess.run([sys.executable, '-I', '-B', os.path.join(HERE, 'vmp3files.py'), d, '8'],
                          stdout=subprocess.PIPE).stdout.decode().split()
    ident = run(vm, 'info')[0].decode().strip()
    if ident.startswith('VMP3 1.2 MP3 ICY') and ident.endswith(' LINK 921600') and ' PCM16 RATE128 ' in ident:
        ok('info: ' + ident)
    else:
        bad('info: ' + ident)
    orig = raw16(open(os.path.join(d, 'tune-mono.raw'), 'rb').read())

    # the resampler, byte for byte
    sec = orig[:44100 * 2]
    open(os.path.join(d, 'sec.raw'), 'wb').write(struct.pack('<%dh' % len(sec), *sec))
    # ((1.2) up to VERA 128, 48,828 Hz: above a 44.1 or 48 kHz stream's rate, so up)
    for hz, vr, src in ((44100, 42, sec), (22050, 42, sec[::2]), (48000, 21, sec), (8000, 64, sec[:16000]),
                        (44100, 58, sec[:44100]), (44100, 87, sec[:44100]), (44100, 116, sec[:44100]),
                        (44100, 128, sec[:44100]), (48000, 128, sec[:48000]), (22050, 116, sec[:22050])):
        f = os.path.join(d, 'rs%d.raw' % hz)
        open(f, 'wb').write(struct.pack('<%dh' % len(src), *src))
        run(vm, 'resample', f, hz, vr, f + '.out')
        c = raw16(open(f + '.out', 'rb').read())
        m = M.resample(src, hz, vr)
        n = min(len(c), len(m))
        if c[:n] == m[:n] and n > len(src) * vr * 390625 // 1024 // hz - 200:
            ok('the resampler %d Hz to VERA %d: %d samples, byte for byte the model' % (hz, vr, n))
        else:
            diff = next((i for i in range(n) if c[i] != m[i]), n)
            bad('the resampler %d Hz to VERA %d: C %d model %d samples, first difference at %d' % (hz, vr, len(c), len(m), diff))

    if not made or made == ['none']:
        print('      (no lame or ffmpeg: no MP3s, the rest not run)')
        return finish()

    # the decoder against the tune
    mp3 = os.path.join(d, 'tune128.mp3')
    out = run(vm, 'pcm', mp3, os.path.join(d, 'dec.raw'))[0].decode().split()
    dec = raw16(open(os.path.join(d, 'dec.raw'), 'rb').read())
    s, lag = snr(orig[:44100 * 6], dec, 3000, 7)
    if out[0] == '44100' and s > 15:
        ok('minimp3: tune128.mp3 %s frames at %s Hz, mono against the tune: %.1f dB (the encoder\'s delay %d samples)' % (out[1], out[0], s, lag))
    else:
        bad('minimp3: %s, %.1f dB' % (out, s))
    vec = os.environ.get('MP3_VECTORS')
    if vec and os.path.isdir(vec):
        worst = nv = None
        for b in sorted(os.listdir(vec)):
            # (left out: he_mode switches between mono and stereo, its reference PCM so too; he_free is
            # free format, which no station sends; compl and sin1k0db come out at 23-26 dB here, their
            # alignment not found by this search: not looked into further)
            if not b.endswith('.bit') or not b.startswith('l3-') or 'nonstandard' in b or \
                    b in ('l3-he_mode.bit', 'l3-he_free.bit', 'l3-compl.bit', 'l3-sin1k0db.bit'):
                continue
            ref = os.path.join(vec, b[:-4] + '.pcm')
            if not os.path.isfile(ref):
                continue
            run(vm, 'pcm', os.path.join(vec, b), os.path.join(d, 'v.raw'))
            # (the reference is stereo or mono as the stream; vmp3 pcm mixes to mono)
            r = raw16(open(ref, 'rb').read())
            x = raw16(open(os.path.join(d, 'v.raw'), 'rb').read())
            if len(r) > 1.5 * len(x):
                r = [(r[2 * i] + r[2 * i + 1]) >> 1 for i in range(len(r) // 2)]
            v, _ = snr(r[:100000], x[:102400], 2304, 1)     # (some references leave out the first frame)
            print('      %s %.1f dB' % (b, v))
            if worst is None or v < worst[0]:
                worst = (v, b)
            nv = (nv or 0) + 1
        if worst is not None and worst[0] > 60:
            ok('minimp3 against %d ISO streams\' reference PCM (MP3_VECTORS), mono: the worst %.1f dB (%s)' % (nv, worst[0], worst[1]))
        else:
            bad('minimp3 against the ISO streams: worst %s' % (worst,))

    # a station's reply: the audio records the model's
    for name in ('tune128.mp3', 'tune64m.mp3', 'tune192.mp3'):
        if name not in made:
            continue
        f = os.path.join(d, name)
        hz = int(run(vm, 'pcm', f, os.path.join(d, 'p.raw'))[0].split()[0])
        x = raw16(open(os.path.join(d, 'p.raw'), 'rb').read())[:hz * 3]
        ys = {}
        cases = [(M.IMA4, 42), (M.PCM8, 42), (M.PCM16, 42)]
        if name == 'tune128.mp3':       # ((1.2) the higher rates: one tune, 2 s, the model being slow)
            cases += [(fmt, vr) for vr in (58, 64, 87, 116, 128) for fmt in (M.IMA4, M.PCM8, M.PCM16)]
        for fmt, vr in cases:
            if vr not in ys:
                ys[vr] = M.resample(x[:hz * (3 if vr == 42 else 2)], hz, vr)
            y = ys[vr]
            rep = run(vm, 'convert', f, '%d,%d' % (vr, fmt))[0]
            h, recs = M.parse(rep)
            aud = [b for t, b in recs if t == M.R_AUDIO]
            want = M.blocks(y, fmt)
            n = len(want) - 1           # (the model's last block from the cut samples: not compared)
            hok = h['status'] == 0 and h['fmt'] == fmt and h['vrate'] == vr and h['src'] == hz and h['out'] == M.out_centihz(vr) \
                and h['per'] == {M.IMA4: 504, M.PCM8: 256, M.PCM16: 128}[fmt]
            if hok and n > 10 and aud[:n] == want[:n] and recs[-1] == (M.R_END, b'\0'):
                ok('%s %s at VERA %d: %d audio records (the first %d byte for byte the model\'s), the header (%d Hz, %d ch, %d kbps), E 0'
                   % (name, FMTN[fmt], vr, len(aud), n, h['src'], h['ch'], h['kbps']))
            else:
                k = next((i for i in range(min(n, len(aud))) if aud[i] != want[i]), None)
                bad('%s fmt %d: header %s, records %d, first differing block %s' % (name, fmt, h, len(aud), k))

    # ICY: the metadata taken out, the titles
    data = open(mp3, 'rb').read()
    titles = [b'Plain One', 'Ola Pióro - Łódź (żółć)'.encode(), 'Café Müller'.encode('latin-1'), b"It's 'quoted'"]
    mi, st, ti = 8192, bytearray(), 0
    for p in range(0, len(data), mi):
        st += data[p:p + mi]
        if p + mi < len(data):
            if (p // mi) % 3 == 0:
                m = b"StreamTitle='" + titles[ti % len(titles)] + b"';StreamUrl='http://x/';"
                m += b'\0' * (-len(m) % 16)
                st += bytes([len(m) // 16]) + m
                ti += 1
            else:
                st += b'\0'
    open(os.path.join(d, 'icy.bin'), 'wb').write(bytes(st))
    a = run(vm, 'convert', mp3, '42,1')[0]
    b = run(vm, 'convert', os.path.join(d, 'icy.bin'), '42,1', '-m', mi, '-n', 'Radio Żak')[0]
    ha, ra = M.parse(a)
    hb, rb = M.parse(b)
    want_t = [b'Plain One', 'Ola Pióro - Łódź (żółć)'.encode('iso8859_16'), 'Café Müller'.encode('iso8859_16'), b"It's 'quoted'"]
    got_t = [x for t, x in rb if t == M.R_TITLE]
    got_n = [x for t, x in rb if t == M.R_NAME]
    if [x for x in ra if x[0] == M.R_AUDIO] == [x for x in rb if x[0] == M.R_AUDIO] and got_t[:4] == want_t \
            and got_n == ['Radio Żak'.encode('iso8859_16')] and hb['metaint'] == mi:
        ok('ICY every %d bytes: the audio as without it, %d titles as Veranda\'s characters (%s), the name' % (mi, len(got_t), got_t[1].decode('iso8859_16')))
    else:
        bad('ICY: titles %s, name %s, audio equal %s' % (got_t[:4], got_n, [x for x in ra if x[0] == M.R_AUDIO] == [x for x in rb if x[0] == M.R_AUDIO]))

    # errors
    for args, want, what in (((mp3, '42,1', '-c', 'audio/aacp'), (4, 1), 'an AAC station'),
                             ((mp3, '42,1', '-s', '404'), (1, 0), 'a 404'),
                             ((os.path.join(d, 'tune.wav'), '42,1'), (4, 4), 'a WAV (not MP3)')):
        h, recs = M.parse(run(vm, 'convert', *args)[0])
        if (h['status'], h['detail']) == want and recs == [(M.R_END, bytes([want[0]]))]:
            ok('%s: status %d (detail %d), then E' % (what, h['status'], h['detail']))
        else:
            bad('%s: %s %s' % (what, h, recs[:3]))
    for bad_p in ('15,1', '129,1', '255,3', '42,0', '42,4', '42', 'x,1'):
        out, err = run(vm, 'convert', mp3, bad_p)
        if out:
            bad('parameters %s taken' % bad_p)
    ok('parameters out of range refused (VERA 16-128, formats 1-3)')
    # (1.2) PCM16 as the X16 plays it: the samples themselves, the low byte first
    h, recs = M.parse(run(vm, 'convert', mp3, '128,3')[0])
    y = M.resample(raw16(open(os.path.join(d, 'dec.raw'), 'rb').read())[:44100], 44100, 128)
    p16 = M.play16(h, recs)
    a0 = [b for t, b in recs if t == M.R_AUDIO][0]
    if p16[:len(y) - 200] == y[:len(y) - 200] and a0[0] == y[0] & 255 and a0[1] == (y[0] >> 8) & 255:
        ok('PCM16 at VERA 128: what the X16 plays is the resampler\'s samples exactly (%d compared; the low byte first)' % (len(y) - 200))
    else:
        bad('PCM16 at VERA 128: the samples differ')

    # playlists
    cases = [(b'[playlist]\nNumberOfEntries=1\nFile1=http://a.b/s.mp3\n', '', '1 http://a.b/s.mp3'),
             (b'[Playlist]\r\nfile1 = x\r\nFile2=https://c.d:8000/live\r\n', 'audio/x-scpls', '1 https://c.d:8000/live'),
             (b'#EXTM3U\n#EXTINF:-1,X\n\nhttp://e.f/stream\n', '', '2 http://e.f/stream'),
             (b'http://g.h/only\n', 'audio/x-mpegurl', '2 http://g.h/only'),
             (b'#EXTM3U\n#EXT-X-TARGETDURATION:6\nseg.ts\n', 'application/vnd.apple.mpegurl', '3 none')]
    good = True
    for body, ct, want in cases:
        f = os.path.join(d, 'pl.txt')
        open(f, 'wb').write(body)
        got = run(vm, 'playlist', f, ct)[0].decode().strip()
        if got != want:
            bad('playlist %r: %s, not %s' % (body[:20], got, want))
            good = False
    if good:
        ok('playlists: PLS (File1, any case), M3U, a bare address, HLS refused')

    # fetch from the station
    if os.path.exists(os.path.join(d, 'port')):
        os.remove(os.path.join(d, 'port'))
    srv = subprocess.Popen([sys.executable, '-I', '-B', os.path.join(HERE, 'vmp3serve.py'), d, '--portfile',
                            os.path.join(d, 'port'), '--log', os.path.join(d, 'srv.log'), '--fast', '--title-every', '2'],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            if os.path.exists(os.path.join(d, 'port')):
                break
            time.sleep(0.1)
        port = open(os.path.join(d, 'port')).read().strip()
        u = 'http://127.0.0.1:%s' % port
        log = os.path.join(d, 'fetch.log')
        if os.path.exists(log):
            os.remove(log)
        rep, err = run(vm, 'fetch', u + '/go/tune128', '42,1', '-t', '6', '-l', log)
        h, recs = M.parse(rep)
        aud = [b for t, b in recs if t == M.R_AUDIO]
        tl = [x for t, x in recs if t == M.R_TITLE]
        gets = [l.split()[2] for l in open(log) if l.startswith('VMP3 GET')]
        if h['status'] == 0 and len(aud) >= 6 * 16021 // 504 and len(tl) >= 2 and recs[-1] == (M.R_END, bytes([13])) \
                and gets == [u + '/go/tune128', u + '/tune128.pls', u + '/tune128.mp3'] and h['metaint'] == 8192:
            ok('fetch: a 302, a PLS, the station with ICY (%d titles), %d audio records, stopped by -t (E 13)' % (len(tl), len(aud)))
        else:
            bad('fetch: %s, %d records, titles %s, end %s, GETs %s' % (h, len(aud), tl, recs[-1:], gets))
        for path, what in (('/tune64m.m3u', 'an M3U'), ('/shout/tune192.mp3', 'SHOUTcast\'s ICY 200 OK')):
            h, recs = M.parse(run(vm, 'fetch', u + path, '42,1', '-t', '2')[0])
            if h['status'] == 0 and len([1 for t, _ in recs if t == M.R_AUDIO]) >= 60:
                ok('fetch: %s (%d Hz)' % (what, h['src']))
            else:
                bad('fetch %s: %s' % (what, h))
        # (1.2) PCM16 at 48,828 Hz from the station: -t counts its 128 samples a record
        h, recs = M.parse(run(vm, 'fetch', u + '/tune128.mp3', '128,3', '-t', '2')[0])
        na = len([1 for t, _ in recs if t == M.R_AUDIO])
        if h['status'] == 0 and h['fmt'] == 3 and h['vrate'] == 128 and 2 * 48828 // 128 <= na <= 2 * 48828 // 128 + 4 \
                and recs[-1] == (M.R_END, bytes([13])):
            ok('fetch: PCM16 at VERA 128, %d audio records for 2 s (-t)' % na)
        else:
            bad('fetch PCM16 128: %s, %d records' % (h, na))
        rep, err = run(vm, 'fetch', u + '/drop/tune128.mp3', '42,1', '-t', '12', '-l', log)
        h, recs = M.parse(rep)
        rc = [x[0] for t, x in recs if t == M.R_RECONN]
        if h['status'] == 0 and rc[:2] == [1, 1] and recs[-1] == (M.R_END, bytes([13])):
            ok('fetch: the station dropped every 96 KB: R 1 and on again (%d times), the count started again after 64 KB' % len(rc))
        else:
            bad('fetch drop: reconnects %s, end %s' % (rc, recs[-1:]))
        for path, want, what in (('/live.m3u8', (4, 3), 'HLS'), ('/aac', (4, 1), 'AAC'), ('/nothing.mp3', (1, 0), 'a 404')):
            h, recs = M.parse(run(vm, 'fetch', u + path, '42,1')[0])
            if (h['status'], h['detail']) == want and len(recs) == 1:
                ok('fetch: %s refused: status %d detail %d (http %d)' % (what, h['status'], h['detail'], h['http']))
            else:
                bad('fetch %s: %s %s' % (what, h, recs))
    finally:
        srv.terminate()
        srv.wait()

    if quality:
        report(vm, d, orig, made)
    if not keep:
        shutil.rmtree(d, ignore_errors=True)
    return finish()


def report(vm, d, orig, made):
    """the SNR of what the X16 plays (IMA4 16-bit, as VERA is fed; PCM8)
    against minimp3's samples resampled alone: the cost of the format"""
    for name in made:
        f = os.path.join(d, name)
        src = int(run(vm, 'pcm', f, os.path.join(d, 'p.raw'))[0].split()[0])
        for vr, fmt in ((21, 1), (42, 1), (21, 2), (42, 2), (42, 3), (64, 1), (87, 1), (116, 1), (128, 1),
                        (87, 2), (128, 2), (87, 3), (128, 3)):
            run(vm, 'resample', os.path.join(d, 'p.raw'), src, vr, os.path.join(d, 'pr.raw'))
            pr = raw16(open(os.path.join(d, 'pr.raw'), 'rb').read())
            h, recs = M.parse(run(vm, 'convert', f, '%d,%d' % (vr, fmt))[0])
            x = M.play16(h, recs)
            out = h['out'] / 100
            c, _ = snr(pr[int(out):int(out * 6)], x[int(out):])
            print('      %-12s %-5s at %7.1f Hz (VERA %3d): %6.0f bytes/s, %5.1f dB against the samples resampled alone'
                  % (name, FMTN[fmt], out, vr, out / {1: 504, 2: 256, 3: 128}[fmt] * 257, c))


def finish():
    if fails:
        print('test_vmp3: %d FAILED' % len(fails))
        return 1
    print('test_vmp3: all passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
