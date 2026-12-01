"""test_vchip: VCHIP's conversion (zimodem/src/vchip, built as host/vchip)
against its Python model (vchipmodel.py) byte for byte, the header's
fields, the timing, the pitch, the SN76489's mapping, the loops, the
errors, and a ZIP's track fetched by Range from vchipserve.py; songs one
after another in one process ("vchip session"): the requests the server
sees for each (a pack's cache, its next track fetched with the one before,
a changed file seen and asked again).

    python3 test_vchip.py path/to/vchip

MIT licence (see LICENSE.vpic)."""
import gzip
import math
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import vchipfiles  # noqa: E402
import vchipmodel as M  # noqa: E402

VC = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, 'vchip'))
fails = 0
checks = 0


def check(cond, what):
    global fails, checks
    checks += 1
    if not cond:
        fails += 1
        print('FAIL', what)


def run(*args):
    return subprocess.run([VC] + [str(a) for a in args], capture_output=True).stdout


def conv(path, prm, *extra):
    return run('convert', path, prm, *extra)


def stream_ticks(p):
    return p['end'][0] if p['end'] else None


T = tempfile.mkdtemp(prefix='vchip')
names = vchipfiles.write(T)
F = {n: os.path.join(T, n) for n in names}
DATA = {n: open(F[n], 'rb').read() for n in names}

# 1. the C byte for byte the model's
for n in names:
    for prm in ((5952, 1, 0), (5952, 2, 0), (6000, 3, 1), (1000, 1, 2), (24000, 2, 3), (12345, 1, 4)):
        ps = '%d,%d,%d' % prm
        c = conv(F[n], ps)
        m = M.convert(DATA[n], F[n], *prm)
        check(c == m, 'C == model: %s %s (%d, %d bytes)' % (n, ps, len(c), len(m)))

# 2. the header
p = M.parse(conv(F['ym4m.vgm'], '5952,2,0'))
check(p['status'] == 0 and p['kind'] == 1 and p['chips'] == 1, 'ym4m: status, kind VGM, chips YM2151')
check(p['ymclk'] == 4000000 and p['snclk'] == 0 and p['rate'] == 5952 and p['loops'] == 2, 'ym4m: clocks, rate')
check(p['tags'][:5] == [b'Veranda Test Tune', b'Radio Gate', b'Commander X16', b'\xa3ucja Pi\xf3ro', b'2026'],
      'ym4m: GD3 tags in ISO-8859-16 %r' % p['tags'])
