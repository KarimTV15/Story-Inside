/* BISR: tests of the ARM7 sound driver replacement (sound.c) with synthetic data.
 *
 * A tiny instrument bank (one PSG square-wave instrument) and hand-written sequences are put
 * into a fake main memory; the driver plays them exactly as it plays the game's music, and
 * the test measures the mixed output: pitch (distance between rising edges), loudness and
 * the sample queue. No game data is involved.
 *
 * What this proves: the sequencer/mixer output has the right pitch; modulation (vibrato,
 * tremolo), portamento and pitch sweep change the output the way the commands describe;
 * the sample queue hands out every sample once and survives overflow. It does not prove
 * that the game's music sounds like on a DS: that needs the ROM. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "platform.h"
#include "sound.h"

static uint8_t mem[0x400000];
uint8_t *platform_mem(uint32_t a) { return a >= 0x02000000u && a < 0x02400000u ? &mem[a - 0x02000000u] : NULL; }
void arm7_reply(uint32_t tag, uint32_t flag, uint32_t data) { (void)tag; (void)flag; (void)data; }
void hle_hit(HleCat cat, const char *what) { (void)cat; (void)what; }

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define BANK 0x02010000u
#define SEQ  0x02020000u
#define CMDL 0x02030000u
#define RATE 32728.0

static void w8(uint32_t a, uint8_t v) { mem[a - 0x02000000u] = v; }
static void w16(uint32_t a, uint16_t v) { w8(a, (uint8_t)v); w8(a + 1, (uint8_t)(v >> 8)); }
static void w32(uint32_t a, uint32_t v) { w16(a, (uint16_t)v); w16(a + 2, (uint16_t)(v >> 16)); }

static void make_bank(void) {
    w32(BANK + 0x38, 1);                    /* one program */
    w32(BANK + 0x3c, 2u | (0x40u << 8));    /* type 2 = PSG, record at +0x40 */
    w16(BANK + 0x40, 3);                    /* duty 3 = 50 % square wave */
    w16(BANK + 0x42, 0);
    w8(BANK + 0x44, 60);                    /* base key C4 */
    w8(BANK + 0x45, 127); w8(BANK + 0x46, 127); w8(BANK + 0x47, 127); w8(BANK + 0x48, 127);   /* A D S R */
    w8(BANK + 0x49, 64);                    /* pan centre */
}

/* plays `seq` (bytes) on player 0 for `frames` DS frames; returns the left channel */
static int16_t *play(const uint8_t *seq, size_t len, int frames, int *count) {
    memset(&mem[SEQ - 0x02000000u], 0xff, 256);
    memcpy(&mem[SEQ - 0x02000000u], seq, len);
    w32(CMDL + 0, 0);            /* next */
    w32(CMDL + 4, 0);            /* START_SEQ */
    w32(CMDL + 8, 0);            /* player */
    w32(CMDL + 12, SEQ);
    w32(CMDL + 16, 0);
    w32(CMDL + 20, BANK);
    int16_t tmp[4096 * 2];
    while (sound_take_samples(tmp, 4096) > 0) {}   /* drop what an earlier test left */
    sound_command_list(CMDL);
    int16_t *left = malloc((size_t)frames * 600 * sizeof *left);
    int n = 0;
    for (int f = 0; f < frames; f++) {
        sound_vblank();
        int k;
        while ((k = sound_take_samples(tmp, 4096)) > 0)
            for (int i = 0; i < k && n < frames * 600; i++) left[n++] = tmp[i * 2];
    }
    *count = n;
    return left;
}

/* distances (in samples) between rising zero crossings in [from, to) */
static int periods(const int16_t *s, int from, int to, double *out, int max) {
    int n = 0, last = -1;
    for (int i = from + 1; i < to && n < max; i++) {
        if (s[i - 1] <= 0 && s[i] > 0) {
            if (last >= 0) out[n++] = i - last;
            last = i;
        }
    }
    return n;
}

static double mean(const double *v, int n) { double t = 0; for (int i = 0; i < n; i++) t += v[i]; return n ? t / n : 0; }

/* average period over windows of `w` samples; returns min and max of the window means */
static void period_range(const int16_t *s, int from, int to, int w, double *lo, double *hi) {
    *lo = 1e9; *hi = 0;
    for (int a = from; a + w <= to; a += w / 2) {
        double p[256];
        int n = periods(s, a, a + w, p, 256);
        if (n < 2) continue;
        double m = mean(p, n);
        if (m < *lo) *lo = m;
        if (m > *hi) *hi = m;
    }
}

