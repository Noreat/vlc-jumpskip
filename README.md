# vlc-jumpskip

Standalone port of the JumpSkip idea for VLC: resolve intro, recap, outro and
preview timestamps from crowdsourced providers, cache them locally in an own
format, and make them available for playback without any network connection.

This is an independent project (own code, own cache format, own configuration).
It does not share files with `mpv-jumpskip` or any other player.

## Status

| Component | State |
|---|---|
| `libjumpskip` core (media identity, segments, cache, providers) | in progress |
| `jumpskipctl` CLI (fetch / playlist / show / prune / stats) | implemented |
| `jumpskipd` daemon that auto-skips in VLC (HTTP interface) | implemented |
| VLC Lua extension (menu entry, OSD) | planned |
| Native VLC module / patch (seekbar colors) | research |

VLC does not expose a plugin API for timeline decorations or player-level
hotkeys. The working paths are a daemon driving VLC's HTTP interface and a Lua
extension for menu/OSD; see `docs/VLC-INTEGRATION.md`.

## Install

One command for Linux and macOS (installs `jumpskipctl`, `jumpskipd`, the VLC
extension and a config template under `~/.local` / `~/.config`):

```sh
curl -fsSL https://raw.githubusercontent.com/Noreat/vlc-jumpskip/main/scripts/install.sh | sh
```

