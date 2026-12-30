## Experimental read-only NTFS USB • 0.3.5

This build uses native libkernel read-only device I/O on PS4. The host image tests exercise the parser through POSIX. Report the full N1/N2 hex result if the console refuses access.

Connect the SSD, open **Settings → Files**, then press **Triangle**. Cross plays a video, Square scans again, Circle returns to local files. Keep the drive connected until playback stops. Resume history stays on the console. No formatting, filesystem mount, recovery, or drive writes.

This branch lists visible external da devices and p/x/s partitions in /dev, then tries da1 through da7 and their first eight p/x/s partitions directly for the first supported NTFS volume (whole disk, primary MBR or GPT, 512-byte logical sectors). On failure, the screen reports visible USB nodes or the directory error. See /data/cinnamonroll/log.txt for per-device diagnostics. Firmware permissions or an incompatible USB enclosure can prevent detection. There is no privilege escalation. The scan is synchronous and may pause the UI. It reads at most 262144 MFT records and shows at most 4096 videos as a flat list, including files in hidden folders or the recycle bin. Duplicate names may look alike. Use trusted, cleanly ejected drives only.

Ordinary uncompressed files only. Sparse, encrypted, multi-attribute, heavily fragmented or very long names may be missing. Embedded tracks use the normal player. No external subtitles, automatic Home import or artwork scanning on NTFS yet. The image test checks byte reads and seeks, not hardware access or video decoding. Test on console before relying on this build.

<p align="center">
  <img src="sce_sys/icon0.png" width="160" height="160" alt="Cinnamonroll icon">
</p>

<h1 align="center">cinnamonroll</h1>

<p align="center">
  A cozy, Crunchyroll-inspired local video player for jailbroken PlayStation 4.
</p>

