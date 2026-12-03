# Changelog

## [Unreleased]

### Added (develop)
- `port/`: bis-recomp imported from DenisTRW/bis-recomp@ac5c1da (GPL-3.0).
- Touch screen: ARM7 auto-sampling with per-frame samples, firmware touch
  calibration, mouse and controller stylus.
- Microphone: ARM7 MIC protocol on PXI channel 9 (was unanswered).
- Controller support via SDL3 gamepads.
- POSIX fiber backend: the runtime builds and runs its tests on Linux/macOS.
- `BIS_INPUT` headless scripts accept `touch@X/Y` and `mic`.
- `bisr-rominfo` reports SHA-1, CRC32 and whether the dump is the supported
  Europe CLJP revision 0.
- CMake targets and CI for runtime unit tests and ROM-free link checks.
- Power management (PXI channel 8): PMIC register model; the mic scenes'
  `PM_SetAmp`/`PM_SetAmpGain` calls no longer wait forever.
- Save file by default: the windowed game saves to `port/saves/bis.sav` even
  when started without `--save` (BISLauncher and `run_pc.bat` did not pass it,
  so progress was lost on exit). `--no-save` disables it.
- Save round-trip test through the ARM7 card protocol.
- Soft reset (L+R+Start+Select): `OS_ResetSystem` waited forever for the
  ARM7 on PXI channel 12. The windowed game now saves, closes and restarts
  itself with the same arguments (`BIS_NO_RESTART=1` disables this).

### Changed
- Project license: GPL-3.0-only (required by the bis-recomp import).

### Added
- CMake build (C++20) with warning flags and optional warnings-as-errors.
- `bisr_rom` library: NDS cartridge-header parser and header CRC-16.
- `bisr-rominfo` CLI to inspect a user-supplied ROM header.
- Dependency-free unit tests with synthetic fixtures (11 tests).
- GitHub Actions CI for Windows, Linux and macOS, plus a prohibited-data guard.
- `.gitignore` covering ROMs, saves, firmware, generated code, credentials.
- Project docs: README, CLAUDE.md, PROJECT_STATE.md, ROADMAP.md,
  references/REFERENCES.md, THIRD_PARTY_NOTICES.md.
