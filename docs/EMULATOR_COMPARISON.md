# BISR vs. melonDS / DeSmuME / GBATEK: hardware behaviour comparison

_BISR 0.3.1 research, 2026-12-06._

## Sources and licensing

| Reference | Commit | License | How it was used |
|-----------|--------|---------|-----------------|
| melonDS, https://github.com/melonDS-emu/melonDS | `8818c4fe2c48790c94bf84d49e91bbd82efe5ebc` | GPL-3.0-or-later | Read only, to learn hardware behaviour. **No code copied.** |
| DeSmuME, https://github.com/TASEmulators/desmume | `b549f71b83287f265b6d74b9e77ef5d98a617190` | GPL-2.0-or-later | Read only. **No code copied.** |
| GBATEK (problemkaputt.de/gbatek.htm) | n/a | documentation | Hardware specification the fixes are written against |
| mlbis-decomp (CC0-1.0), incl. its NitroSDK submodule | see `references/REFERENCES.md` | CC0 (game decomp); NitroSDK status unclear | Game and SDK behaviour (which functions run, what they expect). NitroSDK is read only, never copied |

BISR is GPL-3.0-only (because of the bis-recomp import). melonDS (GPL-3.0-or-later) would be
compatible with it; DeSmuME (GPL-2.0-or-later) is too, through its "or later" clause. That
compatibility was **not relied on**: every change in BISR 0.3.1 is an independent
implementation of the documented behaviour (GBATEK), written in BISR's own structure. The
reference emulators were only used to confirm what the hardware does. This is not a legal
opinion: it says what was done, not that any use would be safe.

The references are cloned under `references/` (git-ignored, never pushed).

## How BISR differs in design

BISR is not an emulator. The ARM9 game code is statically recompiled to C (`port/recomp/recomp.py`);
the ARM7 program is **not run at all**. It is replaced by high-level code
(`port/recomp/runtime/arm7_hle.c`, `sound.c`, `arm7_spi.c`) that answers the ARM9's PXI
(IPC FIFO) messages the way NitroSDK's ARM7 libraries would. So subsystems behind the ARM7 (SPI bus,
save chip protocol, ARM7 timers/DMA, sound hardware registers) are compared at the
**message level**, not the register level. Time is counted in memory accesses (`BUDGET()` in
`boot_test.c`), not CPU cycles: one frame = 2^22 accesses, 263 lines.

## Subsystem table

Legend: **Fixed** = difference confirmed and changed in 0.3.1; **Same** = behaviour checked and
equivalent; **Differs (by design)** = known, deliberate; **Not compared** = no time spent / not
reachable in BISR's design.

