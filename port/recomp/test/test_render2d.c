/* BISR 0.2.9: 2D renderer (render2d.c) with synthetic VRAM, OAM and palettes.
 *
 * Covers what the owner's play test reported as "sprites glitching" could come from on the
 * renderer side: sprite placement and stability, wrap-around at the screen edges, OAM order and
 * priorities, rotated/scaled (affine) and double-size sprites, bitmap sprites, the WIN0/WIN1
 * and sprite windows, mosaic, affine and extended backgrounds. Expected results follow GBATEK
 * ("DS Video"). No game data: every tile is a few solid colours written by this test.
 * Passing says the renderer does what the hardware documentation describes for these
 * patterns; it does not show how the real game looks. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "render2d.h"
#include "vram.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

enum { W = 256, H = 192 };
static uint8_t io[0x2000], pal[0x800], oam[0x800];
static uint32_t out[W * H], out2[W * H];

#define RED   0x001fu
#define GREEN 0x03e0u
#define BLUE  0x7c00u
#define WHITE 0x7fffu
#define YELLOW 0x03ffu
static uint32_t rgb(uint16_t c) {
    uint32_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

static void set16(uint8_t *m, uint32_t off, uint32_t v) { m[off] = (uint8_t)v; m[off + 1] = (uint8_t)(v >> 8); }
static void set32(uint8_t *m, uint32_t off, uint32_t v) { set16(m, off, v); set16(m, off + 2, v >> 16); }
static uint8_t *bg(uint32_t off) { return vram_cpu_ptr(0x06000000u + off); }
static uint8_t *obj(uint32_t off) { return vram_cpu_ptr(0x06400000u + off); }

static void reset(void) {
    memset(io, 0, sizeof io);
    memset(pal, 0, sizeof pal);
    memset(oam, 0, sizeof oam);
    for (int i = 0; i < 128; i++) set16(oam, (uint32_t)i * 8, 0x0200);   /* all sprites hidden */
    vram_set_cnt(0, 0x81);   /* bank A: engine A backgrounds */
    vram_set_cnt(1, 0x82);   /* bank B: engine A sprites */
    memset(bg(0), 0, 0x20000);
    memset(obj(0), 0, 0x20000);
    set16(pal, 0, 0);        /* backdrop black */
    set16(pal, 0x200 + 2, RED);
    set16(pal, 0x200 + 4, BLUE);
}

static void render(void) {
    Gfx2D g = { io, pal, oam, NULL };
    unsigned missing = 0;
    render2d_engine(&g, 0, out, 1, &missing);
}

static int count(uint16_t c) {
    int n = 0;
    for (int i = 0; i < W * H; i++) n += out[i] == rgb(c);
    return n;
}
static uint32_t at(int x, int y) { return out[y * W + x]; }

/* 4-bit 8x8 tile t in sprite memory (1D, 32-byte steps), every pixel colour index ci */
static void obj_tile4(uint32_t t, int ci) { memset(obj(t * 32), ci | ci << 4, 32); }
/* sprite i: 8x8 (shape 0, size 0) unless given */
static void sprite(int i, int x, int y, uint32_t a0_extra, uint32_t a1_extra, uint32_t tile, uint32_t prio) {
    set16(oam, (uint32_t)i * 8, (uint32_t)(y & 0xff) | a0_extra);
    set16(oam, (uint32_t)i * 8 + 2, (uint32_t)(x & 0x1ff) | a1_extra);
    set16(oam, (uint32_t)i * 8 + 4, tile | prio << 10);
}
static void affine_params(int group, int pa, int pb, int pc, int pd) {
    set16(oam, (uint32_t)group * 32 + 6, (uint32_t)(uint16_t)pa);
    set16(oam, (uint32_t)group * 32 + 14, (uint32_t)(uint16_t)pb);
    set16(oam, (uint32_t)group * 32 + 22, (uint32_t)(uint16_t)pc);
    set16(oam, (uint32_t)group * 32 + 30, (uint32_t)(uint16_t)pd);
}
#define DISP_OBJ_1D (0x10000u | 0x1000u | 0x10u)

