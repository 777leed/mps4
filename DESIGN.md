# Cinnamonroll · Design direction

**For agents working on [777leed/mps4](https://github.com/777leed/mps4).** This is the target for the native PS4 interface, based on the 0.2.0 code. Measurements and timings below are design targets. Verify performance on hardware.

## 01 / The first five seconds

Open on a still from the last thing I watched. Let the brightest part of the image live on the right. Set the title large on the left, with a quiet line telling me exactly where I stopped. Put the controller on **Resume**. Below, show enough of my library that I can pick something else with one press of Down.

Take the cinematic composition of the full-bleed reference and the restrained translucent controls of the glass reference. Let the artwork supply the color. Cinnamonroll's signature is a thin apricot progress line against warm charcoal, repeated on the poster, episode row and player timeline. The rest should feel like a carefully typeset film catalogue.

**When a screen feels unfinished, check the crop, alignment, type and focus first.** Leave a quiet area around the title. Remove decoration before adding another surface.

- One horizontal navigation line. No sidebar, desktop window frame, profile avatar or floating search box.
- One visual lead per view. No nested panels, perimeter glows, animated wallpaper, automatic carousel or looping trailers.
- Every visible action must work with a controller. Skip decorative play circles, fake ratings, “Trending”, download buttons and service badges.
- Design the fully offline state first. The library plays local files from `/data/video`. Online metadata is optional enrichment. A disconnected console gets the same composition and controls.

## 02 / Home at rest

Use the existing **1280 × 720** logical canvas. All coordinates are logical pixels. Scale once through `uk_*`. At 1080p the multiplier is 1.5. Text coordinates below are baselines. Keep critical content between x 64 and 1216. Allow focus rings into the margin. Art and fades can bleed to the screen edges.

| Element | Position and size | Treatment |
| --- | --- | --- |
| Navigation | y 0–64, baseline 44 | Small Cinnamonroll wordmark at x 64. Start Home, Browse, Search, Settings at x 308. Space labels by 32. L1 and R1 hints at the right. |
| Backdrop | x 0, y 0, 1280 × 420 | Edge to edge under navigation. No corner radius. Preserve the right half for the subject. |
| Context | x 64, baseline 102 | “Series” or “Film”. When resuming, use “Season 2 · Episode 6” if known. |
| Title | x 64, width 600, baselines 158 and 208 | 46 px. Wrap at word boundaries. A one-line title uses the first baseline. |
| Supporting copy | x 64, width 560 | One-line title gets metadata at 194 and up to two overview lines at 224 and 248. Two-line title gets metadata at 244 and no overview. |
| Actions | x 64, y 276, height 48 | Play or Resume, then Details with a 16 px gap. Width follows measured label plus 48 px, minimum 132. |
| First shelf | x 64, heading baseline 380, art starts at y 404 | Continue Watching when available, otherwise Shows or Movies. The heading sits on the dark end of the fade. |
| Hints | y 660–720, baseline 692 | Up to three contextual button hints, aligned to x 64. Keep the background continuous with the page. |

**Example with history** — “Season 2 · Episode 6” above “The Long Crossing”, followed by “2024 · 24 min” and “Resume  12:08” beside “Details”. Use duration only when available. If the episode has no synopsis, leave the space open. Never fill it with a provider name or folder path.

**Compose the image deliberately.** Cover-crop once. Use a top fade from ink alpha 190 to 0 over 100 px, a left scrim from 240 to 0 over 820 px, and a bottom fade from 0 at y 190 to 255 at y 420. For bright images hold the left scrim at alpha 185 or above through x 500 before fading out. Check white skies and white subtitles baked into art. Keep the center-right free of a global gray wash. If the header is drawn separately, extend the art behind it or use a matching ink header. Avoid a visible seam at y 64.

**Scrolling** — Keep the header and hints fixed. Move the backdrop, its fades and copy together. Fade the header to solid ink as content passes beneath it. Keep the hero still during lateral navigation. On Down, scroll only enough to reveal the focused shelf and its heading. Return to y 0 when the hero regains focus. Derive scroll bounds from actual shelf heights, including focus clearance.

## 03 / Materials and type

Update semantic colors in `src/uikit.h`. Audit existing uses before globally replacing constants. Hex values are sRGB. For toolkit calls use opaque 0xFFRRGGBB plus the separate alpha argument.

| Role | Value | Use |
| --- | --- | --- |
| Ink | `#101012` | Page, scrims, text on light buttons |
| Raised | `#212124` | Selected list row, keyboard, pause sheet |
| Glass | `#29292D` at 82% | Secondary action over art, with a 1 px white edge at 16% |
| Paper | `#FAF6EF` | Titles, focused controls, focus ring |
| Secondary | `#CBC8C4` | Synopsis, idle navigation, ordinary labels |
| Quiet | `#A6A3A1` | Time, year, secondary hints on solid ink |
| Apricot | `#F2AB79` | Progress, current tab marker, small brand detail |
| Error | `#FFADA4` | Error heading paired with plain-language text |

Use the bundled **Noto Sans Regular**. Hierarchy comes from size, space and luminance. Avoid fake bold through repeated draws. Use sentence case except proper titles. Leave the subtitle font and subtitle controls independent.

| Role | Size / line step |
| --- | --- |
| Hero title | 46 / 50 |
| Page title | 32 / 40 |
| Shelf heading | 24 / 30 |
| Action or selected title | 20 / 26 |
| Navigation, overview, list row | 18 / 24 |
| Metadata and hints | 16 / 22 |

Measure with `uk_text_w`. Prefer wrapping, then a measured ellipsis at a valid UTF-8 boundary. Keep years and episode numbers separate from the truncating title. Test accented French, Arabic and Japanese filenames. Check glyph coverage and shaping before claiming script support. Never split a multibyte character for a monogram.

Use 4 px increments, with 8 px inside related text, 16 px between controls and 32 px between groups. Radius 8 for art, 12 for sheets, 24 for the two hero actions. Limit translucent material to controls over imagery. On solid ink, use spacing and a single active row. Build glass with alpha and a fine edge. Skip real-time blur.

## 04 / Shelves and focus

- **Continue Watching** uses 256 × 144 stills with 16 px gaps. Four complete cards plus 64 px of the fifth inside the safe width. Place a 4 px progress track inside the bottom edge. Below the image put the title at baseline +172 and episode or elapsed time at +196. Reserve 248 px between this shelf's heading and the next. Use the show's backdrop when there is no episode still.
- **Shows and Movies** use 144 × 216 posters with 16 px gaps. Seven fit comfortably. Put the selected title in one stable line below the row at baseline +244. Reserve 296 px between headings. Keep poster art clean. Put text on generated covers when art is absent.
- **Short shelves** stay left aligned at their normal size. Hide empty shelves and remove their navigation stops. Only show a partial next card when more content exists. Clamp the last scroll position so the final card is fully visible.
- **Focus** belongs to exactly one actionable element. Draw a 2 px ink separator outside the artwork and a 3 px paper ring outside that. Lift the focused card 3 px. Reserve at least 8 px above it and 5 px on other edges inside the clip. Draw the selected card last. Keep neighbors fixed.
- **Actions** use paper fill and ink text only while focused. Unfocused actions use glass and paper text. When focus moves to a shelf, both hero buttons settle to glass. A 24 × 3 apricot line under the current tab indicates location, never controller focus.
- **Lists** invert the active row to paper and ink. For a selected filter or season that has lost focus, keep a small apricot marker and a text or shape cue. Do not use color alone to distinguish focus.

## 05 / Motion that follows the thumb

Update the selected item on the input frame. Draw its ring immediately, even during scrolling. Animate the supporting movement. The user must be able to reverse direction or press Cross halfway through a transition and get the newly selected item.

| Event | Target | Behavior |
| --- | --- | --- |
| Focus arrives / leaves | 90 / 75 ms | Lift 0 → −3 px and settle back. Fixed bitmap size. |
| Confirm | 65 ms | Brief fill change. Dispatch the action immediately. |
| Horizontal reveal | 135 ms | Move the shelf only when the next selection needs room. |
| Shelf change | 175 ms | Move vertically to the nearest fully visible position. |
| Enter Details | 160 ms | Reuse the backdrop where possible. Bring copy up 8 px. |
| Back | 120 ms | Restore the previous selection and offset immediately. Settle copy by 6 px. |
| Player controls | 100 ms in / 140 ms out | Fade the control strip only. Keep video and subtitles stationary. |

Use elapsed time from `plat_time_us()`. For bounded movement use `u = clamp(elapsed / duration, 0, 1)` and `ease = 1 - (1-u)^3`. Start from the current rendered value on retarget. Snap exactly to the destination at completion. Keep one owner per animated property. Replace the corresponding `smooth_to` call if switching to a timed tween.

During the existing ~110 ms directional repeats, shorten horizontal travel to 85 ms and suppress repeated lifts until release. Keep focus visible by clamping the viewport to include the new target. Never queue transitions, bounce at edges, delay navigation for a fade or animate all cards on entry. Provide a zero-duration path for testing and reduced motion.

## 06 / Controller and secondary screens

Preserve the actual handlers in `src/browser.c`. Generate hints from the active context. A screen change must not leak the same press into the new screen.

| Context | Required behavior |
| --- | --- |
| Top-level screens | L1 / R1 cycle Home, Browse, Search and Settings. D-pad stays in content. Circle follows the existing back behavior. |
| Home | Left / Right choose hero action or move within a shelf. Up / Down remember each shelf's selection. Cross activates the action, resumes a Continue card or opens a poster. Square plays directly. |
| Browse | Keep six columns. With 156 × 234 posters and 22 px gaps, start at x 117 for a centered grid. Align filters to the grid. Leave clearance above the first row for the lifted ring. Clamp incomplete last rows. |
| Search | Keep the seven-column results layout. Show the query and one edit hint. Square edits. Use the system keyboard and preserve the built-in fallback with Square delete, Triangle clear and Options finish. Cancel restores the previous query and focus. |
| Series | Reuse the hero crop and left edge. Put Resume or Play first, then season selection and a vertical episode list. Align episode numbers, title and progress in stable columns. Keep the selected season visible while traversing episodes. |
| Film | Keep the hero composition. Offer Start over only with saved progress. Give the synopsis room below the actions. Never stretch a single poster across the entire screen. |
| Settings and Files | Use a simple list. Align values to the right. Reserve a second line for the selected setting's explanation. Mask credentials. Keep raw filenames and paths available in Files. |

On return from playback or Details, restore the previous screen, shelf, selection and scroll. Resolve by stable media identity when a scan or history change reorders items. If an item disappears, choose the closest valid neighbor, then the closest populated shelf. Refresh progress without replaying entrance motion.

### Playback

Let the picture fill the screen. On Cross show a shallow bottom fade, title, elapsed time, a thin apricot timeline and duration. Keep the subtitle region clear by moving the strip above visible subtitle bounds when needed. Keep diagnostics behind Triangle. Circle pauses and opens the menu. Never display a fictitious Cross-to-pause hint.

Preserve D-pad volume and ±10 second seeks, L1 / R1 ±10 minute seeks, Square audio and Options subtitles. On track changes show one compact label such as “Audio · French” for about 1.5 seconds. Replace an existing message in place. While seeking, update the time immediately. Avoid thumbnail extraction or backdrop work during playback.

## 07 / Offline art direction

1. Use local artwork first, then valid cached artwork. Online enrichment may improve a later frame. Never wait for a network response before showing a title.
2. With a poster alone, place the intact portrait on the right of a quiet generated backdrop. With a backdrop alone, use it for the hero and a generated cover if a portrait crop would lose the subject.
3. With neither, use `art_draw_generated` with a stable item key. Choose a muted pair such as plum/ink, pine/slate or clay/espresso. Place a single large cropped arc on the right, echoing a cinnamon swirl. Keep the title live and high contrast. Vary the palette deterministically. Never randomize on redraw.
4. When better artwork arrives, replace it at the same bounds after navigation settles. Keep focus, scroll and text geometry stable. Skip crossfading if it requires another full-size surface.

| State | Copy and action |
| --- | --- |
| Empty library | “Your library is empty” · “Add a film or series folder to /data/video.” Cross rescans. Square opens Files. |
| No results | “No matches for ‘…’” · Square edits the query. |
| Missing description | Omit the paragraph and keep actions anchored. |
| Network unavailable | Continue silently with local and cached data. Surface provider errors only where the user requested metadata. |
| Missing file | “This file has moved or been removed.” Return to the library and offer the existing rescan route. |
| Playback failure | “Couldn’t play this file.” Show a verified reason when known. Circle returns to the previous selection. |

## 08 / Native implementation guardrails

| File | Responsibility |
| --- | --- |
| `src/uikit.h`, `src/uikit.c` | Centralize palette, spacing, text measurement, clipping, gradients and shared shapes. |
| `src/browser.c` | Start with `draw_ring`, `draw_action_button`, `draw_topbar`, `home_draw` and the shelf helpers. Update geometry, scroll targets and clip bounds together. Preserve input and history. |
| `src/artwork.c` | Keep crop, decode, generated artwork and eviction here. The current cache has 36 slots and a 30 MiB byte budget. |
| `src/plat_ps4.c`, `player/ui.c` | Respect staging, presentation and the player's separate scaling model. Keep library coordinates out of subtitle and playback calculations. |

The artwork cache keys include **width and height**. A zoom animated by changing the destination size can cause a decode or resize on every frame. Translate fixed-size artwork, animate a ring or change a fill. Avoid per-frame font-size changes for the same reason. Cull offscreen cards before calling artwork helpers. Balance every clip with a reset or restore.

Profile cold and warm navigation separately. A cache miss can perform synchronous work. Keep disk reads and decoding out of repeated animation work. If profiling shows stalls, draw the fallback immediately and schedule bounded preparation outside the input path. Avoid holding the library lock across slow work. Validate item identity before applying late results.

Aim for a 16.7 ms navigation frame where practical. If that fails, prioritize consistent 33.3 ms pacing and immediate input over effects. Measure on PS4. Log frame intervals and cache misses during a long hold. Remove decorative fades first, then lift, then shorten scrolling. **Never sacrifice focus visibility, subtitle legibility or playback stability.** The host preview cannot establish console performance.

## 09 / Review before merging

Implement Home and the shared controls first. Capture the resting frame, a focused shelf and a no-art library before extending the design. Review at 720p and 1080p, then from across the room.

- [ ] At a glance I can name the title, find focus and predict what Cross will do.
- [ ] White artwork, dark artwork, poster-only and entirely generated libraries all read clearly.
- [ ] A long two-line title cannot collide with metadata, actions or the next shelf.
- [ ] Empty, one-item and long libraries have no dead stops, clipped rings or blank scroll ranges.
- [ ] Hold Right for five seconds, reverse, then press Cross mid-scroll. The correct item opens. Circle restores the same place.
- [ ] Search cancellation, season changes, rescans and return from playback preserve sensible focus.
- [ ] A cold offline launch reaches usable controls without metadata. Late images cause no layout shift.
- [ ] A subtitled video remains readable during seeks and track changes. Compare frame drops with the unmodified build.
- [ ] Record the build, hardware, resolution and measured timings. Mark checks that could only be run on the host.

If the design needs a paragraph explaining where focus is, fix the frame.
