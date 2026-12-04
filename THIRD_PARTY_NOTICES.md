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

`BISR-Windows-x64.zip` contains these programs unchanged (w64devkit without its
Vim, CMake, GDB, Fortran and 32-bit parts). Versions, download locations and
SHA-256 hashes are pinned in `scripts/windows_tools.json`; every file's hash is
listed in the package's `tools/manifest.txt`. License texts are in the
package's `licenses/` folder. The complete GCC/binutils sources are available
from the w64devkit release named in `scripts/windows_tools.json`.

| Program | Version | Used for | License | Source / download |
|---|---|---|---|---|
| SDL 3 | 3.4.20 | window, audio, input, gamepad (SDL3.dll is copied next to the built game) | zlib | https://github.com/libsdl-org/SDL/releases/tag/release-3.4.20 |
| dsd (ds-decomp) | 0.12.1 | extracting and analysing the user's own ROM | MIT | https://github.com/AetiasHax/ds-decomp/releases/tag/v0.12.1 |
| Ninja | 1.13.2 | build | Apache-2.0 | https://github.com/ninja-build/ninja/releases/tag/v1.13.2 |
| w64devkit | 2.11.0 | Windows compiler kit | Unlicense (kit); contains GCC 16.2.0, binutils, mingw-w64, GNU make etc. under their own licenses (GPL-3.0 with GCC Runtime Library Exception for GCC's runtime, mingw-w64 runtime licenses) | https://github.com/skeeto/w64devkit/releases/tag/v2.11.0 (build recipe naming every upstream source archive); GNU sources: https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/ and https://ftp.gnu.org/gnu/binutils/ |
| Python | 3.12.10 (NuGet package) | recompiler, build script | PSF-2.0 | https://www.python.org/downloads/release/python-31210/ |

Programs built by the player with the bundled GCC link the GCC runtime libraries; the GCC
Runtime Library Exception allows that without applying the GPL to the result.

GPL source code: the zip contains GPL-3.0 binaries (GCC, binutils, GNU make). Their
corresponding source is listed in the package's `SOURCES.txt`. See `docs/LEGAL.md`, "Open
questions", for the remaining obligation to keep that source available.

## Specifications consulted (no code copied)

- GBATEK by Martin Korth (cartridge header, touch/firmware layout).
- mlbis-decomp (CC0-1.0): symbol names, addresses, structure offsets.
- NitroSDK sources in mlbis-decomp's submodule: read for interface facts only (PXI
  message formats, X/Y button word); see `references/REFERENCES.md` and
  `docs/CODE_PROVENANCE.md`.
- Public SSEQ format documentation: meaning of the modulation/portamento/sweep commands
  (0.2.5 sound effects).

## Trademarks

Mario & Luigi, Bowser's Inside Story and Nintendo DS are trademarks of
Nintendo. BISR is an independent, unofficial software project. It is not
affiliated with, endorsed by, sponsored by or associated with Nintendo or
AlphaDream. All third-party trademarks and copyrighted works remain the
property of their respective owners.

The repository contains no ROM data, no game assets and no code taken from the
game; it does contain game-specific metadata (`port/config/eur`: symbol names,
addresses, relocations). See `docs/CODE_PROVENANCE.md` and `docs/LEGAL.md`.
