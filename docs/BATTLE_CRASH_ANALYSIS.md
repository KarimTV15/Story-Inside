# Battle crash (Bowser encounter): analysis (BISR 0.3.1)

_2026-12-06. Sources: the owner's EU game log (crash at the first Bowser encounter, real ROM);
mlbis-decomp (CC0) `arm9/src/main/clYanaTransMan.cpp`, `tile_convert.c`, `clDfxSys.cpp`,
`vramBank.c`, `arm9/src/ov008/clBtlSys.cpp`, `arm9/include/main/clYanaTransMan.h`,
`arm9/include/ov008/clBtlSys.h`; melonDS `src/NDS.cpp`, `src/GPU.cpp`; BISR
`port/recomp/runtime/boot_test.c`._

## What the log shows

The game stopped in `func_0201d1b8` = `TilesToLinear4bpp(src, dst, lineBytes, lineCount)`
(`tile_convert.c`) with lineBytes 0x7fc0, i.e. a transfer of **0x1ff0 tiles per row**. It was
called by `doTilesToLinear4bpp` (0x0201fc40), which runs one entry of a transfer queue
(`clYanaTransMan`, ring buffer flushed at VBlank).

## The code path (decompilation)

- The battle system `clBtlSys` (overlay 008) owns three queues: `texTrans` (128 entries,
  texture mode), `vblankTrans` (32), `proTrans` (8) (`clBtlSys.h` lines 14-17, constructor
  `clBtlSys.cpp` lines 38-54).
- Textures are posted by `dfxLoadTexture` (`clDfxSys.cpp` lines 31-63):
  `postTilesToLinear4bpp(tiles, vram, w, h, hdr->wBlocks, w)` with `w = 1 << texInfo.sizeS`,
  `h = 1 << texInfo.sizeT`, so the width is always a power of two from 1 to 128 tiles, and
  `vram` is an LCDC VRAM address (`getTexVramAddr`, `vramBank.c`).
- `clYanaTransMan::submit` (0x0201fb68) takes a slot with `beginEntry` (advances `tail` and sets
  `locked`), copies the five words of the entry and clears `locked` (`clYanaTransMan.cpp`
  lines 237-260). There is **no check for a full ring**.
- `flush` (0x0201f708) skips the queue while `locked` is set (`flushBlocked`), otherwise runs
  every entry from `head` to `tail` with the texture banks switched to LCDC (lines 64-93).
- `clBtlSys::onVBlank` (VBlank task) flushes `texTrans` and `vblankTrans`. If a VBlank came
  while an entry was being written (`flushBlocked`), the main loop `clBtlSys::run` (lines
  124-258) does it by hand early in VBlank: it **masks VBlank in IE**
  (`OS_DisableIrqMask(OS_IE_V_BLANK)`), flushes, and unmasks it.
- `clBtlSys::run` runs queued jobs (texture loads among them) **until the VBlank task has run**
  (`vblankDone`): the amount of work per frame depends on how fast the CPU is.

## Findings

### Confirmed

1. **0x1ff0 is not a width the texture loader can produce** (not a power of two, more than
   128). The entry that crashed was not written by `dfxLoadTexture`: it is stale or
   overwritten memory, or an entry read from the wrong place.
2. **BISR lost interrupts that the game had masked in IE** (`raise_irq` set IF but never
   delivered the interrupt once IE enabled it again). On hardware the IRQ line is
   IME && (IE & IF), so a VBlank that arrives while masked fires as soon as it is unmasked
   (melonDS `NDS::UpdateIRQ`, `src/NDS.cpp` lines 1400-1414; GBATEK). The battle loop masks
   VBlank exactly around its manual flush, so in BISR the VBlank task of such a frame never
   ran: `vblankDone` stayed 0, `onVBlank` did not flush `vblankTrans`, and the loop kept
   running jobs and posting entries for another frame. **Fixed in 0.3.1** (latched until
   enabled or acknowledged; counted at exit as `[irq] n interrupt(s) delivered after the game
   re-enabled them in IE`).
