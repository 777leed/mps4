<img src="docs/home.webp" alt="Cinnamonroll on PS4 showing Firefly Wedding in Continue Watching" width="100%">

# cinnamon.

**An offline media player for PS4**  
GoldHEN · [Download the latest build ↗](https://github.com/777leed/mps4/actions/workflows/build.yml)

---

I built cinnamon to watch anime on my PS4. It organizes local videos into shows and movies, remembers where I left off and works offline.

## Getting started

1. Open the latest successful build and download `Cinnamonroll-PKG` from Artifacts.
2. Extract the archive and install the `.pkg` through GoldHEN.
3. Copy your videos to `/data/video`. Give each show its own folder and leave movies at the top level.
4. Open **Settings → Rescan library**.

## Updates

From version 0.6.1, open **Settings → Software update**. Press Cross to check GitHub and again to download a newer [release](https://github.com/777leed/mps4/releases/latest). Once Ready appears, close cinnamon and install the verified package from `/data/pkg` in GoldHEN Package Installer.

## Library

Press **Options** on a title page to rename it, refresh artwork or delete videos. Highlight an episode first to manage that episode. Names are saved locally. The original files keep their names. Refreshing an episode also requests its still when a TMDB key is configured. Deletion removes videos permanently after confirmation and leaves companion files alone.

Episodes play in season and episode order. Use `S02E03` for reliable ordering. Unnumbered files follow numbered episodes in natural filename order. The next episode starts after five seconds, including across seasons within the same series. Press Circle to cancel, or Right then Cross to play now. Manual Next skips the timer.

## Controls

**Library** — L1 / R1 switch tabs · Cross selects · Square plays · Triangle toggles favorites in Browse or Details · Circle goes back  
**Playback** — Cross pauses or resumes · Circle shows the timeline · Left / Right seek  
**Paused** — Left / Right choose a control · Cross confirms · Up opens seek mode · Left / Right preview in 10-second steps · Cross jumps · Circle restores the paused picture

For episode artwork, put `S01E01-thumb.jpg` beside `S01E01.mkv` using the same filename stem.

---

Built with [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) and FFmpeg. Forked from [Orbis Mozi](https://github.com/goph-R/OrbisMozi) by goph-R.

[Build guide](docs/building.md) · [Formats](docs/formats.md) · [Credits](docs/credits.md) · [MIT license](LICENSE)
