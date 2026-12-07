# Project state

_Last updated: 2026-12-07 (0.3.4-preview)_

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
| CI VERIFIED | **0.3.4-preview** (Save Album freeze: VCount interrupt while waiting, build format 16): `d7f1cf0` run 47731948696: all 7 jobs passed; package `BISR-Windows-x64.zip` 1649 files, 19.5 MiB, SHA-256 `ab706cedb632ca0e50476246a235f7628236119f10e028ec96fe8bd86b4e18f2` (artifact `BISR-Windows-x64`, https://github.com/KarimTV15/Story-Inside/actions/runs/47731948696), self-test 0.3.4-preview, smoke test passed (no ROM). Later commits: see the Actions tab. **The fix is untested in game.** Local before push: Linux 24/24, ASan/UBSan/LSan 24/24 (incl. the SDL whole-app tests), MinGW-w64 compile of the changed sources. **0.3.3-preview** (save trigger trace, code trail, build format 15): `22c92ce` run 47727746282: all 7 jobs passed; package `BISR-Windows-x64.zip` 1648 files, 19.5 MiB, SHA-256 `c1549a4c9734d7c13f1dce655d156f58445a1790abf8020583af45bdd57bda09` (artifact `BISR-Windows-x64`, https://github.com/KarimTV15/Story-Inside/actions/runs/47727746282), self-test 0.3.3-preview, smoke test passed (no ROM). Later commits: see the Actions tab. Local: Linux 23/23, ASan/UBSan/LSan 19/19, MinGW syntax checks, 22,000 fuzzed instructions with 0 translation differences. **0.3.2-preview** (diagnostics and deep logging, build format 14): `1a2bf08` run 47709202974: all 7 jobs passed (guard, Linux GCC+SDL3, Linux ASan+UBSan, macOS, Windows MinGW+SDL3, Windows MSVC, Windows package); package `BISR-Windows-x64.zip` 1648 files, 19.5 MiB, SHA-256 `5baa454bc30b8c93081315ff1333592f2e5f25dd31432627e6c72b379f40b9d9` (artifact `BISR-Windows-x64`, https://github.com/KarimTV15/Story-Inside/actions/runs/47709202974), BISR.exe self-test reports 0.3.2-preview, package smoke test passed (no ROM). Later commits (this line): see the Actions tab. Local checks before push: Linux GCC build, 23/23 CTest tests passed; ASan/UBSan/LSan build with warnings as errors, 19/19 passed with no sanitizer report; MinGW-w64 syntax check of BISR.exe and the runtime diagnostics sources; `check-no-rom-data.sh` OK. **The diagnostics are untested in game.** **0.3.1-preview** (save status stuck at BUSY fixed by timed card replies, IE-masked interrupts latched, HBlank/start-of-display DMA, four recompiler CPU fixes, battle texture guard; build format 13): `cf22785` run 47672450387: all 7 jobs passed (guard, Linux GCC+SDL3, Linux ASan+UBSan, macOS, Windows MinGW+SDL3, Windows MSVC, Windows package); package `BISR-Windows-x64.zip` 1644 files, 19.4 MiB, SHA-256 `f563c3c25bd60a3e80513b00deba42983e5ad10c47cb561cbeea9e547cd2718f`, BISR.exe self-test reports 0.3.1-preview, package smoke test passed (no ROM). Later commits (this line): see the Actions tab. Local checks: Linux GCC build, 21/21 CTest tests passed, ASan/UBSan/LSan build 18/18 passed with no sanitizer report, recompiler fuzz 10,000 instructions with 0 differences. **All 0.3.1 changes are untested in game.** **0.3.0-preview**: `1782d01` (recompiler: vtable targets inside merged functions, computed jumps via a register; crash report) run 47522074528: 6 of 7 jobs passed, *Linux sanitizers* failed because UBSan stopped the crash test's deliberate null write (test changed to raise SIGSEGV in the next commit). `50d5f1a` (version 0.3.0-preview) superseded by `fd7734b` (release job) run 47524775730: all 7 jobs passed; package `BISR-Windows-x64.zip` 1640 files, 19.4 MiB, SHA-256 `278f94882932c858cd43cdca541e5ecb79942572317ac0ca12cbf07d407b8441`, BISR.exe self-test 0.3.0-preview, smoke test passed incl. compiler download (`--fetch-toolchain`) and a compile with it. The published release's zip is rebuilt by the publishing run; its SHA-256 is in the release notes. **0.2.9-preview** (owner's real-ROM report: saving does not work, sprites glitch, sound not accurate): `14f9860` (save pipeline: faithful card replies, checked writes, retries, save errors visible) run 47434302395; `b69c1e3` (2D frame timing, affine/bitmap sprites, windows, mosaic, affine BGs) run 47435873482, incl. the whole-application test on Windows, Linux and macOS; `ac1afce` (DS mixer level and pan; its run was cancelled by the next push, which contains it); `71a822a` (version 0.2.9-preview, build format 9; contains all 0.2.9 code) run 47436674856, all 7 jobs passed; **0.2.9-preview package** `BISR-Windows-x64.zip` 1661 files, 19.5 MiB, SHA-256 `3f71d913c4f000a97a9f36beea862fa243d829002959fb09a695225e314266ee` (artifact `BISR-Windows-x64`, https://github.com/KarimTV15/Story-Inside/actions/runs/47436674856), BISR.exe self-test reports 0.2.9-preview, package smoke test passed (no ROM). Later commits (this line): see the Actions tab. All 0.2.9 changes are **untested in game**. **0.2.8-preview**: `fb36012` (USA configuration, pushed together with the next commit) and `2746689` (region-aware build) run 47315275848, `3b58897` (branding) run 47315927160, `a70fa56` (launcher redesign) run 47416497986: all passed. 0.2.7-preview (7 jobs each, incl. the new *Linux sanitizers* job): `f2e6de5` (sound driver memory-safety fixes, fuzz test, sanitizer CI) run 47305242481; `3759847` (save recovery, kill-during-save test) run 47306237598; `c7137d4` (sound accuracy: volume 1, pitch bend, 7-bit volume steps) run 47306577119; `e0fc4d4` (ROM-free whole-application test; frontend shutdown, startup underrun, duplicate controller) run 47307514476, `port_whole_app` and `port_whole_app_immersive` passed on Windows MinGW, Linux and macOS; `15dca1d` (fifth controller, docs/TESTING.md) run 47308192047. All passed. `6b21a72` (saves written sooner, version 0.2.7-preview, build format 7; contains all 0.2.7 code) run 47308595035, all 7 jobs passed; **0.2.7-preview package** `BISR-Windows-x64.zip` 1228 files, 18.7 MiB, SHA-256 `ae0507f96b383235a7a907cb728931cad9ac861d9fd2030f1d3f8279038ede72` (artifact `BISR-Windows-x64`, https://github.com/KarimTV15/Story-Inside/actions/runs/47308595035), BISR.exe self-test reports 0.2.7-preview, package smoke test passed (no ROM). Later commits (documentation only): see the Actions tab. 0.2.6-preview: `8dd1d5a` (sound fixes, compiler download, legal docs, README; contains all of 0.2.6 except the commit that adds this line): run 47299428203, all 6 jobs passed; package `BISR-Windows-x64.zip` 1228 files, 18.8 MiB, SHA-256 `0c47e74f4ecb1b6c7b9fff1f916d4baf6dcdc90342024737cb98e456248d54c6`, package smoke test passed (no ROM; compiler downloaded, test unit built in a path with a space), launcher and settings screenshots captured. `1ca1f9d` (BISR.exe built with the pinned w64devkit 2.11.0 / GCC 16.2.0 and Ninja 1.13.2, launcher kept inside the work area, screenshots): run 47299987483, all 6 jobs passed; **0.2.6-preview package** `BISR-Windows-x64.zip` 1228 files, 18.7 MiB, SHA-256 `b283a61edd8a773c65c0c30b7271fb71b4492d34f147105c784aba20a93b7cdd` (artifact `BISR-Windows-x64`, https://github.com/KarimTV15/Story-Inside/actions/runs/47299987483); BISR.exe SHA-256 `401d9996ce5bc157cf9df3fb43a6e31d48e52123dc187db9ff34af97073c83fd`, imports only Windows system DLLs. Package contents also checked in the dev container on an equivalent local packaging (no compiler, no game data, all SHA256SUMS entries match). Later commits (this documentation update): see the Actions tab. Earlier 0.2.6 commits: `978cde0` failed (MSVC C4457; package smoke test found the build failing in a path with a space), fixed in `4afa367`; `4afa367` failed on MSVC only (second C4457), fixed in `9195ed0`; its *Windows package* job passed (compiler download, build in a spaced path). 0.2.5-preview: `e11e43c` (stability, sound, legal docs, README; includes all of 0.2.4): run 47245770738, all 6 jobs passed. `bd4b4d2` (reproducible package, PROJECT_STATE, no tracked bytecode; contains all of 0.2.5): run 47246209115, all 6 jobs passed; package `BISR-Windows-x64.zip` 5801 files, 100.0 MiB, SHA-256 `0beebddab813e8e11e683aae75b79764897e95095484f75f8cfa0d724216279f`, package smoke test passed (no ROM). Later commits: see the Actions tab. Earlier 0.2.4/0.2.5 commits failed: `84f71fe`, `d88c7ed` (headless build: implicit declarations; macOS frontend test), `f332d6e` (macOS frontend test only); fixed in `f332d6e` and `c0a348d`. `64763eb` (0.2.3-preview: Up fix, language/VSync/FPS/sound-buffer settings): run 47219032035, all 6 jobs. `8f35bc1` (0.2.2-preview, bisr_build.json fix): run 47210194443, all 6 jobs. `6acb0e7` (ROM passed to the game at run time, 0.2.1-preview): run 47206287834, all 6 jobs (macOS after a re-run of a cancelled job). `0c06512` (alternate-dump module check, ARM7 BIOS step, smoke test step 6): run 47203538884, all 6 jobs. `cb4b2aa` (BISR.exe, Windows package, text speed, layouts): run 47190295916, all jobs incl. *Windows package*. `beb64c8` (touch/mic/controller, portable runtime): run 47177229061; `86fb1a9` (PM channel, ROM tool, docs): run 47178218364; `1defd12` (default save file): run 47179380124; `fc38469` (soft reset): run 47179764556. All passed all jobs: guard, Linux GCC+SDL3, macOS Clang+SDL3, Windows MinGW+SDL3, Windows MSVC. Later commits: see the Actions tab; not claimed here until checked. |
| RELEASED | **None yet.** 0.3.2-preview has release notes in `docs/releases/v0.3.2-preview.md` (maintainer: `release_tag` = `v0.3.2-preview`). 0.3.1-preview has release notes in `docs/releases/v0.3.1-preview.md` and is published the same way as 0.3.0 below (maintainer: `release_tag` = `v0.3.1-preview`). 0.3.0-preview is prepared as a GitHub pre-release but not published: the development session's GitHub access refuses release creation (`Creating, editing, or deleting releases is not permitted for this session type.`, HTTP 403). The maintainer publishes it: Actions → *build* → *Run workflow* on `develop` with `release_tag` = `v0.3.0-preview`. That run builds and tests everything and, only if all jobs pass, creates the pre-release with `docs/releases/v0.3.0-preview.md` (SHA-256, commit and run filled in) and attaches the tested zip. 0.2.6- to 0.2.9-preview exist only as CI artifacts. No GitHub release: the distribution status of `port/config/eur` has had no legal review (see Outstanding). |

## Windows app status (BISR.exe)

| Step | Status |
|---|---|
| Launcher implemented | Yes: `src/launcher/` (`core.cpp` logic, `win32_main.cpp` window) |
| Launcher built | Cross-compiled with MinGW (warnings as errors) in the dev container; CI job *Windows package* builds it on Windows - see CI row below |
| Launcher window seen | Yes, on the CI Windows runner (run 47190295916): window, ROM panel (synthetic non-game file shown as UNKNOWN ROM with SHA-1/SHA-256), build stages, Build/Play disabled for an unsupported file |
| ROM detection tested | Unit tests with synthetic ROM files (supported / identified-unsupported / invalid / unknown, SHA-1, SHA-256). **Not with a real ROM** |
| Toolchain download | Pinned URLs + SHA-256 verified by downloading in the dev container; CI downloads and verifies again |
| Compiler download (0.2.6) | CI *Windows package* (run 47298977795 and later): `BISR.exe --fetch-toolchain` downloads w64devkit 2.11.0 from its GitHub release, checks SHA-256, unpacks it; the downloaded GCC compiles a test unit through `gen_ninja.py` + Ninja in a folder with a space. The interactive dialog (Yes/No, progress) is **not** exercised in CI |
| Bundled toolchain works (≤ 0.2.5) | CI run 47189483398 (`620febc`), job *Windows package*: all 5314 bundled files hash-checked by `BISR.exe --selftest-full`; dsd 0.12.1, Ninja 1.13.2, GCC 16.2.0, Python 3.12.10 start; bundled GCC + SDL3 compile, link and start the full runtime against ROM-free stubs; `setup_game.py` rejects a non-game ROM (exit 3) |
| ROM extraction tested | Yes, by the owner on Windows (alternate EU dump, see below) |
| Native code generation tested | Yes, by the owner on Windows: recomp + 135 compile units, no errors |
| Native compilation tested | Yes, by the owner on Windows (bundled GCC); ROM-free part also in CI |
| Game boot tested | **Yes, by the owner with 0.2.2 on Windows (2026-12-03)**: boots, runs ~18700 frames (5+ minutes), 3D drawn, save file loaded, XInput controller detected. Reported: Up does not work, mouse touch does not work, sound is buggy. Up: cause found and fixed in 0.2.3 (not yet re-tested). Touch: fixed cause of "Up held while touching" in 0.2.3, plus touch logging; not yet re-tested. Sound: crackle mitigation in 0.2.3; missing LFO/vibrato/portamento (upstream gap) still open |
| Gameplay tested | Partly, by the owner (field movement except Up; see Game boot row) |
| EU compatibility tested | **No** (profile from upstream, upstream reports boot to field) |
| Alternate EU dumps (different SHA-1, same CLJP rev 0 header and size) | Implemented: shown as ALTERNATE DUMP; build compares all 144 code-module hashes via `dsd init` against `port/config/eur` (exit 5 on mismatch); encrypted secure area needs the player's ARM7 BIOS (exit 4). Logic unit-tested with synthetic data and a stand-in for dsd; **not yet run with a real dump**: that `dsd init` 0.12.1 reproduces the config's hashes for the reference dump is an assumption until the owner's build shows it |
| Owner's ROM (SHA-1 `043B00A6...`, CLJP rev 0, 134217728 bytes) | Run by the owner on Windows with BISR 0.2.0 (2026-12-03): secure area decrypted, padding 0xFF; **dsd extract OK, all 144 code modules match the supported version, dis + recomp + compile (135 units) + link OK** (64 s). The game then exited at once with code 2: it could not find the ROM at run time (`orig/baserom.nds`). Fixed in 0.2.1 (`--rom`), but 0.2.1 wrote `bisr_build.json` without the ROM SHA-1, so the launcher refused the build ("belongs to a different ROM"); fixed in 0.2.2. **Game start not yet run** |
| USA compatibility tested | **No**: recognised only, no recompiler profile |
| Artifact | `BISR-Windows-x64.zip` (99.7 MiB, 5794 files) in artifact `BISR-Windows-x64` of each *Windows package* CI run; first: run 47189483398, https://github.com/KarimTV15/Story-Inside/actions/runs/47189483398 (that run failed overall only on the macOS job) |

## What works, and how it is verified

| Item | Verified how |
|---|---|
| Upstream game build (Windows, own ROM): boot, title, file select, opening scene, field, sound | Upstream's own play testing. **Not reproduced by BISR**: no ROM in the dev environment. |
| Runtime compiles and links on Windows (MinGW + SDL3, MSVC for tests), Linux, macOS | CI, with ROM-free stubs |
| Scheduler on Windows fibers and POSIX ucontext | Upstream scheduler tests, CI on all 3 OSes |
| Touch screen: calibration + auto-sampling | Unit tests modelled on the NitroSDK protocol; **untested in game** |
| Microphone protocol | Unit tests; **untested in game** |
| Power management (PM) channel | Unit tests; **untested in game** |
| Save file: write, verify, flush, reload in a new process | Unit test through the ARM7 card protocol; **in-game save/load untested** |
| Save backups by the launcher | Unit test (duplicates skipped, newest 10 kept) |
| Soft reset restarts the program with the same arguments | Unit test; **untested in game** |
| Controller mapping | Unit tests; **untested with a real controller** |
| Fast forward, volume | Compiles and links (CI); **untested in game** |
| Faster text (Original/1.5x/2x/Instant) | Hook on `clMesWin::advanceText` (EUR 0x0200ef50, size 0x4d8 identical in `port/config/eur` and mlbis-decomp; struct offsets from the matched decompilation). Flag logic unit-tested; **untested in game** |
| Screen layouts (vertical, side by side, single screen, swap, integer scaling) | Geometry and touch mapping unit-tested; **untested in game** |
| 0.2.4: Immersive 16:9 / Main + overlay, backdrop, overlay auto/F9, main screen following POWCNT1 | Unit tests (`port_input_map`) and integration test of the real SDL frontend with the offscreen driver (`port_frontend_sdl`, pixel checks + screenshots of a synthetic test pattern); **untested in game** |
| 0.2.4: Controller stylus (R3 mode, touch/drag, rapid tap, circle) | Unit tests and `port_frontend_sdl` with an SDL virtual gamepad (incl. Up while touching); **untested in game and with a physical controller** |
| 0.2.4: FPS display (game Hz, draw fps, frame time, underruns, display Hz) | Built and drawn in the integration test; values **not checked in game** |
| 0.2.5: crash-safe saves (temp file, flush, rename; recovery of a complete `.tmp`), UTF-8 paths on Windows | Unit test `port_save` (incl. a non-ASCII file name, on Linux, macOS, Windows MinGW in CI); **untested in game** |
| 0.2.5: input released on focus loss and controller unplug | `port_frontend_sdl`; **untested in game** |
| 0.2.5: sound modulation (vibrato/tremolo), portamento, pitch sweep, interpolation option, clip counter, VSync off below 59.5 Hz | Unit test `port_sound` with a synthetic sound bank (the effect checks fail on the 0.2.4 code); effect scaling from community format docs, **not compared with hardware; untested in game** |
| 0.2.5: all tests under AddressSanitizer + UndefinedBehaviorSanitizer | Linux, locally (dev container), 10/10 |
| 0.2.5: reproducible package | Two local packagings and two clean MinGW builds of BISR.exe byte-identical. 0.2.6: CI builds BISR.exe with the pinned w64devkit 2.11.0 |
| 0.2.6: sound effect corrections (pan LFO scale, sweep sets portamento, time-0 portamento in ticks, LFO/sweep restart on ties, volume clamp), master volume (command 23) | `port_sound`, 6 new checks that fail on the 0.2.5 code, ASan/UBSan locally; compared with SSEQPlayer's behaviour; **untested in game** |
| 0.2.6: echo | Not implemented: the game never starts the capture units (evidence in `docs/AUDIO.md`) |
| 0.2.6: fade-in after sound gaps, F8 sound line, audio error display | Built and linked in CI; `port_frontend_sdl` runs with the dummy audio driver; **untested in game and with a real sound device** |
| 0.2.6: settings page *Sound* | Settings schema unit-tested; window captured on CI (screenshots) |
| 0.2.7: sound driver memory safety (sample reads past main memory, undefined shifts, overflow, unbounded skip, stale notes after track reuse) | `port_sound_fuzz` (random synthetic banks/sequences/commands, 200 iterations in CI under ASan/UBSan; locally 4 × 1500 iterations ≈ 2.2 h of simulated sound, no finding) and `port_sound`; **untested in game** |
| 0.2.7: volume 1 audible, pitch bend rounding, DS 7-bit volume steps | `port_sound` (3 checks fail on the 0.2.6 code); compared with SSEQPlayer and DeSmuME; **untested in game** |
| 0.2.7: whole program without the game (start-up, sound to the device, display, controllers, F8–F11, window sizes, fullscreen, touch, shutdown) | `port_whole_app`, `port_whole_app_immersive` on Windows, Linux, macOS in CI, and under ASan/UBSan/LSan locally. Uses a synthetic stand-in for the game: **says nothing about the game** |
| 0.2.7: saves written 10 frames after the game's last save write; recovery prefers a complete temp file; 200 kills during saving without a torn save | `port_save` (kill test POSIX only); **untested in game** |
| 0.2.7: frontend closes devices on exit, no false startup underrun, controller opened once, fifth controller adopted | `port_whole_app`; **untested in game and with physical controllers** |
| 0.2.4: mini-game auto-complete/skip, true widescreen 3D, simulation above 59.83 Hz | **Not implemented**, reasons in `docs/PC_EXPERIENCE.md` |

## Gameplay milestone

The owner built and ran the game with 0.2.2 (about 18,700 frames: boot, field,
3D, save loaded). Nothing from 0.2.3 to 0.2.7 has been run with the game yet.
The next step needs the ROM owner: build 0.2.7 (the first build downloads the compiler), play, and report how far it gets
(`logs\game.log`, F8 display for sound underruns and clipping).

## Supported ROM

Europe `CLJP` revision 0, 134217728 bytes, SHA-1
`5F35BFBF79A0947740795DD770D99E8EEA3AC85E`. Identify locally with
`bisr-rominfo <rom>` or `Get-FileHash -Algorithm SHA1 <rom>`.

Other dumps of the same release (same header and size, different SHA-1) are
accepted only after every code module matched during the build; see
`docs/ROM_AND_WINDOWS_BUILD.md`, "Other dumps of the same cartridge".

## Outstanding

- dsd 0.12.1 is the newest release and its binary contains every key that
  `port/config/eur` uses (incl. `enable_dsprot`); that it reads the config
  exactly as upstream's dsd did is only confirmed once a build with the ROM
  succeeds.
- Installer (`BISR-Setup-x64.exe`): not made; the portable zip comes first.
- Dependency review (0.2.7): the bundled Python 3.12.10 is the last Windows binary of 3.12
  (3.12 now gets source-only security fixes). Python 3.14.10 (NuGet, contains OpenSSL
  3.5.9) was checked as a replacement: same package layout, PSF licence. **Not switched
  yet**: `recomp.py` can only be exercised end to end with the ROM, and 3.12.10 is the
  version the owner's real build used. Planned after the next successful real-ROM build;
  it then needs new hashes in `scripts/windows_tools.json`, the OpenSSL 3.5.9 licence file
  and updated notices. The bundled Python only runs BISR's own scripts on local files (no
  network use), which limits the exposure meanwhile.

