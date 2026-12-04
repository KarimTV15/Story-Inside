/* BISR: integration test of the SDL frontend (frontend_sdl.c) without a ROM and without a
 * window on screen: SDL's offscreen video driver, a software renderer and an SDL virtual
 * gamepad. The gamepad goes through the same code path as a real controller
 * (SDL gamepad -> pad_read -> stylus_update -> input_map_gamepad / HostInput).
 *
 * The screens are synthetic test patterns (red-dominant top, blue-dominant bottom), never
 * game graphics. Screenshots of every layout are written to the directory given as argv[1].
 *
 * What this proves: controller buttons, the virtual stylus (mode, move, press, release, drag),
 * that touching never changes directional input (the 0.2.2 "Up" bug), the overlay logic, and
 * that every layout draws the screens where view_compute says. It does not run the game. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "frontend.h"
#include "input_map.h"
#include "arm7_spi.h"

/* stand-ins for the parts of the runtime the frontend asks (sound, ARM7 microphone state) */
int sound_take_samples(int16_t *out, int max) { (void)out; (void)max; return 0; }
uint32_t sound_take_clip_count(void) { return 0; }
static int mic_sampling;
int arm7_spi_mic_auto_active(void) { return mic_sampling; }

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static uint32_t top[256 * 192], bottom[256 * 192];
static const char *outdir = ".";
static SDL_Joystick *vjoy;

static void make_patterns(void) {
    for (int y = 0; y < 192; y++)
        for (int x = 0; x < 256; x++) {
            int grid = (x % 32 == 0) || (y % 32 == 0);
            top[y * 256 + x] = grid ? 0xffffffu : (0xd0u << 16) | ((uint32_t)(x / 3) << 8) | (uint32_t)(y / 3);
            int check = ((x / 16) + (y / 16)) & 1;
            bottom[y * 256 + x] = grid ? 0xffffffu : ((uint32_t)(x / 4) << 16) | ((check ? 0x60u : 0x30u) << 8) | 0xd0u;
        }
}

static void attach_pad(void) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;   /* SOUTH .. DPAD_RIGHT, index = enum */
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    d.button_mask = (1u << (SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1)) - 1;
    d.name = "BISR virtual test pad";
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    if (!id) { fprintf(stderr, "virtual joystick: %s\n", SDL_GetError()); exit(2); }
    vjoy = SDL_OpenJoystick(id);
    if (!vjoy) { fprintf(stderr, "open virtual joystick: %s\n", SDL_GetError()); exit(2); }
}

static void button(SDL_GamepadButton b, int down) { SDL_SetJoystickVirtualButton(vjoy, b, down); }
static void axis(SDL_GamepadAxis a, int v) { SDL_SetJoystickVirtualAxis(vjoy, a, (Sint16)v); }

typedef struct { uint16_t keys, xy; HostInput in; } Frame;

static Frame frame(void) {
    Frame f;
    f.keys = 0x03ff; f.xy = 0x0c00;
    CHECK(frontend_poll(&f.keys, &f.xy));
    frontend_host_input(&f.in);
    frontend_present(top, bottom);
    return f;
}

/* both the C environment and SDL's copy (SDL_getenv reads the latter) */
static void setenv_both(const char *name, const char *value) {
    SDL_setenv_unsafe(name, value, 1);
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(), name, value, true);
}

static int held(const Frame *f, uint16_t ds) { return !(f->keys & ds); }   /* active-low */

static void start(const char *layout, const char *overlay) {
    setenv_both("BIS_LAYOUT", layout);
    setenv_both("BIS_OVERLAY", overlay);
    if (!frontend_init()) { fprintf(stderr, "frontend_init failed\n"); exit(2); }
    attach_pad();
    for (int i = 0; i < 3; i++) frame();   /* GAMEPAD_ADDED is handled in frontend_poll */
}

static void stop(void) {
    if (vjoy) { SDL_CloseJoystick(vjoy); vjoy = NULL; }
    frontend_shutdown();
}

/* dominant colour channel of a pixel of a saved screenshot: 'r', 'b' or '?' */
static char dominant(SDL_Surface *s, float fx, float fy) {
    int x = (int)fx, y = (int)fy;
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return '?';
    Uint8 r, g, b;
    SDL_ReadSurfacePixel(s, x, y, &r, &g, &b, NULL);
    if (r > b + 40 && r > g) return 'r';
    if (b > r + 40 && b > g) return 'b';
    return '?';
}

