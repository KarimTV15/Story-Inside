# Save system: root cause analysis (BISR 0.3.1, updated 0.3.3 and 0.3.4)

## 0.3.4: root cause found - the game froze waiting for the VCount interrupt

_2026-12-07. Sources: the owner's 0.3.3 logs (EU, real ROM, 143 s session, DETAILED, snapshot
with Ctrl+F10 about 14 s after jumping into a Save Album), mlbis-decomp (CC0)
`arm9/src/main/frameSync.c`, `itcm/mainLoop.cpp`, `main/clVCountTask.cpp`,
`ov003/clFieldBase.cpp` (symbol names and behaviour only, no code copied), BISR's relocation
lists, BISR `port/recomp/runtime/boot_test.c`._

**What the 0.3.3 log shows:**

- **Mode 9 is not the field's save screen.** The only `SAVE_SCREEN_OPEN` (mode 9) came from the title screen (ov125, caller 0x0207d22c) 3.9 s into the session: that is the file select. The game then went to the field (mode 0). After that there were no game mode changes and no `FIELD_EXIT`.
- The code trail shows the album's event at frame 17663 (about 126 s):
  - the field script dispatcher `func_ov006_021142bc` ran the command `func_ov006_0211d164`;
  - that command called `func_ov004_020cefb4`. Its relocations show what it does: it starts the fade on both screens (`clFieldBase::startFade` 0x0206ad4c, twice), disables the field's VCount and frame tasks (`clVCountTask::disable`, `clTask::disable`) and sets the field system's state to `func_ov004_020ce714` (pointer table `data_ov004_0210edc4`);
  - the field system (`clFieldBaseSystem::run` 0x0206b3bc) then ran `func_ov004_020ce714`.
- **No code after that ran for the first time**, through to the snapshot 850 frames later.
- `func_ov004_020ce714` calls `clFieldBase::updateFade` (twice), then `waitFrameSync` (0x0201e9c8), then `sndEmitStop`/`sndEmitStopAll`, then `func_ov004_020cf998`. That is the field exit that calls `clGameMain::change` for the save screen.
- No sound sequence was stopped or started after 125.3 s, so `sndEmitStopAll` was never reached. `FIELD_EXIT` never came either. VBlanks continued until the window was closed (18,716 frames).
- So the game stopped inside `waitFrameSync`.

**What `waitFrameSync` waits for (decomp, behaviour):**

- It calls `OS_WaitIrq(TRUE, OS_IE_V_COUNT)`: it clears the V_COUNT check flag and sleeps until the VCount interrupt handler sets it again.
- The handler (`vcountIntr`) runs the VCount tasks due at the current line. It reprograms the match line (DISPSTAT bits 7-15) to the next task's line, and sets the check flag only after it has gone through the whole list once per frame.
- Normal field frames do not use `waitFrameSync`. Only boot, the soft reset fade, the field's exit fade (this case) and a few other transitions (ov004 0x020cf610, ov005 0x02111830) use it.

**The BISR bug:**

- BISR counts scan lines from the game's memory accesses. When every thread waits (the idle thread's `OS_Halt`, or `OS_SelectThread` with nothing ready), no accesses happen. `halt_to_vcount` then decides whether to jump ahead to the VCount line (if it comes before the next VBlank) or to the next VBlank.
- The distance to the next VBlank was `(192 - line + 263) % 263`. Right after a VBlank the line is exactly 192, so the distance came out as **0**, not 263.
- So no VCount line ever counted as "before the next VBlank". The runtime jumped to the next VBlank, landed on line 192 again, and the same thing repeated.
- While the game only waited, the VCount interrupt never came again (unless its line was 192 itself).
- Boot survived because its match line is 192 (`initVCountTaskMgmt` sets `GX_LCD_SIZE_Y`). In the field, the match line is a VCount task's line.
- The main thread slept in `waitFrameSync` for good. The screen stayed as it was after the album's hit reaction ("the album reacts, no save prompt").
- The save chip and file were never reached. This is why every earlier fix to the card, EEPROM and file path (0.2.9-0.3.1) changed nothing visible.

**Fix (0.3.4):**