- **Play test on Windows with the real ROM** (owner): run BISR.exe, build,
  play; send the build log / game.log: verify touch, mic,
  controller; find what breaks in battles, saving and progression.
- Diagnostics (0.3.2): structured logs, save operation and battle IDs, crash reports, hang
  snapshots, EXPORT DIAGNOSTIC REPORT (docs/DIAGNOSTICS.md). Unit-tested with synthetic data
  only; **not yet run with the real ROM**. Not hooked yet: battle scripts, animations,
  player/enemy init, scene load timing. Next step: the owner's Detailed report from a save and
  from the first Bowser battle.
- Battles: not verified upstream or here. 0.3.1: crash at the first Bowser encounter
  (`TilesToLinear4bpp` with a 0x1ff0-tile entry) analysed in docs/BATTLE_CRASH_ANALYSIS.md;
  two confirmed hardware differences on that path fixed (IE-masked VBlank lost; line-timed
  DMA), an impossible entry is now skipped and logged. Root cause **not proven**; needs the
  owner's 0.3.1 log from that battle.
- **Saving (owner, 0.3.2/0.3.3, real ROM): the game froze before its save screen.** Root cause
  found in the 0.3.3 log and fixed in 0.3.4. The field's exit fade waits for the VCount
  interrupt (`waitFrameSync`). BISR's frame clock never delivered it while all threads waited
  on line 192 (0 instead of 263 lines to the next VBlank). See docs/SAVE_ROOT_CAUSE.md, 0.3.4
  section. **Unit-tested and ROM-free whole-runtime-tested only; untested in game.** Needs the
  owner's test: album → save screen → save → restart → load, plus the diagnostic report.
