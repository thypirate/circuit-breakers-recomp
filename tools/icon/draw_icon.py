#!/usr/bin/env python3
"""Draw the app icon (.ico, .png, .svg) from plain shapes: no logo, cover or other game art goes in.

A race circuit drawn like a wiring diagram, with an open breaker switch in its top straight, on a dark rounded square.
The script reads no image. It writes:

  OUT/psxrecomp.ico   16, 24, 32, 48, 64, 128, 256 px; 16 and 24 px use a simpler, bolder circuit
  OUT/psxrecomp.png   512 px palette PNG with alpha (window icon; linuxdeploy rejects larger AppImage icons)
  OUT/psxrecomp.svg   wraps a 256 px palette PNG (the artwork is raster)
  --preview FILE      every shipped ICO size, decoded back, on a dark and a light strip

The output is the same on every run. The export code comes from make_icon.py of thypirate/psx-recomp-skills.

usage (needs Pillow and imagequant):
  python -I tools/icon/draw_icon.py --out assets [--preview icon-preview.png]
"""
from __future__ import annotations

import argparse
import base64
import io
import math
import struct

from PIL import Image, ImageChops, ImageDraw, ImageFilter

N = 1024        # master size
SS = 4          # supersampling for the shapes
R = 0.19        # corner radius as a fraction of the size

FACE = (222, 246, 255)
GLOW = (40, 150, 255)
RIM = (70, 170, 255)
TINT = (12, 44, 88)
DASH = (20, 62, 118)

# The circuit from the right contact of the switch round to the left one, as corners (x, y, corner radius) in
# fractions of the size. The small one has no hairpin, no centre line and a wider road.
LARGE = dict(width=0.090, dot=0.062, lever=0.275, angle=33, right=0.640, left=0.360, y=0.370, dash=0.012, track=[
    (0.855, 0.370, 0.085), (0.855, 0.545, 0.085), (0.575, 0.545, 0.068), (0.575, 0.682, 0.068),
    (0.800, 0.682, 0.068), (0.800, 0.820, 0.068), (0.145, 0.820, 0.120), (0.145, 0.370, 0.120)])
SMALL = dict(width=0.115, dot=0.082, lever=0.290, angle=44, right=0.725, left=0.335, y=0.415, dash=0, track=[
    (0.850, 0.415, 0.090), (0.850, 0.815, 0.130), (0.150, 0.815, 0.130), (0.150, 0.415, 0.110)])


def rounded_path(points):
    """Dense points along a line whose corners are rounded. points: (x, y, radius), the ends with radius 0."""
    out = [points[0][:2]]
    for (ax, ay, _), (bx, by, r), (cx, cy, _) in zip(points, points[1:], points[2:]):
        la, lc = math.hypot(ax - bx, ay - by), math.hypot(cx - bx, cy - by)
        p = (bx + (ax - bx) * r / la, by + (ay - by) * r / la)
        q = (bx + (cx - bx) * r / lc, by + (cy - by) * r / lc)
        # Square corners only: the arc's centre is the fourth point of the square.
        mx, my = p[0] + q[0] - bx, p[1] + q[1] - by
        a0, a1 = math.atan2(p[1] - my, p[0] - mx), math.atan2(q[1] - my, q[0] - mx)
        turn = (a1 - a0 + math.pi) % (2 * math.pi) - math.pi
        out += [(mx + r * math.cos(a0 + turn * i / 48), my + r * math.sin(a0 + turn * i / 48)) for i in range(49)]
    return out + [points[-1][:2]]


def stroke(dr, path, width, size):
    """A line with round ends and joins."""
    w = width * size
    for (x0, y0), (x1, y1) in zip(path, path[1:]):
        steps = max(1, int(math.hypot(x1 - x0, y1 - y0) * size / 4))
        for i in range(steps + 1):
            x, y = (x0 + (x1 - x0) * i / steps) * size, (y0 + (y1 - y0) * i / steps) * size
            dr.ellipse((x - w / 2, y - w / 2, x + w / 2, y + w / 2), fill=255)


def dashes(dr, path, width, size, on=0.040, off=0.030, trim=0.060):
    """A dashed line along the path, in whole dashes, that starts and ends trim away from the ends."""
    total = sum(math.dist(p, q) for p, q in zip(path, path[1:])) - 2 * trim
    count = round((total - off) / (on + off))
    scale = total / (count * (on + off) + off)
    on, off, at, w = on * scale, off * scale, -trim, width * size
    for (x0, y0), (x1, y1) in zip(path, path[1:]):
        steps = max(1, int(math.dist((x0, y0), (x1, y1)) * size / 2))
        for i in range(steps):
            if 0 < at < total and at % (on + off) >= off:
                x, y = (x0 + (x1 - x0) * i / steps) * size, (y0 + (y1 - y0) * i / steps) * size
                dr.ellipse((x - w / 2, y - w / 2, x + w / 2, y + w / 2), fill=255)
            at += math.dist((x0, y0), (x1, y1)) / steps


