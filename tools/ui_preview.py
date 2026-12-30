#!/usr/bin/env python3
"""Renders screenshots of Cinnamonroll's library UI on a PC.

    python3 tools/ui_preview.py [output-dir]

Only the drawing code (src/browser.c, backdrop.c, art.c, artwork.c, uikit.c,
the library/history/settings/online helpers and the shared player/ui.c,
font.c, osd.c) is compiled, together with the fake console back end in
player/test/plat_null.c and host/plat_host.c. No FFmpeg or PS4 toolchain is
needed, only clang and Python 3.

The script builds a small fixture folder tree (with generated poster and
backdrop art, watch history and one cached online metadata entry), drives
the browser with plat_null's scripted controller (PLAYER_KEYS) and converts
the last frame of each run from PPM to PNG using only the standard library.
"""
import glob
import math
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
    "Cocoa Club": [
        "Cocoa Club - Episode 01.mkv",
    ],
    "Maple Street": [
        "Maple Street - Episode 01.mkv",
    ],
    "Sugar Moon": [
        "Sugar Moon - Episode 01.mkv",
    ],
    "Vanilla Bean": [
        "Vanilla Bean - Episode 01.mkv",
    ],
}
FIXTURE_GENERATED_FILES = [
    "Paper Lanterns.mkv",
    "Quiet Harbor.mkv",
    "Slow Morning.mkv",
]
FIXTURE_ROOT_FILES = [
    "A Really Long Movie Title That Keeps Going And Going Until It Runs Out Of Room On Screen (2024) 1080p BluRay.mkv",
    "Big Buck Bunny (2008).mp4",
    "Sintel (2010).mkv",
    "Tears of Steel (2012).mkv",
]

# Keyboard layout used by the in-app fallback keyboard (src/browser.c).
KEY_ROWS = [
    "ABCDEFGHIJ",
    "KLMNOPQRST",
    "UVWXYZ0123",
    "456789'-._",
]

# Fixture art palettes (top, bottom, glow one, glow two, swirled ring). One
# title uses a very bright palette to check the hero scrims against white art.
PALETTE_CINNAMON = ((46, 27, 21), (14, 9, 7), (217, 152, 106), (242, 167, 181), (255, 242, 222))
PALETTE_BERRY = ((74, 36, 48), (24, 16, 22), (230, 170, 185), (200, 140, 150), (245, 230, 225))
PALETTE_GLAZE = ((248, 240, 228), (205, 180, 150), (255, 245, 220), (255, 210, 165), (250, 236, 214))
PALETTE_COCOA = ((38, 30, 36), (12, 10, 14), (150, 110, 130), (200, 150, 110), (230, 220, 210))
PALETTE_PINE = ((36, 64, 58), (18, 26, 32), (150, 190, 174), (100, 140, 125), (210, 230, 220))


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
        "src/artwork.c", "src/uikit.c", "src/history.c",
        "src/library.c", "src/settings.c", "src/json.c", "src/online.c",
        "player/ui.c", "player/font.c", "player/osd.c",
        "player/test/plat_null.c", "host/plat_host.c",
        "-lm", "-lpthread",
    ]
    subprocess.run(cmd, cwd=ROOT, check=True)
    return exe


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


def _lerp(a, b, t):
    return int(a + (b - a) * t + 0.5)


def _mix(r, g, b, col, k):
    if k <= 0.0:
        return r, g, b
    if k > 1.0:
        k = 1.0
    return (int(r + (col[0] - r) * k), int(g + (col[1] - g) * k), int(b + (col[2] - b) * k))


