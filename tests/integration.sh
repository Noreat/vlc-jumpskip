#!/bin/sh
# Integration test: cache + CLI + jumpskipd against a mock VLC HTTP interface.
# No network access, no real VLC required.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d)
CACHE="$TMP/cache"
LOG="$TMP/requests.log"
PORT=${PORT:-18080}
PROVIDER_PORT=${PROVIDER_PORT:-18081}
MEDIA="/media/Test.Show.S01E02.mkv"
PID=""
PROVIDER_PID=""

cleanup() {
    if [ -n "$PID" ]; then kill "$PID" 2>/dev/null || true; fi
    if [ -n "$PROVIDER_PID" ]; then kill "$PROVIDER_PID" 2>/dev/null || true; fi
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

make -C "$ROOT" >/dev/null
mkdir -p "$CACHE"

# Write a cache entry using the documented key and file naming scheme.
python3 - "$CACHE" "$MEDIA" <<'PY'
import sys, time, json, os

cache, media = sys.argv[1], sys.argv[2]

def fnv1a64(text):
    value = 1469598103934665603
    for byte in text.encode():
        value ^= byte
        value = (value * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return value

key = "title=test%20show&y=0&s=1&e=2&tv=1"
entry = {
    "schema": "vlc-jumpskip/1",
    "key": key,
    "media": {
        "title": "Test Show", "year": 0, "season": 1, "episode": 2,
        "imdb": None, "tmdb": 0, "tvdb": 0, "mal": 0,
        "is_tv": True, "duration": 1420.0,
    },
    "fetched_at": int(time.time()),
    "expires_at": int(time.time()) + 86400,
    "segments": [{"kind": "intro", "start": 10.0, "end": 40.0, "provider": "introdb"}],
}
name = "e-%016x.json" % fnv1a64(key)
with open(os.path.join(cache, name), "w", encoding="utf-8") as handle:
    json.dump(entry, handle)
PY

# CLI reads the cache without any provider request.
"$ROOT/jumpskipctl" --cache-dir "$CACHE" show --no-resolve "$MEDIA" | grep -q "intro"
"$ROOT/jumpskipctl" --cache-dir "$CACHE" fetch --offline "$MEDIA" >/dev/null
"$ROOT/jumpskipctl" --cache-dir "$CACHE" stats | grep -q "entries	1"

# Daemon polls the mock and seeks out of the intro.
python3 "$ROOT/tests/mock_vlc.py" "$PORT" "$LOG" "$MEDIA" 12.0 &
PID=$!
sleep 0.5

OUT=$("$ROOT/jumpskipd" --url "http://127.0.0.1:$PORT" --cache-dir "$CACHE" \
      --no-fetch --once --interval 0.1 2>&1)
echo "$OUT" | grep -q "skip intro"
grep -q "command=seek&val=40" "$LOG"

# Submission: dry run sends nothing, --yes posts to the mock provider and
# merges the reported segment into the cache.
cat > "$TMP/config.ini" <<EOF
[providers]
introdb_key=test-key
priority_tv=introdb
EOF
SUBMIT_ARGS="--cache-dir $CACHE --config $TMP/config.ini"
IDENTITY="--imdb tt1234567 --season 1 --episode 2"

OUT=$("$ROOT/jumpskipctl" $SUBMIT_ARGS submit "$MEDIA" $IDENTITY \
      --type outro --start 1300 --end 1390 --duration 1420 2>&1)
echo "$OUT" | grep -q "dry-run"
test ! -s "$TMP/provider.log"

python3 "$ROOT/tests/mock_providers.py" "$PROVIDER_PORT" "$TMP/provider.log" &
PROVIDER_PID=$!
sleep 0.5

OUT=$(JUMPSKIP_INTRODB_BASE="http://127.0.0.1:$PROVIDER_PORT" \
      "$ROOT/jumpskipctl" $SUBMIT_ARGS submit "$MEDIA" $IDENTITY \
      --type outro --start 1300 --end 1390 --duration 1420 --yes --provider introdb 2>&1)
echo "$OUT" | grep -q "introdb.*ok"
grep -q '"segment_type":"outro"' "$TMP/provider.log"
grep -q '"start_sec":1300.000' "$TMP/provider.log"

"$ROOT/jumpskipctl" $SUBMIT_ARGS show --json "$MEDIA" $IDENTITY | grep -q '"kind":"outro"'

# Title -> IMDb resolution: a file without ids is resolved through Cinemeta,
# then the provider query uses the resolved id and the cache is id-keyed.
NEW_MEDIA="/media/New.Show.S02E03.mkv"
BASE="http://127.0.0.1:$PROVIDER_PORT"
OUT=$(JUMPSKIP_CINEMETA_BASE="$BASE/cinemeta" JUMPSKIP_INTRODB_BASE="$BASE" \
      "$ROOT/jumpskipctl" $SUBMIT_ARGS fetch "$NEW_MEDIA" --duration 1400 2>&1)
echo "$OUT" | grep -q "tt7654321"
grep -q "GET /segments?imdb_id=tt7654321" "$TMP/provider.log"
OUT=$(JUMPSKIP_CINEMETA_BASE="$BASE/cinemeta" JUMPSKIP_INTRODB_BASE="$BASE" \
      "$ROOT/jumpskipctl" $SUBMIT_ARGS show --json "$NEW_MEDIA" 2>&1)
echo "$OUT" | grep -q '"kind":"intro"'

# "Alle laden" must use the list entries even when the file has no .m3u suffix
# (the VLC extension writes an os.tmpname() file).
cat > "$TMP/bulk-list" <<EOF
#EXTM3U
/media/Bulk.Show.S01E01.mkv
/media/Bulk.Show.S01E02.mkv
EOF
OUT=$(JUMPSKIP_CINEMETA_BASE="$BASE/cinemeta" JUMPSKIP_INTRODB_BASE="$BASE" \
      "$ROOT/jumpskipctl" $SUBMIT_ARGS playlist "$TMP/bulk-list" --duration 1400 2>&1)
echo "$OUT" | grep -q "Bulk Show S01E01"
echo "$OUT" | grep -q "Bulk Show S01E02"
JUMPSKIP_CINEMETA_BASE="$BASE/cinemeta" JUMPSKIP_INTRODB_BASE="$BASE" \
      "$ROOT/jumpskipctl" $SUBMIT_ARGS show --json "/media/Bulk.Show.S01E02.mkv" | grep -q '"kind":"intro"'

echo "integration test passed"
