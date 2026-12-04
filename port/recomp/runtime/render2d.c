/* 2D-Renderer (Software), nach GBATEK "DS Video".
 *
 * Unterstützt:
 *   - Anzeigemodus 1 (Grafik), erzwungenes Leerbild
 *   - Text-Hintergründe, 16/256 Farben, erweiterte BG-Paletten, Größen 256/512,
 *     Scrolling, Spiegeln
 *   - BISR 0.2.9: affine Hintergründe (BG-Modi 1, 2, 4) und erweiterte Hintergründe
 *     (BG-Modi 3-5: affine Kacheln mit 16-Bit-Einträgen, 256-Farben- und Direktfarben-Bitmap)
 *   - Sprites 16/256 Farben, 1D- und 2D-Abbildung, erweiterte Sprite-Paletten, Prioritäten
 *   - BISR 0.2.9: affine Sprites (auch doppelte Größe), Bitmap-Sprites (1D/2D, Alpha),
 *     Fenster WIN0/WIN1 und Sprite-Fenster (WININ/WINOUT, auch für Farbeffekte), Mosaik
 *   - Master-Helligkeit (Ein-/Ausblenden)
 *   - 3D-Ebene als BG0 von Engine A (Bild aus gpu3d.c, mit 3D-Alpha)
 *   - Farbeffekte (BLDCNT): Alpha-Blending, Aufhellen/Abdunkeln, halbtransparente Sprites
 * Nicht unterstützt (wird in `missing` gemeldet): großer Bitmap-BG (Modus 6),
 * Anzeigemodi 2/3 (VRAM/Hauptspeicher direkt).
 * Gezeichnet wird der Zustand zu einem Zeitpunkt, nicht Zeile für Zeile.
 */
#include <string.h>
#include "render2d.h"
#include "vram.h"

#define W 256
#define H 192

static inline uint16_t rd16io(const uint8_t *io, uint32_t off) { return (uint16_t)(io[off] | io[off + 1] << 8); }
static inline uint32_t rd32io(const uint8_t *io, uint32_t off) { return rd16io(io, off) | (uint32_t)rd16io(io, off + 2) << 16; }