static double peak(const int16_t *s, int from, int to) {
    int m = 0;
    for (int i = from; i < to; i++) { int a = abs(s[i]); if (a > m) m = a; }
    return m;
}

static const double C4_PERIOD = RATE / 261.6256;   /* ~125.1 samples */

static void test_plain_note(void) {
    const uint8_t seq[] = { 60, 127, 0x81, 0x40, 0xff };   /* C4, velocity 127, 192 ticks */
    int n;
    int16_t *s = play(seq, sizeof seq, 60, &n);
    CHECK(n > 32000);
    double lo, hi;
    period_range(s, 3000, 24000, 2048, &lo, &hi);
    CHECK(fabs(lo - C4_PERIOD) < 1.5 && fabs(hi - C4_PERIOD) < 1.5);   /* steady, right pitch */
    CHECK(peak(s, 3000, 24000) > 3000);
    free(s);
}

static void test_vibrato(void) {
    /* depth 127, speed 16, type pitch, range 1 */
    const uint8_t seq[] = { 0xca, 127, 0xcb, 16, 0xcc, 0, 0xcd, 1, 60, 127, 0x81, 0x40, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 60, &n);
    double lo, hi;
    period_range(s, 3000, 24000, 1024, &lo, &hi);
    /* about +-1 semitone: periods swing by several percent around C4 */
    CHECK(hi / lo > 1.06);
    CHECK(lo < C4_PERIOD && hi > C4_PERIOD);
    free(s);
}

static void test_modulation_delay(void) {
    /* vibrato starts only after the delay (0xE0, 200 driver frames ~ 1 s): first part steady */
    const uint8_t seq[] = { 0xe0, 200, 0, 0xca, 127, 60, 127, 0x81, 0x40, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 60, &n);
    double lo, hi;
    period_range(s, 2000, 16000, 1024, &lo, &hi);
    CHECK(hi / lo < 1.03);
    free(s);
}

static void test_tremolo(void) {
    /* modulation type 1 = volume: loudness swings, pitch stays */
    const uint8_t seq[] = { 0xcc, 1, 0xca, 127, 60, 127, 0x81, 0x40, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 60, &n);
    double lo = 1e9, hi = 0;
    for (int a = 3000; a + 512 <= 24000; a += 256) {
        double p = peak(s, a, a + 512);
        if (p < lo) lo = p;
        if (p > hi) hi = p;
    }
    CHECK(hi / lo > 1.4);
    double plo, phi;
    period_range(s, 3000, 24000, 2048, &plo, &phi);
    CHECK(phi / plo < 1.03);
    free(s);
}

static double period_at(const int16_t *s, int from, int to) {
    double p[256];
    int n = periods(s, from, to, p, 256);
    return n > 2 ? mean(p, n) : 0;
}

static void test_portamento(void) {
    /* portamento from C3 (key 48), time 0 = the glide lasts the whole note (96 ticks ~ 1 s) */
    const uint8_t seq[] = { 0xc9, 48, 60, 127, 0x60, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 70, &n);
    double p0 = period_at(s, 1500, 5000), p1 = period_at(s, 15000, 18000), p2 = period_at(s, 29000, 32000);
    CHECK(p0 > C4_PERIOD * 1.6);                    /* starts near C3 (twice the period) */
    CHECK(p1 < p0 && p2 < p1);                      /* glides up */
    CHECK(p2 < C4_PERIOD * 1.1 && p2 > C4_PERIOD * 0.98);   /* nearly at C4 at the end */
    free(s);

    /* time 8: 8*8*768/2048 = 24 driver frames (~125 ms), then the note sits on C4 */
    const uint8_t timed[] = { 0xc9, 48, 0xcf, 8, 60, 127, 0x60, 0xff };
    s = play(timed, sizeof timed, 70, &n);
    CHECK(period_at(s, 300, 1800) > C4_PERIOD * 1.5);
    double lo, hi;
    period_range(s, 8000, 28000, 2048, &lo, &hi);
    CHECK(fabs(lo - C4_PERIOD) < 1.5 && fabs(hi - C4_PERIOD) < 1.5);
    free(s);
}

static void test_portamento_off(void) {
    /* 0xCE 0 switches it off again: the note starts on its own key */
    const uint8_t seq[] = { 0xc9, 48, 0xce, 0, 60, 127, 0x60, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 40, &n);
    double p[256];
    int a = periods(s, 1500, 5500, p, 256);
    CHECK(a > 4 && fabs(mean(p, a) - C4_PERIOD) < 2.0);
    free(s);
}

