# Third-party notices

## Licensing of this repository

Story-Inside (BISR) as a whole is licensed under the **GNU General Public
License, version 3 only (GPL-3.0-only)**; see `LICENSE`.

| Part | Origin | License |
|------|--------|---------|
| `port/` | Derived from [DenisTRW/bis-recomp](https://github.com/DenisTRW/bis-recomp) @ `ac5c1da`, plus BISR modifications | GPL-3.0-only (upstream grants v3 without "or any later version") |
| `include/bisr/`, `src/`, `tests/`, `tools/bisr-rominfo/`, `scripts/`, CMake files, CI | Original BISR code | GPL-3.0-only (chosen to match the combined work) |

Upstream copyright: bis-recomp © DenisTRW and contributors. Its license file is
kept at `port/LICENSE` and its own notices at `port/THIRD_PARTY_NOTICES.md`.

## Build/runtime dependencies (not committed)

| Program | Used for | License |
|---|---|---|
| SDL 3 | window, audio, input, gamepad | zlib |
| dsd (ds-decomp) | extracting the user's own ROM | MIT |
| Ninja | build | Apache-2.0 |
| w64devkit / GCC | Windows compiler | Unlicense; GCC GPL-3.0 w/ runtime exception |
| Python 3 | recompiler | PSF |

## Specifications consulted (no code copied)

- GBATEK by Martin Korth (cartridge header, touch/firmware layout).
- NitroSDK sources in mlbis-decomp's submodule: read for PXI message formats
  only (see `references/REFERENCES.md`).

## Trademarks

Mario & Luigi, Bowser's Inside Story and Nintendo DS are trademarks of
Nintendo. This project is not affiliated with or endorsed by Nintendo and
contains no Nintendo code or game assets.