static inline uint32_t to_rgb(uint16_t c) {
    uint32_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

/* Ein Pixel einer Ebene: Farbe (BGR555) + Gültigkeit.
 * a3d: Alpha der 3D-Ebene, semi: halbtransparentes Sprite, balpha: Alpha+1 eines Bitmap-Sprites
 * (0 = keins) */
typedef struct { uint16_t color; uint8_t valid, prio, a3d, semi, balpha; } Px;

static inline uint16_t pal16(const uint8_t *pal, uint32_t i) { return (uint16_t)(pal[i * 2] | pal[i * 2 + 1] << 8); }

/* BISR 0.2.9: Mosaik (MOSAIC 0x4c): Bildpunkt auf den Anfang seines Blocks setzen */
static inline int mosaic_snap(int v, int size) { return size > 1 ? v - v % size : v; }

/* ---------------------------------------------------------------- Text-Hintergrund */

static void draw_text_bg(const Gfx2D *g, int eng, int n, uint32_t dispcnt, Px *layer) {
    const uint8_t *io = g->io + (eng ? 0x1000 : 0);
    uint16_t cnt = rd16io(io, 0x08 + 2 * (uint32_t)n);
    uint32_t hofs = rd16io(io, 0x10 + 4 * (uint32_t)n) & 0x1ff, vofs = rd16io(io, 0x12 + 4 * (uint32_t)n) & 0x1ff;
    uint32_t char_base = ((cnt >> 2) & 15) * 0x4000u, screen_base = ((cnt >> 8) & 31) * 0x800u;
    if (!eng) {
        char_base += ((dispcnt >> 24) & 7) * 0x10000u;
        screen_base += ((dispcnt >> 27) & 7) * 0x10000u;
    }
    int c256 = (cnt >> 7) & 1, size = (cnt >> 14) & 3;
    uint32_t wmask = (size & 1) ? 511 : 255, hmask = (size & 2) ? 511 : 255;
    int ext = c256 && ((dispcnt >> 30) & 1);
    int slot = n;
    if (n < 2 && ((cnt >> 13) & 1)) slot = n + 2;
    const uint8_t *pal = g->pal + (eng ? 0x400 : 0);
    uint16_t mos = rd16io(io, 0x4c);
    int mh = (cnt & 0x40) ? (mos & 15) + 1 : 1, mv = (cnt & 0x40) ? ((mos >> 4) & 15) + 1 : 1;

    for (uint32_t y = 0; y < H; y++) {
        uint32_t sy = ((uint32_t)mosaic_snap((int)y, mv) + vofs) & hmask;
        for (uint32_t x = 0; x < W; x++) {
            uint32_t sx = ((uint32_t)mosaic_snap((int)x, mh) + hofs) & wmask;
            /* Bildschirmblöcke zu 32x32 Kacheln; 512 breit: rechter Block folgt */
            uint32_t block = 0;
            if (sx >= 256) block += 1;
            if (sy >= 256) block += (size == 3) ? 2 : 1;
            uint32_t ent_off = screen_base + block * 0x800u + ((sy & 255) / 8 * 32 + (sx & 255) / 8) * 2;
            uint16_t ent = (uint16_t)(vram_bg_read8(eng, ent_off) | vram_bg_read8(eng, ent_off + 1) << 8);
            uint32_t tile = ent & 0x3ff, tx = sx & 7, ty = sy & 7;
            if (ent & 0x400) tx = 7 - tx;
            if (ent & 0x800) ty = 7 - ty;
            uint32_t palnum = ent >> 12;
            uint32_t ci;
            if (c256) {
                ci = vram_bg_read8(eng, char_base + tile * 64 + ty * 8 + tx);
            } else {
                uint8_t b = vram_bg_read8(eng, char_base + tile * 32 + ty * 4 + tx / 2);
                ci = (tx & 1) ? b >> 4 : b & 15;
            }
            if (!ci) continue;
            uint16_t color;
            if (ext) color = vram_bg_extpal(eng, slot, palnum * 256 + ci);
            else if (c256) color = pal16(pal, ci);
            else color = pal16(pal, palnum * 16 + ci);
            Px *p = &layer[y * W + x];
            p->color = color; p->valid = 1; p->prio = cnt & 3;
        }
    }
}

/* ---------------------------------------------------------------- BISR 0.2.9: affine / erweiterte BGs */

/* kind: 0 = affin (8-Bit-Einträge, 256 Farben), 1 = erweitert mit 16-Bit-Einträgen,
 * 2 = 256-Farben-Bitmap, 3 = Direktfarben-Bitmap */
static void draw_affine_bg(const Gfx2D *g, int eng, int n, uint32_t dispcnt, int kind, Px *layer) {
    const uint8_t *io = g->io + (eng ? 0x1000 : 0);
    uint16_t cnt = rd16io(io, 0x08 + 2 * (uint32_t)n);
    uint32_t r = n == 2 ? 0x20 : 0x30;   /* BG2PA.. / BG3PA.. */
    int32_t pa = (int16_t)rd16io(io, r), pb = (int16_t)rd16io(io, r + 2);
    int32_t pc = (int16_t)rd16io(io, r + 4), pd = (int16_t)rd16io(io, r + 6);
    int32_t x0 = (int32_t)(rd32io(io, r + 8) << 4) >> 4, y0 = (int32_t)(rd32io(io, r + 12) << 4) >> 4;   /* 20.8, 28 Bit */
    int size = (cnt >> 14) & 3, wrap = (cnt >> 13) & 1;
    int bw, bh;
    if (kind >= 2) {   /* Bitmap: 128x128, 256x256, 512x256, 512x512 */
        static const int sw[4] = { 128, 256, 512, 512 }, sh[4] = { 128, 256, 256, 512 };
        bw = sw[size]; bh = sh[size];
    } else {
        bw = bh = 128 << size;
    }
    uint32_t char_base = ((cnt >> 2) & 15) * 0x4000u, screen_base = ((cnt >> 8) & 31) * 0x800u;
    uint32_t bmp_base = ((cnt >> 8) & 31) * 0x4000u;
    if (!eng) {
        char_base += ((dispcnt >> 24) & 7) * 0x10000u;
        screen_base += ((dispcnt >> 27) & 7) * 0x10000u;
    }
    const uint8_t *pal = g->pal + (eng ? 0x400 : 0);
    int ext = (dispcnt >> 30) & 1;
    uint16_t mos = rd16io(io, 0x4c);
    int mh = (cnt & 0x40) ? (mos & 15) + 1 : 1, mv = (cnt & 0x40) ? ((mos >> 4) & 15) + 1 : 1;

    for (int y = 0; y < H; y++) {
        int my = mosaic_snap(y, mv);
        for (int x = 0; x < W; x++) {
            int mx = mosaic_snap(x, mh);
            int32_t tx = (x0 + pa * mx + pb * my) >> 8, ty = (y0 + pc * mx + pd * my) >> 8;
            if (wrap) { tx &= bw - 1; ty &= bh - 1; }
            else if (tx < 0 || ty < 0 || tx >= bw || ty >= bh) continue;
            uint16_t color;
            if (kind == 3) {
                uint32_t off = bmp_base + ((uint32_t)ty * (uint32_t)bw + (uint32_t)tx) * 2;
                color = (uint16_t)(vram_bg_read8(eng, off) | vram_bg_read8(eng, off + 1) << 8);
                if (!(color & 0x8000)) continue;
                color &= 0x7fff;
            } else if (kind == 2) {
                uint32_t ci = vram_bg_read8(eng, bmp_base + (uint32_t)ty * (uint32_t)bw + (uint32_t)tx);
                if (!ci) continue;
                color = pal16(pal, ci);
            } else {
                uint32_t mapw = (uint32_t)bw / 8, cell = (uint32_t)(ty / 8) * mapw + (uint32_t)(tx / 8);
                uint32_t px = (uint32_t)tx & 7, py = (uint32_t)ty & 7, ci;
                if (kind == 0) {
                    uint32_t tile = vram_bg_read8(eng, screen_base + cell);
                    ci = vram_bg_read8(eng, char_base + tile * 64 + py * 8 + px);
                    if (!ci) continue;
                    color = pal16(pal, ci);
                } else {
                    uint32_t eo = screen_base + cell * 2;
                    uint16_t ent = (uint16_t)(vram_bg_read8(eng, eo) | vram_bg_read8(eng, eo + 1) << 8);
                    if (ent & 0x400) px = 7 - px;
                    if (ent & 0x800) py = 7 - py;
                    ci = vram_bg_read8(eng, char_base + (ent & 0x3ffu) * 64 + py * 8 + px);
                    if (!ci) continue;
                    color = ext ? vram_bg_extpal(eng, n, (uint32_t)(ent >> 12) * 256 + ci) : pal16(pal, ci);
                }
            }
            Px *p = &layer[y * W + x];
            p->color = color; p->valid = 1; p->prio = cnt & 3;
        }
    }
}

/* ---------------------------------------------------------------- Sprites */

static const uint8_t obj_w[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } };
static const uint8_t obj_h[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };

