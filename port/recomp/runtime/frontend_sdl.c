/* Fenster-Frontend mit SDL3.
 *
 * Tastenbelegung (vorläufig, später frei einstellbar):
 *   W A S D      Steuerkreuz (Pfeiltasten gehen auch)
 *   K            A (Mario)          J  B (Luigi)
 *   I            X                  U  Y
 *   Q            L                  E  R
 *   Enter        Start              Rücktaste / rechte Umschalttaste  Select
 *   F11          Vollbild an/aus    Esc  beenden
 *   M            Mikrofon (Pusten)                        (BISR)
 *   Maus links   Stift auf dem unteren Bildschirm         (BISR)
 * Controller (BISR, SDL3-Gamepad, mehrere gleichzeitig, Hot-Plug):
 *   Knöpfe nach Position wie beim DS (rechts = A, unten = B, oben = X, links = Y);
 *   BIS_PAD_LAYOUT=label belegt nach Beschriftung (Xbox: A = A, B = B, X = X, Y = Y).
 *   Steuerkreuz/linker Stick = Steuerkreuz, LB/LT = L, RB/RT = R, Start, Back = Select,
 *   rechter Stick = Stift-Cursor, linker Stick drücken = Mikrofon (Pusten).
 *   BISR 0.2.4: rechter Stick drücken (R3) = Stift-Modus an/aus (virtueller Stift, siehe
 *   input_map.h: linker Stick bewegt, A/LB/RT = berühren, X = schnell tippen, Y = Kreise).
 *   F9 = zweiten Bildschirm (Overlay) zeigen/verbergen, F10 = Bildschirme tauschen,
 *   F8 = FPS-Anzeige an/aus.
 * Das Bild wird ohne Verzerrung skaliert (Balken an den Seiten bei Bedarf).
 */
#include <SDL3/SDL.h>
#include <stdio.h>
#include "frontend.h"
#include "sound.h"
#include "input_map.h"
#include "arm7_spi.h"
#include "diag.h"   /* BISR 0.3.2 */

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioStream *audio;   /* Ton vom Sound-Treiber-Ersatz (sound.c), 32728 Hz Stereo */
static uint64_t next_frame_ns;
static uint64_t fps_t0, fps_frames;

/* BISR: Touch, Controller, Mikrofon */
static HostInput host_in;
static int mouse_touching;            /* Klick begann auf dem unteren Bildschirm */
static Stylus stylus;                 /* BISR: virtual stylus (input_map.c) */
static StylusOptions stylus_opt;
static int cursor_mode;               /* BISR: BIS_CURSOR 0 = auto, 1 = always, 2 = never */
static uint64_t cursor_seen_ns;       /* last time the stylus cursor was moved */
static uint64_t mouse_seen_ns;        /* last mouse movement (shows the overlay in "auto") */
static PadLayout pad_layout = PAD_LAYOUT_POSITION;
#define MAX_PADS 4
static SDL_Gamepad *pads[MAX_PADS];

#define FRAME_NS 16715000ull   /* DS: 59,826 Bilder/s */

/* BISR: fast forward. Tab held (BIS_FF_MODE=hold, default) or toggled (BIS_FF_MODE=toggle)
 * runs the game BIS_FF_SPEED (2..4, default 3) times as fast: frames are paced by the clock
 * instead of the sound card, only every n-th frame is drawn, and the sound of the skipped
 * frames is dropped so audio does not lag behind afterwards. Game logic still runs every
 * frame, so timing inside the game stays exact. */
/* BISR: screen arrangement (BIS_LAYOUT=vertical|horizontal|top|bottom, BIS_SWAP=1,
 * BIS_INTEGER=1 for whole-number scaling). F10 swaps the screens while playing. */
static ScreenLayout screen_layout = SCREEN_VERTICAL;
static int screen_swap, integer_scale;
/* BISR: everything is placed in output pixels by view_compute (input_map.c), for the classic
 * layouts as well as the 16:9 ones. Immersive 16:9 shows the screen the game's main engine
 * draws on (POWCNT1 bit 15) as the big screen and the other one as an overlay. */
static View view;
static ViewOptions vopt;
static int overlay_mode;              /* BIS_OVERLAY 0 = auto, 1 = always, 2 = never */
static int overlay_manual = -1;       /* F9: -1 = follow overlay_mode, 0/1 = forced */
static int main_top = 1, main_top_pending = 1, main_top_frames;
static SDL_Texture *backdrop_tex;     /* 32x24 blurred copy of the main screen */

/* "auto": the secondary screen is shown while the player works with the touch screen
 * (stylus mode on, mouse used in the last 3 s) or while the game listens to the microphone. */
static int overlay_wanted(void) {
    if (overlay_manual >= 0) return overlay_manual;
    if (overlay_mode == 1) return 1;
    if (overlay_mode == 2) return 0;
    uint64_t now = SDL_GetTicksNS();
    return stylus.mode || mouse_touching || arm7_spi_mic_auto_active() ||
           (mouse_seen_ns && now - mouse_seen_ns < 3000000000ull);
}

static void apply_layout(void) {
    int w = 1, h = 1;
    SDL_GetRenderOutputSize(ren, &w, &h);
    vopt.layout = screen_layout;
    vopt.swap = screen_swap;
    vopt.integer = integer_scale;
    vopt.main_is_top = main_top;
    vopt.overlay_visible = overlay_wanted();
    view_compute(&vopt, (float)w, (float)h, &view);
}

/* BISR: the game moves its main engine between the screens; follow it, but only once the
 * new arrangement has lasted 10 frames, so a one-frame switch during a fade does not flicker. */
