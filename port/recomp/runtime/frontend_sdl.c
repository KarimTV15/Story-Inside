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
 *   rechter Stick = Stift-Cursor, rechter Stick drücken = Stift auf den Bildschirm,
 *   linker Stick drücken = Mikrofon (Pusten).
 * Das Bild wird ohne Verzerrung skaliert (Balken an den Seiten bei Bedarf).
 */
#include <SDL3/SDL.h>
#include <stdio.h>
#include "frontend.h"
#include "sound.h"
#include "input_map.h"
#include "arm7_spi.h"

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioStream *audio;   /* Ton vom Sound-Treiber-Ersatz (sound.c), 32728 Hz Stereo */
static uint64_t next_frame_ns;
static uint64_t fps_t0, fps_frames;

/* BISR: Touch, Controller, Mikrofon */
static HostInput host_in;
static int mouse_touching;            /* Klick begann auf dem unteren Bildschirm */
static float cursor_x = 128, cursor_y = 96;
static int cursor_visible;            /* Stick-Cursor zuletzt benutzt */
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
static ScreenGeometry geo;

static void apply_layout(void) {
    screen_geometry(screen_layout, screen_swap, &geo);
    SDL_SetRenderLogicalPresentation(ren, geo.w, geo.h,
                                     integer_scale ? SDL_LOGICAL_PRESENTATION_INTEGER_SCALE
                                                   : SDL_LOGICAL_PRESENTATION_LETTERBOX);
}

static int ff_speed = 3, ff_toggle_mode, ff_toggled, ff_active;
static int vsync_on, show_fps = 1;   /* BISR: BIS_VSYNC, BIS_SHOW_FPS */
static int audio_buffer_frames = 8;  /* BISR: BIS_AUDIO_BUFFER, see frontend_pace */
#define AUDIO_TARGET_BYTES ((uint32_t)(32728 * 4 * audio_buffer_frames / 60))
static uint64_t ff_frame;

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
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 0; }
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) fprintf(stderr, "Controller: %s\n", SDL_GetError());
    {
        const char *layout = SDL_getenv("BIS_PAD_LAYOUT");
        if (layout && SDL_strcasecmp(layout, "label") == 0) pad_layout = PAD_LAYOUT_LABEL;
    }
    if (!env_int("BIS_MUTE", 0) && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, 32728 };
        audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (audio) {
            int vol = env_int("BIS_VOLUME", 100);   /* BISR */
            if (vol < 0) vol = 0;
            if (vol > 100) vol = 100;
            SDL_SetAudioStreamGain(audio, (float)vol / 100.0f);
            SDL_ResumeAudioStreamDevice(audio);
        }
        else fprintf(stderr, "Ton: %s\n", SDL_GetError());
    }
    audio_buffer_frames = env_int("BIS_AUDIO_BUFFER", 8);   /* BISR */
    if (audio_buffer_frames < 4) audio_buffer_frames = 4;
    if (audio_buffer_frames > 16) audio_buffer_frames = 16;
    vsync_on = env_int("BIS_VSYNC", 0) != 0;
    show_fps = env_int("BIS_SHOW_FPS", 1) != 0;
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
        screen_swap = env_int("BIS_SWAP", 0) != 0;
        integer_scale = env_int("BIS_INTEGER", 0) != 0;
        screen_geometry(screen_layout, screen_swap, &geo);
    }
    int scale = env_int("BIS_SCALE", 2);
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable))
        while (scale > 1 && (geo.h * scale + 40 > usable.h || geo.w * scale > usable.w)) scale--;   /* Titelleiste mitrechnen */
    win = SDL_CreateWindow("Mario & Luigi: Bowser's Inside Story - PC (prototype)", geo.w * scale, geo.h * scale, SDL_WINDOW_RESIZABLE);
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
    if (env_int("BIS_FULLSCREEN", 0)) SDL_SetWindowFullscreen(win, true);
    next_frame_ns = SDL_GetTicksNS();
    fps_t0 = next_frame_ns;
    return 1;
}

/* BISR: each 256x192 screen at its place in the chosen layout */
static void draw_screens(void) {
    SDL_FRect src_top = {0, 0, 256, 192}, src_bot = {0, 192, 256, 192};
    SDL_FRect dst_top = {(float)geo.top_x, (float)geo.top_y, 256, 192};
    SDL_FRect dst_bot = {(float)geo.bot_x, (float)geo.bot_y, 256, 192};
    if (geo.show_top) SDL_RenderTexture(ren, tex, &src_top, &dst_top);
    if (geo.show_bottom) SDL_RenderTexture(ren, tex, &src_bot, &dst_bot);
}

