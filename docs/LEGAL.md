# Legal information

This page explains what BISR contains, what it does not distribute, and which questions
are open. It is not legal advice, and a disclaimer does not remove anybody's obligations
under copyright law.

## Disclaimer

BISR is an independent, unofficial software project. It is not affiliated with, endorsed
by, sponsored by or associated with Nintendo or AlphaDream. All third-party trademarks and
copyrighted works remain the property of their respective owners.

"Nintendo DS", "Mario & Luigi" and "Bowser's Inside Story" are used only to say which game
and system BISR works with. BISR uses no Nintendo logos or artwork. Its logo, icon, avatar
and banner (`assets/branding/`, 0.2.8) are original: a letter B drawn from BISR's own
strokes, without any font, game graphic or imitation of the official game logo (see
[`assets/branding/README-BRANDING.md`](../assets/branding/README-BRANDING.md)).

## What BISR contains

* BISR's own code and the code of bis-recomp (GPL-3.0-only), see
  [CODE_PROVENANCE.md](CODE_PROVENANCE.md).
* Game-specific metadata needed to translate the game (`port/config/eur`, and since 0.2.8 `port/config/usa`: names,
  addresses, relocations, module hashes; no code bytes, no assets). Its legal status is an
  open question, see below.
* In the Windows zip only: unchanged third-party build tools (dsd, Ninja, SDL 3, Python with
  the libraries it contains), see [../THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).
  Since 0.2.6 the zip does **not** contain the C compiler (w64devkit); BISR.exe downloads it,
  see below.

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
* Bundled tools and their licence texts: [../THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).
  0.2.6 checked every bundled program's licence text against the pinned download and added
  the missing OpenSSL licence (OpenSSL is inside the bundled Python).

## The compiler: why it is downloaded instead of bundled (0.2.6)

Up to 0.2.5 the zip contained w64devkit: GCC, binutils, GNU make and other GPL-3.0 programs.
GPLv3 §6 lets you convey such object code only together with its corresponding source, or
with a written offer, or (§6(d)) with the source offered "from the same place" with clear
directions, and the distributor stays responsible for that source being available. BISR
pointed to upstream download locations but did not host the source itself; that was listed
as unresolved.

Two ways out were compared:

| | Option 1: bundle the compiler and its complete source | Option 2: BISR.exe downloads the compiler from its author's release |
|---|---|---|
| What BISR must do | host the corresponding source of every GPL program in w64devkit 2.11.0 (GCC, binutils, GDB, make, Mingw-w64 and others: the archives named by its build recipe, several hundred MB) next to every release, for as long as GPLv3 §6 requires; keep it in step with each compiler update | nothing for the compiler's source: BISR does not convey the compiler. It pins the URL and SHA-256 and refuses any other file |
| Who conveys the GPL binaries | BISR | w64devkit's author (from their GitHub release, with its source and build recipe) |
| User experience | works offline | needs an internet connection once (69 MB), and the user is asked first |
| Risk | a missing or mismatched source archive is a licence violation by BISR | the official file could disappear; BISR then cannot build until the pin is updated (the hash check stops any substituted file) |

BISR 0.2.6 uses **option 2**: it is the one BISR can actually keep correct with little
effort. What downloading does *not* change, and what still applies:

* The licences of w64devkit's programs still apply to the user who runs them; BISR does not
  modify them and shows where they come from and under which licences (download dialog,
  `SOURCES.txt`, THIRD_PARTY_NOTICES).
* BISR still conveys other programs (dsd, Ninja, SDL 3, Python with OpenSSL, libffi,
  bzip2, SQLite, the Microsoft C runtime, and the Mingw-w64/GCC runtime inside BISR.exe).
  Their licences are permissive or have runtime exceptions; their licence texts are in the
  package. None of them is GPL.
* The game the user builds links GCC's runtime libraries; the GCC Runtime Library Exception
  covers that. BISR never distributes a built game.
* The CI artifacts of versions up to 0.2.5 contained w64devkit without hosted source. They
  expire on GitHub; they were never published as a release.

## The GitHub pre-release (0.3.0-preview)

0.3.0-preview is the first version published as a GitHub release (marked *pre-release*). It
contains the same files as the CI packages before it. The owner decided to include the
game-specific configuration (`config/eur`, `config/usa`) **openly disclosed**, because:

* the build cannot work without it;
* the same files are already public in this repository and in upstream bis-recomp;
* they contain no Nintendo code bytes and no assets: names (written by the community
  decompilation projects, which publish them under CC0-1.0, and by upstream under
  GPL-3.0), addresses, sizes, relocations and module hashes.

This is **not** a statement that the files are legally cleared: whether metadata that
describes a game's binary is protected in a given country has not been reviewed by a lawyer
(see the table below). Rights holders with concerns can open an issue on the repository.
The release contains no ROM, no extracted file, no translated game code, no BIOS/firmware
and no save file; `scripts/package_windows.py` refuses such files, and CI checks every commit.

## Open questions (no legal review has been done)

| Question | Status (0.2.6, updated 0.3.0) |
|---|---|
| GPLv3 §6 for the bundled GCC/binutils | **Resolved by design**: no longer bundled (see above). Not reviewed by a lawyer |
| Licence texts for every bundled program | Checked against the pinned downloads; OpenSSL licence added. Verified by the project, not reviewed |
| Is the game-specific metadata in `port/config/eur` (derived by analysing the game) free to distribute? | **Unresolved.** Distributed, like upstream does, also in the 0.3.0-preview GitHub release (disclosed in its notes); needed for the build. See CODE_PROVENANCE.md |
| Same for `port/config/usa` (0.2.8; generated from `config/eur` and a CC0-1.0 USA decompilation configuration) | **Unresolved**, same question. Its sources and merge rules are recorded in CODE_PROVENANCE.md |
| Provenance of the envelope tables in upstream `sound.c` | Values verified identical to the open-source FeOS Sound System (fincs) / SSEQPlayer; where those took them from is undocumented. See CODE_PROVENANCE.md |
| Other upstream-derived material (`hle.txt`, structure offsets, `port/docs/launcher.png`) | Reviewed in CODE_PROVENANCE.md; facts/addresses and an upstream screenshot without game artwork |
| BISR's developers read NitroSDK source (unclear license) to learn message formats | Only interface facts used, no code copied; documented in CODE_PROVENANCE.md. Clean-room development cannot be claimed |
| Trademarks (game name in the title, README, window titles) | Used only to say which game BISR works with; no logos or artwork; disclaimer everywhere |