static void test_sprite_placement(void) {
    puts("1. sprite position, movement, wrap-around, determinism");
    reset();
    set32(io, 0, DISP_OBJ_1D);
    obj_tile4(1, 1);
    sprite(0, 20, 10, 0, 0, 1, 0);
    render();
    CHECK(count(RED) == 64);
    CHECK(at(20, 10) == rgb(RED) && at(27, 17) == rgb(RED) && at(28, 10) == 0 && at(19, 10) == 0);
    memcpy(out2, out, sizeof out);
    render();
    CHECK(memcmp(out, out2, sizeof out) == 0);   /* same state, same picture */
    for (int x = 21; x < 30; x++) {               /* one pixel per frame: exactly one pixel */
        sprite(0, x, 10, 0, 0, 1, 0);
        render();
        CHECK(at(x, 10) == rgb(RED) && at(x - 1, 10) == 0 && count(RED) == 64);
    }
    sprite(0, 20, 252, 0, 0, 1, 0);   /* Y wraps: rows 252-255 off screen, 0-3 visible */
    render();
    CHECK(count(RED) == 32 && at(20, 0) == rgb(RED) && at(20, 3) == rgb(RED) && at(20, 4) == 0);
    sprite(0, 508, 10, 0, 0, 1, 0);   /* X is 9 bits: 508 = -4 */
    render();
    CHECK(count(RED) == 32 && at(0, 10) == rgb(RED) && at(3, 10) == rgb(RED) && at(4, 10) == 0);
    sprite(0, 20, 190, 0, 0, 1, 0);   /* bottom edge: 2 rows */
    render();
    CHECK(count(RED) == 16);
    /* 64x64 double-size affine sprite at Y 180: lines 180-191 and (wrapped) 0-115 */
    for (uint32_t t = 0; t < 64; t++) obj_tile4(16 + t, 1);
    affine_params(0, 0x100, 0, 0, 0x100);
    sprite(0, 0, 180, 0x0300u, 3u << 14, 16, 0);
    render();
    /* box rows 32-95 hold the sprite: screen lines 212-275 = 212-255 (hidden) and 0-19 */
    CHECK(at(64, 191) == 0 && at(64, 0) == rgb(RED) && at(64, 19) == rgb(RED) && at(64, 20) == 0);
    CHECK(at(31, 0) == 0 && at(32, 0) == rgb(RED) && at(95, 0) == rgb(RED) && at(96, 0) == 0);
    CHECK(count(RED) == 64 * 20);
}

static void test_order_and_priority(void) {
    puts("2. OAM order and priorities against a background");
    reset();
    set32(io, 0, DISP_OBJ_1D | 0x100u);   /* + BG0 */
    obj_tile4(1, 1);
    obj_tile4(2, 2);
    sprite(0, 50, 50, 0, 0, 1, 0);   /* red, OAM 0 */
    sprite(1, 54, 50, 0, 0, 2, 0);   /* blue, OAM 1: under OAM 0 where they overlap */
    render();
    CHECK(at(54, 50) == rgb(RED) && at(58, 50) == rgb(BLUE) && count(RED) == 64 && count(BLUE) == 32);
    /* BG0: whole screen green, priority 1 */
    set16(pal, 2, GREEN);
    memset(bg(32), 0x11, 32);                                   /* tile 1, colour 1 */
    for (uint32_t i = 0; i < 32 * 32; i++) set16(bg(0x800), i * 2, 1);   /* map at 0x800 */
    set16(io, 0x08, 1 | 1u << 8);                               /* BG0CNT: prio 1, screen base 1 */
    sprite(0, 10, 10, 0, 0, 1, 2);   /* prio 2: behind BG0 */
    sprite(1, 100, 100, 0, 0, 2, 1); /* prio 1 = BG prio: sprite wins */
    render();
    CHECK(at(10, 10) == rgb(GREEN));
    CHECK(at(100, 100) == rgb(BLUE));
    sprite(0, 10, 10, 0, 0, 1, 0);
    render();
    CHECK(at(10, 10) == rgb(RED));
}