void frontend_set_main_screen(int engine_a_on_top) {
    engine_a_on_top = engine_a_on_top != 0;
    if (engine_a_on_top == main_top) { main_top_frames = 0; return; }
    if (engine_a_on_top != main_top_pending) { main_top_pending = engine_a_on_top; main_top_frames = 0; }
    if (++main_top_frames >= 10) { main_top = engine_a_on_top; main_top_frames = 0; }
}

static int ff_speed = 3, ff_toggle_mode, ff_toggled, ff_active;
static int vsync_on, show_fps = 1;   /* BISR: BIS_VSYNC, BIS_SHOW_FPS */
static int audio_buffer_frames = 8;  /* BISR: BIS_AUDIO_BUFFER, see frontend_pace */
#define AUDIO_TARGET_BYTES ((uint32_t)(32728 * 4 * audio_buffer_frames / 60))
static uint64_t ff_frame;
/* BISR: statistics for the FPS display */
static uint64_t stat_t0, stat_presents, stat_underruns, stat_frame_ns_sum, stat_last_present_ns;
static uint64_t stat_dropped;          /* BISR 0.2.6: frames of sound dropped (queue far too full) */
/* BISR 0.2.7: run totals for frontend_get_stats (the stat_* above restart every second) */
static FrontendStats totals;
static int audio_primed;               /* sound has been queued once: an empty queue is an underrun */
static int show_hints = 1;           /* BISR: BIS_HINTS, on-screen control hints */
static char stat_text[160];
static char stat_audio[160];         /* BISR 0.2.6: second line of the F8 display (sound) */
/* BISR 0.2.9: save file status (frontend_notice): shown at the bottom of the window */
static char notice_text[400];
static int notice_error;
static uint64_t notice_until_ns;   /* 0 = until replaced */
static int display_hz;
static char audio_error[96];         /* BISR 0.2.6: why there is no sound (F8, game.log) */
static int audio_device_frames, audio_device_rate;   /* device buffer, for the latency estimate */
static int audio_fade_in;            /* BISR 0.2.6: samples left in a fade-in after a gap */
#define AUDIO_FADE_SAMPLES 64        /* ~2 ms at 32728 Hz */

/* Einstellungen vom Launcher (Umgebungsvariablen):
 *   BIS_SCALE=1..4      Fenstergröße als Vielfaches von 256x384 (Standard 2, passt sich dem Bildschirm an)
 *   BIS_FULLSCREEN=1    im Vollbild starten
 *   BIS_FILTER=smooth   weiche statt scharfer Pixel
 *   BIS_MUTE=1          ohne Ton
 *   BIS_VOLUME=0..100   BISR: Lautstaerke in Prozent (Standard 100)
 *   BIS_FF_SPEED=2..4, BIS_FF_MODE=hold|toggle   BISR: Vorspulen mit Tab
 *   BIS_LAYOUT=vertical|horizontal|top|bottom, BIS_SWAP=1, BIS_INTEGER=1   BISR: Anzeige */
static int env_int(const char *name, int def) {
    const char *s = SDL_getenv(name);
    return s && *s ? SDL_atoi(s) : def;
}

