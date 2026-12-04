# BISR – Bowser's Inside Story Recompiled

[![build](https://github.com/KarimTV15/Story-Inside/actions/workflows/build.yml/badge.svg?branch=develop)](https://github.com/KarimTV15/Story-Inside/actions/workflows/build.yml?query=branch%3Adevelop)

BISR turns **your own** European ROM of the Nintendo DS game *Mario & Luigi: Bowser's
Inside Story* into a native PC program. It does this by static recompilation: the game's
ARM code is translated to C and compiled on your computer, and a runtime replaces the DS
hardware. BISR contains no game data. It is based on
[DenisTRW/bis-recomp](https://github.com/DenisTRW/bis-recomp) (GPL-3.0), imported into
`port/` and extended here.

> BISR is an independent, unofficial software project. It is not affiliated with,
> endorsed by, sponsored by or associated with Nintendo or AlphaDream. All third-party
> trademarks and copyrighted works remain the property of their respective owners.

## 1. Status

**Preview (0.2.5-preview). Not yet playable from start to finish. There is no official
release yet.**

| What | Verified how |
|---|---|
| Building the game from the supported ROM with BISR.exe, booting it, playing with sound and keyboard | Real ROM, by the project owner, with 0.2.2 (about 18,700 frames of play) |
| Touch screen, microphone, controller, controller stylus, 16:9 layouts, FPS display, crash-safe saves, sound effects (vibrato, portamento, sweep), sound interpolation | Unit and integration tests with **synthetic** data only. **Untested in game.** |
| Builds and tests on Windows (MinGW, MSVC), Linux, macOS; Windows package | GitHub Actions on every push (badge above shows the real result) |

Upstream reaches the title screen, file select, the opening scene and walking and talking
in the field. How far the game can be played beyond that has not been established. See
[PROJECT_STATE.md](PROJECT_STATE.md) for the current state of every item.

## 2. Features

* **BISR.exe** for Windows: select the ROM, identify it (SHA-1/SHA-256, region,
  revision, dump variant), build the game with bundled, pinned tools, play. Build cache,
  logs, settings, automatic save backups, portable mode.
* **Touch screen** with the mouse, or with a controller in *stylus mode* (cursor, hold,
  drag, rapid-tap and circle assists).
* **Microphone**: a key or button counts as blowing into the microphone.
* **Controllers**: any SDL3 gamepad, hot-plug, up to 4.
* **Display**: Immersive 16:9 (default), Original DS, Side by side, Main + overlay, single
  screen; integer or smooth scaling, fullscreen.
* **Fast forward** (2–4×), faster dialogue text, game language (English, French, German,
  Italian, Spanish), volume, sound buffer, sound interpolation.
* **Crash-safe saves**: written to a temporary file, flushed, then swapped in.
* **Soft reset** (L+R+Start+Select) restarts the game and keeps the save.
* FPS display (game rate, drawn frames, frame time, sound underruns, clipping).

What BISR changes compared with bis-recomp is listed in [CHANGELOG.md](CHANGELOG.md).

## 3. Screenshots

![BISR.exe after selecting a synthetic test file](docs/screenshots/launcher-0.2.5.png)

*BISR.exe on a GitHub Actions Windows machine, version 0.2.5-preview, with a synthetic test
file selected (no game data; therefore "UNKNOWN ROM").*

![Immersive 16:9 layout with a synthetic test pattern](docs/screenshots/test-pattern-immersive-16x9.png)

*Immersive 16:9 layout with the second screen as an overlay and the stylus hint. Synthetic
test pattern from `port/recomp/test/test_frontend_sdl.c`, not the game.*

No in-game screenshots are published in this repository: they would show Nintendo's
copyrighted artwork.

## 4. Requirements

* Windows 10 or 11, 64-bit, for BISR.exe and the Windows package.
* The European ROM of the game (`CLJP`, revision 0, 128 MiB untrimmed), dumped from your
  own cartridge. See [ROM selection](#6-rom-selection).
* Disk space for the extracted game and the build in `%LOCALAPPDATA%\BISR`. The exact
  size has not been measured for this preview.
* A graphics card supported by SDL 3 (Direct3D, OpenGL or Vulkan).
* For building from source: see [Build from source](#13-build-from-source).

Linux and macOS: the runtime builds and its tests run there, but there is no launcher and
building the game on those systems is not supported yet.

## 5. Quick start (Windows)

1. Download `BISR-Windows-x64.zip`. Until there is a GitHub release it is only available
   as the artifact `BISR-Windows-x64` of a successful
   [build run](https://github.com/KarimTV15/Story-Inside/actions/workflows/build.yml)
   (needs a GitHub login). Compare its SHA-256 with the `.sha256` file next to it.
2. Extract it to a folder you can write to, and double-click **BISR.exe**.
3. **SELECT ROM** (or drop the `.nds` file on the window).
4. **BUILD GAME**. This takes a few minutes, once.
5. **PLAY**.

## 6. ROM selection

| | |
|---|---|
| Region / game code / revision | Europe / `CLJP` / 0 |
| Size | 134217728 bytes |
| SHA-1 | `5F35BFBF79A0947740795DD770D99E8EEA3AC85E` |

BISR.exe shows one of these results:

| Result | Meaning |
|---|---|
| SUPPORTED | exactly the supported dump |
| ALTERNATE DUMP - CODE CHECKED DURING BUILD | same cartridge, different SHA-1 (secure area encrypted or decrypted, different padding). The build compares all 144 code modules with the expected hashes and stops if one differs. An encrypted secure area needs your own ARM7 BIOS dump (`biosnds7.rom`) |
| IDENTIFIED BUT UNSUPPORTED | another region or revision (e.g. USA `CLJE`) |
| INVALID ROM / UNKNOWN ROM | not a DS ROM, or another game |

BISR only reads the ROM where it is. It never copies it into its own folders, modifies or
uploads it. Details and manual checks:
[docs/ROM_AND_WINDOWS_BUILD.md](docs/ROM_AND_WINDOWS_BUILD.md).

## 7. Building the game

**BUILD GAME** runs these stages with the tools in the zip, and shows each one:
ROM verification, toolchain verification, extraction (dsd), disassembly, recompilation
(ARM to C), native compilation (GCC), linking, verification.

* Output: `%LOCALAPPDATA%\BISR\` (`build\`, `logs\build-*.log`, `saves\eur\bis.sav`,
  `backups\`). With a file `portable.txt` next to BISR.exe, everything goes to `data\`
  next to it instead.
* A finished build is reused until the ROM, BISR's version or the build format changes.
* Everything generated from the ROM stays on your computer. Do not share it.
* Manual build without BISR.exe: [docs/ROM_AND_WINDOWS_BUILD.md](docs/ROM_AND_WINDOWS_BUILD.md#4-building-by-hand-windows-developers).

## 8. Controller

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

## 9. Touchscreen and stylus

* **Mouse**: the left button on the bottom screen (or on its overlay) is the stylus.
* **Controller stylus mode** (R3): the sticks move a cursor; A, LB or RT touch while
  held (move to drag); X taps rapidly; Y draws circles. D-pad, B, R, Start and Select keep
  working.
* Settings (BISR.exe, page *Touchscreen / Accessibility*): speed, precise response,
  assists, cursor, hints.
* There is no automatic solving or skipping of mini-games: it could corrupt progress.

The touch data takes the game's real path (ARM7 touch samples and firmware calibration);
no game memory is patched. Details: [docs/PC_EXPERIENCE.md](docs/PC_EXPERIENCE.md).

## 10. Display modes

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

## 11. Audio settings

| Setting (BISR.exe) | Effect |
|---|---|
| Volume | 0–100 % |
| Sound buffer | 85–270 ms. Larger values prevent crackling on slow PCs and add delay |
| Sound interpolation | **Original (DS)** holds each sample like the hardware; **Smooth** interpolates linearly |

Causes of crackling that were found and what was done about them:
[docs/AUDIO.md](docs/AUDIO.md). The F8 display shows sound underruns and clipped samples.

## 12. Troubleshooting

| Problem | What to do |
|---|---|
| "IDENTIFIED BUT UNSUPPORTED" | only the European revision 0 works |
| Build stops: "ARM7 BIOS needed" | your dump has an encrypted secure area: select your own `biosnds7.rom` (16384 bytes) |
| Build stops with exit code 5 | the dump's code differs (patched, translated or damaged); the log lists the modules |
| Crackling sound | increase *Sound buffer*; check F8 for underruns; report `game.log` |
| Window does not open | update the graphics driver; the error is in `%LOCALAPPDATA%\BISR\logs` |
| Save missing after a crash | BISR keeps up to 10 backups in `backups\`; a complete `bis.sav.tmp` is used automatically |
| Antivirus blocks the build | the bundled GCC and Ninja create many files; allow the BISR folder |

Please include the build log or `game.log` when you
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

## 14. Third-party dependencies

| Component | Use | License |
|---|---|---|
| bis-recomp | base of `port/` | GPL-3.0 |
| SDL 3 | window, input, audio | zlib |
| dsd | ROM extraction and disassembly (bundled) | see notices |
| w64devkit (GCC, binutils) | compiles the game on your PC (bundled) | GPL-3.0 and others |
| Ninja | build tool (bundled) | Apache-2.0 |
| Python (embeddable) | build scripts (bundled) | PSF |

Versions, sources and SHA-256: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and
`scripts/windows_tools.json`.

## 15. Licensing

GPL-3.0-only, see [LICENSE](LICENSE). `port/` keeps upstream's license (`port/LICENSE`).
Where each part of the code comes from: [docs/CODE_PROVENANCE.md](docs/CODE_PROVENANCE.md).

## 16. Legal disclaimer

BISR is an independent, unofficial software project. It is not affiliated with, endorsed
by, sponsored by or associated with Nintendo or AlphaDream. All third-party trademarks and
copyrighted works remain the property of their respective owners.

This repository and the Windows package contain no ROMs, game assets, game code, BIOS or
firmware. You need your own copy of the game. Open legal questions are listed in
[docs/LEGAL.md](docs/LEGAL.md); no legal review has been done.

## 17. Known limitations

* Only the European revision 0 can be built.
* The game has not been played through; crashes and missing features are likely.
* Everything added after 0.2.2 is untested in game (see [Status](#1-status)).
* Sound: the DS sound capture (echo effects) is missing; the effect scaling follows the
  community format documentation and was not compared with real hardware.
* No higher internal resolution, no widescreen field of view.
* No launcher for Linux or macOS.
* Windows package only as a CI artifact, not as a GitHub release (see
  [docs/LEGAL.md](docs/LEGAL.md#open-questions-no-legal-review-has-been-done)).

## 18. Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Never commit or attach ROMs, extracted game files,
BIOS dumps, saves or anything generated from the game. Security problems:
[SECURITY.md](SECURITY.md). Planned work: [ROADMAP.md](ROADMAP.md).

## 19. Acknowledgements

* DenisTRW and the contributors of [bis-recomp](https://github.com/DenisTRW/bis-recomp),
  on which BISR is built.
* The mlbis decompilation project (symbol names and addresses, CC0).
* Martin Korth's GBATEK (DS hardware documentation).
* The authors of SDL, dsd, w64devkit, Ninja and Python.
