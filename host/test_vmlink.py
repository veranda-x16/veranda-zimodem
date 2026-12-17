#!/usr/bin/env python3
"""AT+VMP3's fast link on a PC (make test-vmp3 runs it): the firmware's own
zimodem/src/vmp3/vmlink.c (vmlink.so, through ctypes) asked by a small X16
in Python over a line that loses, cuts and damages frames both ways. The
reply must come out byte for byte, once.

    test_vmlink.py VMLINK.SO

MIT licence (see LICENSE.vpic)."""
import ctypes as C
import random
import struct
import sys
import zlib

fails = []


def check(c, m):
    print(('ok    ' if c else 'FAIL  ') + m)
    if not c:
        fails.append(m)


def frame(t, seq, p=b''):
    b = bytes([ord(t), seq & 255, len(p) & 255, len(p) >> 8]) + p
    return b'V' + b + struct.pack('<I', zlib.crc32(b))


def unframe(b):
    """(type, seq, payload) or None (nothing whole)"""
    if len(b) < 9 or b[0] != 0x56:
        return None
    n = b[3] | b[4] << 8
    if len(b) < 9 + n or struct.unpack('<I', b[5 + n:9 + n])[0] != zlib.crc32(b[1:5 + n]):
        return None
    return chr(b[1]), b[2], b[5:5 + n]


class Link:
    def __init__(self, path, now=0):
        l = self.l = C.CDLL(path)
        l.vlh_new.restype = C.c_void_p
        l.vlh_url.restype = C.c_char_p
        for f in ('vlh_ready', 'vlh_feed', 'vlh_out', 'vlh_statesize'):
            getattr(l, f).restype = C.c_size_t
        self.now = now
        self.h = C.c_void_p(l.vlh_new(now))
        self.buf = C.create_string_buffer(4096)

    def put(self, b):
        self.l.vlh_serial(self.h, b, C.c_size_t(len(b)), self.now)
        n = self.l.vlh_out(self.h, self.buf, C.c_size_t(4096))
        return self.buf.raw[:n]

    def feed(self, b):
        return self.l.vlh_feed(self.h, b, C.c_size_t(len(b)))

    def poll(self):
        return self.l.vlh_poll(self.h, self.now)

    def stats(self):
        v = (C.c_uint32 * 5)()
        self.l.vlh_stats(self.h, v)
        return list(v)


def hello(url=b'http://a.b/live', rate=42, fmt=1, pay=512, ver=1):
    return bytes([ver, pay & 255, pay >> 8, rate, fmt]) + url


def need(vrate, fmt):
    """the reply's bytes a second at VERA's vrate in fmt (audio records: 257 bytes each)"""
    hz = 390625 * vrate / 1024
    return hz / {1: 504, 2: 256, 3: 128}[fmt] * 257


def capacity(so, baud, pay=1024, gap_ms=1.0, secs=4.0):
    """the reply's bytes a second the link carries with the modem always
    ahead (a full ring): the firmware's own frames, the X16 asking for pay
    bytes at a time, the line's 10 bits a byte both ways, gap_ms each way
    for the X16 and the modem to turn round (a guess: the real figure is
    the hardware's)"""
    k = Link(so)
    k.put(frame('H', 0, hello(pay=pay)))
    t = got = 0.0
    seq = 1
    blob = bytes(range(256)) * 64
    while t < secs:
        k.feed(blob)
        q = frame('G', seq, bytes([pay & 255, pay >> 8]))
        a = k.put(q)
        r = unframe(a)
        assert r and r[0] == 'd'
        got += len(r[2]) - 1
        t += (len(q) + len(a)) * 10 / baud + 2 * gap_ms / 1000
        seq += 1
    return got / t


