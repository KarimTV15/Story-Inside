/* BISR 0.3.1: game_guards.c - which transfer-queue entries count as impossible (synthetic values).
 * The values of a valid entry follow dfxLoadTexture (mlbis-decomp main/clDfxSys.cpp): width and
 * rows are 1 << n tiles (n = 0..7), source in main RAM, destination in LCDC VRAM. The bad entry
 * is the one from the owner's crash log (0x1ff0 tiles, i.e. 0x7fc0 bytes per line). */
#include <stdio.h>
#include <string.h>
#include "game_guards.h"
#include "diag.h"
#include "funcs.h"
#include "platform.h"

/* the wrappers' dependencies: a small synthetic main RAM (0x02000000..) */
static uint8_t ram[0x10000];
static uint8_t *at(uint32_t a) { return &ram[(a - 0x02000000u) & 0xffff]; }
void hle_hit(HleCat cat, const char *what) { (void)cat; (void)what; }
uint16_t rd16(uint32_t a) { return (uint16_t)(at(a)[0] | at(a)[1] << 8); }
uint32_t rd32(uint32_t a) { return rd16(a) | (uint32_t)rd16(a + 2) << 16; }
static void w16(uint32_t a, uint32_t v) { at(a)[0] = (uint8_t)v; at(a)[1] = (uint8_t)(v >> 8); }
static void w32(uint32_t a, uint32_t v) { w16(a, v); w16(a + 2, v >> 16); }
static unsigned orig_runs;
void rc_orig_func_0201fc40(CPU *c) { (void)c; orig_runs++; }
void rc_orig_func_0201fc98(CPU *c) { (void)c; orig_runs++; }
/* clYanaTransMan::flush as the decompilation describes it: each pending entry's fn(entry) */
void rc_orig_func_0201f708(CPU *c) {
    uint32_t m = c->r[0], e = rd32(m + 4), head = rd16(m + 8), tail = rd16(m + 10), cap = rd16(m + 12);
    while (head != tail) {
        CPU k = *c;
        k.r[0] = e + head * 0x14;
        if (rd32(k.r[0]) == 0x0201fc40u) hle_guard_tiles_to_linear4(&k);
        if (++head == cap) head = 0;
    }
    w16(m + 8, head);
}
/* ::submit: beginEntry advances tail, then the entry is copied */
void rc_orig_func_0201fb68(CPU *c) {
    uint32_t m = c->r[0], tail = rd16(m + 10), cap = rd16(m + 12);
    uint32_t e = rd32(m + 4) + tail * 0x14;
    for (uint32_t i = 0; i < 0x14; i += 4) w32(e + i, rd32(c->r[1] + i));
    w16(m + 10, tail + 1 == cap ? 0 : tail + 1);
}

#define MGR 0x02001000u
#define ENTRIES 0x02002000u
static void entry(uint32_t slot, uint32_t fn, uint32_t w, uint32_t rows) {
    uint32_t e = ENTRIES + slot * 0x14;
    w32(e, fn); w32(e + 4, 0x02008000u); w32(e + 8, 0x06800000u);
    w16(e + 12, w); w16(e + 14, rows); w16(e + 16, w); w16(e + 18, w);
}

