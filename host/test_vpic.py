#!/usr/bin/env python3
"""vpic's decoders and replies against Pillow (host/Makefile's test).

    test_vpic.py <vpic>

Each picture is made by Pillow (or here: Adam7 PNGs, which Pillow does not
write; BMPs of 16 bits), decoded by vpic at its own size ("vpic scaled") and
compared with Pillow's decoding over the same background: PNG, GIF and BMP
exactly, JPEG within a PSNR (another IDCT). Then made smaller (a box
average: within 1 of Pillow's reduce() for whole factors), and the replies'
form: the header, the tiles' count, the CRC, the colours (15 or fewer:
exact), the errors. MIT licence (see LICENSE.vpic)."""
import io
import math
import os
import random
import struct
import subprocess
import sys
import tempfile
import zlib

from PIL import Image

VPIC = sys.argv[1]
TMP = tempfile.mkdtemp(prefix="vpic")
BG = (255, 255, 255)
fails = 0


def run(*args, data=None):
    r = subprocess.run([VPIC] + list(args), capture_output=True)
    return r.returncode, r.stdout, r.stderr.decode()


def save(name, b):
    p = os.path.join(TMP, name)
    with open(p, "wb") as f:
        f.write(b)
    return p


def scaled(path, params):
    rc, out, err = run("scaled", path, params, "-m", "0")
    if rc:
        return None
    head, _, rest = out.partition(b"\n")
    dims, _, rest = rest.partition(b"\n")
    _, _, rest = rest.partition(b"\n")
    w, h = map(int, dims.split())
    return Image.frombytes("RGB", (w, h), rest[: w * h * 3])


def flat(im):
    if im.mode in ("RGBA", "LA", "P", "PA") or "transparency" in im.info:
        im = im.convert("RGBA")
        bg = Image.new("RGBA", im.size, BG + (255,))
        bg.alpha_composite(im)
        return bg.convert("RGB")
    return im.convert("RGB")


def psnr(a, b):
    if a.size != b.size:
        return -1
    da, db = a.tobytes(), b.tobytes()
    se = sum((x - y) ** 2 for x, y in zip(da, db))
    if not se:
        return 99.0
    return 10 * math.log10(255 * 255 * len(da) / se)


def maxdiff(a, b):
    return max(abs(x - y) for x, y in zip(a.tobytes(), b.tobytes()))


def check(name, ok, why=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + name + (": " + why if why else ""))
    if not ok:
        fails += 1