static void test_sweep(void) {
    /* sweep -768 = starts one octave below and glides up to the key over the note */
    const uint8_t seq[] = { 0xe3, 0x00, 0xfd, 60, 127, 0x60, 0xff };   /* 0xFD00 = -768 */
    int n;
    int16_t *s = play(seq, sizeof seq, 70, &n);
    double p0 = period_at(s, 1500, 5000), p1 = period_at(s, 15000, 18000), p2 = period_at(s, 29000, 32000);
    CHECK(p0 > C4_PERIOD * 1.6);
    CHECK(p1 < p0 && p2 < p1);
    CHECK(p2 < C4_PERIOD * 1.1);
    free(s);
}

/* direct channel (as the game uses for streams): PCM16 sine at 8.2 kHz, looped */
static int max_step(int interp) {
    const uint32_t data = 0x02040000u;
    for (int i = 0; i < 32; i++) w16(data + (uint32_t)i * 2, (uint16_t)(int16_t)lround(16000 * sin(6.283185307 * i / 32)));
    int16_t tmp[4096 * 2];
    sound_set_interpolation(interp);
    /* SETUP_CHANNEL_PCM ch 0, period 2048 (16.76 MHz / 2048 = 8182 Hz), 16 words, vol 127, pan 64,
     * PCM16, loop; then START_TIMER for channel 0 */
    w32(CMDL + 0, CMDL + 0x20); w32(CMDL + 4, 14);
    w32(CMDL + 8, 0u | 2048u << 16); w32(CMDL + 12, data); w32(CMDL + 16, 16u | 127u << 24); w32(CMDL + 20, 0u | 64u << 16 | 1u << 24 | 1u << 26);
    w32(CMDL + 0x20, 0); w32(CMDL + 0x24, 12); w32(CMDL + 0x28, 1); w32(CMDL + 0x2c, 0); w32(CMDL + 0x30, 0); w32(CMDL + 0x34, 0);
    while (sound_take_samples(tmp, 4096) > 0) {}
    sound_command_list(CMDL);
    int16_t prev = 0;
    int first = 1, m = 0, k;
    for (int f = 0; f < 10; f++) {
        sound_vblank();
        while ((k = sound_take_samples(tmp, 4096)) > 0)
            for (int i = 0; i < k; i++) {
                if (!first) { int d = abs(tmp[i * 2] - prev); if (d > m) m = d; }
                prev = tmp[i * 2]; first = 0;
            }
    }
    /* STOP_TIMER channel 0 */
    w32(CMDL + 0, 0); w32(CMDL + 4, 13); w32(CMDL + 8, 1); w32(CMDL + 16, 0);
    sound_command_list(CMDL);
    sound_set_interpolation(0);
    return m;
}

static void test_interpolation(void) {
    int hold = max_step(0), smooth = max_step(1);
    CHECK(hold > 0 && smooth > 0);
    /* 4 output samples per input sample: holding jumps by a whole input step, linear
     * interpolation by about a quarter of it */
    CHECK(smooth * 2 < hold);
}

static void test_clip_counter(void) {
    /* one PSG note at full volume stays below the clip limit */
    sound_take_clip_count();
    const uint8_t seq[] = { 60, 127, 0x60, 0xff };
    int n;
    free(play(seq, sizeof seq, 20, &n));
    CHECK(sound_take_clip_count() == 0);
}


/* BISR 0.2.6: plays `seq` and returns both channels interleaved (L, R) */
static int16_t *play_lr(const uint8_t *seq, size_t len, int frames, int *count) {
    memset(&mem[SEQ - 0x02000000u], 0xff, 256);
    memcpy(&mem[SEQ - 0x02000000u], seq, len);
    w32(CMDL + 0, 0); w32(CMDL + 4, 0); w32(CMDL + 8, 0); w32(CMDL + 12, SEQ); w32(CMDL + 16, 0); w32(CMDL + 20, BANK);
    int16_t tmp[4096 * 2];
    while (sound_take_samples(tmp, 4096) > 0) {}
    sound_command_list(CMDL);
    int16_t *out = malloc((size_t)frames * 600 * 2 * sizeof *out);
    int n = 0, k;
    for (int f = 0; f < frames; f++) {
        sound_vblank();
        while ((k = sound_take_samples(tmp, 4096)) > 0)
            for (int i = 0; i < k && n < frames * 600; i++) { out[n * 2] = tmp[i * 2]; out[n * 2 + 1] = tmp[i * 2 + 1]; n++; }
    }
    *count = n;
    return out;
}

