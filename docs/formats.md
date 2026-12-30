# What plays

Cinnamonroll uses the FFmpeg playback engine inherited from Orbis Mozi. That
engine has been tested on a PS4 Pro, and reported working on a base PS4
(1080p H.264 with no dropped frames). Decoding is done on the CPU, so the
limits depend on the console and the bitrate.

## Tested formats (upstream engine)

| Video | Tested as | Audio in the clip | Container |
|---|---|---|---|
| H.264 | 720p, 720p 60 fps, 1080p 18 Mbit/s | AAC, AC3 5.1 | MKV, MP4, FLV |
| H.264 10-bit | 720p | AAC | MKV |
| H.265 (HEVC) | 720p, 1080p | AAC | MKV |
| H.265 10-bit | 1080p | AAC | MKV |
| MPEG-4 (Xvid) | 624x352 | MP3 | AVI |
| MPEG-4 (DivX 3) | 624x352 | MP3 | AVI |
| MPEG-4 | 720p | AC3 | MKV |
| MPEG-2 | DVD (PAL), 720p | AC3, MP2 | MPEG-PS, MPEG-TS |
| VP9 | 720p, 1080p | Opus | WebM |
| VP8 | 720p | Vorbis | WebM |

| Audio | Tested as |
|---|---|
| AAC | stereo (48 kHz and 44.1 kHz) |
| AC3 | stereo and 5.1 |
| E-AC3 | 5.1 |
| DTS | 5.1 |
| FLAC | 5.1 |
| MP3, MP2, Opus, Vorbis | stereo |

| Subtitles | Tested as |
|---|---|
| SubRip (SRT) | tracks inside an MKV, with accented letters; external `.srt` |
| ASS/SSA | tracks inside an MKV (text only, styling ignored) |
| PGS, VobSub, DVB | picture subtitles, drawn where the disc had them |

Also built in but not tried on the console by upstream: VC-1, WMV3, MJPEG and
MPEG-1 video; TrueHD, WMA and PCM audio; MP4 timed text and WebVTT subtitles;
ASF/WMV and OGG containers.

## Added in Cinnamonroll 0.1.2

- AV1 video in MKV and MP4 is decoded by the software **libdav1d** decoder
  (dav1d 1.4.3, with its x86 SIMD paths). FFmpeg 7.1.1's own `av1` decoder is
  hardware-only, so it could not decode on the PS4; it is no longer built in.
  There is no AV1 hardware decode on the console: 720p is the realistic
  target, 1080p will often be choppy, and 1080p 10-bit is heavier still.
- The player logs which decoder was selected (`video: av1 via libdav1d ...`).
  Fatal decoder errors now stop playback and show the log instead of leaving
  sound playing over a black screen; the same happens if no picture appears
  within 15 seconds.

## Added in Cinnamonroll 0.1.1

- Local files are read through an `lseek()`-based input layer rather than
  FFmpeg's `fstat()`-sized file protocol. MP4 files with the `moov` atom at
  the end (the OBS default, and FFmpeg's default MP4 layout) now open
  correctly instead of reporting `moov atom not found`.

Multichannel audio is mixed down to stereo.

## Limits

- 4K and heavy H.265 files are not expected to play smoothly.
- AV1 uses CPU decoding via dav1d. 1080p AV1, especially 10-bit, may drop
  frames or stutter on both base and Pro consoles.
- Text subtitles are shown as plain text; ASS styling and positioning are
  ignored.
- An external subtitle file is picked up when it has the exact video name and
  the `.srt` extension (`Film.mkv` and `Film.srt`). UTF-8 and UTF-16 are
  recognised; other encodings are read as Windows-1250.
- The player switches the screen to 1280x720 for sources up to 720p and to
  1920x1080 for larger ones.
- Jumps land on the nearest keyframe; changing audio track jumps back to the
  last keyframe.
- The player engine still remembers only the last position; the library
  keeps per-file watch history in `/data/cinnamonroll/history.tsv` and uses
  it for Continue Watching and resume points.
