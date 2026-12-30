# Roadmap

Cinnamonroll is developed in small, installable milestones. Each one ends
with a `.pkg` that can be sideloaded on the PS4.

## 0.1.4 — cached framebuffer (current)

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

## 0.2.0 — library and home screen

- Cinnamonroll design system: cards, pills, gradients, bold type.
- Scan `/data/video`: each folder is a show, loose videos are movies.
- Home screen with hero banner, Continue Watching, All Shows and Movies rows.
- Browse grid and show page with episode list.
- Per-file watch history stored in `/data/cinnamonroll/history.tsv`.
- Optional poster art: `poster.jpg` / `folder.jpg` in a show folder, or a
  same-named `.jpg` beside a loose video.
- Settings screen: autoplay, clear history, about.

## 0.3.0 — player experience

- Re-themed overlay and pause menu.
- Up Next countdown and automatic next episode.
- Resume markers on episode cards.

## 0.4.0 — polish

- Manual poster picker or cached frame thumbnails (if CPU cost is acceptable).
- UI preview renderer in CI for 720p and 1080p screens.
- Release checklist, install guide and known-issues list.

## Not planned

- Streaming-service integration, DRM or online metadata scraping.
- USB-drive media browsing or SMB network shares.
- "Skip intro" markers.
