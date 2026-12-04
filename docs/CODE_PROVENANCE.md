# Code provenance

Where every part of this repository comes from, as far as it could be established on
2026-12-04 (audit for 0.2.5). "Unresolved" means the origin or legal status could not be
established from the available evidence; it is listed, not hidden.

## Summary

| Path | Category | Origin | License |
|---|---|---|---|
| `include/bisr/`, `src/`, `tests/`, `tools/bisr-rominfo/`, `scripts/`, `CMakeLists.txt`, `cmake/`, `.github/` | 1. Original BISR code | written for BISR | GPL-3.0-only |
| `port/` (overall) | 2. Upstream open source + BISR changes | snapshot of [DenisTRW/bis-recomp](https://github.com/DenisTRW/bis-recomp) @ `ac5c1da`, imported unmodified in `6b02157`; later changes marked `BISR:` and listed in `CHANGELOG.md` | GPL-3.0-only (upstream `port/LICENSE`) |
| `port/recomp/runtime/{input_map,bisr_io,text_speed,restart,arm7_spi}.c/.h`, `port/recomp/rom_check.py`, `port/recomp/test/*` | 1. Original BISR code inside `port/` | written for BISR | GPL-3.0-only |
| `port/config/eur/` | 4. Game-specific material (metadata) | upstream; produced with dsd from analysis of the game's code | see "Game-specific metadata" |
| `port/config/usa/` | 4. Game-specific material (metadata), generated | 0.2.8: written by `scripts/make_region_config.py` from `port/config/eur` and the configuration of [istornz/bowsers-inside-story-decomp](https://github.com/istornz/bowsers-inside-story-decomp) @ `c161ec5` (CC0-1.0) | see "Game-specific metadata" |
| `scripts/make_region_config.py`, `port/recomp/test/test_region_config.py` | 1. Original | written for BISR | GPL-3.0-only |
| `port/recomp/hle.txt`, addresses and structure offsets in the runtime | 4. Game-specific knowledge | upstream analysis; BISR: mlbis-decomp (CC0-1.0) | facts/addresses, no copied code |
| `assets/branding/*`, `src/launcher/bisr.ico`, `src/launcher/brand_geometry.h` | 1. Original | 0.2.8: drawn by `scripts/branding/make_branding.py` from BISR's own monoline alphabet (no font, no game artwork), PNGs rendered from the SVGs by Chromium; see `assets/branding/README-BRANDING.md` | GPL-3.0-only |
| `port/docs/launcher.png` | 2. Upstream | screenshot of upstream's launcher; shows the game title as plain text, no logo or artwork | GPL-3.0-only |
| Generated game code | 3. Generated | produced **on the player's PC** from their ROM by `setup_game.py`; never committed or packaged | — |

Nothing in the repository is a ROM, an extracted file, a game asset (graphics, sound,
text, models), a save file or a BIOS/firmware dump. `scripts/check-no-rom-data.sh` checks
this for every commit in CI, and `scripts/package_windows.py` refuses to package such files.

## Game-specific metadata (`port/config/eur`, `port/config/usa`, unresolved)

433 text files per release: function and data symbol names (many from the community decompilation),
addresses, sizes, relocations, section boundaries and one 64-bit hash per code module.
They contain no code bytes and no assets, but they describe the layout of the game's
binary and were derived by analysing it. The recompiler needs them to translate the
player's own copy.

This is the usual practice of decompilation and recompilation projects, and upstream
publishes the same files. Whether such metadata is protected by copyright in a given
jurisdiction has not been established here. **Unresolved; no legal review has been done.**
They are included in the Windows package because the build cannot work without them.

### How `port/config/usa` was made (0.2.8)

| Material | Origin | Kind |
|---|---|---|
| Symbols, sections, relocations of the 117 modules whose code is identical in both releases | `port/config/eur` unchanged (upstream) | derived metadata |
| Module hashes, and symbols/sections/relocations of the 26 changed modules (only where they differ) | USA decompilation configuration, CC0-1.0 (public-domain dedication; no conditions) | derived metadata, written by that project with dsd from the USA ROM |
| The merge rules | `scripts/make_region_config.py` (original) | code |

Nothing was taken from a ROM by BISR: no USA ROM was available. The USA SHA-1
(`099b07d5…`) is the one that project publishes in `bis_usa.sha1` and checks in its CI. No
code or asset of that project other than its configuration text was used, and no emulator
code was consulted. The CC0 dedication covers that project's own contribution; whether
metadata describing the game's binary is itself protected is the same open question as for
`port/config/eur`.

## Recompiler and runtime (`port/recomp`, upstream)

The recompiler (`recomp.py`, `gen_ninja.py`) translates ARM machine code to C; it contains
no game code. The runtime replaces DS hardware and the ARM7 side of the system software
(sound driver, card, touch screen, threads) with independent C implementations written by
upstream and BISR. Notes:

* Upstream's `sound.c` contains envelope tables commented "SDK-Tabellen" (attack table,
  decay/release formula). Upstream does not say where they come from. 0.2.6 compared them
  with the open-source **FeOS Sound System** (fincs, github.com/fincs/FSS), whose
  `Cnv_Attack`/`Cnv_Fall` functions are carried on in SSEQPlayer (in_xsf,
  `src/in_ncsf/SSEQPlayer/common.h`): the 19-entry attack table
  (0, 1, 5, 14, 26, 38, 51, 63, 73, 84, 92, 100, 109, 116, 123, 127, 132, 137, 143), the
  255−x rule below 109, and the fall formula (127 → 0xFFFF, 126 → 0x3C00, below 50 → 2x+1,
  else 0x1E00/(126−x)) are **identical**. Verified: the same values have been published in
  an independent open-source sound player for years. Not resolved: where FSS or upstream
  originally took them from (most likely measured or derived from the sound driver's
  behaviour; neither project says). They are a handful of numbers needed to reproduce the
  hardware's behaviour; BISR keeps upstream's implementation unchanged.
* BISR's sound effects (LFO, portamento, sweep; fixed in 0.2.6) were implemented from the
  public meaning of the SSEQ commands and checked against SSEQPlayer's behaviour (BSD
  licence; no code copied), not from SDK source.
