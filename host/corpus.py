#!/usr/bin/env python3
"""Pictures for vpic's tests (test_vpic.py's same10 and the multi-palette
and T8 models): Pillow's, made the same each time, into a folder.

    corpus.py <folder>     the files; their names on stdout

MIT licence (see LICENSE.vpic)."""
import io
import os
import random
import sys

from PIL import Image, ImageDraw


def photo(w, h, seed):
    """something like a photograph: gradients, blobs, noise, edges"""
    random.seed(seed)
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            px[x, y] = (int(40 + 180 * x / w), int(80 + 120 * y / h), int(200 - 150 * (x + y) / (w + h)))
    d = ImageDraw.Draw(im)
    for _ in range(14):
        x, y, r = random.randint(0, w), random.randint(0, h), random.randint(4, max(5, w // 5))
        d.ellipse((x - r, y - r, x + r, y + r), fill=(random.randint(0, 255), random.randint(0, 255), random.randint(0, 255)))
    for _ in range(6):
        d.line((random.randint(0, w), random.randint(0, h), random.randint(0, w), random.randint(0, h)),
               fill=(random.randint(0, 255), random.randint(0, 255), random.randint(0, 255)), width=3)
    px = im.load()
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            n = random.randint(-12, 12)
            px[x, y] = (max(0, min(255, r + n)), max(0, min(255, g + n)), max(0, min(255, b + n)))
    return im


def regions(w, h):
    """four quarters of very different colours (each tile's palette matters)"""
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            q = (x >= w // 2) + 2 * (y >= h // 2)
            t = (x * 3 + y * 5) % 64
            px[x, y] = [(200 + t // 2, 30 + t, 20), (20, 60 + 2 * t, 200), (40 + t, 200, 40 + t // 2), (t * 3, t * 3, t * 3)][q]
    return im


def save(im, fmt, **kw):
    b = io.BytesIO()
    im.save(b, fmt, **kw)
    return b.getvalue()


def files():
    p = photo(400, 300, 1)
    s = photo(150, 90, 2)
    rg = regions(240, 160)
    return {
        "photo.jpg": save(p, "JPEG", quality=85),
        "photop.jpg": save(p, "JPEG", quality=80, progressive=True),
        "small.png": save(s, "PNG"),
        "small.gif": save(s.convert("P", palette=Image.ADAPTIVE, colors=200), "GIF"),
        "smalli.gif": save(s.convert("P", palette=Image.ADAPTIVE, colors=64), "GIF", interlace=True),
        "regions.png": save(rg, "PNG"),
        "regions.bmp": save(rg, "BMP"),
        "few.png": save(rg.convert("P", palette=Image.ADAPTIVE, colors=9), "PNG"),
        "wide.jpg": save(photo(900, 200, 3), "JPEG", quality=75),
        "tall.png": save(photo(60, 700, 4), "PNG"),
        "alpha.png": save(Image.merge("RGBA", s.split() + (Image.linear_gradient("L").resize(s.size),)), "PNG"),
        "tiny.png": save(photo(5, 3, 5), "PNG"),
    }


if __name__ == "__main__":
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for n, d in sorted(files().items()):
        with open(os.path.join(out, n), "wb") as f:
            f.write(d)
        print(n)
