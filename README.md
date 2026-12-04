# Story-Inside (BISR)

**BISR, Mario & Luigi: Bowser's Inside Story Recompiled.** A native PC version
of the Nintendo DS game, built by static recompilation from **your own** ROM.

BISR is based on [DenisTRW/bis-recomp](https://github.com/DenisTRW/bis-recomp)
(GPL-3.0), imported into `port/` and extended here.

> **Status:** not yet a complete playthrough. Upstream reaches the title
> screen, file select, the opening scene and walking/talking in the field, with
> sound. BISR adds touch screen, microphone and controller support and makes
> the runtime build on Linux and macOS. **None of the BISR additions has been
> tested with the real game yet**: no ROM is available to the developers in CI.
> They are verified by unit tests against the NitroSDK message formats. See
> [PROJECT_STATE.md](PROJECT_STATE.md).

## Legal

This repository contains **no** ROMs, game assets, Nintendo code, BIOS or
firmware. The game's code is translated on your PC from your own ROM and is
never committed or distributed. Not affiliated with or endorsed by Nintendo.

## Getting started (Windows)

**Preview.** Download `BISR-Windows-x64.zip` (CI artifact of the `windows-package`
job, later a GitHub pre-release), extract it, double-click **BISR.exe**, then:
**Select ROM** → **Build game** (a few minutes, once) → **Play**. The zip contains the
build tools (pinned, SHA-256 verified); nothing else needs installing.

Only the European `CLJP` revision 0 (SHA-1 `5F35BFBF79A0947740795DD770D99E8EEA3AC85E`)
can be built. The USA version is recognised but not supported yet. Details, the manual
build and controls: **[docs/ROM_AND_WINDOWS_BUILD.md](docs/ROM_AND_WINDOWS_BUILD.md)**.

Controls: keyboard, mouse as the stylus, M to blow into the microphone, and any
SDL3 gamepad, including the touch screen (R3: stylus mode). Default display:
Immersive 16:9 (main screen large, second screen as an overlay when needed).
See [docs/PC_EXPERIENCE.md](docs/PC_EXPERIENCE.md) for what was done and what is not possible.

## What BISR adds to bis-recomp

| Area | Before (upstream) | BISR |
|---|---|---|
| Touch screen | Auto-sampling acknowledged, but no samples ever sent; no calibration | Mouse or controller stylus; per-frame samples; firmware calibration that maps pixels exactly |
| Microphone | Channel 9 unanswered: any MIC request waited forever | Full ARM7 MIC protocol; key/button = blowing |
| Power management | Channel 8 unanswered; the mic scenes call `PM_SetAmp`, which waits for a reply | PMIC register model, utility, sync, sleep |
| Soft reset (L+R+Start+Select) | `OS_ResetSystem` waits forever for the ARM7 | Save, then restart the program |
| Save file | Only with `--save`; BISLauncher and `run_pc.bat` did not pass it | Always kept in `port/saves/bis.sav` |
| Controller | Keyboard only | SDL3 gamepads, hot-plug, position or label layout |
| Platforms | Windows only (Windows fibers) | Runtime also builds and runs its tests on Linux and macOS |
| Windows app | WPF launcher that starts a build made by hand | `BISR.exe`: pick ROM, identify (SHA-1/SHA-256, profiles), build, play; build cache, logs, settings, save backups |
| Build tools | Placed in `tools\` by hand | Bundled in the zip, pinned versions, SHA-256 checked when downloaded and by BISR.exe |
| Fast forward / volume | – | Tab (hold or toggle, 2–4×), volume setting |
| CI | none | Windows (MinGW + SDL3 and MSVC), Linux, macOS; ROM-free link checks of the full runtime |

## Developer build (no ROM needed)

Requirements: CMake 3.20+, a C11/C++20 compiler, optionally SDL3.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build --parallel 2
```

```bash
ctest --test-dir build --output-on-failure
```

This builds `bisr-rominfo`, the unit tests, and ROM-free link checks of the
complete runtime (`bis_runtime_romfree`, plus `bis_pc_romfree` when SDL3 is
found). The link-check programs cannot run the game.

## Layout

| Path | Contents |
|------|----------|
| `port/` | The recompiler, runtime, launcher and docs (from bis-recomp, with BISR changes) |
| `port/recomp/runtime/` | Runtime: memory, threads, ARM7 replacement, 2D/3D, sound, SDL frontend |
| `include/bisr/`, `src/`, `tools/bisr-rominfo/` | ROM identification library and tool |
| `tests/`, `port/recomp/test/` | Unit tests (synthetic data only) |
| `cmake/port.cmake` | CMake targets for the runtime tests and link checks |
| `references/` | Git-ignored clones of reference projects, see `REFERENCES.md` |
| `docs/` | Guides |

## License

GPL-3.0-only (see [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
