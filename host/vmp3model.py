#!/usr/bin/env python3
"""AT+VMP3's steps after the MP3 decoder, in Python (zimodem/src/vmp3/vmp3.c
written again from MP3.md): the resampler, the IMA ADPCM, the blocks and
records of the reply, and the reply read back as the X16 plays it.
host/test_vmp3.py checks the C gives the same bytes; Veranda's gate radio
uses parse() and play16() to check what the X16 played.

    import vmp3model as m
    y = m.resample(x, 44100, 42)            # 16-bit samples at VERA's rate 42
    blocks = m.blocks(y, m.IMA4)            # the audio records' payloads
    h, recs = m.parse(reply)                # the header, [(type, bytes)]
    s = m.play16(h, recs)                   # the X16's samples (16-bit)

MIT licence (see LICENSE.vpic)."""
import os
import re

IMA4, PCM8, PCM16 = 1, 2, 3
IMA_N, BLOCK, PCM16_N = 504, 256, 128
R_AUDIO, R_TITLE, R_NAME, R_RECONN, R_END = 0x41, 0x54, 0x4E, 0x52, 0x45

STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
        50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
        253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
        1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
        3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
        12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]


def out_centihz(vrate):
    return (39062500 * vrate + 512) // 1024


def ima_diff(step, m):
    d = step >> 3
    if m & 4:
        d += step
    if m & 2:
        d += step >> 1
    if m & 1:
        d += step >> 2
    return min(d, 32767)


def ima_one(st, nib):
    pred, idx = st
    d = ima_diff(STEP[idx], nib & 7)
    pred = pred - d if nib & 8 else pred + d
    pred = max(-32768, min(32767, pred))
    idx = max(0, min(88, idx + INDEX[nib & 7]))
    return pred, idx


def ima_encode(st, x):
    """(pred, index), samples: the bytes (low nibble first) and the state after"""
    out = bytearray((len(x) + 1) // 2)
    for i, v in enumerate(x):
        pred, idx = st
        step = STEP[idx]
        diff = v - pred
        nib = 0
        if diff < 0:
            nib, diff = 8, -diff
        if diff >= step:
            nib |= 4
            diff -= step
        step >>= 1
        if diff >= step:
            nib |= 2
            diff -= step
        step >>= 1
        if diff >= step:
            nib |= 1
        st = ima_one(st, nib)
        out[i >> 1] |= nib << 4 if i & 1 else nib
    return bytes(out), st


def ima_decode(pred, idx, data, n):
    st, y = (pred, idx), []
    for i in range(n):
        b = data[i >> 1]
        st = ima_one(st, b >> 4 if i & 1 else b & 15)
        y.append(st[0])
    return y


# ---- the resampler ------------------------------------------------------
P, Z = 64, 8
_proto = None


def proto():
    global _proto
    if _proto is None:
        src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'zimodem', 'src', 'vmp3', 'vm_proto.c')).read()
        body = src[src.index('{') + 1:src.index('}')]
        _proto = [int(v) for v in re.findall(r'-?\d+', body)]
        assert len(_proto) == Z * 64 + 1
    return _proto


def fdiv(a, b):
    return a // b


def coefs(src, vrate):
    pr = proto()
    r = (src << 26) // (390625 * vrate)
    r = max(r, 65536)
    d = r * 10 // 9
    k = (Z * d + 65535) >> 16
    n = 2 * k
    cs = []
    for p in range(P + 1):
        v = []
        for j in range(n):
            t = abs((j - k + 1) * P - p)
            x = (t << 24) // d
            if x >= Z * 64 * 256:
                v.append(0)
            else:
                a, f = x >> 8, x & 255
                v.append((pr[a] * (256 - f) + pr[a + 1] * f + 128) >> 8)
        s = sum(v)
        c = [fdiv(vj * 32768 + s, 2 * s) for vj in v]
        big = max(range(n), key=lambda j: (c[j], -j))
        c[big] += 16384 - sum(c)
        cs.append(c)
    return k, cs