static void stop_player0(void) {
    w32(CMDL + 0, 0); w32(CMDL + 4, 1); w32(CMDL + 8, 0);   /* STOP_SEQ player 0 */
    sound_command_list(CMDL);
    int16_t tmp[4096 * 2];
    for (int f = 0; f < 4; f++) { sound_vblank(); while (sound_take_samples(tmp, 4096) > 0) {} }
}

static void test_pan_lfo(void) {
    /* type 2 = pan, depth 127, range 1: the reference player scales pan like pitch (>>8), so
     * the note swings about 63 steps to each side. 0.2.5 used >>14 (a 1-step swing). */
    const uint8_t seq[] = { 0xcc, 2, 0xca, 127, 60, 127, 0x81, 0x40, 0xff };
    int n;
    int16_t *s = play_lr(seq, sizeof seq, 60, &n);
    double most_left = 1, most_right = 1;
    for (int a = 3000; a + 512 <= 24000; a += 256) {
        int l = 0, r = 0;
        for (int i = a; i < a + 512; i++) { if (abs(s[i * 2]) > l) l = abs(s[i * 2]); if (abs(s[i * 2 + 1]) > r) r = abs(s[i * 2 + 1]); }
        double q = (l + 1.0) / (r + 1.0);
        if (q > most_left) most_left = q;
        if (1.0 / q > most_right) most_right = 1.0 / q;
    }
    CHECK(most_left > 4.0 && most_right > 4.0);
    free(s);
    stop_player0();
}

static void test_sweep_sets_portamento(void) {
    /* 0xE3 turns portamento on (reference player): with sweep 0, the second note still glides
     * from the previous key (C3 -> C4, time 0 = over the note) */
    const uint8_t seq[] = { 0xe3, 0, 0, 48, 127, 0x30, 60, 127, 0x60, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 100, &n);
    /* note 2 starts after 48 ticks = 96 driver frames ~ 0.5 s ~ 16360 samples */
    double start = period_at(s, 17000, 20000), end = period_at(s, 45000, 48000);
    CHECK(start > C4_PERIOD * 1.5);
    CHECK(end < C4_PERIOD * 1.1);
    free(s);
    stop_player0();
    /* and 0xCE 0 after 0xE3 switches the sweep off: the note starts on its key */
    const uint8_t off[] = { 0xe3, 0x00, 0xfd, 0xce, 0, 60, 127, 0x60, 0xff };
    s = play(off, sizeof off, 40, &n);
    CHECK(fabs(period_at(s, 1500, 5500) - C4_PERIOD) < 2.0);
    free(s);
    stop_player0();
}

static void test_tremolo_never_louder(void) {
    /* the driver clamps the summed volume at full: tremolo can only make a full note quieter */
    const uint8_t plain[] = { 60, 127, 0x81, 0x40, 0xff };
    const uint8_t trem[] = { 0xcc, 1, 0xca, 127, 60, 127, 0x81, 0x40, 0xff };
    int n;
    int16_t *s = play(plain, sizeof plain, 60, &n);
    double full = peak(s, 3000, 24000);
    free(s); stop_player0();
    s = play(trem, sizeof trem, 60, &n);
    CHECK(peak(s, 3000, 24000) <= full + 2);
    free(s); stop_player0();
}

static void test_master_volume(void) {
    const uint8_t seq[] = { 60, 127, 0x81, 0x40, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 30, &n);
    double full = peak(s, 3000, 15000);
    free(s); stop_player0();
    w32(CMDL + 0, 0); w32(CMDL + 4, 23); w32(CMDL + 8, 64);   /* MASTER_VOLUME 64 */
    sound_command_list(CMDL);
    s = play(seq, sizeof seq, 30, &n);
    double half = peak(s, 3000, 15000);
    CHECK(fabs(half / full - 64.0 / 127.0) < 0.02);
    free(s); stop_player0();
    w32(CMDL + 0, 0); w32(CMDL + 4, 23); w32(CMDL + 8, 127);
    sound_command_list(CMDL);
}

