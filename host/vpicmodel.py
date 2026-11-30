#!/usr/bin/env python3
"""vpic 1.1's colours in Python, step for step as src/vpic/vpic.c makes them
(the tests' model: test_vpic.py; Veranda's gate reads replies with parse()).

From the picture decoded and made smaller (vpic's "scaled": RGB rows), the
reply's part after its header: T4 with several palettes (each tile's colours
summed up, the tiles grouped, each group's palette, each pixel diffused in
its tile's palette) and T8 (one byte a pixel, the whole box). Integers only,
as the C.

MIT licence (see LICENSE.vpic)."""
import struct
import zlib

K = 6
ROUNDS = 6
ORDER = (1, 0, 2)


def lev(v):
    return (v * 15 + 127) // 255


def code(r, g, b):
    return r << 8 | g << 4 | b


def ch(c, a):
    return c >> 8 if a == 0 else (c >> 4) & 15 if a == 1 else c & 15


def dist(r, g, b, p):
    dr, dg, db = r - p[0], g - p[1], b - p[2]
    return 3 * dr * dr + 4 * dg * dg + 2 * db * db


def nearest(pal, c):
    r, g, b = c >> 8, (c >> 4) & 15, c & 15
    best, bd = 0, -1
    for k, p in enumerate(pal):
        d = dist(r, g, b, p)
        if bd < 0 or d < bd:
            bd, best = d, k
    return best