static void test_affine_sprites(void) {
    puts("3. rotated/scaled (affine) and double-size sprites");
    reset();
    set32(io, 0, DISP_OBJ_1D);
    /* tile 1: rows 0-3 red, rows 4-7 blue (asymmetric, to see rotation) */
    memset(obj(32), 0x11, 16);
    memset(obj(48), 0x22, 16);
    affine_params(3, 0x100, 0, 0, 0x100);                 /* identity */
    sprite(0, 40, 40, 0x0100u, 3u << 9, 1, 0);
    render();
    CHECK(count(RED) == 32 && count(BLUE) == 32 && at(40, 40) == rgb(RED) && at(40, 47) == rgb(BLUE));
    sprite(0, 40, 40, 0x0300u, 3u << 9, 1, 0);            /* double size: 16x16 box, sprite centred */
    render();
    CHECK(count(RED) == 32 && count(BLUE) == 32 && at(44, 44) == rgb(RED) && at(40, 40) == 0);
    affine_params(3, 0x80, 0, 0, 0x80);                    /* texture step 1/2: twice as big */
    render();
    CHECK(count(RED) == 128 && count(BLUE) == 128 && at(40, 40) == rgb(RED) && at(55, 55) == rgb(BLUE));
    affine_params(3, 0, -0x100, 0x100, 0);                 /* 90 degrees: rows become columns */
    sprite(0, 40, 40, 0x0100u, 3u << 9, 1, 0);
    render();
    /* rotation about the centre of an even-sized sprite: one texel row falls outside
     * (texture x = 4 - dy reaches 8), as on the hardware: 7 x 8 pixels */
    CHECK(count(RED) == 28 && count(BLUE) == 28);
    CHECK(at(40, 44) == rgb(RED) && at(47, 44) == rgb(BLUE) && at(40, 40) == 0);
    /* attribute bits 12/13 are part of the group number for affine sprites, not flips */
    affine_params(11, 0x100, 0, 0, 0x100);
    sprite(0, 40, 40, 0x0100u, 11u << 9, 1, 0);
    render();
    CHECK(at(40, 40) == rgb(RED) && at(40, 47) == rgb(BLUE));
}

static void test_bitmap_sprites(void) {
    puts("4. bitmap sprites (direct colour, alpha)");
    reset();
    set32(io, 0, DISP_OBJ_1D | 0x40u);   /* bitmap OBJ 1D, 128-byte steps */
    for (int i = 0; i < 64; i++) set16(obj(2 * 128), (uint32_t)i * 2, 0x8000u | BLUE);
    set16(obj(2 * 128), 0, 0x0000);      /* bit 15 clear: transparent */
    sprite(0, 30, 30, 3u << 10, 0, 2 | 15u << 12, 0);
    render();
    CHECK(count(BLUE) == 63 && at(30, 30) == 0 && at(31, 30) == rgb(BLUE));
    sprite(0, 30, 30, 3u << 10, 0, 2, 0);   /* alpha 0: invisible */
    render();
    CHECK(count(BLUE) == 0);
    /* 2D bitmap mapping, 128 dots wide: tile 0x11 = x 16, row 8 */
    set32(io, 0, DISP_OBJ_1D & ~0x10u);
    set16(obj(0x10 * 1 + 0x10 * 0x80), 0, 0x8000u | RED);
    sprite(0, 60, 60, 3u << 10, 0, 0x11 | 15u << 12, 0);
    render();
    CHECK(at(60, 60) == rgb(RED) && count(RED) == 1);
}

static void test_windows(void) {
    puts("5. windows WIN0/WIN1 and the sprite window");
    reset();
    obj_tile4(1, 1);
    sprite(0, 20, 10, 0, 0, 1, 0);
    set32(io, 0, DISP_OBJ_1D | 0x2000u);   /* WIN0 on */
    set16(io, 0x40, 0 << 8 | 24);         /* x 0..23 */
    set16(io, 0x44, 0 << 8 | 192);        /* all lines */
    set16(io, 0x48, 0x10);                /* inside WIN0: OBJ */
    set16(io, 0x4a, 0x00);                /* outside: nothing */
    render();
    CHECK(count(RED) == 32 && at(23, 10) == rgb(RED) && at(24, 10) == 0);
    set16(io, 0x40, 200 << 8 | 22);       /* x1 > x2: wraps, inside = x >= 200 or x < 22 */
    render();
    CHECK(count(RED) == 16 && at(21, 10) == rgb(RED) && at(22, 10) == 0);
    /* sprite window: a mode-2 sprite opens the window where it has pixels */
    set32(io, 0, DISP_OBJ_1D | 0x8000u);
    set16(io, 0x4a, 0x10u << 8);          /* objwin: OBJ visible, outside: nothing */
    sprite(1, 24, 10, 2u << 10, 0, 1, 0); /* window shape, 4 columns overlap */
    render();
    CHECK(count(RED) == 32 && at(24, 10) == rgb(RED) && at(23, 10) == 0);
    /* window bit 5 switches colour effects off: brightness-up only outside the window */
    reset();
    set32(io, 0, 0x10000u | 0x2000u);     /* backdrop only, WIN0 */
    set16(pal, 0, 0);
    set16(io, 0x40, 0 << 8 | 128);
    set16(io, 0x44, 0 << 8 | 192);
    set16(io, 0x48, 0x00);                /* inside: no effects */
    set16(io, 0x4a, 0x20);                /* outside: effects */
    set16(io, 0x50, 0x20 | 2u << 6);      /* brighten the backdrop */
    set16(io, 0x54, 16);
    render();
    CHECK(at(10, 10) == 0 && at(200, 10) == rgb(WHITE));
}

