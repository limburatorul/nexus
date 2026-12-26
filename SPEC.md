# Nexus: software KVM (keyboard + mouse + sound + clipboard + files), XP → Win11

Inspired by Beamer (github.com/kalkman-code/beamer, GPL-3: we take its ideas and design, which is why Nexus is GPL-3 too) and by Stardock Multiplicity.

## Goal
A **main** PC (it has the physical keyboard and mouse, Win7–11) controls one or more **controlled** PCs
(Windows XP SP3 to 11) on the local network. The controlled PC's sound plays on the main PC's speakers.

## Decisions
| What | Choice | Why |
|---|---|---|
| Language | C / Win32, one `nexus.exe` for both roles | The only option that runs on XP with no runtime installed |
| Compiler | MinGW-w64 **i686**, **msvcrt** runtime (not UCRT), `_WIN32_WINNT=0x0501` | A 32-bit binary runs on 32-bit XP and on 64-bit Win11 |
| Encryption | TweetNaCl (one C file, public domain): `crypto_secretbox` (XSalsa20-Poly1305), `crypto_scalarmult` (X25519) | No OpenSSL; works on XP |
| Key | a shared password in `nexus.ini`; session key = SHA-512(password ‖ nonce_A ‖ nonce_B), and since 0.5, between two 0.5 PCs, mixed with an ephemeral X25519 exchange (forward secrecy) | Fresh nonces and ephemeral keys on every connection; a weak password can still be guessed offline, so we recommend a long one |
| Log | `%APPDATA%\ProtagonistLabs\Nexus\nexus.log` (1 MB, then `nexus.log.1`) and `crash.log`; on Linux in `~/.config/nexus` | Bugs on PCs nobody sits at can be diagnosed from the log |
| Config | `%APPDATA%\ProtagonistLabs\Nexus\nexus.ini` (`GetPrivateProfileString`) | Native, easy to edit by hand; Program Files is not writable |
| Interface | A hand-drawn Win32 window with Beamer's look (Vernier palette, Hanken Grotesk), and a tray icon | Beamer's Qt does not run on XP; one code base for XP, 7 and 10/11 |
| Installer | NSIS 3, one `Nexus-Setup-x.y.z.exe` | NSIS supports XP, Inno Setup 6 does not |
| Repo | github.com/limburatorul/nexus, public, GPL-3.0 | We take Beamer's design (GPL-3) |
| Auto-update | The main PC checks GitHub Releases, downloads by itself and installs when asked; **a controlled PC gets the update from the main PC**, over the encrypted link | XP has no TLS 1.2, so it cannot talk to GitHub directly |

## How it works
**Main (server):** `WH_MOUSE_LL` + `WH_KEYBOARD_LL` hooks (there since Win2000).
- The hooks run on their own thread, so a busy UI never holds up the system's input.
- The pointer pushes into an edge that leads to a connected PC (with no button down) → "remote" mode: local events
  are swallowed, the pointer is parked in the middle of the screen under an invisible window with no cursor (so it
  disappears), and the moves (dx, dy) and keys (virtual key + scan code + flags) go out over the network.
