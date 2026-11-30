"""vchipmodel: the VCHIP conversion (zimodem/src/vchip/vchip.c, VCHIP.md)
written again in Python, step for step, so that host/test_vchip.py can
check the C gives the same bytes (and Veranda's gate radio can check the
writes the X16 makes against it).

    convert(data, name, rate, loops, track, http=0, filemax=112*1024) -> bytes
    parse(reply) -> dict: the header, the tags, and the stream as events
                    [(tick, 'Y'|'P', reg, val) ...], loop marks, the end

MIT licence (see LICENSE.vpic)."""
import struct
import zlib

OK, E_HTTP, E_NET, E_FILEBIG, E_FORMAT, E_NOCHIP, E_DAMAGED, E_NOMEM, E_NOTRACK, E_ARGS = 0, 1, 2, 3, 4, 5, 6, 7, 8, 9
E_TIMEOUT, E_CANCEL = 11, 13
K_VGM, K_VGZ, K_ZSM, K_ZIP = 1, 2, 3, 0x40
C_YM, C_SN, C_OTHER, C_SECOND, C_PCM = 1, 2, 0x10, 0x20, 0x40
FILEMAX = 112 * 1024
TAGMAX = 63
VERSION = 1

ISO16 = {c: 0xA0 + i for i, c in enumerate(bytes(range(0xA0, 0x100)).decode('iso8859_16'))}


def to_iso(c):
    if c < 0x20 or c == 0x7F:
        return 0x20
    if c < 0x7F:
        return c
    return ISO16.get(chr(c), 0x3F) if c < 0x110000 else 0x3F


def tag_add(t, c):
    if len(t) < TAGMAX:
        t.append(to_iso(c))


def tag_utf8(b):
    t = bytearray()
    i, n = 0, len(b)
    while i < n and b[i]:
        x = b[i]
        if x < 0x80:
            tag_add(t, x)
            i += 1
            continue
        if 0xC2 <= x <= 0xDF:
            k, c = 1, x & 0x1F
        elif 0xE0 <= x <= 0xEF:
            k, c = 2, x & 0x0F
        elif 0xF0 <= x <= 0xF4:
            k, c = 3, x & 0x07
        else:
            tag_add(t, 0x3F)
            i += 1
            continue
        if any(i + j >= n or (b[i + j] & 0xC0) != 0x80 for j in range(1, k + 1)):
            tag_add(t, 0x3F)
            i += 1
            continue
        for j in range(1, k + 1):
            c = c << 6 | (b[i + j] & 0x3F)
        tag_add(t, c)
        i += k + 1
    return bytes(t)


def url_name(url):
    e = len(url)
    for ch in '?#':
        k = url.find(ch)
        if k >= 0:
            e = min(e, k)
    s = url[:e]
    s = s[s.rfind('/') + 1:]
    out = bytearray()
    i = 0
    hexd = '0123456789abcdefABCDEF'
    while i < len(s) and len(out) < 256:
        if s[i] == '%' and i + 2 < len(s) and s[i + 1] in hexd and s[i + 2] in hexd:
            out.append(int(s[i + 1:i + 3], 16))
            i += 3
        else:
            out.append(ord(s[i]) & 0xFF)
            i += 1
    return tag_utf8(bytes(out))


def ym_delta(clock):
    if not clock:
        return 0
    r = (clock << 30) // 3579545
    if not r:
        return 0
    n = 0
    while r >= 1 << 31:
        r >>= 1
        n += 1
    while r < 1 << 30:
        r <<= 1
        n -= 1
    f = 0
    for _ in range(16):
        r = (r * r) >> 30
        f <<= 1
        if r >= 1 << 31:
            r >>= 1
            f |= 1
    return (768 * (n * 65536 + f) + 32768) >> 16


