#!/bin/sh
# Installs jumpskipctl/jumpskipd and the VLC Lua extension for the current user.
#
# Local checkout:   ./scripts/install.sh
# One-liner:        curl -fsSL https://raw.githubusercontent.com/Noreat/vlc-jumpskip/main/scripts/install.sh | sh
set -eu

REPO_OWNER=${JUMPSKIP_REPO_OWNER:-Noreat}
REPO_NAME=${JUMPSKIP_REPO_NAME:-vlc-jumpskip}
TARBALL=${JUMPSKIP_TARBALL:-https://github.com/$REPO_OWNER/$REPO_NAME/archive/refs/heads/main.tar.gz}

SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" 2>/dev/null && pwd || true)
WORK_DIR=""
if [ -n "$SELF_DIR" ] && [ -f "$SELF_DIR/../vlc/lua/extensions/jumpskip.lua" ]; then
    ROOT=$(cd "$SELF_DIR/.." && pwd)
else
    WORK_DIR=$(mktemp -d)
    trap 'rm -rf "$WORK_DIR"' EXIT INT TERM
    echo "downloading $REPO_NAME ..."
    if ! curl -fsSL "$TARBALL" | tar -xz -C "$WORK_DIR"; then
        echo "download failed: $TARBALL" >&2
        exit 1
    fi
    ROOT=$(find "$WORK_DIR" -maxdepth 1 -type d -name "$REPO_NAME-*" | head -n 1)
    if [ -z "$ROOT" ] || [ ! -f "$ROOT/vlc/lua/extensions/jumpskip.lua" ]; then
        echo "downloaded archive is incomplete" >&2
        exit 1
    fi
fi

PREFIX=${PREFIX:-$HOME/.local}
BIN_DIR=$PREFIX/bin
ARCH=$(uname -m)

case "$(uname -s)" in
Linux)
    EXT_DIR=${XDG_DATA_HOME:-$HOME/.local/share}/vlc/lua/extensions
    ;;
Darwin)
    EXT_DIR="$HOME/Library/Application Support/org.videolan.vlc/lua/extensions"
    ;;
*)
    echo "unsupported platform; copy the files manually (see README)" >&2
    exit 1
    ;;
esac

mkdir -p "$BIN_DIR" "$EXT_DIR"
CONFIG_DIR=${XDG_CONFIG_HOME:-$HOME/.config}/vlc-jumpskip
mkdir -p "$CONFIG_DIR"

DIST="$ROOT/dist/linux-$ARCH"
if [ -x "$DIST/jumpskipctl" ] && [ -x "$DIST/jumpskipd" ]; then
    cp "$DIST/jumpskipctl" "$DIST/jumpskipd" "$BIN_DIR/"
else
    echo "no prebuilt binaries for $(uname -s)/$ARCH, building from source"
    make -C "$ROOT"
    make -C "$ROOT" daemon
    cp "$ROOT/jumpskipctl" "$ROOT/jumpskipd" "$BIN_DIR/"
fi
chmod +x "$BIN_DIR/jumpskipctl" "$BIN_DIR/jumpskipd"

cp "$ROOT/vlc/lua/extensions/jumpskip.lua" "$EXT_DIR/"
if [ ! -f "$CONFIG_DIR/config.ini" ]; then
    cp "$ROOT/config.ini.example" "$CONFIG_DIR/config.ini"
fi

echo "installed:"
echo "  $BIN_DIR/jumpskipctl"
echo "  $BIN_DIR/jumpskipd"
echo "  $EXT_DIR/jumpskip.lua"
echo "  $CONFIG_DIR/config.ini"
echo
echo "Add $BIN_DIR to PATH if needed, restart VLC and open:"
echo "  Ansicht -> Erweiterungen -> JumpSkip"
echo
echo "Automatic skipping:"
echo "  vlc --extraintf=http --http-host=127.0.0.1 --http-port=8080 --http-password=secret"
echo "  jumpskipd --url http://127.0.0.1:8080 --password secret"