- **Resistance, corners, grace (0.5, port of Beamer's `core/return_edge.py`):** the edge does not give at a touch.
  The push is measured from **Raw Input** (`RegisterRawInputDevices` with `RIDEV_INPUTSINK`, there since XP), because
  the hook sees the pointer already stopped by Windows at the edge. Pressure grows with outward movement while the
  pointer stays against the edge, shrinks with movement back and fades at 300 px/s; at `resistance` px (Crossing:
  Touch 0, Light 60, Normal 120 by default, Firm 240; the `resistance` key in `nexus.ini`) the edge gives. The last
  8 px at each end of a wall never cross (a maximised window's Close button, Start). After input arrives, the edge
  holds for 0.3 s or until 4 px of movement back, so it does not bounce. Moves injected by Nexus carry
  `dwExtraInfo = "NXUS"` and Raw Input ignores them. With an absolute pointer (a tablet, Remote Desktop, a virtual
  machine's integrated mouse) there is no push to measure, so there the edge gives at a touch, as before. The same
  model runs on the controlled PC, with the resistance the main PC sends in ENTER.
- **Offset monitors (0.5):** an edge counts wherever on a monitor there is no other monitor beyond it (not the
  rectangle of the whole desktop). With a 4K and a 1080p to its right, aligned at the top, the right side of the 4K
  below the 1080p crosses too. The position along the edge is worked out over all the exposed parts of that side,
  and the arrival lands on the monitor whose wall is there, at least 10 px from the corners.
- **Mixed DPI (0.5):** the hooks' thread and replay on the controlled PC run *per-monitor DPI aware*
  (`SetThreadDpiAwarenessContext`, loaded dynamically, Windows 10 1607+), so the monitors, the pointer and
  `SendInput` are all in real pixels. The window stays *system aware*. On XP–8 there is nothing to do.
- **"Stuck" button (0.5):** at the edge, if the hook believes a button is held, Windows is asked again
  (`GetAsyncKeyState`), because a release over the secure desktop or over an elevated window never reaches the hook.
- **Pause crossing, full-screen hold (0.5):** from the tray or the Crossing page, the edges can be turned off for the
  current session. Optionally (off by default, `fullscreen_hold`), the edges hold while a full-screen app (a game) has
  the focus: `SHQueryUserNotificationState` on Vista+ (loaded dynamically), and on XP the foreground window covers the
  monitor exactly. The switch keys still work.
- The hooks' thread runs at `THREAD_PRIORITY_HIGHEST` (Windows silently removes a hook that takes longer than
  `LowLevelHooksTimeout`), the process at `ABOVE_NORMAL_PRIORITY_CLASS`, and on Windows 11 it opts out of power
  throttling (`SetProcessInformation(ProcessPowerThrottling)`, loaded dynamically, not on XP–7).
- Keys held down at the moment of crossing are released locally, not on the other PC.
- Coming back: an edge on the controlled PC that leads back (it reports when the pointer passes it), the switch key
  or, as an emergency way out, **Ctrl+Alt+Pause**.
- **The switch key (0.5):** a double tap on **Right Ctrl** by default; the Keyboard page picks another key (press it,
  Esc gives up; Enter and Space are not allowed) and the style: double tap or **hold** (input stays on the PC used
  last while the key is held). The `switch_key` (virtual key) and `switch_style` = `tap` | `hold` keys.
- **Jump keys (0.5):** each controlled PC can have a chord (Ctrl, Alt or Win + a key, the keys `jump`…`jump4` =
  modifiers << 8 | virtual key) that takes input straight there, from wherever it is. A PC that is asleep, with a
  known MAC, gets Wake-on-LAN.
- **Several PCs (0.3):** the main PC connects to up to 4 controlled PCs, each with a cell on a 5 × 3 map around it
  (the Crossing page, the keys `peer`…`peer4` and `place`…`place4` = `x,y` in `nexus.ini`). Input goes to the PC
  beyond the edge it reached; from a controlled PC it goes on to that PC's neighbour (a chain), with the main PC doing
  the routing. A double tap on Right Ctrl goes to the PC used last. Sound comes from the PC used last.
- If the link drops while in remote mode, control comes back here at once. **Since 0.5:** while input is across, the
  main PC sends PING every 250 ms, and a 0.5 controlled PC that has input sends PING every 250 ms too (so a big
  transfer the other way never makes it look dead). 2 s with no frame at all = a dead link: input comes home at once,
  with a notification, and the link is made again. The rest of the time it stays PING every 1 s and 6 s.
- **Locked controlled PC (0.5, port of Beamer's `win_app/desktop_win.py`):** while it has input, the controlled PC
  checks the input desktop every 250 ms (`OpenInputDesktop` + its name, "Default" when not locked; on XP the logon
  screen is "Winlogon"). After two locked checks in a row (lock screen, UAC, Ctrl+Alt+Del) it sends `LOCKED 22` (to an
  older main PC: `LEAVE`), and the main PC brings input home and shows "unlock it at that PC".
- **The pointer of the PC not in use (0.5):** on a connected controlled PC that does not have input, the pointer is
  hidden system-wide (`SetSystemCursor` with a blank cursor for each `OCR_*`) and comes back with the user's scheme
  (`SPI_SETCURSORS`) on ENTER, on disconnecting, on exit, when that PC's own mouse moves, on a crash (from the
  exception handler) and, if it still stayed hidden, on the next start (the `pointer_hidden` key). An option on the
  controlled PC's Crossing page (`hide_pointer`, on by default).
- **Wake-on-LAN (0.5):** after each connection the main PC learns the controlled PC's MAC with `SendARP` (Linux:
  `/proc/net/arp`), never from the text of `arp -a`, and keeps it in `mac`…`mac4`. The "Wake" button (Overview,
  tray) and the jump keys send the magic packet (6 × FF + MAC × 16, UDP 9) to the broadcast address.

**Controlled (client):** absolute `SendInput` for the mouse (the position is tracked locally, acceleration is applied
once, on the main PC) and by virtual key for keys. When the pointer is at the return edge and the movement pushes on
through an edge in the mask received in ENTER, it sends LEAVE with the position along the edge and the edge. On
LEAVE or on disconnecting, it releases every key and button held. On a screen scaled to 150%, Windows places
absolute input on a 1.5 px grid, so the precision is ±1 px.

**Transport (implemented in `src/link.c`):** TCP on port 24800. The controlled PC listens, the main PC connects.
- A handshake in the clear, 30 bytes each way: `"NXUS"`, the link version (1), the role (0 main, 1 controlled) and a
  random 24-byte nonce.
- The key: `SHA-512(password_key ‖ main_nonce ‖ controlled_nonce)`; the first 32 bytes are for main → controlled, the
  next 32 for the other way. `password_key` = SHA-512 iterated 20,000 times over `"nexus1" ‖ password`; `nexus.ini`
  keeps only this key, never the password.
- Frames: `[length u32 LE][XSalsa20-Poly1305]`; the nonce is the direction's frame counter and is not sent, so a
  replayed or reordered frame does not open.
- The first frame each way is `HELLO` with the PC's name. If it does not open, the passwords differ.
- **Forward secrecy (0.5):** if both HELLOs say Nexus ≥ 0.5, each side then sends `KEX 21` with a fresh X25519 public
  key, and the keys become `SHA-512(the hash above ‖ X25519 secret ‖ the main PC's public key ‖ the controlled PC's
  public key)`, with the counters from 0. Someone who learns the password later can no longer open a recorded
  session. The HELLOs are authenticated with the password's key, so an attacker without the password cannot force
  the version without KEX. With a 0.4 end no KEX is sent and the link works as before (so does the automatic update
  to a 0.4 controlled PC). Overview shows "forward secret" or "password key only".
- Messages: `HELLO 1`, `PING 2`/`PONG 3` (u32 ms, every second; 6 s of silence = a dropped link; see above for
  250 ms / 2 s while input is across),
  `ENTER 4` [direction, keep-position, position u16, exits, resistance/4 (0.5)], `LEAVE 5` [has-position, position u16, edge],
  (exits = a bit per edge that leads to another PC; a 0.2 main PC sends ENTER without it, and the controlled PC then
  answers with LEAVE without an edge, so old versions and new ones understand each other),
  `MOVE 6` [dx i16, dy i16], `BUTTON 7` [button 1–5, down], `WHEEL 8` [delta i16, horizontal], `KEY 9` [vk, scan, flags],
  `CLIPBOARD 10` [UTF-8 text], `AUDIO 11`, `AUDIO_STATE 12`, `FILE_BEGIN 13`–`FILE_END 16`, `UPDATE_BEGIN 17`–`UPDATE_END 19`,
  `TEST 20`, and since 0.5: `KEX 21`, `LOCKED 22`, `CLIP_BEGIN 23` [format u8][size u32], `CLIP_DATA 24`, `CLIP_END 25`.
  Messages 21–25 go only to a PC that said in HELLO it has ≥ 0.5; the same for ENTER with its seventh byte.
- **Separate connections (0.7):** when both HELLOs say ≥ 0.7, the main PC opens two more connections on the same
  port, each with its own full handshake. The main PC's first message on each is `CHANNEL 26` [kind u8]: 0 input (the
  link so far), 1 files, 2 clipboard. Files (`FILE_*`) and the clipboard (`CLIPBOARD`, `CLIP_*`) go on their own
  connection, so a big file or a picture no longer holds up the mouse and keyboard; everything else stays on the
  input link. The two connections have no timeout (they are silent between copies) and close together with the input
  link. The controlled PC accepts each connection on its own thread; a new input link replaces the old one. If one
  does not open, its kind goes on the input link, as before. The clipboard is sent on a thread of its own; a
  clipboard that reaches the main PC after input has moved on also goes on to the PC with input.