- Saving (0.3.1): probable root cause found and fixed (instant card replies left the game's
  save status at BUSY for good; docs/SAVE_ROOT_CAUSE.md). **Needs the owner's test**: save at
  a Save Album, restart, load; send game.log (save summary at its end).
- P3, not started in 0.3.1 (by request): text blips, Dad Toad crash SFX, music overlap at
  Peach's Castle, loading times.
- Real-ROM evidence (0.3.0 build, third log, EU, 24000 frames, normal exit): 0 calls without
  target, no recompiler TODOs, no crash; the game again read its save (34 reads) and sent
  **no write command**. The ARM7 save code is covered by `port_save`; reads and writes use the
  same ARM9 card task thread, and reads work. Build format 12 adds `save_trace.c`, a trace of
  the game's own save functions plus a save summary with a verdict at exit, to show whether
  the game tried to save at all (untested in game; needs the owner's next log).
- Real-ROM evidence (0.3.0, second log): the owner's EU `game.log` from a game built before
  0.3.0 (its messages lack 0.3.0's "(in function)" detail), 31252 frames: the game read the
  save 34 times and sent no write command, then stopped with "Aufruf ueber Nullzeiger" (call
  through a null pointer) in `func_ov006_02123704`, right after skipped calls to 0x020d1498 /
  0x020d1488 (inside `func_ov004_020d1468`, the same merged-function pattern as 0x020d13c8).
  4221 calls without a target, 960 skipped computed jumps, and 78 skipped `bmi #0x954`
  (raw-offset branch out of the function: translated since build format 11, unit-tested).
  The 0.3.0 fixes have still not been run in game.
- Real-ROM evidence (0.3.0): the owner's USA `game.log` (0.2.9, 18769 frames, window closed
  normally): the save file was loaded (8192 bytes), the game identified its EEPROM and read it
  17 times, and sent **no write command** in that session. The same log showed 1392 indirect
  calls without a target (C++ `update()` methods inside functions dsd had merged) and 1908
  skipped computed jumps; both fixed in 0.3.0 (untested in game). Whether they caused the
  save problem is not known.
- In-game save/load: the owner reports (real ROM, 0.2.8) that saving does not work.
  0.2.9 checked the card protocol against the game's save code (CC0 decomp) and the
  NitroSDK: no wrong command found, so the root cause is **not confirmed**. 0.2.9 makes
  the replies faithful (unsupported commands, address wrap, status register), reads every
  written file back, retries failed writes, shows save errors in the game window and in
  BISR.exe (exit code 5), and logs `[save]` lines to `logs/game.log` so the next real test
  shows which of the four cases happens (game does not write, BISR does not persist, BISR
  does not restore, game rejects the data).
- Sprites (owner: "glitching"): 0.2.9 found the 2D screens one frame behind the 3D image
  (drawn before the game's VBlank handler) and several 2D features not drawn at all
  (affine/bitmap sprites, windows, mosaic, affine BGs); fixed with synthetic tests,
  **untested in game**. Display mode 6 is still not drawn.
- Sound: effects implemented in 0.2.5, corrected in 0.2.6 and 0.2.7 (synthetic tests only);
  echo is not used by the game; 0.2.9 uses the DS mixer level (was halved) and hardware
  pan (not compared with a real DS); attack-curve detail and random
  generator differ from SSEQPlayer (documented in `docs/AUDIO.md`); whether crackling
  remains needs a play test.
- **GitHub release not published**: the GPL-3.0 compiler is no longer in the zip
  (0.2.6: BISR.exe downloads it), which removes the GPLv3 §6 source-hosting
  blocker. Still open: the distribution status of the `port/config/eur` metadata
  has had no legal review. See `docs/LEGAL.md`.
- Repository settings (description, topics, private vulnerability reporting)
  could not be changed from the dev container (proxy: HTTP 403, tried again for
  0.2.6); owner to set them. Suggested description: "Independent Windows-focused
  static recompilation project for Mario & Luigi: Bowser's Inside Story. No game
  ROMs or copyrighted game assets included." Topics: static-recompilation,
  nintendo-ds, recompilation, pc-port, sdl3, windows, open-source.
- Issue/PR templates take effect on GitHub once they reach the default branch (`main`).
- Linux/macOS game build: the runtime builds there, but `setup_game.py` and
  the `.bat` scripts are Windows-only.
- Untranslated instructions: upstream reports ~0.4 % of functions not fully
  recompiled; the list can only be produced with the ROM.
