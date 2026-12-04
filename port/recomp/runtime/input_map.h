/* BISR: host input -> DS input mapping, independent of SDL (unit-tested). */
#pragma once
#include <stdint.h>

/* DS buttons as pressed-bits (1 = pressed). KEYINPUT bits 0-9, X/Y in 10/11. */
enum {
    DS_A = 1 << 0, DS_B = 1 << 1, DS_SELECT = 1 << 2, DS_START = 1 << 3,
    DS_RIGHT = 1 << 4, DS_LEFT = 1 << 5, DS_UP = 1 << 6, DS_DOWN = 1 << 7,
    DS_R = 1 << 8, DS_L = 1 << 9, DS_X = 1 << 10, DS_Y = 1 << 11,
};

/* Gamepad buttons by position (as SDL3 names them). */
enum {
    PAD_SOUTH = 1 << 0, PAD_EAST = 1 << 1, PAD_WEST = 1 << 2, PAD_NORTH = 1 << 3,
    PAD_BACK = 1 << 4, PAD_START = 1 << 5, PAD_LSTICK = 1 << 6, PAD_RSTICK = 1 << 7,
    PAD_LSHOULDER = 1 << 8, PAD_RSHOULDER = 1 << 9,
    PAD_DUP = 1 << 10, PAD_DDOWN = 1 << 11, PAD_DLEFT = 1 << 12, PAD_DRIGHT = 1 << 13,
};

typedef enum {
    PAD_LAYOUT_POSITION = 0,   /* DS positions: east = A, south = B, north = X, west = Y */
    PAD_LAYOUT_LABEL = 1,      /* Xbox labels: south "A" = A, east "B" = B, west "X" = X, north "Y" = Y */
} PadLayout;

typedef struct PadState {
    uint32_t buttons;          /* PAD_* bits */
    int16_t lx, ly, rx, ry;    /* sticks, -32768..32767, y down = positive */
    int16_t lt, rt;            /* triggers, 0..32767 */
} PadState;

#define PAD_STICK_DEADZONE   12000
#define PAD_TRIGGER_THRESHOLD 16000

/* DS pressed-bits for one gamepad. */
uint16_t input_map_gamepad(const PadState *p, PadLayout layout);

/* Combined DS state from pressed-bits (keyboard | gamepads):
 * keys = KEYINPUT value (active-low, bits 0-9), xy = HW_BUTTON_XY_BUF bits 10/11 (active-low). */
void input_map_to_ds(uint16_t pressed, uint16_t *keys, uint16_t *xy);

/* Window coordinates in the 256x384 logical frame -> bottom-screen touch.
 * Returns 1 and the DS pixel if (lx, ly) lies on the bottom screen. */
int input_map_touch(float lx, float ly, int *x, int *y);

/* Screen arrangement in the window (BISR display options). */
typedef enum {
    SCREEN_VERTICAL = 0,     /* top above bottom, 256x384 (DS) */
    SCREEN_HORIZONTAL = 1,   /* side by side, 512x192 */
    SCREEN_TOP_ONLY = 2,     /* one screen, 256x192 */
    SCREEN_BOTTOM_ONLY = 3,
    SCREEN_IMMERSIVE = 4,    /* BISR: main screen large in a 16:9 frame, backdrop, secondary as overlay */
    SCREEN_MAIN_OVERLAY = 5, /* BISR: main screen large (black bars), secondary always as overlay */
} ScreenLayout;

typedef struct ScreenGeometry {
    int w, h;                      /* logical window size */
    int show_top, show_bottom;
    int top_x, top_y, bot_x, bot_y;   /* where each 256x192 screen is drawn */
} ScreenGeometry;

/* Geometry for a layout; swap exchanges the two screens' places. */
void screen_geometry(ScreenLayout layout, int swap, ScreenGeometry *g);

/* Logical window position -> bottom-screen touch pixel. Returns 1 if (lx, ly) is on the
 * visible bottom screen; with clamp (dragging) positions outside are pulled onto its edge. */
int screen_touch(const ScreenGeometry *g, float lx, float ly, int clamp, int *x, int *y);

/* Virtual stylus moved by the right stick (for gamepad-only play).
 * Moves (*cx, *cy) by the stick, at most `speed` pixels per frame, clamped
 * to the bottom screen. */
