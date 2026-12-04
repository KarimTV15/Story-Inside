/* BISR: tests for the controller / mouse mapping (input_map.c). */
#include <stdio.h>
#include <string.h>
#include "input_map.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static PadState pad(uint32_t buttons) { PadState p; memset(&p, 0, sizeof p); p.buttons = buttons; return p; }

static int near(float a, float b) { return a > b - 0.01f && a < b + 0.01f; }

static void test_bisr_view(void) {
    puts("BISR view: 16:9, overlay, touch mapping in output pixels");
    ViewOptions o;
    memset(&o, 0, sizeof o);
    View v;
    /* classic vertical layout in a 1920x1080 window: 384 high -> scale 2.8125 */
    o.layout = SCREEN_VERTICAL;
    view_compute(&o, 1920, 1080, &v);
    CHECK(near(v.top.h, 540) && near(v.top.w, 720) && near(v.top.x, 600) && near(v.top.y, 0));
    CHECK(near(v.bottom.y, 540) && v.show_top && v.show_bottom && !v.backdrop);
    int tx, ty;
    CHECK(view_touch(&v, 600 + 360, 540 + 270, 0, &tx, &ty) && tx == 128 && ty == 96);
    CHECK(!view_touch(&v, 960, 100, 0, &tx, &ty));                  /* top screen */
    o.integer = 1;
    view_compute(&o, 1920, 1080, &v);
    CHECK(near(v.top.w, 512) && near(v.top.h, 384));                 /* scale 2 */

    /* immersive 16:9 at 1920x1080: main screen 1440x1080 centred, no stretching */
    memset(&o, 0, sizeof o);
    o.layout = SCREEN_IMMERSIVE;
    o.main_is_top = 1;
    o.overlay_size = 0.4f;
    o.overlay_opacity = 0.9f;
    o.backdrop = 1;
    view_compute(&o, 1920, 1080, &v);
    CHECK(near(v.top.w, 1440) && near(v.top.h, 1080) && near(v.top.x, 240) && near(v.top.y, 0));
    CHECK(near(v.top.w / v.top.h, 256.0f / 192.0f));
    CHECK(!v.show_bottom);                                            /* overlay hidden */
    CHECK(v.backdrop && v.backdrop_from_top && near(v.backdrop_rect.w, 1920) && near(v.backdrop_rect.h, 1440));
    CHECK(!view_touch(&v, 1700, 900, 0, &tx, &ty));                   /* hidden: no touch */
    o.overlay_visible = 1;
    view_compute(&o, 1920, 1080, &v);
    CHECK(v.show_bottom && near(v.bottom.h, 432) && near(v.bottom.w, 576));
    CHECK(near(v.bottom.x, 1920 - 576 - 21.6f) && near(v.bottom.y, 1080 - 432 - 21.6f));
    CHECK(near(v.bottom_alpha, 0.9f) && v.bottom_drawn_last);
    CHECK(view_touch(&v, v.bottom.x + 288, v.bottom.y + 216, 0, &tx, &ty) && tx == 128 && ty == 96);
    CHECK(view_touch(&v, v.bottom.x, v.bottom.y, 0, &tx, &ty) && tx == 0 && ty == 0);
    CHECK(view_touch(&v, 0, 0, 1, &tx, &ty) && tx == 0 && ty == 0);  /* drag clamps */
    o.overlay_pos = OVERLAY_TOP_LEFT;
    view_compute(&o, 1920, 1080, &v);
    CHECK(near(v.bottom.x, 21.6f) && near(v.bottom.y, 21.6f));

    /* the game shows its main engine on the bottom screen: that one becomes the big one */
    o.main_is_top = 0;
    view_compute(&o, 1920, 1080, &v);
    CHECK(near(v.bottom.w, 1440) && v.show_top && near(v.top.h, 432) && !v.bottom_drawn_last);
    CHECK(!view_touch(&v, v.top.x + 10, v.top.y + 10, 0, &tx, &ty));  /* overlay covers it */
    CHECK(view_touch(&v, 960, 540, 0, &tx, &ty) && tx == 128 && ty == 96);
    o.swap = 1;                                                       /* F10 overrides */
    view_compute(&o, 1920, 1080, &v);
    CHECK(near(v.top.w, 1440));

    /* main + overlay layout: overlay always, black bars (no backdrop) */
    memset(&o, 0, sizeof o);
    o.layout = SCREEN_MAIN_OVERLAY;
    o.main_is_top = 1;
    o.overlay_size = 0.3f;
    o.overlay_opacity = 1;
    o.backdrop = 1;
    view_compute(&o, 2560, 1440, &v);
    CHECK(v.show_bottom && !v.backdrop && near(v.top.h, 1440) && near(v.bottom.h, 432));

    /* ultrawide and narrow windows keep 4:3 for the main screen */
    o.layout = SCREEN_IMMERSIVE;
    view_compute(&o, 3440, 1440, &v);
    CHECK(near(v.top.w / v.top.h, 4.0f / 3.0f) && near(v.top.h, 1440));
    view_compute(&o, 800, 1200, &v);
    CHECK(near(v.top.w, 800) && near(v.top.h, 600));

    int w, h;
    view_window_size(SCREEN_IMMERSIVE, 2, &w, &h);
    CHECK(w == 1280 && h == 720);
    view_window_size(SCREEN_VERTICAL, 2, &w, &h);
    CHECK(w == 512 && h == 768);
}