- **0.8**, only to a PC whose HELLO says ≥ 0.8: `FILE_CANCEL 27`, `FILE_RESUME 28` [batch id u32], `FILE_RESUME_AT 29`
  [id u32][state u8][offset u64][relative path] (files, below) and `MONITOR 30` [input u8] (the shared monitor, below).
  `FILE_BEGIN` gets a fourth field, [batch id u32], so it is 17 bytes; an older PC still gets 13. Either end takes the
  file messages on the files connection or the input link alike.

**Sound (controlled → main):**
- Vista and later: WASAPI loopback, that is exactly what plays on the default output.
- XP: `waveIn` from the "Stereo Mix" / "What U Hear" device. **It depends on the sound card:** if the driver does not
  offer that device, on XP we cannot capture the sound without a virtual driver.
- We send 16-bit stereo PCM at the mixer's rate (usually 48 kHz, ~1.5 Mbit/s), with no codec, in 20 ms pieces, on the
  same encrypted TCP link (`AUDIO 11` [rate u32][frames], `AUDIO_STATE 12` [1 loopback, 2 Stereo Mix, 3 none]). Pieces
  of complete silence are not sent. We chose TCP over UDP: no extra port is needed, and 20 ms frames pass between the
  pieces of a file transfer.
- The main PC plays through `waveOut`: it starts after 60 ms in the queue and drops the pieces that would take the
  queue over 250 ms, so latency stays low and the drift between the sound cards' clocks does not add up.