static int failures;
#define CHECK(c) do { if (!(c)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int main(void) {
    /* valid: every texture size the loader can post, 4 and 8 bits per pixel */
    for (unsigned s = 0; s < 8; s++)
        for (unsigned t = 0; t < 8; t++) {
            unsigned w = 1u << s, h = 1u << t;
            CHECK(bisr_tiles_entry_problem(0x02200000u, 0x06800000u, w, h, 128, w, 32) == NULL);
            if (w * h * 64 <= 0x80000u)   /* larger 8 bpp textures do not fit the 512 KiB texture VRAM */
                CHECK(bisr_tiles_entry_problem(0x02200000u, 0x06800000u, w, h, w, 128, 64) == NULL);
        }
    CHECK(bisr_tiles_entry_problem(0x02200000u, 0x06880000u, 16, 0, 16, 16, 32) == NULL);   /* no rows: nothing to do */
    /* the crash: 0x1ff0 tiles wide */
    CHECK(bisr_tiles_entry_problem(0x02200000u, 0x06800000u, 0x1ff0, 8, 0x1ff0, 0x1ff0, 32) != NULL);
    /* other impossible entries */
    CHECK(bisr_tiles_entry_problem(0x02200000u, 0x06800000u, 0, 8, 8, 8, 32) != NULL);
    CHECK(bisr_tiles_entry_problem(0x02200000u, 0x06800000u, 8, 0xffff, 8, 8, 32) != NULL);
    CHECK(bisr_tiles_entry_problem(0x00000000u, 0x06800000u, 8, 8, 8, 8, 32) != NULL);          /* null source */
    CHECK(bisr_tiles_entry_problem(0x02200000u, 0x02300000u, 8, 8, 8, 8, 32) != NULL);          /* not VRAM */
    CHECK(bisr_tiles_entry_problem(0x023ffff0u, 0x06800000u, 8, 8, 8, 8, 32) != NULL);          /* runs off RAM */
    CHECK(bisr_tiles_entry_problem(0x02200000u, 0x068a3f00u, 128, 128, 128, 128, 64) != NULL);  /* runs off VRAM */

    /* BISR 0.3.2: the hypothesis for a rejected entry */
    {
        BisrTransferCtx t = { 0 };
        char d[160];
        t.entry = ENTRIES + 2 * 0x14; t.fn = t.expected_fn = 0x0201fc40u; t.src = 0x02008000u; t.dst = 0x06800000u;
        t.w = 0x1ff0; t.rows = 8; t.have_mgr = 1; t.entries = ENTRIES; t.head = 1; t.tail = 4; t.capacity = 8;
        t.prev_fn = 0x0201fbacu; t.next_fn = 0x0201fc40u;
        CHECK(strcmp(bisr_transfer_hypothesis(&t, d, sizeof d), "INVALID_GAME_TRANSFER") == 0);
        BisrTransferCtx q = t; q.head = 3; q.tail = 4;              /* slot 2 is not pending */
        CHECK(strcmp(bisr_transfer_hypothesis(&q, d, sizeof d), "QUEUE_STATE") == 0);
        q = t; q.tail = 9;                                          /* tail past capacity */
        CHECK(strcmp(bisr_transfer_hypothesis(&q, d, sizeof d), "QUEUE_STATE") == 0);
        q = t; q.entry = ENTRIES + 2 * 0x14 + 4;                    /* not a slot */
        CHECK(strcmp(bisr_transfer_hypothesis(&q, d, sizeof d), "QUEUE_STATE") == 0);
        q = t; q.next_fn = 0xdeadbeefu;                             /* neighbour overwritten */
        CHECK(strcmp(bisr_transfer_hypothesis(&q, d, sizeof d), "MEMORY_CORRUPTION") == 0);
        q = t; q.bits = 4;                                          /* locked while flushed */
        CHECK(strcmp(bisr_transfer_hypothesis(&q, d, sizeof d), "TIMING") == 0);
        q = t; q.w = 0x0800; q.rows = 0;                            /* 0x800 bytes read as a copy size */
        CHECK(strcmp(bisr_transfer_hypothesis(&q, d, sizeof d), "INTERPRETATION") == 0);
        q = t; q.have_mgr = 0;
        CHECK(strcmp(bisr_transfer_hypothesis(&q, d, sizeof d), "INVALID_GAME_TRANSFER") == 0);
        CHECK(bisr_is_transfer_fn(0x0201fc98u) && !bisr_is_transfer_fn(0x0201fc44u));
    }
    /* the wrappers end to end: a queue of 8 with three entries, the middle one impossible */
    {
        DiagConfig cfg = { 0 };
        cfg.level = DIAG_DETAILED;   /* no log folder: events only in the history */
        diag_init(&cfg);
        w32(MGR + 4, ENTRIES); w16(MGR + 8, 1); w16(MGR + 10, 4); w16(MGR + 12, 8); w16(MGR + 14, 0);
        entry(1, 0x0201fc40u, 8, 8);
        entry(2, 0x0201fc40u, 0x1ff0, 8);
        entry(3, 0x0201fc40u, 16, 4);
        entry(0, 0x0201fbacu, 0, 0);
        entry(4, 0x0201fbacu, 0, 0);
        CPU c = { 0 };
        c.r[0] = MGR;
        unsigned skipped = bisr_guard_skipped();
        orig_runs = 0;
        hle_transman_flush(&c);
        CHECK(orig_runs == 2);                                   /* the two valid entries ran */
        CHECK(bisr_guard_skipped() == skipped + 1);
        CHECK(diag_battle.guard_fired == 1 && diag_gfx.tex_suspicious == 1);
        CHECK(rd16(MGR + 8) == 4);                               /* the queue was emptied */
        int found = 0, ctx = 0;
        for (unsigned i = 0; i < diag_history_count(); i++) {
            const char *l = diag_history_line(i);
            if (strstr(l, "TEXTURE_TRANSFER_INVALID") && strstr(l, "width_tiles=8176")) found = 1;
            if (strstr(l, "TEXTURE_TRANSFER_CONTEXT") && strstr(l, "queue_index=2") && strstr(l, "head=1 tail=4 capacity=8") &&
                strstr(l, "hypothesis=INVALID_GAME_TRANSFER")) ctx = 1;
        }
        CHECK(found && ctx);
        /* overflow: submitting into a queue whose tail reaches head */
        w16(MGR + 8, 2); w16(MGR + 10, 1);
        uint32_t src = 0x02003000u;
        w32(src, 0x0201fbacu);
        c.r[0] = MGR; c.r[1] = src;
        hle_transman_submit(&c);
        CHECK(diag_battle.queue_full == 1);
    }
    if (failures) { printf("test_game_guards: %d FAILURES\n", failures); return 1; }
    puts("test_game_guards: all checks passed");
    return 0;
}
