# Contributing to BISR

Thank you for helping. Bug reports from real play sessions are the most useful thing right
now: most of BISR's features have only been tested with synthetic data.

## Never share game data

Do not commit, attach, paste or link: ROM files (`.nds`), extracted game files, graphics,
sound, text or code generated from the game, BIOS or firmware dumps, save files,
CodeWarrior or other proprietary SDK files, credentials. Screenshots of the game are fine in
an issue when they are needed to show a bug; do not add them to the repository.

CI rejects such files (`scripts/check-no-rom-data.sh`); run it before you commit.

## Reporting bugs

Use the bug report form. Include BISR's version (title bar or `VERSION.txt`), Windows
version, what you did, and `logs\build-*.log` or `logs\game.log` from `%LOCALAPPDATA%\BISR`.
Check the logs for personal information (user name in paths) before posting.

## Code changes

1. Work from `develop`; open the pull request against `develop`.
2. Build and test:
   ```bash
   cmake -S . -B build && cmake --build build --parallel 2 && ctest --test-dir build
   ```
3. Tests use synthetic data only. A test that needs the real ROM must not run in CI.
4. In `port/` (from bis-recomp), mark changes with a `BISR:` comment and list them in
   `CHANGELOG.md`.
5. A new runtime source file must be added to `cmake/port.cmake`,
   `port/recomp/runtime/run_pc.bat`, `port/recomp/runtime/run_boot.bat`,
   `port/recomp/setup_game.py` and `scripts/smoke_test_package.py`.
6. Bundled tools are pinned in `scripts/windows_tools.json` with their official URL and
   SHA-256. The compiler is not bundled (`"bundle": false`); BISR.exe downloads it, and its
   URL and SHA-256 in `include/bisr/launcher/core.h` (`kDevkit`) must match the manifest
   (a unit test checks this). Do not add GPL-licensed binaries to the package without
   also providing their source (see [docs/LEGAL.md](docs/LEGAL.md)).
7. Describe honestly how a change was tested: "tested in game" only if it was run with the
   real game, otherwise "unit-tested" or "untested in game".

## Code that is not yours

Only contribute code you wrote or that is under a GPL-3.0-compatible license, and say where
it comes from. Do not copy code from Nintendo SDKs, leaked material or decompiled game code
of unclear status. See [docs/CODE_PROVENANCE.md](docs/CODE_PROVENANCE.md).

By contributing you agree that your contribution is licensed under GPL-3.0-only.