static SDL_Surface *shot(const char *name) {
    char path[512];
    SDL_snprintf(path, sizeof path, "%s/%s", outdir, name);
    CHECK(frontend_save_screenshot(path));
    SDL_Surface *s = SDL_LoadBMP(path);
    CHECK(s != NULL);
    return s;
}

/* checks that the screens appear where view_compute puts them for this output size */
static void check_layout(SDL_Surface *s, ScreenLayout layout, int overlay_visible) {
    int before = failures;
    ViewOptions o;
    memset(&o, 0, sizeof o);
    o.layout = layout;
    o.main_is_top = 1;
    o.overlay_size = 0.30f;
    o.overlay_opacity = 1.0f;   /* opacity set to 100 below, so colours are exact */
    o.overlay_visible = overlay_visible;
    o.backdrop = 1;
    View v;
    view_compute(&o, (float)s->w, (float)s->h, &v);
    if (v.show_top) CHECK(dominant(s, v.top.x + v.top.w * 0.4f, v.top.y + v.top.h * 0.4f) == 'r');
    if (v.show_bottom) CHECK(dominant(s, v.bottom.x + v.bottom.w * 0.4f, v.bottom.y + v.bottom.h * 0.4f) == 'b');
    if (v.backdrop && v.top.x > 4) CHECK(dominant(s, v.top.x / 2, s->h / 2.0f) == 'r');   /* blurred top screen */
    if (failures != before)
        fprintf(stderr, "  in layout %d (%dx%d, overlay %d)\n", (int)layout, s->w, s->h, overlay_visible);
}

static void test_controller_and_stylus(void) {
    start("vertical", "auto");
    Frame f = frame();
    CHECK(!held(&f, DS_UP) && !f.in.touch_down);

    /* D-pad Up reaches the game; nothing in the X/Y word below bit 10 */
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, 1);
    f = frame();
    CHECK(held(&f, DS_UP));
    CHECK((input_map_xy_buffer(f.xy) & 0x03ff) == 0);
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, 0);
    f = frame();
    CHECK(!held(&f, DS_UP));

    /* left stick up = Up while not in stylus mode */
    axis(SDL_GAMEPAD_AXIS_LEFTY, -32000);
    f = frame();
    CHECK(held(&f, DS_UP));
    axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    f = frame();
    CHECK(!held(&f, DS_UP));

    /* R3: stylus mode on (edge triggered) */
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 1); frame();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0); f = frame();
    CHECK(!f.in.touch_down);

    /* in stylus mode the left stick moves the cursor and does not walk */
    axis(SDL_GAMEPAD_AXIS_LEFTX, 32767);
    for (int i = 0; i < 10; i++) f = frame();
    CHECK(!held(&f, DS_RIGHT));
    axis(SDL_GAMEPAD_AXIS_LEFTX, 0);

    /* A (south) touches; it does not also press a DS button */
    button(SDL_GAMEPAD_BUTTON_SOUTH, 1);
    f = frame();
    CHECK(f.in.touch_down);
    CHECK(f.in.touch_x > 128 && f.in.touch_x <= 255 && f.in.touch_y >= 0 && f.in.touch_y < 192);
    CHECK(!held(&f, DS_A) && !held(&f, DS_B));
    int x0 = f.in.touch_x;

    /* drag: moving while held keeps touching and moves the point */
    axis(SDL_GAMEPAD_AXIS_LEFTX, -32767);
    for (int i = 0; i < 5; i++) f = frame();
    CHECK(f.in.touch_down && f.in.touch_x < x0);
    axis(SDL_GAMEPAD_AXIS_LEFTX, 0);

    /* the D-pad still works while the stylus touches (the 0.2.2 "Up" bug must not return) */
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, 1);
    f = frame();
    CHECK(f.in.touch_down && held(&f, DS_UP));
    CHECK((input_map_xy_buffer(f.xy) & 0x03ff) == 0);
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, 0);

    /* release */
    button(SDL_GAMEPAD_BUTTON_SOUTH, 0);
    f = frame();
    CHECK(!f.in.touch_down && !held(&f, DS_UP));

    /* rapid tap (X / west): alternating down and up */
    button(SDL_GAMEPAD_BUTTON_WEST, 1);
    int downs = 0, ups = 0;
    for (int i = 0; i < 24; i++) { f = frame(); if (f.in.touch_down) downs++; else ups++; }
    CHECK(downs > 4 && ups > 4);
    CHECK((f.xy & 0x0c00) == 0x0c00);   /* X/Y (XY word, active-low) not pressed */
    button(SDL_GAMEPAD_BUTTON_WEST, 0);
    f = frame();
    CHECK(!f.in.touch_down);

    /* circle (Y / north): touching all the time, the point goes round */
    button(SDL_GAMEPAD_BUTTON_NORTH, 1);
    int minx = 999, maxx = -1, miny = 999, maxy = -1, always = 1;
    for (int i = 0; i < 30; i++) {
        f = frame();
        if (!f.in.touch_down) always = 0;
        if (f.in.touch_x < minx) minx = f.in.touch_x;
        if (f.in.touch_x > maxx) maxx = f.in.touch_x;
        if (f.in.touch_y < miny) miny = f.in.touch_y;
        if (f.in.touch_y > maxy) maxy = f.in.touch_y;
    }
    CHECK(always && maxx - minx > 30 && maxy - miny > 30);
    button(SDL_GAMEPAD_BUTTON_NORTH, 0);
    f = frame();

    /* screenshot with the stylus cursor and hint, then stylus mode off again */
    SDL_Surface *s = shot("controller_stylus_vertical.bmp");
    if (s) SDL_DestroySurface(s);
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 1); frame();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0); frame();
    button(SDL_GAMEPAD_BUTTON_SOUTH, 1);
    f = frame();
    CHECK(!f.in.touch_down);   /* A is a DS button again */
    CHECK(held(&f, DS_B));     /* position layout: south = DS B */
    button(SDL_GAMEPAD_BUTTON_SOUTH, 0);
    frame();
    stop();
}

