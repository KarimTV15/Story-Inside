# Story-Inside (BISR)

**BISR — Mario & Luigi: Bowser's Inside Story Recompiled.** A project to build a
native PC version of the Nintendo DS game by static recompilation.

> **Status: early foundation.** Nothing is playable. The only working code today
> is a Nintendo DS cartridge-header parser with unit tests. See
> [PROJECT_STATE.md](PROJECT_STATE.md) and [ROADMAP.md](ROADMAP.md).

## Legal

This repository contains **no** ROMs, game assets, Nintendo code, BIOS or
firmware, and never will. To use BISR you need your own legally dumped copy of
the game. ROM-derived generated code is kept local and is never committed.
Not affiliated with or endorsed by Nintendo.

## Building

Requirements: CMake ≥ 3.20 and a C++20 compiler (MSVC 2022, GCC 11+, Clang 14+).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build --config Release --parallel 2
```

```bash
ctest --test-dir build -C Release --output-on-failure
```

Unit tests use synthetic fixtures only and need no ROM.

## Tools

`bisr-rominfo <your-rom.nds>` prints the cartridge header (game code, revision,
ARM9/ARM7 layout, overlay table, CRC status). It only reads the 0x200-byte
header and writes nothing.

## Layout

| Path | Contents |
|------|----------|
| `include/bisr/`, `src/` | Library source |
| `tools/` | Command-line tools |
| `tests/` | Unit tests (synthetic data only) |
| `scripts/` | Helper scripts (incl. prohibited-data guard) |
| `references/` | Git-ignored clones of reference projects; see `REFERENCES.md` |
| `.github/workflows/` | CI (Windows, Linux, macOS) |
