/* BISR 0.3.1: guards around game functions (see game_guards.c) */
#pragma once
#include <stdint.h>

struct CPU;
/* NULL if the transfer entry is possible, otherwise why not (unit-tested) */
const char *bisr_tiles_entry_problem(uint32_t src, uint32_t dst, uint32_t width_tiles, uint32_t rows,
                                     uint32_t stride_a, uint32_t stride_b, uint32_t tile_bytes);
unsigned bisr_guard_skipped(void);   /* entries skipped so far */

/* BISR 0.3.2: everything known about a rejected transfer entry, and which explanation fits best:
 * QUEUE_STATE (the manager's head/tail/capacity or the entry's slot do not fit), MEMORY_CORRUPTION
 * (the entry's or its neighbours' function pointers are not transfer functions), TIMING (the queue
 * was being written while it was flushed), INTERPRETATION (the fields fit another entry layout) or
 * INVALID_GAME_TRANSFER (a coherent entry in a coherent queue: the game itself posted the values).
 * Unit-tested; the hypothesis is a hint for the developer, not a proof. */
typedef struct {
    uint32_t entry, fn, src, dst, expected_fn;
    uint32_t w, rows, s1, s2;
    int have_mgr;
    uint32_t mgr, entries, head, tail, capacity, bits;   /* bits: +0x0e texMode/ownsBuffer/locked/flushBlocked */
    uint32_t prev_fn, next_fn;                          /* neighbouring slots (0 = none) */
} BisrTransferCtx;
const char *bisr_transfer_hypothesis(const BisrTransferCtx *t, char *detail, unsigned size);
int bisr_is_transfer_fn(uint32_t fn);
/* wrappers of clYanaTransMan::flush (0x0201f708) and ::submit (0x0201fb68), hle.txt */
void hle_transman_flush(struct CPU *c);
void hle_transman_submit(struct CPU *c);
void hle_guard_tiles_to_linear4(struct CPU *c);
void hle_guard_tiles_to_linear8(struct CPU *c);
