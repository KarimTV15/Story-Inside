/* BISR: text speed flag logic (runtime/text_speed.c), with MesWinSlot words built by hand. */
#include <stdio.h>
#include <string.h>
#include "recomp.h"
#include "text_speed.h"

/* text_speed.c also holds the hook, which needs these from the runtime */
uint32_t rd32(uint32_t a) { (void)a; return 0; }
void wr32(uint32_t a, uint32_t v) { (void)a; (void)v; }
void rc_orig_func_0200ef50(CPU *c) { (void)c; }

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define ODD (1u << 24)
#define SKIP (1u << 26)

/* Simulates the original gate: oddFrame ^= 1; reveal when it became 0. Returns glyphs in n frames. */
static int glyphs(TextSpeed s, int frames) {
    uint32_t a0 = 0, a8 = 0;
    unsigned acc = 0;
    int n = 0;
    for (int i = 0; i < frames; i++) {
        text_speed_prepare(s, &a0, 0, &a8, 0, &acc);
        a0 ^= ODD;
        if (!(a0 & ODD)) n++;
    }
    return n;
}

int main(void) {
    puts("1. Einstellung lesen");
    CHECK(text_speed_parse(NULL) == TEXT_SPEED_ORIGINAL);
    CHECK(text_speed_parse("1") == TEXT_SPEED_ORIGINAL);
    CHECK(text_speed_parse("1.5") == TEXT_SPEED_1_5X);
    CHECK(text_speed_parse("2") == TEXT_SPEED_2X);
    CHECK(text_speed_parse("instant") == TEXT_SPEED_INSTANT);
    CHECK(text_speed_parse("bogus") == TEXT_SPEED_ORIGINAL);

    puts("2. Zeichen pro Bild");
    CHECK(glyphs(TEXT_SPEED_ORIGINAL, 400) == 200);
    CHECK(glyphs(TEXT_SPEED_1_5X, 400) == 300);
    CHECK(glyphs(TEXT_SPEED_2X, 400) == 400);

    puts("3. Sofort: wie A druecken, aber nicht bei Pausen, Auswahl, Seitenwechsel");
    {
        uint32_t a0 = 0, a8 = 0;
        unsigned acc = 0;
        CHECK(text_speed_prepare(TEXT_SPEED_INSTANT, &a0, 0, &a8, 0, &acc) && (a8 & SKIP));
        a0 = 5u << 16; a8 = 0;                        /* pause in the text: waitCount 5 */
        text_speed_prepare(TEXT_SPEED_INSTANT, &a0, 0, &a8, 0, &acc);
        CHECK(!(a8 & SKIP) && (a0 & ODD));            /* counts down every frame instead */
        a0 = 0; a8 = 0;
        text_speed_prepare(TEXT_SPEED_INSTANT, &a0, 0, &a8, 2, &acc);   /* choices listed */
        CHECK(!(a8 & SKIP));
        a0 = 0; a8 = 1u << 19;                        /* waitKey */
        text_speed_prepare(TEXT_SPEED_INSTANT, &a0, 0, &a8, 0, &acc);
        CHECK(!(a8 & SKIP));
    }

    puts("4. Nichts aendern bei Eingabe-Aufforderung, neuer Seite, schon uebersprungen, Original");
    {
        uint32_t a0 = 1u << 25, a8 = 0;               /* promptMode 1 */
        unsigned acc = 0;
        CHECK(!text_speed_prepare(TEXT_SPEED_2X, &a0, 0, &a8, 0, &acc) && a0 == (1u << 25));
        a0 = 0;
        CHECK(!text_speed_prepare(TEXT_SPEED_2X, &a0, 2u, &a8, 0, &acc) && a0 == 0);   /* newPage */
        a8 = SKIP;
        CHECK(!text_speed_prepare(TEXT_SPEED_INSTANT, &a0, 0, &a8, 0, &acc) && a8 == SKIP);
        a8 = 0;
        CHECK(!text_speed_prepare(TEXT_SPEED_ORIGINAL, &a0, 0, &a8, 0, &acc) && a0 == 0 && a8 == 0);
        a0 = 0xa5u | (7u << 16);                      /* other bits are kept */
        text_speed_prepare(TEXT_SPEED_2X, &a0, 0, &a8, 0, &acc);
        CHECK((a0 & ~ODD) == (0xa5u | (7u << 16)));
    }

    puts(failures ? "FEHLER" : "OK – Textgeschwindigkeit-Tests bestanden");
    return failures != 0;
}