def art_rgb(w, h, palette, backdrop):
    """Draws an original abstract Cinnamonroll-style poster or backdrop."""
    top, bottom, g1, g2, ring = palette
    out = bytearray(w * h * 3)
    idx = 0
    if backdrop:
        cx1, cy1, rad1 = 0.74 * w, 0.42 * h, 0.55 * w
        cx2, cy2, rad2 = 0.20 * w, 0.62 * h, 0.42 * w
    else:
        cx1, cy1, rad1 = 0.72 * w, 0.30 * h, 0.62 * w
        cx2, cy2, rad2 = 0.22 * w, 0.78 * h, 0.52 * w
    for y in range(h):
        fy = y / max(1, h - 1)
        for x in range(w):
            t = fy
            r = _lerp(top[0], bottom[0], t)
            g = _lerp(top[1], bottom[1], t)
            b = _lerp(top[2], bottom[2], t)
            # wide vignette towards the corners
            dx = (x / max(1, w - 1)) - 0.5
            dy = fy - 0.5
            edge = (dx * dx + dy * dy) * 0.55
            r = int(r * (1.0 - edge))
            g = int(g * (1.0 - edge))
            b = int(b * (1.0 - edge))

            ddx = x - cx1
            ddy = y - cy1
            d = math.sqrt(ddx * ddx + ddy * ddy) / rad1
            if d < 1.0:
                r, g, b = _mix(r, g, b, g1, (1.0 - d) * (1.0 - d) * 0.85)
            ddx = x - cx2
            ddy = y - cy2
            d = math.sqrt(ddx * ddx + ddy * ddy) / rad2
            if d < 1.0:
                r, g, b = _mix(r, g, b, g2, (1.0 - d) * (1.0 - d) * 0.65)

            if not backdrop:
                ddx = x - w * 0.5
                ddy = y - h * 0.50
                d = math.sqrt(ddx * ddx + ddy * ddy)
                band = abs(d - w * 0.28) / (w * 0.032)
                if band < 1.0:
                    r, g, b = _mix(r, g, b, ring, (1.0 - band) * 0.62)
                band = abs(d - w * 0.17) / (w * 0.024)
                if band < 1.0:
                    r, g, b = _mix(r, g, b, ring, (1.0 - band) * 0.42)
            else:
                # soft diagonal light sweep
                sweep = abs((x / max(1, w - 1)) + fy * 0.45 - 0.92) / 0.10
                if sweep < 1.0:
                    r, g, b = _mix(r, g, b, ring, (1.0 - sweep) * 0.06)

            out[idx] = 0 if r < 0 else 255 if r > 255 else r
            out[idx + 1] = 0 if g < 0 else 255 if g > 255 else g
            out[idx + 2] = 0 if b < 0 else 255 if b > 255 else b
            idx += 3
    return bytes(out)


def write_art(path, w, h, palette, backdrop):
    write_png(path, w, h, art_rgb(w, h, palette, backdrop))


