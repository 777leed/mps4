#!/usr/bin/env python3
"""Renders screenshots of Cinnamonroll's browser UI on a PC.

    python3 tools/ui_preview.py [output-dir]

Only the drawing code (src/browser.c, backdrop.c, art.c and the shared
player/ui.c, font.c, osd.c) is compiled, together with the existing fake
console back end in player/test/plat_null.c. No FFmpeg or PS4 toolchain is
needed, only clang and Python 3.

The script builds a small fixture folder tree, drives the browser with
plat_null's scripted controller (PLAYER_KEYS) and converts the last frame of
each run from PPM to PNG using only the standard library.
"""
import glob
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Fixture tree; folder keys are relative to the fake /data/video.
FIXTURE_DIRS = {
    "Cinnamon Bakery/Season 1": [
        "S01E01 - First Rise.mkv",
        "S01E02 - A Spoonful of Sugar.mp4",
        "S01E03 - Warm from the Oven.mkv",
        "S01E04 - The Secret Ingredient.mkv",
        "S01E05 - A Very Long Episode Title About Cinnamon Rolls, Strawberry Glaze and Second Helpings.mkv",
        "S01E06 - Proofing.mkv",
        "S01E07 - Sugar and Spice.mkv",
        "S01E08 - The Delivery.mkv",
        "S01E09 - Midnight Batch.mkv",
        "S01E10 - Competition Day.mkv",
        "S01E11 - Burnt Edges.mkv",
        "S01E12 - The Tasting.mkv",
        "S01E13 - Glaze and Garnish.mkv",
        "S01E14 - The Last Roll.mkv",
    ],
    "Cinnamon Bakery/Season 2": [
        "S02E01 - Back in the Kitchen.mkv",
    ],
    "Glaze & Dough/Season 1": [
        "S01E01 - Whisk Me Away.mkv",
        "S01E02 - A Pinch of Patience.mkv",
    ],
    "Midnight Diner": [
        "Midnight Diner - Episode 01.mkv",
    ],
    "Strawberry Shortcake": [
        "Strawberry Shortcake (1980).mp4",
    ],
    "The Roll Shop": [
        "The Roll Shop - Pilot.mkv",
    ],
}
FIXTURE_ROOT_FILES = [
    "A Really Long Movie Title That Keeps Going And Going Until It Runs Out Of Room On Screen (2024) 1080p BluRay.mkv",
    "Big Buck Bunny (2008).mp4",
    "Sintel (2010).mkv",
    "Tears of Steel (2012).mkv",
]

# (output name, fixture folder, PLAYER_KEYS script).
# Each script starts with a wait so the first button is seen as a new press;
# it ends with a wait so the last dumped frame shows the settled screen.
SCENARIOS = [
    ("01-browser-root", "video", "1200"),
    ("02-browser-show-folder", "video", "500 x 1500"),
    ("03-browser-season", "video", "500 x x d d d 1500"),
    ("04-browser-season-scrolled", "video", "500 x x " + "d " * 13 + "1500"),
    ("05-browser-empty", "empty", "1200"),
]


def app_version():
    with open(os.path.join(ROOT, "Makefile"), encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^APP_VERSION\s*:=\s*(\S+)", line)
            if m:
                return m.group(1)
    return "0.1.0"


def build_preview(out_dir):
    cc = os.environ.get("CC", "clang")
    version = app_version()
    exe = os.path.join(out_dir, "cinnamonroll_ui_preview")
    cmd = [
        cc, "-O2", "-g", "-Wall", "-Wextra",
        "-DPLAT_NULL_CONSOLE",
        f'-DAPP_VERSION="{version}"',
        '-DFONT_UI_FILE="player/fonts/NotoSans-Regular.ttf"',
        '-DFONT_SUB_FILE="player/fonts/DejaVuSans-Bold.ttf"',
        "-Iplayer", "-Isrc", "-isystem", "player/third_party",
        "-o", exe,
        "tools/preview_main.c",
        "src/browser.c", "src/backdrop.c", "src/art.c",
        "player/ui.c", "player/font.c", "player/osd.c",
        "player/test/plat_null.c", "host/plat_host.c",
        "-lm", "-lpthread",
    ]
    subprocess.run(cmd, cwd=ROOT, check=True)
    return exe


def make_fixture(out_dir):
    fix = os.path.join(out_dir, "fixture")
    video = os.path.join(fix, "video")
    empty = os.path.join(fix, "empty")
    os.makedirs(video, exist_ok=True)
    os.makedirs(empty, exist_ok=True)
    for folder, files in FIXTURE_DIRS.items():
        path = os.path.join(video, folder)
        os.makedirs(path, exist_ok=True)
        for name in files:
            open(os.path.join(path, name), "wb").close()
    for name in FIXTURE_ROOT_FILES:
        open(os.path.join(video, name), "wb").close()
    return fix


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    tokens = []
    i = 0
    while len(tokens) < 4:
        while i < len(data) and data[i:i + 1].isspace():
            i += 1
        if data[i:i + 1] == b"#":
            i = data.index(b"\n", i) + 1
            continue
        j = i
        while j < len(data) and not data[j:j + 1].isspace():
            j += 1
        tokens.append(data[i:j])
        i = j
    while i < len(data) and data[i:i + 1].isspace():
        i += 1
    if tokens[0] != b"P6" or int(tokens[3]) != 255:
        raise ValueError(f"{path}: not an 8-bit binary PPM")
    w, h = int(tokens[1]), int(tokens[2])
    rgb = data[i:i + w * h * 3]
    if len(rgb) != w * h * 3:
        raise ValueError(f"{path}: truncated pixel data")
    return w, h, rgb


def write_png(path, w, h, rgb):
    stride = w * 3
    raw = bytearray()
    for y in range(h):
        raw.append(0)                       # filter type 0 (None)
        raw += rgb[y * stride:(y + 1) * stride]

    def chunk(tag, payload):
        body = tag + payload
        return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def render(exe, fix, out_dir, name, folder, keys):
    dump = os.path.join(out_dir, "dump-" + name)
    shutil.rmtree(dump, ignore_errors=True)
    os.makedirs(dump)
    env = os.environ.copy()
    env["CINNAMONROLL_LOCAL"] = os.path.join(fix, folder)
    env["PLAYER_KEYS"] = keys
    env["PLAYER_DUMP_DIR"] = dump
    env["PLAYER_DUMP_EVERY"] = "30"         # every half second at 60 Hz
    subprocess.run([exe], cwd=ROOT, env=env, check=True)
    frames = sorted(glob.glob(os.path.join(dump, "frame_*.ppm")))
    if not frames:
        raise RuntimeError(f"{name}: the preview did not write any frame")
    w, h, rgb = read_ppm(frames[-1])
    png = os.path.join(out_dir, name + ".png")
    write_png(png, w, h, rgb)
    shutil.rmtree(dump, ignore_errors=True)
    return png, w, h


def main():
    out_dir = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(ROOT, "build", "preview")
    os.makedirs(out_dir, exist_ok=True)
    exe = build_preview(out_dir)
    fix = make_fixture(out_dir)
    for name, folder, keys in SCENARIOS:
        png, w, h = render(exe, fix, out_dir, name, folder, keys)
        print(f"{os.path.relpath(png, ROOT)}: {w}x{h}")


if __name__ == "__main__":
    main()