void frontend_present(const uint32_t *top, const uint32_t *bottom) {
    if (ff_active && (++ff_frame % (uint64_t)ff_speed) != 0) {   /* BISR: skipped while fast forwarding */
        static int16_t drop[4096 * 2];
        sound_take_samples(drop, 4096);
        fps_frames++;
        return;
    }
    void *pixels;
    int pitch;
    if (SDL_LockTexture(tex, NULL, &pixels, &pitch)) {
        for (int y = 0; y < 384; y++) {
            const uint32_t *src = y < 192 ? top + y * 256 : bottom + (y - 192) * 256;
            SDL_memcpy((uint8_t *)pixels + y * pitch, src, 256 * 4);
        }
        if (cursor_visible) {   /* BISR: Stift-Cursor (Stick) als kleines Kreuz */
            int cx = (int)cursor_x, cy = (int)cursor_y + 192;
            uint32_t col = host_in.touch_down ? 0x00ff4040u : 0x00ffffffu;
            for (int d = -3; d <= 3; d++) {
                if (cx + d >= 0 && cx + d < 256) ((uint32_t *)((uint8_t *)pixels + cy * pitch))[cx + d] = col;
                if (cy + d >= 192 && cy + d < 384) ((uint32_t *)((uint8_t *)pixels + (cy + d) * pitch))[cx] = col;
            }
        }
        SDL_UnlockTexture(tex);
    }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    draw_screens();
    SDL_RenderPresent(ren);

    /* Ton dieses Bildes weitergeben. Liegt schon viel in der Warteschlange (Spiel lief
     * schneller als Echtzeit), verwerfen statt die Verzoegerung wachsen zu lassen. */
    {
        static int16_t buf[4096 * 2];
        int n = sound_take_samples(buf, 4096);
        if (ff_active) n = 0;   /* BISR: no sped-up sound while fast forwarding */
        if (audio && n) {
            int queued = SDL_GetAudioStreamQueued(audio);
            if (queued == 0) {
                /* BISR: the sound ran dry (the PC was too slow for a moment). Restart with
                 * half the cushion of silence, so one slow frame gives one short gap
                 * instead of a crackle on every following frame. */
                static int16_t silence[32728 / 60 * 8 * 2];
                int frames = audio_buffer_frames / 2;
                SDL_PutAudioStreamData(audio, silence, (int)(32728 / 60) * 4 * frames);
            }
            if (queued < (int)AUDIO_TARGET_BYTES * 3)   /* Notbremse: weit mehr als das Polster */
                SDL_PutAudioStreamData(audio, buf, n * 4);
        }
    }

    /* Bildrate im Fenstertitel */
    fps_frames++;
    uint64_t now = SDL_GetTicksNS();
    if (show_fps && now - fps_t0 >= 1000000000ull) {
        char title[160];
        SDL_snprintf(title, sizeof title, "Mario & Luigi: Bowser's Inside Story - PC (prototype) - %.1f fps%s",
                     (double)fps_frames * 1e9 / (double)(now - fps_t0), ff_active ? " - fast forward" : "");
        SDL_SetWindowTitle(win, title);
        fps_t0 = now;
        fps_frames = 0;
    }
}

static void pad_added(SDL_JoystickID id) {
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
            if (e.key.scancode == SDL_SCANCODE_F10) { screen_swap = !screen_swap; apply_layout(); }
            if (e.key.scancode == SDL_SCANCODE_F11)
                SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
        }
        if (e.type == SDL_EVENT_GAMEPAD_ADDED) pad_added(e.gdevice.which);
        if (e.type == SDL_EVENT_GAMEPAD_REMOVED) pad_removed(e.gdevice.which);
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
            float lx, ly;
            int tx, ty;
            SDL_RenderCoordinatesFromWindow(ren, e.button.x, e.button.y, &lx, &ly);
            mouse_touching = screen_touch(&geo, lx, ly, 0, &tx, &ty);
            if (mouse_touching) cursor_visible = 0;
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
    int pad_touch = 0, pad_mic = 0;
    for (int i = 0; i < MAX_PADS; i++) {
        if (!pads[i]) continue;
        PadState p;
        pad_read(pads[i], &p);
        pressed |= input_map_gamepad(&p, pad_layout);
        float ox = cursor_x, oy = cursor_y;
        input_map_cursor_step(&p, 3.0f, &cursor_x, &cursor_y);
        if (ox != cursor_x || oy != cursor_y) cursor_visible = 1;
        if (p.buttons & PAD_RSTICK) { pad_touch = 1; cursor_visible = 1; }
        if (p.buttons & PAD_LSTICK) pad_mic = 1;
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
        host_in.touch_down = screen_touch(&geo, lx, ly, 1, &tx, &ty);
        host_in.touch_x = tx;
        host_in.touch_y = ty;
    } else if (pad_touch) {
        host_in.touch_down = 1;
        host_in.touch_x = (int)cursor_x;
        host_in.touch_y = (int)cursor_y;
    }
    host_in.mic_active = k[SDL_SCANCODE_M] || pad_mic;
    return 1;
}

void frontend_host_input(HostInput *out) { *out = host_in; }

void frontend_shutdown(void) {
    for (int i = 0; i < MAX_PADS; i++) if (pads[i]) { SDL_CloseGamepad(pads[i]); pads[i] = NULL; }
    if (audio) { SDL_DestroyAudioStream(audio); audio = NULL; }
    if (tex) { SDL_DestroyTexture(tex); tex = NULL; }
    if (ren) { SDL_DestroyRenderer(ren); ren = NULL; }
    if (win) { SDL_DestroyWindow(win); win = NULL; }
    SDL_Quit();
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