static void test_bisr_stylus(void) {
    puts("BISR virtual stylus: mode, touch, drag, rapid tap, circle, buttons not leaking");
    StylusOptions o;
    stylus_defaults(&o);
    Stylus s;
    stylus_init(&s);
    PadState p = pad(PAD_SOUTH);
    stylus_update(&s, &p, &o);
    CHECK(!s.mode && !s.touch && (p.buttons & PAD_SOUTH));          /* A stays DS input */

    p = pad(PAD_RSTICK);                                              /* R3: stylus mode on */
    stylus_update(&s, &p, &o);
    CHECK(s.mode && !(p.buttons & PAD_RSTICK));
    p = pad(PAD_RSTICK);                                              /* held: no second toggle */
    stylus_update(&s, &p, &o);
    CHECK(s.mode);

    p = pad(PAD_SOUTH | PAD_DUP | PAD_EAST);                          /* A touches, d-pad/B stay */
    stylus_update(&s, &p, &o);
    CHECK(s.touch && s.tx == 128 && s.ty == 96);
    CHECK(!(p.buttons & PAD_SOUTH) && (p.buttons & PAD_DUP) && (p.buttons & PAD_EAST));
    CHECK((input_map_gamepad(&p, PAD_LAYOUT_LABEL) & DS_UP) != 0);   /* Up still works while touching */
    CHECK((input_map_gamepad(&p, PAD_LAYOUT_LABEL) & DS_A) == 0);    /* A did not also press DS A */

    /* drag: left stick moves the cursor while A is held; it does not walk */
    for (int i = 0; i < 10; i++) {
        p = pad(PAD_SOUTH);
        p.lx = 32767;
        stylus_update(&s, &p, &o);
        CHECK(p.lx == 0 && (input_map_gamepad(&p, PAD_LAYOUT_LABEL) & DS_RIGHT) == 0);
    }
    CHECK(s.touch && s.tx >= 128 + 39 && s.tx <= 128 + 40 && s.moved);
    p = pad(0);                                                       /* release */
    stylus_update(&s, &p, &o);
    CHECK(!s.touch);

    /* response curve: half deflection moves less than half speed */
    stylus_init(&s);
    p = pad(0);
    p.rx = 16384;
    stylus_update(&s, &p, &o);
    CHECK(s.x > 128.0f && s.x < 128.0f + o.speed / 2.0f);
    p.rx = 1000;                                                      /* dead zone */
    float x0 = s.x;
    stylus_update(&s, &p, &o);
    CHECK(s.x == x0 && !s.moved);

    /* rapid tap: on/off every tap_period/2 frames, real releases in between */
    stylus_init(&s);
    s.mode = 1;
    int downs = 0, ups = 0, prev = 0;
    for (int i = 0; i < 60; i++) {
        p = pad(PAD_WEST);
        stylus_update(&s, &p, &o);
        CHECK(!(p.buttons & PAD_WEST));
        if (s.touch && !prev) downs++;
        if (!s.touch && prev) ups++;
        prev = s.touch;
    }
    CHECK(downs == 10 && ups == 10);

    /* circle: touch stays down, points go round the cursor at the radius */
    stylus_init(&s);
    s.mode = 1;
    int minx = 999, maxx = -1, miny = 999, maxy = -1;
    for (int i = 0; i < o.circle_frames; i++) {
        p = pad(PAD_NORTH);
        stylus_update(&s, &p, &o);
        CHECK(s.touch);
        if (s.tx < minx) minx = s.tx;
        if (s.tx > maxx) maxx = s.tx;
        if (s.ty < miny) miny = s.ty;
        if (s.ty > maxy) maxy = s.ty;
    }
    CHECK(minx == 100 && maxx == 156 && miny == 68 && maxy == 124);

    /* assists off: X and Y stay DS buttons */
    o.assists = 0;
    p = pad(PAD_WEST | PAD_NORTH);
    stylus_update(&s, &p, &o);
    CHECK(!s.touch && (p.buttons & PAD_WEST) && (p.buttons & PAD_NORTH));

    /* cursor stays on the screen */
    for (int i = 0; i < 300; i++) {
        p = pad(0);
        p.rx = -32768; p.ry = 32767;
        stylus_update(&s, &p, &o);
    }
    CHECK(s.x == 0 && s.y == 191);

    /* leaving stylus mode gives the left stick back to walking */
    p = pad(PAD_RSTICK);
    stylus_update(&s, &p, &o);
    p = pad(0);
    stylus_update(&s, &p, &o);
    p = pad(0);
    p.lx = 32767;
    stylus_update(&s, &p, &o);
    CHECK(!s.mode && (input_map_gamepad(&p, PAD_LAYOUT_LABEL) & DS_RIGHT));
}

static void test_bisr_xy_buffer(void) {
    puts("BISR: HW_BUTTON_XY_BUF never hides a KEYINPUT button (Up regression, 0.2.3)");
    for (unsigned v = 0; v < 0x10000; v++) {
        uint16_t w = input_map_xy_buffer((uint16_t)v);
        if (w & 0x03ff) { CHECK((w & 0x03ff) == 0); break; }
    }
    uint16_t keys, xy;
    input_map_to_ds(DS_UP, &keys, &xy);
    /* the game reads KEYINPUT | XY_BUF (PAD_Read); Up must stay pressed (bit low) */
    CHECK(((keys | input_map_xy_buffer(xy)) & DS_UP) == 0);
    input_map_to_ds(DS_X, &keys, &xy);
    CHECK((input_map_xy_buffer(xy) & 0x0400) == 0 && (input_map_xy_buffer(xy) & 0x0800));
}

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

    test_bisr_view();
    test_bisr_stylus();
    test_bisr_xy_buffer();

    if (failures) { printf("FEHLER: %d Pruefung(en) fehlgeschlagen\n", failures); return 1; }
    puts("OK – alle Eingabe-Tests bestanden");
    return 0;
}