def gz_start(m):
    n = len(m)
    if n < 18 or m[0] != 0x1F or m[1] != 0x8B or m[2] != 8:
        return 0
    fl = m[3]
    o = 10
    if fl & 4:
        if o + 2 > n:
            return 0
        o += 2 + (m[o] | m[o + 1] << 8)
    if fl & 8:
        while o < n and m[o]:
            o += 1
        o += 1
    if fl & 16:
        while o < n and m[o]:
            o += 1
        o += 1
    if fl & 2:
        o += 2
    return o if o < n else 0


class Src:
    """the file's bytes as vchip.c's src_t gives them: -1 the end, -2 damaged"""

    def __init__(self, m, gz):
        if gz:
            d = zlib.decompressobj(-15)
            try:
                self.b = d.decompress(m[gz:])
                self.bad = not d.eof
            except zlib.error:
                self.b, self.bad = b'', True
        else:
            self.b, self.bad = m, False
        self.pos = 0

    def byte(self):
        if self.pos >= len(self.b):
            return -2 if self.bad else -1
        self.pos += 1
        return self.b[self.pos - 1]

    def read(self, n):
        out = bytearray()
        for _ in range(n):
            x = self.byte()
            if x < 0:
                return x
            out.append(x)
        return bytes(out)

    def skip_to(self, p):
        if p < self.pos:
            self.pos = 0
        while self.pos < p:
            x = self.byte()
            if x < 0:
                return x
        return 0


class Em:
    def __init__(self):
        self.o = bytearray()
        self.cur = 0
        self.want = 0
        self.grp = []
        self.hdr = False

    def group(self):
        if self.grp:
            self.o.append(0x40 | len(self.grp))
            for r, v in self.grp:
                self.o += bytes((r, v))
            self.grp = []

    def sync(self):
        if self.want > self.cur:
            d = self.want - self.cur
            self.group()
            while d > 127:
                self.o.append(0xFF)
                d -= 127
            self.o.append(0x80 | d)
            self.cur = self.want

    def ym(self, r, v):
        self.sync()
        self.grp.append((r, v))
        if len(self.grp) == 63:
            self.group()

    def psg(self, r, v):
        self.sync()
        self.group()
        self.o += bytes((r, v))

    def loop(self):
        self.sync()
        self.group()
        self.o += b'\x40\xc1L'

    def end(self, st):
        self.sync()
        self.group()
        self.o += bytes((0x80, st))
        return st


def header(rate, loops, status=0, kind=0, chips=0, ymclk=0, snclk=0, ticks=0, loopt=0, track=0, tracks=0, psgv=0,
           http=0, detail=0, tags=None):
    tb = b''
    if tags is not None and not status:
        tb = b''.join(t + b'\0' for t in tags)
    t = detail if status else min(ticks, 0xFFFFFFFF)
    return (b'VC' + bytes((VERSION, status, kind, chips)) + struct.pack('<IIHIIBBBBHH', ymclk, snclk, rate, t,
            min(loopt, 0xFFFFFFFF), loops, track, tracks, psgv, http, len(tb)) + tb)


def error_reply(rate, loops, status, http=0, detail=0):
    return header(rate, loops, status=status, http=http, detail=detail) + bytes((0x80, status))


