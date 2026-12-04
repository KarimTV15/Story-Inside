/* Fenster-Frontend (SDL3): Bild zeigen, Tastatur lesen, Bildrate halten */
#pragma once
#include <stdint.h>

int frontend_init(void);                                         /* 1 = ok */
void frontend_present(const uint32_t *top, const uint32_t *bottom);   /* je 256x192, 0x00RRGGBB */
/* BISR: which physical screen shows the game's main 2D/3D engine (POWCNT1 bit 15). The
 * immersive 16:9 layout makes that screen the big one (follows changes after 10 frames). */
void frontend_set_main_screen(int engine_a_on_top);
/* BISR: redraws the last frame and writes the window contents as a BMP (F12). 1 = ok */
int frontend_save_screenshot(const char *path);
/* Liest Tastatur: keys = KEYINPUT-Bits (aktiv-niedrig), xy = Bits 10 (X) / 11 (Y).
 * Rückgabe 0 = Fenster geschlossen. */
int frontend_poll(uint16_t *keys, uint16_t *xy);
/* BISR: Maus/Stick als Touchscreen und Mikrofon-Taste des letzten frontend_poll */
struct HostInput;
void frontend_host_input(struct HostInput *out);
void frontend_pace(void);
/* BISR 0.2.7: run totals and window state (ROM-free whole-application test, diagnostics) */
typedef struct FrontendStats {
    uint64_t presents;          /* frames drawn */
    uint64_t samples_queued;    /* sample pairs handed to the sound device */
    uint64_t nonzero_samples;   /* frames whose sound was not pure silence */
    uint64_t underruns, dropped;
    int audio_open, layout, screen_swap, show_fps, overlay_visible, fullscreen;
    int window_w, window_h, output_w, output_h;
} FrontendStats;
void frontend_get_stats(FrontendStats *out);
/* BISR 0.2.9: one-line message at the bottom of the window (save file written / save error).
 * Errors stay until the next message, other messages for 3 seconds. */
void frontend_notice(const char *text, int is_error);
const char *frontend_notice_text(int *is_error);   /* for tests */
/* BISR: Fenster, Ton und Controller schliessen (vor einem Neustart) */
void frontend_shutdown(void);                                        /* auf 60 Bilder/s bremsen */
/* Lauf beendet (z. B. Absturz): letztes Bild stehen lassen, Grund im Titel, bis das Fenster zu ist */
void frontend_wait_close(const char *reason);
