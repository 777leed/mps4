# Credits and licences

Cinnamonroll is released under the [MIT licence](../LICENSE).

It is a fork of [Orbis Mozi](https://github.com/goph-R/OrbisMozi) by goph-R
(MIT). The player engine in `player/` is shared upstream with PCMozi. The
original copyright notice is kept in `LICENSE`.

## Bundled components

- **FFmpeg 7.1.1** — static libraries built from upstream source by
  `tools/build-ffmpeg.sh`. FFmpeg is licensed under the LGPL 2.1 or later
  (some optional parts are GPL, but none are enabled in this build). Source:
  <https://ffmpeg.org/>. The FFmpeg build configuration and scripts are in
  this repository so the library can be rebuilt.
- **dav1d 1.4.3** — static AV1 decoder library built from upstream source by
  `tools/build-dav1d.sh`. dav1d is licensed under the BSD 2-Clause licence.
  Source: <https://code.videolan.org/videolan/dav1d>. The version, cross file
  and build options are in this repository so the library can be rebuilt.
- **OpenOrbis PS4 Toolchain v0.5.4** — used to compile the homebrew SELF and
  build the fake-signed PKG. Not distributed in this repository.
- **Noto Sans** (SIL Open Font License 1.1) — UI text.
  Licence: `player/fonts/NotoSans-LICENSE.txt`.
- **DejaVu Sans Bold** — subtitle text.
  Licence: `player/fonts/DejaVu-LICENSE.txt`.
- **stb_truetype.h / stb_image_write.h / stb_image.h** — public domain / MIT.
  See `player/third_party/`. `stb_image.h` (v2.34) decodes cached JPEG/PNG
  poster and backdrop artwork.
- **TMDB, AniList and Jikan** — optional online metadata and artwork are
  fetched at runtime only when the console is online and the user leaves the
  online setting enabled. No API keys or fetched content are stored in this
  repository; results live on the console under `/data/cinnamonroll/cache/`.

## Cinnamonroll original work

- Name, app icon, menu mark and colour palette.
- Library screens, design toolkit, artwork cache and generated fallback cards
  (`src/browser.c`, `src/uikit.c`, `src/artwork.c`, `src/library.c`,
  `src/history.c`, `src/settings.c`, `src/online.c`, `src/main.c`).
- Build workflow (`.github/workflows/build.yml`), UI preview workflow, brand
  generator (`tools/mkbrand.py`) and documentation.

No Crunchyroll, Sony or Sanrio artwork, logos or code are included.