static void test_mosaic(void) {
    puts("6. mosaic");
    reset();
    set32(io, 0, 0x10000u | 0x100u);     /* BG0 */
    set16(pal, 2, GREEN);
    set16(pal, 4, WHITE);
    memset(bg(32), 0x11, 32);            /* tile 1 green */
    memset(bg(64), 0x22, 32);            /* tile 2 white */
    for (uint32_t i = 0; i < 32 * 32; i++) set16(bg(0x800), i * 2, (i % 32) == 0 ? 1 : 2);
    set16(io, 0x08, 1u << 8 | 0x40u);    /* mosaic on */
    set16(io, 0x4c, 15);                 /* 16 pixels wide */
    render();
    CHECK(at(12, 0) == rgb(GREEN) && at(15, 5) == rgb(GREEN) && at(16, 0) == rgb(WHITE));
    set16(io, 0x08, 1u << 8);            /* mosaic off */
    render();
    CHECK(at(12, 0) == rgb(WHITE) && at(7, 0) == rgb(GREEN));
}

static void test_affine_backgrounds(void) {
    puts("7. affine and extended backgrounds");
    reset();
    set16(pal, 6, YELLOW);
    set32(io, 0, 0x10000u | 0x400u | 2u);   /* mode 2, BG2 affine */
    memset(bg(64), 3, 64);                   /* 8-bit tile 1, colour 3 */
    memset(bg(0x800), 1, 16 * 16);           /* 128x128 map: tile 1 */
    set16(io, 0x0c, 1u << 8);                /* BG2CNT: screen base 1, 128x128, no wrap */
    set16(io, 0x20, 0x100);
    set16(io, 0x26, 0x100);
    render();
    CHECK(at(0, 0) == rgb(YELLOW) && at(127, 127) == rgb(YELLOW) && at(128, 10) == 0 && at(10, 128) == 0);
    set32(io, 0x28, 64u << 8);               /* reference point x = 64: shifted left */
    render();
    CHECK(at(63, 10) == rgb(YELLOW) && at(64, 10) == 0);
    set16(io, 0x0c, 1u << 8 | 1u << 13);     /* wrap */
    render();
    CHECK(at(64, 10) == rgb(YELLOW) && at(200, 150) == rgb(YELLOW));
    /* extended BG3, direct-colour bitmap 256x256 at 16 KiB */
    reset();
    set32(io, 0, 0x10000u | 0x800u | 5u);
    set16(io, 0x0e, 0x80u | 0x04u | 1u << 8 | 1u << 14);
    set16(io, 0x30, 0x100);
    set16(io, 0x36, 0x100);
    set16(bg(0x4000), (5u * 256u + 5u) * 2u, 0x8000u | GREEN);
    render();
    CHECK(at(5, 5) == rgb(GREEN) && count(GREEN) == 1);
    /* extended BG3, 256-colour bitmap */
    set16(io, 0x0e, 0x80u | 1u << 8 | 1u << 14);
    set16(pal, 18, BLUE);
    bg(0x4000)[7 * 256 + 3] = 9;
    render();
    CHECK(at(3, 7) == rgb(BLUE));
}

int main(void) {
    test_sprite_placement();
    test_order_and_priority();
    test_affine_sprites();
    test_bitmap_sprites();
    test_windows();
    test_mosaic();
    test_affine_backgrounds();
    if (failures) { printf("%d check(s) failed\n", failures); return 1; }
    puts("OK - 2D renderer (synthetic patterns)");
    return 0;
}