| Subsystem | melonDS (file: function, lines) | DeSmuME (file: function, lines) | BISR before 0.3.1 | Status / relevance to this game |
|-----------|-------------------------------|------------------------------|-------------------|----------------------------------|
| ARM9 LDM with writeback, base in list | `src/ARMInterpreter_LoadStore.cpp`: `A_LDM`, 393-467: ARMv5 writes back if the base is the only register or not the last | `desmume/src/arm_instructions.cpp`: `OP_LDMIA_W` 4914-4965: writes back only if a register after the base is in the list | Never wrote back if the base was in the list | **Fixed** (`recomp.py` `multi`). Followed GBATEK/melonDS. Relevance: unknown how often the game uses it (no game asm available without the ROM) |
| ARM9 STM with writeback, base in list | `A_STM` 469-530: stores the old base | n/a | Stored the old base | **Same** (regression test added) |
| MRS CPSR | `src/ARMInterpreter.cpp`: `A_MRS` 180-: returns the whole CPSR incl. N/Z/C/V | n/a | Returned only the control bits, N/Z/C/V = 0 | **Fixed** (`recomp.py`). Found by the differential fuzzer |
| MSR CPSR_f | `A_MSR_IMM` 74-, `A_MSR_REG` 127-: field mask f writes N/Z/C/V | n/a | Ignored the flags (wrote only the runtime's control copy) | **Fixed** |
| Logical op with S and rotated immediate | ARM ARM: shifter carry = bit 31 of the immediate if rotate != 0 | n/a | C unchanged | **Fixed** (`recomp.py` `shifter`) |
| Unaligned LDR/STR/LDRH | ARMv5: LDR rotates, STR/STRH/LDRH force alignment | same | Same (`rd32` rotates, `wr32` aligns) | **Same** (fuzzed) |
| All other ALU/multiply/load/store forms | | | | **Same**: 10,000 random instructions compared against Unicorn's ARM926 model, 0 differences (`port/recomp/test/test_recomp_semantics.py --fuzz`) |
| DMA start mode 2 (HBlank) | `src/GPU.cpp`: `StartHBlank` 1161 `CheckDMAs(0, 0x02)` on lines 0-191 | `desmume/src/NDSSystem.cpp` 1437 `triggerDma(EDMAMode_HBlank)` after each visible line | Never ran; enable bit stayed set for ever | **Fixed** (`boot_test.c` `dma_line`). Relevance: the owner's log counted 98 such channel starts; any code that waits for the channel or its end interrupt waited for ever |
| DMA start mode 3 (start of display) | `GPU.cpp`: `StartScanline` 1254-1257: lines 2-193, stopped on line 194 | `NDSSystem.cpp` 1672 `triggerDma(EDMAMode_HStart)` | Never ran | **Fixed** (same function) |
| DMA start mode 4 (main memory display) | `GPU.cpp` 1120 `CheckDMAs(0, 0x04)`, 1294 stop | `MMU.cpp` `DmaController::doCopy` 2289 | Not run (BISR's renderer has no main-memory display mode) | **Differs**, now logged once per CNT value (`[dma] channel n start mode 4 is not emulated`) |
| DMA repeat / reload | `src/DMA.cpp`: `WriteCnt` 115-156 (latch on enable), `Start` 158- (dest reload when DCNT=3) | `MMU.cpp` `DmaController::write32` 2146-, `exec` 2211- | Latch on enable and dest reload were right; repeat kept only for VBlank | **Fixed**: repeat kept for VBlank, HBlank and start-of-display |
| GX FIFO DMA (mode 7) | `GPU3D.cpp`: blocks of 112 words when half empty | | Whole transfer at once | **Differs (by design)**: BISR's geometry engine accepts everything at once |
| IRQ line | `src/NDS.cpp`: `UpdateIRQ` 1400-1414: IRQ = IME && (IE & IF), re-evaluated on every IE/IF/IME write | (same idea) | An interrupt raised while masked in IE set IF but was **never delivered**, even after IE enabled it | **Fixed** (`boot_test.c` `raise_irq`/`deliver_pending`). Relevance: the battle loop masks VBlank in IE around its manual texture flush (see BATTLE_CRASH_ANALYSIS.md) |
| VCOUNT, DISPSTAT, VCount IRQ | `GPU.cpp` `StartScanline` | | From elapsed accesses; VCount IRQ on its line | **Same** in effect (time base differs by design) |
| Timers | `NDS.cpp` `TimerStart`/`RunTimer` | | Counted from accesses | **Not compared in detail** |
| IPC FIFO / PXI | `NDS.cpp` `ARM9IOWrite32` 3504 (0x04000184 IPCFIFOCNT), 3195 (0x04000188 send) | | The ARM7 side is high-level: messages are answered at once | **Differs (by design)**; card/save messages compared below |
| Card ROM reads | `NDSCart.cpp` | | High-level (`card.c`) with a delay for card DMA | **Same** in effect (reads work in all owner logs) |
| Save chip (SPI EEPROM) | `src/NDSCart/CartRetail.cpp`: `SPISelect` 155, `SPIRelease` 160-173 (file written when CS is released after a write with WEL set), `SRAMWrite_EEPROM` 272-334 (WREN 0x06 sets WEL, RDSR 0x05, WRITE 0x02 only with WEL, WEL cleared after the write) | `desmume/src/mc.cpp`: `BackupDevice::data_command` 727-; WREN 891-893, RDSR 813-816, write only if `_write_enable` 803; `flushBackup` 569- | Not emulated at this level: BISR answers NitroSDK's **CARD PXI requests** (`arm7_hle.c` `card_command`), i.e. after the ARM7 library would have done WREN/RDSR/WRITE/RDSR | **Differs (by design)**. Compared at the request level with the decompiled NitroSDK ARM7 `libraries/card/src/ARM7/card_request.c` `CARDi_TaskThread`: same results (SUCCESS/FAILURE/UNSUPPORTED), same per-command handling. One deliberate difference: a write/verify outside the memory's capability bits is still carried out (with a log line) instead of being rejected |
| Sound | `SPU.cpp` | `SPU.cpp` | High-level driver (`sound.c`) | **Not compared** in 0.3.1 (P3 by request) |
| 2D/3D rendering | `GPU2D_Soft.cpp`, `GPU3D_Soft.cpp` | | Whole frame at VBlank (`render2d.c`, `gpu3d.c`) | **Differs (by design)**: per-line register effects (HBlank scroll tables) are not shown per line, but the HBlank DMA itself now runs |
| VRAM banking | `GPU.cpp` `MapVRAM_*` | | `vram.c` | **Not compared in detail** |

## What was relevant for this game

1. **IRQ latching**: confirmed difference, on a path the battle system uses every frame.
2. **Line-timed DMA**: confirmed difference; the owner's log shows the game starting such
   channels (98 times).
3. **Recompiler instruction semantics** (MRS/MSR flags, immediate carry, LDM base writeback):
   confirmed differences from the hardware; how often the game hits them can only be counted
   with the ROM's assembly (`BIS_PROFILE`-style counting is not built in).
4. **Save chip protocol**: not relevant to BISR's design (it answers at the request level,
   which the decompiled ARM7 library defines). The save problem lies elsewhere: see
   `SAVE_ROOT_CAUSE.md`.