int frontend_init(void) {
    /* BISR: per-run state starts fresh (frontend_init runs again after a soft reset) */
    main_top = main_top_pending = 1;
    main_top_frames = 0;
    overlay_manual = -1;
    mouse_touching = 0;
    mouse_seen_ns = cursor_seen_ns = 0;
    stat_text[0] = stat_audio[0] = audio_error[0] = 0;
    audio_device_frames = audio_device_rate = audio_fade_in = 0;
    SDL_memset(&host_in, 0, sizeof host_in);
    SDL_memset(&totals, 0, sizeof totals);   /* BISR 0.2.7 */
    audio_primed = 0;
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 0; }
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) fprintf(stderr, "Controller: %s\n", SDL_GetError());
    {
        const char *layout = SDL_getenv("BIS_PAD_LAYOUT");
        if (layout && SDL_strcasecmp(layout, "label") == 0) pad_layout = PAD_LAYOUT_LABEL;
    }
    if (env_int("BIS_MUTE", 0)) SDL_strlcpy(audio_error, "sound off (setting)", sizeof audio_error);
    else if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_snprintf(audio_error, sizeof audio_error, "no sound: %s", SDL_GetError());
        fprintf(stderr, "[audio] %s\n", audio_error);
    } else {
        SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, 32728 };
        audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (audio) {
            int vol = env_int("BIS_VOLUME", 100);   /* BISR */
            if (vol < 0) vol = 0;
            if (vol > 100) vol = 100;
            SDL_SetAudioStreamGain(audio, (float)vol / 100.0f);
            SDL_ResumeAudioStreamDevice(audio);
            /* BISR 0.2.6: the device's own buffer adds to the delay; SDL resamples 32728 Hz to
             * the device rate with its own resampler. */
            SDL_AudioSpec dev;
            if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(audio), &dev, &audio_device_frames)) {
                audio_device_rate = dev.freq;
                fprintf(stderr, "[audio] device %d Hz, %d frames per buffer\n", dev.freq, audio_device_frames);
            }
        } else {
            SDL_snprintf(audio_error, sizeof audio_error, "no sound: %s", SDL_GetError());
            fprintf(stderr, "[audio] %s\n", audio_error);
        }
    }
    audio_buffer_frames = env_int("BIS_AUDIO_BUFFER", 8);   /* BISR */
    if (audio_buffer_frames < 4) audio_buffer_frames = 4;
    if (audio_buffer_frames > 16) audio_buffer_frames = 16;
    vsync_on = env_int("BIS_VSYNC", 0) != 0;
    show_fps = env_int("BIS_SHOW_FPS", 1) != 0;
    show_hints = env_int("BIS_HINTS", 1) != 0;
    ff_speed = env_int("BIS_FF_SPEED", 3);
    if (ff_speed < 2) ff_speed = 2;
    if (ff_speed > 4) ff_speed = 4;
    {
        const char *m = SDL_getenv("BIS_FF_MODE");
        ff_toggle_mode = m && SDL_strcasecmp(m, "toggle") == 0;
    }
    {
        const char *l = SDL_getenv("BIS_LAYOUT");
        if (l && SDL_strcasecmp(l, "horizontal") == 0) screen_layout = SCREEN_HORIZONTAL;
        else if (l && SDL_strcasecmp(l, "top") == 0) screen_layout = SCREEN_TOP_ONLY;
        else if (l && SDL_strcasecmp(l, "bottom") == 0) screen_layout = SCREEN_BOTTOM_ONLY;
        else if (l && SDL_strcasecmp(l, "immersive") == 0) screen_layout = SCREEN_IMMERSIVE;
        else if (l && SDL_strcasecmp(l, "overlay") == 0) screen_layout = SCREEN_MAIN_OVERLAY;
        screen_swap = env_int("BIS_SWAP", 0) != 0;
        integer_scale = env_int("BIS_INTEGER", 0) != 0;
        /* BISR: overlay options (immersive / overlay layouts) */
        vopt.overlay_size = (float)env_int("BIS_OVERLAY_SIZE", 30) / 100.0f;
        vopt.overlay_opacity = (float)env_int("BIS_OVERLAY_OPACITY", 90) / 100.0f;
        const char *pos = SDL_getenv("BIS_OVERLAY_POS");
        vopt.overlay_pos = OVERLAY_BOTTOM_RIGHT;
        if (pos && SDL_strcasecmp(pos, "bottom-left") == 0) vopt.overlay_pos = OVERLAY_BOTTOM_LEFT;
        if (pos && SDL_strcasecmp(pos, "top-right") == 0) vopt.overlay_pos = OVERLAY_TOP_RIGHT;
        if (pos && SDL_strcasecmp(pos, "top-left") == 0) vopt.overlay_pos = OVERLAY_TOP_LEFT;
        const char *om = SDL_getenv("BIS_OVERLAY");
        if (om && SDL_strcasecmp(om, "always") == 0) overlay_mode = 1;
        if (om && SDL_strcasecmp(om, "never") == 0) overlay_mode = 2;
        vopt.backdrop = env_int("BIS_BACKDROP", 1) != 0;
        /* BISR: virtual stylus options */
        stylus_defaults(&stylus_opt);
        stylus_init(&stylus);
        int sp = env_int("BIS_STYLUS_SPEED", 4);
        stylus_opt.speed = (float)(sp < 1 ? 1 : sp > 12 ? 12 : sp);
        stylus_opt.curve = env_int("BIS_STYLUS_PRECISE", 1) ? 2.0f : 1.0f;
        stylus_opt.assists = env_int("BIS_TOUCH_ASSIST", 1) != 0;
        const char *cm = SDL_getenv("BIS_CURSOR");
        if (cm && SDL_strcasecmp(cm, "always") == 0) cursor_mode = 1;
        if (cm && SDL_strcasecmp(cm, "never") == 0) cursor_mode = 2;
    }
    int scale = env_int("BIS_SCALE", 2);
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    SDL_Rect usable;
    int win_w, win_h;
    view_window_size(screen_layout, scale, &win_w, &win_h);
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable))
        while (scale > 1 && (win_h + 40 > usable.h || win_w > usable.w)) {   /* Titelleiste mitrechnen */
            scale--;
            view_window_size(screen_layout, scale, &win_w, &win_h);
        }
    {   /* BISR: display refresh rate (reported, the game itself always runs at 59.83 Hz) */
        const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
        if (dm && dm->refresh_rate > 0.0f) display_hz = (int)(dm->refresh_rate + 0.5f);
        /* BISR: one DS frame is produced per shown frame. With VSync on a monitor slower
         * than the DS (59.83 Hz, e.g. 50 Hz) the game and its sound would run too slowly and
         * the sound card would run dry every frame (crackling). */
        if (vsync_on && dm && dm->refresh_rate > 1.0f && dm->refresh_rate < 59.5f) {
            fprintf(stderr, "VSync aus: Bildschirm %.2f Hz ist langsamer als der DS (59.83 Hz)\n", (double)dm->refresh_rate);
            vsync_on = 0;
        }
    }
    win = SDL_CreateWindow("Mario & Luigi: Bowser's Inside Story - PC (prototype)", win_w, win_h,
                           SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 0; }
    ren = SDL_CreateRenderer(win, NULL);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 0; }
    SDL_SetRenderVSync(ren, vsync_on ? 1 : 0);   /* BISR: optional VSync (no tearing) */
    apply_layout();   /* BISR */
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, 256, 384);
    if (!tex) { fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError()); return 0; }
    const char *filter = SDL_getenv("BIS_FILTER");
    int smooth = filter && SDL_strcasecmp(filter, "smooth") == 0;
    SDL_SetTextureScaleMode(tex, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);   /* Standard: scharfe Pixel */
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    /* BISR: backdrop = main screen shrunk to 32x24 and drawn large with linear filtering,
     * which blurs it; dimmed with a colour mod. Only shows real game pixels. */
    backdrop_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, 32, 24);
    if (backdrop_tex) {
        SDL_SetTextureScaleMode(backdrop_tex, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureColorMod(backdrop_tex, 90, 90, 90);
    }
    if (env_int("BIS_FULLSCREEN", 0)) SDL_SetWindowFullscreen(win, true);
    next_frame_ns = SDL_GetTicksNS();
    fps_t0 = next_frame_ns;
    stat_t0 = next_frame_ns;
    return 1;
}

