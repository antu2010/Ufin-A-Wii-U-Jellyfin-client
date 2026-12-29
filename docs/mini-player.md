# Mini player

A song picked in the menus plays **in the menus**: a player bar floats at the bottom of every list, and you keep browsing.

## What you get

* **The bar**: the cover, title and artist, the time, a progress line (touch it to seek) a waveform, and six buttons: previous, play / pause,
  next, **stop**, **volume**, and the full player. Lists give up one row for it; the floating buttons move up; Cover Flow shrinks its info
  capsule to a one-line pill and hides its position bar while the bar is there. In every UI style (plain panel, glass pill, M3E
  tonal container with a cookie play button).
* **The full player** (the old Now Playing screen) is the same player maximized: the bar's full-screen button, a tap on the cover
  or title, or **-** on the pad. **B on it does not stop the music: it takes you back to the menus** and the bar.
* **Stopping**: the bar's stop button, or **B on a top-level list** (nowhere further back to go; the hint says "Stop music").
  B in any sub-menu still goes back.
* **Another song** picked while one plays takes over: its queue replaces the current one. A **video** picked while music plays
  stops the music first, then opens. Signing out or switching profile stops the music.
* While a song starts, the bar says "Loading..." / "Buffering 3 / 15 s" instead of a card flashing over the menus; no "Updating"
  card appears after it ends either.

## Controls in the menus

| | |
|---|---|
| Touch the bar | the buttons; the progress line seeks; the cover / title open the full player |
| R stick Left / Right | previous / next track |
| R stick Down | play / pause |
| R stick click | open / close the volume flyout (then R stick or D-pad Up / Down) |
| - | the full player |
| B (top-level list) | stop the music |

(R stick Up is still "add to a playlist" on a song.)

**Settings > Settings > Mini player** (on by default): off gives the old behaviour -- the full player opens and B stops.

## How it works

Nothing new runs in the background and no thread was added (a plain `std::thread` is known to freeze Cemu here, and the audio device
has to be opened and closed on the main thread). Playback is the same blocking `Player::play` inside `playQueue`. What changed:

* `main()`'s loop body is now a lambda, `runFrame`, also stored in `g_mini.menuFrame`.
* While a session is **minimized**, the player's idle callback runs `g_mini.menuFrame()` -- one frame of the whole app: pad, touch,
  menus, drawing -- instead of drawing Now Playing. So the menus run *inside* the playing song's loop.
* `PlaybackControl::pollMinimized` replaces reading the pad: the menus leave commands in `g_mini` (pause, seek, next / previous,
  stop) and the next `poll` carries them out.
* Everything that starts music goes through `App::startMusic`: with nothing playing it starts the session; with music playing it
  parks the new queue in `g_mini.replacement` and ends the current track, and `playQueueLoop` swaps it in.
* The audio itself is fed by the player's own decode thread, so a slow menu action (a big library load) does not starve it.

The geometry, touch tests and the B rule are pure (`src/ui/miniplayer_core.h`, tested in `tests/host/test_miniplayer.cpp`); the
drawing is `src/ui/miniplayer_draw.inc`. `tests/host/check_main_syntax.sh` type-checks `main.cpp` on the host (see its header).
