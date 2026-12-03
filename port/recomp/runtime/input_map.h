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