/* BISR: 32x24 box-filtered copy of one screen for the backdrop */
static void update_backdrop(const uint32_t *src) {
    void *pixels;
    int pitch;
    if (!backdrop_tex || !SDL_LockTexture(backdrop_tex, NULL, &pixels, &pitch)) return;
    for (int by = 0; by < 24; by++) {
        uint32_t *row = (uint32_t *)((uint8_t *)pixels + by * pitch);
        for (int bx = 0; bx < 32; bx++) {
            uint32_t r = 0, g = 0, b = 0;
            for (int y = 0; y < 8; y += 2)
                for (int x = 0; x < 8; x += 2) {
                    uint32_t c = src[(by * 8 + y) * 256 + bx * 8 + x];
                    r += (c >> 16) & 0xff; g += (c >> 8) & 0xff; b += c & 0xff;
                }
            row[bx] = ((r / 16) << 16) | ((g / 16) << 8) | (b / 16);
        }
    }
    SDL_UnlockTexture(backdrop_tex);
}

/* BISR: each 256x192 screen at its place in the chosen layout (output pixels) */
static void draw_one(int bottom, const ViewRect *r, float alpha) {
    SDL_FRect src = {0, bottom ? 192.0f : 0.0f, 256, 192};
    SDL_FRect dst = {r->x, r->y, r->w, r->h};
    SDL_SetTextureAlphaModFloat(tex, alpha);
    SDL_RenderTexture(ren, tex, &src, &dst);
}

/* thin frame around an overlay so it stands out from the main screen */
static void draw_overlay_frame(const ViewRect *r) {
    SDL_FRect f = {r->x - 1, r->y - 1, r->w + 2, r->h + 2};
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 160);
    SDL_RenderRect(ren, &f);
}

static void draw_text_box(float x, float y, const char *text) {
    float w = (float)SDL_strlen(text) * 8.0f + 8.0f;
    SDL_FRect bg = {x - 4, y - 3, w, 14};
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 170);
    SDL_RenderFillRect(ren, &bg);
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
    SDL_RenderDebugText(ren, x, y, text);
}

/* BISR: hint text, wrapped at double spaces when the window is too narrow for one line */
static void draw_hint(const char *text) {
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(ren, &w, &h);
    int max_chars = (w - 16) / 8;
    if (max_chars < 8) max_chars = 8;
    char line[160];
    float y = 8;
    const char *p = text;
    while (*p) {
        int n = (int)SDL_strlen(p);
        if (n > max_chars) {
            int cut = 0;
            for (int i = 1; i + 1 < n && i <= max_chars; i++)
                if (p[i] == ' ' && p[i + 1] == ' ') cut = i;
            n = cut > 0 ? cut : max_chars;
        }
        if (n > (int)sizeof line - 1) n = (int)sizeof line - 1;
        SDL_memcpy(line, p, (size_t)n);
        line[n] = 0;
        draw_text_box(8, y, line);
        y += 16;
        p += n;
        while (*p == ' ') p++;
    }
}

static void draw_screens(void) {
    apply_layout();
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    if (view.backdrop && backdrop_tex) {
        SDL_FRect b = {view.backdrop_rect.x, view.backdrop_rect.y, view.backdrop_rect.w, view.backdrop_rect.h};
        SDL_RenderTexture(ren, backdrop_tex, NULL, &b);
    }
    int overlay_layout = screen_layout == SCREEN_IMMERSIVE || screen_layout == SCREEN_MAIN_OVERLAY;
    if (view.bottom_drawn_last) {
        if (view.show_top) draw_one(0, &view.top, view.top_alpha);
        if (view.show_bottom) {
            draw_one(1, &view.bottom, view.bottom_alpha);
            if (overlay_layout) draw_overlay_frame(&view.bottom);
        }
    } else {
        if (view.show_bottom) draw_one(1, &view.bottom, view.bottom_alpha);
        if (view.show_top) {
            draw_one(0, &view.top, view.top_alpha);
            if (overlay_layout) draw_overlay_frame(&view.top);
        }
    }
    /* BISR: stylus cursor, drawn in output pixels over the bottom screen */
    uint64_t now = SDL_GetTicksNS();
    int cursor = cursor_mode == 1 || (cursor_mode == 0 && (stylus.mode ||
                 (cursor_seen_ns && now - cursor_seen_ns < 2000000000ull)));
    if (cursor && view.show_bottom && !mouse_touching) {
        float sx = view.bottom.w / 256.0f, sy = view.bottom.h / 192.0f;
        float cx = view.bottom.x + ((float)(int)stylus.x + 0.5f) * sx;
        float cy = view.bottom.y + ((float)(int)stylus.y + 0.5f) * sy;
        float r = 5.0f * (sx > 1.0f ? sx : 1.0f);
        if (host_in.touch_down) SDL_SetRenderDrawColor(ren, 255, 64, 64, 255);
        else SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
        SDL_RenderLine(ren, cx - r, cy, cx + r, cy);
        SDL_RenderLine(ren, cx, cy - r, cx, cy + r);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderLine(ren, cx - r, cy + 1, cx + r, cy + 1);
        SDL_RenderLine(ren, cx + 1, cy - r, cx + 1, cy + r);
    }
    /* BISR: hints and statistics (SDL debug font, 8x8) */
    if (show_hints && stylus.mode)
        draw_hint(stylus_opt.assists ? "STYLUS: L-stick move  A/LB/RT touch  X rapid tap  Y circle  R3 exit"
                                               : "STYLUS: L-stick move  A/LB/RT touch  R3 exit");
    else if (show_hints && arm7_spi_mic_auto_active())
        draw_hint("MICROPHONE: hold M or press L3 to blow");
    if (notice_text[0] && (!notice_until_ns || now < notice_until_ns)) {   /* BISR 0.2.9 */
        int w = 0, h = 0;
        SDL_GetRenderOutputSize(ren, &w, &h);
        int max_chars = (w - 16) / 8;
        char line[400];
        SDL_strlcpy(line, notice_text, sizeof line);
        if (max_chars > 3 && (int)SDL_strlen(line) > max_chars) { line[max_chars - 3] = 0; SDL_strlcat(line, "...", sizeof line); }
        float x = 8, y = (float)h - 16;
        float bw = (float)SDL_strlen(line) * 8.0f + 8.0f;
        SDL_FRect bg = {x - 4, y - 3, bw, 14};
        if (notice_error) SDL_SetRenderDrawColor(ren, 160, 0, 0, 220);
        else SDL_SetRenderDrawColor(ren, 0, 0, 0, 170);
        SDL_RenderFillRect(ren, &bg);
        SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
        SDL_RenderDebugText(ren, x, y, line);
    }
    if (show_fps && stat_text[0]) {
        int w = 0, h = 0;
        SDL_GetRenderOutputSize(ren, &w, &h);
        draw_text_box((float)w - (float)SDL_strlen(stat_text) * 8.0f - 8.0f, 8, stat_text);
        if (stat_audio[0])   /* BISR 0.2.6 */
            draw_text_box((float)w - (float)SDL_strlen(stat_audio) * 8.0f - 8.0f, 24, stat_audio);
    }
}

