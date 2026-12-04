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

## What the Windows package contains (BISR 0.2.6)

`BISR-Windows-x64.zip` contains BISR and these programs, unchanged. Versions, official
download locations and SHA-256 hashes are pinned in `scripts/windows_tools.json`; the hash of
every bundled file is in the package's `tools/manifest.txt`. License texts are in the package's
`licenses/` folder (copied from `port/licenses/`).

| Program | Version | Used for | License | License text in the package | Official source |
|---|---|---|---|---|---|
| SDL 3 (MinGW development build) | 3.4.20 | window, audio, input; SDL3.dll is copied next to the built game | zlib | `SDL3-LICENSE.txt` | https://github.com/libsdl-org/SDL/releases/tag/release-3.4.20 |
| dsd (ds-decomp) | 0.12.1 | extracting and analysing the user's own ROM | MIT | `dsd-LICENSE.txt` | https://github.com/AetiasHax/ds-decomp/releases/tag/v0.12.1 |
| Ninja | 1.13.2 | build | Apache-2.0 | `ninja-COPYING.txt` | https://github.com/ninja-build/ninja/releases/tag/v1.13.2 |
| Python (official Windows build, NuGet package) | 3.12.10 | recompiler and build script | PSF-2.0, plus the licences of the libraries it contains (bzip2, libffi, Tcl/Tk notice; SQLite is public domain) | `python-LICENSE.txt` (identical to `tools/LICENSE.txt` in the package `python.3.12.10.nupkg`, checked 0.2.6) | https://www.python.org/downloads/release/python-31210/ |
| OpenSSL (inside Python: `libcrypto-3.dll`, `libssl-3.dll`) | 3.0.16 | used by Python's `hashlib`/`ssl` | Apache-2.0 | `openssl-3.0.16-LICENSE.txt` (added 0.2.6; Python's licence text does not contain it) | https://github.com/openssl/openssl/releases/tag/openssl-3.0.16 |
| Microsoft Visual C++ runtime (inside Python: `vcruntime140*.dll`) | as shipped with Python 3.12.10 | Python | Microsoft redistributable files, distributed as part of Python's official Windows build | — | part of the Python package above |
| Mingw-w64 runtime and GCC's libstdc++/libgcc | as in MSYS2's MinGW GCC used by CI | statically linked into `BISR.exe` | Mingw-w64 runtime licences; GPL-3.0 with GCC Runtime Library Exception | `mingw-w64-runtime-COPYING.txt` | https://www.mingw-w64.org/ , https://gcc.gnu.org/ |

### The compiler is not in the package (since 0.2.6)

w64devkit 2.11.0 (GCC 16.2.0, binutils, Mingw-w64, GNU make and others; the kit itself is
Unlicense, the programs are GPL-3.0 and other licences) is **not** redistributed by BISR.
On the first build, BISR.exe asks the user and then downloads this exact file from its
author's official release, checks its SHA-256 and extracts it into BISR's data folder:

* https://github.com/skeeto/w64devkit/releases/download/v2.11.0/w64devkit-x64-2.11.0.7z.exe
  (SHA-256 `54c2bb9962e8a30c8270e34c5efc3d5fee579f53087fa7d435b95fbba2af7b2b`)
* Source and build recipe: https://github.com/skeeto/w64devkit/tree/v2.11.0

Programs that the player builds with it on their own PC link the GCC runtime libraries; the
GCC Runtime Library Exception allows that. The built game is never distributed by BISR.
Why this change was made: `docs/LEGAL.md`.

## Specifications consulted (no code copied)

- GBATEK by Martin Korth (cartridge header, touch/firmware layout).
- mlbis-decomp (CC0-1.0): symbol names, addresses, structure offsets.
- NitroSDK sources in mlbis-decomp's submodule: read for interface facts only (PXI
  message formats, X/Y button word); see `references/REFERENCES.md` and
  `docs/CODE_PROVENANCE.md`.
- Public SSEQ format documentation: meaning of the modulation/portamento/sweep commands
  (0.2.5 sound effects).
- SSEQPlayer by Naram Qashat (part of in_xsf, BSD-3-Clause; derived from fincs' FeOS Sound
  System): read in 0.2.6 to check the behaviour of the sound effects. No code copied.

## Trademarks

Mario & Luigi, Bowser's Inside Story and Nintendo DS are trademarks of
Nintendo. BISR is an independent, unofficial software project. It is not
affiliated with, endorsed by, sponsored by or associated with Nintendo or
AlphaDream. All third-party trademarks and copyrighted works remain the
property of their respective owners.

The repository contains no ROM data, no game assets and no code taken from the
game; it does contain game-specific metadata (`port/config/eur`: symbol names,
addresses, relocations). See `docs/CODE_PROVENANCE.md` and `docs/LEGAL.md`.