def resample(x, src, vrate):
    """16-bit samples at src Hz to VERA's rate vrate (all of x, as vmp3.c
    makes them while x lasts)"""
    k, cs = coefs(src, vrate)
    n = 2 * k
    h = [0] * (k - 1) + list(x)
    step = (src << 42) // (390625 * vrate)
    pos = (k - 1) << 32
    y = []
    while True:
        i = pos >> 32
        if i + k >= len(h):
            break
        f = pos & 0xFFFFFFFF
        p, al = f >> 26, (f >> 10) & 0xFFFF
        w = h[i - k + 1:i + k + 1]
        a0 = sum(c * s for c, s in zip(cs[p], w))
        a1 = sum(c * s for c, s in zip(cs[p + 1], w))
        v = (a0 * (65536 - al) + a1 * al + (1 << 29)) >> 30
        y.append(max(-32768, min(32767, v)))
        pos += step
    return y


def blocks(y, fmt, st=(0, 0)):
    """the audio records' payloads for samples y (whole blocks only)"""
    out = []
    if fmt == IMA4:
        for b in range(0, len(y) - IMA_N + 1, IMA_N):
            pred, idx = st
            data, st = ima_encode(st, y[b:b + IMA_N])
            out.append(bytes([pred & 255, (pred >> 8) & 255, idx, 0]) + data)
    elif fmt == PCM16:
        for b in range(0, len(y) - PCM16_N + 1, PCM16_N):
            out.append(b''.join(bytes((v & 255, (v >> 8) & 255)) for v in y[b:b + PCM16_N]))
    else:
        for b in range(0, len(y) - BLOCK + 1, BLOCK):
            out.append(bytes((v >> 8) & 255 for v in y[b:b + BLOCK]))
    return out


# ---- the reply ----------------------------------------------------------
def u16(b, o):
    return b[o] | b[o + 1] << 8


def u32(b, o):
    return u16(b, o) | u16(b, o + 2) << 16


def parse(r):
    """the header (a dict) and the records [(type, payload)]; raises on a
    record cut short or unknown"""
    assert r[:2] == b'VM', 'not a reply'
    h = dict(version=r[2], status=r[3], fmt=r[4], vrate=r[5], out=u32(r, 6), src=u32(r, 10),
             ch=r[14], layer=r[15], kbps=u16(r, 16), per=u16(r, 18), metaint=u32(r, 20),
             http=u16(r, 24), detail=r[26])
    recs, i = [], 32
    while i < len(r):
        t = r[i]
        if t == R_AUDIO:
            assert i + 257 <= len(r), 'an audio record cut short'
            recs.append((t, r[i + 1:i + 257]))
            i += 257
        elif t in (R_TITLE, R_NAME):
            n = r[i + 1]
            recs.append((t, r[i + 2:i + 2 + n]))
            i += 2 + n
        elif t in (R_RECONN, R_END):
            recs.append((t, r[i + 1:i + 2]))
            i += 2
        else:
            raise ValueError('record %02X at %d' % (t, i))
    return h, recs


def play16(h, recs):
    """the X16's samples from the audio records, as it feeds VERA's FIFO:
    IMA4 16-bit (the predictor), PCM8 its bytes x 256, PCM16 as it is"""
    s = []
    for t, b in recs:
        if t != R_AUDIO:
            continue
        if h['fmt'] == IMA4:
            pred = u16(b, 0)
            pred -= 65536 if pred & 0x8000 else 0
            s += ima_decode(pred, b[2], b[4:], IMA_N)
        elif h['fmt'] == PCM16:
            s += [u16(b, i) - (65536 if b[i + 1] & 128 else 0) for i in range(0, len(b), 2)]
        else:
            s += [(v - 256 if v & 128 else v) * 256 for v in b]
    return s
