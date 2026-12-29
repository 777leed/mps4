#!/usr/bin/env python3
"""Draws Cinnamonroll's original app icon and menu logo.

    tools/mkbrand.py [--logo-only]

Outputs:
    sce_sys/icon0.png   512x512 RGB (the PS4 home screen icon; no alpha)
    assets/ui/logo.png  150x96 RGBA (the mark shown in the menu)

Everything is generated from maths, so there is no third-party artwork here.
Requires Pillow.
"""
import math
import os
import sys
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Palette (kept in sync with tools/theme notes / docs/theme.md).
ESPRESSO = (21, 16, 14)
COCOA = (34, 25, 22)
DOUGH = (210, 140, 93)
DOUGH_LIGHT = (227, 165, 116)
DOUGH_DARK = (111, 66, 40)
CREAM = (255, 242, 222)
GLAZE = (242, 167, 181)
SYS = 4  # supersampling factor


def spiral_points(cx, cy, r0, r1, turns, steps, start=-math.pi / 2):
    pts = []
    n = int(turns * steps)
    for i in range(n + 1):
        t = i / n
        a = start + t * turns * 2 * math.pi
        r = r0 + (r1 - r0) * (t ** 0.92)
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def draw_spiral(draw, pts, width, fill):
    """A thick stroke made of closely spaced round stamps (smooth joins)."""
    r = width / 2
    for x, y in pts:
        draw.ellipse((x - r, y - r, x + r, y + r), fill=fill)


def radial_background(size):
    img = Image.new("RGB", (size, size), ESPRESSO)
    px = img.load()
    cx, cy = size * 0.34, size * 0.28
    maxd = math.hypot(size, size)
    for y in range(size):
        for x in range(size):
            d = math.hypot(x - cx, y - cy) / maxd
            t = min(1.0, d * 1.45)
            t = t * t * (3 - 2 * t)
            px[x, y] = (
                int(62 + (16 - 62) * t),
                int(35 + (11 - 35) * t),
                int(28 + (9 - 28) * t),
            )
    return img


def make_icon(path):
    S = 512 * SYS
    img = radial_background(S).convert("RGBA")
    d = ImageDraw.Draw(img, "RGBA")

    # Faint decorative rings in the background.
    for r, a in ((0.44, 26), (0.52, 16), (0.62, 10)):
        rr = S * r
        d.ellipse((S / 2 - rr, S / 2 - rr, S / 2 + rr, S / 2 + rr), outline=(255, 228, 210, a), width=int(S * 0.006))

    cx, cy = S * 0.5, S * 0.52
    R = S * 0.315

    # Soft shadow under the bun.
    sh = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ds = ImageDraw.Draw(sh)
    ds.ellipse((cx - R * 1.02, cy - R * 0.82, cx + R * 1.02, cy + R * 1.12), fill=(0, 0, 0, 145))
    sh = sh.filter(ImageFilter.GaussianBlur(S * 0.035))
    img = Image.alpha_composite(img, sh)
    d = ImageDraw.Draw(img, "RGBA")

    # Bun: dark edge, dough, then a lighter inner disk.
    d.ellipse((cx - R * 1.035, cy - R * 1.035, cx + R * 1.035, cy + R * 1.035), fill=DOUGH_DARK)
    d.ellipse((cx - R, cy - R, cx + R, cy + R), fill=DOUGH)
    d.ellipse((cx - R * 0.90, cy - R * 0.90, cx + R * 0.90, cy + R * 0.90), fill=DOUGH_LIGHT)
    # A shadow crescent on the lower-right gives the roll some depth.
    d.arc((cx - R * 0.94, cy - R * 0.94, cx + R * 0.94, cy + R * 0.94), 15, 110, fill=(126, 73, 44, 150), width=int(S * 0.028))

    # Icing: spiral with a pink offset shadow and a cream top stroke.
    pts = spiral_points(cx, cy, R * 0.10, R * 0.76, 3.15, 220)
    shadow_pts = [(x + S * 0.004, y + S * 0.010) for x, y in pts]
    draw_spiral(d, shadow_pts, int(S * 0.070), GLAZE + (235,))
    draw_spiral(d, pts, int(S * 0.060), CREAM + (255,))
    # Thin glaze highlight inside the cream.
    hi_pts = spiral_points(cx - S * 0.002, cy - S * 0.004, R * 0.13, R * 0.70, 3.05, 220)
    draw_spiral(d, hi_pts, int(S * 0.013), (255, 255, 255, 140))

    # A few sprinkles and sparkles around the roll.
    def dot(x, y, r, col):
        d.ellipse((x - r, y - r, x + r, y + r), fill=col)

    dot(S * 0.80, S * 0.25, S * 0.014, GLAZE + (255,))
    dot(S * 0.86, S * 0.31, S * 0.009, CREAM + (230,))
    dot(S * 0.17, S * 0.76, S * 0.012, DOUGH_LIGHT + (255,))
    dot(S * 0.22, S * 0.69, S * 0.007, GLAZE + (255,))

    def sparkle(x, y, r, col):
        d.polygon([(x, y - r), (x + r * 0.28, y - r * 0.28), (x + r, y), (x + r * 0.28, y + r * 0.28),
                   (x, y + r), (x - r * 0.28, y + r * 0.28), (x - r, y), (x - r * 0.28, y - r * 0.28)], fill=col)

    sparkle(S * 0.80, S * 0.75, S * 0.036, GLAZE + (255,))
    sparkle(S * 0.20, S * 0.23, S * 0.026, CREAM + (235,))

    img = img.convert("RGB").resize((512, 512), Image.LANCZOS)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    img.save(path, "PNG", optimize=True)
    print(f"{path}: {img.size[0]}x{img.size[1]} {img.mode}")


def make_logo(path):
    W, H = 150, 96
    S = 4
    img = Image.new("RGBA", (W * S, H * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img, "RGBA")
    cx, cy = W * S * 0.5, H * S * 0.5
    R = 36 * S
    # Outline bun.
    d.ellipse((cx - R, cy - R, cx + R, cy + R), outline=CREAM + (255,), width=int(5.5 * S))
    # Spiral inside.
    pts = spiral_points(cx, cy, R * 0.10, R * 0.80, 2.7, 160)
    draw_spiral(d, pts, int(5.5 * S), CREAM + (255,))
    # Small glaze dot.
    rr = 5 * S
    d.ellipse((cx + R * 0.62 - rr, cy - R * 0.78 - rr, cx + R * 0.62 + rr, cy - R * 0.78 + rr), fill=GLAZE + (255,))
    img = img.resize((W, H), Image.LANCZOS)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    img.save(path, "PNG", optimize=True)
    print(f"{path}: {img.size[0]}x{img.size[1]} {img.mode}")


if __name__ == "__main__":
    if "--logo-only" not in sys.argv:
        make_icon(os.path.join(ROOT, "sce_sys", "icon0.png"))
    make_logo(os.path.join(ROOT, "assets", "ui", "logo.png"))
