#!/usr/bin/env python3
"""Move Meta+Shift+S between Spectacle and Clipwisp in KDE's global shortcuts.

    shortcuts.py install    Spectacle keeps Print; Clipwisp gets Meta+Shift+S
    shortcuts.py uninstall  Spectacle gets Print + Meta+Shift+S back
"""
import sys

import dbus

META, SHIFT = 0x10000000, 0x02000000
KEY_S, KEY_PRINT = 0x53, 0x01000009
META_SHIFT_S = META | SHIFT | KEY_S

SPECTACLE = ["org.kde.spectacle.desktop", "_launch", "Spectacle", "Launch Spectacle"]
CLIPWISP = ["clipwisp.desktop", "_launch", "Clipwisp", "Launch Clipwisp"]


def keys(*codes):
    # Plain list of key codes for KGlobalAccel.setForeignShortcut (D-Bus "ai").
    # The newer setForeignShortcutKeys takes "a(ai)" and KWin aborts if the
    # inner arrays are not exactly what it expects, so avoid it.
    return dbus.Array([dbus.Int32(c) for c in codes], signature="i")


def main():
    if len(sys.argv) != 2 or sys.argv[1] not in ("install", "uninstall"):
        sys.exit(__doc__)

    bus = dbus.SessionBus()
    kga = dbus.Interface(bus.get_object("org.kde.kglobalaccel", "/kglobalaccel"), "org.kde.KGlobalAccel")

    if sys.argv[1] == "install":
        kga.setForeignShortcut(SPECTACLE, keys(KEY_PRINT))
        kga.doRegister(CLIPWISP)
        kga.setForeignShortcut(CLIPWISP, keys(META_SHIFT_S))
        # A shortcut registered over D-Bus starts out inactive and the key does
        # nothing until next login; SetPresent (2) | NoAutoloading (4) turns it on now.
        kga.setShortcut(CLIPWISP, keys(META_SHIFT_S), dbus.UInt32(2 | 4))
        print("Meta+Shift+S -> Clipwisp (Spectacle keeps Print)")
    else:
        kga.setForeignShortcut(CLIPWISP, keys())
        kga.unRegister(CLIPWISP)
        kga.setForeignShortcut(SPECTACLE, keys(KEY_PRINT, META_SHIFT_S))
        print("Meta+Shift+S -> Spectacle again")


if __name__ == "__main__":
    main()