def picture(w, h, seed=1):
    random.seed(seed)
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            px[x, y] = ((x * 255) // max(1, w - 1), (y * 255) // max(1, h - 1), ((x + y) * 7 + random.randint(0, 40)) & 255)
    return im


def adam7_png(im, mode):
    """an interlaced PNG of im (RGB or RGBA, 8 bits), filters 0-4 in turn"""
    ch = 3 if mode == "RGB" else 4
    ctype = 2 if mode == "RGB" else 6
    w, h = im.size
    px = im.convert(mode).load()
    raw = bytearray()
    passes = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]
    f = 0
    for sx, sy, dx, dy in passes:
        prev = None
        for y in range(sy, h, dy):
            row = bytearray()
            for x in range(sx, w, dx):
                v = px[x, y]
                row += bytes(v[:ch])
            if not row:
                continue
            ft = f % 5
            f += 1
            out = bytearray([ft])
            for i, c in enumerate(row):
                a = row[i - ch] if i >= ch else 0
                b = prev[i] if prev else 0
                cc = prev[i - ch] if prev and i >= ch else 0
                if ft == 0:
                    p = 0
                elif ft == 1:
                    p = a
                elif ft == 2:
                    p = b
                elif ft == 3:
                    p = (a + b) // 2
                else:
                    pp = a + b - cc
                    pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - cc)
                    p = a if pa <= pb and pa <= pc else b if pb <= pc else cc
                out.append((c - p) & 255)
            raw += out
            prev = row

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    z = zlib.compress(bytes(raw), 9)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, ctype, 0, 0, 1))
            + chunk(b"IDAT", z[: len(z) // 2]) + chunk(b"IDAT", z[len(z) // 2:]) + chunk(b"IEND", b""))


def bmp16(im):
    w, h = im.size
    px = im.load()
    stride = (w * 2 + 3) & ~3
    data = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray()
        for x in range(w):
            r, g, b = px[x, y]
            row += struct.pack("<H", (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3))
        data += row + bytes(stride - len(row))
    hdr = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, w, h, 1, 16, 0, len(data), 0, 0, 0, 0)
    return hdr + bytes(data)


def pil(fmt, im, **kw):
    b = io.BytesIO()
    im.save(b, fmt, **kw)
    return b.getvalue()


P_FULL = "2040,0,0,15,T4,FFF,R"


def same_size(name, data, exact=True, floor=34.0, ref=None):
    p = save(name, data)
    a = scaled(p, P_FULL)
    b = flat(Image.open(io.BytesIO(data))) if ref is None else ref
    if a is None:
        check(name, False, "vpic did not decode it")
        return
    if exact:
        d = maxdiff(a, b) if a.size == b.size else 999
        check(name + " (exact)", d == 0, "size %s, max difference %d" % (a.size, d))
    else:
        q = psnr(a, b)
        check(name + " (PSNR %.1f dB)" % q, q >= floor)


def main():
    im = picture(97, 61)
    rgba = im.convert("RGBA")
    pa = rgba.load()
    for y in range(61):
        for x in range(97):
            r, g, b, _ = pa[x, y]
            pa[x, y] = (r, g, b, (x * 255) // 96)
    # PNG
    same_size("png rgb8", pil("PNG", im))
    same_size("png rgba8", pil("PNG", rgba))
    same_size("png gray8", pil("PNG", im.convert("L")))
    same_size("png la8", pil("PNG", rgba.convert("LA")))
    same_size("png palette", pil("PNG", im.convert("P", palette=Image.ADAPTIVE, colors=40)))
    same_size("png 1 bit", pil("PNG", im.convert("1")))
    g8 = im.convert("L")
    g16 = Image.frombytes("I;16", g8.size, b"".join(struct.pack("<H", v * 257) for v in g8.tobytes()))
    same_size("png gray16", pil("PNG", g16), ref=g8.convert("RGB"))
    same_size("png adam7 rgb", adam7_png(im, "RGB"), ref=im)
    same_size("png adam7 rgba", adam7_png(rgba, "RGBA"), ref=flat(rgba))
    small = picture(5, 3)
    same_size("png adam7 5x3", adam7_png(small, "RGB"), ref=small)
    # GIF (Pillow's: interlaced or not)
    g = im.convert("P", palette=Image.ADAPTIVE, colors=64)
    same_size("gif", pil("GIF", g, interlace=False), ref=g.convert("RGB"))
    same_size("gif interlaced", pil("GIF", g, interlace=True), ref=g.convert("RGB"))
    gt = g.copy()
    gt.info["transparency"] = 3
    same_size("gif transparent", pil("GIF", gt, transparency=3), ref=flat(Image.open(io.BytesIO(pil("GIF", gt, transparency=3)))))
    # BMP
    same_size("bmp 24", pil("BMP", im))
    same_size("bmp 8", pil("BMP", im.convert("P", palette=Image.ADAPTIVE, colors=200)))
    same_size("bmp 1", pil("BMP", im.convert("1")))
    i16 = Image.frombytes("RGB", im.size, bytes(((v >> 3) * 255 + 15) // 31 for v in im.tobytes()))
    same_size("bmp 16 (5:5:5)", bmp16(im), ref=i16)
    # JPEG
    big = picture(203, 131, 2)
    for sub, nm in ((0, "4:4:4"), (1, "4:2:2"), (2, "4:2:0")):
        same_size("jpeg baseline " + nm, pil("JPEG", big, quality=92, subsampling=sub), exact=False, floor=30.0)
        same_size("jpeg progressive " + nm, pil("JPEG", big, quality=92, subsampling=sub, progressive=True), exact=False, floor=30.0)
    same_size("jpeg grey", pil("JPEG", big.convert("L"), quality=90), exact=False, floor=30.0)
    same_size("jpeg grey progressive", pil("JPEG", big.convert("L"), quality=90, progressive=True), exact=False, floor=30.0)
    # (restart intervals: Pillow's restart_marker_blocks)
    try:
        same_size("jpeg restarts", pil("JPEG", big, quality=90, restart_marker_blocks=3), exact=False, floor=30.0)
        same_size("jpeg progressive restarts", pil("JPEG", big, quality=90, progressive=True, restart_marker_blocks=5), exact=False, floor=30.0)
    except TypeError:
        print("      (this Pillow writes no restart markers)")
    # progressive and baseline give the same picture
    a = scaled(save("b.jpg", pil("JPEG", big, quality=80)), P_FULL)
    b = scaled(save("p.jpg", pil("JPEG", big, quality=80, progressive=True)), P_FULL)
    check("jpeg progressive == baseline", a is not None and b is not None and maxdiff(a, b) <= 1, "")
    # made smaller: whole factors against Pillow's box reduce
    for name, data in (("png", pil("PNG", picture(160, 96, 3))), ("gif", pil("GIF", picture(160, 96, 3).convert("P", palette=Image.ADAPTIVE)))):
        p = save("r." + name, data)
        ref = Image.open(io.BytesIO(data)).convert("RGB").reduce(4)
        a = scaled(p, "40,0,0,15,T4,FFF,R")
        check("%s 160x96 to 40x24 (box)" % name, a is not None and a.size == (40, 24) and maxdiff(a, ref) <= 1,
              "max difference %s" % (maxdiff(a, ref) if a is not None and a.size == ref.size else "-"))
    # JPEG decoded smaller (K 4, 2, 1) against Pillow's draft/reduce
    src = picture(320, 200, 4)
    jp = pil("JPEG", src, quality=95)
    for wout in (160, 80, 40, 100):
        a = scaled(save("k.jpg", jp), "%d,0,0,15,T4,FFF,R" % wout)
        ref = src.resize(a.size, Image.BOX) if a is not None else None
        q = psnr(a, ref) if a is not None else -1
        check("jpeg 320x200 shown %d wide (PSNR %.1f)" % (wout, q), q >= 28)
    # the replies
    def reply(path, params):
        rc, out, err = run("convert", path, params)
        return out

    def hdr(r):
        return dict(st=r[3], kind=r[4], flags=r[5], sw=struct.unpack("<H", r[6:8])[0], sh=struct.unpack("<H", r[8:10])[0],
                    ow=struct.unpack("<H", r[10:12])[0], oh=struct.unpack("<H", r[12:14])[0], tw=r[14], th=r[15], n=r[16],
                    tiles=struct.unpack("<I", r[24:28])[0])

    r = reply(save("x.jpg", pil("JPEG", picture(210, 60, 5), quality=85)), "368,0,912,15,T4,FFF,R")
    h = hdr(r)
    check("reply: 210x60 in the column", h["st"] == 0 and (h["ow"], h["oh"]) == (210, 60) and h["tw"] == 27 and h["th"] == 8
          and h["tiles"] == 27 * 8 * 32 and len(r) == 62 + h["tiles"] + 4 and h["n"] == 15, str(h))
    check("reply: CRC-32", struct.unpack("<I", r[-4:])[0] == zlib.crc32(r[:-4]) & 0xFFFFFFFF)
    t = r[62:-4]
    px = set()
    for b in t:
        px.add(b >> 4)
        px.add(b & 15)
    check("reply: pixels 1-15 (0 only outside)", px <= set(range(16)) and 0 in px and len(px - {0}) <= 15)
    r = reply(save("x.jpg", pil("JPEG", picture(440, 293, 5), quality=85)), "624,408,912,15,T4,FFF,S")
    h = hdr(r)
    check("reply: the view's fit (912 tiles)", h["st"] == 0 and ((h["ow"] + 7) // 8) * ((h["oh"] + 7) // 8) <= 912, str(h))
    r = reply(save("y.png", pil("PNG", Image.new("RGB", (800, 400), (10, 20, 30)))), "368,0,912,15,T4,FFF,R")
    h = hdr(r)
    check("reply: too many tiles (R)", h["st"] == 8 and h["sw"] == 800 and h["ow"] == 368 and len(r) == 66, str(h))
    four = Image.new("RGB", (30, 20), (255, 0, 0))
    four.paste((0, 0, 255), (0, 0, 15, 10))
    four.paste((0, 255, 0), (15, 10, 30, 20))
    r = reply(save("f.png", pil("PNG", four)), "368,0,912,15,T4,FFF,R")
    h = hdr(r)
    check("reply: 3 colours exactly", h["st"] == 0 and h["n"] == 3 and h["flags"] & 2, str(h))
    r = reply(save("z.txt", b"<html>not a picture</html>"), "368,0,912,15,T4,FFF,R")
    check("reply: not a picture", hdr(r)["st"] == 4)
    r = reply(save("c.png", pil("PNG", im)[:300]), "368,0,912,15,T4,FFF,R")
    check("reply: a PNG cut short is damaged", hdr(r)["st"] == 6, str(hdr(r)))
    rc, out, err = run("convert", save("m.jpg", pil("JPEG", picture(150, 100, 7).resize((1200, 800)), quality=85, progressive=True)), "200,0,912,15,T4,FFF,R", "-m", "40000")
    check("reply: a progressive JPEG too large for the memory", hdr(out)["st"] == 7 or hdr(out)["st"] == 8, str(hdr(out)))
    rc, out, err = run("convert", save("ok.jpg", pil("JPEG", picture(400, 300, 7), quality=85, progressive=True)), "200,0,912,15,T4,FFF,R")
    check("reply: 400x300 progressive JPEG in the modem's memory", hdr(out)["st"] == 0, str(hdr(out)) + err)
    r = reply(save("big.png", pil("PNG", picture(800, 400, 6))), "368,0,912,15,T4,FFF,R")
    check("reply: a file larger than the modem holds", hdr(r)["st"] == 3, str(hdr(r)))
    print("vpic tests: %s" % ("PASS" if not fails else "%d FAILED" % fails))
    sys.exit(1 if fails else 0)


main()
