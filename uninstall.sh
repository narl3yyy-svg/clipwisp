#!/usr/bin/env bash
# Remove Clipwisp and give Meta+Shift+S back to Spectacle.
set -euo pipefail
cd "$(dirname "$0")"

python3 packaging/shortcuts.py uninstall || true
rm -f "$HOME/.local/bin/clipwisp" "$HOME/.local/share/applications/clipwisp.desktop"
kbuildsycoca6 >/dev/null 2>&1 || true
echo "Clipwisp removed"
