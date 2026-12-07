/* BISR 0.2.7: ROM-free whole-application test.
 *
 * Builds the complete windowed runtime (boot_test.c with the SDL frontend, sound driver,
 * 2D renderer, ARM7 replacements, save code) exactly as the game build does, but links this
 * synthetic program in place of the recompiled game. It contains no game code or data: its
 * rc_main draws two solid colours, starts a square-wave tone through the sound driver's
 * command interface and then waits for each frame with the BIOS Halt call, as a game's idle
 * loop does. Between frames it drives the program from outside through SDL - virtual
 * controllers, function keys, mouse, window resizing, minimising, fullscreen - and checks
 * what the runtime made of it (the emulated KEYINPUT register, frontend state, sound that
 * reached the audio device, a screenshot). Finally it closes the window like a player and
 * the runtime has to shut down normally.
 *
 * What this shows: start-up (argument handling, loading, ROM file, SDL video/audio/gamepad
 * initialisation), the per-frame path (sound, rendering, presenting, input polling, pacing),
 * input from controllers to the DS registers, display state changes, and clean shutdown.
 * What it cannot show: anything about the real game (it never runs game code).
 *
 * Run by CTest with SDL's offscreen (or dummy) video driver and dummy audio driver.
 * Output: "HARNESS OK ..." on success, "HARNESS FAIL ..." lines otherwise. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "funcs.h"
#include "frontend.h"
#include "sound.h"
#include "input_map.h"
#include "arm7_spi.h"

#define STUB(name) void name(CPU *c) { (void)c; }
STUB(rc_CP_SaveContext)
STUB(rc_CP_RestoreContext)
STUB(rc_OS_RescheduleThread)
STUB(rc_orig_OS_SelectThread)
STUB(rc_orig_func_01ff8d18)
STUB(rc_orig_func_0200ef50)
STUB(rc_orig_func_02017758)
STUB(rc_orig_func_0201793c)
STUB(rc_orig_func_020179a4)
STUB(rc_orig_func_020179d8)
STUB(rc_orig_func_02017a54)
STUB(rc_orig_func_02017a88)
STUB(rc_orig_func_02017b0c)
STUB(rc_orig_func_02017b50)
STUB(rc_orig_func_02017b60)
STUB(rc_orig_func_02017ba4)
STUB(rc_orig_func_02017bec)
STUB(rc_orig_func_0201fc40)
STUB(rc_orig_func_0201fc98)
STUB(rc_orig_func_0201f708)
STUB(rc_orig_func_0201fb68)
STUB(rc_orig_func_ov008_02063b00)
STUB(rc_orig_func_020057ac)
STUB(rc_orig_func_ov004_020cf8d0)
STUB(rc_orig_func_ov004_020cf998)
STUB(rc_orig_func_ov129_02070ff0)
STUB(rc_orig_func_ov129_0206e3f0)
STUB(rc_orig_func_ov008_02063d58)
STUB(rc_orig_func_ov008_020640a0)
STUB(rc_orig_func_ov008_02064198)
STUB(rc_orig_func_ov008_0206457c)
STUB(rc_orig_func_ov008_02064638)
STUB(rc_func_02019a18)
STUB(rc_func_02045cb8)
STUB(rc_func_020471dc)

const RcFuncEntry rc_functable[] = { { 0, 0, 0, 0 } };
const unsigned rc_functable_count = 0;

static int failures;
#define CHECK(c) do { if (!(c)) { printf("HARNESS FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define KEYINPUT 0x04000130u
#define DS_KEY_A 0x0001u
#define DS_KEY_B 0x0002u

static CPU *cpu;
static long frame_no;
static uint64_t last_ns, max_gap_ns, gap_sum_ns;
static long gaps;
static int phase_color;

static void set_colors(int phase) {
    /* backdrop colour of both 2D engines (palette entry 0, BGR555); no background layers */
    wr16(0x05000000u, phase ? 0x001f : 0x7c00);   /* engine A: red / blue */
    wr16(0x05000400u, phase ? 0x7c00 : 0x001f);   /* engine B: the other one */
    phase_color = phase;
}

/* one DS frame: the BIOS Halt call runs the runtime's VBlank (sound, drawing, input, pacing) */
static void next_frame(void) {
    rc_swi(cpu, 0x06);
    frame_no++;
    uint64_t t = SDL_GetTicksNS();
    if (last_ns) {
        uint64_t g = t - last_ns;
        if (g > max_gap_ns) max_gap_ns = g;
        gap_sum_ns += g;
        gaps++;
    }
    last_ns = t;
}