def throughput(so):
    """(1.2) which rate and format the fast link carries: informative; the
    X16 chooses (the firmware refuses none of them)"""
    cap = {b: capacity(so, b) for b in (230400, 460800, 921600)}
    print('      the fast link with answers of 1,024 bytes, 1 ms each way to turn round: '
          + ', '.join('%d baud %.0f bytes/s' % (b, cap[b]) for b in sorted(cap)))
    print('      (no time at all to turn round, the line\'s own limit: '
          + ', '.join('%d baud %.0f bytes/s' % (b, capacity(so, b, gap_ms=0, secs=1)) for b in sorted(cap)) + ')')
    rows = []
    for vr in (21, 42, 58, 64, 87, 116, 128):
        for fmt, nm in ((1, 'IMA4'), (2, 'PCM8'), (3, 'PCM16')):
            n = need(vr, fmt)
            fit = [b for b in sorted(cap) if cap[b] >= n * 1.05]
            rows.append((vr, nm, n, fit))
            print('      VERA %3d (%7.1f Hz) %-5s %6.0f bytes/s: %s' % (vr, 390625 * vr / 1024, nm, n,
                  'fits %d baud and up (5%% to spare)' % fit[0] if fit else 'does not fit 921,600 baud'))
    f = {(vr, nm): fit for vr, nm, n, fit in rows}
    check(f[(42, 'IMA4')] and f[(42, 'IMA4')][0] <= 230400 and f[(128, 'IMA4')] and f[(128, 'PCM8')] == [921600]
          and not f[(128, 'PCM16')] and not f[(116, 'PCM16')] and f[(87, 'PCM16')] == [921600],
          'the link\'s room: IMA4 at 42 fits 230,400; PCM8 at 128 and PCM16 at 87 need 921,600; PCM16 at 116 and 128 fit nothing')


