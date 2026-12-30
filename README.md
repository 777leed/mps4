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

> **Status: 0.1.4 — cached framebuffer.** The local folder browser and the full
> playback engine are in place. The player now draws into cached memory instead
> of reading back slowly from PS4 video memory, which removes the ~60 ms
> timeline-overlay stall. The Crunchyroll-style home screen, show pages,
> Continue Watching and re-themed player overlay are the next milestones.

## What works now

- Plays MKV, MP4 and other formats from `/data/video` and its subfolders.
- H.264, H.265, AV1, VP9, MPEG-4 and more, with AAC, AC3, DTS, FLAC, Opus and
  Vorbis audio.
- Embedded and sidecar `.srt` subtitles, audio-track switching, seeking and
  resume.
- A local-only browser: no USB media access and no network shares.
- Everything is packaged as `IV0000-CINN00001_00-CINNAMONROLL0000.pkg`.

The Crunchyroll-style home, browse, show and settings screens are on the
roadmap in [docs/roadmap.md](docs/roadmap.md).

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

Create folders in `/data/video`; each folder will become a show once the
library screens land. Loose files in `/data/video` are fine too.

With GoldHEN's FTP server enabled (port 2121):

```sh
ftp> open <ps4-ip> 2121
ftp> mkdir /data/video/My Show
ftp> put My.Show.S01E01.mkv "/data/video/My Show/My.Show.S01E01.mkv"
```

Cinnamonroll creates `/data/video` and `/data/cinnamonroll` on first start.
Press **Square** in the browser to refresh the folder list.

## Controls

| Button | Browser | While playing |
|---|---|---|
| D-pad up/down | Move | Volume |
| D-pad left/right | Page up/down | 10 seconds back/forward |
| L1 / R1 | Page up/down | 10 minutes back/forward |
| Cross | Open folder / play | Show overlay |
| Circle | Back | Pause and open the menu |
| Square | Refresh list | Next audio track |
| OPTIONS | | Next subtitle track |
| Triangle | | Diagnostics line |

The player log is written to `/data/cinnamonroll/log.txt`.

## Known limits

- Decoding uses the CPU. 1080p H.264 plays well; 4K and heavy H.265 files
  will stutter or fail. AV1 uses dav1d's software decoder; 720p AV1 is the
  realistic target, while 1080p AV1 (especially 10-bit) is likely to be
  choppy on the console.
- Surround audio is mixed down to stereo.
- ASS/SSA subtitles are shown as plain text; styling and positioning are
  ignored.
- No streaming services, DRM, online metadata, USB browsing or SMB shares.

See [docs/formats.md](docs/formats.md) for the tested formats.

## Build it yourself

The package is built on Ubuntu 24.04 with clang, the OpenOrbis PS4 Toolchain
v0.5.4 and FFmpeg 7.1.1. The GitHub Actions workflow does all of this for you.
For a local build and for the PC test harness, see
[docs/building.md](docs/building.md).

## Roadmap

- **0.1.4 (this build):** cached framebuffer, smooth timeline overlay.
- **0.1.3:** lighter timeline overlay, frame-drop diagnostics.
- **0.1.2:** AV1 via dav1d, clean decoder-failure handling.
- **0.1.1:** MP4/seek fixes, input and decoder diagnostics.
- **0.1.0:** foundation, local browser, build pipeline.
- **0.2.0:** Cinnamonroll design system, home screen, poster cards, show
  pages, Continue Watching.
- **0.3.0:** re-themed player overlay, Up Next countdown, autoplay.
- **0.4.0:** optional poster art, settings, polish and release package.

Details are in [docs/roadmap.md](docs/roadmap.md).

## Credits and licence

Cinnamonroll is released under the [MIT licence](LICENSE). It is a fork of
[Orbis Mozi](https://github.com/goph-R/OrbisMozi) by goph-R; the playback
engine in `player/` is shared upstream with PCMozi.

It bundles FFmpeg (LGPL 2.1 or later), dav1d (BSD 2-Clause) and Noto Sans /
DejaVu fonts under their own licences. See [docs/credits.md](docs/credits.md).

Cinnamonroll is not affiliated with or endorsed by Crunchyroll, Sony
Interactive Entertainment or Sanrio. "PlayStation" and "PS4" are trademarks
of their owner. Use it with files you have the right to play.
