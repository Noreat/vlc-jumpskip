# VLC integration

The core (`libjumpskip`) is player independent. This document describes how to
get the data into VLC and why a pure VLC plugin cannot provide the same feature
set as the mpv script.

## What VLC offers

| Approach | Cache + download | Auto-skip | Menu entry | OSD text | Hotkey | Seekbar segments | Skip button |
|---|---|---|---|---|---|---|---|
| `jumpskipd` + HTTP interface | yes | yes | no | no | no | no | no |
| Lua extension | yes (blocking) | no | yes | yes | no | dialog bar | no |
| Native C module / patch | yes | yes | yes | yes | yes | yes (patch) | yes (patch) |

Reasons:

- VLC's Lua API (Lua 5.1) has no timers and no way to register hotkeys or
  draw on the video surface. `vlc.osd` can only show text/icons on its own OSD
  channels, not decorate the timeline.
- VLC plugins are loaded for a capability (`interface`, `video filter`, ...).
  There is no "always active observer" capability, and the Qt timeline does not
  expose an extension point for markers. Colored segments therefore require
  changes in VLC's Qt interface (a patch) or a full custom interface plugin.
- Every approach can read the same cache produced by `jumpskipctl`.

## Option A: `jumpskipd` (recommended first step)

VLC can be controlled over HTTP:

```sh
vlc --extraintf=http --http-host=127.0.0.1 --http-port=8080 --http-password=secret
```

Useful requests:

- `GET /requests/status.json` returns `state`, `time`, `length`, `position`,
  `information.category.meta` (title, filename, etc.).
- `GET /requests/status.json?command=seek&val=<seconds>` seeks to a position.
- `GET /requests/playlist.json` returns the playlist.
- `GET /requests/status.json?command=pl_next` advances the playlist.

Daemon loop (planned):

1. Poll `status.json` about every 500 ms while `state == "playing"`.
2. Resolve the current file once (filename/title from `information`), look up
   the cache, and fetch missing segments in the background if allowed.
3. If `time` enters a segment that is enabled for auto-skip and was not skipped
   yet, call `seek` to the segment end (plus `epsilon`).
4. Never skip twice for the same segment and never during a manual seek.

This provides auto-skip and the playlist download ("Alle Intros laden") without
touching VLC internals.

## Option B: Lua extension (menu and OSD)

A Lua extension in `~/.local/share/vlc/lua/extensions/` appears under
`Ansicht -> Erweiterungen`. It can:

- run `jumpskipctl fetch ...` via `io.popen` (blocking, run it from a menu
  action and show progress in a `vlc.dialog`),
- display the active segment as OSD text,
- offer a "Skip intro" button in its dialog.

It cannot register hotkeys, cannot skip automatically (no timers) and cannot
draw on the seekbar.

The shipped extension (`vlc/lua/extensions/jumpskip.lua`) implements that
subset: "Aktuelle Datei laden", "Alle Intros laden", manual "Intro
überspringen", OSD segment display, cache stats/clear and segment reporting
with a start/end capture and a dry-run button.

It also draws a colored segment bar inside its own dialog (HTML table with one
cell per percent of the runtime, color per segment kind, white playhead). That
is the closest VLC allows without patching Qt: the real seekbar belongs to the
interface module and cannot be decorated by extensions.

## Option C: native module or patch

For feature parity with the mpv script (seekbar colors, clickable skip button,
hotkeys) VLC itself has to be extended:

- add a small C module that loads segment data for the current input,
- patch `modules/gui/qt` to paint segment ranges on the seekbar and emit skip
  actions,
- register hotkeys and expose them in the preferences.

This is the only route to identical visuals, but it ties the project to a VLC
version and requires rebuilding VLC. Track it as a separate milestone.

## Shared contract

All three approaches use the same cache produced by `jumpskipctl`:

- `jumpskipctl fetch` fills the cache (online).
- `jumpskipctl playlist` fills it for a whole playlist.
- Readers only need `e-*.json` files and the key derived by `js_media_key`.

The daemon and the Lua extension must never write the cache themselves; they
call the CLI, so the atomic write and TTL rules stay in one place.
