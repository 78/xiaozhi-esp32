"""Build head/main/anduril.bin from Anduril's open-eyes and blink art.

usage: python make-anduril.py <open.png> <blink.png> <out.bin>

The file holds everything the head animates, little-endian:

    "ANDR"  u16 version (1)  u16 width  u16 height
    u16 eye_x eye_y eye_w eye_h
    u16 gem_count, then gem_count x (u16 x y w h)
    base sprite          width * height * 2 bytes, RGB565 big-endian
    closed-eyes patch    eye_w * eye_h * 2 bytes, RGB565 big-endian
    one mask per gem     w * h bytes, 1 where the pixel is part of the gem

Black is transparent in the prism, so the background is forced to pure black
and the art is brightened: dark browns and greens look dim in the cube.
"""

import struct
import sys

from PIL import Image, ImageChops, ImageEnhance

MAX_W = 220
MAX_H = 200
BRIGHTNESS = 1.25
SATURATION = 1.15
BLACK_BELOW = 18
EYE_DIFF = 60
GEM_SIDE = 0.3


def to_rgb565_be(pixels):
    out = bytearray()
    for r, g, b in pixels:
        c = (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3
        out += struct.pack(">H", c)
    return bytes(out)


def bbox(points):
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    return min(xs), min(ys), max(xs) - min(xs) + 1, max(ys) - min(ys) + 1


def is_gem(r, g, b):
    return r > 195 and 100 <= g <= 220 and b < 110 and r - b > 100


def largest_cluster(points):
    left = set(points)
    best = set()
    while left:
        seed = left.pop()
        cluster, todo = {seed}, [seed]
        while todo:
            x, y = todo.pop()
            for n in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if n in left:
                    left.remove(n)
                    cluster.add(n)
                    todo.append(n)
        if len(cluster) > len(best):
            best = cluster
    return best


def main():
    if len(sys.argv) != 4:
        print(__doc__.splitlines()[2], file=sys.stderr)
        sys.exit(2)
    opened = Image.open(sys.argv[1]).convert("RGB")
    closed = Image.open(sys.argv[2]).convert("RGB")
    if opened.size != closed.size:
        sys.exit("open and blink art must have the same size")

    gray = opened.convert("L").point(lambda v: 255 if v > 24 else 0)
    box = gray.getbbox()
    if box is None:
        sys.exit("open art is all black")
    opened = opened.crop(box)
    closed = closed.crop(box)
    scale = min(MAX_W / opened.width, MAX_H / opened.height)
    size = (round(opened.width * scale), round(opened.height * scale))

    raw = opened.resize(size, Image.LANCZOS)
    layers = []
    for art in (raw, closed.resize(size, Image.LANCZOS)):
        art = ImageEnhance.Brightness(art).enhance(BRIGHTNESS)
        art = ImageEnhance.Color(art).enhance(SATURATION)
        px = art.load()
        for y in range(art.height):
            for x in range(art.width):
                if max(px[x, y]) < BLACK_BELOW:
                    px[x, y] = (0, 0, 0)
        layers.append(art)
    base, blink = layers
    w, h = base.size

    diff = ImageChops.difference(base, blink).convert("L")
    dpx = diff.load()
    changed = [(x, y) for y in range(h) for x in range(w) if dpx[x, y] > EYE_DIFF]
    if not changed:
        sys.exit("blink art does not differ from the open art")
    ex, ey, ew, eh = bbox(changed)
    ex, ey = max(ex - 2, 0), max(ey - 2, 0)
    ew, eh = min(ew + 4, w - ex), min(eh + 4, h - ey)

    rpx = raw.load()
    gems = []
    for lo, hi in ((0, int(w * GEM_SIDE)), (w - int(w * GEM_SIDE), w)):
        points = [
            (x, y)
            for y in range(h)
            for x in range(lo, hi)
            if is_gem(*rpx[x, y]) and not (ex <= x < ex + ew and ey <= y < ey + eh)
        ]
        if not points:
            sys.exit("no gem found between columns %d and %d" % (lo, hi))
        gem = largest_cluster(points)
        gx, gy, gw, gh = bbox(gem)
        mask = bytes(1 if (gx + x, gy + y) in gem else 0 for y in range(gh) for x in range(gw))
        gems.append(((gx, gy, gw, gh), mask))

    out = bytearray(b"ANDR")
    out += struct.pack("<HHH", 1, w, h)
    out += struct.pack("<HHHH", ex, ey, ew, eh)
    out += struct.pack("<H", len(gems))
    for rect, _ in gems:
        out += struct.pack("<HHHH", *rect)
    out += to_rgb565_be(base.get_flattened_data())
    out += to_rgb565_be(blink.crop((ex, ey, ex + ew, ey + eh)).get_flattened_data())
    for _, mask in gems:
        out += mask
    with open(sys.argv[3], "wb") as f:
        f.write(out)
    print("wrote %s (%d bytes): sprite %dx%d, eyes %s, gems %s"
          % (sys.argv[3], len(out), w, h, (ex, ey, ew, eh), [r for r, _ in gems]))


if __name__ == "__main__":
    main()