Cinnamonroll plays your own MKV and MP4 files from `/data/video` on a PS4
running GoldHEN. It is built as a native homebrew `.pkg` with the OpenOrbis
toolchain and FFmpeg, and is based on the playback engine of
[Orbis Mozi](https://github.com/goph-R/OrbisMozi).

> **Status: 0.3.0 — design direction.** Cinnamonroll's interface has been
> rebuilt around the cinematic direction in [DESIGN.md](DESIGN.md): a
> full-bleed hero with a quiet left scrim, one horizontal navigation line,
> crisp shelves and focus rings, glass controls over art, timed cubic motion
> and a restrained playback strip that stays clear of subtitles. Error
> screens explain missing files and playback failures in plain language.
> When the PS4 is online it automatically fetches artwork and descriptions
> from TMDB (optional key), AniList and Jikan, caches them on the console,
> and falls back to original generated cards when offline or unmatched.

## What works now

- Plays MKV, MP4 and other formats from `/data/video` and its subfolders.
- H.264, H.265, AV1, VP9, MPEG-4 and more, with AAC, AC3, DTS, FLAC, Opus and
  Vorbis audio.
- Embedded and sidecar `.srt` subtitles, audio-track switching, seeking and
  resume.
- Library view: each top-level folder becomes a series; loose videos become
  films. Home, Browse, Search, series/film pages and Settings are all driven
  by the controller, with a single focus ring and cinematic fade/scrim
  composition at 720p and 1080p.
- Continue Watching and per-file resume stored in
  `/data/cinnamonroll/history.tsv`; return from playback restores the page,
  shelf and selection.
- Automatic online artwork and descriptions (TMDB, AniList, Jikan) while
  online, cached in `/data/cinnamonroll/cache/` so later starts are instant
  and offline-friendly. Local artwork always wins.
- Original generated poster and backdrop cards for unmatched titles, with
  quiet palettes, a cropped cinnamon arc and live titles.
- Playback controls: Cross shows a shallow bottom strip with title, elapsed
  time, thin apricot timeline and duration, moved above visible subtitles;
  track changes show one compact label for about 1.5 seconds. Missing files
  and playback failures show clear error screens with return/rescan actions.
- Local-only media: no USB media access and no network shares or video
  streaming.
- Everything is packaged as `IV0000-CINN00001_00-CINNAMONROLL0000.pkg`.

Details of upcoming milestones are in [docs/roadmap.md](docs/roadmap.md).

## Download and install

Every push to `main` builds the package on GitHub Actions.

1. Open the latest successful **Build PS4 package** run on the
   [Actions page](https://github.com/777leed/mps4/actions).
2. Download the **Cinnamonroll-PKG** artifact and unzip it.
3. Copy the `.pkg` to a USB drive (FAT32 or exFAT) or send it to the console.
4. Make sure GoldHEN is running, then open
   **Settings → Debug Settings → Game → Package Installer**.
5. Choose the package source (USB, or HDD for `/data/pkg`), select the
   Cinnamonroll package and install it.
6. Start **Cinnamonroll** from the PS4 home screen.

Homebrew packages are fake-signed, so GoldHEN must be active. When installing
a newer test build, delete the old Cinnamonroll first if the installer refuses
to overwrite it. Your videos and settings stay in `/data`.

## Put videos on the console

Create folders in `/data/video`; each top-level folder becomes a series and
videos inside it (including subfolders such as `Season 1`) are scanned as
episodes. Loose videos directly in `/data/video` become films unless the name
contains a TV marker like `S01E02`.

Artwork is optional:

- Put `poster.jpg`/`poster.png` and `backdrop.jpg`/`backdrop.png` in a series
  folder, or a same-named image beside a loose film (for example
  `Sintel (2010).png`).
- When the PS4 is online, missing posters and descriptions are fetched
  automatically from TMDB, AniList and Jikan and cached under
  `/data/cinnamonroll/cache/`. Local files always take priority. A TMDB API
  key or v4 read token can be entered on the console in **Settings → TMDB API
  key**; AniList and Jikan need no key.

With GoldHEN's FTP server enabled (port 2121):

```sh
ftp> open <ps4-ip> 2121
ftp> mkdir "/data/video/My Show"
ftp> put My.Show.S01E01.mkv "/data/video/My Show/My.Show.S01E01.mkv"
```

Cinnamonroll creates `/data/video` and `/data/cinnamonroll` on first start.
Use **Settings → Rescan library** after adding or removing files (the raw
**Files** browser remains available as a fallback).

## Controls

| Button | Library screens | While playing |
|---|---|---|
| D-pad | Navigate rows, cards and lists | Up/down: volume; left/right: 10 seconds back/forward |
| L1 / R1 | Switch Home, Browse, Search, Settings | 10 minutes back/forward |
| Cross | Select, open, play, type | Show the control strip |
| Circle | Back / up one level | Pause and open the menu |
| Square | Play selected title; edit search; delete in keyboard | Next audio track |
| OPTIONS | Finish on-screen keyboard | Next subtitle track |
| Triangle | Clear on-screen keyboard | Diagnostics line |

The player log is written to `/data/cinnamonroll/log.txt`; settings and watch
history are in `/data/cinnamonroll/settings.txt` and `history.tsv`.

## Known limits

- Decoding uses the CPU. 1080p H.264 plays well; 4K and heavy H.265 files
  will stutter or fail. AV1 uses dav1d's software decoder; 720p AV1 is the
  realistic target, while 1080p AV1 (especially 10-bit) is likely to be
  choppy on the console.
- Surround audio is mixed down to stereo.
- ASS/SSA subtitles are shown as plain text; styling and positioning are
  ignored.
- Online artwork and descriptions are optional and only for `/data/video`
  titles; Cinnamonroll never browses remote video. No streaming services, DRM,
  USB browsing or SMB shares.
- Video-frame thumbnails are not generated yet; unmatched titles use original
  procedural cards.

See [docs/formats.md](docs/formats.md) for the tested formats.

## Build it yourself

The package is built on Ubuntu 24.04 with clang, the OpenOrbis PS4 Toolchain
v0.5.4 and FFmpeg 7.1.1. The GitHub Actions workflow does all of this for you.
For a local build and for the PC test harness, see
[docs/building.md](docs/building.md).

## Roadmap

- **0.3.0 (this build):** DESIGN.md overhaul across Home, shelves, focus,
  Browse, Search, series/film pages, Settings, Files, playback strip, pause
  menu, generated art and error screens.
- **0.2.0:** library and home screen, Continue Watching, automatic online
  artwork/metadata with offline cache and generated fallback cards.
- **0.1.4:** cached framebuffer, smooth timeline overlay.
- **0.1.3:** lighter timeline overlay, frame-drop diagnostics.
- **0.1.2:** AV1 via dav1d, clean decoder-failure handling.
- **0.1.1:** MP4/seek fixes, input and decoder diagnostics.
- **0.1.0:** foundation, local browser, build pipeline.
- **0.4.0:** player experience (Up Next countdown, autoplay), polish and
  release checklist based on PS4 test feedback.

Details are in [docs/roadmap.md](docs/roadmap.md).

## Credits and licence

Cinnamonroll is released under the [MIT licence](LICENSE). It is a fork of
[Orbis Mozi](https://github.com/goph-R/OrbisMozi) by goph-R; the playback
engine in `player/` is shared upstream with PCMozi.

It bundles FFmpeg (LGPL 2.1 or later), dav1d (BSD 2-Clause), stb_image
(public domain / MIT) and Noto Sans / DejaVu fonts under their own licences.
See [docs/credits.md](docs/credits.md).

Cinnamonroll is not affiliated with or endorsed by Crunchyroll, Sony
Interactive Entertainment or Sanrio. "PlayStation" and "PS4" are trademarks
of their owner. Use it with files you have the right to play.