/* Farbe eines Sprite-Bildpunkts (tx, ty im Sprite); 0 = durchsichtig, sonst 0x8000 | Farbe */
static uint32_t obj_texel(int eng, uint32_t dispcnt, const uint8_t *pal, int ext, uint16_t a0, uint16_t a2,
                          int w, int tx, int ty) {
    int c256 = (a0 >> 13) & 1, mode = (a0 >> 10) & 3;
    uint32_t tile = a2 & 0x3ff, palnum = a2 >> 12;
    if (mode == 3) {   /* Bitmap-Sprite: 16-Bit-Direktfarbe, Bit 15 = sichtbar */
        uint32_t base, stride;
        if ((dispcnt >> 6) & 1) {          /* 1D: Kachelnummer * 128 bzw. 256 Bytes */
            base = tile * (((dispcnt >> 22) & 1) ? 256u : 128u);
            stride = (uint32_t)w * 2u;
        } else if ((dispcnt >> 5) & 1) {   /* 2D, 256 Punkte breit */
            base = (tile & 0x1fu) * 0x10u + (tile & 0x3e0u) * 0x80u;
            stride = 512;
        } else {                           /* 2D, 128 Punkte breit */
            base = (tile & 0x0fu) * 0x10u + (tile & 0x3f0u) * 0x80u;
            stride = 256;
        }
        uint32_t off = base + (uint32_t)ty * stride + (uint32_t)tx * 2u;
        uint16_t c = (uint16_t)(vram_obj_read8(eng, off) | vram_obj_read8(eng, off + 1) << 8);
        return (c & 0x8000) ? 0x8000u | (c & 0x7fffu) : 0;
    }
    uint32_t tiles_x = (uint32_t)w / 8, tn = (uint32_t)(ty / 8) * tiles_x + (uint32_t)(tx / 8);
    uint32_t base;
    if ((dispcnt >> 4) & 1) {
        uint32_t boundary = 32u << ((dispcnt >> 20) & 3);
        base = tile * boundary + tn * (c256 ? 64u : 32u);
    } else {
        /* 2D: 32 Kacheln (4-Bit) pro Zeile */
        uint32_t t = tile + (uint32_t)(ty / 8) * 32u + (uint32_t)(tx / 8) * (c256 ? 2u : 1u);
        base = t * 32u;
    }
    uint32_t ci;
    if (c256) ci = vram_obj_read8(eng, base + (uint32_t)(ty & 7) * 8 + (uint32_t)(tx & 7));
    else {
        uint8_t b = vram_obj_read8(eng, base + (uint32_t)(ty & 7) * 4 + (uint32_t)(tx & 7) / 2);
        ci = (tx & 1) ? b >> 4 : b & 15;
    }
    if (!ci) return 0;
    if (c256 && ext) return 0x8000u | vram_obj_extpal(eng, palnum * 256 + ci);
    if (c256) return 0x8000u | pal16(pal, ci);
    return 0x8000u | pal16(pal, palnum * 16 + ci);
}

