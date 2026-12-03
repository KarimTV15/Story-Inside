/* BISR: tests for the controller / mouse mapping (input_map.c). */
#include <stdio.h>
#include <string.h>
#include "input_map.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static PadState pad(uint32_t buttons) { PadState p; memset(&p, 0, sizeof p); p.buttons = buttons; return p; }

int main(void) {
    puts("1. Knoepfe nach Position (DS-Anordnung)");
    PadState p = pad(PAD_EAST);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == DS_A);
    p = pad(PAD_SOUTH);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == DS_B);
    p = pad(PAD_NORTH);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == DS_X);
    p = pad(PAD_WEST);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == DS_Y);

    puts("2. Knoepfe nach Beschriftung (Xbox)");
    p = pad(PAD_SOUTH);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_LABEL) == DS_A);
    p = pad(PAD_EAST);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_LABEL) == DS_B);
    p = pad(PAD_WEST);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_LABEL) == DS_X);
    p = pad(PAD_NORTH);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_LABEL) == DS_Y);

    puts("3. Schultern, Trigger, Start/Select, Steuerkreuz");
    p = pad(PAD_LSHOULDER | PAD_START | PAD_BACK | PAD_DUP | PAD_DRIGHT);
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == (DS_L | DS_START | DS_SELECT | DS_UP | DS_RIGHT));
    p = pad(0);
    p.rt = 30000;
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == DS_R);
    p.rt = 1000;
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == 0);

    puts("4. Linker Stick mit Totzone");
    p = pad(0);
    p.lx = 5000; p.ly = -5000;
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == 0);
    p.lx = -30000; p.ly = 30000;
    CHECK(input_map_gamepad(&p, PAD_LAYOUT_POSITION) == (DS_LEFT | DS_DOWN));
    p = pad(PAD_DUP);
    p.ly = 30000;   /* d-pad up + stick down: cancels out */
    CHECK((input_map_gamepad(&p, PAD_LAYOUT_POSITION) & (DS_UP | DS_DOWN)) == 0);

    puts("5. DS-Register (aktiv-niedrig)");
    uint16_t keys, xy;
    input_map_to_ds(0, &keys, &xy);
    CHECK(keys == 0x03ff && xy == 0x0c00);
    input_map_to_ds(DS_A | DS_X | DS_L, &keys, &xy);
    CHECK(keys == (0x03ff & ~(DS_A | DS_L)) && xy == (0x0c00 & ~DS_X));
    input_map_to_ds(DS_LEFT | DS_RIGHT | DS_B, &keys, &xy);
    CHECK(keys == (0x03ff & ~DS_B));

    puts("6. Maus auf dem unteren Bildschirm");
    int x, y;
    CHECK(!input_map_touch(100, 100, &x, &y));       /* top screen */
    CHECK(input_map_touch(0, 192, &x, &y) && x == 0 && y == 0);
    CHECK(input_map_touch(255.9f, 383.9f, &x, &y) && x == 255 && y == 191);
    CHECK(!input_map_touch(-1, 300, &x, &y));
    CHECK(!input_map_touch(10, 384, &x, &y));

    puts("6b. BISR: Bildschirm-Anordnungen");
    {
        ScreenGeometry g;
        screen_geometry(SCREEN_VERTICAL, 0, &g);
        CHECK(g.w == 256 && g.h == 384 && g.bot_y == 192 && g.top_y == 0);
        CHECK(screen_touch(&g, 10, 200, 0, &x, &y) && x == 10 && y == 8);
        CHECK(!screen_touch(&g, 10, 100, 0, &x, &y));
        CHECK(screen_touch(&g, 300, 100, 1, &x, &y) && x == 255 && y == 0);   /* dragging: clamped */
        screen_geometry(SCREEN_VERTICAL, 1, &g);                               /* swapped: bottom on top */
        CHECK(g.bot_y == 0 && g.top_y == 192);
        CHECK(screen_touch(&g, 5, 5, 0, &x, &y) && x == 5 && y == 5);
        screen_geometry(SCREEN_HORIZONTAL, 0, &g);
        CHECK(g.w == 512 && g.h == 192 && g.bot_x == 256);
        CHECK(screen_touch(&g, 300, 50, 0, &x, &y) && x == 44 && y == 50);
        CHECK(!screen_touch(&g, 100, 50, 0, &x, &y));
        screen_geometry(SCREEN_TOP_ONLY, 0, &g);
        CHECK(g.w == 256 && g.h == 192 && g.show_top && !g.show_bottom);
        CHECK(!screen_touch(&g, 10, 10, 1, &x, &y));                           /* no touch screen visible */
        screen_geometry(SCREEN_TOP_ONLY, 1, &g);                               /* swap shows the other one */
        CHECK(!g.show_top && g.show_bottom && g.bot_x == 0 && g.bot_y == 0);
        screen_geometry(SCREEN_BOTTOM_ONLY, 0, &g);
        CHECK(screen_touch(&g, 255.5f, 191.5f, 0, &x, &y) && x == 255 && y == 191);
    }

    puts("7. Stift-Cursor mit dem rechten Stick");
    float cx = 128, cy = 96;
    p = pad(0);
    p.rx = 32767;
    input_map_cursor_step(&p, 3.0f, &cx, &cy);
    CHECK(cx > 130.9f && cx < 131.1f && cy == 96);
    p.rx = 2000;   /* inside dead zone */
    input_map_cursor_step(&p, 3.0f, &cx, &cy);
    CHECK(cx > 130.9f && cx < 131.1f);
    p.rx = -32768; p.ry = 32767;
    for (int i = 0; i < 200; i++) input_map_cursor_step(&p, 3.0f, &cx, &cy);
    CHECK(cx == 0 && cy == 191);

    if (failures) { printf("FEHLER: %d Pruefung(en) fehlgeschlagen\n", failures); return 1; }
    puts("OK – alle Eingabe-Tests bestanden");
    return 0;
}
