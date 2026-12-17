# Changelog

All notable changes to this project are documented in this file.
The format follows [Keep a Changelog](https://keepachangelog.com/) and the
project uses [Semantic Versioning](https://semver.org/).

## [0.4.2] - 2026-12-17

### Fixed

- `file://` URIs are percent-decoded before media identification, so paths like
  `My%20Show.S01E02.mkv` resolve to the real title instead of an encoded file
  name. German `Staffel`/`Folge` markers are recognised as season/episode.
- `js_title_clean` decodes leftover percent escapes, so resolution and
  submissions only ever use the cleaned series/movie name.

## [0.4.1] - 2026-12-14

### Fixed

- "Alle Intros laden" in the VLC extension now processes the playback playlist
  instead of the temporary file itself: the temporary list ends in `.m3u`, and
  `jumpskipctl playlist` forces playlist parsing for its argument and also
  detects a `#EXTM3U` header, so suffix-less list files work too.

## [0.4.0] - 2026-12-14

### Added

- Colored segment timeline in the VLC extension: an HTML bar with one cell per
  runtime percent, distinct colors for intro/recap/outro/preview/post-credits
  and a white playhead, plus a refresh button. "Segmente anzeigen" and
  "Intro überspringen" update it as well.
- `show_segments`/`skip_current` update the timeline from the same CLI result
  instead of running a second query.

### Notes

- VLC still cannot color its own seekbar from an extension; that requires a
  Qt interface patch (see `docs/VLC-INTEGRATION.md`).

## [0.3.0] - 2026-12-14

### Added

- Title to IMDb resolution before provider queries and submissions:
  - Cinemeta search (no API key needed) and optional TMDb search
  - release-tag cleanup for the search query (`1080p`, `WEB-DL`, `x265`,
    `GROUP`, bracketed noise, years)
  - scored candidate matching with year conflict rejection
  - `--no-resolve` to disable it, `show --offline` to stay local
- `JUMPSKIP_CINEMETA_BASE` and `JUMPSKIP_TMDB_BASE` overrides.
- Shared HTTP module (`js_http_request`) used by providers, resolution and
  tests.
- Integration test covers title resolution through a mock Cinemeta.

### Fixed

- Submissions no longer go out without an IMDb id when the file name only
  carries a title; the id is resolved first.
- Titles with release tags no longer produce wrong search queries.
- `fetch` accepts options after the file path (like `submit` and `show`).

## [0.2.1] - 2026-12-14

### Fixed

- VLC extension works in VLC 3.x again: the extension used the VLC 4
  `vlc.player` namespace, so "Aktuelle Datei laden" silently failed and the
  playlist appeared empty. It now uses `vlc.input`/`vlc.object`/`vlc.var`
  with fallbacks to `vlc.player` for VLC 4.
- Playlist enumeration flattens nested trees, de-duplicates entries and falls
  back to the current item when VLC returns no normal playlist.
- Guard against builds without `io.popen`.

### Added

- Mock-VLC Lua test (`tests/test_vlc_extension.lua`) covering item detection,
  playlist flattening, CLI commands and seeking through `vlc.var`.

## [0.2.0] - 2026-12-14

### Added

- Segment submission (reporting) for IntroDB, TheIntroDB and SkipDB:
  - `jumpskipctl submit <file> --type … --start … --end …`
  - dry run by default, sending requires `--yes`
  - validation (end > start, minimum length, provider/ID requirements)
  - clear per-provider results, `409` is treated as "already submitted"
  - accepted segments are merged into the local cache
- VLC extension can now report segments: type drop-down, "Start = jetzt",
  "Ende = jetzt", a dry-run button and a real "Melden" button.
- `JUMPSKIP_INTRODB_BASE`, `JUMPSKIP_THEINTRODB_BASE`, `JUMPSKIP_SKIPDB_BASE`
  and `JUMPSKIP_ANISKIP_BASE` override the provider base URLs (self-hosting,
  tests).
- Prebuilt Linux x86_64 binaries in `dist/linux-x86_64`.
- Integration test covers submission against a mock provider.

### Changed

- `show` and `submit` accept options before or after the file path.
- The VLC extension moved the output panel down and gained a reporting area.

## [0.1.0] - 2026-12-14

First public release.

### Added

- `libjumpskip` C99 core:
  - media identity from filenames (`S01E02`, `1x02`, season folders, release
    years, IMDb ids)
  - segment model and matcher with epsilon handling for intro, recap, outro,
    preview and post-credits
  - persistent cache in an own format (`e-<fnv1a64>.json`), atomic writes,
    TTL, age/size pruning, no shared index file
  - provider layer for IntroDB, TheIntroDB, SkipDB and AniSkip (libcurl,
    jsmn, configurable priority and API keys)
- `jumpskipctl` CLI: `fetch`, `playlist`, `show`, `stats`, `prune`, `clear`,
  `cache-dir`, `config-path`; overrides for title/year/season/episode/imdb and
  `--offline` / `--force`.
- `jumpskipd` daemon: polls the VLC HTTP interface, resolves the current file
  from the cache, fetches missing segments once and seeks out of enabled
  segment types. Flags: `--dry-run`, `--no-fetch`, `--once`, `--interval`,
  `--types`.
- INI configuration with defaults (`config.ini.example`).
- Unit tests for media parsing, segment matching, cache, config and provider
  response parsing (254 provider checks), plus an integration test that runs
  `jumpskipd` against a mock VLC HTTP server.
- Documentation: README, VLC integration analysis, build and CI workflow.

### Known limitations

- VLC exposes no plugin API for timeline decorations or player-level hotkeys.
  Colored seekbar segments and an on-video skip button require a VLC patch; see
  `docs/VLC-INTEGRATION.md`.
- Provider requests are synchronous in `jumpskipctl`; the daemon performs one
  fetch per file and serves it from cache afterwards.
- AniSkip requires an explicit MAL id and episode number.

[0.1.0]: https://github.com/Noreat/vlc-jumpskip/releases/tag/v0.1.0