/* objwin: Sprite-Fenster (Modus 2) als Maske 0/1, NULL = nicht gebraucht */
static void draw_objs(const Gfx2D *g, int eng, uint32_t dispcnt, Px *layer, uint8_t *objwin, unsigned *missing) {
    (void)missing;
    const uint8_t *io = g->io + (eng ? 0x1000 : 0);
    const uint8_t *oam = g->oam + (eng ? 0x400 : 0);
    const uint8_t *pal = g->pal + (eng ? 0x600 : 0x200);
    int ext = (dispcnt >> 31) & 1;
    uint16_t mos = rd16io(io, 0x4c);
    int omh = ((mos >> 8) & 15) + 1, omv = ((mos >> 12) & 15) + 1;
    /* Sprite 0 liegt vorne: von hinten nach vorne zeichnen */
    for (int i = 127; i >= 0; i--) {
        const uint8_t *o = oam + i * 8;
        uint16_t a0 = (uint16_t)(o[0] | o[1] << 8), a1 = (uint16_t)(o[2] | o[3] << 8), a2 = (uint16_t)(o[4] | o[5] << 8);
        int affine = (a0 >> 8) & 1;
        if (!affine && ((a0 >> 9) & 1)) continue;          /* ausgeblendet */
        int mode = (a0 >> 10) & 3;
        int shape = (a0 >> 14) & 3, sz = (a1 >> 14) & 3;
        if (shape == 3) continue;
        if (mode == 3 && !(a2 >> 12)) continue;           /* Bitmap-Sprite mit Alpha 0: unsichtbar */
        if (mode == 2 && !objwin) continue;
        int w = obj_w[shape][sz], h = obj_h[shape][sz];
        int bw = w, bh = h;                                /* Umriss auf dem Bildschirm */
        int32_t pa = 0x100, pb = 0, pc = 0, pd = 0x100;
        if (affine) {
            const uint8_t *pr = oam + ((a1 >> 9) & 31) * 32;
            pa = (int16_t)(pr[6] | pr[7] << 8);
            pb = (int16_t)(pr[14] | pr[15] << 8);
            pc = (int16_t)(pr[22] | pr[23] << 8);
            pd = (int16_t)(pr[30] | pr[31] << 8);
            if ((a0 >> 9) & 1) { bw *= 2; bh *= 2; }       /* doppelte Größe */
        }
        int y0 = a0 & 0xff, x0 = a1 & 0x1ff;   /* Y läuft modulo 256 um, X modulo 512 */
        int hflip = !affine && ((a1 >> 12) & 1), vflip = !affine && ((a1 >> 13) & 1);
        int mosaic = (a0 >> 12) & 1;
        uint32_t prio = (a2 >> 10) & 3;
        uint8_t balpha = mode == 3 ? (uint8_t)((a2 >> 12) + 1) : 0;
        for (int py = 0; py < bh; py++) {
            int sy = (y0 + py) & 255;
            if (sy >= H) continue;
            int qy = mosaic ? py - (sy % omv < py ? sy % omv : py) : py;
            for (int px = 0; px < bw; px++) {
                int sx = (x0 + px) & 511;
                if (sx >= W) continue;
                int qx = mosaic ? px - (sx % omh < px ? sx % omh : px) : px;
                int tx, ty;
                if (affine) {   /* Abstand zur Mitte des Umrisses, durch die Matrix, um die Sprite-Mitte */
                    int dx = qx - bw / 2, dy = qy - bh / 2;
                    tx = ((pa * dx + pb * dy) >> 8) + w / 2;
                    ty = ((pc * dx + pd * dy) >> 8) + h / 2;
                    if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
                } else {
                    tx = hflip ? w - 1 - qx : qx;
                    ty = vflip ? h - 1 - qy : qy;
                }
                uint32_t c = obj_texel(eng, dispcnt, pal, ext, a0, a2, w, tx, ty);
                if (!c) continue;
                if (mode == 2) { objwin[sy * W + sx] = 1; continue; }
                Px *p = &layer[sy * W + sx];
                p->color = (uint16_t)(c & 0x7fff); p->valid = 1; p->prio = (uint8_t)prio;
                p->semi = mode == 1; p->balpha = balpha;
            }
        }
    }
}

