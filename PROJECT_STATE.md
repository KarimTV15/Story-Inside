# Project state

_Last updated: 2026-12-03_

## Repository

- Official repository: https://github.com/KarimTV15/Story-Inside
  (SSH `git@github.com:KarimTV15/Story-Inside.git`; the cloud dev container
  uses HTTPS for the same repository).
- Branches:
  - `main`: initial commit only (`5016906`). Untouched; no release merged yet.
  - `develop`: active development (created from `claude/vigilant-bardeen-05jbjx` @ `f8f2d03`).
  - `claude/vigilant-bardeen-05jbjx`: earlier foundation work (`f8f2d03`), contained in `develop`.
- License: GPL-3.0-only (required by the bis-recomp import; see THIRD_PARTY_NOTICES.md).

## Commit status

Exact hashes are in `git log origin/develop`; this file is updated in the same
commit as the work it describes, so it cannot name its own hash.

| Status | State |
|--------|-------|
| LOCAL COMMIT | None pending at the time of writing. |
| PUSHED | `develop` up to and including this commit. |
| CI VERIFIED | `beb64c8` (touch/mic/controller, portable runtime): run 47177229061; `86fb1a9` (PM channel, ROM tool, docs): run 47178218364; `1defd12` (default save file): run 47179380124; `fc38469` (soft reset): run 47179764556. All passed all jobs: guard, Linux GCC+SDL3, macOS Clang+SDL3, Windows MinGW+SDL3, Windows MSVC. Later commits: see the Actions tab; not claimed here until checked. |
| RELEASED | None. |

## What works, and how it is verified

| Item | Verified how |
|---|---|
| Upstream game build (Windows, own ROM): boot, title, file select, opening scene, field, sound | Upstream's own play testing. **Not reproduced by BISR**: no ROM in the dev environment. |
| Runtime compiles and links on Windows (MinGW + SDL3, MSVC for tests), Linux, macOS | CI, with ROM-free stubs |
| Scheduler on Windows fibers and POSIX ucontext | Upstream scheduler tests, CI on all 3 OSes |
| Touch screen: calibration + auto-sampling | Unit tests modelled on the NitroSDK protocol; **untested in game** |
| Microphone protocol | Unit tests; **untested in game** |
| Power management (PM) channel | Unit tests; **untested in game** |
| Save file: write, verify, flush, reload in a new process | Unit test through the ARM7 card protocol; default save path checked with the ROM-free binary; **in-game save/load untested** |
| Soft reset restarts the program with the same arguments | Unit test (real re-exec on Linux/macOS, `_spawnv` on Windows); **untested in game** |
| Controller mapping | Unit tests; SDL3 frontend links; **untested with a real controller** |
| `bisr-rominfo` (header, SHA-1, CRC32, verdict for CLJP rev 0) | Unit tests (FIPS/CRC test vectors), synthetic ROM |

## Gameplay milestone

Unchanged from upstream: opening scene and field. BISR has not yet run the
game. The next step needs the ROM owner: build on Windows per
`docs/ROM_AND_WINDOWS_BUILD.md`, play, and report how far it gets.

## Supported ROM

Europe `CLJP` revision 0, 134217728 bytes, SHA-1
`5F35BFBF79A0947740795DD770D99E8EEA3AC85E`. Identify locally with
`bisr-rominfo <rom>` or `Get-FileHash -Algorithm SHA1 <rom>`.

## Outstanding

- A Windows tool setup script (downloading w64devkit, Ninja, dsd, SDL3 into
  `port/tools`) was not written: the exact release assets and the dsd
  version that matches `port/config/eur` could not be verified from the dev
  environment.

- **Play test on Windows with the real ROM** (owner): verify touch, mic,
  controller; find what breaks in battles, saving and progression.
- Battles: not verified upstream or here. No static evidence of a specific
  blocker yet; needs the play test or headless runs with a ROM.
- In-game save/load: the 8 KiB backup model is unit-tested and the windowed
  build now always keeps a save file; saving from the game menu is not yet
  verified with the ROM.
- Sound: upstream notes missing vibrato/portamento and crackling.
- Linux/macOS game build: the runtime builds there, but `setup_game.py` and
  the `.bat` scripts are Windows-only.
- Untranslated instructions: upstream reports ~0.4 % of functions not fully
  recompiled; the list can only be produced with the ROM.
