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
| **Peripherals** | MIF 85 music interface (SAA1099), PMD 32 disk drive (four drives), Mouse 602, 4004/482 joysticks from gamepads, a tape deck with a tape browser. |
| **FujiNet** | The firmware's `COCO` (DriveWire) PC target, in-process as `libfujinet`, over a Becker port (I/O 3Eh/3Fh): DriveWire on TCP **65505**, web UI on **64003** (loopback). |
| **Frontends** | GNOME (GTK4/libadwaita) and macOS (AppKit): display, Preferences, tape browser, FujiNet log, debugger. |
| **Packaging** | `.deb`, `.rpm` and `.tar.gz`, a Flatpak, and a macOS arm64 app. |

## Installing

From the [latest release](https://github.com/a8jan/fujinet-go-pmd85-desktop/releases/latest):

- **Flatpak** (any Linux with flatpak): download
  `fujinet-go-pmd85-gnome-<version>.flatpak`, then
  `flatpak install --user ./fujinet-go-pmd85-gnome-<version>.flatpak`.
  Flatpak offers to add Flathub for the GNOME runtime. A bundle does not
  update itself; install each new release the same way. Its settings and
  files are under `~/.var/app/online.fujinet.go.pmd85.gnome/`.
- **`.deb` / `.rpm`**: for distributions with GTK 4.16 or newer and glibc
  2.43, so Ubuntu 26.04 and as new. Older systems run the Flatpak. SDL3 is
  built in.
- **macOS** (Apple Silicon, macOS 13.3 or newer): unzip
  `fujinet-go-pmd85-<version>-macos-arm64.zip`. The app is not notarized, so
  macOS asks before its first launch: right-click it and choose Open, or run
  `xattr -dr com.apple.quarantine "FujiNet Go PMD 85.app"`.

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
  4004/482 joystick (Preferences ▸ Input assigns them). The Mouse 602 follows
  the host pointer over the screen.
- **Video:** Colors is what the computer puts out (black and white, or the
  RGBM or ColorACE colour modification); Monitor is what it is shown on
  (black and white, green, or colour). Aspect and scaling are there too.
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

Preferences ▸ Input ▸ Keyboard swaps Z and Y (for QWERTZ keyboards) and maps
the numeric keypad.

| App key (Linux) | macOS | |
|---|---|---|
| Alt+F5 | Cmd+R | RESET |
| Alt+Shift+F5 | Cmd+Shift+R | Cold restart |
| Alt+C | Cmd+Shift+C | The next colours |
| Alt+T / Alt+P | Cmd+T / Cmd+P | Tape browser / play and stop |
| Alt+F | Ctrl+Cmd+F | Fullscreen |
| Alt+F12 | Option+F12, Cmd+D | Debugger |

On a Mac, FujiNet CONFIG starts with K10, which is F11. If the Mac takes F11
to show the desktop, turn that off in System Settings ▸ Keyboard ▸ Keyboard
Shortcuts, or press Fn+F11. Plain F12 is the PMD's K11, so the debugger is on
Option+F12.

### Debugger (Alt+F12)

It stops and steps the Intel 8080: Run/Pause F5, Step F7, Step Over F8, Step
Out Shift+F8, a breakpoint on the selected line F9. Tabs:

- Console, with expressions;
- Disassembly in Intel or Z80 mnemonics, with the monitor's routines named;
- Memory;
- Breakpoints: on execution, memory reads and writes, and IN and OUT ports,
  with conditions;
- Watches, Trace and History;
- I/O: the chips' state and the log of port accesses, with a capture filter;
- Symbols: the monitor's, plus z88dk `.map` and `EQU` files;
- FujiNet: every DriveWire packet both ways.

The console's `profile` counts the T-states each routine takes.

## pmd85-headless: programs without a window

`pmd85-headless` runs a PMD program with no window, in real time, with its
own FujiNet on ports of its own (so the app can stay open). Everything it
does is scripted and comes back as text or files:

- load raw images into RAM and start at an address;
- press and type keys at given frames;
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

Preferences ▸ FujiNet ▸ Use an external FujiNet skips the built-in one and
connects the Becker port to a FujiNet elsewhere, e.g. fujinet-pc built for
the COCO target, at the address you enter (`host:port`, 65505 by default).

ROM modules (`.rmm`, `.mrm`) mounted in CONFIG reach the MegaModule the way
FujiNet now delivers cartridge ROMs: it pushes them over the same link
(fujinet-firmware #2490/#2491). The built-in FujiNet is still pinned to a
firmware from before that, so until the pin moves, mounting a ROM module
needs an external FujiNet that pushes them.

## Building

    cmake -B build -G Ninja
    cmake --build build
    ctest --test-dir build

Needs CMake 3.20+, a C11/C++17 compiler, SDL3, and GTK 4.16 with libadwaita
1.5 for the GNOME frontend (Xcode on a Mac). The FujiNet runtime build also
needs bash, Python 3 with PyYAML and Jinja2, OpenSSL, expat and zlib;
`-DWITH_FUJINET=OFF` skips it. GPMD85Emulator and fujinet-firmware are
fetched at their pins (`cmake/Dependencies.cmake`); `-DGPMD85_SRC=<dir>` uses
a local GPMD85Emulator checkout instead.

- **On an older distribution** (GTK below 4.16): `tools/dev-gnome.sh sdl`
  once, then `build` and `run`, build and run the GNOME frontend inside the
  GNOME 51 SDK (flatpak). That build leaves FujiNet out and uses the runtime a
  host build made in `tools/fujinet/work/out/` (the `cmake` above, frontend or
  not). `install-desktop` adds a launcher entry; `tools/dev-gnome.sh` lists
  the rest.
- **Flatpak:** `flatpak-builder --user --install build-flatpak
  build-aux/flatpak/online.fujinet.go.pmd85.gnome.yml`.
- **Packages:** configure with `-DCMAKE_INSTALL_PREFIX=/usr -DFRONTEND=gnome`,
  build, then `cpack` in the build folder. `.github/workflows/packages.yml`
  does it with SDL3 linked statically.
- **macOS:** built on CI (`.github/workflows/macos.yml`).

A release is cut by tagging `v<version>`, the version in `CMakeLists.txt`'s
`project()`. `.github/workflows/release.yml` then builds and tests every
package and attaches them to a draft release. Run by hand, it is a dry run.

## Licences

GPL-3.0-or-later (`LICENSE`). GPMD85Emulator is MIT, SAASound BSD-style. The
bundled PMD 85 firmware is redistributed as GPMD85Emulator does; FujiNet
CONFIG is GPL-3.0. Every component and its origin: `COMPLIANCE.md`.
