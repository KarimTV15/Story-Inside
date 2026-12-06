/* BISR 0.3.1: guards around game functions whose bad input crashed BISR in the owner's logs.
 *
 * Battle crash (owner's EU log, Bowser encounter): func_0201d1b8 (TilesToLinear4bpp, mlbis-decomp
 * main/tile_convert.c) was called with 0x7fc0 bytes per line, i.e. a transfer-queue entry with
 * 0x1ff0 tiles of width. Such entries are posted by the texture loader (dfxLoadTexture,
 * main/clDfxSys.cpp) as 1 << sizeS tiles (1..128) and run from the transfer queue
 * (clYanaTransMan::flush) by doTilesToLinear4bpp 0x0201fc40 / doTilesToLinear8bpp 0x0201fc98
 * (main/clYanaTransMan.cpp). 0x1ff0 is not a power of two: the entry was not written by the
 * loader. Where it came from is not known yet (see docs/BATTLE_CRASH_ANALYSIS.md).
 *
 * The wrappers (hle.txt) check the entry before the original code runs. A valid entry runs the
 * original unchanged. An impossible one (no real texture is wider or taller than 1024 pixels,
 * and the source must be in main RAM, the destination in LCDC VRAM) is logged with all fields
 * and skipped: one texture is then missing or stale instead of the game crashing. This is a
 * containment, not the root-cause fix; the log line is what the next real-ROM test must show.
 *
 * Layout of the entry (mlbis-decomp include/main/clYanaTransMan.h): +0 fn, +4 src, +8 dst,
 * +0x0c widthTiles (u16), +0x0e rows (u16), +0x10 and +0x12 the two strides (u16, in tiles).
 * Only these offsets and the meaning of the fields come from there; no code is copied. */
#include <stdio.h>
#include "recomp.h"
#include "funcs.h"
#include "platform.h"
#include "game_guards.h"

static int in_range(uint32_t a, uint64_t len, uint32_t lo, uint32_t hi) {
    return a >= lo && (uint64_t)a + len <= hi;
}

const char *bisr_tiles_entry_problem(uint32_t src, uint32_t dst, uint32_t width_tiles, uint32_t rows,
                                     uint32_t stride_a, uint32_t stride_b, uint32_t tile_bytes) {
    if (width_tiles == 0 || width_tiles > 128) return "width is not 1..128 tiles";
    if (rows > 128) return "more than 128 tile rows";
    if (rows == 0) return NULL;   /* the original loop does nothing */
    /* the strides at +0x10/+0x12: one is the source's, one the destination's (the header's
     * names and the loader's arguments disagree on which). The smaller one is used for both
     * areas, so a valid entry is never rejected because of the order */
    uint32_t stride = stride_a < stride_b ? stride_a : stride_b;
    uint64_t span = (uint64_t)(rows - 1) * stride * tile_bytes + (uint64_t)width_tiles * tile_bytes;
    if (!in_range(src, span, 0x02000000u, 0x02400000u)) return "source outside main RAM";
    if (!in_range(dst, span, 0x06800000u, 0x068a4000u)) return "destination outside LCDC VRAM";
    return NULL;
}

static unsigned skipped, shown;

unsigned bisr_guard_skipped(void) { return skipped; }

static int check(CPU *c, uint32_t tile_bytes, const char *name) {
    uint32_t e = c->r[0];
    uint32_t src = rd32(e + 4), dst = rd32(e + 8);
    uint32_t w = rd16(e + 0x0c), rows = rd16(e + 0x0e), s1 = rd16(e + 0x10), s2 = rd16(e + 0x12);
    const char *why = bisr_tiles_entry_problem(src, dst, w, rows, s1, s2, tile_bytes);
    if (!why) return 1;
    skipped++;
    HLE(SIMULIERT, "Spiel: unmoegliche Textur-Uebertragung uebersprungen (statt Absturz)");
    if (shown++ < 20)
        fprintf(stderr, "  [battle] %s: invalid transfer entry %08x skipped (%s): fn %08x src %08x dst %08x "
                        "width %u tiles, rows %u, strides %u/%u\n", name, e, why, rd32(e), src, dst, w, rows, s1, s2);
    return 0;
}

void hle_guard_tiles_to_linear4(CPU *c) {
    if (check(c, 32, "TilesToLinear4bpp")) rc_orig_func_0201fc40(c);
}

void hle_guard_tiles_to_linear8(CPU *c) {
    if (check(c, 64, "TilesToLinear8bpp")) rc_orig_func_0201fc98(c);
}
