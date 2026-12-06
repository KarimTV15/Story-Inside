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
#include "diag.h"   /* BISR 0.3.2 */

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

/* ---------------------------------------------------------------- BISR 0.3.2: queue context */

/* the transfer functions of clYanaTransMan.cpp (doCopy .. doObjExtPltt) */
int bisr_is_transfer_fn(uint32_t fn) {
    static const uint32_t ok[] = { 0x0201fbacu, 0x0201fbd4u, 0x0201fc40u, 0x0201fc98u, 0x0201fcf0u,
                                   0x0201fd48u, 0x0201fd9cu, 0x0201fdf0u };
    for (unsigned i = 0; i < sizeof ok / sizeof ok[0]; i++) if (fn == ok[i]) return 1;
    return 0;
}

#define ENTRY_SIZE 0x14u

const char *bisr_transfer_hypothesis(const BisrTransferCtx *t, char *detail, unsigned size) {
    if (t->have_mgr) {
        if (!t->capacity || t->capacity > 1024 || t->head >= t->capacity || t->tail >= t->capacity) {
            snprintf(detail, size, "manager head/tail/capacity are impossible");
            return "QUEUE_STATE";
        }
        if (t->entry < t->entries || t->entry >= t->entries + t->capacity * ENTRY_SIZE ||
            (t->entry - t->entries) % ENTRY_SIZE) {
            snprintf(detail, size, "the entry is not a slot of the queue being flushed");
            return "QUEUE_STATE";
        }
        uint32_t idx = (t->entry - t->entries) / ENTRY_SIZE;
        int pending = t->head <= t->tail ? idx >= t->head && idx < t->tail : idx >= t->head || idx < t->tail;
        if (!pending) {
            snprintf(detail, size, "slot %u is outside the pending range head %u .. tail %u", idx, t->head, t->tail);
            return "QUEUE_STATE";
        }
    }
    if (t->fn != t->expected_fn || (t->prev_fn && !bisr_is_transfer_fn(t->prev_fn)) ||
        (t->next_fn && !bisr_is_transfer_fn(t->next_fn))) {
        snprintf(detail, size, "function pointers: entry %08x (expected %08x), neighbours %08x/%08x", t->fn,
                 t->expected_fn, t->prev_fn, t->next_fn);
        return "MEMORY_CORRUPTION";
    }
    if (t->have_mgr && (t->bits & 4u)) {
        snprintf(detail, size, "the queue was locked (an entry was being written) while it was flushed");
        return "TIMING";
    }
    uint32_t raw = t->w | t->rows << 16;
    if (raw && raw <= 0x80000u && !(raw & 3u) && t->src >= 0x02000000u && t->src < 0x02400000u) {
        snprintf(detail, size, "+0x0c read as a byte count is %u, which fits a plain copy entry", raw);
        return "INTERPRETATION";
    }
    snprintf(detail, size, "the queue and the neighbouring entries look consistent");
    return "INVALID_GAME_TRANSFER";
}

static uint32_t flush_mgr;       /* manager being flushed (0 = none) */
static uint64_t flushes, submits;

static void read_mgr(uint32_t m, BisrTransferCtx *t) {
    t->have_mgr = 1;
    t->mgr = m;
    t->entries = rd32(m + 4);
    t->head = rd16(m + 8);
    t->tail = rd16(m + 0x0a);
    t->capacity = rd16(m + 0x0c);
    t->bits = rd16(m + 0x0e);
}

void hle_transman_flush(CPU *c) {
    uint32_t m = c->r[0];
    flushes++;
    if (diag_battle_current()) diag_battle.tex_flushes++;
    BisrTransferCtx t = { 0 };
    read_mgr(m, &t);
    if (t.head != t.tail && DIAG_ON(DIAG_TRACE))
        diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_TEX, DIAG_SEV_TRACE, "TEXQUEUE_FLUSH",
                   "manager=0x%08x entries=0x%08x head=%u tail=%u capacity=%u flags=0x%x", m, t.entries, t.head,
                   t.tail, t.capacity, t.bits);
    if (t.capacity && (t.head >= t.capacity || t.tail >= t.capacity))
        DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_TEX, DIAG_SEV_WARN, "TEXQUEUE_STATE_INVALID",
                     "manager=0x%08x head=%u tail=%u capacity=%u flags=0x%x", m, t.head, t.tail, t.capacity, t.bits);
    uint32_t outer = flush_mgr;
    flush_mgr = m;
    rc_orig_func_0201f708(c);
    flush_mgr = outer;
}