def mcut(hist, ncol, want_lut=False):
    """median cut of hist (4096 counts) to ncol: (palette, lut or None)"""
    def shrink(b):
        lo, hi, n = [15, 15, 15], [0, 0, 0], 0
        for r in range(b[0][0], b[1][0] + 1):
            for g in range(b[0][1], b[1][1] + 1):
                for bl in range(b[0][2], b[1][2] + 1):
                    k = hist[r << 8 | g << 4 | bl]
                    if not k:
                        continue
                    n += k
                    for i, v in enumerate((r, g, bl)):
                        lo[i] = min(lo[i], v)
                        hi[i] = max(hi[i], v)
        if n:
            return [lo, hi, n]
        return [b[0], b[1], 0]

    def plane(b, axis, v):
        lo, hi = list(b[0]), list(b[1])
        lo[axis] = hi[axis] = v
        n = 0
        for r in range(lo[0], hi[0] + 1):
            for g in range(lo[1], hi[1] + 1):
                for bl in range(lo[2], hi[2] + 1):
                    n += hist[r << 8 | g << 4 | bl]
        return n

    bx = [shrink([[0, 0, 0], [15, 15, 15], 0])]
    while len(bx) < ncol:
        best = -1
        for i, b in enumerate(bx):
            if b[0] != b[1] and (best < 0 or b[2] > bx[best][2]):
                best = i
        if best < 0:
            break
        b = bx[best]
        ln, axis = -1, 0
        for a in ORDER:
            if b[1][a] - b[0][a] > ln:
                ln, axis = b[1][a] - b[0][a], a
        half = (b[2] + 1) // 2
        s = 0
        v = b[0][axis]
        while v < b[1][axis]:
            s += plane(b, axis, v)
            if s >= half:
                break
            v += 1
        if v == b[1][axis]:
            v -= 1
        nb = [list(b[0]), list(b[1]), b[2]]
        lo = [list(b[0]), list(b[1]), b[2]]
        lo[1][axis] = v
        nb[0][axis] = v + 1
        bx[best] = shrink(lo)
        bx.append(shrink(nb))
    pal = []
    for b in bx:
        s = [0, 0, 0]
        for r in range(b[0][0], b[1][0] + 1):
            for g in range(b[0][1], b[1][1] + 1):
                for bl in range(b[0][2], b[1][2] + 1):
                    k = hist[r << 8 | g << 4 | bl]
                    s[0] += r * k
                    s[1] += g * k
                    s[2] += bl * k
        n = b[2]
        pal.append(tuple((s[c] + n // 2) // n if n else 0 for c in range(3)))
    lut = None
    if want_lut:
        lut = [nearest(pal, i) for i in range(4096)]
    return pal, lut


def tile_sum(cs, ks):
    """a tile's colours (cs, their pixels ks) summed up in K or fewer"""
    n = len(cs)
    idx = list(range(n))
    boxes = [[0, n]]
    while len(boxes) < K:
        tot = [sum(ks[idx[j]] for j in range(s, s + l)) for s, l in boxes]
        best = -1
        for b, (s, l) in enumerate(boxes):
            if l > 1 and (best < 0 or tot[b] > tot[best]):
                best = b
        if best < 0:
            break
        s, l = boxes[best]
        ln, axis = -1, 0
        for a in ORDER:
            vs = [ch(cs[idx[j]], a) for j in range(s, s + l)]
            if max(vs) - min(vs) > ln:
                ln, axis = max(vs) - min(vs), a
        part = sorted(idx[s:s + l], key=lambda t: (ch(cs[t], axis) << 12 | cs[t]))
        idx[s:s + l] = part
        half = (tot[best] + 1) // 2
        sm = 0
        left = 0
        while left < l:
            sm += ks[idx[s + left]]
            if sm >= half:
                break
            left += 1
        left += 1
        if left >= l:
            left = l - 1
        boxes.append([s + left, l - left])
        boxes[best] = [s, left]
    out = []
    for s, l in boxes:
        t = sum(ks[idx[j]] for j in range(s, s + l))
        m = [(sum(ch(cs[idx[j]], a) * ks[idx[j]] for j in range(s, s + l)) + t // 2) // t for a in range(3)]
        out.append((code(*m), t))
    return out


def count(rows, exmax):
    """pass 1: the histogram; the colours while exmax or fewer (None: more)"""
    hist = [0] * 4096
    ex = []
    over = False
    for row in rows:
        for x in range(0, len(row), 3):
            c = code(lev(row[x]), lev(row[x + 1]), lev(row[x + 2]))
            hist[c] += 1
            if over:
                continue
            if c not in ex:
                if len(ex) == exmax:
                    over = True
                else:
                    ex.append(c)
    return hist, (None if over else ex)


def diffuse(rows, w, palof):
    """Floyd-Steinberg left to right (as map_row): palof(x, y) -> (palette,
    lut or None); each pixel's entry"""
    out = []
    e0 = [0] * ((w + 2) * 3)
    for y, row in enumerate(rows):
        e1 = [0] * ((w + 2) * 3)
        o = []
        for x in range(w):
            pal, lut = palof(x, y)
            v = [max(0, min(255, row[x * 3 + c] + e0[(x + 1) * 3 + c])) for c in range(3)]
            cc = code(lev(v[0]), lev(v[1]), lev(v[2]))
            k = lut[cc] if lut else nearest(pal, cc)
            o.append(k)
            for c in range(3):
                e = v[c] - pal[k][c] * 17
                e7 = int(e * 7 / 16)
                e3 = int(e * 3 / 16)
                e5 = int(e * 5 / 16)
                e1_ = e - e7 - e3 - e5
                e0[(x + 2) * 3 + c] += e7
                e1[x * 3 + c] += e3
                e1[(x + 1) * 3 + c] += e5
                e1[(x + 2) * 3 + c] += e1_
        out.append(o)
        e0 = e1
    return out


def vera(c):
    """(4-bit levels) VERA's two bytes"""
    return bytes([c[1] << 4 | c[2], c[0]])


def tiles(px, w, h):
    """pixels (rows of entries 1-15) to 4 bpp tiles"""
    tw, th = (w + 7) // 8, (h + 7) // 8
    out = bytearray()
    for ty in range(th):
        for tx in range(tw):
            for y in range(8):
                for x in range(0, 8, 2):
                    yy, xa, xb = ty * 8 + y, tx * 8 + x, tx * 8 + x + 1
                    a = px[yy][xa] if yy < h and xa < w else 0
                    b = px[yy][xb] if yy < h and xb < w else 0
                    out.append(a << 4 | b)
    return bytes(out)


def t4(rows, w, h, ncol, npal):
    """T4 with npal palettes: (colours used, palettes used, header palette
    bytes (30), the bytes between the header and the CRC, exact)"""
    tw, th = (w + 7) // 8, (h + 7) // 8
    T = tw * th
    hist, ex = count(rows, ncol)
    if ex is not None:                  # its own colours: one palette
        pal = [(c >> 8, (c >> 4) & 15, c & 15) for c in ex]
        lut = {c: i for i, c in enumerate(ex)}
        px = [[1 + lut[code(lev(r[x]), lev(r[x + 1]), lev(r[x + 2]))] for x in range(0, w * 3, 3)] for r in rows]
        hp = b''.join(vera(c) for c in pal).ljust(30, b'\0')
        return len(pal), 1, hp, bytes(T) + tiles(px, w, h), True
    if npal == 1:
        pal, lut = mcut(hist, ncol, True)
        px = [[1 + k for k in r] for r in diffuse(rows, w, lambda x, y: (pal, lut))]
        hp = b''.join(vera(c) for c in pal).ljust(30, b'\0')
        return len(pal), 1, hp, bytes(T) + tiles(px, w, h), False
    # each tile summed up
    sums = []
    for ty in range(th):
        for tx in range(tw):
            cs, ks = [], []
            for y in range(ty * 8, min(h, ty * 8 + 8)):
                for x in range(tx * 8, min(w, tx * 8 + 8)):
                    r = rows[y]
                    c = code(lev(r[x * 3]), lev(r[x * 3 + 1]), lev(r[x * 3 + 2]))
                    if c in cs:
                        ks[cs.index(c)] += 1
                    else:
                        cs.append(c)
                        ks.append(1)
            sums.append(tile_sum(cs, ks))

    def mean(s):
        w_ = sum(k for _, k in s)
        return code(*[(sum(ch(c, a) * k for c, k in s) + w_ // 2) // w_ for a in range(3)])

    hh = [0] * 4096
    for s in sums:
        hh[mean(s)] += sum(k for _, k in s)
    _, lut = mcut(hh, npal, True)
    grp = [lut[mean(s)] for s in sums]
    pals = [None] * npal

    def cost(t, g):
        p = pals[g]
        return sum(k * dist(c >> 8, (c >> 4) & 15, c & 15, p[nearest(p, c)]) for c, k in sums[t])

    rnd = 0
    while True:
        for g in range(npal):
            hg = [0] * 4096
            any_ = False
            for t in range(T):
                if grp[t] == g:
                    for c, k in sums[t]:
                        hg[c] += k
                        any_ = True
            pals[g] = mcut(hg, ncol)[0] if any_ else None
        if rnd == ROUNDS:
            break
        rnd += 1
        moved = False
        for t in range(T):
            best, bc = -1, 0
            for g in range(npal):
                if pals[g] is None:
                    continue
                c = cost(t, g)
                if best < 0 or c < bc:
                    bc, best = c, g
            if best != grp[t]:
                grp[t] = best
                moved = True
        for g in range(npal):
            cnt = [grp.count(i) for i in range(npal)]
            if cnt[g]:
                continue
            wt, wc = -1, 0
            for t in range(T):
                if cnt[grp[t]] < 2:
                    continue
                c = cost(t, grp[t])
                if c > wc:
                    wc, wt = c, t
            if wt < 0:
                break
            grp[wt] = g
            moved = True
        if not moved:
            break
    used = [g for g in range(npal) if pals[g] is not None]
    remap = {g: i for i, g in enumerate(used)}
    pals = [pals[g] for g in used]
    grp = [remap[g] for g in grp]
    px = [[1 + k for k in r] for r in diffuse(rows, w, lambda x, y: (pals[grp[(y >> 3) * tw + (x >> 3)]], None))]
    hp = b''.join(vera(c) for c in pals[0]).ljust(30, b'\0')
    blk = b''.join(b''.join(vera(c) for c in p).ljust(30, b'\0') for p in pals[1:])
    return max(len(p) for p in pals), len(pals), hp, blk + bytes(grp) + tiles(px, w, h), False


def t8(rows, w, h, ncol, bw, bh, margin):
    """T8: (colours, the bytes between the header and the CRC, exact)"""
    fill = (w, h) == (bw, bh)
    cp = ncol - (0 if fill else 1)
    base = 0 if fill else 1
    x0, y0 = (bw - w) // 2, (bh - h) // 2
    hist, ex = count(rows, cp)
    if ex is not None:
        pal = [(c >> 8, (c >> 4) & 15, c & 15) for c in ex]
        lut = {c: i for i, c in enumerate(ex)}
        idx = [[lut[code(lev(r[x]), lev(r[x + 1]), lev(r[x + 2]))] for x in range(0, w * 3, 3)] for r in rows]
    else:
        pal, lut = mcut(hist, cp, True)
        idx = diffuse(rows, w, lambda x, y: (pal, lut))

    def entry(i):
        return 16 if i == 0 else 20 + i
    out = bytearray()
    if not fill:
        out += bytes([margin & 0xFF, margin >> 8])
    for c in pal:
        out += vera(c)
    m = bytes([entry(0)]) * bw
    for _ in range(y0):
        out += m
    for r in idx:
        row = bytearray(m)
        for x, k in enumerate(r):
            row[x0 + x] = entry(base + k)
        out += row
    for _ in range(bh - y0 - h):
        out += m
    return len(pal) + (0 if fill else 1), bytes(out), ex is not None


def parse(r):
    """a reply (1.0's or 1.1's): its header's fields, its palettes ({row
    offset: 15 colours (r, g, b) 0-255, None for entry 0}), each tile's
    palette (T4), the data, whether its CRC is right"""
    u16 = lambda o: struct.unpack('<H', r[o:o + 2])[0]
    u32 = lambda o: struct.unpack('<I', r[o:o + 4])[0]
    h = dict(v=r[2], st=r[3], kind=r[4], flags=r[5], sw=u16(6), sh=u16(8), ow=u16(10), oh=u16(12), tw=r[14], th=r[15],
             n=r[16], npal=r[17] if r[2] == 2 else 1, http=u16(18), bytes=u32(20), data=u32(24),
             form=r[30] if r[2] == 2 else 4)
    d = r[62:62 + h['data']]
    ok = len(r) == 66 + h['data'] and u32(62 + h['data']) == zlib.crc32(r[:62 + h['data']]) & 0xFFFFFFFF

    def cols(b):
        return [((b[2 * i + 1] & 15) * 17, (b[2 * i] >> 4) * 17, (b[2 * i] & 15) * 17) for i in range(len(b) // 2)]
    out = dict(h=h, ok=ok)
    if h['st']:
        return out
    if h['form'] == 8:
        out['pal'] = cols(d[:2 * h['n']])
        out['pixels'] = d[2 * h['n']:]
        return out
    pals = [cols(r[32:62])]
    o = 0
    if h['v'] == 2:
        for _ in range(h['npal'] - 1):
            pals.append(cols(d[o:o + 30]))
            o += 30
        out['grp'] = list(d[o:o + h['tw'] * h['th']])
        o += h['tw'] * h['th']
    else:
        out['grp'] = [0] * (h['tw'] * h['th'])
    out['pals'] = pals
    out['tiles'] = d[o:]
    return out


def rgb_tiles(p):
    """(T4) {(tx, ty): 8 rows of 8 (r, g, b) or None} from parse()'s"""
    h = p['h']
    t = p['tiles']
    out = {}
    i = 0
    for ty in range(h['th']):
        for tx in range(h['tw']):
            pal = p['pals'][p['grp'][ty * h['tw'] + tx]]
            rows = []
            for y in range(8):
                row = []
                for x in range(4):
                    b = t[i]
                    i += 1
                    for v in (b >> 4, b & 15):
                        row.append(pal[v - 1] if v else None)
                rows.append(row)
            out[(tx, ty)] = rows
    return out