def meta_key(kind, title):
    """Mirrors hash_key() in src/library.c (FNV-1a over kind, '|', lower title)."""
    h = 1469598103934665603
    for b in (ord("s") if kind == "show" else ord("m"), ord("|")):
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    for ch in title.lower().encode("utf-8"):
        h ^= ch
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_fixture(out_dir):
    fix = os.path.join(out_dir, "fixture")
    video = os.path.join(fix, "video")
    empty = os.path.join(fix, "empty")
    gen = os.path.join(fix, "gen")
    data = os.path.join(fix, "data")
    empty_data = os.path.join(fix, "empty_data")
    for d in (video, empty, gen, data, empty_data,
              os.path.join(data, "cache", "meta"), os.path.join(data, "cache", "art")):
        os.makedirs(d, exist_ok=True)
    for folder, files in FIXTURE_DIRS.items():
        path = os.path.join(video, folder)
        os.makedirs(path, exist_ok=True)
        for name in files:
            open(os.path.join(path, name), "wb").close()
    for name in FIXTURE_ROOT_FILES:
        open(os.path.join(video, name), "wb").close()
    for name in FIXTURE_GENERATED_FILES:
        open(os.path.join(gen, name), "wb").close()

    # Local artwork: bright poster+backdrop for Cinnamon Bakery, sidecar art
    # for Sintel, a poster-only show and a backdrop-only show. Local art
    # always wins over online art.
    bakery = os.path.join(video, "Cinnamon Bakery")
    write_art(os.path.join(bakery, "poster.png"), 240, 360, PALETTE_GLAZE, False)
    write_art(os.path.join(bakery, "backdrop.png"), 640, 360, PALETTE_GLAZE, True)
    write_art(os.path.join(video, "Sintel (2010).png"), 240, 360, PALETTE_COCOA, False)
    write_art(os.path.join(video, "Sintel (2010)-backdrop.png"), 640, 360, PALETTE_COCOA, True)
    write_art(os.path.join(video, "Midnight Diner", "poster.png"), 240, 360, PALETTE_BERRY, False)
    write_art(os.path.join(video, "The Roll Shop", "backdrop.png"), 640, 360, PALETTE_PINE, True)

    # Watch history: three in-progress titles (newest first) and one finished
    # film that must stay out of Continue Watching.
    def vpath(*parts):
        return os.path.join(video, *parts)

    history = [
        (512.0, 1420.0, 1000, 0, vpath("Cinnamon Bakery", "Season 1", "S01E04 - The Secret Ingredient.mkv")),
        (300.0, 1400.0, 900, 0, vpath("Glaze & Dough", "Season 1", "S01E01 - Whisk Me Away.mkv")),
        (950.0, 2400.0, 800, 0, vpath("Big Buck Bunny (2008).mp4")),
        (0.0, 2100.0, 700, 1, vpath("Sintel (2010).mkv")),
    ]
    with open(os.path.join(data, "history.tsv"), "w", encoding="utf-8") as f:
        for pos, dur, last, finished, path in history:
            f.write(f"{pos:.1f}\t{dur:.1f}\t{last}\t{finished}\t{path}\n")

    with open(os.path.join(data, "settings.txt"), "w", encoding="utf-8") as f:
        f.write("online=1\n")

    # Seeded online metadata. Cinnamon Bakery keeps its local artwork (local
    # always wins) but gets a year and overview for the Home hero; Glaze Dough
    # has no local artwork so its cached poster/backdrop come from the cache;
    # Big Buck Bunny gets a film overview while keeping generated art.
    key = meta_key("show", "Cinnamon Bakery")
    with open(os.path.join(data, "cache", "meta", key + ".txt"), "w", encoding="utf-8") as f:
        f.write("year=2024\n")
        f.write("overview=A tiny bakery wakes before dawn, where every burnt batch becomes "
                "tomorrow's special and the last roll is always saved for a friend.\n")
        f.write("provider=AniList\n")
    key = meta_key("show", "Glaze Dough")
    with open(os.path.join(data, "cache", "meta", key + ".txt"), "w", encoding="utf-8") as f:
        f.write("year=2024\n")
        f.write("overview=Two pastry chefs whisk up something sweet in a tiny kitchen where every "
                "mistake becomes tomorrow's special. A cozy story about patience, butter and "
                "friends who always save you the last roll.\n")
        f.write("provider=AniList\n")
        f.write("poster=1\n")
        f.write("backdrop=1\n")
    write_art(os.path.join(data, "cache", "art", key + "_p.jpg"), 240, 360, PALETTE_BERRY, False)
    write_art(os.path.join(data, "cache", "art", key + "_b.jpg"), 640, 360, PALETTE_BERRY, True)
    key = meta_key("movie", "Big Buck Bunny")
    with open(os.path.join(data, "cache", "meta", key + ".txt"), "w", encoding="utf-8") as f:
        f.write("year=2008\n")
        f.write("overview=A gentle giant of a rabbit makes friends with the forest creatures and "
                "settles a score with three small troublemakers, in a bright spring meadow.\n")
        f.write("provider=TMDB\n")
    return fix


def type_keys(text, finish=True):
    """Script tokens that type text on the in-app fallback keyboard."""
    tokens = []
    row = col = 0
    for ch in text.upper():
        found = None
        for r, keys in enumerate(KEY_ROWS):
            if ch in keys:
                found = (r, keys.index(ch))
                break
        if found is None:
            continue
        tr, tc = found
        while row < tr:
            tokens.append("d")
            row += 1
        while row > tr:
            tokens.append("u")
            row -= 1
        width = len(KEY_ROWS[tr])
        right = (tc - col) % width
        left = (col - tc) % width
        if right <= left:
            tokens.extend(["r"] * right)
        else:
            tokens.extend(["l"] * left)
        col = tc
        tokens.append("x")
    if finish:
        tokens.append("p")                  # OPTIONS = Done
    return " ".join(tokens)