void hle_transman_submit(CPU *c) {
    uint32_t m = c->r[0], src = c->r[1];
    submits++;
    if (diag_battle_current()) diag_battle.tex_submits++;
    BisrTransferCtx t = { 0 };
    read_mgr(m, &t);
    uint32_t fn = rd32(src);
    rc_orig_func_0201fb68(c);
    /* beginEntry has advanced tail; if it reached head, every pending entry is lost (overwritten) */
    uint32_t tail = rd16(m + 0x0a), head = rd16(m + 0x08);
    if (tail == head) {
        diag_battle.queue_full++;
        DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_TEX, DIAG_SEV_ERROR, "TEXQUEUE_OVERFLOW",
                     "manager=0x%08x capacity=%u head=%u tail_before=%u fn=0x%08x note=\"the queue wrapped: pending entries are lost\"",
                     m, t.capacity, head, t.tail, fn);
    }
    if (!bisr_is_transfer_fn(fn))
        DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_TEX, DIAG_SEV_WARN, "TEXQUEUE_SUBMIT_UNKNOWN_FN",
                     "manager=0x%08x fn=0x%08x src=0x%08x dst=0x%08x", m, fn, rd32(src + 4), rd32(src + 8));
}

/* ---------------------------------------------------------------- the guard */

static unsigned skipped, shown;

unsigned bisr_guard_skipped(void) { return skipped; }

static int check(CPU *c, uint32_t tile_bytes, const char *name, uint32_t expected_fn) {
    uint32_t e = c->r[0];
    uint32_t src = rd32(e + 4), dst = rd32(e + 8);
    uint32_t w = rd16(e + 0x0c), rows = rd16(e + 0x0e), s1 = rd16(e + 0x10), s2 = rd16(e + 0x12);
    diag_gfx.tex_transfers++;
    const char *why = bisr_tiles_entry_problem(src, dst, w, rows, s1, s2, tile_bytes);
    if (!why) return 1;
    skipped++;
    diag_battle.guard_fired++;
    diag_gfx.tex_suspicious++;
    HLE(SIMULIERT, "Spiel: unmoegliche Textur-Uebertragung uebersprungen (statt Absturz)");
    if (shown++ < 20)
        fprintf(stderr, "  [battle] %s: invalid transfer entry %08x skipped (%s): fn %08x src %08x dst %08x "
                        "width %u tiles, rows %u, strides %u/%u\n", name, e, why, rd32(e), src, dst, w, rows, s1, s2);
    /* BISR 0.3.2: the full entry, the queue around it and the CPU, and the best-fitting explanation */
    if (shown <= 20) {
        BisrTransferCtx t = { 0 };
        t.entry = e; t.fn = rd32(e); t.src = src; t.dst = dst; t.expected_fn = expected_fn;
        t.w = w; t.rows = rows; t.s1 = s1; t.s2 = s2;
        if (flush_mgr) read_mgr(flush_mgr, &t);
        if (t.have_mgr && t.capacity && t.capacity <= 1024 && e >= t.entries &&
            e < t.entries + t.capacity * ENTRY_SIZE && (e - t.entries) % ENTRY_SIZE == 0) {
            uint32_t idx = (e - t.entries) / ENTRY_SIZE;
            t.prev_fn = rd32(t.entries + (idx ? idx - 1 : t.capacity - 1) * ENTRY_SIZE);
            t.next_fn = rd32(t.entries + (idx + 1 < t.capacity ? idx + 1 : 0) * ENTRY_SIZE);
        }
        char detail[160];
        const char *hyp = bisr_transfer_hypothesis(&t, detail, sizeof detail);
        uint32_t bytes = w * tile_bytes;
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_TEX, DIAG_SEV_ERROR, "TEXTURE_TRANSFER_INVALID",
                   "function=%s entry=0x%08x fn=0x%08x src=0x%08x dst=0x%08x width_tiles=%u rows=%u stride_a=%u "
                   "stride_b=%u bytes_per_line=%u format=%ubpp problem=\"%s\" action=skipped", name, e, t.fn, src, dst,
                   w, rows, s1, s2, bytes, tile_bytes == 32 ? 4u : 8u, why);
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_TEX, DIAG_SEV_ERROR, "TEXTURE_TRANSFER_CONTEXT",
                   "raw=%08x,%08x,%08x,%08x,%08x manager=0x%08x entries=0x%08x queue_index=%d head=%u tail=%u "
                   "capacity=%u flags=0x%x prev_fn=0x%08x next_fn=0x%08x hypothesis=%s detail=\"%s\"",
                   rd32(e), rd32(e + 4), rd32(e + 8), rd32(e + 12), rd32(e + 16), t.mgr, t.entries,
                   t.have_mgr && e >= t.entries ? (int)((e - t.entries) / ENTRY_SIZE) : -1, t.head, t.tail,
                   t.capacity, t.bits, t.prev_fn, t.next_fn, hyp, detail);
        diag_cpu_snapshot(DIAG_CPU_ARM9, DIAG_SUB_TEX, "texture transfer guard");
        diag_warning("Battle texture guard fired: invalid texture transfers were skipped (see battle.log/graphics.log)");
    }
    return 0;
}

void hle_guard_tiles_to_linear4(CPU *c) {
    if (check(c, 32, "TilesToLinear4bpp", 0x0201fc40u)) rc_orig_func_0201fc40(c);
}

void hle_guard_tiles_to_linear8(CPU *c) {
    if (check(c, 64, "TilesToLinear8bpp", 0x0201fc98u)) rc_orig_func_0201fc98(c);
}