def circuit_masks(shape):
    """The circuit with its switch, and the centre line of the road, as L masks of N px."""
    size = N * SS
    line, centre = Image.new("L", (size, size), 0), Image.new("L", (size, size), 0)
    dr, y, left, right = ImageDraw.Draw(line), shape["y"], shape["left"], shape["right"]
    road = rounded_path([(right, y, 0), *shape["track"], (left, y, 0)])
    stroke(dr, road, shape["width"], size)
    a = math.radians(shape["angle"])
    stroke(dr, [(left, y), (left + shape["lever"] * math.cos(a), y - shape["lever"] * math.sin(a))],
           shape["width"] * 0.72, size)
    r = shape["dot"] * size
    for x in (left, right):
        dr.ellipse((x * size - r, y * size - r, x * size + r, y * size + r), fill=255)
    if shape["dash"]:
        dc = ImageDraw.Draw(centre)
        dashes(dc, road, shape["dash"], size)
        r *= 0.42  # the two contacts of the switch, where the road ends
        for x in (left, right):
            dc.ellipse((x * size - r, y * size - r, x * size + r, y * size + r), fill=255)
    return line.resize((N, N), Image.LANCZOS), centre.resize((N, N), Image.LANCZOS)


def solid(color, mask):
    img = Image.new("RGBA", mask.size, (*color, 0)); img.putalpha(mask); return img


def master(shape) -> Image.Image:
    img = Image.new("RGBA", (N, N), (8, 12, 18, 255))
    halo = Image.new("L", (N, N), 0)
    ImageDraw.Draw(halo).ellipse((N * .1, N * .1, N * .9, N * .9), fill=170)
    img.alpha_composite(solid(TINT, halo.filter(ImageFilter.GaussianBlur(N * .12))))
    line, centre = circuit_masks(shape)
    glow = solid(GLOW, line.filter(ImageFilter.GaussianBlur(N * .030)))
    img.alpha_composite(glow); img.alpha_composite(glow)
    img.alpha_composite(solid(FACE, line))
    img.alpha_composite(solid(DASH, centre))
    rim = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    ImageDraw.Draw(rim).rounded_rectangle((6, 6, N - 7, N - 7), radius=int(N * R) - 6, outline=(*RIM, 200), width=12)
    img.alpha_composite(rim)
    rounded = Image.new("L", (N, N), 0)
    ImageDraw.Draw(rounded).rounded_rectangle((0, 0, N - 1, N - 1), radius=int(N * R), fill=255)
    img.putalpha(ImageChops.multiply(img.getchannel("A"), rounded))
    return img


def png_bytes(img):
    buf = io.BytesIO(); img.save(buf, "PNG", optimize=True, compress_level=9); return buf.getvalue()


def palette_png(img):
    import imagequant
    return png_bytes(imagequant.quantize_pil_image(img, dithering_level=1.0, max_colors=256))


def posterize(img, step=4):
    """Colour rounded to multiples of step (alpha untouched), so the large sizes compress better."""
    lut = [min(255, round(v / step) * step) for v in range(256)]
    r, g, b, al = img.split()
    return Image.merge("RGBA", (r.point(lut), g.point(lut), b.point(lut), al))


def bmp_entry(img):
    w, h = img.size
    hdr = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    px = b"".join(img.crop((0, y, w, y + 1)).tobytes("raw", "BGRA") for y in range(h - 1, -1, -1))
    alpha, rows = img.getchannel("A"), []
    for y in range(h - 1, -1, -1):
        bits = bytearray((w + 31) // 32 * 4)
        for x in range(w):
            if alpha.getpixel((x, y)) == 0:
                bits[x // 8] |= 0x80 >> (x % 8)
        rows.append(bytes(bits))
    return hdr + px + b"".join(rows)


def write_ico(path, entries):
    out, offset = struct.pack("<HHH", 0, 1, len(entries)), 6 + 16 * len(entries)
    for n, data in entries:
        out += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    with open(path, "wb") as f:
        f.write(out + b"".join(data for _, data in entries))


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True, help="folder for psxrecomp.ico/.png/.svg")
    ap.add_argument("--preview", help="PNG sheet of the shipped sizes")
    a = ap.parse_args()
    large, small = master(LARGE), master(SMALL)

    def at(n):
        return (small if n <= 24 else large).resize((n, n), Image.LANCZOS)

    with open(f"{a.out}/psxrecomp.png", "wb") as f:
        f.write(palette_png(at(512)))
    entries = []
    for n in (16, 24, 32, 48, 64, 128, 256):
        img = posterize(at(n)) if n >= 128 else at(n)
        entries.append((n, min(png_bytes(img), bmp_entry(img), key=len)))
    write_ico(f"{a.out}/psxrecomp.ico", entries)
    b64 = base64.b64encode(palette_png(at(256))).decode()
    with open(f"{a.out}/psxrecomp.svg", "w", encoding="utf-8", newline="\n") as f:
        f.write('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
                'viewBox="0 0 512 512" role="img" aria-label="Circuit Breakers Recompiled">\n'
                '  <!-- Raster icon drawn from plain shapes by tools/icon/draw_icon.py; see assets/ICON_SOURCE.md. -->\n'
                f'  <image width="512" height="512" xlink:href="data:image/png;base64,{b64}"/>\n</svg>\n')

    if a.preview:
        ico = Image.open(f"{a.out}/psxrecomp.ico")
        show, pad = (16, 24, 32, 48, 64, 128, 256), 24
        wd, ht = sum(show) + pad * (len(show) + 1), 256 + 2 * pad
        sheet = Image.new("RGBA", (wd, ht * 2), (0, 0, 0, 255))
        for row, bg in enumerate([(32, 34, 40, 255), (236, 236, 236, 255)]):
            strip = Image.new("RGBA", (wd, ht), bg); x = pad
            for n in show:
                ico.size = (n, n)
                strip.alpha_composite(ico.copy().convert("RGBA"), (x, pad + (256 - n) // 2)); x += n + pad
            sheet.alpha_composite(strip, (0, row * ht))
        sheet.save(a.preview)


if __name__ == "__main__":
    main()
