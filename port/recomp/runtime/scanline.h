/* BISR 0.3.4: scanline decisions of the frame clock, as pure functions (unit-tested in
 * port/recomp/test/test_scanline.c; used by boot_test.c).
 *
 * A DS frame has 263 lines; line 192 starts the VBlank. The runtime counts lines from the
 * memory accesses the game makes. When every thread waits (BIOS Halt, idle thread), no
 * time passes on its own, so the runtime jumps ahead to the next event: the VCount line the
 * game programmed in DISPSTAT (bits 7-15, interrupt enable bit 5), if it comes before the
 * next VBlank start, otherwise the VBlank itself (GBATEK "DS Video", DISPSTAT/VCOUNT).
 *
 * The bug this fixes: right after a VBlank the line counter is exactly 192. The distance to
 * the next VBlank start was computed as (192 - line) mod 263 = 0 instead of a whole frame
 * (263 lines), so a VCount line was never "before the next VBlank" and the runtime jumped
 * straight to the next VBlank, again landing on line 192. While the game only waited, the
 * VCount interrupt therefore never came again. The game's waitFrameSync (mlbis-decomp
 * main/frameSync.c) sleeps in OS_WaitIrq(TRUE, OS_IE_V_COUNT) until the VCount interrupt
 * handler sets its check flag (itcm/mainLoop.cpp vcountIntr), so it never returned. The
 * field's exit fade (the Save Album -> save screen transition, ov004 0x020ce714) syncs on
 * waitFrameSync: the game froze there and never reached the save screen. */
#ifndef BISR_SCANLINE_H
#define BISR_SCANLINE_H

#define SCAN_LINES        263
#define SCAN_VBLANK_LINE  192

/* Lines from cur until the next start of `target` (1..263); a whole frame (263) if we are on
 * that line now, because its event for this pass has already happened. */
static inline int scan_lines_until(int cur, int target) {
    int d = ((target - cur) % SCAN_LINES + SCAN_LINES) % SCAN_LINES;
    return d ? d : SCAN_LINES;
}

/* All threads wait on line cur. Returns 1 if the VCount match line lyc (interrupt enabled:
 * irq_on) comes strictly before the next VBlank start, so the runtime should jump to lyc and
 * raise the VCount interrupt; 0 if the VBlank comes first (a VCount line of 192 is raised
 * together with the VBlank, see line_reset_vblank). */
static inline int scan_vcount_before_vblank(int cur, int lyc, int irq_on) {
    if (!irq_on || lyc < 0 || lyc >= SCAN_LINES || lyc == cur) return 0;
    return scan_lines_until(cur, lyc) < scan_lines_until(cur, SCAN_VBLANK_LINE);
}

#endif
