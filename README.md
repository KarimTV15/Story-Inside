# BISR – Bowser's Inside Story Recompiled

[![build](https://github.com/KarimTV15/Story-Inside/actions/workflows/build.yml/badge.svg?branch=develop)](https://github.com/KarimTV15/Story-Inside/actions/workflows/build.yml?query=branch%3Adevelop)
[![license: GPL-3.0-only](https://img.shields.io/badge/license-GPL--3.0--only-blue)](LICENSE)
![platform: Windows x64](https://img.shields.io/badge/platform-Windows%20x64-informational)
![status: preview](https://img.shields.io/badge/status-preview%200.3.0-orange)

**BISR is an independent Windows-focused static recompilation project for the Nintendo DS
game *Mario & Luigi: Bowser's Inside Story*.** It turns **your own** European or USA copy of
the game into a native Windows program: BISR.exe reads your ROM, translates the game's ARM code
to C, compiles it on your PC and runs it with a PC runtime (SDL 3) in place of the DS
hardware. No ROMs or copyrighted game assets are included.

| You need | |
|---|---|
| A PC | Windows 10 or 11, 64-bit; internet once (the compiler is downloaded on the first build) |
| The game | your own dump of the **European** (`CLJP`, revision 0) or **USA** (`CLJE`) cartridge as an `.nds` file |
| BISR | `BISR-Windows-x64.zip` from the **[latest release](https://github.com/KarimTV15/Story-Inside/releases)** (pre-release) |

**Start:** extract the zip → double-click **BISR.exe** → **SELECT ROM** → **BUILD GAME**
(a few minutes, once) → **PLAY**.

> **Pre-release 0.3.3-preview.** Not playable from start to finish. The game boots and the
> field can be played (short tests by the owner, Europe and USA). **Saving and battles are not
> confirmed to work**: 0.3.1 fixes the probable cause of the save failure and two hardware
> differences behind the battle crash, but these fixes have not been played yet. **Saving is
> known not to work**: a Save Album does not open the save screen (0.3.3 traces this step,
> [docs/SAVE_ROOT_CAUSE.md](docs/SAVE_ROOT_CAUSE.md)). Diagnostic report:
> [docs/DIAGNOSTICS.md](docs/DIAGNOSTICS.md). Features
> marked "untested in game" were checked with synthetic tests only. Back up your save.
> Existing builds are rebuilt once (BISR.exe asks).
>
> BISR is an independent, unofficial software project. It is not affiliated with, endorsed
> by, sponsored by or associated with Nintendo or AlphaDream. All third-party trademarks
> and copyrighted works remain the property of their respective owners.

![BISR.exe, the launcher](docs/screenshots/launcher-0.2.6.png)

*BISR.exe 0.2.6-preview on a GitHub Actions Windows machine, with a synthetic test file
selected (no game data, therefore "UNKNOWN ROM" and BUILD GAME disabled). On the runner's
small screen the bottom button row was hidden by the taskbar; fixed after this capture.*

**Contents:** [Status](#1-status) · [Features](#2-features) · [Installation](#3-installation) ·
[ROM selection](#4-rom-selection) · [Building the game](#5-building-the-game) ·
[Where BISR stores files](#6-where-bisr-stores-files) · [Controls](#7-controller-and-keyboard) ·
[Touchscreen](#8-touchscreen-and-stylus) · [Display](#9-display-modes) · [Audio](#10-audio) ·
[Screenshots](#11-screenshots) · [Troubleshooting](#12-troubleshooting) ·
[Build from source](#13-build-from-source) · [Legal](#15-licensing-and-legal)

## 1. Status

| What | Verified how |
|---|---|
| Building the game from the supported ROM with BISR.exe, booting it, playing with sound and keyboard | Real ROM, by the project owner, with 0.2.2 (about 18,700 frames of play) |
| Touch screen, microphone, controller, controller stylus, 16:9 layouts, F8 display, crash-safe saves, sound effects and their 0.2.6/0.2.7 corrections, master volume, sound fade-in after gaps, sound interpolation | Unit and integration tests with **synthetic** data only. **Untested in game.** |
| 0.2.9: save writes checked and retried, save errors shown in the game window and in BISR.exe, 2D shown with the matching 3D frame, rotated/bitmap sprites, windows, mosaic, affine backgrounds, DS mixer level | Synthetic tests only. **Untested in game.** |
| The whole program without the game: start-up, sound reaching the audio device, controllers, function keys, window sizes, fullscreen, clean exit | ROM-free whole-application test with a synthetic stand-in for the game, on Windows, Linux and macOS in GitHub Actions ([docs/TESTING.md](docs/TESTING.md)) |
| Compiler download (0.2.6), building in a folder with spaces | Windows package test on GitHub Actions (no ROM) |
| Builds and tests on Windows (MinGW, MSVC), Linux, macOS; Windows package | GitHub Actions on every push (badge above) |

Upstream reaches the title screen, file select, the opening scene and walking and talking
in the field. How far the game can be played beyond that has not been established. Current
state of every item: [PROJECT_STATE.md](PROJECT_STATE.md). Changes: [CHANGELOG.md](CHANGELOG.md).
What the automated tests cover (and what they cannot): [docs/TESTING.md](docs/TESTING.md).

## 2. Features

* **BISR.exe**: select the ROM, identify it (SHA-1/SHA-256, region, revision, dump
  variant), build the game with pinned, hash-checked tools, play. Build cache, logs,
  settings, automatic save backups, portable mode.
* **Touch screen** with the mouse, or with a controller in *stylus mode* (cursor, hold,
  drag, rapid-tap and circle assists).
* **Microphone**: a key or button counts as blowing into the microphone.
* **Controllers**: any SDL 3 gamepad, hot-plug, up to 4.
* **Display**: Immersive 16:9 (default), Original DS, Side by side, Main + overlay, single
  screen; integer or smooth scaling, fullscreen.
* **Sound**: the DS sound driver reimplemented (sequences, effects, ADPCM/PCM/PSG), paced
  by the sound card so it cannot drift; volume, buffer and interpolation settings.
* **Fast forward** (2–4×), faster dialogue text, game language (English, French, German,
  Italian, Spanish).
* **Crash-safe saves** and **soft reset** (L+R+Start+Select).
* **F8 display**: game rate, drawn frames, frame time, sound buffer, delay, underruns,
  dropped frames, clipping.

## 3. Installation

1. **Download** `BISR-Windows-x64.zip` from the
   [Releases page](https://github.com/KarimTV15/Story-Inside/releases) (marked
   *Pre-release*: not fully tested in game). The release notes give its SHA-256: compare it
   with `certutil -hashfile BISR-Windows-x64.zip SHA256`. Newer development builds are the
   artifact `BISR-Windows-x64` of each
   [build run on `develop`](https://github.com/KarimTV15/Story-Inside/actions/workflows/build.yml?query=branch%3Adevelop)
   (needs a GitHub login).
2. **Extract** the whole zip into a folder you can write to, e.g. `C:\Games\BISR` (not
   `Program Files`). Keep the folders next to BISR.exe.
3. **Start** `BISR.exe`. Windows SmartScreen may warn because the program is not signed:
   *More info → Run anyway*.
4. **Select the ROM**: click **SELECT ROM** or drop the `.nds` file on the window. BISR
   shows whether it is supported ([ROM selection](#4-rom-selection)).
5. **Build**: click **BUILD GAME**. The first time, BISR asks whether it may download the
   C compiler (w64devkit 2.11.0, about 69 MB, from its official GitHub release); it checks
   the file's SHA-256 before using it. The build then takes a few minutes and shows each
   stage. It happens once per ROM and BISR version.
6. **Play**: click **PLAY**.
7. **Configure**: **Settings** (bottom row) has four pages: General, Display, Sound and
   Touchscreen / Accessibility. Changes apply the next time you press PLAY.

## 4. ROM selection

| Release | Game code | Status in BISR | Reference dump |
|---|---|---|---|
| Europe (also sold in Australia) | `CLJP`, revision 0 | **Supported**; short play tests by the owner (0.2.2) | 134217728 bytes, SHA-1 `5F35BFBF79A0947740795DD770D99E8EEA3AC85E` |
| USA | `CLJE` | **Supported, not fully tested in game**; booted and played ~5 minutes by the owner (0.2.9) | SHA-1 `099B07D55C43601C4866D475032AB9431356CC5D` (from the CC0 USA decompilation project) |
| Japan | `CLJJ` | Recognised, **not supported** (no recompiler configuration exists) | – |
| Korea | `CLJK` | Recognised, **not supported** (no recompiler configuration exists) | – |

Other dumps of the European and USA cartridges (different SHA-1, e.g. a decrypted or
encrypted secure area) are accepted: the build compares every code module with BISR's
configuration and stops if one differs.

BISR.exe shows one of these results:

| Result | Meaning |
|---|---|
| SUPPORTED | exactly the supported dump |
| ALTERNATE DUMP - CODE CHECKED DURING BUILD | same cartridge, different SHA-1 (secure area encrypted or decrypted, different padding). The build compares all 144 code modules with the expected hashes and stops if one differs. An encrypted secure area needs your own ARM7 BIOS dump (`biosnds7.rom`) |
| SUPPORTED + UNTESTED IN GAME | the USA release (`CLJE`, 0.2.8): buildable, its code is checked module by module during the build, nobody has played it with BISR yet |
| IDENTIFIED BUT UNSUPPORTED | another region or revision (e.g. Japan, Korea) |
| INVALID ROM / UNKNOWN ROM | not a DS ROM, or another game |

**Unsupported ROM**: BUILD GAME stays disabled and the status line says why. Nothing is
built, copied or changed. Other games, trimmed dumps, patched or translated ROMs cannot be
built.

BISR only reads the ROM where it is. It never copies it into its own folders, modifies or
uploads it. Details and manual checks:
[docs/ROM_AND_WINDOWS_BUILD.md](docs/ROM_AND_WINDOWS_BUILD.md).

## 5. Building the game

**BUILD GAME** runs these stages and shows each one: ROM verification, toolchain
verification, extraction (dsd), disassembly, recompilation (ARM to C), native compilation
(GCC), linking, verification. A finished build is reused until the ROM, BISR's version or
the build format changes; after an update BISR says "rebuilding is recommended".

Everything generated from the ROM stays on your computer. Do not share it: it contains
Nintendo's copyrighted work. Manual build without BISR.exe:
[docs/ROM_AND_WINDOWS_BUILD.md](docs/ROM_AND_WINDOWS_BUILD.md#4-building-by-hand-windows-developers).

## 6. Where BISR stores files

All in `%LOCALAPPDATA%\BISR` (paste this into Explorer's address bar). With an empty file
`portable.txt` next to BISR.exe, everything goes to the `data` folder next to it instead.

| What | Where (inside that folder) |
|---|---|
| Settings | `settings.ini` |
| Saves | `saves\eur\bis.sav` (*Save folder* button) |
| Save backups (up to 10) | `saves\eur\backups\` |
| Logs | `logs\build-*.log`, `logs\game.log`, `save.log`, `battle.log`, `diagnostic_summary.txt` and more ([docs/DIAGNOSTICS.md](docs/DIAGNOSTICS.md)) |
| Built game | `builds\eur-<start of ROM SHA-1>\` |
| Downloaded compiler | `toolchain\w64devkit-2.11.0\` |

To uninstall, delete the BISR folder and `%LOCALAPPDATA%\BISR` (back up `saves` first).
Your ROM is never copied into these folders.

## 7. Controller and keyboard

| Controller | DS |
|---|---|
| Face buttons, by position: right / bottom / top / left | A / B / X / Y |
| D-pad or left stick | D-pad |
| LB or LT / RB or RT | L / R |
| Start / Back (View) | Start / Select |
| Right stick | moves the stylus cursor |
| R3 (right stick click) | stylus mode on/off |
| L3 (left stick click) | microphone ("blow") |

`BIS_PAD_LAYOUT=label` maps by the printed labels instead of position.

Keyboard: WASD or arrows = d-pad, K/J = A/B, I/U = X/Y, Q/E = L/R, Enter/Backspace =
Start/Select, M = microphone, Tab = fast forward, F8 = FPS display, F9 = show/hide the
second screen, F10 = swap screens, F11 = fullscreen, F12 = screenshot, Esc = quit.

## 8. Touchscreen and stylus

* **Mouse**: the left button on the bottom screen (or on its overlay) is the stylus.
* **Controller stylus mode** (R3): the sticks move a cursor; A, LB or RT touch while
  held (move to drag); X taps rapidly; Y draws circles. D-pad, B, R, Start and Select keep
  working.
* Settings (BISR.exe, page *Touchscreen / Accessibility*): speed, precise response,
  assists, cursor, hints.
* There is no automatic solving or skipping of mini-games: it could corrupt progress.

The touch data takes the game's real path (ARM7 touch samples and firmware calibration);
no game memory is patched. Details: [docs/PC_EXPERIENCE.md](docs/PC_EXPERIENCE.md).

## 9. Display modes

| Mode | Description |
|---|---|
| Immersive 16:9 (default) | the active screen large; the second screen as an overlay when needed (stylus, mouse, microphone), position, size and opacity adjustable; side bars show a blurred copy of the picture |
| Original DS | both screens stacked |
| Side by side | both screens next to each other |
| Main + overlay | like Immersive, overlay always shown |
| Main screen only / Bottom screen only | one screen |

The game renders at 256×192 per screen. BISR scales it (integer or smooth), it does not
render at a higher resolution or a wider field of view; why is explained in
[docs/PC_EXPERIENCE.md](docs/PC_EXPERIENCE.md). VSync is switched off on monitors slower
than 59.5 Hz, because the game runs at 59.83 Hz.

## 10. Audio

| Setting (Settings → Sound) | Effect |
|---|---|
| Volume | 0–100 % |
| Sound buffer | 85–270 ms. Larger values prevent crackling on slow PCs and add delay |
| Sound interpolation | **Original (DS)** holds each sample like the hardware; **Smooth** interpolates linearly (softer high tones) |

BISR reimplements the DS sound driver; the game's own sound data is played from your ROM.
0.2.6 compared every sound effect with an independent implementation and fixed five
differences; 0.2.7 fixed memory-safety problems found by random-input testing and aligned
volume steps and pitch bend with the hardware; 0.2.9 plays at the DS mixer level (BISR had
halved it, 6 dB quieter) and pans like the hardware. The game does not use the DS echo/reverb hardware, so BISR adds no echo.
Details, evidence and what is still unverified: [docs/AUDIO.md](docs/AUDIO.md). Audio
changes since 0.2.2 are **untested in game**.

## 11. Screenshots

No in-game screenshots are published in this repository: they would show Nintendo's
copyrighted artwork. These show BISR's own windows and synthetic test patterns.

| | |
|---|---|
| ![Settings, Display page](docs/screenshots/settings-display-0.2.6.png) | ![Settings, Sound page](docs/screenshots/settings-sound-0.2.6.png) |
| *Settings → Display* | *Settings → Sound* |
| ![Settings, Touchscreen / Accessibility page](docs/screenshots/settings-touchscreen-0.2.6.png) | ![Immersive 16:9 with overlay and stylus hint](docs/screenshots/test-pattern-immersive-16x9.png) |
| *Settings → Touchscreen / Accessibility (virtual stylus)* | *Immersive 16:9 with the second screen as an overlay and the stylus hint. **Test pattern**, not the game* |
| ![Immersive 16:9 without overlay](docs/screenshots/test-pattern-immersive-16x9-no-overlay.png) | |
| *Immersive 16:9, blurred side bars. **Test pattern*** | |

Settings pages: BISR.exe 0.2.6-preview on a GitHub Actions Windows machine (workflow step
"Screenshots of the launcher"). Test patterns: `port/recomp/test/test_frontend_sdl.c`.

## 12. Troubleshooting

| Problem | What to do |
|---|---|
| **ROM rejected** ("IDENTIFIED BUT UNSUPPORTED", "UNKNOWN ROM", "INVALID ROM") | Only the European revision 0, untrimmed (134,217,728 bytes), can be built. Check the file is the `.nds` itself, not a zip. See [ROM selection](#4-rom-selection) |
| Build asks for the ARM7 BIOS | your dump has an encrypted secure area: select your own `biosnds7.rom` (16384 bytes) |
| **Build fails** | click *Log* and open the newest `build-*.log`; the last lines name the stage. Exit code 5: the dump's code differs (patched, translated or damaged), the log lists the modules |
| Compiler download fails | needs internet access to `github.com`; a proxy or firewall may block it. A changed or incomplete file is rejected by its SHA-256; click BUILD GAME again |
| **Missing dependencies** / "tools missing" | extract the *whole* zip again into a new folder; do not move BISR.exe out of it. Antivirus programs sometimes quarantine `ninja.exe` or the compiler: allow the BISR folders |
| **No sound** | F8 shows the audio error, if any. Check Settings → Sound → Volume and the Windows output device; BISR plays on the Windows default output device |
| **Crackling** | raise *Sound buffer*; F8 shows underruns and clipping per second; close programs that load the CPU; report `game.log` |
| **Controller not detected** | connect it before or while the game runs (hot-plug works); it must be recognised as a gamepad by SDL 3 (XInput, DualShock/DualSense, Switch Pro and most others). Steam Input may take over a controller: try with Steam closed |
| **Virtual stylus** does nothing | press R3 (right stick click) to switch stylus mode on; the hint at the top shows the buttons. Settings → Touchscreen / Accessibility for speed and assists |
| **Black screen** or window does not open | update the graphics driver; set Settings → Display → *Start in fullscreen* to Off; the error is in `logs\game.log` |
| **Save recovery** | BISR keeps up to 10 backups in `saves\eur\backups\`. Close the game, copy the backup you want to `saves\eur\bis.sav`. After a crash during saving, a complete `bis.sav.tmp` is used automatically |
| **Crash** | `logs\game.log` has the last messages. Report it with the BISR version (*About*) |

Easiest: Settings → Advanced → **EXPORT DIAGNOSTIC REPORT** (one ZIP with all logs, no ROM or
save data, your user name and folders replaced; more detail with *Diagnostic log level* →
Detailed). Or attach the build log or `game.log` when you
[report a bug](https://github.com/KarimTV15/Story-Inside/issues/new/choose). Never attach
your ROM, extracted files, BIOS or save file.

## 13. Build from source

Without a ROM, this builds the ROM tool, the launcher (Windows), all unit tests and link
checks of the complete runtime. Requirements: CMake 3.20+, a C11/C++20 compiler,
optionally SDL 3.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build --parallel 2
```

```bash
ctest --test-dir build --output-on-failure
```

All tests use synthetic data. With sanitizers (GCC/Clang):
`-DCMAKE_C_FLAGS="-fsanitize=address,undefined" -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined"`.

The Windows package: `python scripts/package_windows.py` (see the `windows-package` job in
`.github/workflows/build.yml`).

| Path | Contents |
|---|---|
| `src/launcher/` | BISR.exe (logic in `core.cpp`, window in `win32_main.cpp`) |
| `port/` | recompiler, runtime, configuration (from bis-recomp, BISR changes marked `BISR:`) |
| `port/recomp/runtime/` | memory, threads, ARM7 replacement, 2D/3D, sound, SDL frontend |
| `include/bisr/`, `src/`, `tools/bisr-rominfo/` | ROM identification |
| `tests/`, `port/recomp/test/` | tests (synthetic data only) |
| `scripts/` | packaging, tool pinning, prohibited-data check |

## 14. Third-party software

| Component | Use | In the Windows zip | License |
|---|---|---|---|
| bis-recomp | base of `port/` | yes (source) | GPL-3.0 |
| SDL 3 | window, input, audio | yes | zlib |
| dsd | ROM extraction and disassembly | yes | MIT |
| Ninja | build tool | yes | Apache-2.0 |
| Python 3.12 (with OpenSSL, libffi, bzip2, SQLite) | build scripts | yes | PSF-2.0 and others |
| w64devkit 2.11.0 (GCC, binutils, Mingw-w64) | compiles the game | **no**, downloaded by BISR.exe | GPL-3.0 and others |

Versions, sources, SHA-256 and licence texts: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
and `scripts/windows_tools.json`.

## 15. Licensing and legal

BISR is GPL-3.0-only, see [LICENSE](LICENSE); `port/` keeps upstream's license
(`port/LICENSE`). Where each part of the code comes from:
[docs/CODE_PROVENANCE.md](docs/CODE_PROVENANCE.md). Why the compiler is downloaded and which
legal questions are still open: [docs/LEGAL.md](docs/LEGAL.md). No legal review has been
done.

This repository and the Windows package contain no ROMs, game assets, game code, BIOS or
firmware. You need your own copy of the game. BISR is an independent, unofficial software
project. It is not affiliated with, endorsed by, sponsored by or associated with Nintendo or
AlphaDream. All third-party trademarks and copyrighted works remain the property of their
respective owners.

## 16. Known limitations

* Europe and USA are supported (short play tests only); Japan and Korea are not.
* Saving in the game is not confirmed to work (see [CHANGELOG.md](CHANGELOG.md)).
* The game has not been played through; crashes and missing features are likely.
* Everything added after 0.2.2 is untested in game (see [Status](#1-status)).
* Sound: the mixer level follows the hardware description since 0.2.9, but neither it nor
  a few envelope details were compared with a recording from a real DS ([docs/AUDIO.md](docs/AUDIO.md)).
* No higher internal resolution, no widescreen field of view.
* No launcher for Linux or macOS.
* No GitHub release yet; the Windows zip is only a CI artifact (see
  [docs/LEGAL.md](docs/LEGAL.md)).

## 17. Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Never commit or attach ROMs, extracted game files,
BIOS dumps, saves or anything generated from the game. Security problems:
[SECURITY.md](SECURITY.md). Planned work: [ROADMAP.md](ROADMAP.md).

## 18. Acknowledgements

* DenisTRW and the contributors of [bis-recomp](https://github.com/DenisTRW/bis-recomp),
  on which BISR is built.
* The mlbis decompilation project (symbol names and addresses, CC0).
* Martin Korth's GBATEK (DS hardware documentation); SSEQPlayer by Naram Qashat and
  fincs' FeOS Sound System (reference for the sound driver's behaviour).
* The authors of SDL, dsd, w64devkit, Ninja and Python.
