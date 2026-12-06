/* BISR 0.3.1: game_guards.c - which transfer-queue entries count as impossible (synthetic values).
 * The values of a valid entry follow dfxLoadTexture (mlbis-decomp main/clDfxSys.cpp): width and
 * rows are 1 << n tiles (n = 0..7), source in main RAM, destination in LCDC VRAM. The bad entry
 * is the one from the owner's crash log (0x1ff0 tiles, i.e. 0x7fc0 bytes per line). */
#include <stdio.h>
#include "game_guards.h"
#include "funcs.h"
#include "platform.h"

/* the wrappers' dependencies, unused by bisr_tiles_entry_problem */
void hle_hit(HleCat cat, const char *what) { (void)cat; (void)what; }
uint16_t rd16(uint32_t a) { (void)a; return 0; }
uint32_t rd32(uint32_t a) { (void)a; return 0; }
void rc_orig_func_0201fc40(CPU *c) { (void)c; }
void rc_orig_func_0201fc98(CPU *c) { (void)c; }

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
    if (failures) { printf("test_game_guards: %d FAILURES\n", failures); return 1; }
    puts("test_game_guards: all checks passed");
    return 0;
}
