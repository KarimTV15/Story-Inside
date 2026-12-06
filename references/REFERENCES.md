# Reference repositories

Reference projects are cloned into `references/<name>/` for study. Those clones
are **git-ignored** (`references/*/`) and never pushed to Story-Inside. Never
change their remotes and never push to them.

Inspected on 2026-12-03 (melonDS and desmume added 2026-12-06).

| Name | URL | Commit | License | Target | Used in BISR? |
|------|-----|--------|---------|--------|---------------|
| bis-recomp | https://github.com/DenisTRW/bis-recomp | `ac5c1da6fec3ebfc24e769d1950a5f1139cbee54` | GPL-3.0 (v3 only: no "or later" grant) | EUR `CLJP` rev 0 | **Yes**: snapshot imported into `port/` (see below) |
| mlbis-decomp | https://github.com/weaversworkshop/mlbis-decomp | `2125f575ff998d89a072ed3dd7d9ee95a5f80ce5` | CC0-1.0 | ARM9 main addresses match EUR `CLJP` (checked: `TP_Init` 0x0203f25c, `TPi_TpCallback` 0x0203efdc, `MIC_Init` 0x0203fac4, `startTouchSampling` 0x0201e380) | Symbol names/addresses consulted only |
| bowsers-inside-story-decomp | https://github.com/istornz/bowsers-inside-story-decomp | `c161ec5009545a66ef797679ed21867a750f82b6` | CC0-1.0 | USA `CLJE` (SHA-1 `099b07d55c43601c4866d475032ab9431356cc5d`, its `bis_usa.sha1`) | **0.2.8**: its `config/usa/arm9` (text: symbols, relocations, section lists, module hashes) is the input of `scripts/make_region_config.py`, which writes `port/config/usa/arm9` (see `docs/CODE_PROVENANCE.md`) |
| melonDS | https://github.com/melonDS-emu/melonDS | `8818c4fe2c48790c94bf84d49e91bbd82efe5ebc` | GPL-3.0-or-later | DS emulator (hardware reference) | **0.3.1**: read only, for hardware behaviour (DMA start timing, LDM/STM, save chip). No code copied; see `docs/EMULATOR_COMPARISON.md` |
| desmume | https://github.com/TASEmulators/desmume | `b549f71b83287f265b6d74b9e77ef5d98a617190` | GPL-2.0-or-later | DS emulator (hardware reference) | **0.3.1**: read only (`desmume/src/mc.cpp` backup device). No code copied |

## bis-recomp import

`port/` is `git archive` of bis-recomp at the commit above, committed unmodified
in Story-Inside commit `6b02157` (except: `docs/logo.png` omitted because it
reproduces Nintendo trademark artwork). All later changes under `port/` are
BISR modifications and are listed in `CHANGELOG.md` and the git history.

Upstream dependencies (not committed; see `port/THIRD_PARTY_NOTICES.md`):
dsd (MIT), Ninja (Apache-2.0), w64devkit/GCC (Unlicense + GPL-3.0 w/ runtime
exception), SDL 3 (zlib), Python (PSF).

## mlbis-decomp dependencies (not used by BISR)

Git submodules `lib/NitroSDK` (ntrtwl/NitroSDK @ `9eec6c9`), `lib/NitroSystem`
(@ `21c8fd0`), `lib/mw-libraries` (@ `f0f7b14`); proprietary Metrowerks
`mwccarm` + `license.dat`; objdiff; dsd built from a pinned commit.

NitroSDK was read **only** to learn the ARM7<->ARM9 PXI message formats
(touch panel, microphone) needed for interoperability. No NitroSDK code is
copied into BISR; its licensing status is unclear, so it must never be
incorporated.

## bowsers-inside-story-decomp dependencies (not used by BISR)

dsd, objdiff, Metrowerks `mwccarm` via wibo, Docker.

## Read online, not cloned

| Source | URL | Read | Used for |
|---|---|---|---|
| SSEQPlayer (in_xsf) `src/in_ncsf/SSEQPlayer/` | https://github.com/CyberBotX/in_xsf | 0.2.6 and 2026-12-04, default branch | SSEQ effects, envelope and volume arithmetic compared (BSD-3-Clause; nothing copied; the 724-entry volume table compared offline only) |
| DeSmuME `SPU.cpp` | https://github.com/TASEmulators/desmume/blob/master/desmume/src/SPU.cpp | 2026-12-04, `master` | 0.2.7: DS sound hardware behaviour (PSG duty, noise, volume divider, pan, mixing). GPL-2.0-or-later; nothing copied |

## Adding a reference

```bash
git clone <url> references/<name>
```

```bash
git -C references/<name> rev-parse HEAD
```