/* BISR 0.2.6: after a gap in the sound (queue ran dry and was refilled with silence, or samples
 * were dropped) the next samples start at full level next to silence: an audible click. Fade
 * them in over AUDIO_FADE_SAMPLES instead. Only after such a gap; normal output is untouched. */
static void audio_apply_fade(int16_t *buf, int n) {
    for (int i = 0; i < n && audio_fade_in > 0; i++, audio_fade_in--) {
        int k = AUDIO_FADE_SAMPLES - audio_fade_in;   /* 0 .. AUDIO_FADE_SAMPLES-1 */
        buf[i * 2] = (int16_t)(buf[i * 2] * k / AUDIO_FADE_SAMPLES);
        buf[i * 2 + 1] = (int16_t)(buf[i * 2 + 1] * k / AUDIO_FADE_SAMPLES);
    }
}

void frontend_present(const uint32_t *top, const uint32_t *bottom) {
    if (ff_active && (++ff_frame % (uint64_t)ff_speed) != 0) {   /* BISR: skipped while fast forwarding */
        static int16_t drop[4096 * 2];
        sound_take_samples(drop, 4096);
        audio_fade_in = AUDIO_FADE_SAMPLES;   /* BISR 0.2.6: sound resumes after a gap */
        fps_frames++;
        return;
    }
    void *pixels;
    int pitch;
    if (SDL_LockTexture(tex, NULL, &pixels, &pitch)) {
        for (int y = 0; y < 384; y++) {
            const uint32_t *src = y < 192 ? top + y * 256 : bottom + (y - 192) * 256;
            uint32_t *dst = (uint32_t *)((uint8_t *)pixels + y * pitch);
            for (int x = 0; x < 256; x++) dst[x] = src[x] | 0xff000000u;   /* opaque (alpha mod) */
        }
        SDL_UnlockTexture(tex);
    }
    if (view.backdrop) update_backdrop(view.backdrop_from_top ? top : bottom);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    draw_screens();
    SDL_RenderPresent(ren);
    {   /* BISR: statistics */
        uint64_t t = SDL_GetTicksNS();
        if (stat_last_present_ns) stat_frame_ns_sum += t - stat_last_present_ns;
        stat_last_present_ns = t;
        stat_presents++;
        totals.presents++;
    }

    /* Ton dieses Bildes weitergeben. Liegt schon viel in der Warteschlange (Spiel lief
     * schneller als Echtzeit), verwerfen statt die Verzoegerung wachsen zu lassen. */
    {
        static int16_t buf[4096 * 2];
        int n = sound_take_samples(buf, 4096);
        if (ff_active) { n = 0; audio_fade_in = AUDIO_FADE_SAMPLES; }   /* BISR: no sped-up sound while fast forwarding */
        if (audio && n) {
            int queued = SDL_GetAudioStreamQueued(audio);
            /* BISR 0.2.7: the queue is also empty before the very first frame; that is not an
             * underrun (it made every start report one) */
            if (queued == 0 && !audio_primed) {
                int frames = audio_buffer_frames / 2;
                static int16_t lead_in[32728 / 60 * 8 * 2];
                SDL_PutAudioStreamData(audio, lead_in, (int)(32728 / 60) * 4 * frames);
                audio_fade_in = AUDIO_FADE_SAMPLES;
            } else if (queued == 0) {
                stat_underruns++;   /* BISR: counted for the FPS display */
                totals.underruns++;
                diag_audio.underruns++;   /* BISR 0.3.2 */
                DIAG_LIMITED(50, DIAG_DETAILED, DIAG_CPU_SYSTEM, DIAG_SUB_AUDIO, DIAG_SEV_WARN, "AUDIO_UNDERRUN",
                             "queued_bytes=0 buffer_frames=%d note=\"the PC was too slow for a moment\"", audio_buffer_frames);
                /* BISR: the sound ran dry (the PC was too slow for a moment). Restart with
                 * half the cushion of silence, so one slow frame gives one short gap
                 * instead of a crackle on every following frame. */
                static int16_t silence[32728 / 60 * 8 * 2];
                int frames = audio_buffer_frames / 2;
                SDL_PutAudioStreamData(audio, silence, (int)(32728 / 60) * 4 * frames);
                audio_fade_in = AUDIO_FADE_SAMPLES;
            }
            if (queued < (int)AUDIO_TARGET_BYTES * 3) {   /* Notbremse: weit mehr als das Polster */
                audio_apply_fade(buf, n);
                SDL_PutAudioStreamData(audio, buf, n * 4);
                audio_primed = 1;
                totals.samples_queued += (uint64_t)n;
                for (int i = 0; i < n * 2; i++) if (buf[i]) { totals.nonzero_samples++; break; }
            } else {
                stat_dropped++;
                totals.dropped++;
                diag_audio.overruns++;   /* BISR 0.3.2: sound queue far too full, a frame of sound dropped */
                audio_fade_in = AUDIO_FADE_SAMPLES;
            }
        }
    }

    /* Bildrate im Fenstertitel */
    fps_frames++;
    uint64_t now = SDL_GetTicksNS();
    if (now - fps_t0 >= 1000000000ull) {
        double secs = (double)(now - fps_t0) / 1e9;
        double game_hz = (double)fps_frames / secs;
        double render_fps = (double)stat_presents / secs;
        double ms = stat_presents > 1 ? (double)stat_frame_ns_sum / 1e6 / (double)(stat_presents - 1) : 0.0;
        /* BISR: game = emulated DS frames per second (simulation, 59.83 Hz when on time),
         * draw = frames shown, ms = average time between shown frames, underruns = times the
         * sound ran dry in this second, display = refresh rate of the monitor. */
        char hz[24] = "";
        if (display_hz) SDL_snprintf(hz, sizeof hz, "  display %d Hz", display_hz);
        unsigned clips = (unsigned)sound_take_clip_count();   /* BISR 0.2.5 */
        SDL_snprintf(stat_text, sizeof stat_text, "game %.1f Hz  draw %.1f fps  %.1f ms%s%s",
                     game_hz, render_fps, ms, hz, ff_active ? "  FF" : "");
        /* BISR 0.2.6: sound line: queue fill against the "Sound buffer" target, estimated delay
         * (queue + one device buffer), underruns, dropped frames, clipped samples */
        if (audio) {
            int queued = SDL_GetAudioStreamQueued(audio);
            double queue_ms = queued / (32728.0 * 4.0) * 1000.0;
            double dev_ms = audio_device_rate > 0 ? audio_device_frames * 1000.0 / audio_device_rate : 0.0;
            SDL_snprintf(stat_audio, sizeof stat_audio,
                         "sound %.0f ms (%d%% of buffer)  delay ~%.0f ms  underruns %u  dropped %u  clip %u",
                         queue_ms, (int)(queued * 100.0 / AUDIO_TARGET_BYTES), queue_ms + dev_ms,
                         (unsigned)stat_underruns, (unsigned)stat_dropped, clips);
        } else SDL_strlcpy(stat_audio, audio_error[0] ? audio_error : "no sound", sizeof stat_audio);
        /* BISR: sound problems also go to game.log, so a play test report shows their cause */
        if (stat_underruns || clips || stat_dropped)
            fprintf(stderr, "[audio] %u underrun(s), %u dropped frame(s), %u clipped sample(s) in the last second\n",
                    (unsigned)stat_underruns, (unsigned)stat_dropped, clips);
        if (show_fps) {
            char title[200];
            SDL_snprintf(title, sizeof title, "Mario & Luigi: Bowser's Inside Story - PC (prototype) - %.1f fps%s",
                         game_hz, ff_active ? " - fast forward" : "");
            SDL_SetWindowTitle(win, title);
        }
        fps_t0 = now;
        fps_frames = 0;
        stat_presents = 0;
        stat_frame_ns_sum = 0;
        stat_underruns = 0;
        stat_dropped = 0;
    }
}