From a checkout use `./scripts/install.sh`. See [Installation details](#installation-details)
for manual paths, Windows and custom prefixes.

## Requirements

- C99 compiler, `make`, `pkg-config`
- libcurl development headers (`libcurl4-openssl-dev` on Debian/Ubuntu)

## Build

```sh
make            # builds ./jumpskipctl
make daemon     # builds ./jumpskipd
make test       # unit tests (no network access)
make integration # CLI + daemon against a mock VLC HTTP interface
```

## Installation details

`scripts/install.sh` honors `PREFIX` (default `$HOME/.local`) and the usual
`XDG_*` variables. It uses the prebuilt `dist/linux-<arch>` binaries when they
match the platform and builds from source otherwise (requires the build
dependencies above).

Manual installation:

| File | Linux | macOS | Windows |
|---|---|---|---|
| `jumpskipctl`, `jumpskipd` | `~/.local/bin` | `~/.local/bin` | build yourself |
| `jumpskip.lua` | `~/.local/share/vlc/lua/extensions/` | `~/Library/Application Support/org.videolan.vlc/lua/extensions/` | `%APPDATA%\vlc\lua\extensions\` |
| `config.ini` | `~/.config/vlc-jumpskip/` | `~/.config/vlc-jumpskip/` | `%APPDATA%\vlc-jumpskip\` |

Restart VLC afterwards and open `Ansicht -> Erweiterungen -> JumpSkip`.

## Usage

```sh
# Cache a single episode (identity parsed from the filename)
./jumpskipctl fetch "/media/Series/Show.S01E02.1080p.mkv" --duration 1420

# Cache every file of a playlist
./jumpskipctl playlist /media/series.m3u

# Report a segment (dry run first, --yes sends it)
./jumpskipctl submit "/media/Series/Show.S01E02.1080p.mkv" \
    --type intro --start 10 --end 40

# Inspect what is cached
./jumpskipctl show "/media/Series/Show.S01E02.1080p.mkv"
./jumpskipctl stats

# Housekeeping
./jumpskipctl prune
./jumpskipctl clear
```

Options such as `--season`, `--episode`, `--imdb`, `--title` and `--year`
override the values parsed from the file name; `--offline` forbids any provider
request and answers from the cache only.

## Auto-skip in VLC

VLC can be controlled through its HTTP interface:

```sh
vlc --extraintf=http --http-host=127.0.0.1 --http-port=8080 --http-password=secret
```

Start the daemon next to it:

```sh
./jumpskipd --url http://127.0.0.1:8080 --password secret
```

The daemon polls `status.json`, resolves the current file from the cache, and
seeks out of enabled segment types (`--types intro,recap,outro` by default).
`--no-fetch` forbids provider requests, `--dry-run` only logs decisions and
`--once` performs a single poll (used by the integration test). Missing
segments are fetched once and written to the same cache as `jumpskipctl`. A
segment is skipped at most once, and no skip happens while the user seeks
manually.

## Configuration

`~/.config/vlc-jumpskip/config.ini` (or `$XDG_CONFIG_HOME`):

```ini
[cache]
# empty = $XDG_CACHE_HOME/vlc-jumpskip
dir=
ttl_days=30
empty_ttl_days=3
max_entries=2000
max_age_days=180

[providers]
introdb_key=
theintrodb_key=
skipdb_key=
tmdb_key=
priority_tv=introdb,theintrodb,skipdb
priority_movie=introdb,theintrodb,skipdb
priority_anime=aniskip,introdb,theintrodb,skipdb
timeout_sec=8

[skip]
auto_skip=no
epsilon=1.0
```

## Cache format

One JSON file per movie/episode, named `e-<fnv1a64>.json` inside the cache
directory. The format is documented in `include/jumpskip/cache.h`; a corrupt or
foreign file only affects its own entry.

## Title resolution

Files usually carry only a title. Before querying or submitting, the identity
is resolved to an IMDb id (and TMDb/TVDB ids when a TMDb key is configured):

1. ids from metadata/file name are used directly
2. Cinemeta search (`v3-cinemeta.strem.io`), no key required
3. TMDb search plus `external_ids` when `tmdb_key` is set

Release tags (`1080p`, `WEB-DL`, `x265`, group names, bracketed noise, years)
are stripped from the search query, and candidates are scored by title
similarity and release year; a year conflict rejects the candidate. Disable
resolution with `--no-resolve`, and keep `show` fully local with `--offline`.

## Providers

- IntroDB (`api.introdb.app`)
- TheIntroDB (`api.theintrodb.org`)
- SkipDB (`api.skipdb.tv`)
- AniSkip (`api.aniskip.com`, requires a MAL id and episode number)

API keys are optional for reads; some providers rate-limit unauthenticated
requests. The configured priority order decides which provider is asked; all
providers are merged into one sorted segment list.

## Reporting segments

`jumpskipctl submit` reports a segment to every provider that has an API key
and supports the type. It validates the range, prints exactly what would be
sent (without keys) and only sends with `--yes`:

```sh
./jumpskipctl submit "/media/Series/Show.S01E02.mkv" \
    --type outro --start 1300 --end 1390 --duration 1420 --yes
```

Accepted submissions are merged into the local cache. `--provider introdb`
limits the attempt to one provider; `409` from a provider counts as success
("already submitted"). The VLC extension exposes the same feature with
"Start = jetzt", "Ende = jetzt", "Prüfen" and "Melden".

### Colored segment timeline

VLC has no API to paint on its own seekbar, so `jumpskipctl` cannot color the
real timeline. The extension renders an equivalent **segment bar inside the
JumpSkip panel**: intro, recap, outro, preview and post-credits get distinct
colors, the current position is shown as a white cell, and a legend maps the
colors. Use "Zeitleiste aktualisieren" after seeking; "Segmente anzeigen" and
"Intro überspringen" refresh it as well.

Coloring VLC's actual seekbar would require patching VLC's Qt interface; see
`docs/VLC-INTEGRATION.md`.

### VLC extension

```sh
mkdir -p ~/.local/share/vlc/lua/extensions
cp vlc/lua/extensions/jumpskip.lua ~/.local/share/vlc/lua/extensions/
```

Restart VLC and open `Ansicht -> Erweiterungen -> JumpSkip`. Set the path to
`jumpskipctl` in the dialog if it is not on `PATH`.

## Prebuilt binaries

`dist/linux-x86_64/` contains stripped `jumpskipctl` and `jumpskipd` builds
together with `SHA256SUMS`. They are dynamically linked against libcurl and
glibc and target current x86_64 Linux systems; building from source is always
preferred.

## Tests

`make test` runs the unit tests (including a mock-VLC Lua test for the
extension) (media parsing, segment matching, cache,
config, provider response parsing) without touching the network.
`make integration` builds both binaries and runs `jumpskipd` against a mock VLC
HTTP server, asserting that a cached intro is skipped at the right position.

## License

MIT, see `LICENSE`.