- `runtime/scanline.h` (new) holds the decision as a pure function, `scan_vcount_before_vblank`. Standing on a line, the next pass of that same line is a whole frame (263 lines) away.
- `boot_test.c` `halt_to_vcount` uses it.
- Only the case "standing on line 192" changes: 262 of 69,169 (line, match line) combinations, checked exhaustively in `port_scanline`.
- Side effect in normal play: in frames where the game had finished its work before the VBlank line advanced, the VCount tasks were skipped for that frame; they now run, as on hardware.
- New `VCOUNT_IRQ_STARVED` warning (`hardware.log`): the VCount interrupt is enabled for a line inside the frame but has not come for 120 frames.
- `save_trace.c`: mode 9 is now labelled "file screen". The verdict "save screen never opened" now counts only save screens opened from the field (the previous mode was 0 or 1).

**Tests (synthetic, no ROM):**

- `port_scanline`:
  - the decision for all 263 × 263 line pairs;
  - a model of the game's VCount task list and `waitFrameSync` (written for the test from the decomp's documented behaviour) with an idle-only clock. With the old decision, 0 of 60 frame syncs complete for task lines 0, 0/96/160/200 and 230. With the new one, 60 of 60 complete, each within one VBlank, and every task runs every frame.
- `port_whole_app` (the whole runtime, ROM-free program):
  - the VCount interrupt is set to line 100, then the program waits like the game's idle thread (CP15 wait for interrupt) from line 192;
  - the wait must end on line 100 with IF bit 2 set, and the next one at the VBlank;
  - with the old formula restored, this check fails ("line 192 (IF 001)").
- `port_save_trace`: the title's file screen does not count as a save screen opened from the field.

**Not shown yet (needs the ROM):**

- whether the save screen now opens;
- whether the game then calls `writeSavePrimary`;
- whether the EEPROM writes reach `bis.sav` and survive a restart.

That part of the chain (card commands, page writes, atomic file write, read-back verify) was unit-tested in 0.2.9-0.3.2 but has never been reached in game. If something fails there, the 0.3.2 save trace names the step.

## 0.3.3 update: the save chain stops before any save code

_2026-12-07. Sources: the owner's 0.3.2 logs (EU, real ROM, 163 s session, window closed),
the owner's description of what happens on screen, mlbis-decomp (CC0)
`arm9/src/main/clGameMain.cpp`, `backup.c`, `savedata.c`, `ov000/saveIO.c`, and BISR's
relocation lists `port/config/eur/arm9/**/relocs.txt`._

**What the log proves:**

- `backupInit` ran: the 64-kbit EEPROM was identified (type 0x0d01, 8192 bytes, page 32, caps 0x637f).
- `backupRead` was called twice, which is 34 card READ requests. The ARM9 card library reads 256 bytes per request: the whole 8 KiB plus the 1-byte identify read.
- **`writeSavePrimary`, `writeSaveBackup`, `commitSave` and `backupWrite` were called 0 times.** Every write the game makes goes through `backupWrite` (`backup.c`; `backup.write` is only called there). So no write request could reach the ARM7, the EEPROM emulation or the file.
- `getBackupStatus` never returned BUSY (no `backup status` line).

**What the owner saw:**

- Mario & Luigi, overworld.
- Jumping into a Save Album makes the album react, but **no save prompt or save screen appears**.
- Item and coin blocks work.

**Where the game's save flow goes:**

- The save screen is its own game mode.
- `clGameMain::change(9 or 10)` (0x020057ac) requests it.
- `clGameMain::run` then unloads the field overlays, loads overlays 0, 127 and 129, and constructs the screen (mode 9: 0x02070ff0; mode 10: 0x0206e3f0).
- Only overlay 129 calls `writeSavePrimary`/`writeSaveBackup` for the album save (0x0206fa6c, 0x020732c8, 0x020737a8).
- In the field overlays, only `func_ov004_020cf8d0` and `func_ov004_020cf998` call `change()`.

**Conclusion:**

- The failure is between the album's hit reaction in the field and the request for the save-screen mode.
- **The EEPROM/card emulation, the timing of the card reply and the file writer are not involved**: they were never reached. This is why the 0.3.1 reply-timing fix changed nothing visible.
- The field code that runs the album's event is not decompiled, and BISR has no ROM in its development environment. So the exact failing step cannot be named from this log.

