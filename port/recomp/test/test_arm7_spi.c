/* BISR: tests for the ARM7 touch screen / microphone replacement (arm7_spi.c).
 *
 * Runs without a ROM: memory is a flat fake, the PXI receive FIFO is captured.
 * The ARM9 side is modelled from the NitroSDK packet format (see arm7_spi.c). */
#include <stdio.h>
#include <string.h>
#include "recomp.h"
#include "platform.h"
#include "arm7_spi.h"

/* ---------------------------------------------------------------- fakes */

static uint8_t mem[0x400000];   /* 0x02000000..0x023fffff (main RAM mirror covers 0x027f....) */
static uint8_t *at(uint32_t a) { return &mem[a & 0x3fffff]; }
uint8_t rd8(uint32_t a) { return *at(a); }
uint16_t rd16(uint32_t a) { return (uint16_t)(rd8(a) | rd8(a + 1) << 8); }
uint32_t rd32(uint32_t a) { return rd16(a) | (uint32_t)rd16(a + 2) << 16; }
void wr8(uint32_t a, uint32_t v) { *at(a) = (uint8_t)v; }
void wr16(uint32_t a, uint32_t v) { wr8(a, v); wr8(a + 1, v >> 8); }
void wr32(uint32_t a, uint32_t v) { wr16(a, v); wr16(a + 2, v >> 16); }
void hle_hit(HleCat cat, const char *what) { (void)cat; (void)what; }

static uint32_t fifo[256];
static unsigned fifo_n;
void arm7_reply(uint32_t tag, uint32_t flag, uint32_t data) {
    if (fifo_n < 256) fifo[fifo_n++] = (tag & 0x1f) | (flag & 1) << 5 | data << 6;
}
unsigned arm7_recv_count(void) { return fifo_n; }

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void reset(void) {
    memset(mem, 0, sizeof mem);
    fifo_n = 0;
    arm7_spi_reset();
}

#define START 0x02000000u
#define END   0x01000000u
#define IDX(i) ((uint32_t)(i) << 16)

static uint32_t reply_data(unsigned i) { return fifo[i] >> 6; }
static unsigned reply_tag(unsigned i) { return fifo[i] & 0x1f; }

/* ---------------------------------------------------------------- ARM9 model */

/* What TPi_TpCallback does with a reply (SDK behaviour): command 0x10 copies
 * touch_panel into the next ring slot. Returns the decoded raw sample. */
typedef struct { unsigned x, y, touch, validity; } TpData;
static TpData decode_touch_panel(void) {
    uint32_t w = rd16(SPI_TOUCH_PANEL_BUF) | (uint32_t)rd16(SPI_TOUCH_PANEL_BUF + 2) << 16;
    TpData d = { w & 0xfff, (w >> 12) & 0xfff, (w >> 24) & 1, (w >> 25) & 3 };
    return d;
}

/* Calibrated point as the game computes it (NitroSDK TP fixed-point model:
 * dot size in 1/256 raw units, origin in 1/4 raw units, inverse dot size
 * 2^28 / dot size), from the calibration points in the firmware user settings. */
static int cal_axis(unsigned raw, int raw1, int raw2, int d1, int d2, int max) {
    int32_t dot = (int32_t)((uint32_t)(raw1 - raw2) << 8) / (d1 - d2);
    int32_t origin = (int16_t)((((raw1 + raw2) << 8) - (d1 + d2) * dot) >> 7);
    int32_t inv = (int32_t)(0x10000000u / (uint32_t)dot);
    uint16_t v = (uint16_t)((((uint64_t)(raw << 2) - (uint64_t)(int64_t)origin) * (uint64_t)(int64_t)inv) >> 22);
    if ((int16_t)v < 0) return 0;
    if ((int16_t)v > max) return max;
    return (int16_t)v;
}

static void calibrate(unsigned rx, unsigned ry, int *x, int *y) {
    uint32_t c = SPI_TP_CALIB_ADDR;
    *x = cal_axis(rx, rd16(c), rd16(c + 6), rd8(c + 4), rd8(c + 10), 255);
    *y = cal_axis(ry, rd16(c + 2), rd16(c + 8), rd8(c + 5), rd8(c + 11), 191);
}

/* ---------------------------------------------------------------- tests */

static void test_calibration(void) {
    puts("1. Kalibrierung: jedes Pixel kommt unveraendert zurueck");
    reset();
    arm7_spi_init_firmware();
    CHECK(rd16(SPI_TP_CALIB_ADDR) != 0);
    for (int y = 0; y < 192; y++) {
        for (int x = 0; x < 256; x++) {
            HostInput in = { 1, x, y, 0 };
            uint32_t w = arm7_spi_touch_word(&in);
            int cx, cy;
            calibrate(w & 0xfff, (w >> 12) & 0xfff, &cx, &cy);
            if (cx != x || cy != y) { CHECK(cx == x && cy == y); printf("     Pixel %d,%d -> %d,%d\n", x, y, cx, cy); return; }
        }
    }
}