class Conv:
    def __init__(self, rate, loops, em):
        self.rate, self.loops, self.e = rate, loops, em
        self.smp = 0
        self.zrate = 0
        self.dedupe = False
        self.delta = 0
        self.ys = [0] * 256
        self.ps = [0] * 64
        self.kc = [0] * 8
        self.kf = [0] * 8
        self.snclk = 0
        self.N = [0, 0, 0]
        self.att = [15] * 4
        self.noise = 0
        self.lch = 0
        self.lvol = 0
        self.ym_on = self.sn_on = False
        self.chips = 0
        self.psgv = 0
        self.sawym = self.sawsn = False

    def tick_of(self, s):
        if self.zrate:
            return (s * self.rate + self.zrate * 50) // (self.zrate * 100)
        return (s * self.rate + 2205000) // 4410000

    def at_now(self):
        self.e.want = self.tick_of(self.smp)

    def ym_out(self, r, v):
        if self.dedupe and r not in (1, 8, 0x19) and self.ys[r] == v:
            return
        self.ys[r] = v
        self.at_now()
        self.e.ym(r, v)

    def ym_write(self, r, v):
        if 0x10 <= r <= 0x14:
            return
        if r == 0x1B:
            v &= 3
        if self.delta and 0x28 <= r < 0x38:
            ch = r & 7
            if r < 0x30:
                self.kc[ch] = v
            else:
                self.kf[ch] = v
            code = self.kc[ch] & 15
            octv = (self.kc[ch] >> 4) & 7
            L = (octv * 12 + code - code // 4) * 64 + (self.kf[ch] >> 2) + self.delta
            L = max(0, min(6143, L))
            octv = L // 768
            idx = (L % 768) // 64
            self.ym_out(0x28 + ch, octv << 4 | (idx + idx // 3))
            self.ym_out(0x30 + ch, (L % 64) << 2 | (self.kf[ch] & 3))
            return
        self.ym_out(r, v)

    def psg_out(self, r, v):
        if self.dedupe and self.ps[r] == v:
            return
        self.ps[r] = v
        self.at_now()
        self.e.psg(r, v)

    def sn_word(self, n):
        if not n:
            n = 1024
        w = (self.snclk * 65536 + n * 390625) // (2 * n * 390625)
        return min(w, 65535)

    def sn_voice(self, v):
        vol = 0 if self.att[v] == 15 else 63 - 4 * self.att[v]
        if v < 3:
            w, wave = self.sn_word(self.N[v]), 0x3F
        else:
            rt = self.noise & 3
            w = self.sn_word(16 << rt if rt < 3 else self.N[2])
            if self.noise & 4:
                wave = 0xC0
            else:
                w >>= 4
                wave = 7
        self.psg_out(4 * v, w & 255)
        self.psg_out(4 * v + 1, w >> 8)
        self.psg_out(4 * v + 2, 0xC0 | vol)
        self.psg_out(4 * v + 3, wave)

    def sn_write(self, b):
        if b & 0x80:
            d = b & 15
            ch = (b >> 5) & 3
            self.lch, self.lvol = ch, (b >> 4) & 1
            if self.lvol:
                self.att[ch] = d
            elif ch < 3:
                self.N[ch] = (self.N[ch] & 0x3F0) | d
            else:
                self.noise = d & 7
        else:
            ch = self.lch
            if self.lvol:
                self.att[ch] = b & 15
            elif ch < 3:
                self.N[ch] = (self.N[ch] & 15) | (b & 0x3F) << 4
            else:
                self.noise = b & 7
        self.sn_voice(ch)
        if ch == 2 and (self.noise & 3) == 3:
            self.sn_voice(3)


DL9 = (4, 4, 5, 10, 1, 4)


def vgm_run(c, s, g, emit):
    while True:
        if not emit and g['loop'] and s.pos == g['loop'] and not g['loopok']:
            g['loopok'] = True
            g['sls'] = c.smp
        if g['gd3'] > g['data'] and s.pos >= g['gd3']:
            return 0
        b = s.byte()
        if b == -1:
            return 0
        if b < 0:
            return E_DAMAGED
        k = 0
        hi = b >> 4
        if hi == 3:
            k = 1
            c.chips |= C_SECOND if b in (0x30, 0x3F) else C_OTHER
        elif hi == 4:
            if b == 0x4F:
                k = 1
            else:
                k = 2
                c.chips |= C_OTHER
        elif hi == 5:
            if b == 0x50:
                d = s.byte()
                if d < 0:
                    return 0 if d == -1 else E_DAMAGED
                c.sawsn = True
                if emit and c.sn_on:
                    c.sn_write(d)
                continue
            if b == 0x54:
                a = s.read(2)
                if isinstance(a, int):
                    return 0 if a == -1 else E_DAMAGED
                c.sawym = True
                if emit and c.ym_on:
                    c.ym_write(a[0], a[1])
                continue
            k = 2
            c.chips |= C_OTHER
        elif hi == 6:
            if b == 0x61:
                a = s.read(2)
                if isinstance(a, int):
                    return 0 if a == -1 else E_DAMAGED
                c.smp += a[0] | a[1] << 8
                continue
            if b == 0x62:
                c.smp += 735
                continue
            if b == 0x63:
                c.smp += 882
                continue
            if b == 0x66:
                return 0
            if b == 0x67:
                a = s.read(6)
                if isinstance(a, int):
                    return 0 if a == -1 else E_DAMAGED
                sz = struct.unpack_from('<I', a, 2)[0] & 0x7FFFFFFF
                c.chips |= C_OTHER
                for _ in range(sz):
                    x = s.byte()
                    if x < 0:
                        return 0 if x == -1 else E_DAMAGED
                continue
            if b == 0x68:
                k = 11
                c.chips |= C_OTHER
            else:
                return E_DAMAGED
        elif hi == 7:
            c.smp += (b & 15) + 1
            continue
        elif hi == 8:
            c.smp += b & 15
            c.chips |= C_OTHER
            continue
        elif hi == 9:
            if b > 0x95:
                return E_DAMAGED
            k = DL9[b - 0x90]
            c.chips |= C_OTHER
        elif hi == 0xA:
            k = 2
            c.chips |= C_SECOND if b == 0xA4 else C_OTHER
        elif hi == 0xB:
            k = 2
            c.chips |= C_OTHER
        elif hi in (0xC, 0xD):
            k = 3
            c.chips |= C_OTHER
        elif hi in (0xE, 0xF):
            k = 4
            c.chips |= C_OTHER
        else:
            return E_DAMAGED
        a = s.read(k)
        if isinstance(a, int):
            return 0 if a == -1 else E_DAMAGED


def gd3_read(s, g, tags):
    raw = [bytearray() for _ in range(9)]
    if not g['gd3'] or g['gd3'] < s.pos or s.skip_to(g['gd3']):
        return
    h = s.read(12)
    if isinstance(h, int) or h[:4] != b'Gd3 ':
        return
    ln = struct.unpack_from('<I', h, 8)[0]
    used = 0
    i = 0
    stop = False
    while i < 9 and not stop:
        while True:
            if used + 2 > ln:
                stop = True
                break
            u = s.read(2)
            if isinstance(u, int):
                stop = True
                break
            used += 2
            ch = u[0] | u[1] << 8
            if not ch:
                break
            if 0xD800 <= ch < 0xDC00:
                if used + 2 > ln:
                    stop = True
                    break
                v = s.read(2)
                if isinstance(v, int):
                    stop = True
                    break
                used += 2
                lo = v[0] | v[1] << 8
                if 0xDC00 <= lo < 0xE000:
                    ch = 0x10000
                else:
                    tag_add(raw[i], 0x3F)
                    ch = lo
                    if not ch:
                        break
            if 0xDC00 <= ch < 0xE000:
                ch = 0x3F
            tag_add(raw[i], ch)
        i += 1
    for j, (a, b) in enumerate(((0, 1), (2, 3), (4, 5), (6, 7), (8, 8))):
        tags[j] = bytes(raw[a] if raw[a] else raw[b])


def conv_vgm(c, m, gz, kind, base, tags):
    """base: header fields so far; returns the reply's bytes, or an int (an error before the header)"""
    s = Src(m, gz)
    e = c.e
    hb = bytearray(256)
    a = s.read(0x40)
    if isinstance(a, int) or a[:4] != b'Vgm ':
        return E_FORMAT
    hb[:0x40] = a
    le = lambda o: struct.unpack_from('<I', hb, o)[0]
    ver = le(8)
    data = 0x34 + le(0x34) if ver >= 0x150 and le(0x34) else 0x40
    if data < 0x40:
        return E_DAMAGED
    lim = min(data, 256)
    if lim > 0x40:
        a = s.read(lim - 0x40)
        if isinstance(a, int):
            return E_DAMAGED
        hb[0x40:lim] = a
    if s.skip_to(data):
        return E_DAMAGED
    g = dict(data=data, gd3=0x14 + le(0x14) if le(0x14) else 0, loop=0x1C + le(0x1C) if le(0x1C) else 0,
             loopok=False, sls=0)
    if g['loop'] < data:
        g['loop'] = 0
    c.snclk = le(0x0C) & 0x3FFFFFFF
    snclk = c.snclk
    ymclk = (le(0x30) if ver >= 0x110 else le(0x10)) & 0x3FFFFFFF
    r = vgm_run(c, s, g, False)
    if r:
        return r
    send = c.smp
    if not g['loopok'] or g['sls'] >= send:
        g['loopok'] = False
    gd3_read(s, g, tags)
    c.ym_on = c.sawym and ymclk != 0
    c.sn_on = c.sawsn and snclk != 0
    if not c.ym_on and not c.sn_on:
        return E_NOCHIP
    chips = c.chips | (C_YM if c.ym_on else 0) | (C_SN if c.sn_on else 0)
    if not c.ym_on:
        ymclk = 0
    if not c.sn_on:
        snclk = 0
    lp = c.loops or 1
    tot = send + ((lp - 1) * (send - g['sls']) if g['loopok'] else 0)
    c.delta = ym_delta(ymclk) if c.ym_on else 0
    e.o += header(c.rate, c.loops, kind=kind, chips=chips, ymclk=ymclk, snclk=snclk, ticks=c.tick_of(tot),
                  loopt=c.tick_of(send - g['sls']) if g['loopok'] else 0, psgv=4 if c.sn_on else 0,
                  tags=tags, **base)
    e.hdr = True
    c.smp = 0
    c.dedupe = True
    c.att = [15] * 4
    s.pos = 0
    if s.skip_to(data):
        return e.end(E_DAMAGED)
    p = 1
    while True:
        r = vgm_run(c, s, g, True)
        if r:
            return e.end(r)
        if g['loopok'] and (not c.loops or p < c.loops):
            c.at_now()
            e.loop()
            if s.skip_to(g['loop']):
                return e.end(E_DAMAGED)
            p += 1
            if not c.loops and p > 1000:
                raise ValueError('loops 0: for ever')
            continue
        break
    c.at_now()
    return e.end(0)


def zsm_run(c, m, pos, loop, st, emit):
    n = len(m)
    i = pos
    while i < n:
        if not emit and loop and i == loop and not st['loopok']:
            st['loopok'] = True
            st['tl'] = c.smp
        b = m[i]
        i += 1
        if b < 0x40:
            if i >= n:
                break
            if emit:
                c.psg_out(b, m[i])
            elif b // 4 + 1 > c.psgv:
                c.psgv = b // 4 + 1
            i += 1
        elif b == 0x40:
            if i >= n:
                break
            k = m[i] & 0x3F
            if (m[i] >> 6) == 0:
                c.chips |= C_PCM
            i += 1 + k
        elif b < 0x80:
            k = b & 0x3F
            if i + 2 * k > n:
                break
            if emit:
                for j in range(k):
                    c.ym_out(m[i + 2 * j], m[i + 2 * j + 1])
            if k:
                c.sawym = True
            i += 2 * k
        elif b == 0x80:
            break
        else:
            c.smp += b & 0x7F
    return i


def conv_zsm(c, m, kind, base, tags):
    e = c.e
    n = len(m)
    if n < 16 or m[0:2] != b'zm' or m[2] != 1:
        return E_FORMAT
    loop = m[3] | m[4] << 8 | m[5] << 16
    if loop < 16 or loop >= n:
        loop = 0
    c.zrate = (m[12] | m[13] << 8) or 60
    st = dict(loopok=False, tl=0)
    zsm_run(c, m, 16, loop, st, False)
    te = c.smp
    if st['tl'] >= te:
        st['loopok'] = False
    if not c.sawym and not c.psgv:
        return E_NOCHIP
    lp = c.loops or 1
    tot = te + ((lp - 1) * (te - st['tl']) if st['loopok'] else 0)
    e.o += header(c.rate, c.loops, kind=kind, chips=c.chips | (C_YM if c.sawym else 0),
                  ymclk=3579545 if c.sawym else 0, ticks=c.tick_of(tot),
                  loopt=c.tick_of(te - st['tl']) if st['loopok'] else 0, psgv=c.psgv, tags=tags, **base)
    e.hdr = True
    c.smp = 0
    c.dedupe = False
    pos = 16
    p = 1
    while True:
        zsm_run(c, m, pos, 0, st, True)
        if st['loopok'] and (not c.loops or p < c.loops):
            c.at_now()
            e.loop()
            pos = loop
            p += 1
            if not c.loops and p > 1000:
                raise ValueError('loops 0: for ever')
            continue
        break
    c.at_now()
    return e.end(0)


def play_one(m, name, http, zipk, track, tracks, rate, loops):
    e = Em()
    c = Conv(rate, loops, e)
    tags = [b''] * 6
    tags[5] = tag_utf8(name.encode('utf-8', 'surrogateescape') if isinstance(name, str) else name) if zipk \
        else url_name(name)
    base = dict(http=http, track=track if zipk else 0, tracks=tracks if zipk else 0)
    if len(m) >= 2 and m[0:2] == b'zm':
        r = conv_zsm(c, m, K_ZSM | zipk, base, tags)
    else:
        gz = gz_start(m)
        r = conv_vgm(c, m, gz, (K_VGZ if gz else K_VGM) | zipk, base, tags)
    if not e.hdr:
        return error_reply(rate, loops, r, http)
    return bytes(e.o)


def is_music(m):
    return len(m) >= 4 and (m[:4] == b'Vgm ' or m[:2] == b'zm' or gz_start(m))


def playable(nm):
    return len(nm) >= 5 and nm[-4:].lower() in (b'.vgm', b'.vgz', b'.zsm')


def zip_index(cd, entries, track):
    o = 0
    cnt = 0
    found = None
    for _ in range(entries):
        if o + 46 > len(cd) or cd[o:o + 4] != b'PK\1\2':
            return -1, None
        nl, el, cl = struct.unpack_from('<HHH', cd, o + 28)
        if o + 46 + nl > len(cd):
            return -1, None
        nm = cd[o + 46:o + 46 + nl]
        if playable(nm) and cnt < 255:
            cnt += 1
            if cnt == track:
                flags, method = struct.unpack_from('<HH', cd, o + 8)
                csize, usize = struct.unpack_from('<II', cd, o + 20)
                off = struct.unpack_from('<I', cd, o + 42)[0]
                found = dict(name=nm[nm.rfind(b'/') + 1:][:255], flags=flags, method=method, csize=csize,
                             usize=usize, nlen=nl, elen=el, off=off)
        o += 46 + nl + el + cl
    return cnt, found


def zip_eocd(m):
    n = len(m)
    i = n - 22
    while i >= 0 and i >= n - 65557:
        if m[i:i + 4] == b'PK\5\6':
            return i
        i -= 1
    return -1


def play_entry(d, z, http, track, tracks, rate, loops, filemax):
    if z['usize'] > filemax or z['csize'] > filemax:
        return error_reply(rate, loops, E_FILEBIG, http, filemax >> 10)
    if z['method'] == 0:
        f = d[:z['csize']]
    elif z['method'] == 8:
        try:
            f = zlib.decompress(d[:z['csize']], -15)
        except zlib.error:
            return error_reply(rate, loops, E_DAMAGED, http)
        if len(f) != z['usize']:
            return error_reply(rate, loops, E_DAMAGED, http)
    else:
        return error_reply(rate, loops, E_NOCHIP, http)
    if not is_music(f):
        return error_reply(rate, loops, E_FORMAT, http)
    return play_one(f, z['name'], http, K_ZIP, track, tracks, rate, loops)


def play_zip(m, http, rate, loops, track, filemax):
    track = track or 1
    e = zip_eocd(m)
    if e < 0:
        return error_reply(rate, loops, E_DAMAGED, http)
    ents, cds, cdo = struct.unpack_from('<HII', m, e + 10)
    if cdo + cds > len(m):
        return error_reply(rate, loops, E_DAMAGED, http)
    cnt, z = zip_index(m[cdo:cdo + cds], ents, track)
    if cnt < 0:
        return error_reply(rate, loops, E_DAMAGED, http)
    if z is None:
        return error_reply(rate, loops, E_NOTRACK, http)
    lo = z['off']
    if lo + 30 > len(m) or m[lo:lo + 4] != b'PK\3\4':
        return error_reply(rate, loops, E_DAMAGED, http)
    nl, el = struct.unpack_from('<HH', m, lo + 26)
    d = lo + 30 + nl + el
    if d + z['csize'] > len(m):
        return error_reply(rate, loops, E_DAMAGED, http)
    return play_entry(m[d:], z, http, track, cnt, rate, loops, filemax)


def convert(data, name, rate, loops, track, http=0, filemax=FILEMAX):
    """the reply for a file in memory (vc_play_mem)"""
    m = bytes(data)
    if len(m) >= 4 and m[:4] in (b'PK\3\4', b'PK\5\6'):
        return play_zip(m, http, rate, loops, track, filemax)
    if len(m) > filemax:
        return error_reply(rate, loops, E_FILEBIG, http, filemax >> 10)
    if not is_music(m):
        return error_reply(rate, loops, E_FORMAT, http)
    return play_one(m, name, http, 0, 0, 0, rate, loops)


def parse(b):
    """the reply read back: the header's fields, the tags, the events"""
    h = {}
    (h['status'], h['kind'], h['chips']) = b[3], b[4], b[5]
    (h['ymclk'], h['snclk'], h['rate'], h['ticks'], h['loopt'], h['loops'], h['track'], h['tracks'], h['psgv'],
     h['http'], tn) = struct.unpack_from('<IIHIIBBBBHH', b, 6)
    h['tags'] = [t for t in bytes(b[32:32 + tn]).split(b'\0')[:6]] if tn else []
    i = 32 + tn
    t = 0
    ev, loops = [], []
    end = None
    while i < len(b):
        if b[i] < 0x80 and i + 1 + (1 if b[i] <= 0x40 else 2 * (b[i] & 0x3F)) > len(b):
            break               # (cut short)
        c = b[i]
        i += 1
        if c < 0x40:
            ev.append((t, 'P', c, b[i]))
            i += 1
        elif c == 0x40:
            if b[i] == 0xC1 and b[i + 1] == ord('L'):
                loops.append(t)
            i += 1 + (b[i] & 0x3F)
        elif c < 0x80:
            for j in range(c & 0x3F):
                ev.append((t, 'Y', b[i + 2 * j], b[i + 2 * j + 1]))
            i += 2 * (c & 0x3F)
        elif c == 0x80:
            end = (t, b[i] if i < len(b) else None)
            i += 1
            break
        else:
            t += c & 0x7F
    h['events'], h['loopmarks'], h['end'], h['rest'] = ev, loops, end, bytes(b[i:])
    return h
