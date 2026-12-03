/* BISR: host input -> DS input mapping (see input_map.h). */
#include "input_map.h"

uint16_t input_map_gamepad(const PadState *p, PadLayout layout) {
    uint32_t b = p->buttons;
    uint16_t ds = 0;
    if (layout == PAD_LAYOUT_LABEL) {
        if (b & PAD_SOUTH) ds |= DS_A;
        if (b & PAD_EAST)  ds |= DS_B;
        if (b & PAD_WEST)  ds |= DS_X;
        if (b & PAD_NORTH) ds |= DS_Y;
    } else {
        if (b & PAD_EAST)  ds |= DS_A;
        if (b & PAD_SOUTH) ds |= DS_B;
        if (b & PAD_NORTH) ds |= DS_X;
        if (b & PAD_WEST)  ds |= DS_Y;
    }
    if (b & PAD_BACK)  ds |= DS_SELECT;
    if (b & PAD_START) ds |= DS_START;
    if ((b & PAD_LSHOULDER) || p->lt > PAD_TRIGGER_THRESHOLD) ds |= DS_L;
    if ((b & PAD_RSHOULDER) || p->rt > PAD_TRIGGER_THRESHOLD) ds |= DS_R;
    if ((b & PAD_DUP)    || p->ly < -PAD_STICK_DEADZONE) ds |= DS_UP;
    if ((b & PAD_DDOWN)  || p->ly >  PAD_STICK_DEADZONE) ds |= DS_DOWN;
    if ((b & PAD_DLEFT)  || p->lx < -PAD_STICK_DEADZONE) ds |= DS_LEFT;
    if ((b & PAD_DRIGHT) || p->lx >  PAD_STICK_DEADZONE) ds |= DS_RIGHT;
    /* The DS d-pad cannot report opposite directions at once */
    if ((ds & DS_UP) && (ds & DS_DOWN)) ds &= (uint16_t)~(DS_UP | DS_DOWN);
    if ((ds & DS_LEFT) && (ds & DS_RIGHT)) ds &= (uint16_t)~(DS_LEFT | DS_RIGHT);
    return ds;
}

void input_map_to_ds(uint16_t pressed, uint16_t *keys, uint16_t *xy) {
    if ((pressed & DS_UP) && (pressed & DS_DOWN)) pressed &= (uint16_t)~(DS_UP | DS_DOWN);
    if ((pressed & DS_LEFT) && (pressed & DS_RIGHT)) pressed &= (uint16_t)~(DS_LEFT | DS_RIGHT);
    *keys = (uint16_t)(0x03ff & ~pressed);
    *xy = (uint16_t)(0x0c00 & ~pressed);
}

int input_map_touch(float lx, float ly, int *x, int *y) {
    if (lx < 0.0f || lx >= 256.0f || ly < 192.0f || ly >= 384.0f) return 0;
    *x = (int)lx;
    *y = (int)(ly - 192.0f);
    return 1;
}

void screen_geometry(ScreenLayout layout, int swap, ScreenGeometry *g) {
    g->show_top = g->show_bottom = 1;
    g->top_x = g->top_y = g->bot_x = g->bot_y = 0;
    switch (layout) {
    case SCREEN_HORIZONTAL:
        g->w = 512; g->h = 192;
        if (swap) g->top_x = 256; else g->bot_x = 256;
        break;
    case SCREEN_TOP_ONLY:
    case SCREEN_BOTTOM_ONLY: {
        int bottom = (layout == SCREEN_BOTTOM_ONLY) != (swap != 0);
        g->w = 256; g->h = 192;
        g->show_top = !bottom;
        g->show_bottom = bottom;
        break;
    }
    case SCREEN_VERTICAL:
    default:
        g->w = 256; g->h = 384;
        if (swap) g->top_y = 192; else g->bot_y = 192;
        break;
    }
}

int screen_touch(const ScreenGeometry *g, float lx, float ly, int clamp, int *x, int *y) {
    if (!g->show_bottom) return 0;
    float px = lx - (float)g->bot_x, py = ly - (float)g->bot_y;
    int inside = px >= 0.0f && px < 256.0f && py >= 0.0f && py < 192.0f;
    if (!inside && !clamp) return 0;
    if (px < 0.0f) px = 0.0f;
    if (px > 255.0f) px = 255.0f;
    if (py < 0.0f) py = 0.0f;
    if (py > 191.0f) py = 191.0f;
    *x = (int)px;
    *y = (int)py;
    return 1;
}

void input_map_cursor_step(const PadState *p, float speed, float *cx, float *cy) {
    float dx = 0, dy = 0;
    if (p->rx > PAD_STICK_DEADZONE || p->rx < -PAD_STICK_DEADZONE) dx = (float)p->rx / 32767.0f;
    if (p->ry > PAD_STICK_DEADZONE || p->ry < -PAD_STICK_DEADZONE) dy = (float)p->ry / 32767.0f;
    *cx += dx * speed;
    *cy += dy * speed;
    if (*cx < 0) *cx = 0;
    if (*cx > 255) *cx = 255;
    if (*cy < 0) *cy = 0;
    if (*cy > 191) *cy = 191;
}
