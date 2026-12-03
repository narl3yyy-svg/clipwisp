#!/usr/bin/env bash
# Install Clipwisp for this user and bind Meta+Shift+S to it.
# Uses the prebuilt ./clipwisp from a release download if present,
# otherwise builds from source. Offers to install missing dependencies first.
set -euo pipefail
cd "$(dirname "$0")"

PREFIX="$HOME/.local"
BIN="$PREFIX/bin/clipwisp"
DESKTOP="$PREFIX/share/applications/clipwisp.desktop"

if [[ -x ./clipwisp && ! -d src ]]; then
    BUILD=0
else
    BUILD=1
fi

# --- Dependencies -----------------------------------------------------------
# Package lists per package manager. The build list is only needed when
# building from source; python dbus is needed either way (shortcuts.py).
if command -v apt-get >/dev/null 2>&1; then
    PM=apt
    BUILD_PKGS=(cmake g++ qt6-base-dev liblayershellqtinterface-dev)
    RUN_PKGS=(python3-dbus)
    is_installed() { dpkg-query -W -f='${Status}' "$1" 2>/dev/null | grep -q "install ok installed"; }
    install_cmd() { sudo apt-get install -y "$@"; }
elif command -v dnf >/dev/null 2>&1; then
    PM=dnf
    BUILD_PKGS=(cmake gcc-c++ qt6-qtbase-devel layer-shell-qt-devel)
    RUN_PKGS=(python3-dbus)
    is_installed() { rpm -q "$1" >/dev/null 2>&1; }
    install_cmd() { sudo dnf install -y "$@"; }
elif command -v pacman >/dev/null 2>&1; then
    PM=pacman
    BUILD_PKGS=(cmake gcc qt6-base layer-shell-qt)
    RUN_PKGS=(python-dbus)
    is_installed() { pacman -Q "$1" >/dev/null 2>&1; }
    install_cmd() { sudo pacman -S --needed --noconfirm "$@"; }
else
    PM=
fi

if [[ -n "$PM" ]]; then
    WANT=("${RUN_PKGS[@]}")
    (( BUILD )) && WANT+=("${BUILD_PKGS[@]}")

    MISSING=()
    for p in "${WANT[@]}"; do
        is_installed "$p" || MISSING+=("$p")
    done

    if (( ${#MISSING[@]} )); then
        echo "Clipwisp needs these packages, which aren't installed yet:"
        echo "    ${MISSING[*]}"
        if [[ -t 0 ]]; then
            read -rp "Install them now with $PM (uses sudo)? [Y/n] " ans
        else
            ans=n
        fi
        if [[ "${ans:-y}" =~ ^[Nn] ]]; then
            echo "Install them yourself, then run ./install.sh again."
            exit 1
        fi
        install_cmd "${MISSING[@]}"
    fi
else
    echo "Unknown package manager: skipping the dependency check."
    if (( BUILD )); then
        echo "Building needs CMake, a C++17 compiler, Qt 6 (Core, Gui, DBus) dev files,"
        echo "LayerShellQt dev files and python3 dbus bindings."
    else
        echo "Setup needs python3 dbus bindings."
    fi
fi

# --- Install ----------------------------------------------------------------
if (( BUILD )); then
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" >/dev/null
    cmake --build build -j
    cmake --install build >/dev/null
else
    install -Dm755 ./clipwisp "$BIN"
fi

mkdir -p "$(dirname "$DESKTOP")"
sed "s|@BINARY@|$BIN|" packaging/clipwisp.desktop.in > "$DESKTOP"
kbuildsycoca6 >/dev/null 2>&1 || true   # KWin finds the permission via this cache

python3 packaging/shortcuts.py install
echo "Installed $BIN"