int frontend_save_screenshot(const char *path) {
    if (!ren) return 0;
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    draw_screens();
    SDL_Surface *shot = SDL_RenderReadPixels(ren, NULL);
    int ok = 0;
    if (shot) {
        ok = SDL_SaveBMP(shot, path);
        SDL_DestroySurface(shot);
    }
    SDL_RenderPresent(ren);
    if (!ok) fprintf(stderr, "Screenshot: %s\n", SDL_GetError());
    return ok;
}

static void pad_added(SDL_JoystickID id) {
    /* BISR 0.2.7: SDL reports controllers that are already connected at start-up too; never
     * open one twice (it would count double and stay "held" in a second slot after unplug) */
    for (int i = 0; i < MAX_PADS; i++) if (pads[i] && SDL_GetGamepadID(pads[i]) == id) return;
    for (int i = 0; i < MAX_PADS; i++) {
        if (pads[i]) continue;
        pads[i] = SDL_OpenGamepad(id);
        if (pads[i]) fprintf(stderr, "Controller verbunden: %s\n", SDL_GetGamepadName(pads[i]));
        return;
    }
}

static void pad_removed(SDL_JoystickID id) {
    for (int i = 0; i < MAX_PADS; i++) {
        if (pads[i] && SDL_GetGamepadID(pads[i]) == id) {
            SDL_CloseGamepad(pads[i]);
            pads[i] = NULL;
            fprintf(stderr, "Controller getrennt\n");
        }
    }
    /* BISR 0.2.7: a slot is free again: take a controller that was connected while all four
     * slots were in use (it got no second "added" event) */
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int k = 0; ids && k < n; k++) if (ids[k] != id) pad_added(ids[k]);
    SDL_free(ids);
}