check(p['tags'][5] == b'ym4m.vgm', 'ym4m: the file name tag')
check(stream_ticks(p) == p['ticks'], 'ym4m: the header\'s ticks are the stream\'s (%s, %d)' % (stream_ticks(p), p['ticks']))
intro, loop = 32 * (44100 // 8), 528 * (44100 // 8)
check(p['ticks'] == ((intro + 2 * loop) * 5952 + 2205000) // 4410000, 'ym4m: ticks with 2 loops')
check(p['loopt'] == (loop * 5952 + 2205000) // 4410000, 'ym4m: the loop\'s ticks')
check(len(p['loopmarks']) == 1 and p['loopmarks'][0] == ((intro + loop) * 5952 + 2205000) // 4410000,
      'ym4m: one loop mark at the end of the first pass %r' % p['loopmarks'])
check(p['end'][1] == 0 and p['rest'] == b'', 'ym4m: $80 0 ends it')
p3 = M.parse(conv(F['ym4m.vgm'], '5952,3,0'))
check(len(p3['loopmarks']) == 2, 'loops 3: two marks')
p1 = M.parse(conv(F['ym4m.vgm'], '5952,1,0'))
check(len(p1['loopmarks']) == 0 and p1['ticks'] == ((intro + loop) * 5952 + 2205000) // 4410000, 'loops 1: none')
pz = M.parse(conv(F['ym4m.vgz'], '5952,2,0'))
check(pz['kind'] == 2 and pz['events'] == p['events'], 'vgz: kind 2, the same events as the vgm')
# loops 0: for ever (the PC cuts it at 16 MB); its header as loops 1
b0 = conv(F['ym4m.vgm'], '5952,0,0')
p0 = M.parse(b0[:32 + 200])
check(p0['ticks'] == p1['ticks'] and len(b0) > 4 << 20, 'loops 0: on and on (%d bytes), its header once through' % len(b0))

# 3. the YM2151's rules
ev = p['events']
regs = [r for (_, k, r, v) in ev if k == 'Y']
check(not any(0x10 <= r <= 0x14 for r in regs), 'the timers dropped')
check(all(v & ~3 == 0 for (_, k, r, v) in ev if k == 'Y' and r == 0x1B), '$1B sent & 3')
check(regs.count(0x01) == 1, '$01 sent')
tl = [v for (_, k, r, v) in ev if k == 'Y' and r == 0x60 + 1 + 16]
check(len(tl) == 1, 'a value the register holds dropped ($71: %d writes)' % len(tl))
check(M.ym_delta(4000000) == 123 and M.ym_delta(3579545) == 0 and M.ym_delta(3579580) == 0, 'the pitch\'s delta')
for clk in (1000000, 3000000, 3579545, 3600000, 4000000, 4096000, 7159090, 8000000):
    d = M.ym_delta(clk)
    check(abs(d - 768 * math.log2(clk / 3579545)) <= 0.51, 'delta %d: %d' % (clk, d))
    check(int(run('convert', F['ym4m.vgm'], '5952,1,0') and d) == d, 'delta')


def kcl(kc, kf):
    code = kc & 15
    return ((kc >> 4) & 7) * 768 + (code - code // 4) * 64 + (kf >> 2)


# every KC/KF the source writes, corrected by +123 (from the stream's own pairs)
src = vchipfiles.ym_song()
okc = True
shadow_kc, shadow_kf = [0] * 8, [0] * 8
for (_, k, r, v) in ev:
    if k == 'Y' and 0x28 <= r < 0x30:
        shadow_kc[r - 0x28] = v
    if k == 'Y' and 0x30 <= r < 0x38:
        shadow_kf[r - 0x30] = v
check(kcl(shadow_kc[0], shadow_kf[0]) > 0, 'KC written')
# the bass's first note: MIDI 48 at 4 MHz written as KC 0x2e (C3 on the X16's chip) is 123/64 higher
first = [(r, v) for (_, k, r, v) in ev if k == 'Y' and r in (0x28, 0x30)][:2]
want = kcl(vchipfiles.kc(48), 0) + 123
check(kcl(first[0][1], first[1][1]) == want, 'the first KC corrected (+123): %r' % first)

# 4. the time: each key-on at round(sample x rate / 4,410,000)
def vgm_keyons(b):
    o = 0x34 + struct.unpack_from('<I', b, 0x34)[0]
    s, out = 0, []
    while b[o] != 0x66:
        c = b[o]
        if c == 0x54:
            if b[o + 1] == 0x08 and b[o + 2] & 0x78:
                out.append(s)
            o += 3
        elif c in (0x52, 0xA4):
            o += 3
        elif c == 0x61:
            s += b[o + 1] | b[o + 2] << 8
            o += 3
        elif c == 0x62:
            s += 735
            o += 1
        elif 0x70 <= c <= 0x7F:
            s += c - 0x6F
            o += 1
        else:
            raise ValueError(hex(c))
    return out


kon = [t for (t, k, r, v) in p1['events'] if k == 'Y' and r == 0x08 and v & 0x78]
want = [(s * 5952 + 2205000) // 4410000 for s in vgm_keyons(DATA['ym4m.vgm'])]
check(kon == want, 'every key-on at its tick (%d)' % len(want))
for rate in (6000, 24000):
    pr = M.parse(conv(F['ym4m.vgm'], '%d,1,0' % rate))
    k2 = [t for (t, k, r, v) in pr['events'] if k == 'Y' and r == 0x08 and v & 0x78]
    check(k2 == [(s * rate + 2205000) // 4410000 for s in vgm_keyons(DATA['ym4m.vgm'])], 'key-ons at rate %d' % rate)

# 5. SN76489 on the PSG
ps = M.parse(conv(F['sn.vgm'], '5952,1,0'))
check(ps['chips'] == 2 and ps['psgv'] == 4 and ps['snclk'] == 3579545 and ps['ymclk'] == 0, 'sn: chips, voices, clock')
pe = [(r, v) for (_, k, r, v) in ps['events'] if k == 'P']
check(all(r < 16 for r, v in pe), 'sn: voices 0-3 only')
vols = {v & 0x3F for r, v in pe if r % 4 == 2}
check(vols <= {63 - 4 * a for a in range(15)} | {0} and all(v & 0xC0 == 0xC0 for r, v in pe if r % 4 == 2),
      'sn: volumes 63 - 4 x attenuation, both sides %r' % sorted(vols))
check({v for r, v in pe if r == 3} == {0x3F} and {v for r, v in pe if r == 15} <= {0xC0, 7},
      'sn: tones square, the noise white or a narrow pulse')
# tone 0's first word: BASS[0] + 12 (MIDI 60)
n = max(1, min(1023, round(3579545 / (32 * 440 * 2 ** ((60 - 69) / 12)))))
w = round(3579545 * 32768 / (n * 390625))
w01 = [v for (r, v) in pe if r in (0, 1)]
check(any(w01[i:i + 2] == [w & 255, w >> 8] for i in range(len(w01) - 1)), 'sn: tone 0\'s word for MIDI 60 (%d)' % w)
check(w01[:2] == [293 & 255, 293 >> 8], 'sn: a voice\'s first word (N 0: 1024) %r' % w01[:2])

# 6. ZSM
pm = M.parse(conv(F['song.zsm'], '5952,2,0'))
check(pm['kind'] == 3 and pm['chips'] == 0x41 and pm['psgv'] == 4 and pm['ymclk'] == 3579545, 'zsm: kind, chips (PCM dropped), voices')
check(stream_ticks(pm) == pm['ticks'] and len(pm['loopmarks']) == 1, 'zsm: ticks, a loop mark')
p60 = M.parse(conv(F['song.zsm'], '6000,1,0'))
zev = []
zb = DATA['song.zsm']
i, T0 = 16, 0
while zb[i] != 0x80:
    c = zb[i]
    if c < 0x40:
        zev.append((T0, 'P', c, zb[i + 1]))
        i += 2
    elif c == 0x40:
        i += 2 + (zb[i + 1] & 0x3F)
    elif c < 0x80:
        for j in range(c & 0x3F):
            zev.append((T0, 'Y', zb[i + 1 + 2 * j], zb[i + 2 + 2 * j]))
        i += 1 + 2 * (c & 0x3F)
    else:
        T0 += c & 0x7F
        i += 1
check(p60['events'] == zev, 'zsm at its own 60 Hz: every write as it is, at its tick')

# 7. other chips, a second chip
po = M.parse(conv(F['other.vgm'], '5952,1,0'))
check(po['chips'] == 0x31 and po['loopt'] == 0 and not po['loopmarks'], 'other: chips $31, no loop')

# 8. ZIP (in memory)
for t, (kind, nm) in enumerate(((0x42, b'01 Opening.vgz'), (0x41, b'02 Caves.vgm'), (0x43, b'03 Song.zsm')), 1):
    pp = M.parse(conv(F['pack.zip'], '5952,1,%d' % t))
    check(pp['kind'] == kind and pp['track'] == t and pp['tracks'] == 3 and pp['tags'][5] == nm,
          'zip track %d: kind %02x, 3 tracks, its name %r' % (t, pp['kind'], pp['tags'][5:]))
check(M.parse(conv(F['pack.zip'], '5952,1,0'))['track'] == 1, 'zip track 0 is 1')
check(conv(F['pack.zip'], '5952,1,4')[3] == 8, 'zip track 4: status 8')

# 9. errors
bad = os.path.join(T, 'bad.bin')
open(bad, 'wb').write(b'hello, this is not music at all' * 4)
b = conv(bad, '5952,1,0')
check(b[3] == 4 and b[-2:] == b'\x80\x04' and len(b) == 34, 'not music: status 4, header and $80 4')
nochip = vchipfiles.Vgm()
nochip.d += bytes((0x52, 0x28, 0xF0))
nochip.wait(44100)
open(bad, 'wb').write(nochip.build(ymclk=0))
check(conv(bad, '5952,1,0')[3] == 5, 'no YM2151 or SN76489: status 5')
open(bad, 'wb').write(DATA['ym4m.vgz'][:500])
r = conv(bad, '5952,1,0')
check(r[3] == 6 or r[-2:] == b'\x80\x06', 'a gzip cut short: damaged (%d)' % r[3])
check(conv(F['ym4m.vgm'], '5952,1,0', '-m', 4096)[3:4] == b'\x03' and
      struct.unpack_from('<I', conv(F['ym4m.vgm'], '5952,1,0', '-m', 4096), 16)[0] == 4,
      'too large: status 3, the detail the KB held')
zb2 = bytearray(DATA['pack.zip'])
k = zb2.find(b'PK\1\2' + zb2[zb2.find(b'PK\1\2') + 4:zb2.find(b'PK\1\2') + 6])
# the second central entry (01 Opening.vgz) made method 12
cd = zb2.find(b'PK\1\2')
cd2 = zb2.find(b'PK\1\2', cd + 4)
struct.pack_into('<H', zb2, cd2 + 10, 12)
open(bad, 'wb').write(zb2)
check(conv(bad, '5952,1,1')[3] == 5, 'a ZIP entry of another method: status 5')
for bp in ('999,1,0', '24001,1,0', '5952,256,0', '5952,1,256', '5952,1', '5952,1,0,0', 'a,b,c'):
    check(subprocess.run([VC, 'convert', F['sn.vgm'], bp], capture_output=True).returncode == 2, 'bad params %s' % bp)
check(run('info').strip() == b'VCHIP 1.0 VGM VGZ ZSM ZIP YM2151 SN76489', 'the identify line')

# 10. fetched from a server: whole files, a ZIP's track by Range, without Range
# a ZIP whose central directory is not in its last 8 KB
big = os.path.join(T, 'big.zip')
with zipfile.ZipFile(big, 'w') as z:
    for i in range(160):
        z.writestr('many/%03d some quite long name for the central directory to grow.txt' % i, b'x')
    z.writestr('many/song.vgz', DATA['ym4m.vgz'])
    z.writestr('many/song2.zsm', DATA['song.zsm'], zipfile.ZIP_DEFLATED)


def serve(*extra):
    log = os.path.join(T, 'serve%d.log' % len(extra))
    if os.path.exists(log):
        os.remove(log)
    pr = subprocess.Popen([sys.executable, '-I', '-B', os.path.join(HERE, 'vchipserve.py'), T, '--log', log] + list(extra),
                          stdout=subprocess.PIPE, text=True)
    port = int(pr.stdout.readline())
    return pr, port, log


srv, port, log = serve()
try:
    base = 'http://127.0.0.1:%d/' % port
    for n in ('ym4m.vgm', 'ym4m.vgz', 'sn.vgm', 'song.zsm'):
        f = run('fetch', base + n, '5952,2,0')
        check(f == M.convert(DATA[n], base + n, 5952, 2, 0, http=200), 'fetch %s: the model\'s with HTTP 200' % n)
    open(log, 'w').close()
    for t in (1, 2, 3):
        f = run('fetch', base + 'pack.zip', '5952,1,%d' % t)
        check(f == M.convert(DATA['pack.zip'], 'pack.zip', 5952, 1, t, http=206), 'fetch pack.zip track %d by Range' % t)
    time.sleep(0.2)
    lines = open(log).read().splitlines()
    check(len(lines) == 6 and all('Range' not in ln and 'range=bytes=' in ln and '-> 206' in ln for ln in lines),
          'pack.zip: two requests a track, each a Range answered 206 %r' % lines)
    check(all('ua=VerandaRadio/1.0 (Commander X16; chip music by the modem)' in ln for ln in lines), 'the User-Agent')
    check(lines[0].split('range=')[1].startswith('bytes=-8192 '), 'first the ZIP\'s end')
    open(log, 'w').close()
    f = run('fetch', base + 'big.zip', '5952,1,1')
    check(f == M.convert(open(big, 'rb').read(), 'big.zip', 5952, 1, 1, http=206), 'big.zip: its central directory asked apart')
    time.sleep(0.2)
    lines = open(log).read().splitlines()
    check(len(lines) == 3, 'big.zip: the end, the central directory, the entry %r' % lines)
    f = run('fetch', base + 'big.zip', '5952,1,2')
    check(M.parse(f)['kind'] == 0x43 and M.parse(f)['tracks'] == 2, 'big.zip: a deflated ZSM entry')
    f = run('fetch', base + 'nothere.vgz', '5952,1,0')
    check(f[3] == 1 and struct.unpack_from('<H', f, 28)[0] == 404, 'not found: status 1, HTTP 404')
    f = run('fetch', base + 'nothere.zip', '5952,1,0')
    check(f[3] == 1 and struct.unpack_from('<H', f, 28)[0] == 404, 'a ZIP not found: status 1, HTTP 404')
    f = run('fetch', 'http://127.0.0.1:1/x.vgm', '5952,1,0')
    check(f[3] == 2, 'no server: status 2')
    f = run('fetch', base + 'pack.zip', '5952,1,9')
    check(f[3] == 8, 'pack.zip track 9: status 8')
finally:
    srv.terminate()
    srv.wait()

# a server that answers a suffix Range with the file's start (vgmrips.net's):
# the end asked again by its numbers
srv, port, log = serve('--badsuffix')
try:
    base = 'http://127.0.0.1:%d/' % port
    for t in (1, 2, 3):
        f = run('fetch', base + 'pack.zip', '5952,1,%d' % t)
        check(f == M.convert(DATA['pack.zip'], 'pack.zip', 5952, 1, t, http=206), 'bad suffix Range: pack.zip track %d' % t)
    f = run('fetch', base + 'big.zip', '5952,1,1')
    check(f == M.convert(open(big, 'rb').read(), 'big.zip', 5952, 1, 1, http=206), 'bad suffix Range: big.zip')
    time.sleep(0.2)
    lines = open(log).read().splitlines()
    check(any(re.search(r'range=bytes=[1-9]\d*-\d+ ', ln) for ln in lines), 'bad suffix Range: the end asked by its numbers %r' % lines[:4])
    f = run('fetch', base + 'pack.zip', '5952,1,9')
    check(f[3] == 8, 'bad suffix Range: track 9: status 8')
finally:
    srv.terminate()
    srv.wait()

srv, port, log = serve('--norange')
try:
    base = 'http://127.0.0.1:%d/' % port
    for t in (1, 3):
        f = run('fetch', base + 'pack.zip', '5952,1,%d' % t)
        want = bytearray(M.convert(DATA['pack.zip'], 'pack.zip', 5952, 1, t, http=200))
        want[26] = 0            # (walked: the tracks not known)
        check(f == bytes(want), 'no Range: pack.zip track %d walked from its start (tracks 0)' % t)
    f = run('fetch', base + 'pack.zip', '5952,1,7')
    check(f[3] == 8, 'no Range: track 7: status 8')
finally:
    srv.terminate()
    srv.wait()

# 11. one song after another (the modem's AT+VCHIP jobs, one process: "vchip
# session"): a pack's facts kept, its next track fetched with the one
# before; the requests the server sees counted per song
seq = os.path.join(T, 'seq.zip')


def make_seq(path, order):
    with zipfile.ZipFile(path, 'w') as z:
        for nm, src, how in order:
            z.writestr(nm, DATA[src], how)


SEQ = [('seq/01 One.vgz', 'ym4m.vgz', zipfile.ZIP_STORED), ('seq/02 Two.vgm', 'sn.vgm', zipfile.ZIP_DEFLATED),
       ('seq/03 Three.zsm', 'song.zsm', zipfile.ZIP_STORED), ('seq/notes.txt', 'other.vgm', zipfile.ZIP_STORED),
       ('seq/04 Four.vgm', 'other.vgm', zipfile.ZIP_DEFLATED), ('seq/05 Five.vgz', 'ym4m.vgz', zipfile.ZIP_STORED),
       ('seq/06 Six.vgm', 'sn.vgm', zipfile.ZIP_STORED)]
make_seq(seq, SEQ)


class Session:
    def __init__(self, log, *opts):
        self.log = log
        self.p = subprocess.Popen([VC, 'session'] + [str(o) for o in opts], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE)
        self.seen = len(open(log).read().splitlines()) if os.path.exists(log) else 0

    def play(self, url, prm):
        """the reply, and the requests the server saw for it"""
        self.p.stdin.write(('%s %s\n' % (url, prm)).encode())
        self.p.stdin.flush()
        n = struct.unpack('<I', self.p.stdout.read(4))[0]
        b = self.p.stdout.read(n)
        time.sleep(0.3)
        lines = open(self.log).read().splitlines()
        new = lines[self.seen:]
        self.seen = len(lines)
        return b, new

    def free(self):
        self.p.stdin.write(b'free\n')
        self.p.stdin.flush()

    def close(self):
        self.p.stdin.close()
        self.p.wait()


def want(path, t):
    return M.convert(open(path, 'rb').read(), os.path.basename(path), 5952, 1, t, http=206)


for mode, first in (((), 2), (('--badsuffix',), 3)):
    tag = mode[0] if mode else 'Range'
    make_seq(seq, SEQ)
    srv, port, log = serve(*mode)
    try:
        base = 'http://127.0.0.1:%d/' % port
        S = Session(log)
        got = []
        for t in (1, 2, 3, 4, 5):
            f, rq = S.play(base + 'seq.zip', '5952,1,%d' % t)
            check(f == want(seq, t), '%s: session, seq.zip track %d the model\'s' % (tag, t))
            got.append(len(rq))
        check(got == [first, 0, 1, 0, 1], '%s: tracks 1-5 in order: %d requests, then 0, 1, 0, 1 %r' % (tag, first, got))
        # random order: one request each (the next one's entry not used: let go)
        for t in (2, 6, 3):
            f, rq = S.play(base + 'seq.zip', '5952,1,%d' % t)
            check(f == want(seq, t) and len(rq) == 1, '%s: out of order, track %d: one request %r' % (tag, t, rq))
        f, rq = S.play(base + 'seq.zip', '5952,1,9')
        check(f[3] == 8 and len(rq) == first - 1,
              '%s: track 9 of 6: status 8, asked from the start (the pack may have grown) %r' % (tag, rq))
        # another URL: from the start; and back: from the start again
        f, rq = S.play(base + 'pack.zip', '5952,1,2')
        check(f == M.convert(DATA['pack.zip'], 'pack.zip', 5952, 1, 2, http=206) and len(rq) == first,
              '%s: another URL from its start (%d requests) %r' % (tag, first, rq))
        f, rq = S.play(base + 'seq.zip', '5952,1,2')
        check(f == want(seq, 2) and len(rq) == first, '%s: back to seq.zip: from its start %r' % (tag, rq))
        # a whole file between: the cache let go
        f, rq = S.play(base + 'sn.vgm', '5952,1,0')
        check(f == M.convert(DATA['sn.vgm'], base + 'sn.vgm', 5952, 1, 0, http=200) and len(rq) == 1, '%s: a VGM between' % tag)
        f, rq = S.play(base + 'seq.zip', '5952,1,1')
        check(f == want(seq, 1) and len(rq) == first, '%s: after a VGM, seq.zip from its start %r' % (tag, rq))
        # the file changed (another size): seen by the entry's Content-Range, asked again from the start
        make_seq(seq, list(reversed(SEQ)))
        f, rq = S.play(base + 'seq.zip', '5952,1,4')
        check(f == want(seq, 4) and len(rq) == 1 + first,
              '%s: the file changed: the stale request, then from the start (%d) %r' % (tag, 1 + first, rq))
        f, rq = S.play(base + 'seq.zip', '5952,1,5')
        check(f == want(seq, 5) and len(rq) == 0, '%s: the changed file\'s next track came with it' % tag)
        # the same size, its entries elsewhere: the local header not where the cache says
        SAME = [SEQ[1], SEQ[0]] + SEQ[2:]
        make_seq(seq, SAME)
        f, rq = S.play(base + 'seq.zip', '5952,1,1')
        check(f == want(seq, 1) and len(rq) == 1 + first,
              '%s: same size, moved entries: from the start %r' % (tag, rq))
        # the file gone: the error as before
        os.rename(seq, seq + '.away')
        f, rq = S.play(base + 'seq.zip', '5952,1,3')
        check(f[3] == 1 and struct.unpack_from('<H', f, 28)[0] == 404, '%s: the file gone: status 1, HTTP 404' % tag)
        os.rename(seq + '.away', seq)
        S.close()
        # the big pack: its central directory asked apart once
        S = Session(log)
        f, rq = S.play(base + 'big.zip', '5952,1,1')
        check(f == M.convert(open(big, 'rb').read(), 'big.zip', 5952, 1, 1, http=206) and len(rq) == first + 1,
              '%s: big.zip track 1: %d requests %r' % (tag, first + 1, rq))
        f, rq = S.play(base + 'big.zip', '5952,1,2')
        check(M.parse(f)['kind'] == 0x43 and len(rq) == 0, '%s: big.zip track 2: none %r' % (tag, rq))
        S.close()
        # a cache of nothing but the facts (-c 1): the end by its numbers and the entry
        make_seq(seq, SEQ)
        S = Session(log, '-c', 1)
        n = [len(S.play(base + 'seq.zip', '5952,1,%d' % t)[1]) for t in (1, 2)]
        check(n == [first, 2], '%s: -c 1: %d, then 2 requests %r' % (tag, first, n))
        f, rq = S.play(base + 'seq.zip', '5952,1,3')
        check(f == want(seq, 3) and all(re.search(r'range=bytes=\d+-\d+ ', ln) for ln in rq),
              '%s: -c 1: by numbers only %r' % (tag, rq))
        S.close()
        # little memory (-m): the next track not kept when this one's playing would not have it
        sz = max(i.compress_size for i in zipfile.ZipFile(seq).infolist())
        S = Session(log, '-m', sz + 2048)
        n = [len(S.play(base + 'seq.zip', '5952,1,%d' % t)[1]) for t in (2, 3)]
        check(n == [first, 1], '%s: -m %d: track 3 (%d bytes) not kept with 2 %r' % (tag, sz + 2048, sz, n))
        S.free()
        n = [len(S.play(base + 'seq.zip', '5952,1,%d' % t)[1]) for t in (3,)]
        check(n == [first], '%s: "free": from the start %r' % (tag, n))
        S.close()
    finally:
        srv.terminate()
        srv.wait()

# no Range: walked each time, the first request (Range answered 200) not asked again
srv, port, log = serve('--norange')
try:
    base = 'http://127.0.0.1:%d/' % port
    S = Session(log)
    for t, n in ((1, 2), (3, 1), (2, 1)):
        f, rq = S.play(base + 'seq.zip', '5952,1,%d' % t)
        w = bytearray(M.convert(open(seq, 'rb').read(), 'seq.zip', 5952, 1, t, http=200))
        w[26] = 0
        check(f == bytes(w) and len(rq) == n, 'no Range: session track %d walked, %d requests %r' % (t, n, rq))
    S.close()
finally:
    srv.terminate()
    srv.wait()

print('test_vchip: %d checks, %d failed' % (checks, fails))
sys.exit(1 if fails else 0)
