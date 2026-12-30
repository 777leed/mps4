# Changelog

All notable changes to Cinnamonroll are listed here.

## 0.3.0 — design direction

- Implemented [DESIGN.md](DESIGN.md) across the native interface: Ink,
  Raised, Glass, Paper, Secondary, Quiet, Apricot and Error semantic colours;
  Noto Sans Regular type scale; 8/12/24 radii and measured button widths.
- Home rebuilt around a full-bleed hero, top ink fade, bright-safe left
  scrim, bottom floor fade and a single horizontal navigation line. Hero
  copy and actions scroll together with the backdrop; header fades to solid
  Ink; returning to the hero restores the top.
- Shelves: Continue Watching 256x144 stills with inset 4px apricot progress,
  poster rows with a stable selected title line, hidden empty shelves,
  clamped scroll bounds and three-screen focus ring (paper + ink separator)
  with a 3px lift drawn last.
- Timed cubic ease-out motion from `plat_time_us()`: focus lift/settle,
  135ms shelf reveal (85ms repeat without lifts), 175ms shelf changes,
  160ms Details copy entry, 120ms back settle and 100/140ms playback strip
  fades, with a reduced-motion zero-duration path.
- Browse keeps a six-column centered grid with filter chips; Search keeps
  seven columns, shows the query with one edit hint, Square edits, and
  Cancel restores the previous query and focus; series pages align episode
  columns with season chips; film pages show Start over only with saved
  progress; Settings and Files use simple lists with right-aligned values
  and masked credentials; the selected setting's explanation stays visible.
- Original generated artwork rewritten with muted plum/ink, pine/slate and
  clay/espresso palettes, a large cropped arc on the right, live wrapped
  titles on covers and poster-only heroes composed over a quiet backdrop.
- Playback strip: Cross shows a shallow fade with title, elapsed time, thin
  apricot timeline and duration; the strip moves above text or picture
  subtitles when needed; track/seek/volume/continue messages replace one
  compact label in place for about 1.5 seconds. Video and subtitles stay
  stationary; Circle still pauses and opens the pause sheet, now in the
  Raised/Paper palette, and Triangle keeps diagnostics.
- Friendly error surfaces for missing files (Cross rescans, Square opens
  Files, Circle returns) and playback failures (verified reason when known,
  Circle returns to the previous selection).
- Host UI previews now cover 24 scenarios at 720p and 1080p, including
  bright, poster-only, backdrop-only and fully generated libraries, search
  and settings keyboards, empty folders, error notices and long titles.

## 0.2.0 — library and home screen

- New Cinnamonroll interface in a 1280x720 design space: Home, Browse, Search,
  Settings, series and film pages, plus the raw Files browser as a fallback.
- Library scan: folders in `/data/video` become series (episodes collected
  recursively, release tags cleaned from titles); loose videos become films
  unless their names carry an episode marker such as `S01E02`.
- Home screen with featured hero banner, Continue Watching, Shows and Movies
  rows; Browse poster grid with All/Series/Films filters; Search with the
  system keyboard and a built-in fallback keyboard.
- Series page with backdrop, overview, season chips and episode list with
  resume progress; film page with Play/Resume and Start over.
- Per-file watch history in `/data/cinnamonroll/history.tsv`; playback resumes
  from the saved position and finished titles leave Continue Watching.
- Original procedural poster/backdrop cards for titles without artwork, plus
  local artwork discovery (`poster`, `folder`, `cover`, `backdrop`, sidecars).
- Automatic online artwork and descriptions when the PS4 is online: TMDB
  (optional API key or v4 read token entered in Settings), then AniList and
  Jikan without keys. Results are cached under `/data/cinnamonroll/cache/`,
  local artwork wins, and negative lookups are cached.
- Settings: online artwork toggle, TMDB key, refresh artwork and info, rescan
  library, clear watch history, Files fallback, About.
- Embedded `stb_image` for JPEG/PNG artwork decoding.
- UI preview workflow now renders the new screens with cached metadata, local
  art, watch history and fallback keyboard fixtures.

## 0.1.4 — cached framebuffer

- Draw video, subtitles, menus and the timeline overlay into a cached CPU
  framebuffer, then copy the finished frame to the video buffer once per flip.
- Reading pixels back from the PS4 video buffers was extremely slow; the
  timeline overlay took ~60 ms per frame. Blending now happens in cached memory.
- Diagnostics from 0.1.3 reported overlay and scale timings to find this.

## 0.1.3 — smoother timeline overlay

- Stopped clearing the whole screen when the timeline appears or disappears;
  only old overlay pixels in black borders are wiped.
- Blended the overlay gradient in one pass, cached track labels and avoided
  scaling filters for 1:1 output.
- Added scale/overlay timing diagnostics to the stats line and log.

## 0.1.2 — AV1 software decoding

- Built dav1d 1.4.3 for the PS4 and switched FFmpeg's AV1 decoder to
  `libdav1d` (CPU decode with x86 SIMD).
- Fatal video decode errors and a 15-second no-picture watchdog stop playback
  cleanly instead of continuing with audio only.

## 0.1.1 — playback fixes

- Added an `lseek()`-based local input layer so OBS-style MP4 files open.
- Enabled AV1 parsing and added input/container/video diagnostics.

## 0.1.0 — foundation

- Forked the Orbis Mozi playback engine (FFmpeg 7.1.1, OpenOrbis v0.5.4).
- Renamed the application to **Cinnamonroll** with Title ID `CINN00001` and
  config folder `/data/cinnamonroll`.
- Replaced the network/share browser with a local-only folder browser rooted
  at `/data/video`.
- Added original Cinnamonroll app icon and menu mark generated by
  `tools/mkbrand.py`.
- Shifted the menu backdrop from blue to espresso, cinnamon and strawberry
  glaze.
- Added GitHub Actions workflow that builds and uploads the fake-signed PKG.
