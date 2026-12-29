# Cover Flow

Settings > Customization > **Cover Flow** (off by default; `"cover_flow": true` in `config.json`).

Lists of films, shows, seasons, collections, albums, artists and playlists are shown as a row of cases standing on a
floor, the one in the middle facing you and the others turned towards it, with their reflections below:

* **DVD cases** for movies, shows, seasons and collections: black plastic, a spine with its hinge, the poster in the
  window, a clear-plastic sheen. The **selected case opens a little**: its cover swings towards you on the spine and the
  disc shows in the tray behind it (silver, with a sheen that turns).
* **Vinyl sleeves** for albums, artists and playlists: square cover art; the **record slides out** of the sleeve in
  the middle and turns slowly, its label in your accent colour.

Under the row: the title and details of the selected item (with the watched tick, resume bar or unwatched count, which
cannot sit on an open case), and a position bar. Lists that contain songs, episodes or
channels stay lists (there is nothing to put on a cover).

## The open animation

Whenever the selection changes (also when a list is first shown) the selected case, or the selected album's record, starts
**closed** and opens once the row has settled on it: a DVD case swings open, a record slides out of its sleeve. Scrolling
quickly never lets one open on the way past. The one you leave closes as it moves off. (Material 3 Expressive springs a
little past fully open before it settles.)

## Settings > Cover Flow

With Cover Flow on, Settings has a third page, **Cover Flow** (L / R or the tabs), for how it looks and feels. A on a row
goes to its next choice, Left / Right go back / forward; "Reset to defaults" puts everything back.

| Setting | Choices |
|---|---|
| Cover angle | Gentle / Normal / Steep (how far the cases beside the middle one are turned) |
| Spacing | Tight / Normal / Wide |
| Reflections | Off / Subtle / Normal / Strong |
| Animation speed | Relaxed / Normal / Snappy (scrolling, cases opening, sleeves turning) |
| DVD cases open | On / Off |
| Record slides out | On / Off |
| Discs and records spin | On / Off |
| Albums flip open | On / Off (off: an album opens as the usual track list) |
| Details under the row | On / Off |
| Position bar | On / Off |

The case size has no row here: set `cf_size` in `config.json` (`0` small, `1` normal, `2` large).

They are saved in `config.json` as `cf_size`, `cf_angle`, `cf_spacing`, `cf_reflection`, `cf_speed` (numbers) and
`cf_dvd_opens`, `cf_record_out`, `cf_spin`, `cf_flip`, `cf_info`, `cf_bar` (booleans). In the code they are
`coverflow::Tuning` (`coverflow_core.h`), filled by `ui::setCoverFlowLook`.

## Opening an album

A on an album, artist or playlist does not go to a new screen, and there is no "Opening" card to flash over the row: the
sleeve's record slides in, the sleeve **turns over** (it comes towards you, rotates and grows) and its **tracks are on the
back**, over a blurred, darkened copy of the cover; then the record slides out of the big sleeve, centred on it. The tracks
are fetched right after the first beat, so the (short) wait falls between the two beats. The "Opening" card is hidden everywhere in Cover Flow (shows, seasons and collections too: the row just stays until the
page has loaded). B turns it all back (and cancels the
fetch if it has not finished). The back is an ordinary sleeve in every style; in Liquid Glass only the selected track is glass. The tracks are the same list as always (A plays, Up / Down select, Y favourite, the add button adds to a playlist);
B, or a tap beside the panel, turns the sleeve back. Movies and shows still open as before.

## Controls

| | |
|---|---|
| Left / Right | scroll the row (hold to run through a long list) |
| L / R | a page at a time (in a music library L / R still switch Songs / Artists / Albums / Playlists) |
| A | open the middle cover |
| Left at the first cover | the sidebar |
| Down | the floating buttons: **Sort** and the **View** button (list <-> Cover Flow, remembered) |
| Touch | tap a cover: a side cover comes to the middle, the middle one opens. Swipe the row. Touch or drag the position bar to jump through a long list |
| Y / ZL / X / + / ZR | as in the list (favourite, watched, search, shuffle, refresh) |

The **View** button appears on every list that can be shown as Cover Flow, even with the setting off, so you can try
it without opening Settings. It shows where a press takes you (the cover glyph in a list, the list glyph in Cover Flow).

## Looks

One geometry, staged per UI style:

* **Plain**: a dark stage with a soft pool of accent light and a lit floor.
* **Liquid Glass**: the cases stand on their reflections; the info capsule is a glass pill; the position bar has a glass
  lens as its handle; the album panel is frosted glass over the blurred cover. All are ordinary glass surfaces, so the real refraction applies.
* **Material 3 Expressive**: the row sits on a tonal container, a primary-container platform under the selected case,
  a scalloped cookie as the record's label, the wavy position line, and a slightly under-damped spring for the
  scrolling (everything else is critically damped: a smooth glide).

## How it is built

* `src/ui/coverflow_core.h` -- pure maths, host-tested: a cover's pose from its distance to the middle (position, turn,
  depth, brightness, fade), projection of a point on a case to the 1280x720 canvas, hit tests, the scroll spring.
* `src/ui/coverflow_draw.inc` -- turns that into ImGui triangles. Every cover is cut into vertical strips, each a
  textured quad with perspective-correct corners (no 3D pipeline, no per-frame allocation). The floor reflection is the
  same strips mirrored with a fade.
* The flip: `coverflow_draw.inc` turns the selected sleeve with the same strip drawing (a pose with a half-turn, a
  growing size and a raise), so no special path; a spring (`g_panel.turn`) drives it. The back's blur is computed:
  `ImageCache::getBlurred` decodes a small copy of the cover (128 px), blurs it once on the image worker thread (three
  separable box-blur passes, a fraction of a millisecond of work) and keeps it as an ordinary cached texture, so it costs
  nothing after the first frames and is dropped with the rest of the LRU when it is not used. The panel is fed from the tracks frame that `open()` pushed (`albumPanelShown`), drawn over the parent's row.
* `main.cpp` -- which lists qualify (`coverFlowPossible`), the bigger artwork (`COVER_IMAGE_MAX_W/H`, requested only for
  the covers within `coverflow::REACH` of the selection), the View button, d-pad and touch input.
* `tests/host/test_coverflow.cpp` -- geometry, motion, drawing in all three styles, hit tests, edge cases. Run with
  `UFIN_UI_PREVIEW=<dir>` to write the scenes as images.
