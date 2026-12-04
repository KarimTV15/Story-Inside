/* BISR 0.2.7: robustness test of the ARM7 sound driver replacement (sound.c) with random
 * synthetic input. No game data.
 *
 * The game talks to the driver through command lists in main memory and gives it sequence,
 * bank and wave data to read. This test generates random but plausibly structured data of
 * that kind (instrument banks, wave archives with sample data near the end of memory,
 * sequences made of valid and invalid commands, command lists with random arguments),
 * runs the driver for many DS frames and checks that it
 *   - never reads or writes outside the memory it was given (run it under
 *     AddressSanitizer/UndefinedBehaviorSanitizer: the CMake option BISR_SANITIZE does),
 *   - never hangs (every frame must finish within a time limit),
 *   - always produces exactly the number of samples the DS clock asks for,
 *   - falls silent once every player and channel is stopped.
 *
 * Usage: bis_test_sound_fuzz [iterations] [seed]. Fixed default seed: reproducible. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "platform.h"
#include "sound.h"

#define MEM_BASE 0x02000000u
#define MEM_SIZE 0x400000u
static uint8_t *mem;   /* heap allocation: AddressSanitizer catches reads past its end */
uint8_t *platform_mem(uint32_t a) { return a >= MEM_BASE && a < MEM_BASE + MEM_SIZE ? &mem[a - MEM_BASE] : NULL; }
void arm7_reply(uint32_t tag, uint32_t flag, uint32_t data) { (void)tag; (void)flag; (void)data; }
void hle_hit(HleCat cat, const char *what) { (void)cat; (void)what; }

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static uint64_t rs;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rn(uint32_t n) { return n ? rnd() % n : 0; }

static void w8(uint32_t a, uint8_t v) { if (a >= MEM_BASE && a < MEM_BASE + MEM_SIZE) mem[a - MEM_BASE] = v; }
static void w16(uint32_t a, uint16_t v) { w8(a, (uint8_t)v); w8(a + 1, (uint8_t)(v >> 8)); }
static void w32(uint32_t a, uint32_t v) { w16(a, (uint16_t)v); w16(a + 2, (uint16_t)(v >> 16)); }

#define BANK 0x02100000u
#define WARC 0x02180000u
#define SEQ  0x02200000u
#define CMDL 0x02300000u
#define SHARED 0x02380000u

/* an address that is usually valid, sometimes right at the end of memory or outside it */
static uint32_t addr(void) {
    switch (rn(8)) {
    case 0: return MEM_BASE + MEM_SIZE - 1 - rn(4096);   /* end of memory: long reads overrun */
    case 1: return rnd() << 16 | rnd();                   /* anything */
    case 2: return 0;
    default: return MEM_BASE + 0x100000u + rn(0x2f0000u);
    }
}

static void make_bank(void) {
    uint32_t progs = 1 + rn(8);
    w32(BANK + 0x38, rn(4) ? progs : rnd());
    for (int a = 0; a < 4; a++) w32(BANK + 0x18 + (uint32_t)a * 8, rn(4) ? WARC + (uint32_t)a * 0x10000u : addr());
    for (uint32_t p = 0; p < progs; p++) {
        uint32_t off = 0x100 + p * 0x200;
        uint32_t type = rn(6) ? 1 + rn(4) : (rn(2) ? 16 : 17);
        w32(BANK + 0x3c + p * 4, type | off << 8);
        for (uint32_t k = 0; k < 0x200; k++) w8(BANK + off + k, (uint8_t)rnd());
        if (type < 16) {
            w16(BANK + off, (uint16_t)rn(4));       /* wave index (or PSG duty) */
            w16(BANK + off + 2, (uint16_t)rn(5));   /* wave archive (4 = invalid) */
        }
    }
    for (int a = 0; a < 4; a++) {   /* wave archives: 4 waves each, some ending past memory */
        uint32_t arc = WARC + (uint32_t)a * 0x10000u;
        w32(arc + 0x38, 4);
        for (uint32_t i = 0; i < 4; i++) {
            uint32_t wv = rn(3) ? 0x100 + i * 0x400 : (MEM_BASE + MEM_SIZE - 64 - rn(2000)) - arc;
            w32(arc + 0x3c + i * 4, wv);
            uint32_t w = arc + wv;
            w8(w, (uint8_t)(rn(5) ? rn(3) : rnd()));           /* format (sometimes invalid) */
            w8(w + 1, (uint8_t)rn(2));                          /* loop */
            w16(w + 4, (uint16_t)(rn(8) ? 200 + rn(2000) : rnd()));   /* timer */
            w16(w + 6, (uint16_t)rn(64));                       /* loop start (words) */
            w32(w + 8, rn(4) ? rn(256) : rnd());                /* length (words; sometimes huge) */
            for (uint32_t k = 12; k < 0x3f4 && w + k < MEM_BASE + MEM_SIZE; k++) w8(w + k, (uint8_t)rnd());
        }
    }
}

