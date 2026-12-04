# Legal information

This page explains what BISR contains, what it does not distribute, and which questions
are open. It is not legal advice, and a disclaimer does not remove anybody's obligations
under copyright law.

## Disclaimer

BISR is an independent, unofficial software project. It is not affiliated with, endorsed
by, sponsored by or associated with Nintendo or AlphaDream. All third-party trademarks and
copyrighted works remain the property of their respective owners.

"Nintendo DS", "Mario & Luigi" and "Bowser's Inside Story" are used only to say which game
and system BISR works with. BISR uses no Nintendo logos or artwork; its icon is generated
from abstract shapes (`scripts/make_icon.py`).

## What BISR contains

* BISR's own code and the code of bis-recomp (GPL-3.0-only), see
  [CODE_PROVENANCE.md](CODE_PROVENANCE.md).
* Game-specific metadata needed to translate the game (`port/config/eur`: names,
  addresses, relocations, module hashes; no code bytes, no assets). Its legal status is an
  open question, see below.
* In the Windows zip only: unchanged third-party build tools (dsd, Ninja, w64devkit/GCC,
  SDL 3, Python), see [../THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

## What BISR does not distribute

No ROM images, no extracted game files, no game graphics, sound, music, text or models,
no code translated from the game, no BIOS/firmware dumps, no save files. CI checks every
commit for such files (`scripts/check-no-rom-data.sh`), and the packaging script refuses
them. CI artifacts contain only the launcher, the recompiler, the build tools and
screenshots of synthetic test patterns.

## Your ROM

You need your own copy of the game. BISR reads the ROM file where it is (it never moves,
uploads or modifies it), checks its hash, and builds the PC version on your computer into
`%LOCALAPPDATA%\BISR` (or next to BISR.exe in portable mode). Everything made from the
ROM stays on your computer. Do not share the built game, the extracted files or your ROM:
they contain Nintendo's copyrighted work. Whether making a backup of a game you own is
allowed depends on the law where you live.

## Licenses

* BISR as a whole: GPL-3.0-only (`LICENSE`; upstream's license in `port/LICENSE`).
* Bundled tools: see [../THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md). GCC, binutils
  and other GNU tools in w64devkit are GPL-3.0 programs; their source code locations are
  listed in the package's `SOURCES.txt`.

## Open questions (no legal review has been done)

| Question | Current handling |
|---|---|
| Is the game-specific metadata in `port/config/eur` (derived by analysing the game) free to distribute? | Distributed, like upstream does; documented here |
| GPLv3 §6 for the GCC/binutils binaries in the zip: BISR points to the upstream source locations (`SOURCES.txt`) but does not host copies itself. §6(d) leaves BISR responsible for the source staying available | Before a public GitHub Release, the exact w64devkit 2.11.0 sources should be mirrored next to the release (or the toolchain should be downloaded by the user instead of bundled) |
| Provenance of the envelope tables in upstream `sound.c` | Documented in CODE_PROVENANCE.md |
| BISR's developers read NitroSDK source (unclear license) to learn message formats | Only interface facts used, no code copied; documented in CODE_PROVENANCE.md |