# (output name, fixture folder, data folder, PLAYER_KEYS script, options).
# Each script starts with a wait so the first button is seen as a new press;
# it ends with a wait so the last dumped frame shows the settled screen.
SCENARIOS = [
    ("01-home-rest", "video", "data", "1600", {}),
    ("02-home-continue", "video", "data", "1500 d 1000", {}),
    ("03-home-shows-scroll", "video", "data", "1500 d d r r r r r r r r 1000", {}),
    ("04-home-movies-scrolled", "video", "data", "1500 d d d 1000", {}),
    ("05-home-generated", "gen", "empty_data", "1500", {}),
    ("06-browse", "video", "data", "1500 R 1000", {}),
    ("07-browse-filter", "video", "data", "1500 R 500 u 500 r 1000", {}),
    ("08-show-detail", "video", "data", "1500 d d x 1000", {}),
    ("09-show-seasons", "video", "data", "1500 d d x 500 u u u u r 1000", {}),
    ("10-show-poster-only", "video", "data", "1500 d d r r r r x 1000", {}),
    ("11-movie-resume", "video", "data", "1500 d d d r x 1000", {}),
    ("12-movie-long-title", "video", "data", "1500 d d d x 1000", {}),
    ("13-search-empty", "video", "data", "1500 R R 1000", {}),
    ("14-search-keyboard", "video", "data", "1500 R R 500 x 900", {}),
    ("15-search-results", "video", "data",
     "1500 R R 500 x " + type_keys("the") + " 800 d 700", {}),
    ("16-search-no-results", "video", "data",
     "1500 R R 500 x " + type_keys("zzz") + " 800", {}),
    ("17-settings", "video", "data", "1500 L 1000", {}),
    ("18-settings-keyboard", "video", "data",
     "1500 L 500 d x " + type_keys("tmdb", finish=False) + " 700", {}),
    ("19-files", "video", "data", "1500 L 500 d d d d d x 1000", {}),
    ("20-files-folder", "video", "data", "1500 L 500 d d d d d x 500 x 1000", {}),
    ("21-home-empty", "empty", "empty_data", "1500", {}),
    ("22-home-1080p", "video", "data", "1600", {"size": "1920x1080"}),
    ("23-notice-missing", "video", "data", "1600 o 300", {
        "notice": ("This file has moved or been removed.",
                   "Rescan the library, or open Files to check /data/video.", "1")}),
    ("24-notice-playback", "video", "data", "1600 o 300", {
        "notice": ("Couldn\u2019t play this file.", "This file is not a supported video.", "0")}),
]


def render(exe, fix, out_dir, name, folder, data_folder, keys, opts=None):
    opts = opts or {}
    dump = os.path.join(out_dir, "dump-" + name)
    shutil.rmtree(dump, ignore_errors=True)
    os.makedirs(dump)
    env = os.environ.copy()
    env["CINNAMONROLL_LOCAL"] = os.path.join(fix, folder)
    env["PLAYER_DATA"] = os.path.join(fix, data_folder)
    env["PLAYER_SIZE"] = opts.get("size", "1280x720")
    env["PLAYER_KEYS"] = keys
    env["PLAYER_DUMP_DIR"] = dump
    env["PLAYER_DUMP_EVERY"] = "30"         # every half second at 60 Hz
    for key in ("PLAYER_NOTICE_TITLE", "PLAYER_NOTICE_DETAIL", "PLAYER_NOTICE_MISSING"):
        env.pop(key, None)
    if "notice" in opts:
        title, detail, missing = opts["notice"]
        env["PLAYER_NOTICE_TITLE"] = title
        env["PLAYER_NOTICE_DETAIL"] = detail
        env["PLAYER_NOTICE_MISSING"] = missing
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
    for name, folder, data_folder, keys, opts in SCENARIOS:
        png, w, h = render(exe, fix, out_dir, name, folder, data_folder, keys, opts)
        print(f"{os.path.relpath(png, ROOT)}: {w}x{h}")


if __name__ == "__main__":
    main()
