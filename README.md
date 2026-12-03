<div align="center">

# ✂️ Clipwisp

**Drag a box. It's on your clipboard. That's it.**

A tiny region-screenshot tool for KDE Plasma on Wayland.

![Plasma 6](https://img.shields.io/badge/KDE_Plasma-6-1d99f3?style=flat-square&logo=kde&logoColor=white)
![Wayland](https://img.shields.io/badge/Wayland-only-ffbc00?style=flat-square&logo=wayland&logoColor=black)
![Qt 6](https://img.shields.io/badge/Qt-6-41cd52?style=flat-square&logo=qt&logoColor=white)
![C++17](https://img.shields.io/badge/C%2B%2B-17-00599c?style=flat-square&logo=cplusplus&logoColor=white)

</div>

---

Press <kbd>Meta</kbd> + <kbd>Shift</kbd> + <kbd>S</kbd>, drag across any part of
any monitor, and the image is ready to paste: into a chat, a document, or
straight into a folder in Dolphin.

**No editor. No save dialog. No window left behind.**

## ✨ Features

|  |  |
| --- | --- |
| 🧊 **Instant freeze** | The desktop freezes the moment you press the shortcut, so menus and tooltips stay put. |
| 🖥️ **Every monitor** | One overlay across all screens. Selections can span monitors. |
| 🌫️ **Just a dim** | No window animation, no taskbar entry, no flicker. |
| 📋 **Clipboard first** | PNG goes straight to the clipboard, then Clipwisp gets out of the way. |
| 🗂️ **Klipper history** | Captures show up in clipboard history, images included. |
| 📁 **Dolphin-ready** | Paste into a folder and the filename is pre-filled: `Screenshot_20261202_210700.png`. |
| 🪶 **Featherweight** | About 4 MB of its own memory while it waits in the background. |

## 🎮 Controls

| Action | Result |
| --- | --- |
| Drag | Capture the selected region |
| Click, or <kbd>Enter</kbd> | Capture that whole monitor |
| <kbd>Esc</kbd> or right-click | Cancel |

## 📦 Install

**Requirements:** KDE Plasma 6 on Wayland.

### Option A: prebuilt binary

Grab `clipwisp-<version>-linux-x86_64.tar.gz` from the
[latest release](https://github.com/narl3yyy-svg/clipwisp/releases/latest), then:

```bash
tar -xzf clipwisp-*-linux-x86_64.tar.gz
cd clipwisp-*-linux-x86_64
./install.sh
```

Built on Ubuntu 26.04 for x86_64. It needs Qt 6.10 or newer and LayerShellQt,
which a Plasma 6 desktop on a current distro already has. On other systems,
build from source.

### Option B: build from source

Needs Qt 6, LayerShellQt, CMake and a C++17 compiler. On Ubuntu / Kubuntu:

```bash
sudo apt install cmake g++ qt6-base-dev liblayershellqtinterface-dev python3-dbus
```

Then build and install:

```bash
git clone https://github.com/narl3yyy-svg/clipwisp.git
cd clipwisp
./install.sh
```

### What the installer does

1. installs Clipwisp to `~/.local/bin/clipwisp`, building it first if there is
   no prebuilt binary,
2. adds a desktop entry that grants it access to KWin's screenshot interface,
3. moves <kbd>Meta</kbd> + <kbd>Shift</kbd> + <kbd>S</kbd> from Spectacle to
   Clipwisp. Spectacle keeps <kbd>Print</kbd>.

The shortcut works right away, with no need to log out. Change it any time in
**System Settings → Keyboard → Shortcuts → Clipwisp**.

### Uninstall

```bash
./uninstall.sh
```

Removes Clipwisp and gives <kbd>Meta</kbd> + <kbd>Shift</kbd> + <kbd>S</kbd>
back to Spectacle.

## ⚙️ How it works

1. **Snapshot.** Clipwisp asks KWin for one image of the whole workspace over
   D-Bus (`org.kde.KWin.ScreenShot2`). KWin only answers apps whose desktop
   file declares that interface, which is why the installer adds one.
2. **Overlay.** Every monitor gets a layer-shell surface, the same kind Plasma
   uses for panels, drawn from that single snapshot. KWin doesn't animate
   them and the task manager ignores them.
3. **Copy.** On release the selection goes to the clipboard, and the overlays
   and snapshot are freed at once.
4. **Linger.** On Wayland, clipboard data lives in the app that copied it, so
   Clipwisp waits in the background holding just the PNG. It exits by itself
   as soon as you copy something else.

## ⚡ Performance

Clipwisp uses only QtGui: no widgets, no style engine, no KDE platform theme
and no OpenGL, so GPU drivers are never loaded.

| Measured on six 1080p monitors | |
| --- | --- |
| Shortcut → frozen screenshot | **~80 ms** |
| Mouse release → overlay gone | **~5–20 ms** |
| Idle in background after a capture | **~25 MB RSS** (~4 MB its own, plus the PNG) |
| Peak while selecting | ~120–165 MB, mostly the frozen image |

The PNG is encoded only when something first reads the clipboard, such as
Klipper or a paste, so the overlay never waits for it. After that only the
compressed PNG is kept.

## 🩺 Troubleshooting

<details>
<summary><b>Nothing happens when I press the shortcut</b></summary>

Run `clipwisp` from a terminal and read the error. `NoAuthorized` means KWin
doesn't see the permission: run `./install.sh` again (it refreshes KDE's app
cache). Clipwisp must run from `~/.local/bin/clipwisp`, the path named in its
desktop file; a copy run from `build/` is refused.

</details>

<details>
<summary><b>The shortcut still opens Spectacle</b></summary>

Open **System Settings → Keyboard → Shortcuts → Spectacle** and remove
<kbd>Meta</kbd> + <kbd>Shift</kbd> + <kbd>S</kbd> there, or rerun
`./install.sh`.

</details>

## 🛠️ Development

A debug build with test switches can run a capture without a mouse, which is
handy for leak checks with AddressSanitizer:

```bash
cmake -S . -B build-test -DCMAKE_BUILD_TYPE=Debug -DCLIPWISP_TEST_HOOKS=ON \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build-test
```

KWin only allows screenshots from `~/.local/bin/clipwisp`, so copy the test
binary there and run:

```bash
CLIPWISP_TEST_SELECT=x,y,w,h CLIPWISP_TEST_EXIT_AFTER_MS=1500 clipwisp
```

Use `CLIPWISP_TEST_SELECT=cancel` to test cancelling. Run `./install.sh`
afterwards to restore the normal build. Never ship a build with the test
switches on.

```
src/main.cpp                   the whole app
packaging/clipwisp.desktop.in  desktop entry and screenshot permission
packaging/shortcuts.py         moves the global shortcut
install.sh · uninstall.sh
```

## 📄 License

[GPL-3.0](LICENSE)