static void test_tie_restarts_lfo(void) {
    /* tie mode; vibrato after a delay of 80 driver frames. Note 1 lasts 48 ticks (96 frames), so
     * its vibrato has started when the tied note 2 begins; the tied note restarts the LFO and its
     * delay (reference player), so note 2 is steady for its first 80 frames. */
    const uint8_t seq[] = { 0xc8, 1, 0xe0, 80, 0, 0xca, 127, 60, 127, 0x30, 60, 127, 0x60, 0xff };
    int n;
    int16_t *s = play(seq, sizeof seq, 100, &n);
    double lo, hi;
    period_range(s, 14500, 16300, 512, &lo, &hi);   /* end of note 1: vibrato running */
    CHECK(hi / lo > 1.02);
    period_range(s, 17000, 29000, 1024, &lo, &hi);  /* start of note 2: steady */
    CHECK(hi / lo < 1.02);
    free(s);
    stop_player0();
}

static void test_long_run_and_stop(void) {
    /* 10 minutes of a looping sequence: the number of samples matches the DS clock exactly
     * (no drift: 32728 Hz from 33.513982 MHz, 560190 cycles per frame), nothing clips, and after
     * STOP_SEQ the output is silent and every channel is free. */
    const uint8_t seq[] = { 0xca, 60, 0xcb, 30, 60, 100, 0x30, 64, 100, 0x30, 0x94, 0, 0, 0 };   /* ...jump to start */
    memset(&mem[SEQ - 0x02000000u], 0xff, 256);
    memcpy(&mem[SEQ - 0x02000000u], seq, sizeof seq);
    w32(CMDL + 0, 0); w32(CMDL + 4, 0); w32(CMDL + 8, 0); w32(CMDL + 12, SEQ); w32(CMDL + 16, 0); w32(CMDL + 20, BANK);
    int16_t tmp[4096 * 2];
    while (sound_take_samples(tmp, 4096) > 0) {}
    sound_take_clip_count();
    sound_command_list(CMDL);
    const int frames = 36000;
    long long got = 0; int k, maxabs = 0;
    for (int f = 0; f < frames; f++) {
        sound_vblank();
        while ((k = sound_take_samples(tmp, 4096)) > 0) {
            got += k;
            for (int i = 0; i < k * 2; i++) if (abs(tmp[i]) > maxabs) maxabs = abs(tmp[i]);
        }
    }
    double expect = (double)frames * 560190.0 * 32728.0 / 33513982.0;
    CHECK(fabs((double)got - expect) <= 2.0);
    CHECK(maxabs > 1000);
    CHECK(sound_take_clip_count() == 0);
    w32(CMDL + 0, 0); w32(CMDL + 4, 1); w32(CMDL + 8, 0);
    sound_command_list(CMDL);
    sound_vblank(); while (sound_take_samples(tmp, 4096) > 0) {}
    sound_vblank();
    int silent = 1;
    while ((k = sound_take_samples(tmp, 4096)) > 0) for (int i = 0; i < k * 2; i++) if (tmp[i]) silent = 0;
    CHECK(silent);
}

/* BISR 0.2.7: a stopped sequence's notes fade out with the volume they had, even when a new
 * sequence takes over the same track slot at once (before 0.2.7 they took the new track's
 * volume: here 0, so they were cut off). */
static void test_release_after_track_reuse(void) {
    w8(BANK + 0x48, 100);   /* slow release (~1.6 s) */
    static const uint8_t a[] = { 0x3c, 0x7f, 0x00, 0x80, 0x7f, 0x80, 0x7f, 0xff };   /* endless note */
    int n;
    int16_t *s = play_lr(a, sizeof a, 20, &n);
    double before = peak(s, (n - 547) * 2, n * 2);   /* last frame, both channels */
    free(s);
    static const uint8_t b[] = { 0xc1, 0x00, 0x80, 0x7f, 0x80, 0x7f, 0xff };   /* track volume 0, wait */
    memcpy(&mem[SEQ + 0x100 - 0x02000000u], b, sizeof b);
    w32(CMDL + 0, CMDL + 0x20); w32(CMDL + 4, 1); w32(CMDL + 8, 0);                 /* STOP_SEQ 0 */
    w32(CMDL + 0x20, 0); w32(CMDL + 0x24, 0); w32(CMDL + 0x28, 0);                  /* START_SEQ 0 */
    w32(CMDL + 0x2c, SEQ); w32(CMDL + 0x30, 0x100); w32(CMDL + 0x34, BANK);
    sound_command_list(CMDL);
    int16_t tmp[4096 * 2], left[2048];
    int k, m = 0;
    for (int f = 0; f < 2; f++) {   /* the new sequence's first tick comes ~5 ms into frame 1 */
        sound_vblank();
        while ((k = sound_take_samples(tmp, 4096)) > 0)
            for (int i = 0; i < k && m < 2048; i++) left[m++] = tmp[i * 2];
    }
    double after = peak(left, m / 2, m);   /* second frame */
    CHECK(before > 1000);
    CHECK(after > before * 0.6);   /* still fading, not cut off */
    stop_player0();
    w8(BANK + 0x48, 127);
}