/* ---------------------------------------------------------------- BISR 0.2.9: Fenster */

/* x1..x2 (x2 ausschließlich); x1 > x2: über den Rand hinweg */
static inline int in_span(int v, int a, int b) { return a <= b ? (v >= a && v < b) : (v >= a || v < b); }

/* Maske je Bildpunkt: Bit 0-4 Ebene BG0-3/OBJ sichtbar, Bit 5 Farbeffekte erlaubt */
static void window_masks(const uint8_t *io, uint32_t dispcnt, const uint8_t *objwin, uint8_t *mask) {
    int w0 = (dispcnt >> 13) & 1, w1 = (dispcnt >> 14) & 1, wo = (dispcnt >> 15) & 1;
    if (!w0 && !w1 && !wo) { memset(mask, 0x3f, W * H); return; }
    uint16_t win0h = rd16io(io, 0x40), win1h = rd16io(io, 0x42), win0v = rd16io(io, 0x44), win1v = rd16io(io, 0x46);
    uint16_t winin = rd16io(io, 0x48), winout = rd16io(io, 0x4a);
    for (int y = 0; y < H; y++) {
        int y0 = w0 && in_span(y, win0v >> 8, win0v & 0xff), y1 = w1 && in_span(y, win1v >> 8, win1v & 0xff);
        for (int x = 0; x < W; x++) {
            uint8_t m;
            if (y0 && in_span(x, win0h >> 8, win0h & 0xff)) m = (uint8_t)(winin & 0x3f);
            else if (y1 && in_span(x, win1h >> 8, win1h & 0xff)) m = (uint8_t)((winin >> 8) & 0x3f);
            else if (wo && objwin[y * W + x]) m = (uint8_t)((winout >> 8) & 0x3f);
            else m = (uint8_t)(winout & 0x3f);
            mask[y * W + x] = m;
        }
    }
}

/* ---------------------------------------------------------------- Zusammensetzen */

