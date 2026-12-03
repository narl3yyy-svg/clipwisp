#!/usr/bin/env bash
# Install Clipwisp for this user and bind Meta+Shift+S to it.
# Uses the prebuilt ./clipwisp from a release download if present,
# otherwise builds from source.
set -euo pipefail
cd "$(dirname "$0")"

PREFIX="$HOME/.local"
BIN="$PREFIX/bin/clipwisp"
DESKTOP="$PREFIX/share/applications/clipwisp.desktop"

if [[ -x ./clipwisp && ! -d src ]]; then
    install -Dm755 ./clipwisp "$BIN"
else
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" >/dev/null
    cmake --build build -j
    cmake --install build >/dev/null
fi

mkdir -p "$(dirname "$DESKTOP")"
sed "s|@BINARY@|$BIN|" packaging/clipwisp.desktop.in > "$DESKTOP"
kbuildsycoca6 >/dev/null 2>&1 || true   # KWin finds the permission via this cache

python3 packaging/shortcuts.py install
echo "Installed $BIN"