- On Vista+, the controlled PC still plays on its own speakers too.

**Clipboard:** on each switch, the PC giving up input sends the clipboard, ahead of `ENTER`/`LEAVE`, but only if it changed since it was last sent or received (`GetClipboardSequenceNumber`), so it does not come back as an echo. Invalid UTF-8 is ignored.
- **Between 0.5 PCs (port of Beamer's `core/protocol.py`):** the text (UTF-8, up to 256 KB) and the picture (raw
  `CF_DIB` between Windows PCs, up to 8 MB) go together, in pieces: `CLIP_BEGIN` [format: 1 text, 2 DIB][size],
  `CLIP_DATA`…, then `CLIP_END` after the last format. The receiver puts all the complete parts on the clipboard at
  once, and the app that pastes picks. A part over its limit stays behind; it is never cut short. A received DIB goes
  on the clipboard only if its header, colours and pixels are all there (`clip_dib_ok`). Linux has no DIB: Qt makes a
  PNG from the DIB on receiving and a DIB from the PNG on sending, so it is always `CF_DIB` on the wire.
- **To an older PC:** text only, in `CLIPBOARD 10`, up to 64 KB, as before.

**Protocol:** it is the same on every version of Windows and has a version byte in the handshake, so the main PC and the controlled PC only need the same protocol version, not the same version of Windows.

