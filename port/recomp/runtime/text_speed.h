/* BISR: faster dialogue text without speeding up the game.
 *
 * clMesWin::advanceText (EUR 0x0200ef50, func_0200ef50) runs once per frame per message
 * window and reveals one glyph every second frame (it toggles MesWinSlot.oddFrame and
 * returns on odd frames); pressing A sets MesWinSlot.skip, which prints up to the next stop.
 * The hook below sets those two flags before the original function runs:
 *   1.5x / 2x  - oddFrame chosen so 0.75 / 1 glyph is revealed per frame (pauses written
 *                into the text shrink by the same factor);
 *   instant    - skip is set while plain text is being printed, exactly like pressing A,
 *                but never during pauses, prompts, choices or page changes.
 * Field offsets are from the matched decompilation (mlbis-decomp, EUR addresses). */
#pragma once
#include <stdint.h>

typedef enum {
    TEXT_SPEED_ORIGINAL = 0,
    TEXT_SPEED_1_5X = 1,
    TEXT_SPEED_2X = 2,
    TEXT_SPEED_INSTANT = 3,
} TextSpeed;

TextSpeed text_speed_parse(const char *s);   /* "1", "1.5", "2", "instant"; NULL/other = original */
void text_speed_set(TextSpeed s);
TextSpeed text_speed_get(void);

/* MesWinSlot words at +0xa0, +0xa4, +0xa8, +0xfc. Changes *a0 / *a8 as described above;
 * *acc carries the glyph budget between frames (quarter glyphs). Returns 1 if it changed
 * anything. */
int text_speed_prepare(TextSpeed s, uint32_t *a0, uint32_t a4, uint32_t *a8, uint32_t fc, unsigned *acc);

#define MESWIN_OFF_A0 0xa0u
#define MESWIN_OFF_A4 0xa4u
#define MESWIN_OFF_A8 0xa8u
#define MESWIN_OFF_FC 0xfcu