def main():
    so = sys.argv[1]
    # hello: the parameters, the URL
    k = Link(so)
    a = unframe(k.put(frame('H', 1, hello())))
    check(a == ('h', 1, b'\1\0\0\2') and k.l.vlh_url(k.h) == b'http://a.b/live' and k.l.vlh_vrate(k.h) == 42,
          'hello: the station begun at VERA 42, answers of 512 bytes')
    check(unframe(k.put(frame('H', 1, hello()))) == a and k.l.vlh_starts(k.h) == 1,
          'the same hello again: the same answer, the station begun once')
    print('      the session\'s memory: %d bytes' % k.l.vlh_statesize())
    # (1.2) VERA 16-128 and PCM16 (format 3) taken
    good = []
    for rate in (16, 21, 42, 58, 64, 65, 87, 116, 128):
        for fmt in (1, 2, 3):
            j = Link(so)
            a = unframe(j.put(frame('H', 1, hello(rate=rate, fmt=fmt))))
            good.append(a == ('h', 1, b'\1\0\0\2') and j.l.vlh_vrate(j.h) == rate and j.l.vlh_fmt(j.h) == fmt
                        and j.l.vlh_starts(j.h) == 1)
    check(all(good), 'hello taken (status 0): VERA 16, 21, 42, 58, 64, 65, 87, 116, 128 x IMA4, PCM8, PCM16')
    for h, what in ((hello(rate=15), 'rate 15'), (hello(rate=129), 'rate 129'), (hello(rate=255), 'rate 255'),
                    (hello(fmt=0), 'format 0'), (hello(fmt=4), 'format 4'),
                    (hello(url=b'x'), 'no address'), (hello(url=b'http://a\0b.c/'), 'a 0 in the address'), (hello(ver=9), 'version 9')):
        j = Link(so)
        a = unframe(j.put(frame('H', 1, h)))
        check(a is not None and a[0] == 'h' and a[2][1] == 9 and j.l.vlh_starts(j.h) == 0, 'hello refused (status 9): ' + what)

    # nothing ready, then some, then the end
    a = unframe(k.put(frame('G', 2, b'\0\2')))
    check(a == ('k', 2, b'\0'), 'nothing ready yet: k')
    k.feed(b'0123456789')
    check(unframe(k.put(frame('G', 3, b'\0\2'))) == ('d', 3, b'\x000123456789'), 'ten bytes ready: d with them')
    k.feed(b'x' * 2000)
    a = unframe(k.put(frame('G', 4, b'\0\2')))
    check(a[0] == 'd' and len(a[2]) == 512 and a[2][0] == (2000 - 511) >> 7, 'more ready than fits: 512 bytes of payload, %d x 128 left' % a[2][0])
    a = unframe(k.put(frame('G', 5, b'\0\0')))
    check(a[0] == 'k' and a[2][0] == 11, 'asked for none (paused): k, what waits')
    k.l.vlh_end(k.h)
    n = 0
    for s in range(6, 20):
        a = unframe(k.put(frame('G', s, b'\0\4')))
        if a[0] != 'd':
            break
        check(len(a[2]) <= 512, 'an answer longer than hello\'s limit is not sent') if s == 6 else None
        n += len(a[2]) - 1
    check(a[0] == 'e' and n == 2000 - 511, 'the end (e) only after every byte')
    check(unframe(k.put(frame('B', 99))) == ('b', 99, b'') and k.poll() == 1 and k.l.vlh_session(k.h) == 2, 'goodbye: b, the session over')

    # by itself: no hello 3 s; no frame 5 s
    k = Link(so, 1000)
    k.now = 3900
    r = [k.poll()]
    k.now = 4100
    check(r + [k.poll()] == [0, 1], 'no hello for 3 s: over')
    k = Link(so, 0xFFFFF000)                    # (millis() wrapping round on the way)
    k.put(frame('H', 1, hello()))
    k.now = (k.now + 4900) & 0xFFFFFFFF
    r = [k.poll()]
    k.put(frame('G', 2, b'\0\2'))
    k.now = (k.now + 4900) & 0xFFFFFFFF
    r.append(k.poll())
    k.put(b'noise \x56 and more' * 3)           # (bytes that are no frame do not keep it)
    k.now = (k.now + 200) & 0xFFFFFFFF
    r.append(k.poll())
    check(r == [0, 0, 1], 'no frame for 5 s: over, noise or not (the clock wrapping round)')

    # a bad line both ways
    for seed, loss, hurt, what in ((1, .0, .0, 'a good line'), (2, .1, .0, '10% of the frames lost'),
                                   (3, .0, .1, '10% damaged'), (4, .15, .15, '15% lost, 15% damaged'),
                                   (5, .3, .3, '30% lost, 30% damaged')):
        rnd = random.Random(seed)

        def line(b):
            if rnd.random() < loss:
                return b''
            if b and rnd.random() < hurt:
                b = bytearray(b)
                w = rnd.randrange(4)
                at = rnd.randrange(len(b))
                if w == 0:
                    b[at] ^= 1 << rnd.randrange(8)
                elif w == 1:
                    del b[at:at + rnd.randrange(1, 20)]         # (an overrun)
                elif w == 2:
                    b = b[:at]
                else:
                    b[at:at] = bytes(rnd.randrange(256) for _ in range(rnd.randrange(1, 5)))
                return bytes(b)
            return b
        data = bytes(rnd.randrange(256) for _ in range(120000))
        k = Link(so)
        fed = 0
        got = bytearray()
        seq = tries = worst = 0
        asks = [('H', hello())]
        typ, pay = asks[0]
        ended = False
        while not ended and tries < 200:
            fed += k.feed(data[fed:fed + rnd.randrange(0, 1500)])
            if fed == len(data):
                k.l.vlh_end(k.h)
            a = unframe(line(k.put(line(frame(typ, seq, pay)))))
            k.now += 12 if a else 260               # (the X16's wait for an answer)
            assert not k.poll()
            if a is None or a[1] != seq & 255:
                tries += 1
                worst = max(worst, tries)
                continue
            tries = 0
            if a[0] == 'd':
                got += a[2][1:]
            ended = a[0] == 'e'
            seq += 1
            typ, pay = 'G', b'\0\2'
        s = k.stats()
        check(ended and bytes(got) == data, '%s: %d bytes, each once (%d frames, %d bad, %d answered again, %d tries at worst)'
              % (what, len(got), s[0], s[1], s[2], worst))

    throughput(so)
    print('test_vmlink: %s' % ('all passed' if not fails else '%d FAILED' % len(fails)))
    return 1 if fails else 0


sys.exit(main())