static Px layers[5][W * H];   /* BG0..BG3, OBJ */
static uint8_t objwin_buf[W * H], winmask[W * H];

/* Fehlersuche: Bit n = Ebene n zeichnen (BG0..BG3, Bit 4 = Sprites) */
unsigned render2d_layer_mask = 0x1f;

void render2d_engine(const Gfx2D *g, int eng, uint32_t *out, int apply_bright, unsigned *missing) {
    const uint8_t *io = g->io + (eng ? 0x1000 : 0);
    uint32_t dispcnt = rd32io(io, 0);
    uint32_t dmode = (dispcnt >> 16) & 3;
    const uint8_t *pal = g->pal + (eng ? 0x400 : 0);
    uint16_t backdrop = (uint16_t)(pal[0] | pal[1] << 8);

    if (dmode == 0) { for (int i = 0; i < W * H; i++) out[i] = 0xffffff; return; }   /* Anzeige aus = weiß */
    if (dmode != 1) { *missing |= R2D_MISS_DISPMODE; memset(out, 0, W * H * 4); return; }
    if (dispcnt & 0x80) { for (int i = 0; i < W * H; i++) out[i] = 0xffffff; return; } /* erzwungen leer */

    memset(layers, 0, sizeof layers);
    int bgmode = dispcnt & 7;
    for (int n = 0; n < 4; n++) {
        if (!((dispcnt >> (8 + n)) & 1) || !((render2d_layer_mask >> n) & 1)) continue;
        if (n == 0 && !eng && (dispcnt & 8)) {   /* BG0 = 3D-Bild, horizontal verschiebbar */
            if (!g->d3) { *missing |= R2D_MISS_3D; continue; }
            int hofs = (int)(rd16io(io, 0x10) << 23) >> 23;
            uint8_t prio = rd16io(io, 0x08) & 3;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    int sx = x + hofs;
                    if (sx < 0 || sx >= W) continue;
                    const Px3D *s = &g->d3[y * W + sx];
                    if (!s->alpha) continue;
                    Px *p = &layers[0][y * W + x];
                    p->color = s->color; p->valid = 1; p->prio = prio; p->a3d = s->alpha;
                }
            continue;
        }
        int text = n < 2 || (n == 2 && (bgmode == 0 || bgmode == 1 || bgmode == 3)) || (n == 3 && bgmode == 0);
        if (text) { draw_text_bg(g, eng, n, dispcnt, layers[n]); continue; }
        /* BISR 0.2.9: affine (Modus 1: BG3, 2: BG2+3, 4: BG2) und erweitert (3: BG3, 4: BG3, 5: BG2+3) */
        int affine = (n == 3 && (bgmode == 1 || bgmode == 2)) || (n == 2 && (bgmode == 2 || bgmode == 4));
        int extended = (n == 3 && bgmode >= 3 && bgmode <= 5) || (n == 2 && bgmode == 5);
        if (affine) { draw_affine_bg(g, eng, n, dispcnt, 0, layers[n]); continue; }
        if (extended) {
            uint16_t cnt = rd16io(io, 0x08 + 2 * (uint32_t)n);
            int kind = !(cnt & 0x80) ? 1 : (cnt & 0x04) ? 3 : 2;
            draw_affine_bg(g, eng, n, dispcnt, kind, layers[n]);
            continue;
        }
        *missing |= R2D_MISS_AFFINE_BG;   /* Modus 6 (großer Bitmap-BG) */
    }
    int want_objwin = (dispcnt >> 15) & 1;
    if (want_objwin) memset(objwin_buf, 0, sizeof objwin_buf);
    if (((dispcnt >> 12) & 1) && (render2d_layer_mask & 0x10))
        draw_objs(g, eng, dispcnt, layers[4], want_objwin ? objwin_buf : NULL, missing);
    window_masks(io, dispcnt, objwin_buf, winmask);
    /* Farbeffekte (BLDCNT): Bits 0-5 erstes Ziel (BG0-3, OBJ, Hintergrund), Bits 8-13 zweites */
    uint16_t bld = rd16io(io, 0x50), bla = rd16io(io, 0x52);
    int bmode = (bld >> 6) & 3;
    int eva = bla & 31, evb = (bla >> 8) & 31, evy = rd16io(io, 0x54) & 31;
    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    if (evy > 16) evy = 16;

    /* Pro Pixel: kleinste Priorität gewinnt, bei Gleichstand Sprite vor BG, BG0 vor BG3.
     * Für das Blending zählen die oberste und die zweitoberste Ebene (5 = Hintergrundfarbe). */
    uint16_t mb = rd16io(io, 0x6c);
    int bright_mode = (mb >> 14) & 3, factor = mb & 31;
    if (factor > 16) factor = 16;
    for (int i = 0; i < W * H; i++) {
        int top = 5, sec = 5, rtop = 1000, rsec = 1000;
        uint8_t wm = winmask[i];
        for (int n = 0; n < 5; n++) {
            const Px *p = &layers[n][i];
            if (!p->valid || !((wm >> n) & 1)) continue;
            int rank = p->prio * 8 + (n == 4 ? 0 : 1 + n);
            if (rank < rtop) { sec = top; rsec = rtop; top = n; rtop = rank; }
            else if (rank < rsec) { sec = n; rsec = rank; }
        }
        uint16_t c1 = top == 5 ? backdrop : layers[top][i].color;
        uint16_t c2 = sec == 5 ? backdrop : layers[sec][i].color;
        int effects = (wm >> 5) & 1;
        int t1 = (bld >> top) & 1, t2 = (bld >> (8 + sec)) & 1;
        int ea = -1, eb = 0;   /* Gewichte für Alpha-Blending (von 16) */
        if (top == 4 && layers[4][i].semi && t2) { ea = eva; eb = evb; }
        else if (top == 4 && layers[4][i].balpha && t2) { ea = layers[4][i].balpha; eb = 16 - ea; }
        else if (top == 0 && layers[0][i].a3d && t2) {
            /* 3D-Ebene oben, darunter ein zweites Ziel: die Hardware mischt immer mit dem
             * 3D-Alpha statt EVA/EVB, auch bei deckenden Pixeln (Alpha 31 = reine 3D-Farbe).
             * Titelmenü: BLDALPHA 16/16 hätte sonst alles weiß gesättigt. */
            ea = layers[0][i].a3d + 1; eb = 32 - ea; ea /= 2; eb /= 2;
        }
        else if (effects && bmode == 1 && t1 && t2) { ea = eva; eb = evb; }
        uint16_t c = c1;
        if (ea >= 0) {
            int r = ((c1 & 31) * ea + (c2 & 31) * eb) / 16, gg = (((c1 >> 5) & 31) * ea + ((c2 >> 5) & 31) * eb) / 16,
                b = (((c1 >> 10) & 31) * ea + ((c2 >> 10) & 31) * eb) / 16;
            c = (uint16_t)((r > 31 ? 31 : r) | (gg > 31 ? 31 : gg) << 5 | (b > 31 ? 31 : b) << 10);
        } else if (effects && (bmode == 2 || bmode == 3) && t1) {
            int ch[3] = { c1 & 31, (c1 >> 5) & 31, (c1 >> 10) & 31 };
            for (int k = 0; k < 3; k++) ch[k] += bmode == 2 ? (31 - ch[k]) * evy / 16 : -(ch[k] * evy / 16);
            c = (uint16_t)(ch[0] | ch[1] << 5 | ch[2] << 10);
        }
        uint32_t rgb = to_rgb(c);
        if (apply_bright && bright_mode && factor) {
            uint32_t r = rgb >> 16 & 255, gg = rgb >> 8 & 255, b = rgb & 255;
            if (bright_mode == 1) { r += (255 - r) * (uint32_t)factor / 16; gg += (255 - gg) * (uint32_t)factor / 16; b += (255 - b) * (uint32_t)factor / 16; }
            else if (bright_mode == 2) { r -= r * (uint32_t)factor / 16; gg -= gg * (uint32_t)factor / 16; b -= b * (uint32_t)factor / 16; }
            rgb = r << 16 | gg << 8 | b;
        }
        out[i] = rgb;
    }
}
