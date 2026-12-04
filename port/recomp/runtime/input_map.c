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

/* ---------------------------------------------------------------- BISR: view */

static float fmin2(float a, float b) { return a < b ? a : b; }
static float fmax2(float a, float b) { return a > b ? a : b; }

void view_window_size(ScreenLayout layout, int scale, int *w, int *h) {
    if (scale < 1) scale = 1;
    if (layout == SCREEN_IMMERSIVE || layout == SCREEN_MAIN_OVERLAY) {
        *w = 640 * scale; *h = 360 * scale;
        return;
    }
    ScreenGeometry g;
    screen_geometry(layout, 0, &g);
    *w = g.w * scale; *h = g.h * scale;
}

/* Largest 256x192 rectangle (4:3) centred in w x h; integer: whole multiples only */
static ViewRect fit43(float x0, float y0, float w, float h, int integer) {
    float s = fmin2(w / 256.0f, h / 192.0f);
    if (integer && s >= 1.0f) s = (float)(int)s;
    ViewRect r = { 0, 0, 256.0f * s, 192.0f * s };
    r.x = x0 + (w - r.w) / 2.0f;
    r.y = y0 + (h - r.h) / 2.0f;
    return r;
}

void view_compute(const ViewOptions *o, float out_w, float out_h, View *v) {
    View z = {0};
    *v = z;
    v->top_alpha = v->bottom_alpha = 1.0f;
    if (out_w < 1.0f) out_w = 1.0f;
    if (out_h < 1.0f) out_h = 1.0f;

    if (o->layout == SCREEN_IMMERSIVE || o->layout == SCREEN_MAIN_OVERLAY) {
        int main_top = (o->main_is_top != 0) != (o->swap != 0);
        ViewRect m = fit43(0, 0, out_w, out_h, o->integer);
        int overlay = o->layout == SCREEN_MAIN_OVERLAY || o->overlay_visible;
        float size = o->overlay_size < 0.15f ? 0.15f : o->overlay_size > 0.6f ? 0.6f : o->overlay_size;
        float oh = out_h * size, ow = oh * 256.0f / 192.0f;
        if (ow > out_w * 0.6f) { ow = out_w * 0.6f; oh = ow * 192.0f / 256.0f; }
        float margin = out_h * 0.02f;
        ViewRect s = { 0, 0, ow, oh };
        int right = o->overlay_pos == OVERLAY_BOTTOM_RIGHT || o->overlay_pos == OVERLAY_TOP_RIGHT;
        int lower = o->overlay_pos == OVERLAY_BOTTOM_RIGHT || o->overlay_pos == OVERLAY_BOTTOM_LEFT;
        s.x = right ? out_w - ow - margin : margin;
        s.y = lower ? out_h - oh - margin : margin;
        float alpha = o->overlay_opacity < 0.2f ? 0.2f : o->overlay_opacity > 1.0f ? 1.0f : o->overlay_opacity;
        if (main_top) {
            v->top = m; v->show_top = 1;
            v->bottom = s; v->show_bottom = overlay; v->bottom_alpha = alpha;
            v->bottom_drawn_last = 1;
        } else {
            v->bottom = m; v->show_bottom = 1;
            v->top = s; v->show_top = overlay; v->top_alpha = alpha;
            v->bottom_drawn_last = 0;
        }
        if (o->layout == SCREEN_IMMERSIVE && o->backdrop && (m.w < out_w - 1.0f || m.h < out_h - 1.0f)) {
            /* cover the whole output with the main screen at its own aspect ratio (cropped) */
            float k = fmax2(out_w / 256.0f, out_h / 192.0f);
            ViewRect b = { 0, 0, 256.0f * k, 192.0f * k };
            b.x = (out_w - b.w) / 2.0f;
            b.y = (out_h - b.h) / 2.0f;
            v->backdrop = 1;
            v->backdrop_from_top = main_top;
            v->backdrop_rect = b;
        }
        return;
    }

    ScreenGeometry g;
    screen_geometry(o->layout, o->swap, &g);
    float s = fmin2(out_w / (float)g.w, out_h / (float)g.h);
    if (o->integer && s >= 1.0f) s = (float)(int)s;
    float ox = (out_w - (float)g.w * s) / 2.0f, oy = (out_h - (float)g.h * s) / 2.0f;
    v->show_top = g.show_top;
    v->show_bottom = g.show_bottom;
    v->top = (ViewRect){ ox + (float)g.top_x * s, oy + (float)g.top_y * s, 256.0f * s, 192.0f * s };
    v->bottom = (ViewRect){ ox + (float)g.bot_x * s, oy + (float)g.bot_y * s, 256.0f * s, 192.0f * s };
    v->bottom_drawn_last = 1;
}