3. **BISR's frame holds much more CPU work than the hardware's.** A BISR frame is 2^22 memory
   accesses (`BUDGET()`, `line_event` in `boot_test.c`); the ARM9 runs at about 67 MHz, i.e.
   about 1.1 million cycles per frame, so a frame on hardware holds well under 2^22 memory
   accesses. A loop that "works until VBlank" posts correspondingly more per frame in BISR.
   This is a property of BISR's time base, confirmed from the code; how many entries the
   battle actually posts per frame is not known without the ROM.
4. **HBlank/start-of-display DMA never ran in BISR** and their channels stayed enabled for
   ever (98 such channel starts in the owner's log). **Fixed in 0.3.1.** Whether the battle
   uses them is not known.

### Hypotheses (not proven; the log has no queue state)

5. **Ring overflow.** With more work per frame (3) and lost VBlank flushes (2), more than 128
   texture entries can be posted between two flushes; `beginEntry` does not check for a full
   ring, so `tail` overtakes `head` and entries are lost or run twice. *Against it:* `submit`
   copies all five words while `locked` blocks both flush paths, so every slot always holds a
   complete entry whose function pointer matches its contents. Overflow alone gives wrong or
   missing textures, not a 4bpp entry with width 0x1ff0.
6. **A queue or entry array that no longer exists.** `dfxLoadTexture` posts through
   `vramMan->transMan`, a pointer. If it still points at a queue of the previous mode
   (field -> battle switch, exactly where the Bowser encounter starts) whose memory was freed
   and reused, the flush reads other data as entries. That fits a non-power-of-two width.
   Whether BISR's timing differences (2, 3) make the switch happen in an order the hardware
   never produces is unknown.

### Unverified

7. An instruction-level recompiler bug in the battle code. The four bugs the differential
   fuzzer found (MRS/MSR flags, rotated-immediate carry, LDM base writeback) are fixed;
   10,000 further random instructions showed no difference. Whether one of them was hit on
   this path cannot be said without the ROM's assembly.
8. Memory corruption by an unrelated component (sound driver, DMA). No evidence; the sound
   driver was fuzzed under sanitizers in 0.2.7.

## Changes in 0.3.1

| Change | Kind | Test |
|--------|------|------|
| IE-masked interrupts are latched and delivered once enabled (`raise_irq`, `deliver_pending`) | hardware accuracy (root-cause candidate) | full suite incl. the whole-application test; game: needs the ROM |
| HBlank and start-of-display DMA run per line (`dma_line`) | hardware accuracy | `port_whole_app` (new DMA checks) |
| Recompiler: MRS/MSR flags, immediate carry, LDM base writeback | CPU accuracy | `port_recomp_semantics` (fixed cases + fuzz mode) |
| Guard around `doTilesToLinear4bpp`/`8bpp` (`game_guards.c`): an impossible entry (width or rows outside 1..128 tiles, source not in main RAM, destination not in LCDC VRAM) is logged with all fields and **skipped** instead of crashing | containment (not a root-cause fix) | `port_game_guards` |

The guard means that if the cause is not removed by the first two changes, the battle goes
on with one texture missing or stale, and the log shows a line
`[battle] TilesToLinear4bpp: invalid transfer entry ... skipped (...)` with the entry's
address, function pointer, source, destination, width, rows and strides. That line tells
which of the hypotheses applies (e.g. an entry address outside the battle system's arrays, or
fields that look like other data, point to 6).

## What still needs the ROM

1. Play into the first Bowser encounter (the battle that crashed) with the 0.3.1 build.
2. Expected: no crash. Send the log either way. Look for `[battle] ... skipped` lines (if
   present: the cause is still there, the guard contained it; the fields identify it) and the
   `[irq] ... re-enabled them in IE` count at exit (non-zero confirms the lost-VBlank path ran).
3. Check that the battle's textures look right; a skipped entry would show as one wrong or
   missing texture.
