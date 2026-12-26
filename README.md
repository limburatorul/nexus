<p align="center"><img src="res/nexus.png" width="96" height="96" alt=""></p>
<h1 align="center">Nexus</h1>
<p align="center">One keyboard, one mouse and the sound, for several PCs on your network, from Windows XP to Windows 11.</p>

Push the pointer over the edge of the screen and it carries on on the other PC. The keyboard goes with it,
copied text, pictures and files follow you, and the controlled PC's sound plays on the main PC's speakers.
Up to four controlled PCs are arranged by dragging them on a map around the main PC, and the pointer moves
from one to the next as it does between the monitors of one PC.

> **Status:** in progress, version 0.8: mouse, keyboard, clipboard (text and pictures), sound, files, automatic updates, network discovery and several PCs on a map, on Windows (XP–11) and Linux (Wayland). Tested automatically between Windows 11, XP, Kubuntu and Manjaro; the plan and its progress are in [SPEC.md](SPEC.md).

## What's new in 0.8

- **An update leaves Nexus as it was** (0.8.3, 26 December 2026): its window comes back if it was open, only the icon
  by the clock if it was in the tray, and nothing if Nexus was closed.
- **Updates wait for you** (0.8.2). A new version downloads by itself, is checked against what GitHub published, and
  shows as a small bar at the bottom of the window: **Install and restart** or **Later**, with **Install** in
  the tray menu too. No popup lands on top of your work. Nothing is installed on any PC until you press the button, so a live
  connection is never cut behind your back. Notices, About and the menus now wear Nexus's own look.
- **Drag files across.** A file dragged in Explorer to an edge with a PC past it crosses with you, and lands there in
  `Nexus Received` and on the clipboard.
- **File copies you can follow and stop:** a progress bar and **Cancel the copy** on the Files page and in the tray. A
  copy cut off by a dropped link carries on where it stopped once the link is back (between two 0.8 PCs).
- **One monitor, two PCs:** press **Detect** on the Crossing page of each PC and the monitor's input (DDC/CI) switches
  with the pointer. Windows Vista or later, and DDC/CI turned on in the monitor's menu.
- **Scroll Lock holds the edges** while its light is on, as in Synergy and its heirs.
- **Half an edge:** each PC beside this one can be reached through the whole edge or only half of it.
- **Back from sleep,** the links connect again at once.

## What's new in 0.7

- **Files and the clipboard on their own connections.** Between two 0.7 PCs, input, files and the clipboard each
  travel on their own connection, so a big copy or a copied picture no longer holds up the pointer. A PC with an
  older Nexus still gets everything on one connection.
- **Input no longer comes home from a PC that is still answering** (0.6.4), and the pointer lands where it crossed
  (0.6.2).

## What's new in 0.6

- **A new icon**, in the style of the other Protagonist Labs apps: the same two linked diamonds.
- **A tidier window:** its own thin scroll bar (Page Up/Down, Home and End work too), a smaller sidebar and footer,
  the app's name at the top, the title bar in the window's colour on Windows 11, and the window opens on screen at
  150% too.
- **Buy me a pizza** in the sidebar: optional, it helps pay for code signing.
- **A page on the site:** [protagonistlabs.app/nexus](https://protagonistlabs.app/nexus/). Nexus also writes its card
  to the apps' shared folder (`%APPDATA%\ProtagonistLabs\apps\nexus.json`), so Launchpad can see it.

## What's new in 0.5

- **The edge no longer gives at a touch.** The pointer has to push into it a little (Touch / Light / Normal / Firm
  on the Crossing page), corners never cross, and right after arriving the edge holds for a moment. The Close button
  of a maximised window stays within reach.
- **Monitors of different sizes:** an edge crosses wherever there is no other monitor beyond it, and with a
  different DPI on each monitor (Windows 10+).
- **No getting stuck:** a button "stuck down" no longer keeps the edge closed; a dropped link brings input home in
  about 2 s; a locked controlled PC (lock screen, UAC) sends input back and tells you why.
- **Pictures and big text on the clipboard** (up to 8 MB and 256 KB), between Windows and Linux too.
- **Tray:** the icon shows where input is; the menu has Send input across, Pause crossing, Wake, Open log folder and
  About; notifications when input comes home on its own. Optionally, the edges hold while a full-screen game runs.
- **The pointer of the PC not in use disappears**, and comes back on exit, even after a crash.
- **The switch key can be chosen** (double tap or hold), and each PC can have a key that goes straight to it.
- **Wake-on-LAN** for controlled PCs that are asleep.
- **Forward secrecy:** every connection between two 0.5 PCs also has ephemeral X25519 keys, so a password learnt
  later does not open a recorded session. With a 0.4 PC the link still works (and so does the automatic update).
- **A log** in `%APPDATA%\ProtagonistLabs\Nexus\nexus.log` (Linux: `~/.config/nexus/nexus.log`) and `crash.log`;
  attach them to a bug report. The settings page now scrolls.

## Supported systems

| Role | Windows | Linux |
|---|---|---|
| Main PC (has the keyboard and mouse) | 7, 8, 10, 11 (XP works too) | KDE Plasma 6.1+ / GNOME 45+ on Wayland |
| Controlled PC | XP SP3, Vista, 7, 8, 10, 11 | the same |

The same `Nexus-Setup-<version>.exe` works on all of them. On XP, sound is captured through the sound card's
"Stereo Mix" / "What U Hear" input, if its driver has one.

## Linux

Python 3.10+ with PySide6, PyNaCl and jeepney, plus `libei` and `parec`/`pacat` (system packages):

```sh
python3 -m venv ~/nexus-venv && ~/nexus-venv/bin/pip install PySide6-Essentials pynacl jeepney
cd linux && ~/nexus-venv/bin/python -m nexus
```

On the first start the desktop asks for permission to control the keyboard and mouse.

## Build (Windows)

1. [WinLibs](https://winlibs.com) MinGW-w64 **i686**, with the **msvcrt** runtime (not UCRT). Put it in
   `%USERPROFILE%\tools\mingw32` or point the `MINGW` variable at that folder.
2. [NSIS 3](https://nsis.sourceforge.io).
3. Python 3, used by the import check.
4. Run `build.bat`. The result is `build\nexus.exe` and `build\Nexus-Setup-<version>.exe`.

`build.bat` stops if the exe imports a function Windows XP does not have; the approved list is
`tools/xp_imports.txt`.

## Thanks

The look (the "Vernier" palette, the layout with sidebar, modules and footer) comes from
[Beamer](https://github.com/kalkman-code/beamer) by Toby George Read Kalkman, GPL-3.0. The ideas for what it does
come from Beamer and from Stardock Multiplicity. Since 0.5, the edge's pressure model (resistance, corners, grace),
edges on offset monitors, dead-link detection, the locked PC, hiding the pointer, the clipboard limits and forward
secrecy are ports from Beamer; each ported file says so in a comment. The fonts are Hanken Grotesk and B612 Mono,
under the SIL Open Font License (`res/fonts`).

## License

GPL-3.0-or-later, see [LICENSE](LICENSE).