int view_touch(const View *v, float x, float y, int clamp, int *tx, int *ty) {
    if (!v->show_bottom || v->bottom.w <= 0.0f || v->bottom.h <= 0.0f) return 0;
    /* where the top screen is drawn over the bottom one (overlay), the top screen wins */
    if (!v->bottom_drawn_last && v->show_top && !clamp &&
        x >= v->top.x && x < v->top.x + v->top.w && y >= v->top.y && y < v->top.y + v->top.h)
        return 0;
    float px = (x - v->bottom.x) * 256.0f / v->bottom.w;
    float py = (y - v->bottom.y) * 192.0f / v->bottom.h;
    int inside = px >= 0.0f && px < 256.0f && py >= 0.0f && py < 192.0f;
    if (!inside && !clamp) return 0;
    px = fmax2(0.0f, fmin2(255.0f, px));
    py = fmax2(0.0f, fmin2(191.0f, py));
    *tx = (int)px;
    *ty = (int)py;
    return 1;
}

/* ---------------------------------------------------------------- BISR: virtual stylus */

void stylus_defaults(StylusOptions *o) {
    o->speed = 4.0f;
    o->curve = 2.0f;
    o->assists = 1;
    o->tap_period = 6;
    o->circle_radius = 28.0f;
    o->circle_frames = 24;
}

void stylus_init(Stylus *s) {
    Stylus z = {0};
    *s = z;
    s->x = 128.0f;
    s->y = 96.0f;
    s->tx = 128;
    s->ty = 96;
}

static float stick_response(int16_t v, float curve) {
    float a = (float)v / 32767.0f;
    float dz = (float)PAD_STICK_DEADZONE / 32767.0f * 0.6f;   /* a bit finer than the d-pad threshold */
    float m = a < 0 ? -a : a;
    if (m <= dz) return 0.0f;
    m = (m - dz) / (1.0f - dz);
    if (m > 1.0f) m = 1.0f;
    float r = m;
    for (int i = 1; i < (int)curve; i++) r *= m;               /* integer part of the exponent */
    float frac = curve - (float)(int)curve;
    if (frac > 0.0f) r = r * (1.0f - frac) + r * m * frac;     /* blend towards the next power */
    return a < 0 ? -r : r;
}

/* small sine/cosine table (no libm needed): 24 steps per revolution */
static const float circle_cos[24] = {
    1.0000f, 0.9659f, 0.8660f, 0.7071f, 0.5000f, 0.2588f, 0.0000f, -0.2588f, -0.5000f, -0.7071f, -0.8660f, -0.9659f,
    -1.0000f, -0.9659f, -0.8660f, -0.7071f, -0.5000f, -0.2588f, 0.0000f, 0.2588f, 0.5000f, 0.7071f, 0.8660f, 0.9659f };

void stylus_update(Stylus *s, PadState *p, const StylusOptions *o) {
    uint32_t b = p->buttons;
    uint32_t pressed = b & ~s->prev_buttons;
    s->prev_buttons = b;
    if (pressed & PAD_RSTICK) s->mode = !s->mode;
    p->buttons &= ~(uint32_t)PAD_RSTICK;

    float dx = stick_response(p->rx, o->curve), dy = stick_response(p->ry, o->curve);
    int touch = 0, tap = 0, circle = 0;
    if (s->mode) {
        dx += stick_response(p->lx, o->curve);
        dy += stick_response(p->ly, o->curve);
        touch = (b & (PAD_SOUTH | PAD_LSHOULDER)) || p->rt > PAD_TRIGGER_THRESHOLD;
        if (o->assists) {
            tap = (b & PAD_WEST) != 0;
            circle = (b & PAD_NORTH) != 0;
        }
        p->lx = p->ly = 0;
        p->rt = 0;
        p->buttons &= ~(uint32_t)(PAD_SOUTH | PAD_LSHOULDER | (o->assists ? (PAD_WEST | PAD_NORTH) : 0));
    }
    p->rx = p->ry = 0;
    if (dx > 1.0f) dx = 1.0f;
    if (dx < -1.0f) dx = -1.0f;
    if (dy > 1.0f) dy = 1.0f;
    if (dy < -1.0f) dy = -1.0f;
    float ox = s->x, oy = s->y;
    s->x = fmax2(0.0f, fmin2(255.0f, s->x + dx * o->speed));
    s->y = fmax2(0.0f, fmin2(191.0f, s->y + dy * o->speed));
    s->moved = s->x != ox || s->y != oy;

    float px = s->x, py = s->y;
    if (circle) {
        int frames = o->circle_frames < 4 ? 4 : o->circle_frames;
        unsigned step = (unsigned)((s->circle_count * 24u) / (unsigned)frames) % 24u;
        px += circle_cos[step] * o->circle_radius;
        py += circle_cos[(step + 18u) % 24u] * o->circle_radius;   /* sin = cos(angle - 90 deg) */
        s->circle_count++;
        touch = 1;
    } else {
        s->circle_count = 0;
    }
    if (tap && !touch) {
        int period = o->tap_period < 2 ? 2 : o->tap_period;
        touch = (int)(s->tap_count % (uint32_t)period) < period / 2;
        s->tap_count++;
    } else if (!tap) {
        s->tap_count = 0;
    }
    s->touch = touch;
    s->tx = (int)fmax2(0.0f, fmin2(255.0f, px));
    s->ty = (int)fmax2(0.0f, fmin2(191.0f, py));
}

uint16_t input_map_xy_buffer(uint16_t xy) { return (uint16_t)(xy & 0x0c00u); }