/* focus loss during a mouse drag and unplugging the controller must not leave a touch */
static void test_release_on_focus_loss_and_unplug(void) {
    start("vertical", "auto");
    /* vertical 256x384 at scale 1 in the offscreen driver: bottom screen starts at y = 192 */
    SDL_Window **list = SDL_GetWindows(NULL);
    SDL_Window *w = list ? list[0] : NULL;
    SDL_free(list);
    CHECK(w != NULL);
    int ww = 0, wh = 0;
    if (w) SDL_GetWindowSize(w, &ww, &wh);
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = true;
    e.button.x = ww * 0.5f;
    e.button.y = wh * 0.75f;
    e.button.windowID = w ? SDL_GetWindowID(w) : 0;
    SDL_PushEvent(&e);
    Frame f = frame();
    CHECK(f.in.touch_down);
    SDL_zero(e);
    e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    e.window.windowID = w ? SDL_GetWindowID(w) : 0;
    SDL_PushEvent(&e);
    f = frame();
    CHECK(!f.in.touch_down);

    /* stylus mode on and touching, then the controller is unplugged */
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 1); frame();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0); frame();
    button(SDL_GAMEPAD_BUTTON_SOUTH, 1);
    f = frame();
    CHECK(f.in.touch_down);
    SDL_JoystickID id = SDL_GetJoystickID(vjoy);
    SDL_CloseJoystick(vjoy);
    vjoy = NULL;
    SDL_DetachVirtualJoystick(id);
    for (int i = 0; i < 3; i++) f = frame();
    CHECK(!f.in.touch_down);
    /* plugged in again: stylus mode is off, A is a DS button */
    attach_pad();
    for (int i = 0; i < 3; i++) frame();
    button(SDL_GAMEPAD_BUTTON_SOUTH, 1);
    f = frame();
    CHECK(!f.in.touch_down && held(&f, DS_B));
    button(SDL_GAMEPAD_BUTTON_SOUTH, 0);
    stop();
}

