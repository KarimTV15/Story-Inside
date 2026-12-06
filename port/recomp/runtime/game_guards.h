/* BISR 0.3.1: guards around game functions (see game_guards.c) */
#pragma once
#include <stdint.h>

struct CPU;
/* NULL if the transfer entry is possible, otherwise why not (unit-tested) */
const char *bisr_tiles_entry_problem(uint32_t src, uint32_t dst, uint32_t width_tiles, uint32_t rows,
                                     uint32_t stride_a, uint32_t stride_b, uint32_t tile_bytes);
unsigned bisr_guard_skipped(void);   /* entries skipped so far */
void hle_guard_tiles_to_linear4(struct CPU *c);
void hle_guard_tiles_to_linear8(struct CPU *c);