/* a random sequence: notes, waits, jumps, calls, loops, variables, effect commands */
static void make_seq(uint32_t at, uint32_t len) {
    static const uint8_t cmds[] = { 0x80, 0x81, 0x93, 0x94, 0x95, 0xa0, 0xa1, 0xa2, 0xb0, 0xb1, 0xb2, 0xb3,
        0xb4, 0xb5, 0xb6, 0xb8, 0xbd, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca,
        0xcb, 0xcc, 0xcd, 0xce, 0xcf, 0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xe0, 0xe1, 0xe3, 0xfc, 0xfd,
        0xfe, 0xff };
    uint32_t p = at;
    while (p < at + len) {
        int r = (int)rn(10);
        if (r < 4) { w8(p++, (uint8_t)rn(128)); w8(p++, (uint8_t)rn(128)); w8(p++, (uint8_t)rn(48)); }
        else if (r < 9) {
            w8(p++, cmds[rn(sizeof cmds)]);
            int n = (int)rn(4);
            for (int i = 0; i < n; i++) w8(p++, (uint8_t)(rn(3) ? rn(64) : rnd()));
        } else w8(p++, (uint8_t)rnd());
    }
}

static int16_t buf[8192 * 2];
static long drain(void) {
    long n = 0;
    int k;
    while ((k = sound_take_samples(buf, 8192)) > 0) n += k;
    return n;
}

static void command_list(int count) {
    uint32_t c = CMDL;
    for (int i = 0; i < count; i++) {
        uint32_t next = i + 1 < count ? c + 0x20 : 0;
        w32(c, next);
        uint32_t id = rn(6) ? rn(34) : rnd();
        w32(c + 4, id);
        uint32_t a0 = rn(3) ? rn(16) : rnd();
        if (id == 29) a0 = rn(4) ? SHARED : addr();
        uint32_t a1 = rn(2) ? SEQ + rn(0x800) : addr();
        uint32_t a2 = rn(3) ? rn(0x100) : rnd();
        uint32_t a3 = rn(3) ? BANK : addr();
        if (id == 5) a1 = rn(4) ? rn(64) : rnd();   /* SKIP_SEQ: tick count */
        w32(c + 8, a0); w32(c + 12, a1); w32(c + 16, a2); w32(c + 20, a3);
        c = next;
    }
    sound_command_list(CMDL);
}

static void stop_everything(void) {
    uint32_t c = CMDL;
    for (int p = 0; p < 16; p++, c += 0x20) {
        w32(c, c + 0x20); w32(c + 4, 1); w32(c + 8, (uint32_t)p);
    }
    w32(c, c + 0x20); w32(c + 4, 27); w32(c + 8, 0xffff);   /* unlock all */
    c += 0x20;
    w32(c, c + 0x20); w32(c + 4, 13); w32(c + 8, 0xffff); w32(c + 16, 0xff);   /* stop timers */
    c += 0x20;
    w32(c, 0); w32(c + 4, 28); w32(c + 8, 0xffff);   /* stop unlocked channels */
    sound_command_list(CMDL);
}

int main(int argc, char **argv) {
    long iterations = argc > 1 ? atol(argv[1]) : 300;
    rs = argc > 2 ? strtoull(argv[2], NULL, 0) : 0x9e3779b97f4a7c15ull;
    mem = calloc(MEM_SIZE, 1);
    if (!mem) return 2;
    long frames = 0, samples = 0;
    double worst = 0;
    for (long it = 0; it < iterations; it++) {
        sound_set_interpolation((int)rn(2));
        make_bank();
        make_seq(SEQ, 0x1000);
        int nframes = 30 + (int)rn(90);
        for (int f = 0; f < nframes; f++) {
            if (rn(6) == 0) command_list(1 + (int)rn(12));
            clock_t t0 = clock();
            sound_vblank();
            double ms = (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC;
            if (ms > worst) worst = ms;
            samples += drain();
            frames++;
        }
        stop_everything();
        for (int f = 0; f < 4; f++) { sound_vblank(); samples += drain(); frames++; }
        /* after STOP for everything only channels in release may remain; give them 2 s */
        int silent = 0;
        for (int f = 0; f < 120 && !silent; f++) {
            sound_vblank(); frames++;
            int k, loud = 0;
            while ((k = sound_take_samples(buf, 8192)) > 0) {
                samples += k;
                for (int i = 0; i < k * 2; i++) if (buf[i] != 0) loud = 1;
            }
            silent = !loud;
        }
        if (!silent) { fprintf(stderr, "iteration %ld: still sound 2 s after stopping everything\n", it); failures++; }
    }
    /* the mixer runs from the DS clock: exactly 32728 samples per 33513982 cycles */
    long expect = (long)((unsigned long long)frames * 560190ull * 32728ull / 33513982ull);
    CHECK(samples >= expect - 2 && samples <= expect + 2);
    CHECK(worst < 2000.0);   /* a frame must never take seconds (endless sequence loops) */
    printf("%s - sound driver fuzz: %ld iterations, %ld frames, %ld samples, slowest frame %.1f ms\n",
           failures ? "FAILED" : "OK", iterations, frames, samples, worst);
    free(mem);
    return failures ? 1 : 0;
}