/* BISR 0.2.7: velocity 1 is very quiet but not silent; velocity 0 is silent */
static void wait_for_silence(void) {   /* earlier tests can leave notes in a slow release */
    stop_player0();
    int16_t tmp[4096 * 2];
    for (int f = 0, loud = 1; f < 1200 && loud; f++) {
        sound_vblank();
        loud = 0;
        int k;
        while ((k = sound_take_samples(tmp, 4096)) > 0)
            for (int i = 0; i < k * 2; i++) if (tmp[i]) loud = 1;
    }
}


/* BISR 0.2.9: mixer level and pan as on the hardware */
static void psg_direct(int chn, int vol, int pan, int start) {
    uint32_t timer = 0x10000u - 2048u;
    if (start) {
        w32(CMDL + 0, CMDL + 0x20); w32(CMDL + 4, 15);   /* SETUP_CHANNEL_PSG, then START_TIMER */
        w32(CMDL + 8, (uint32_t)chn | 3u << 8 | timer << 16);
        w32(CMDL + 12, (uint32_t)vol | (uint32_t)pan << 16); w32(CMDL + 16, 0); w32(CMDL + 20, 0);
        w32(CMDL + 0x20, 0); w32(CMDL + 0x24, 12); w32(CMDL + 0x28, 1u << chn);
        w32(CMDL + 0x2c, 0); w32(CMDL + 0x30, 0); w32(CMDL + 0x34, 0);
    } else {
        w32(CMDL + 0, 0); w32(CMDL + 4, 13); w32(CMDL + 8, 1u << chn);   /* STOP_TIMER */
        w32(CMDL + 12, 0); w32(CMDL + 16, 0); w32(CMDL + 20, 0);
    }
    sound_command_list(CMDL);
}
static void peaks_lr(int frames, int *pl_, int *pr_) {
    int16_t tmp[4096 * 2];
    int k, l = 0, r = 0;
    for (int f = 0; f < frames; f++) {
        sound_vblank();
        while ((k = sound_take_samples(tmp, 4096)) > 0)
            for (int i = 0; i < k; i++) {
                if (abs(tmp[i * 2]) > l) l = abs(tmp[i * 2]);
                if (abs(tmp[i * 2 + 1]) > r) r = abs(tmp[i * 2 + 1]);
            }
    }
    *pl_ = l; *pr_ = r;
}
static void test_ds_level_and_pan(void) {
    int l, r;
    wait_for_silence();
    sound_take_clip_count();
    /* one channel, volume 127, pan 64, master volume 127:
     * 0x7fff * 127/128 * 64/128 * 127/128 = 16128 on both sides */
    psg_direct(8, 127, 64, 1);
    peaks_lr(10, &l, &r);
    printf("  one PSG channel, volume 127, centre: L %d R %d (DS: 16128)\n", l, r);
    CHECK(l == r);
    CHECK(abs(l - 16128) <= 2);
    psg_direct(8, 0, 0, 0);
    /* pan 0 and 127: (128-p)/128 and p/128 */
    psg_direct(8, 127, 0, 1);
    peaks_lr(10, &l, &r);
    CHECK(abs(l - 32257) <= 2 && r == 0);
    psg_direct(8, 0, 0, 0);
    psg_direct(8, 127, 127, 1);
    peaks_lr(10, &l, &r);
    CHECK(abs(l - 252) <= 2 && abs(r - 32005) <= 2);
    psg_direct(8, 0, 0, 0);
    CHECK(sound_take_clip_count() == 0);
    /* three loud channels in phase: 48384 does not fit, the DS clips (counted) */
    for (int c = 8; c <= 10; c++) psg_direct(c, 127, 64, 1);
    peaks_lr(10, &l, &r);
    uint32_t clips = sound_take_clip_count();
    printf("  three PSG channels: L %d R %d, %u samples clipped\n", l, r, (unsigned)clips);
    CHECK(l >= 32767 && clips > 0);
    /* BIS_AUDIO_HEADROOM: the old halved level, no clipping */
    sound_set_headroom(1);
    peaks_lr(10, &l, &r);
    sound_take_clip_count();
    peaks_lr(10, &l, &r);
    CHECK(abs(l - 24192) <= 3 && sound_take_clip_count() == 0);
    sound_set_headroom(0);
    for (int c = 8; c <= 10; c++) psg_direct(c, 0, 0, 0);
    peaks_lr(4, &l, &r);
}