static void pad_read(SDL_Gamepad *g, PadState *p) {
    static const struct { SDL_GamepadButton b; uint32_t bit; } map[] = {
        { SDL_GAMEPAD_BUTTON_SOUTH, PAD_SOUTH }, { SDL_GAMEPAD_BUTTON_EAST, PAD_EAST },
        { SDL_GAMEPAD_BUTTON_WEST, PAD_WEST }, { SDL_GAMEPAD_BUTTON_NORTH, PAD_NORTH },
        { SDL_GAMEPAD_BUTTON_BACK, PAD_BACK }, { SDL_GAMEPAD_BUTTON_START, PAD_START },
        { SDL_GAMEPAD_BUTTON_LEFT_STICK, PAD_LSTICK }, { SDL_GAMEPAD_BUTTON_RIGHT_STICK, PAD_RSTICK },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, PAD_LSHOULDER }, { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PAD_RSHOULDER },
        { SDL_GAMEPAD_BUTTON_DPAD_UP, PAD_DUP }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, PAD_DDOWN },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, PAD_DLEFT }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PAD_DRIGHT },
    };
    SDL_memset(p, 0, sizeof *p);
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (SDL_GetGamepadButton(g, map[i].b)) p->buttons |= map[i].bit;
    p->lx = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
    p->ly = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
    p->rx = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX);
    p->ry = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY);
    p->lt = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    p->rt = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
}

int frontend_poll(uint16_t *keys, uint16_t *xy) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return 0;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
            if (e.key.scancode == SDL_SCANCODE_ESCAPE) return 0;
            if (e.key.scancode == SDL_SCANCODE_TAB && ff_toggle_mode) ff_toggled = !ff_toggled;
            /* BISR 0.3.2: Ctrl+F10 = diagnostic snapshot (F10 alone swaps the screens, as before) */
            if (e.key.scancode == SDL_SCANCODE_F10 && (e.key.mod & SDL_KMOD_CTRL)) {
                int ok = diag_snapshot("hotkey Ctrl+F10");
                frontend_notice(ok ? "Diagnostic snapshot written (logs\\diagnostic_snapshot.log)"
                                   : "Diagnostic snapshot: no log folder", !ok);
            } else if (e.key.scancode == SDL_SCANCODE_F10) { screen_swap = !screen_swap; apply_layout(); }
            if (e.key.scancode == SDL_SCANCODE_F9) overlay_manual = !overlay_wanted();   /* BISR */
            if (e.key.scancode == SDL_SCANCODE_F8) show_fps = !show_fps;               /* BISR */
            if (e.key.scancode == SDL_SCANCODE_F12) {                                     /* BISR */
                char name[64];
                SDL_snprintf(name, sizeof name, "screenshot_%llu.bmp", (unsigned long long)(SDL_GetTicks() / 1000));
                if (frontend_save_screenshot(name)) fprintf(stderr, "Screenshot gespeichert: %s\n", name);
            }
            if (e.key.scancode == SDL_SCANCODE_F11)
                SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
        }
        if (e.type == SDL_EVENT_GAMEPAD_ADDED) pad_added(e.gdevice.which);
        if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
            pad_removed(e.gdevice.which);
            /* BISR: last controller gone: leave stylus mode, so no touch or overlay is left behind */
            int any = 0;
            for (int i = 0; i < MAX_PADS; i++) any |= pads[i] != NULL;
            if (!any) stylus_init(&stylus);
        }
        /* BISR: focus lost (Alt+Tab) during a mouse drag: the button-up may never arrive */
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) mouse_touching = 0;
        if (e.type == SDL_EVENT_MOUSE_MOTION) mouse_seen_ns = SDL_GetTicksNS();   /* BISR */
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
            float lx, ly;
            int tx, ty;
            /* BISR: no logical presentation any more; this converts window to output pixels */
            SDL_RenderCoordinatesFromWindow(ren, e.button.x, e.button.y, &lx, &ly);
            mouse_seen_ns = SDL_GetTicksNS();
            apply_layout();
            mouse_touching = view_touch(&view, lx, ly, 0, &tx, &ty);
            if (mouse_touching) cursor_seen_ns = 0;
        }
        if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT) mouse_touching = 0;
    }
    const bool *k = SDL_GetKeyboardState(NULL);
    ff_active = ff_toggle_mode ? ff_toggled : k[SDL_SCANCODE_TAB];
    uint16_t pressed = 0;
    if (k[SDL_SCANCODE_K]) pressed |= DS_A;
    if (k[SDL_SCANCODE_J]) pressed |= DS_B;
    if (k[SDL_SCANCODE_BACKSPACE] || k[SDL_SCANCODE_RSHIFT]) pressed |= DS_SELECT;
    if (k[SDL_SCANCODE_RETURN]) pressed |= DS_START;
    if (k[SDL_SCANCODE_D] || k[SDL_SCANCODE_RIGHT]) pressed |= DS_RIGHT;
    if (k[SDL_SCANCODE_A] || k[SDL_SCANCODE_LEFT]) pressed |= DS_LEFT;
    if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP]) pressed |= DS_UP;
    if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN]) pressed |= DS_DOWN;
    if (k[SDL_SCANCODE_E]) pressed |= DS_R;
    if (k[SDL_SCANCODE_Q]) pressed |= DS_L;
    if (k[SDL_SCANCODE_I]) pressed |= DS_X;
    if (k[SDL_SCANCODE_U]) pressed |= DS_Y;

    /* Controller */
    /* BISR: all pads share one stylus. Buttons of the first pad that is in stylus mode
     * are taken by stylus_update; everything else goes on to the DS buttons. */
    int pad_touch = 0, pad_mic = 0, pad_tx = 0, pad_ty = 0;
    PadState merged;
    SDL_memset(&merged, 0, sizeof merged);
    int have_pad = 0;
    for (int i = 0; i < MAX_PADS; i++) {
        if (!pads[i]) continue;
        PadState p;
        pad_read(pads[i], &p);
        if (p.buttons & PAD_LSTICK) pad_mic = 1;
        if (!have_pad) { merged = p; have_pad = 1; continue; }
        /* further pads: buttons combined, the stick with the larger deflection wins */
        merged.buttons |= p.buttons;
#define BISR_MAX_AXIS(a) if ((p.a < 0 ? -p.a : p.a) > (merged.a < 0 ? -merged.a : merged.a)) merged.a = p.a
        BISR_MAX_AXIS(lx); BISR_MAX_AXIS(ly); BISR_MAX_AXIS(rx); BISR_MAX_AXIS(ry);
#undef BISR_MAX_AXIS
        if (p.lt > merged.lt) merged.lt = p.lt;
        if (p.rt > merged.rt) merged.rt = p.rt;
    }
    if (have_pad) {
        stylus_update(&stylus, &merged, &stylus_opt);
        if (stylus.moved || stylus.mode) cursor_seen_ns = SDL_GetTicksNS();
        pad_touch = stylus.touch;
        pad_tx = stylus.tx;
        pad_ty = stylus.ty;
        merged.buttons &= ~(uint32_t)PAD_LSTICK;   /* L3 = microphone, not a DS button */
        pressed |= input_map_gamepad(&merged, pad_layout);
    }
    input_map_to_ds(pressed, keys, xy);

    /* Touch: Maus hat Vorrang, sonst Stick-Cursor */
    SDL_memset(&host_in, 0, sizeof host_in);
    if (mouse_touching) {
        float mx, my, lx, ly;
        SDL_GetMouseState(&mx, &my);
        SDL_RenderCoordinatesFromWindow(ren, mx, my, &lx, &ly);
        /* Ziehen über den Rand hinaus: am Rand festhalten statt loslassen */
        int tx = 0, ty = 0;
        host_in.touch_down = view_touch(&view, lx, ly, 1, &tx, &ty);
        host_in.touch_x = tx;
        host_in.touch_y = ty;
    } else if (pad_touch) {
        host_in.touch_down = 1;
        host_in.touch_x = pad_tx;
        host_in.touch_y = pad_ty;
    }
    host_in.mic_active = k[SDL_SCANCODE_M] || pad_mic;
    return 1;
}