**Files (`src/files.c`):** you copy files or folders in Explorer (the `CF_HDROP` clipboard). On switching, a separate
thread sends them in 32 KB pieces, between input and sound: `FILE_BEGIN 13` [count u32][total u64], then for each item
`FILE 14` [is-folder u8][size u64][relative path, UTF-8] and `FILE_DATA 15`, and at the end `FILE_END 16`. Parents come
before their contents. The receiver writes straight from the network thread into
`Desktop\Nexus Received\<date time>\` and puts the top-level items on the clipboard as `CF_HDROP`, so **Ctrl+V** pastes
them wherever you want.
- Received paths are checked: plain names only, nothing absolute, no `..` and no forbidden characters; anything else
  cancels the batch, and a folder left empty is deleted.
- There is no size limit; the receiver only refuses a batch that does not fit on its disk. Junctions are not followed.
  A locked file is skipped. While a transfer is running, a new copy stays where it is.
- **0.8:** the Files page shows a progress bar and **Cancel the copy** (the tray menu too); a cancel on either end
  sends `FILE_CANCEL` and both stop, keeping what arrived. A link that drops mid-copy no longer ends it: the receiver
  keeps its folder and its half-written file, the sender waits up to 2 minutes for the files connection to come back
  and asks `FILE_RESUME`; the receiver answers with the last item it has and how much of it, and the copy carries on
  from there. Items are found again by their path, so a file skipped as locked the first time changes nothing. An
  unknown batch is answered "lost" and the sender starts it again. There is no checksum: each frame is authenticated
  (Poly1305), so a byte changed on the way ends the link instead of reaching the disk.
- **0.8, dragging:** a file dragged in Explorer that pushes against an edge leading to a connected PC crosses with it.
  The hook thread tells the UI thread; a small invisible window that takes drops (`RegisterDragDrop`) appears under
  the pointer, OLE shows it the drag, and when the drag carries files (`CF_HDROP`) Nexus plays the button's release
  there so the drag drops on it. The files go as a copy (never a move), input crosses, and the real release, which
  arrives over there, is not sent. Any other drag (a window, text) carries on as before. The files land in
  `Nexus Received` and on the clipboard, as copied ones do.

**Shared monitor (0.8, `monitor_*` in `src/nexus.c`):** one monitor cabled to two PCs follows input through DDC/CI
(VCP `0x60`, input source; `dxva2.dll`, Vista and later, looked up at run time). **Detect** on the Crossing page reads
the input of the monitor the Nexus window is on, which is this PC's; it is saved as `monitor` (`\\.\DISPLAYn`) and
`monitor_input` and sent to the other PCs as `MONITOR`. When input moves, the PC it leaves switches the monitor to
the input of the PC it goes to (a monitor surely listens on the input it shows), and the other PC asks for the same.
Idea from Deskflow DDC.

**Scroll Lock (0.8):** while its light is on the main PC's edges hold, as in Synergy, Input Leap and Deskflow; the
switch and jump keys still work. **Half an edge (0.8):** per PC beside this one, its edge can cross along its whole
length, the first half or the second half (`span` in `nexus.ini`); the rest holds like an edge with no PC. **Sleep
(0.8):** on `PBT_APMRESUMEAUTOMATIC` every link is dialled again at once instead of waiting for a socket timeout.


## Stages (each is tested before the next)
1. **M0** ✅ Toolchain + skeleton: `nexus.exe` with a window and tray, a single instance, an NSIS installer, an XP-compatible build that is checked (`tools/check_xp_imports.py`).
2. **M1** ✅ (tested on Win11 against fake partners; **not yet tested on a real XP**) Network + encryption + mouse/keyboard: edge, double tap, emergency key, reconnecting. Tests: `build/link_test.exe` (in the build), `tests/fake_main.c`, `tests/fake_controlled.c`.
3. **M2** ✅ Clipboard text (tested on Win11 both ways with `tests/fake_main.c`).
4. **M3** ✅ Sound (WASAPI on Vista+, Stereo Mix on XP). Tested on Win11: capture with `fake_main audio`, playback with `fake_controlled 3 tone`. **Stereo Mix on XP not tested.**
5. **M4** ✅ File transfer by copy and paste (tested on Win11 both ways, including refusing a `..\` path, with `fake_main files`).
6. **M5** ✅ Auto-update (`src/update.c`): the main PC checks `releases/latest` a minute after starting and then every
   6 hours, downloads `Nexus-Setup-X.Y.Z.exe` into `%TEMP%\ProtagonistLabs\Nexus`, keeps it only when size and SHA-256
   match the release (checked again before every use), shows a bar at the bottom of the sidebar (never a popup) and "Install Nexus X.Y.Z" in
   the tray menu. A click first sends the installer to each controlled PC that is behind, then runs it here with `/S`;
   the installer closes Nexus and starts it again. Nothing is sent or installed without that click: a controlled PC
   that connects later with an older version is offered "Update the other PC" (`UPDATE_BEGIN 17` [size u32][version],
   `UPDATE_DATA 18`, `UPDATE_END 19`). The controlled PC runs only a version newer than its own, and only a complete file that starts
   with `MZ`. HELLO now carries the version too. Releases are made by `.github/workflows/release.yml` on a `vX.Y.Z`
   tag. On Vista+, the installer asks for UAC confirmation on that PC's screen; on XP (an administrator account) it is
   silent. Tested on Win11: receiving and running (`fake_main update`) and a real download of the v0.2.0 release from
   GitHub.
7. **Network discovery** ✅ UDP 24802: `"NXUS?"` asks, every Nexus answers `"NXUS!"` + role + version + NUL + name.
   The main PC asks every 3 s (and on each local /24 too, because Windows sends 255.255.255.255 out of one adapter
   only); the Connection page lists the controlled PCs found, and a click fills in the address. Nothing in the answer
   is secret.
8. **Linux** (Python + PySide6, `linux/nexus`), reusing Beamer's Wayland back ends (`linux/beamer`):
   - controlled: injection and the clipboard through the RemoteDesktop portal (asks for permission once, then a token);
   - main: capture through the InputCapture portal (KDE 6.6 has only v1, with no token: **it asks for permission on
     every start**), with barriers on each edge that leads to a connected PC on the map; the same routing as on Windows;
   - sound through `parec`/`pacat` (PipeWire or PulseAudio), copied files as `text/uri-list`;
   - the same window, the same pages and the same test mode as on Windows. **X11 not tested.**
9. **Automated tests** (`tests/driver.py`): `nexus /test` (Windows) and `python -m nexus --test` (Linux) run a
   separate profile (`test.ini`, port 24810, no hooks) and take commands on 24811, authenticated with the link's key.
   The driver checks text both ways, the pointer and files both ways between any two PCs. Passing: Win11 → XP,
   Win11 → Kubuntu, Kubuntu → XP. `tests/multi.py` checks the chain on the map (main → B → C → B → main, with the
   clipboard along the way): it passes with Kubuntu as the main PC, XP to its right and Manjaro to the right of XP.
10. **0.5** (ports from Beamer, see `Nexus-Beamer-gap.md`): resistance at the edge + corners + grace, offset
   monitors and mixed DPI, the "stuck" button, a dead link in 2 s, priority for the hook and no power throttling,
   the locked controlled PC, pictures and big text on the clipboard, a tray with state/menu/notifications, Pause
   crossing and full-screen hold, a log + crash log, a scrolling settings page, the pointer hidden on the PC not in
   use, a configurable switch key (tap/hold) and jump keys, Wake-on-LAN, forward secrecy. Tests: `tests/edge_test.c`
   + `.py` (walls, corners, resistance, fading, grace), `tests/link_test.c` + `.py` (X25519, 0.4 compatibility, the
   clipboard's pieces, DIB validation), `tests/driver.py run` (200 KB of text and a 640×480 picture both ways,
   forward secrecy) and `tests/driver.py beat` (a frozen VM: input home in about 2 s).
11. **0.8** (ideas from Deskflow, Input Leap, Deskflow DDC, Cursr, Oink): Scroll Lock holds the edges, links start
   again after sleep, file copies with progress, Cancel and carrying on after a dropped link, the shared monitor's
   input follows input (DDC/CI), half an edge per PC, files dragged across an edge. Tests: `tests/edge_test.c` (half
   an edge); two test instances on one PC (`nexus /test` and `nexus /test2`, its commands on port 24821): 800 MB with
   the link dropped at 30 % arrives whole, a cancel on the receiver stops the sender, `MONITOR` reaches the other PC,
   links come back after a wake; with a 0.7 PC, 20 MB each way as before. Not tested: Scroll Lock, dragging and the
   half edge with real hooks, and switching a real monitor's input (Detect's read was checked on one monitor).
12. **Next (planned):**
   - **Pairing with a 6-digit code** instead of the shared password: the controlled PC shows a code valid for one
     minute, once; the main PC types it in; a PAKE (CPace over TweetNaCl's X25519, with elligator2 + HKDF written over
     SHA-512, following Beamer's `PAIRING.md` and test vectors) gives each main PC its own token, saved in the ini next
     to `peer`. An attacker has one try per code. The in-between option: the main PC generates a long secret and shows
     it as a code, and the password stays for older PCs. The link version goes up, with a fallback to the password.
   - **Control both ways**: both roles in one process (the hooks on the main PC and replay on the controlled PC already
     exist), one link per direction between two PCs, the map on each side and a switch per direction ("This PC drives
     others" / "Others drive this PC"), as in Beamer. It needs routing when two PCs want input at the same time: the
     one whose own mouse is in a hand wins.

## Not doing (at least in v1)
- Ctrl+Alt+Del to the controlled PC: it needs a Windows service or winlogon. The emergency combination is for that.
- The secure logon screen / UAC on the controlled PC: the same reason.
- Beamer's graphical effects.

## Known limitations
- 0.8's additions are on Windows only; the Linux version is still 0.7 and gets none of the new messages.
- The shared monitor follows input between this PC and one other; with three PCs on one monitor a hop between two
  controlled PCs is not followed. Before Vista there is no DDC/CI.
- Dragged files land in `Nexus Received` and on the clipboard, not where the button is released over there.
- Scroll Lock is followed from the keyboard hook; one toggled by an on-screen keyboard is missed until Nexus restarts.
- On a controlled PC with Vista or later, input does not reach windows started as administrator (UIPI) while Nexus
  runs unelevated. The way round it: start it elevated through Task Scheduler at sign-in.
- A Linux main PC on Wayland: no shortcut to cross (there is no global key hook); input crosses through the edge
  ("Send input across" in the tray pushes the pointer through the edge with injected movement; KWin, at least Plasma
  6.6 with InputCapture v1, does not trigger the barrier for injected movement, so there only a notification appears),
  and comes back with the switch key or Ctrl+Alt+Pause while input is captured. The hold style brings input home when
  the key is released. The jump keys work only while input is across. Without capture, input cannot stay across (the
  desktop gives no keys), so the `cross` test command on a Linux main PC is cancelled at once by `capture_portal` while
  capture is granted: that is Beamer's intended behaviour, not a bug; tests with a Linux main PC run with the capture
  dialog left unanswered (as at 0.4) or through the edge with the real mouse.
- Linux: the pointer of the PC not in use cannot be hidden on Wayland, and full-screen hold has nothing to read; both
  are missing.
- Offset monitors with a gap between them on the same side: the position along the edge is worked out across the gap.
- On a 0.4 or older controlled PC: no resistance on its edge (it gives at a touch), no pictures on the clipboard and
  no forward secrecy; the automatic update brings it to 0.5.
- A locked controlled PC is noticed only while it has input; ENTER to it brings input back after about 0.5 s.