/* BISR 0.2.9: slow attack (0xD0 10 = rate 245/256 per 5.2 ms driver frame): the level rises
 * without steps backwards, is still below -12 dB after 25 frames (~4270 samples) and within
 * 2 dB of full after 100 frames (~17000 samples) */
static void test_slow_attack(void) {
    const uint8_t plain[] = { 60, 127, 0x81, 0x40, 0xff };
    const uint8_t slow[] = { 0xd0, 10, 60, 127, 0x81, 0x40, 0xff };
    int n;
    wait_for_silence();
    int16_t *s = play(plain, sizeof plain, 60, &n);
    double full = peak(s, 20000, 30000);
    free(s); stop_player0();
    s = play(slow, sizeof slow, 60, &n);
    double prev = 0;
    int backwards = 0;
    for (int w = 0; w + 1024 <= 30000; w += 1024) {
        double p = peak(s, w, w + 1024);
        if (p + 2 < prev) backwards++;
        prev = p;
    }
    double early = peak(s, 3800, 4800), later = peak(s, 17000, 18000);
    printf("  slow attack: %.0f%% of full after ~25 frames, %.0f%% after ~100\n", 100 * early / full, 100 * later / full);
    CHECK(backwards == 0);
    CHECK(early < full / 4 && early > 0);
    CHECK(later > full * 0.79);
    free(s); stop_player0();
}


/* BISR 0.3.0: 30 minutes (108000 DS frames) of a looping sequence with vibrato plus six
 * direct PSG channels at the same time (heavy load): the sample count matches the DS clock
 * exactly (no drift), nothing clips, the output never stops, and everything is silent after
 * stopping. Also reports the mixing cost per DS frame on this machine. */
static void test_30_minutes_heavy(void) {
    const uint8_t seq[] = { 0xca, 60, 0xcb, 30, 60, 100, 0x30, 64, 100, 0x30, 0x94, 0, 0, 0 };
    memset(&mem[SEQ - 0x02000000u], 0xff, 256);
    memcpy(&mem[SEQ - 0x02000000u], seq, sizeof seq);
    wait_for_silence();
    int16_t tmp[4096 * 2];
    while (sound_take_samples(tmp, 4096) > 0) {}
    sound_take_clip_count();
    w32(CMDL + 0, 0); w32(CMDL + 4, 0); w32(CMDL + 8, 0); w32(CMDL + 12, SEQ); w32(CMDL + 16, 0); w32(CMDL + 20, BANK);
    sound_command_list(CMDL);
    for (int c = 8; c <= 13; c++) psg_direct(c, 20, 16 + 16 * (c - 8), 1);
    const int frames = 108000;
    long long got = 0;
    int k, silent_frames = 0, longest_silence = 0;
    clock_t t0 = clock();
    for (int f = 0; f < frames; f++) {
        sound_vblank();
        int loud = 0;
        while ((k = sound_take_samples(tmp, 4096)) > 0) {
            got += k;
            for (int i = 0; i < k * 2 && !loud; i++) loud = abs(tmp[i]) > 100;
        }
        silent_frames = loud ? 0 : silent_frames + 1;
        if (silent_frames > longest_silence) longest_silence = silent_frames;
    }
    double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
    double expect = (double)frames * 560190.0 * 32728.0 / 33513982.0;
    uint32_t clips = sound_take_clip_count();
    printf("  30 min heavy load: %lld samples (expected %.1f), %u clipped, longest silence %d frames, "
           "%.1f us mixing per DS frame\n", got, expect, (unsigned)clips, longest_silence, 1e6 * secs / frames);
    CHECK(fabs((double)got - expect) <= 2.0);
    CHECK(clips == 0);
    CHECK(longest_silence == 0);
    for (int c = 8; c <= 13; c++) psg_direct(c, 0, 0, 0);
    stop_player0();
    sound_vblank();
    while ((k = sound_take_samples(tmp, 4096)) > 0) {}
    wait_for_silence();
    int maxabs = 0;
    for (int f = 0; f < 10; f++) {
        sound_vblank();
        while ((k = sound_take_samples(tmp, 4096)) > 0)
            for (int i = 0; i < k * 2; i++) if (abs(tmp[i]) > maxabs) maxabs = abs(tmp[i]);
    }
    CHECK(maxabs == 0);
}