static void frames(int n) { for (int i = 0; i < n; i++) next_frame(); }

static SDL_Window *window(void) {
    SDL_Window **list = SDL_GetWindows(NULL);
    SDL_Window *w = list ? list[0] : NULL;
    SDL_free(list);
    return w;
}

static void key(SDL_Scancode sc) {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.scancode = sc;
    e.key.down = true;
    e.key.windowID = window() ? SDL_GetWindowID(window()) : 0;
    SDL_PushEvent(&e);
    e.type = SDL_EVENT_KEY_UP;
    e.key.down = false;
    SDL_PushEvent(&e);
}

static SDL_Joystick *attach_pad(const char *name) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    d.button_mask = (1u << (SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1)) - 1;
    d.name = name;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    SDL_Joystick *j = id ? SDL_OpenJoystick(id) : NULL;
    if (!j) printf("HARNESS FAIL virtual controller: %s\n", SDL_GetError()), failures++;
    return j;
}

static void detach_pad(SDL_Joystick *j) {
    if (!j) return;
    SDL_JoystickID id = SDL_GetJoystickID(j);
    SDL_CloseJoystick(j);
    SDL_DetachVirtualJoystick(id);
}

static int keyinput_held(uint16_t bit) { return !(rd16(KEYINPUT) & bit); }

/* frames until the KEYINPUT bit reaches `held` (max 10) */
static int frames_until(uint16_t bit, int held) {
    for (int i = 1; i <= 10; i++) {
        next_frame();
        if (keyinput_held(bit) == held) return i;
    }
    return 99;
}

/* starts a square wave (PSG channel 8, duty 50 %) through the driver's command list, the
 * way the game's sound library does; the list lives in synthetic main memory */
static void start_tone(void) {
    const uint32_t list = 0x02300000u;
    uint32_t timer = 0x10000u - 2048u;   /* ~1 kHz with 8 steps per period */
    wr32(list + 0, list + 0x20);
    wr32(list + 4, 15);                  /* SETUP_CHANNEL_PSG */
    wr32(list + 8, 8u | 3u << 8 | timer << 16);
    wr32(list + 12, 64u | 64u << 16);    /* volume 64, divider 0, pan centre */
    wr32(list + 16, 0); wr32(list + 20, 0);
    wr32(list + 0x20, 0);
    wr32(list + 0x24, 12);               /* START_TIMER channel 8 */
    wr32(list + 0x28, 1u << 8);
    wr32(list + 0x2c, 0); wr32(list + 0x30, 0); wr32(list + 0x34, 0);
    sound_command_list(list);
}

static void stop_tone(void) {
    const uint32_t list = 0x02300000u;
    wr32(list + 0, 0);
    wr32(list + 4, 13);                  /* STOP_TIMER channel 8 */
    wr32(list + 8, 1u << 8);
    wr32(list + 12, 0); wr32(list + 16, 0); wr32(list + 20, 0);
    sound_command_list(list);
}

static char dominant(SDL_Surface *s, int x, int y) {
    if (!s || x < 0 || y < 0 || x >= s->w || y >= s->h) return '?';
    Uint8 r, g, b;
    SDL_ReadSurfacePixel(s, x, y, &r, &g, &b, NULL);
    if (r > b + 40 && r > g) return 'r';
    if (b > r + 40 && b > g) return 'b';
    return '?';
}