**Checked and ruled out without the ROM:**

- Differential CPU fuzzing of the recompiler against Unicorn's ARM926 model: 18,000 further random instructions (data processing, multiply, load/store, LDM/STM, SWP, MRS/MSR; seeds 11-13), with 0 differences.
- 4,000 instructions of CLZ and load/store with a shifted register offset: the only differences were unaligned word accesses. There BISR follows the ARMv5 rule (rotate on LDR, aligned STR) and Unicorn does not, so these are not BISR bugs.
- The text-speed option only changes the reveal timing of text that is already in a window. It never opens, closes or answers a prompt (`text_speed.c`).

**0.3.3 trace build:**

- It records the remaining unknown step: every game mode change (`GAME_MODE_CHANGE`), both field exits (`FIELD_EXIT`) and both save-screen constructors (`SAVE_SCREEN_OPEN`).
- It also writes a *code trail*: the newest 250 functions the game ran for the first time, with time, frame and caller. It goes to the end of `game.log` and into `diagnostic_snapshot.log` (Ctrl+F10).
- Hitting the album runs code that never ran before, so the trail shows which part of the album's event ran and where it stopped.
- Run time cost: one hash lookup per function call.



_2026-12-06. Sources: mlbis-decomp (CC0) `arm9/src/main/backup.c`, `savedata.c`,
`ov000/saveIO.c`; its NitroSDK submodule (read only) `libraries/card/src/card_common.c`,
`card_request.c`, `card_backup.c`, `ARM7/card_request.c`, `include/nitro/card/backup.h`;
BISR `port/config/eur/arm9/overlays/ov129/relocs.txt`; melonDS `src/NDSCart/CartRetail.cpp`;
DeSmuME `desmume/src/mc.cpp`; the owner's game logs (0.2.9 and 0.3.0 builds, real ROM)._

## Summary

| | Finding |
|---|---|
| **Confirmed (code reading + unit test of the mechanism)** | BISR's ARM7 replaced the card request **instantly**. NitroSDK's card thread sends a request and only *then* goes to sleep; with an instant reply it never slept, and the whole asynchronous request **including the game's completion callback** ran before `CARDi_SetTask` returned to the game. The game's `backupWrite`/`backupRead` set `backup.status = BACKUP_BUSY` *after* starting the request, so they overwrote the `IDLE` the callback had just set. **The game's save status stayed `BUSY` for good after the first save-memory access.** The save menu polls that status after writing. Fixed in 0.3.1 (card replies now take time). |
| **Strongly supported** | This is why saving "does not work": after `writeSavePrimary`, the save menu (overlay 129) waits for the status to leave `BUSY`, which never happened, so it never went on to `writeSaveBackup` and never finished. |
| **Hypothesis (needs the ROM)** | The 0.3.0 logs show 34 reads and **no write command at all**. Either the owner did not reach a save point in those sessions, or a menu that checks `getBackupStatus` *before* saving (overlay 126 calls it at 0x02083bdc and 0x02083c48) refused because the status was stuck at `BUSY`. The code of overlays 126/129 is not decompiled, so which one applies cannot be decided without the ROM. Both are explained by the same bug. |
| **Ruled out** | ARM7 command handling (write/program/verify/status/erase) matches the decompiled NitroSDK ARM7 library and is covered by `port_save`; file writing is covered by `port_save` and `port_save_trace`; the launcher always passes `--save`. |

## The chain, step by step (answers to the 15 questions)

1. **Does the game call its save functions?** Yes, when the player saves: overlay 129 calls
   `writeSavePrimary` (0x02017b60) from 0x0206fa6c, polls `getBackupStatus` (0x02017b50) from
   0x0206faa0, calls `writeSaveBackup` (0x02017ba4) from 0x0206fac8, polls again from 0x0206fae4
   (`ov129/relocs.txt` lines 278-281; the same pattern again at 0x020732c8-0x02073328 and
   0x020737a8-0x02073818). `commitSave` (0x02017bec) chooses primary or backup.
   *Confirmed from relocations; whether it happened in the owner's sessions: no (no
   `backupWrite` in the logs). The 0.3.0 trace build logs every call (`save_trace.c`).*