void input_map_cursor_step(const PadState *p, float speed, float *cx, float *cy);

/* ---------------------------------------------------------------- BISR: view (window pixels)
 * Where each DS screen goes in the output, for every layout. Pure arithmetic (unit-tested);
 * the SDL frontend only draws the rectangles. */
typedef struct ViewRect { float x, y, w, h; } ViewRect;

typedef enum { OVERLAY_BOTTOM_RIGHT = 0, OVERLAY_BOTTOM_LEFT = 1, OVERLAY_TOP_RIGHT = 2,
               OVERLAY_TOP_LEFT = 3 } OverlayPos;

typedef struct ViewOptions {
    ScreenLayout layout;
    int swap;              /* exchange the screens (F10) */
    int integer;           /* whole-number scaling of the main screen(s) */
    int main_is_top;       /* immersive: the game's main engine shows on the top screen */
    float overlay_size;    /* secondary screen height as a fraction of the output height */
    OverlayPos overlay_pos;
    float overlay_opacity; /* 0.2..1 */
    int overlay_visible;   /* immersive: secondary screen shown (overlay layouts force it) */
    int backdrop;          /* immersive: blurred main screen behind the bars */
} ViewOptions;

typedef struct View {
    ViewRect top, bottom;
    int show_top, show_bottom;
    float top_alpha, bottom_alpha;
    int bottom_drawn_last;     /* draw order: the overlay is drawn last */
    int backdrop;              /* draw a blurred copy of the main screen first */
    int backdrop_from_top;
    ViewRect backdrop_rect;    /* may extend beyond the output (cropped, not stretched) */
} View;

void view_compute(const ViewOptions *o, float out_w, float out_h, View *v);
/* Output pixel -> bottom-screen touch pixel. clamp: positions outside are pulled onto the
 * edge (dragging). Returns 0 if the bottom screen is not visible or the point is off it. */
int view_touch(const View *v, float x, float y, int clamp, int *tx, int *ty);
/* Window size for a layout at a scale (immersive layouts: 640x360 per step, i.e. 16:9). */
void view_window_size(ScreenLayout layout, int scale, int *w, int *h);

/* ---------------------------------------------------------------- BISR: virtual stylus
 * The touch screen played with a controller. The result is fed into the same ARM7 touch
 * emulation as the mouse (arm7_spi.c), i.e. the game's own TP_* auto-sampling path.
 *
 *   right stick          moves the stylus cursor (always)
 *   R3 (press stick)     stylus mode on/off. In stylus mode:
 *     left stick         moves the cursor instead of walking
 *     A (south)          touch while held (drag/draw by moving while holding)
 *     LB / RT            touch while held (alternative)
 *     X (west)           rapid tapping while held          (touch assist)
 *     Y (north)          draws circles around the cursor   (touch assist)
 *   The buttons used by the stylus are removed from the pad state, so they do not also
 *   press DS buttons. The d-pad, B, R, Start and Select keep working as DS buttons. */
typedef struct StylusOptions {
    float speed;          /* pixels per frame at full stick deflection (default 4) */
    float curve;          /* response exponent, 1 = linear, 2 = fine control near centre */
    int assists;          /* rapid tap and circle on X/Y */
    int tap_period;       /* frames per tap (down half, up half), default 6 */
    float circle_radius;  /* pixels, default 28 */
    int circle_frames;    /* frames per revolution, default 24 */
} StylusOptions;

typedef struct Stylus {
    float x, y;           /* cursor on the bottom screen (0..255, 0..191) */
    int mode;             /* stylus mode */
    uint32_t prev_buttons;
    int touch;            /* output: pen down */
    int tx, ty;           /* output: touch point */
    int moved;            /* output: cursor moved this frame */
    uint32_t tap_count, circle_count;
} Stylus;

void stylus_defaults(StylusOptions *o);
void stylus_init(Stylus *s);
/* One frame. Consumes the stylus buttons/stick from *p in stylus mode. */
void stylus_update(Stylus *s, PadState *p, const StylusOptions *o);

/* HW_BUTTON_XY_BUF value as the NitroSDK ARM7 writes it: X/Y in bits 10/11 (active-low),
 * nothing in bits 0-9 (the game ORs this word with KEYINPUT). Touch never appears here. */
uint16_t input_map_xy_buffer(uint16_t xy);
