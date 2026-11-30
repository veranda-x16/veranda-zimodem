"""vchipfiles: small songs made here for VCHIP's tests and Veranda's gate
radio (no game's music: these are ours, MIT like the rest of host/).

    python3 vchipfiles.py OUTDIR

writes
    ym4m.vgm   YM2151 at 4 MHz (the pitch corrected: +123), 4 voices, a
               4 s intro and a 66 s loop, GD3 tags ("Veranda Test Tune",
               "Radio Gate", "Commander X16", "Łucja Pióro", "2026")
    ym4m.vgz   the same, gzipped
    sn.vgm     SN76489 at 3.579545 MHz: three tones and the noise (white
               and periodic), a 2 s intro and a 72 s loop, GD3 tags
    song.zsm   a ZSM at 60 Hz: YM2151 and PSG voices 0-3, a loop point
               after a 2 s intro, about 71 s through
    other.vgm  a YM2151 song with YM2612 writes and a second YM2151's in
               it (dropped: chips $10, $20), 12 s, no loop
    pack.zip   pack/readme.txt (not music), pack/01 Opening.vgz (stored),
               pack/02 Caves.vgm (deflated: sn.vgm), pack/03 Song.zsm
               (stored), pack/cover.m3u (not music)

MIT licence (see LICENSE.vpic)."""
import gzip
import os
import struct
import sys
import zipfile

SPS = 44100

# the tune: (midi note or None, eighths) a bar of 8 eighths
MEL = [(72, 2), (76, 2), (79, 2), (76, 2), (77, 2), (81, 2), (79, 4),
       (76, 2), (74, 2), (72, 2), (74, 2), (76, 4), (None, 4)]
BASS = [48, 48, 53, 53, 55, 55, 48, 48]
CHORD = [(60, 64, 67), (60, 65, 69), (59, 62, 67), (60, 64, 67)]