static void test_layouts(void) {
    static const struct { const char *env, *file; ScreenLayout layout; } L[] = {
        { "vertical", "layout_original_ds.bmp", SCREEN_VERTICAL },
        { "horizontal", "layout_side_by_side.bmp", SCREEN_HORIZONTAL },
        { "top", "layout_main_screen_only.bmp", SCREEN_TOP_ONLY },
        { "overlay", "layout_main_plus_overlay.bmp", SCREEN_MAIN_OVERLAY },
        { "immersive", "layout_immersive_16x9.bmp", SCREEN_IMMERSIVE },
    };
    setenv_both("BIS_OVERLAY_OPACITY", "100");
    for (unsigned i = 0; i < sizeof L / sizeof L[0]; i++) {
        start(L[i].env, "auto");
        SDL_Surface *s = shot(L[i].file);
        if (s) {
            if (L[i].layout == SCREEN_IMMERSIVE) CHECK(s->w * 9 == s->h * 16);   /* 16:9 window */
            check_layout(s, L[i].layout, 0);
            SDL_DestroySurface(s);
        }
        stop();
    }

    /* immersive: the overlay appears automatically in stylus mode */
    start("immersive", "auto");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 1); frame();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0); frame();
    SDL_Surface *s = shot("layout_immersive_16x9_overlay_stylus.bmp");
    if (s) { check_layout(s, SCREEN_IMMERSIVE, 1); SDL_DestroySurface(s); }
    stop();

    /* immersive with the bottom screen as the main screen (the game moved its main engine) */
    start("immersive", "always");
    for (int i = 0; i < 12; i++) { frontend_set_main_screen(0); frame(); }
    /* a single frame on the other screen does not flip the layout (hysteresis) */
    frontend_set_main_screen(1); frame();
    frontend_set_main_screen(0); frame();
    s = shot("layout_immersive_16x9_bottom_main.bmp");
    if (s) {
        ViewOptions o;
        memset(&o, 0, sizeof o);
        o.layout = SCREEN_IMMERSIVE; o.main_is_top = 0; o.overlay_size = 0.30f; o.overlay_opacity = 1.0f;
        o.overlay_visible = 1; o.backdrop = 1;
        View v;
        view_compute(&o, (float)s->w, (float)s->h, &v);
        CHECK(v.bottom.w > v.top.w);
        CHECK(dominant(s, v.bottom.x + v.bottom.w * 0.3f, v.bottom.y + v.bottom.h * 0.3f) == 'b');
        CHECK(dominant(s, v.top.x + v.top.w * 0.4f, v.top.y + v.top.h * 0.4f) == 'r');
        SDL_DestroySurface(s);
    }
    stop();

    /* fullscreen */
    setenv_both("BIS_FULLSCREEN", "1");
    start("immersive", "always");
    s = shot("layout_immersive_16x9_fullscreen.bmp");
    if (s) { check_layout(s, SCREEN_IMMERSIVE, 1); SDL_DestroySurface(s); }
    stop();
    setenv_both("BIS_FULLSCREEN", "0");
}

/* BISR 0.2.9: a save error is drawn as a red line at the bottom of the window and stays;
 * a "written" message replaces it */
static void test_save_notice(void) {
    start("vertical", "auto");
    frontend_notice("SAVE FILE NOT WRITTEN: test", 1);
    int err = 0;
    CHECK(strstr(frontend_notice_text(&err), "NOT WRITTEN") != NULL && err == 1);
    for (int i = 0; i < 3; i++) frame();
    SDL_Surface *s = shot("save_error_notice.bmp");
    if (s) { CHECK(dominant(s, 5, (float)s->h - 12) == 'r'); SDL_DestroySurface(s); }
    frontend_notice("Save file written (test)", 0);
    CHECK(strstr(frontend_notice_text(&err), "written") != NULL && err == 0);
    frame();
    s = shot("save_ok_notice.bmp");
    if (s) { CHECK(dominant(s, 5, (float)s->h - 12) != 'r'); SDL_DestroySurface(s); }
    stop();
}

int main(int argc, char **argv) {
    if (argc > 1) outdir = argv[1];
    /* On macOS SDL 3 asks for OpenGL for every window except on the "dummy" driver, and the
     * CI machines cannot provide it to the offscreen driver; dummy behaves the same here. */
#ifdef __APPLE__
    const char *video = "dummy";
#else
    const char *video = "offscreen";
#endif
    if (getenv("BISR_TEST_VIDEO")) video = getenv("BISR_TEST_VIDEO");
    setenv_both("SDL_VIDEO_DRIVER", video);
    setenv_both("SDL_RENDER_DRIVER", "software");
    setenv_both("BIS_MUTE", "1");
    setenv_both("BIS_SCALE", "2");
    setenv_both("BIS_SHOW_FPS", "1");
    make_patterns();
    test_controller_and_stylus();
    test_release_on_focus_loss_and_unplug();
    test_layouts();
    test_save_notice();
    if (failures) { fprintf(stderr, "%d check(s) failed\n", failures); return 1; }
    printf("OK - frontend (offscreen, virtual gamepad): controller, stylus, layouts, save notice\n");
    return 0;
}
