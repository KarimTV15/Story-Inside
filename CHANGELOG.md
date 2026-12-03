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
