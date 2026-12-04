## What and why

<!-- What does this change, and why? Link related issues. -->

## How it was tested

<!-- Say exactly what was run. "Tested in game" only if it was run with the real game;
     otherwise "unit-tested" or "untested in game". -->

- [ ] `cmake --build build && ctest --test-dir build` passes
- [ ] Tested in game (describe where), or explained why not

## Checklist

- [ ] No ROMs, extracted game files, BIOS/firmware, saves, generated game code or credentials (`scripts/check-no-rom-data.sh` passes)
- [ ] Changes in `port/` are marked `BISR:` and listed in `CHANGELOG.md`
- [ ] New runtime source files are added to `cmake/port.cmake`, `run_pc.bat`, `run_boot.bat`, `setup_game.py` and `scripts/smoke_test_package.py`
- [ ] Code from elsewhere is GPL-3.0 compatible and its origin is stated
