# Roadmap

Cinnamonroll is developed in small, installable milestones. Each one ends
with a `.pkg` that can be sideloaded on the PS4.

## 0.3.0 — design direction (current)

- Implement [DESIGN.md](../DESIGN.md): semantic palette and type scale,
  full-bleed Home hero with fades/scrims, shelves with focus rings and timed
  cubic motion, secondary screens, offline generated art, playback strip
  clear of subtitles, and plain-language error surfaces.
- Host preview suite covers 24 scenarios at 720p and 1080p; on-console
  performance and timing still need verification on real hardware.

## 0.2.0 — library and home screen

- Cinnamonroll design system: cards, pills, gradients, bold type.
- Scan `/data/video`: each top-level folder is a series with recursive
  episodes; loose videos are films unless named with a TV episode marker.
- Home screen with featured hero banner, Continue Watching, Shows and Movies
  rows; resume buttons on the hero and title pages.
- Browse poster grid with All/Series/Films filters and Search with the system
  keyboard plus a built-in fallback keyboard.
- Series page with backdrop, overview, season chips and episode list with
  per-episode progress; film page with Play/Resume and Start over.
- Per-file watch history stored in `/data/cinnamonroll/history.tsv`.
- Local artwork discovery (`poster`, `folder`, `cover`, `thumb`, `backdrop`,
  sidecars) with original procedural fallback cards.
- Automatic online artwork and descriptions when the PS4 is online: TMDB
  (optional key or v4 read token in Settings), AniList and Jikan. Cached in
  `/data/cinnamonroll/cache/`, local artwork wins, negative results cached.
- Settings: online toggle, TMDB key, refresh artwork/info, rescan library,
  clear history, Files fallback and About.
- UI preview renderer covers the library screens with seeded history, local
  art, cached metadata and keyboard fixtures.

## 0.1.4 — cached framebuffer

- Draw into a cached CPU framebuffer and copy it to the PS4 video buffer on
  flip. Reading back from video memory made overlay blending cost ~60 ms per
  frame; cached blending removes that stall.
- Keeps the 0.1.3 lighter overlay and timing diagnostics.

## 0.1.3 — smoother timeline overlay

- Showing the timeline no longer clears both full 1080p framebuffers; only
  black borders that could hold old overlay pixels are wiped.
- The translucent overlay gradient is blended in one tight pass, track labels
  are cached, and 1:1 conversion skips scaling interpolation.
- Diagnostics line and playback log report scale/convert and overlay timings
  plus their worst frames, to measure performance on the console.

## 0.1.2 — AV1 software decoding

- Built dav1d 1.4.3 for the PS4 and switched FFmpeg's AV1 decoder from its
  hardware-only native wrapper to `libdav1d` (CPU decode, x86 SIMD).
- Fatal video decoder errors stop playback and show the log; a startup
  watchdog stops audio-only playback if no picture arrives within 15 seconds.
- Logs now include the selected decoder (`av1 via libdav1d`).

## 0.1.1 — playback fixes

- Local files use an `lseek()`-based AVIO layer instead of `fstat()`, so MP4
  files whose `moov` atom is at the end (OBS default) open correctly.
- More playback diagnostics in `/data/cinnamonroll/log.txt` (input size,
  container, video pixel format).

## 0.1.0 — foundation

- Fork of the Orbis Mozi playback engine.
- Local-only browser rooted at `/data/video`.
- Original icon, menu mark and warm palette.
- GitHub Actions build producing `IV0000-CINN00001_00-CINNAMONROLL0000.pkg`.

## 0.4.0 — player experience

- Up Next countdown and automatic next episode.
- Resume markers on episode cards.
- Further player polish based on PS4 test feedback.

## 0.5.0 — release polish

- Release checklist, install guide and known-issues list.
- Further UI and performance tuning based on PS4 test feedback.

## Later / not planned for now

- Video-frame thumbnails are skipped for now to keep the menu fast; titles
  without local or online art use the original generated cards.
- Streaming-service integration or DRM.
- USB-drive media browsing or SMB network shares.
- "Skip intro" markers.