static void test_lowest_velocity(void) {
    wait_for_silence();
    const uint8_t quiet[] = { 60, 1, 0x81, 0x40, 0xff }, mute[] = { 60, 0, 0x81, 0x40, 0xff };
    int n;
    int16_t *s = play(quiet, sizeof quiet, 30, &n);
    double q = peak(s, 3000, 15000);
    free(s);
    wait_for_silence();
    s = play(mute, sizeof mute, 30, &n);
    double m = peak(s, 3000, 15000);
    free(s);
    stop_player0();
    printf("velocity 1 peak %.0f, velocity 0 peak %.0f\n", q, m);
    CHECK(q > 0 && q < 64);
    CHECK(m == 0);
    /* velocity 3 (-65 dB) uses the same 7-bit hardware step as velocity 1 (-72 dB) */
    const uint8_t three[] = { 60, 3, 0x81, 0x40, 0xff };
    wait_for_silence();
    s = play(three, sizeof three, 30, &n);
    double t3 = peak(s, 3000, 15000);
    free(s);
    wait_for_silence();
    CHECK(t3 == q);
}

/* BISR 0.2.7: pitch bend rounds down (bend*range >> 1): -127 with range 1 = -64/64 semitone */
static void test_pitch_bend_rounding(void) {
    wait_for_silence();
    const uint8_t seq[] = { 0xc5, 1, 0xc4, 0x81, 60, 127, 0x81, 0x40, 0xff };   /* bend -127 */
    int n;
    int16_t *s = play(seq, sizeof seq, 60, &n);
    int first = -1, last = -1, count = 0;
    for (int i = 3001; i < 30000; i++)
        if (s[i - 1] <= 0 && s[i] > 0) { if (first < 0) first = i; else count++; last = i; }
    double per = count ? (double)(last - first) / count : 0;
    double want = C4_PERIOD * pow(2.0, 64.0 / 768.0), old = C4_PERIOD * pow(2.0, 63.0 / 768.0);
    printf("pitch bend -127/range 1: period %.4f samples (expected %.4f, truncating %.4f)\n", per, want, old);
    CHECK(fabs(per - want) < fabs(per - old));
    free(s);
    stop_player0();
}

static void test_queue(void) {
    /* every sample is handed out once; a small max returns exactly max */
    const uint8_t seq[] = { 60, 127, 0x81, 0x40, 0xff };
    int n;
    free(play(seq, sizeof seq, 1, &n));
    int16_t buf[4096 * 2];
    sound_vblank();
    int got = sound_take_samples(buf, 100);
    CHECK(got == 100);
    int rest = sound_take_samples(buf, 4096);
    CHECK(rest > 400 && rest < 500);   /* one DS frame = 547 samples */
    CHECK(sound_take_samples(buf, 4096) == 0);
    /* nobody takes the sound for 4 s (ring holds 2 s): no crash, the queue stays bounded */
    for (int f = 0; f < 240; f++) sound_vblank();
    long total = 0;
    while ((got = sound_take_samples(buf, 4096)) > 0) total += got;
    CHECK(total > 0 && total <= 65536);
}

int main(void) {
    make_bank();
    test_plain_note();
    test_vibrato();
    test_modulation_delay();
    test_tremolo();
    test_portamento();
    test_portamento_off();
    test_sweep();
    test_interpolation();
    test_clip_counter();
    test_ds_level_and_pan();
    test_slow_attack();
    test_pan_lfo();
    test_sweep_sets_portamento();
    test_tremolo_never_louder();
    test_master_volume();
    test_tie_restarts_lfo();
    test_long_run_and_stop();
    test_release_after_track_reuse();
    test_lowest_velocity();
    test_pitch_bend_rounding();
    test_queue();
    test_30_minutes_heavy();   /* last: shifts the driver's timing phase */
    if (failures) { fprintf(stderr, "%d check(s) failed\n", failures); return 1; }
    puts("OK - sound driver (synthetic sequences): pitch, vibrato, tremolo, pan LFO, portamento, sweep, master volume, tie, 10-min run, stop, release after track reuse, lowest velocity, pitch bend rounding, queue, DS level/pan/clipping, slow attack, 30 min heavy load");
    return 0;
}