* `port/recomp/test/romfree/harness_main.c` (0.2.7) is BISR's own synthetic stand-in for
  the game, used only by tests; it contains no game code or data.
* `hle.txt` and the addresses in the runtime are facts about the game's code (function
  addresses and which of them the runtime replaces); they contain no game code.
* `port/docs/launcher.png` is upstream's screenshot of its own launcher; it shows only
  the game's title as text, no artwork.

## Reference material consulted (not included)

See `references/REFERENCES.md`. The clones are git-ignored and never pushed.

| Source | License | How it was used |
|---|---|---|
| mlbis-decomp | CC0-1.0 | symbol names, addresses and structure offsets (touch buffers, `clMesWin`) |
| NitroSDK (submodule of mlbis-decomp) | proprietary/unclear | **read** to learn ARM7↔ARM9 message formats and the X/Y button word (`pad_xyButton.c`) needed for interoperability. No code copied. Because its status is unclear, it must never be incorporated |
| GBATEK (Martin Korth) | documentation | hardware facts (header, firmware, touch) |
| SSEQPlayer (in_xsf, Naram Qashat; partly from fincs' FeOS Sound System) | BSD-3-Clause (in_xsf); FSS without licence text in these files | 0.2.6: behaviour of SSEQ effects and envelope tables compared. 0.2.7: volume (dB) conversion, pitch bend and the 7-bit volume table compared. That table (`getvoltbl`, 724 entries) may itself come from the SDK, so it was compared offline only and **not** copied; BISR computes the steps from a formula (719 of 724 equal). No code copied |
| DeSmuME (`desmume/src/SPU.cpp`) | GPL-2.0-or-later | 0.2.7: read for hardware behaviour (PSG duty, noise generator, volume divider, pan, mixing). No code copied |

BISR cannot claim clean-room development: the people who wrote BISR's code also read
the NitroSDK source mentioned above. What was taken from it is limited to interface facts
(message layouts, bit positions), which is documented in the code comments.