static void test_touch_word(void) {
    puts("2. Touch-Datenwort (SPITpData)");
    HostInput up = { 0, 100, 50, 0 };
    CHECK(arm7_spi_touch_word(&up) == 0);
    HostInput down = { 1, 0, 0, 0 };
    uint32_t w = arm7_spi_touch_word(&down);
    CHECK((w >> 24 & 1) == 1);       /* touch */
    CHECK((w >> 25 & 3) == 0);       /* validity: valid */
    CHECK((w & 0xfff) == 8 && ((w >> 12) & 0xfff) == 8);
    HostInput corner = { 1, 255, 191, 0 };
    w = arm7_spi_touch_word(&corner);
    CHECK((w & 0xfff) == 255 * 16 + 8);
    CHECK(((w >> 12) & 0xfff) == 191 * 16 + 8);
}

static void test_auto_sampling(void) {
    puts("3. Auto-Abtastung: eine Messung pro Frame, wie startTouchSampling sie anfordert");
    reset();
    /* TP_RequestAutoSamplingStartAsync(vcount 191, frequency 1): two packets */
    arm7_spi_tp_command(START | IDX(0) | 0x01u << 8 | 1);
    CHECK(fifo_n == 0);                              /* reply only after the END packet */
    arm7_spi_tp_command(END | IDX(1) | 191);
    CHECK(fifo_n == 1 && reply_tag(0) == 6);
    CHECK(reply_data(0) == (END | 0x8000u | 0x01u << 8 | 0));   /* AUTO_ON, success */
    CHECK(arm7_spi_tp_auto_active());

    fifo_n = 0;
    HostInput in = { 1, 40, 120, 0 };
    arm7_spi_set_input(&in);
    arm7_spi_vblank();
    CHECK(fifo_n == 1);
    CHECK(((reply_data(0) >> 8) & 0x7f) == 0x10);    /* TP_AUTO_SAMPLING */
    TpData d = decode_touch_panel();
    int x, y;
    arm7_spi_init_firmware();
    calibrate(d.x, d.y, &x, &y);
    CHECK(d.touch == 1 && d.validity == 0 && x == 40 && y == 120);

    fifo_n = 0;
    HostInput none = { 0, 0, 0, 0 };
    arm7_spi_set_input(&none);
    arm7_spi_vblank();
    CHECK(fifo_n == 1);
    d = decode_touch_panel();
    CHECK(d.touch == 0);

    /* Stop: single packet */
    fifo_n = 0;
    arm7_spi_tp_command(START | END | 0x02u << 8);
    CHECK(fifo_n == 1 && reply_data(0) == (END | 0x8000u | 0x02u << 8));
    CHECK(!arm7_spi_tp_auto_active());
    fifo_n = 0;
    arm7_spi_vblank();
    CHECK(fifo_n == 0);                               /* no samples after stop */
}

static void test_auto_sampling_backpressure(void) {
    puts("4. Auto-Abtastung staut die FIFO nicht auf");
    reset();
    arm7_spi_tp_command(START | 0x01u << 8 | 1);
    arm7_spi_tp_command(END | IDX(1) | 191);
    for (int i = 0; i < 100; i++) arm7_spi_vblank();   /* ARM9 never reads */
    CHECK(fifo_n <= 8);
}

static void test_touch_errors(void) {
    puts("5. Touch: Fehlerfaelle");
    reset();
    arm7_spi_tp_command(START | END | 0x02u << 8);         /* stop while not running */
    CHECK((reply_data(0) & 0xff) == 3);                   /* ILLEGAL_STATUS */
    arm7_spi_tp_command(START | 0x01u << 8 | 9);           /* frequency 9: invalid */
    arm7_spi_tp_command(END | IDX(1) | 191);
    CHECK((reply_data(1) & 0xff) == 2);                   /* INVALID_PARAMETER */
    arm7_spi_tp_command(START | END | 0x7fu << 8);         /* unknown command */
    CHECK((reply_data(2) & 0xff) == 1);
    arm7_spi_tp_command(START | END | 0x00u << 8);         /* single sampling */
    CHECK((reply_data(3) & 0xff) == 0 && ((reply_data(3) >> 8) & 0x7f) == 0);
}