void rc_main(CPU *c) {
    cpu = c;
    const char *shot = getenv("BISR_HARNESS_SHOT");
    FrontendStats st;

    /* --- start-up: display on, both engines on, engine A on the top screen */
    wr32(0x04000000u, 1u << 16);   /* DISPCNT A: display mode 1 (graphics), no layers */
    wr32(0x04001000u, 1u << 16);   /* DISPCNT B */
    wr16(0x04000304u, 0x8203);     /* POWCNT1: LCDs, 2D A, 2D B, engine A on top */
    set_colors(0);
    frames(5);
    frontend_get_stats(&st);
    CHECK(st.presents >= 4);   /* 0.2.9: a frame is shown at the start of the next one */
    CHECK(window() != NULL);
    printf("harness: started, audio device %s, window %dx%d, output %dx%d\n", st.audio_open ? "open" : "NOT open",
           st.window_w, st.window_h, st.output_w, st.output_h);
    CHECK(st.audio_open);

    /* --- sound: a tone through the driver, mixer, frontend queue and SDL audio stream */
    start_tone();
    uint64_t q0 = st.samples_queued;
    frames(120);
    frontend_get_stats(&st);
    uint64_t queued = st.samples_queued - q0;
    printf("harness: sound: %llu sample pairs queued in 120 frames (expected ~65640), %llu with sound, "
           "%llu underruns, %llu dropped\n", (unsigned long long)queued, (unsigned long long)st.nonzero_samples,
           (unsigned long long)st.underruns, (unsigned long long)st.dropped);
    CHECK(queued > 60000 && queued < 70000);   /* 120 * 32728 / 59.83 = 65642 */
    CHECK(st.nonzero_samples >= 100);
    CHECK(st.dropped == 0);
    stop_tone();
    frames(10);

    /* --- display: the screens follow the game's choice of main engine; then a screenshot */
    set_colors(1);
    frames(3);
    if (shot && !getenv("BIS_LAYOUT")) {   /* pixel check for the default (vertical) layout only */
        SDL_Surface *s = frontend_save_screenshot(shot) ? SDL_LoadBMP(shot) : NULL;
        CHECK(s != NULL);
        if (s) {
            /* default layout (vertical, as BIS_LAYOUT is not set): top half = engine A */
            char top = dominant(s, s->w / 2, s->h / 4), bottom = dominant(s, s->w / 2, s->h * 3 / 4);
            printf("harness: screenshot %dx%d, top '%c', bottom '%c'\n", s->w, s->h, top, bottom);
            CHECK(top == 'r' && bottom == 'b');
            SDL_DestroySurface(s);
        }
    }

    /* --- controllers: A on one pad, B on a second; latency in frames; unplugging */
    SDL_Joystick *p1 = attach_pad("BISR harness pad 1");
    frames(3);
    SDL_SetJoystickVirtualButton(p1, SDL_GAMEPAD_BUTTON_SOUTH, true);   /* position layout: B on the DS */
    SDL_SetJoystickVirtualButton(p1, SDL_GAMEPAD_BUTTON_EAST, true);    /* A on the DS */
    int lat_press = frames_until(DS_KEY_A, 1);
    SDL_SetJoystickVirtualButton(p1, SDL_GAMEPAD_BUTTON_SOUTH, false);
    SDL_SetJoystickVirtualButton(p1, SDL_GAMEPAD_BUTTON_EAST, false);
    int lat_release = frames_until(DS_KEY_A, 0);
    printf("harness: controller: A pressed after %d frame(s), released after %d frame(s)\n", lat_press, lat_release);
    CHECK(lat_press <= 2 && lat_release <= 2);
    SDL_Joystick *p2 = attach_pad("BISR harness pad 2");
    frames(3);
    SDL_SetJoystickVirtualButton(p1, SDL_GAMEPAD_BUTTON_EAST, true);
    SDL_SetJoystickVirtualButton(p2, SDL_GAMEPAD_BUTTON_SOUTH, true);
    frames(2);
    CHECK(keyinput_held(DS_KEY_A) && keyinput_held(DS_KEY_B));   /* both pads count */
    detach_pad(p1);                                             /* unplugged while held */
    frames(3);
    CHECK(!keyinput_held(DS_KEY_A) && keyinput_held(DS_KEY_B));  /* A released, pad 2 still works */
    detach_pad(p2);
    frames(3);
    CHECK((rd16(KEYINPUT) & 0x03ff) == 0x03ff);                  /* nothing left held */

    /* five controllers for four slots: the fifth is used once one of the others is unplugged */
    SDL_Joystick *many[5];
    for (int i = 0; i < 5; i++) { char name[32]; SDL_snprintf(name, sizeof name, "BISR harness pad %d", i + 3); many[i] = attach_pad(name); }
    frames(3);
    SDL_SetJoystickVirtualButton(many[4], SDL_GAMEPAD_BUTTON_EAST, true);
    frames(2);
    CHECK(!keyinput_held(DS_KEY_A));                              /* no slot for the fifth */
    detach_pad(many[0]);
    frames(3);
    printf("harness: fifth controller after one of four was unplugged: A %s\n", keyinput_held(DS_KEY_A) ? "held" : "not seen");
    CHECK(keyinput_held(DS_KEY_A));
    SDL_SetJoystickVirtualButton(many[4], SDL_GAMEPAD_BUTTON_EAST, false);
    for (int i = 1; i < 5; i++) detach_pad(many[i]);
    frames(3);
    CHECK((rd16(KEYINPUT) & 0x03ff) == 0x03ff);

    /* --- function keys: F8 statistics, F10 swap, F9 overlay, F11 fullscreen (twice) */
    frontend_get_stats(&st);
    FrontendStats before = st;
    key(SDL_SCANCODE_F8); key(SDL_SCANCODE_F10); key(SDL_SCANCODE_F9);
    frames(2);
    frontend_get_stats(&st);
    CHECK(st.show_fps != before.show_fps);
    CHECK(st.screen_swap != before.screen_swap);
    CHECK(st.overlay_visible != before.overlay_visible);
    key(SDL_SCANCODE_F8); key(SDL_SCANCODE_F10); key(SDL_SCANCODE_F9);
    frames(2);
    frontend_get_stats(&st);
    CHECK(st.show_fps == before.show_fps && st.screen_swap == before.screen_swap);
    int was_full = st.fullscreen;
    key(SDL_SCANCODE_F11);
    frames(5);
    frontend_get_stats(&st);
    printf("harness: layout %d, F11: fullscreen %d -> %d, output %dx%d\n", st.layout, was_full, st.fullscreen,
           st.output_w, st.output_h);
    CHECK(st.fullscreen != was_full);
    key(SDL_SCANCODE_F11);
    frames(5);
    frontend_get_stats(&st);
    CHECK(st.fullscreen == was_full);
    if (st.fullscreen) { key(SDL_SCANCODE_F11); frames(5); frontend_get_stats(&st); CHECK(!st.fullscreen); }

    /* --- window: resize to several sizes (also tiny), minimise, restore; drawing continues */
    static const int sizes[][2] = { { 320, 240 }, { 1920, 1080 }, { 1, 1 }, { 2560, 1080 }, { 600, 1400 }, { 512, 384 } };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        SDL_SetWindowSize(window(), sizes[i][0], sizes[i][1]);
        SDL_SyncWindow(window());
        uint64_t p = st.presents;
        frames(4);
        frontend_get_stats(&st);
        printf("harness: window %dx%d -> output %dx%d\n", sizes[i][0], sizes[i][1], st.output_w, st.output_h);
        CHECK(st.presents >= p + 4);
    }
    SDL_MinimizeWindow(window());
    frames(5);
    SDL_RestoreWindow(window());
    frames(5);

    /* --- mouse on the bottom screen = touch; released with the button */
    {
        int ww = 0, wh = 0;
        SDL_GetWindowSize(window(), &ww, &wh);
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.down = true;
        e.button.x = ww * 0.5f;
        e.button.y = wh * 0.75f;
        e.button.windowID = SDL_GetWindowID(window());
        SDL_PushEvent(&e);
        frames(1);
        HostInput hi;
        frontend_host_input(&hi);
        frontend_get_stats(&st);
        if (st.layout == SCREEN_VERTICAL)   /* lower half of the window = the touch screen */
            CHECK(hi.touch_down && hi.touch_x >= 0 && hi.touch_x < 256 && hi.touch_y >= 0 && hi.touch_y < 192);
        else if (st.layout == SCREEN_IMMERSIVE)   /* the big screen is the top one (POWCNT1): no touch */
            CHECK(!hi.touch_down);
        printf("harness: click at the centre of the lower half: touch %d at %d,%d\n", hi.touch_down, hi.touch_x, hi.touch_y);
        e.type = SDL_EVENT_MOUSE_BUTTON_UP;
        e.button.down = false;
        SDL_PushEvent(&e);
        frames(1);
        frontend_host_input(&hi);
        CHECK(!hi.touch_down);
    }

    /* --- BISR 0.3.1: line-timed DMA (HBlank = start mode 2, start of display = 3). Before,
     * these never ran and the channel stayed enabled for good. Halt jumps to line 192; the
     * frame in between has (DMA channel 2) HBlanks on lines 0-191; start-of-display transfers run on
     * lines 2-193 and stop at line 194 (melonDS GPU.cpp). */
    {
        const uint32_t tab = 0x02310000u, dst = 0x02311000u;
        for (uint32_t i = 0; i < 400; i++) wr16(tab + 2 * i, 0x1000 + i);
        /* one-shot HBlank DMA, 1 halfword: runs once, then the channel is off */
        wr32(dst, 0);
        wr32(0x040000c8u, tab); wr32(0x040000ccu, dst);
        wr32(0x040000d0u, 0x80000000u | 2u << 27 | 1);
        CHECK(rd16(dst) == 0);                 /* not before the next HBlank */
        frames(1);
        CHECK(rd16(dst) == 0x1000);
        CHECK(!(rd32(0x040000d0u) & 0x80000000u));
        /* repeating HBlank DMA, destination reloaded: one transfer per visible line */
        wr32(0x040000c8u, tab); wr32(0x040000ccu, dst);
        wr32(0x040000d0u, 0x80000000u | 2u << 27 | 1u << 25 | 3u << 21 | 1);
        frames(1);
        printf("harness: HBlank DMA: last value %04x after one frame (expected 10bf)\n", rd16(dst));
        CHECK(rd16(dst) == 0x1000 + 191);
        CHECK(rd32(0x040000d0u) & 0x80000000u);   /* repeat: stays on */
        wr32(0x040000d0u, 0);
        /* start-of-display DMA with repeat, enabled in VBlank (line 192): one transfer on
         * line 193, then line 194 switches it off (melonDS GPU.cpp StartScanline) */
        wr32(0x040000c8u, tab + 0x100); wr32(0x040000ccu, dst);
        wr32(0x040000d0u, 0x80000000u | 3u << 27 | 1u << 25 | 3u << 21 | 1);
        frames(1);
        printf("harness: start-of-display DMA: value %04x, enable %u (expected 1080, 0)\n", rd16(dst),
               (unsigned)(rd32(0x040000d0u) >> 31));
        CHECK(rd16(dst) == 0x1080);
        CHECK(!(rd32(0x040000d0u) & 0x80000000u));
    }

    /* --- BISR 0.3.4: VCount interrupt while the program only waits. After a VBlank the line
     * counter stands on 192; the runtime computed "0 lines to the next VBlank" there and
     * never jumped to the programmed VCount line, so the VCount interrupt never came while
     * all threads waited. The game's waitFrameSync (field exit fade after the Save Album)
     * waits for exactly that interrupt and froze. Here: match line 100, VCount interrupt
     * enabled in DISPSTAT and IE, then wait for an interrupt from line 192 the way the
     * game's idle thread does (OS_Halt = CP15 c7,c0,4 "wait for interrupt"; BIOS Halt above
     * always runs a whole frame): the first wait must end on line 100 with the VCount bit in
     * IF, the one after that at the VBlank (line 192). */
    {
        frames(1);                                   /* stands on line 192 now */
        CHECK(rd16(0x04000006u) == 192);
        uint16_t keep_stat = rd16(0x04000004u);
        uint32_t keep_ie = rd32(0x04000210u), keep_ime = rd32(0x04000208u);
        wr16(0x04000004u, (uint16_t)((100u << 8) | 0x20));   /* VCount line 100, IRQ enable */
        wr32(0x04000210u, 1u | 4u);                  /* IE: VBlank, VCount */
        wr32(0x04000208u, 1);
        wr32(0x04000214u, 0xffffffffu);              /* acknowledge everything in IF */
        rc_mcr(cpu, 0, 7, 0, 4, 0);                  /* OS_Halt: wait for interrupt */
        unsigned line1 = rd16(0x04000006u), if1 = rd32(0x04000214u);
        wr32(0x04000214u, 0xffffffffu);
        rc_mcr(cpu, 0, 7, 0, 4, 0);
        unsigned line2 = rd16(0x04000006u), if2 = rd32(0x04000214u);
        printf("harness: VCount wait: OS_Halt from line 192 -> line %u (IF %03x), then line %u (IF %03x); expected 100 (4), 192 (1)\n",
               line1, if1 & 0x1ff, line2, if2 & 0x1ff);
        CHECK(line1 == 100 && (if1 & 4));
        CHECK(line2 == 192 && (if2 & 1));
        wr16(0x04000004u, keep_stat);
        wr32(0x04000210u, keep_ie);
        wr32(0x04000208u, keep_ime);
        wr32(0x04000214u, 0xffffffffu);
        frames(1);
    }

    /* --- a longer stretch: frame pacing must hold */
    start_tone();
    frames(300);
    stop_tone();
    frontend_get_stats(&st);
    double avg = gaps ? (double)gap_sum_ns / gaps / 1e6 : 0;
    printf("harness: %ld frames, average %.2f ms per frame, longest %.1f ms, %llu underruns, %llu dropped\n",
           frame_no, avg, max_gap_ns / 1e6, (unsigned long long)st.underruns, (unsigned long long)st.dropped);
    CHECK(max_gap_ns < 1000000000ull);   /* no frame stalls for a second (also under sanitizers) */

    if (failures) printf("HARNESS FAIL: %d check(s) failed\n", failures);
    else printf("HARNESS OK - start-up, sound, display, controllers, keys, window, touch, %ld frames\n", frame_no);
    fflush(stdout);

    /* --- the player closes the window: the runtime must stop and exit normally */
    SDL_Event q;
    SDL_zero(q);
    q.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&q);
    for (;;) next_frame();   /* frontend_poll sees the quit and stops the program */
}