void frontend_host_input(HostInput *out) { *out = host_in; }

/* BISR 0.2.7: run totals and window state, for the ROM-free whole-application test */
void frontend_get_stats(FrontendStats *out) {
    *out = totals;
    out->audio_open = audio != NULL;
    out->layout = (int)screen_layout;
    out->overlay_visible = overlay_wanted();
    out->screen_swap = screen_swap;
    out->show_fps = show_fps;
    out->fullscreen = win && (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
    out->window_w = out->window_h = out->output_w = out->output_h = 0;
    if (win) SDL_GetWindowSize(win, &out->window_w, &out->window_h);
    if (ren) SDL_GetCurrentRenderOutputSize(ren, &out->output_w, &out->output_h);
}

void frontend_shutdown(void) {
    for (int i = 0; i < MAX_PADS; i++) if (pads[i]) { SDL_CloseGamepad(pads[i]); pads[i] = NULL; }
    if (audio) { SDL_DestroyAudioStream(audio); audio = NULL; }
    if (backdrop_tex) { SDL_DestroyTexture(backdrop_tex); backdrop_tex = NULL; }
    if (tex) { SDL_DestroyTexture(tex); tex = NULL; }
    if (ren) { SDL_DestroyRenderer(ren); ren = NULL; }
    if (win) { SDL_DestroyWindow(win); win = NULL; }
    SDL_Quit();
}

void frontend_notice(const char *text, int is_error) {
    SDL_strlcpy(notice_text, text ? text : "", sizeof notice_text);
    notice_error = is_error;
    notice_until_ns = is_error ? 0 : SDL_GetTicksNS() + 3000000000ull;
    if (text && text[0]) fprintf(stderr, "[notice] %s\n", text);
}

const char *frontend_notice_text(int *is_error) {
    if (is_error) *is_error = notice_error;
    return notice_text;
}

void frontend_wait_close(const char *reason) {
    char title[256];
    SDL_snprintf(title, sizeof title, "Stopped: %s  (report in the console or log, close the window to exit)", reason);
    SDL_SetWindowTitle(win, title);
    for (;;) {
        SDL_Event e;
        if (SDL_WaitEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) break;
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE) break;
        }
        SDL_RenderClear(ren);
        draw_screens();
        SDL_RenderPresent(ren);
    }
    SDL_Quit();
}

/* Mit Ton gibt die Soundkarte den Takt vor: weiterrechnen, sobald weniger als ~5 Bilder Ton
 * (≈ 80 ms) warten. Das Polster überbrückt Schwankungen der Rechenzeit; vorher kam pro Bild
 * genau ein Bild Ton ohne Puffer an, jede kleine Verzögerung riss eine Lücke (Knacken). */
/* BISR: the cushion is a setting (BIS_AUDIO_BUFFER = frames, 4..16, default 8 = ~135 ms):
 * more frames = fewer crackles on a slow or busy PC, a little more sound delay. */

void frontend_pace(void) {
    if (ff_active) {   /* BISR: clock pacing at n times the DS frame rate */
        next_frame_ns += FRAME_NS / (uint64_t)ff_speed;
        uint64_t now = SDL_GetTicksNS();
        if (next_frame_ns > now) SDL_DelayNS(next_frame_ns - now);
        else if (now - next_frame_ns > 100000000ull) next_frame_ns = now;
        return;
    }
    if (audio) {
        uint64_t t0 = SDL_GetTicksNS();
        while (SDL_GetAudioStreamQueued(audio) > (int)AUDIO_TARGET_BYTES && SDL_GetTicksNS() - t0 < 100000000ull)
            SDL_DelayNS(500000);
        next_frame_ns = SDL_GetTicksNS();
        return;
    }
    next_frame_ns += FRAME_NS;
    uint64_t now = SDL_GetTicksNS();
    if (next_frame_ns > now) SDL_DelayNS(next_frame_ns - now);
    else if (now - next_frame_ns > 100000000ull) next_frame_ns = now;   /* zu langsam: nicht aufholen */
}