static void mic_start(uint32_t flags, uint32_t buf, uint32_t size, uint32_t span) {
    arm7_spi_mic_command(START | IDX(0) | 0x41u << 8 | flags);
    arm7_spi_mic_command(IDX(1) | buf >> 16);
    arm7_spi_mic_command(IDX(2) | (buf & 0xffff));
    arm7_spi_mic_command(IDX(3) | size >> 16);
    arm7_spi_mic_command(IDX(4) | (size & 0xffff));
    arm7_spi_mic_command(IDX(5) | span >> 16);
    arm7_spi_mic_command(END | IDX(6) | (span & 0xffff));
}

static int amplitude8(uint32_t buf, unsigned n, int is_signed) {
    int lo = 255, hi = 0;
    for (unsigned i = 0; i < n; i++) {
        int v = rd8(buf + i);
        if (is_signed) v = (int8_t)v + 128;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    return hi - lo;
}

static void test_mic_auto(void) {
    puts("6. Mikrofon: Auto-Abtastung 8 Bit, Stille und Pusten");
    reset();
    const uint32_t buf = 0x02100000u, size = 0x400, span = 33513982u / 8000u;   /* 8 kHz */
    mic_start(0x00 | 0x10, buf, size, span);   /* 8 bit unsigned, loop */
    CHECK(fifo_n == 1 && reply_tag(0) == 9 && reply_data(0) == (END | 0x8000u | 0x41u << 8));
    CHECK(arm7_spi_mic_auto_active());

    memset(at(buf), 0x55, size);
    arm7_spi_vblank();
    unsigned per_frame = 560190u / span;        /* ~133 samples */
    CHECK(rd8(buf) == 0x80 && rd8(buf + per_frame - 1) == 0x80);   /* silence = centre */
    CHECK(rd8(buf + per_frame + 1) == 0x55);                         /* not written yet */
    CHECK(rd32(SPI_MIC_LAST_ADDR) == buf + per_frame - 1);

    HostInput blow = { 0, 0, 0, 1 };
    arm7_spi_set_input(&blow);
    for (int f = 0; f < 10; f++) arm7_spi_vblank();   /* wraps around the 1 KiB loop buffer */
    CHECK(amplitude8(buf, size, 0) > 150);
    CHECK(arm7_spi_mic_auto_active());                /* loop keeps running */
    CHECK(fifo_n == 1);                               /* no BUFFER_FULL in loop mode */

    fifo_n = 0;
    arm7_spi_mic_command(START | END | 0x42u << 8);
    CHECK(fifo_n == 1 && (reply_data(0) & 0xff) == 0 && !arm7_spi_mic_auto_active());
}

static void test_mic_oneshot_12bit(void) {
    puts("7. Mikrofon: 12 Bit ohne Schleife meldet BUFFER_FULL");
    reset();
    const uint32_t buf = 0x02100000u, size = 0x100, span = 33513982u / 16000u;
    mic_start(0x01, buf, size, span);          /* 12 bit unsigned, no loop */
    fifo_n = 0;
    HostInput quiet = { 0, 0, 0, 0 };
    arm7_spi_set_input(&quiet);
    arm7_spi_vblank();                           /* 266 samples > 128 slots */
    CHECK(!arm7_spi_mic_auto_active());
    CHECK(fifo_n == 1 && ((reply_data(0) >> 8) & 0x7f) == 0x51);
    CHECK(rd16(buf) == 0x8000 && rd16(buf + size - 2) == 0x8000);
    CHECK(rd8(buf + size) == 0);                 /* nothing written past the buffer */
}

static void test_mic_single_and_errors(void) {
    puts("8. Mikrofon: Einzelmessung und Fehler");
    reset();
    HostInput blow = { 0, 0, 0, 1 };
    arm7_spi_set_input(&blow);
    arm7_spi_mic_command(START | END | 0x40u << 8 | 0x03);   /* signed 12 bit */
    CHECK(fifo_n == 1 && (reply_data(0) & 0xff) == 0 && ((reply_data(0) >> 8) & 0x7f) == 0x40);
    int16_t s = (int16_t)rd16(SPI_MIC_SAMPLE_DATA);
    CHECK(s > 2000 || s < -2000);                             /* loud */
    arm7_spi_mic_command(START | END | 0x42u << 8);           /* stop while off */
    CHECK((reply_data(1) & 0xff) == 3);
    mic_start(0x00, 0, 0x100, 1000);                          /* null buffer */
    CHECK((reply_data(2) & 0xff) == 2);
    arm7_spi_mic_command(START | END | 0x7eu << 8);
    CHECK((reply_data(3) & 0xff) == 1);
}

static void test_pm(void) {
    puts("10. Power: Mikrofon-Verstaerker an/aus und Register lesen (PM_SetAmp, PM_SetAmpGain)");
    reset();
    /* PMi_WriteRegister(2, 1): START + REG_WRITE + register, then END + value */
    arm7_spi_pm_command(START | IDX(0) | 0x64u << 8 | 2);
    CHECK(fifo_n == 0);
    arm7_spi_pm_command(END | IDX(1) | 1);
    CHECK(fifo_n == 1 && reply_tag(0) == 8 && reply_data(0) == (END | 0x8000u | 0x64u << 8));
    CHECK(arm7_spi_pm_register(2) == 1);
    arm7_spi_pm_command(START | IDX(0) | 0x64u << 8 | 3);    /* gain */
    arm7_spi_pm_command(END | IDX(1) | 2);
    CHECK(arm7_spi_pm_register(3) == 2 && (reply_data(1) & 0xff) == 0);

    /* PMi_ReadRegister(0): reply carries REG0VALUE and the value */
    arm7_spi_pm_command(START | END | 0x65u << 8 | 0);
    CHECK(((reply_data(2) >> 8) & 0x7f) == 0x70 && (reply_data(2) & 0xff) == 0x0d);
    arm7_spi_pm_command(START | END | 0x65u << 8 | 4);
    CHECK(((reply_data(3) >> 8) & 0x7f) == 0x74);

    /* invalid register, sync, sleep (woken at once), utility, blink, unknown */
    arm7_spi_pm_command(START | END | 0x65u << 8 | 9);
    CHECK((reply_data(4) & 0xff) == 2);
    arm7_spi_pm_command(START | END | 0x60u << 8);
    CHECK(((reply_data(5) >> 8) & 0x7f) == 0x60);
    arm7_spi_pm_command(START | 0x61u << 8 | 1);
    arm7_spi_pm_command(END | IDX(1) | 0);
    CHECK(((reply_data(6) >> 8) & 0x7f) == 0x62);
    arm7_spi_pm_command(START | 0x63u << 8 | 0);
    arm7_spi_pm_command(END | IDX(1) | 5);
    CHECK(((reply_data(7) >> 8) & 0x7f) == 0x63 && (reply_data(7) & 0xff) == 0);
    arm7_spi_pm_command(START | END | 0x66u << 8 | 3);
    arm7_spi_pm_command(START | END | 0x67u << 8);
    CHECK((reply_data(9) & 0xff) == 3);
    arm7_spi_pm_command(START | END | 0x6fu << 8);
    CHECK((reply_data(10) & 0xff) == 1);
}

static void test_input_clamp(void) {
    puts("9. Eingabe wird auf den Bildschirm begrenzt");
    reset();
    HostInput in = { 1, 999, -5, 0 };
    arm7_spi_set_input(&in);
    CHECK(arm7_spi_input()->touch_x == 255 && arm7_spi_input()->touch_y == 0);
}

static void test_language(void) {
    puts("11. BISR: Sprache in den Benutzereinstellungen (nvramUserInfo + 0x64, Bits 0-2)");
    CHECK(arm7_spi_language_code("english") == 1);
    CHECK(arm7_spi_language_code("French") == 2);
    CHECK(arm7_spi_language_code("GERMAN") == 3);
    CHECK(arm7_spi_language_code("italian") == 4);
    CHECK(arm7_spi_language_code("spanish") == 5);
    CHECK(arm7_spi_language_code("3") == 3);
    CHECK(arm7_spi_language_code("japanese") == -1);
    CHECK(arm7_spi_language_code("auto") == -1);
    CHECK(arm7_spi_language_code("englishx") == -1);
    CHECK(arm7_spi_language_code(NULL) == -1);
    wr8(SPI_NVRAM_OPTION_ADDR, 0xf8);      /* other option bits set: must survive */
    wr8(SPI_NVRAM_OPTION_ADDR + 1, 0x7c);
    arm7_spi_set_language(3);
    CHECK(rd16(SPI_NVRAM_OPTION_ADDR) == 0x7cfb);
    arm7_spi_set_language(9);              /* invalid: unchanged */
    CHECK(rd16(SPI_NVRAM_OPTION_ADDR) == 0x7cfb);
    CHECK(SPI_NVRAM_OPTION_ADDR == SPI_TP_CALIB_ADDR + 12);   /* NVRAMConfigTpCalibData is 12 bytes */
}

int main(void) {
    test_calibration();
    test_touch_word();
    test_auto_sampling();
    test_auto_sampling_backpressure();
    test_touch_errors();
    test_mic_auto();
    test_mic_oneshot_12bit();
    test_mic_single_and_errors();
    test_input_clamp();
    test_pm();
    test_language();
    if (failures) { printf("FEHLER: %d Pruefung(en) fehlgeschlagen\n", failures); return 1; }
    puts("OK – alle ARM7-SPI-Tests bestanden");
    return 0;
}