2. **Arguments.** `backupWrite(slot*0x7ec + offset, &saveData.saves[...], 0x5f4, TRUE)`; with
   checksum: the last u16 is `MATH_CalcChecksum16` over len-2 bytes (`backup.c`
   `backupWrite`, `calcChecksum`).
3. **Hardware commands before the write.** On hardware the ARM7 library sends WREN (0x06),
   then WRITE (0x02) with address and up to one page, polls RDSR (0x05) until WIP clears,
   then the ARM9 sends VERIFY_BACKUP and the ARM7 reads back (READ 0x03). melonDS
   `CartRetail::SRAMWrite_EEPROM` (lines 272-334) and DeSmuME `BackupDevice::data_command`
   (lines 727-, WREN 891-893, RDSR 813-816) model this; a write without WEL is ignored there.
   **BISR does not run this layer**: it answers at the CARD-PXI request level, after the
   ARM7 library would have done WREN/WRITE/RDSR. So WREN/busy cannot be the problem in BISR.
4. **Missing IPC/PXI messages.** None for saving: INIT (+ buffer pointer), IDENTIFY,
   READ_BACKUP, WRITE_BACKUP, PROGRAM_BACKUP, VERIFY_BACKUP, READ/WRITE_STATUS, ERASE_* are
   all handled (`arm7_hle.c` `card_command`).
5. **Expected responses.** One PXI word per request on tag 11 (FS) with the error bit set
   and data = ACK (NitroSDK `card_request.c` `CARDi_OnFifoRecv` asserts `data ==
   CARD_REQ_ACK`), with `cmd->result` written to the shared command buffer first. BISR does
   exactly that.
6. **ARM7 handling.** Decompiled `ARM7/card_request.c` `CARDi_TaskThread`: result = SUCCESS;
   command not in `spec.caps` -> UNSUPPORTED; otherwise read/write/program/verify/erase/status;
   always reply ACK. BISR: same, except a write/verify not in caps is still carried out
   (logged), deliberately, so a misidentified chip cannot lose a save.
7. **Parsing.** Request = command number in the PXI data; src/dst/len/caps in the command
   buffer at the pointer sent with INIT (offsets in `arm7_hle.c`). Verified by the owner's logs
   (34 correct reads) and `port_save`.
8. **Busy state.** On hardware WIP in the status register; NitroSDK waits for it inside the
   ARM7. BISR completes writes at once and never reports WIP; READ_STATUS returns the stored
   status. Not a problem: the ARM9 never sees WIP at the request level.
9. **Completion timing.** **This is where BISR was wrong** (see Root cause below).
10. **Write enable.** Handled inside the ARM7 on hardware; not visible at the request level.
11. **Verify.** `CARD_WriteAndVerifyEepromAsync` -> `CARD_REQ_WRITE_BACKUP` with mode
    SEND_VERIFY -> `CARD_REQ_VERIFY_BACKUP` after each piece (`card_backup.c` lines 56-62).
    BISR compares and returns FAILURE on a difference (logged); never failed in tests.
12. **Rejections.** `lockBackup` fails only without a free lock ID (`OS_GetLockID`); the
    trace build logs that ("REFUSED"). The card library has no other refusal on this path.
13. **Callbacks/interrupts.** Reply -> IPC receive interrupt -> `CARDi_OnFifoRecv` clears
    `CARD_STAT_REQ` and wakes the card thread -> `CARDi_EndTask` -> the game's `writeDone`
    / `readDone` (`backup.c`), which set `backup.status` to IDLE or ERROR.
14. **Differences from melonDS/DeSmuME.** Both emulate the save chip on the SPI bus and run
    the real ARM7 program; the ARM7 takes real time for every request, so the card thread
    is always asleep before the reply arrives. BISR had no such time. See
    `EMULATOR_COMPARISON.md`.
15. **Does the game-side code run?** Yes: it is recompiled unchanged; `save_trace.c`
    (0.3.0 trace build) only wraps it to log calls.

## Root cause

`backup.c` (game, CC0 decompilation, matches the binary 100 %):