def kc(n):
    """MIDI note -> YM2151 KC (the X16's 3.579545 MHz: C#4 = 61 is octave 4's first)"""
    n -= 13
    o, i = divmod(n, 12)
    o = max(0, min(7, o))
    return o << 4 | (i + i // 3)


class Vgm:
    def __init__(self):
        self.d = bytearray()
        self.s = 0
        self.loop_off = None
        self.loop_s = 0

    def wait(self, n):
        self.s += n
        while n > 0:
            if n == 735:
                self.d.append(0x62)
                n = 0
            elif n <= 16:
                self.d.append(0x70 + n - 1)
                n = 0
            else:
                k = min(n, 65535)
                self.d += bytes((0x61, k & 255, k >> 8))
                n -= k

    def ym(self, r, v):
        self.d += bytes((0x54, r, v))

    def sn(self, b):
        self.d += bytes((0x50, b))

    def mark_loop(self):
        self.loop_off = len(self.d)
        self.loop_s = self.s

    def build(self, ymclk=0, snclk=0, tags=None, extra_hdr=None):
        gd3 = b''
        if tags:
            strs = []
            for t in tags:  # title, game, system, author, date: English, then Japanese empty
                strs.append(t)
            body = b''
            en = strs + [''] * (5 - len(strs))
            fields = [en[0], '', en[1], '', en[2], '', en[3], '', en[4], 'vchipfiles.py', 'made for VCHIP\'s tests']
            for f in fields:
                body += f.encode('utf-16-le') + b'\0\0'
            gd3 = b'Gd3 ' + struct.pack('<II', 0x100, len(body)) + body
        h = bytearray(0x100)
        h[0:4] = b'Vgm '
        data = bytes(self.d) + b'\x66'
        total = 0x100 + len(data) + len(gd3)
        struct.pack_into('<I', h, 4, total - 4)
        struct.pack_into('<I', h, 8, 0x171)
        struct.pack_into('<I', h, 0x0C, snclk)
        struct.pack_into('<I', h, 0x14, (0x100 + len(data) - 0x14) if gd3 else 0)
        struct.pack_into('<I', h, 0x18, self.s)
        if self.loop_off is not None:
            struct.pack_into('<I', h, 0x1C, 0x100 + self.loop_off - 0x1C)
            struct.pack_into('<I', h, 0x20, self.s - self.loop_s)
        struct.pack_into('<I', h, 0x24, 60)
        if snclk:
            struct.pack_into('<HB', h, 0x28, 0x0009, 16)
        struct.pack_into('<I', h, 0x30, ymclk)
        struct.pack_into('<I', h, 0x34, 0x100 - 0x34)
        if extra_hdr:
            for o, v in extra_hdr:
                struct.pack_into('<I', h, o, v)
        return bytes(h) + data + gd3


def ym_patch(v, ch, carrier_tl=0x14):
    v.ym(0x20 + ch, 0xC0 | 3 << 3 | 4)      # both sides, feedback 3, algorithm 4
    for op in range(4):
        o = ch + 8 * op
        v.ym(0x40 + o, 0x01 if op in (0, 2) else 0x02)
        v.ym(0x60 + o, carrier_tl if op in (2, 3) else 0x28)
        v.ym(0x80 + o, 0x1F)
        v.ym(0xA0 + o, 0x08)
        v.ym(0xC0 + o, 0x04)
        v.ym(0xE0 + o, 0x37)


def ym_song(clock=4000000, secs_intro=4, secs_loop=66, other=False):
    v = Vgm()
    eighth = SPS // 8           # 150 BPM-ish eighths (8 a second)
    v.ym(0x01, 0x02)            # LFO reset (sent each time)
    v.ym(0x18, 0x00)
    v.ym(0x14, 0x30)            # a timer: dropped
    v.ym(0x1B, 0xC1)            # CT bits: sent as & 3
    for ch in range(4):
        ym_patch(v, ch)
        v.ym(0x08, ch)
    if other:
        v.d += bytes((0x52, 0x28, 0x00))   # YM2612: dropped (chips $10)
        v.d += bytes((0xA4, 0x08, 0x00))   # a second YM2151: dropped (chips $20)
    step = 0

    def bar_step(st):
        b = (st // 8) % 8
        ev = []
        # bass on channel 0 every quarter
        if st % 2 == 0:
            ev.append((0, BASS[b] - (12 if st % 4 else 0)))
        # chords on 1, 2 on the bar's first and fifth eighth
        if st % 4 == 0:
            c = CHORD[b % 4]
            ev.append((1, c[0]))
            ev.append((2, c[1] + 12))
        return ev

    mi, mleft = 0, 0
    total_eighths_intro = secs_intro * 8
    total = (secs_intro + secs_loop) * 8
    for st in range(total):
        if secs_intro and st == total_eighths_intro:
            v.mark_loop()
        for ch, n in bar_step(st):
            v.ym(0x08, ch)
            v.ym(0x28 + ch, kc(n))
            v.ym(0x30 + ch, (st * 4) & 0xFC)
            v.ym(0x08, 0x78 | ch)
        if st >= total_eighths_intro:
            if mleft == 0:
                n, ln = MEL[mi % len(MEL)]
                mi += 1
                mleft = ln
                v.ym(0x08, 3)
                if n is not None:
                    v.ym(0x28 + 3, kc(n))
                    v.ym(0x30 + 3, 0)
                    v.ym(0x08, 0x78 | 3)
            mleft -= 1
        v.wait(eighth // 2)
        if st % 2 == 1:         # a TL wobble on channel 1's carrier, the same value often (deduped)
            v.ym(0x60 + 1 + 16, 0x14)
        v.wait(eighth - eighth // 2)
    for ch in range(4):
        v.ym(0x08, ch)
    return v.build(ymclk=clock, tags=['Veranda Test Tune', 'Radio Gate', 'Commander X16', 'Łucja Pióro', '2026'])


def sn_song(clock=3579545, secs_intro=2, secs_loop=72):
    v = Vgm()
    eighth = SPS // 8

    def tone(ch, f, att):
        n = max(1, min(1023, round(clock / (32 * f))))
        v.sn(0x80 | ch << 5 | (n & 15))
        v.sn((n >> 4) & 0x3F)
        v.sn(0x90 | ch << 5 | att)

    for ch in range(4):
        v.sn(0x9F | ch << 5)
    total = (secs_intro + secs_loop) * 8
    for st in range(total):
        if st == secs_intro * 8:
            v.mark_loop()
        b = (st // 8) % 8
        f0 = 440 * 2 ** ((BASS[b] + 12 - 69) / 12)
        if st % 2 == 0:
            tone(0, f0, 2)
        else:
            v.sn(0x90 | 0 << 5 | 6)                 # a volume alone (latch + data)
        mel = MEL[(st // 2) % len(MEL)][0]
        if mel:
            tone(1, 440 * 2 ** ((mel - 69) / 12), 3)
        else:
            v.sn(0xBF)
        c = CHORD[b % 4]
        tone(2, 440 * 2 ** ((c[st % 3] - 69) / 12), 5)
        # the noise: white on the beat, periodic (from tone 2) on the off-beat, silent between
        if st % 4 == 0:
            v.sn(0xE4 | (st // 4) % 3)               # white, rate 0-2
            v.sn(0xF0 | 4)
        elif st % 4 == 2:
            v.sn(0xE3)                               # periodic, tone 2's rate
            v.sn(0xF0 | 8)
        else:
            v.sn(0xFF)
        v.wait(eighth // 2)
        v.d += bytes((0x50, 0xA0 | 0x0A, 0x50, 0x00 | 0x08))   # tone 1's low bits, then a data byte (high bits)
        v.wait(eighth - eighth // 2)
    for ch in range(4):
        v.sn(0x9F | ch << 5)
    return v.build(snclk=clock, tags=['Caves', 'Radio Gate', 'Commander X16', 'Veranda', '2026'])


def zsm_song(rate=60, secs_intro=2, secs_loop=74):
    d = bytearray()
    loop = None

    def ym(*pairs):
        d.append(0x40 | len(pairs))
        for r, v in pairs:
            d.extend((r, v))

    def psg(r, v):
        d.extend((r, v))

    def wait(n):
        while n > 0:
            k = min(n, 127)
            d.append(0x80 | k)
            n -= k

    for ch in range(2):
        pairs = [(0x20 + ch, 0xC7)]
        for op in range(4):
            o = ch + 8 * op
            pairs += [(0x40 + o, 0x01), (0x60 + o, 0x18), (0x80 + o, 0x1F), (0xA0 + o, 0x0A), (0xC0 + o, 0x00),
                      (0xE0 + o, 0x47)]
        ym(*pairs)
    d.extend((0x40, 0x02, 0x01, 0x00))      # an EXTCMD to PCM (channel 0): dropped, chips $40
    total = (secs_intro + secs_loop) * 8
    per = rate // 8
    for st in range(total):
        if st == secs_intro * 8:
            loop = 16 + len(d)
        b = (st // 8) % 8
        n = BASS[b]
        ym((0x08, 0), (0x28, kc(n)), (0x30, 0), (0x08, 0x78))
        mel = MEL[(st // 2) % len(MEL)][0]
        ym((0x08, 1))
        if mel and st % 2 == 0:
            ym((0x28 + 1, kc(mel)), (0x08, 0x79))
        for v in range(4):
            f = 440 * 2 ** ((CHORD[b % 4][v % 3] + 12 * (v // 3) - 69) / 12)
            w = round(f * 2 ** 17 / 48828.125)
            psg(4 * v, w & 255)
            psg(4 * v + 1, w >> 8)
            psg(4 * v + 2, 0xC0 | (40 if (st + v) % 2 else 20))
            psg(4 * v + 3, [0x3F, 0x40 | 0x20, 0x80, 0xC0][v])
        wait(per // 2)
        psg(2, 0xC0)
        wait(per - per // 2)
    for v in range(4):
        psg(4 * v + 2, 0)
    ym((0x08, 0), (0x08, 1))
    d.append(0x80)
    h = b'zm' + bytes((1,)) + struct.pack('<I', loop)[:3] + b'\0\0\0' + bytes((0x03,)) + struct.pack('<H', 0x000F) \
        + struct.pack('<H', rate) + b'\0\0'
    return h + bytes(d)


def write(out):
    os.makedirs(out, exist_ok=True)
    ym = ym_song()
    sn = sn_song()
    zs = zsm_song()
    oth = Vgm()
    files = {
        'ym4m.vgm': ym,
        'ym4m.vgz': gzip.compress(ym, 9, mtime=0),
        'sn.vgm': sn,
        'song.zsm': zs,
        'other.vgm': ym_song(clock=3579545, secs_intro=0, secs_loop=12, other=True),
    }
    del oth
    for k, v in files.items():
        with open(os.path.join(out, k), 'wb') as f:
            f.write(v)
    zp = os.path.join(out, 'pack.zip')
    with zipfile.ZipFile(zp, 'w') as z:
        def add(name, data, method):
            zi = zipfile.ZipInfo(name, (2026, 11, 30, 12, 0, 0))
            zi.compress_type = method
            z.writestr(zi, data)
        add('pack/readme.txt', b'Songs made for VCHIP\'s tests (host/vchipfiles.py). MIT licence.\n', zipfile.ZIP_DEFLATED)
        add('pack/01 Opening.vgz', files['ym4m.vgz'], zipfile.ZIP_STORED)
        add('pack/02 Caves.vgm', sn, zipfile.ZIP_DEFLATED)
        add('pack/03 Song.zsm', zs, zipfile.ZIP_STORED)
        add('pack/cover.m3u', b'01 Opening.vgz\n02 Caves.vgm\n03 Song.zsm\n', zipfile.ZIP_DEFLATED)
    return sorted(list(files) + ['pack.zip'])


if __name__ == '__main__':
    for n in write(sys.argv[1] if len(sys.argv) > 1 else '.'):
        print(n)
