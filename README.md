# FujiNet Go — PMD 85

The Tesla PMD 85 computers with a built-in [FujiNet](https://fujinet.online/):
the machine boots into FujiNet CONFIG, browses network hosts and a local SD
folder, and loads ROM modules from them into the MegaModule, all in one
desktop app. A member of the FujiNet Go desktop family.

![FujiNet CONFIG on a PMD 85-2A](data/screenshots/1_running_config.png)

| | |
|---|---|
| **Emulator** | [GPMD85Emulator](https://github.com/mborik/GPMD85Emulator) by Roman and Martin Borik: its machine sources pinned, staged and compiled unmodified (`cmake/StageGPMD85.cmake`), driven by a headless host of its own (`core/pmd85/`). |
| **Machines** | PMD 85-1, 85-2, 85-2A, 85-3, Mato, Didaktik Alfa and Alfa 2, Consul 2717. The 256 KB RAM expansion; the 85-3's 85-2 compatibility mode. |
| **ROMs** | None needed: the monitors, BASIC-G and the stock modules come with the emulator and are built in (`COMPLIANCE.md`). |
| **Peripherals** | MIF 85 music interface (SAA1099), PMD 32 disk drive (four drives), Mouse 602, 4004/482 joysticks from gamepads, bound keys or the mouse, a tape deck with a tape browser. |
| **FujiNet** | The firmware's `COCO` (DriveWire) PC target, in-process as `libfujinet`, over a Becker port (I/O 3Eh/3Fh): DriveWire on TCP **11532**, web UI on **11533** (loopback). |
| **Frontends** | GNOME (GTK4/libadwaita), KDE (Qt6), macOS (AppKit) and Windows (Win32): display, Preferences, tape browser, Controllers window, FujiNet log, and a debugger. |
| **Packaging** | `.deb`, `.rpm` and `.tar.gz` and a Flatpak for GNOME and for KDE, a macOS arm64 app, and a Windows x64 zip. |

## Installing

From the [latest release](https://github.com/a8jan/fujinet-go-pmd85-desktop/releases/latest):

- **Flatpak** (any Linux with flatpak): download
  `fujinet-go-pmd85-gnome-<version>.flatpak` (or `-kde-` for the KDE one),
  then `flatpak install --user ./fujinet-go-pmd85-gnome-<version>.flatpak`.
  Flatpak offers to add Flathub for the GNOME (KDE) runtime. A bundle does
  not update itself; install each new release the same way. Its settings and
  files are under `~/.var/app/online.fujinet.go.pmd85.gnome/` (`.kde`).
- **`.deb` / `.rpm`**: `fujinet-go-pmd85-gnome` or `-kde`, for distributions
  with GTK 4.16 (Qt 6.7 for KDE) or newer and glibc 2.43, so Ubuntu 26.04 and
  as new. Older systems run the Flatpak. SDL3 is built in.
- **macOS** (Apple Silicon, macOS 13.3 or newer): unzip
  `fujinet-go-pmd85-<version>-macos-arm64.zip`. The app is not notarized, so
  macOS asks before its first launch: right-click it and choose Open, or run
  `xattr -dr com.apple.quarantine "FujiNet Go PMD 85.app"`.
- **Windows** (10 or 11, x64): unzip
  `fujinet-go-pmd85-<version>-windows-x64.zip` anywhere and run
  `fujinet-go-pmd85-windows.exe`. The app is not signed, so SmartScreen asks
  before its first launch (More info, then Run anyway). The settings are in
  `%APPDATA%\fujinet-go-pmd85`, the ROMs and FujiNet's files in
  `%LOCALAPPDATA%\fujinet-go-pmd85`.

## Using it

- **It starts in FujiNet CONFIG.** The PMD 85-2 and 2A monitors auto-run the
  ROM module, and the module is FujiNet's CONFIG (`fujinet-config.rmm`). On
  the other models start it from the monitor, as the Machine page of
  Preferences says. Preferences ▸ Machine ▸ ROM module also offers BASIC-G,
  none, or a module file of your own (`.rmm` for a 32 KB ROM pack, `.mrm` for
  a MegaModule).
- **FujiNet ▸ Import to SD Card…** copies a file into FujiNet's SD folder, to
  be mounted from CONFIG. **Open SD Folder** shows it. **FujiNet Web UI**
  opens FujiNet's settings in the browser.
- **Tapes** (`.ptp`, `.pmd`): Machine ▸ Tape loads one and the tape browser
  (Alt+T) lists its files. Flash load puts a program's body into memory at
  once. What the PMD saves to tape is recorded and saved with Save Tape As.
- **PMD 32 disks**: Machine ▸ PMD 32 Disks, four drives, with write
  protection. The drive takes joystick port A.
- **Gamepads** are picked up as they are plugged in and out, each driving a
  4004/482 joystick (Preferences ▸ Input: pick a gamepad, then the
  joystick it drives). The Controllers window (below, or Open Controllers
  there) binds keys and other pad buttons to the joysticks. The
  Mouse 602 follows the host pointer over the screen.
- **Video:** Colors is what the computer puts out (black and white, or the
  RGBM or ColorACE colour modification); Monitor is what it is shown on
  (black and white, green, or colour); both are also View ▸ Colors and
  View ▸ Monitor. Aspect ratio and scaling are there too.
- **Audio:** the sound on or off, and the beeper's and the MIF 85's levels.
  At 100 % the two sound about as loud.

Settings are in `~/.config/fujinet-go-pmd85/settings.ini`, shared by every
frontend. The ROM folder, the FujiNet runtime and the SD folder are in
`~/.local/share/fujinet-go-pmd85/`. A ROM there of the same name as a built-in
one wins.

### Keys

| PC key | PMD 85 |
|---|---|
| F1 … F12 | K0 … K11 |
| Esc, Ctrl | STOP |
| Tab | C-D |
| \` | WRK |
| Page Up / Page Down | RCL / CLR |

Preferences ▸ Input ▸ Keyboard has two key modes:

- **Positional** (the default): each key is the PMD key in the same place, on
  any keyboard layout. The symbols are where the PMD has them: `:` is on the
  key a US keyboard has `'` on. The PMD's keyboard is QWERTZ, so "Swap Z and
  Y" is on for a QWERTY keyboard and off for a QWERTZ one.
- **Natural**: a key types the character it types on your computer: `@`, `:`
  or `"` go to the PMD key that has them, with the PMD's Shift up or down as
  that needs. AltGr (Option on a Mac) types its characters too. Keys that
  type no character (arrows, function keys, Enter, Esc, a dead key), and keys
  with Ctrl held, go by place.

The numeric keypad types digits and operators (another switch there).

**Paste** (Alt+V, or Edit ▸ Paste on a Mac) types the clipboard's text into
the PMD, each character on its PMD key, a line end as EOL with time for BASIC
to store the line. A character the PMD has no key for is left out; any key
stops it.

| App key (GNOME, KDE, Windows) | macOS | |
|---|---|---|
| Alt+F5 | Cmd+R | RESET |
| Alt+Shift+F5 | Cmd+Shift+R | Cold restart |
| Alt+C | Cmd+Shift+C | The next colours |
| Alt+T / Alt+P | Cmd+T / Cmd+P | Tape browser / play and stop |
| Alt+V | Cmd+V | Paste |
| Alt+F | Ctrl+Cmd+F | Fullscreen |
| Alt+F9 | Option+F9, Cmd+J | Controllers window |
| Alt+F12 | Option+F12, Cmd+D | Debugger |

On a Mac, FujiNet CONFIG starts with K10, which is F11. If the Mac takes F11
to show the desktop, turn that off in System Settings ▸ Keyboard ▸ Keyboard
Shortcuts, or press Fn+F11. Plain F9 and F12 are the PMD's K8 and K11, so the
Controllers window and the debugger are on Option+F9 and Option+F12.

### Controllers (Alt+F9)

Machine ▸ Controllers (View ▸ Controllers on a Mac) shows the two 4004/482
joysticks, Irisa K20s, and, with the Keyboard check, the PMD 85's keyboard.
They light up with what the machine sees from every source, so the window is
also a tester for a new gamepad.

- **The mouse:** drag a stick, click its fire button (the front of the case
  counts too), or right-click anywhere on a K20 to fire while the left button
  holds the stick. A click on a key holds it. Shift and STOP stay down for the
  next key, and Shift, then RST, resets the machine.
- **Gamepads:** under each K20, the pad that drives it: Automatic, or one
  picked (the same choice as in Preferences).
- **Map:** click a stick's direction or a fire button, then press a key or a
  pad button to bind it. A bound key drives the joystick instead of typing
  on the PMD. Esc goes back a step, Clear unbinds the picked one, Defaults
  puts every binding back. Show bindings labels each joystick with its keys
  and buttons. Alt (Option) and Super (Command) can't be bound: they are the
  app's. A pad button left unbound keeps its usual job: the D-pad steers; A,
  B, the shoulders and the triggers fire.

### Debugger (Alt+F12)

It stops and steps the Intel 8080: Run/Pause F5, Step F7, Step Over F8, Step
Out Shift+F8, a breakpoint on the selected line F9. Tabs:

- Console, with expressions;
- Disassembly in Intel or Z80 mnemonics, with the monitor's routines named;
- Memory;
- Breakpoints: on execution, memory reads and writes, and IN and OUT ports,
  with conditions;
- Watches;
- Trace: the instructions run, live while the machine runs and all of them at
  a stop;
- I/O: the chips' state and the log of port accesses, with a capture filter;
- Symbols: the monitor's, plus z88dk `.map` and `EQU` files;
- FujiNet: every DriveWire packet both ways.

The console's `profile` counts the T-states each routine takes.

## pmd85-headless: programs without a window

`pmd85-headless` runs a PMD program with no window, in real time, with its
own FujiNet on ports of its own (so the app can stay open). Everything it
does is scripted and comes back as text or files:

- load raw images into RAM and start at an address, or start a ROM module
  (`--module basic`: the model's BASIC-G);
- press and type keys at given frames, or paste text as the app does
  (`--paste`, `--paste-file`);
- save screenshots;
- run debugger commands with the machine paused (`regs`, `mem`, `disasm`,
  `print`...);
- profile which routines take the time, and record the instruction trace or
  the sound.

That makes it handy for developing PMD software, by hand or with an AI
assistant that cannot see a window. `pmd85-headless --help` lists the
options. An example, a program built for 9000h, its registers after one
second:

    pmd85-headless --load prog.bin@9000 --frames 100 --cmd 50:regs

Or a BASIC listing typed into BASIC-G and run, with a screenshot:

    pmd85-headless --module basic --paste-file 150:prog.bas \
        --paste 1000:'RUN\n' --shot 1200:out.ppm --frames 1210

- **Installed with the Linux packages** as `/usr/bin/pmd85-headless`.
- **In the Flatpak:** `flatpak run --filesystem="$PWD"
  --command=pmd85-headless online.fujinet.go.pmd85.gnome --load
  prog.bin@9000 ...`. The `--filesystem` lets it read the files in the
  current folder.
- **In the macOS app,** beside its executable:
  `"/Applications/FujiNet Go PMD 85.app/Contents/MacOS/pmd85-headless"`.
  It uses the app's own FujiNet. The app isn't notarized, so Terminal
  refuses the tool until the app's quarantine flag is off:
  `xattr -dr com.apple.quarantine "FujiNet Go PMD 85.app"`.
- **From a build:** `build/core/pmd85-headless`. A build uses the FujiNet
  runtime it made in the source tree.

## External FujiNet

Preferences ▸ FujiNet ▸ Use external FujiNet skips the built-in one and
connects the Becker port to a FujiNet elsewhere, e.g. fujinet-pc built for
the COCO target, at the address you enter (Address:port, `host:port`, 11532
by default).

11532 and 11533 (web UI) are the pair booked for the PMD 85 in the FujiNet
Go family's port table, so the app runs beside its siblings and a standalone
fujinet-pc. Version 0.3.0 and earlier used 65505 and 64003, the MSX app's: a
fujinet-pc set up for one of those needs `[BOIP] port=11532`, or the old
address in Preferences.

ROM modules (`.rmm`, `.mrm`) mounted in CONFIG reach the MegaModule the way
FujiNet now delivers cartridge ROMs: it pushes them over the same link
(fujinet-firmware #2660/#2661). The built-in FujiNet does; an external one
needs a firmware from 2026-12-10 on (511dfeebe).

### Over a serial port (socat)

The Becker port is a TCP connection, so for debugging, `socat` can put a
serial port in its path: the emulator connects to socat, and socat passes
the bytes to a tty. Use external FujiNet in Preferences, at
`127.0.0.1:11532`, so the built-in one does not hold the port.

- **fujinet-pc on a pseudo-terminal**, to test its serial path (what it uses
  for a real port such as pmd85pico's `ttyACM0`) instead of Bus over IP:

      socat -d -d -x \
        PTY,link=/tmp/ttyFN0,raw,echo=0,unlink-close=0 \
        TCP-LISTEN:11532,bind=127.0.0.1,reuseaddr,fork,max-children=1

  and in fujinet-pc's `fnconfig.ini`:

      [BOIP]
      enabled=0

      [Serial]
      port=/tmp/ttyFN0
      baud=115200

  A pseudo-terminal has no baud pacing and is not USB, so this tests
  fujinet-pc's serial handling only, not the timing of a real link.
  fujinet-pc logs a harmless "TIOCGSERIAL failed" warning on it.
- **A real serial port**, e.g. a FujiNet device that talks DriveWire on a
  USB serial port: the same command with the port in place of the `PTY`
  address, `/dev/ttyACM0,raw,echo=0,b115200`. Opening a port can reset some
  boards (DTR/RTS); socat keeps it open, so that happens once.

What the options do:
- `fork` makes socat open the tty once and serve each emulator connection
  in a child process, so the tty outlives a disconnect.
- `unlink-close=0` keeps the `/tmp/ttyFN0` link when a child exits.
- `max-children=1` holds a new connection until the previous one is gone.
  A Cold Restart (Alt+Shift+F5) rebuilds the machine, which connects again
  before the old connection closes. RESET (Alt+F5) keeps the connection.
- `-x` dumps every byte to stderr in hex, `>` and `<` for the direction.

socat can listen in on a real link the same way: `socat -x
PTY,link=/tmp/ttyFN0,raw,echo=0 /dev/ttyACM0,raw,echo=0`, with fujinet-pc
on `/tmp/ttyFN0`, logs what passes between it and pmd85pico.

## Building

    cmake -B build -G Ninja
    cmake --build build
    ctest --test-dir build

Needs CMake 3.20+, a C11/C++17 compiler, SDL3, and GTK 4.16 with libadwaita
1.5 for the GNOME frontend, Qt 6.7 (Widgets, ShaderTools) for the KDE one
(Xcode on a Mac). The FujiNet runtime build also
needs bash, Python 3 with PyYAML and Jinja2, OpenSSL, expat and zlib;
`-DWITH_FUJINET=OFF` skips it. GPMD85Emulator and fujinet-firmware are
fetched at their pins (`cmake/Dependencies.cmake`); `-DGPMD85_SRC=<dir>` uses
a local GPMD85Emulator checkout instead.

- **On an older distribution** (GTK below 4.16): `tools/dev-gnome.sh sdl`
  once, then `build` and `run`, build and run the GNOME frontend inside the
  GNOME 51 SDK (flatpak). That build leaves FujiNet out and uses the runtime a
  host build made in `tools/fujinet/work/out/` (the `cmake` above, frontend or
  not). `install-desktop` adds a launcher entry; `tools/dev-gnome.sh` lists
  the rest. `tools/dev-kde.sh` does the same for the KDE frontend in the KDE
  6.11 SDK (Qt below 6.7, as Ubuntu 24.04's 6.4).
- **Flatpak:** `flatpak-builder --user --install build-flatpak
  build-aux/flatpak/online.fujinet.go.pmd85.gnome.yml` (`.kde.yml`).
- **Packages:** configure with `-DCMAKE_INSTALL_PREFIX=/usr -DFRONTEND=gnome`
  (or `kde`),
  build, then `cpack` in the build folder. `.github/workflows/packages.yml`
  does it with SDL3 linked statically.
- **macOS:** built on CI (`.github/workflows/macos.yml`).
- **Windows:** cross-built on Linux with MinGW-w64 and tested under Wine,
  on CI (`.github/workflows/windows.yml`) or with `tools/dev-windows.sh`:
  `deps` once (the static libraries into `~/.local/mingw-pmd85`), then
  `build`, `test` and `run` (Wine in a prefix of its own). Needs the
  mingw-w64 packages and Wine.

A release is cut by tagging `v<version>`, the version in `CMakeLists.txt`'s
`project()`. `.github/workflows/release.yml` then builds and tests every
package and attaches them to a draft release. Run by hand, it is a dry run.

## Licences

GPL-3.0-or-later (`LICENSE`). GPMD85Emulator is MIT, SAASound BSD-style. The
bundled PMD 85 firmware is redistributed as GPMD85Emulator does; FujiNet
CONFIG is GPL-3.0. Every component and its origin: `COMPLIANCE.md`.