```c
BOOL backupWrite(u32 dst, void *src, u32 len, BOOL addChecksum) {
    if (!lockBackup()) return FALSE;
    ...
    backup.write(dst, src, len, &writeDone, NULL);   /* CARD_WriteAndVerifyEepromAsync */
    backup.status = BACKUP_BUSY;                     /* <- after starting the request */
    return TRUE;
}
void writeDone(void *p) { ...; backup.status = (result == SUCCESS) ? BACKUP_IDLE : BACKUP_ERROR; }
```

NitroSDK (ARM9), as compiled into the game:
- `CARDi_SetTask` (`card_common.c` lines 15-26) wakes the card thread with
  `OS_WakeupThreadDirect`. The card thread has priority 4
  (`CARD_THREAD_PRIORITY_DEFAULT`, `include/nitro/card/common.h` line 52); the main thread
  starts at 16 (`OS_THREAD_LAUNCHER_PRIORITY`, `os/common/thread.h` line 25; a lower number
  runs first). So, unless the calling thread has a priority below 4 (the game's other thread
  priorities are not in the decompilation), the card thread runs **at once**, before
  `backupWrite` continues. BISR keeps the SDK's own choice of thread (`threads_hle.c` only
  replaces how threads are switched, not which one runs).
- `CARDi_Request` (`card_request.c` lines 36-70) sends the request (`CARDi_SendPxi`) and
  *afterwards* disables interrupts and sleeps until `CARD_STAT_REQ` is cleared by the reply
  interrupt.

On hardware the ARM7 needs at least hundreds of microseconds (SPI transfers, the EEPROM
write cycle), so the card thread is asleep long before the reply. The game thread runs,
sets `BUSY`, and later `writeDone` sets `IDLE`.

In BISR the ARM7 replacement answered inside the `wr32` to the send FIFO. BISR delivers
interrupts at the next memory read of game code (`POLL_IRQ` in `boot_test.c`), and the
card thread reads memory before it reaches `OS_DisableInterrupts`. So the reply interrupt
ran before the thread slept, the thread never slept, and the whole request (every
256-byte piece, the verify, and `writeDone`) finished inside `CARDi_SetTask`. Then
`backupWrite` set `BUSY` and nothing ever reset it.

The same applies to reads: after the game's start-up reads the status was already stuck at
`BUSY`. Reads still worked, because the start-up code waits with `backupWait()` /
`CARD_WaitBackupAsync` (which looks at the card library, not at `backup.status`) and only
checks `status != BACKUP_ERROR`.

## Fix (0.3.1)

`arm7_hle.c` `card_finish`: the reply is held (`cmd->result` is written at once, as on
hardware) and released by the host after `BIS_CARD_REPLY_DELAY` memory accesses
(default 4096, about 1/1000 of a frame in BISR's time base), or at once when every thread
waits (`platform_idle`, Halt), or at the next VBlank at the latest. That is enough for the
card thread to reach `OS_SleepThread` and for the game thread to set `BUSY` before the reply.
Because waiting threads release it at once, loading is not slowed down by a frame per
request. `BIS_CARD_REPLY_DELAY=0` restores the old behaviour for comparison.

Tests: `port_save_trace` checks that the reply is held, that `cmd->result` is already set,
that release delivers it, and replays the game's order of operations with the real ARM7
code: old behaviour -> status stuck at BUSY, new behaviour -> IDLE. That replay is a
**model** of the game's order (taken from the decompilation), not the game itself.

## What still needs the ROM

1. Save at a Save Album with the 0.3.1 build; the log must show `[save] game: SAVE
   writeSavePrimary`, card PROGRAM/WRITE + VERIFY commands, `backup status BUSY` then `IDLE`,
   `writeSaveBackup`, and `[save] FILE_WRITTEN`; the summary verdict must read "the game saved
   and the file holds its newest save data".
2. The in-game "save complete" message must appear (before 0.3.1 the menu is expected to
   hang after the first write).
3. Quit, restart, load the file: the progress must be there.
4. Whether overlay 126 refused to open the save prompt while the status was stuck (the
   0.3.0 logs with no write at all) can only be seen in such a session.
