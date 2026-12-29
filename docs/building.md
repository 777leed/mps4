# Building Cinnamonroll

The PS4 package is built on Linux. The easiest route is GitHub Actions: push
to `main` and download the **Cinnamonroll-PKG** artifact from the run. This
page covers that workflow and how to reproduce it locally.

## GitHub Actions

The workflow is [`.github/workflows/build.yml`](../.github/workflows/build.yml).

It runs on `ubuntu-24.04` and does five things:

1. Restores cached OpenOrbis, dav1d, FFmpeg and libssl 1.1 artefacts.
2. On a cache miss, downloads OpenOrbis v0.5.4, unpacks libssl 1.1 for
   `PkgTool.Core`, builds dav1d 1.4.3 as a static PS4 library, and builds
   FFmpeg 7.1.1 (with libdav1d) as static PS4 libraries.
3. Runs `make` to produce the `.pkg`.
4. Uploads the `.pkg` and `pkg.sha256` as the **Cinnamonroll-PKG** artifact.

The dependency cache key includes the hashes of `tools/build-ffmpeg.sh` and
`tools/build-dav1d.sh`, so changing either build automatically invalidates
the cache.

## Local build (Ubuntu 24.04)

Tools:

```sh
sudo apt install clang lld llvm nasm make curl xz-utils dpkg \
  meson ninja-build pkg-config libdav1d-dev
```

Everything the build needs lives in one folder, `.deps/PS4-Toolchain` by
default for CI, or any folder you pass as `PS4TC`:

```text
PS4-Toolchain/
  OpenOrbis/PS4Toolchain/     OpenOrbis v0.5.4
  dav1d-src/                  dav1d 1.4.3 source
  dav1d-ps4/                  static PS4 dav1d library
  ffmpeg-src/                 FFmpeg 7.1.1 source
  ffmpeg-ps4/                 static PS4 libraries
  ffmpeg-host/                PC libraries (only for `make host`)
  libssl11/                   libssl 1.1 for PkgTool.Core
```

Set it up:

```sh
export PS4TC=$PWD/.deps/PS4-Toolchain
mkdir -p "$PS4TC/libssl11"

# OpenOrbis PS4 Toolchain v0.5.4
curl -fL -o /tmp/openorbis.tar.gz \
  https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v0.5.4/toolchain-llvm-18.tar.gz
tar -xzf /tmp/openorbis.tar.gz -C "$PS4TC"

# PkgTool.Core is an old .NET binary that needs libssl 1.1
curl -fL -o /tmp/libssl1.1.deb \
  https://launchpad.net/ubuntu/+archive/primary/+files/libssl1.1_1.1.1f-1ubuntu2.24_amd64.deb
dpkg-deb -x /tmp/libssl1.1.deb "$PS4TC/libssl11"

# dav1d 1.4.3 for the PS4 (also run automatically by build-ffmpeg.sh)
sh tools/build-dav1d.sh "$PS4TC"

# FFmpeg 7.1.1 for the PS4 (add FFMPEG_PS4_ONLY=0 for the PC build too)
FFMPEG_PS4_ONLY=1 sh tools/build-ffmpeg.sh "$PS4TC"
```

Then build the package:

```sh
make -j"$(nproc)" PS4TC="$PS4TC"
```

The result is:

```text
IV0000-CINN00001_00-CINNAMONROLL0000.pkg
```

The Makefile copies three support modules from the toolchain's
`samples/hello_world` on first build: `right.sprx`, `libc.prx` and
`libSceFios2.prx`.

## Package identity

| Field | Value |
|---|---|
| Title | `Cinnamonroll` |
| Title ID | `CINN00001` |
| Content ID | `IV0000-CINN00001_00-CINNAMONROLL0000` |
| Version | `0.1.3` (package `APP_VER` `0.13`) |
| Category | `gd` (fake-signed homebrew) |

Changing the Title ID or Content ID makes the PS4 treat the package as a
different application.

## PC test build

`make host` builds the same player with a fake screen, sound device and
controller (`player/test/plat_null.c`). It needs `ffmpeg-host` (and the
system `libdav1d-dev` package for the PC build), so run the FFmpeg script
without `FFMPEG_PS4_ONLY=1`:

```sh
sh tools/build-ffmpeg.sh "$PS4TC"
make host PS4TC="$PS4TC"
build/player_host film.mkv 30        # play the first 30 seconds
```

Without arguments it shows the file browser, driven by a scripted controller.
Useful environment variables:

| Variable | Effect |
|---|---|
| `PLAYER_DUMP_DIR=dir` | write every 240th frame there as a PPM image |
| `PLAYER_WAV=file.wav` | write the audio that would have been played |
| `PLAYER_DUMP_EVERY=n` | write every nth frame instead |
| `PLAYER_SIZE=1920x1080` | fake screen size at start |
| `PLAYER_KEYS="d x 5000 o"` | scripted presses: `u d l r`, `x o t`, `L R`, waits in ms |
| `PLAYER_DATA=dir` | folder for `resume.txt` and `settings.txt` |
| `CINNAMONROLL_LOCAL=dir` | folder shown as the console's video folder |

## Regenerating artwork and fonts

Requires Python 3 with Pillow:

```sh
python tools/mkbrand.py          # app icon and menu logo
python tools/mkuiart.py          # assets/ui/*.png -> src/uiart.bin
```

The font atlases in `player/font_data.h` and `src/subfont.bin` are generated
by `tools/mkfont.py`; they do not need regenerating for a normal build.
