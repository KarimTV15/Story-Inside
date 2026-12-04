/* BISR: ARM7 SPI devices – touch screen and microphone.
 *
 * On the DS the touch controller and the microphone hang off the ARM7's SPI
 * bus. The ARM9 talks to the ARM7 through the PXI FIFO using the NitroSDK
 * packet format, and the ARM7 writes results into the shared system work area.
 * We do not run ARM7 code; this file answers the way the ARM7 would.
 *
 * Packet format (ARM9 -> ARM7, payload = PXI word >> 6):
 *   bit 25 START, bit 24 END, bits 16-19 packet index, bits 0-15 data.
 *   First packet: command in bits 8-14, first argument in bits 0-7.
 * Reply (ARM7 -> ARM9): END | 0x8000 | command << 8 | result (0 = success).
 *
 * Touch screen (channel 6). The game (startTouchSampling, 0x0201e380) calls
 *   TP_GetUserInfo / TP_SetCalibrateParam, then TP_RequestAutoSamplingStartAsync
 *   (vcount 191, 1 sample per frame, 2 buffers) and reads the latest point each
 *   frame (readTouchpad, 0x0201e48c). During auto sampling the ARM7 writes a
 *   sample to touch_panel and sends command 0x10 once per sample; the ARM9
 *   callback (TPi_TpCallback) then copies it into the next ring-buffer slot.
 *   Before BISR the auto-sampling start was acknowledged but no samples were
 *   ever sent, so the game never saw a touch.
 *
 * Calibration: the firmware user settings normally hold two calibration points.
 *   The runtime left them zero. We write a fixed calibration in which
 *   raw = 16 * pixel + 8, so a pixel maps back to itself exactly.
 *
 * Microphone (channel 9). Used only in overlays 81, 101, 120, 125 and 131.
 *   Before BISR channel 9 had no handler: messages were dropped and every MIC
 *   call waited forever for its reply. Now single sampling, auto sampling
 *   (8/12 bit, signed/unsigned, loop/one-shot with BUFFER_FULL), stop and
 *   adjust are answered. Samples are silence, or loud noise while the host
 *   reports mic_active (a key or button: "blow").
 *
 * Power management (channel 8). The microphone overlays (81, 101, 125, 131)
 *   call PM_SetAmp / PM_SetAmpGain, which write PMIC registers and wait for the
 *   reply; main code uses backlight, utility, power-off and sleep calls.
 *   Channel 8 had no handler either, so those calls would never return.
 *   Now a 5-register PMIC model answers register reads/writes, utility
 *   commands, sync, sleep (woken immediately) and LED blink requests.
 */
#include <string.h>
#include "platform.h"
#include "arm7_spi.h"

void arm7_reply(uint32_t tag, uint32_t flag, uint32_t data);   /* arm7_hle.c */
unsigned arm7_recv_count(void);                                 /* arm7_hle.c */

#define TAG_TP  6
#define TAG_PM  8
#define TAG_MIC 9

#define PXI_START 0x02000000u
#define PXI_END   0x01000000u
#define PXI_RESULT_COMMAND_BIT 0x8000u

enum { RES_SUCCESS = 0, RES_INVALID_COMMAND = 1, RES_INVALID_PARAMETER = 2, RES_ILLEGAL_STATUS = 3 };

enum {
    TP_CMD_SAMPLING = 0x00, TP_CMD_AUTO_ON = 0x01, TP_CMD_AUTO_OFF = 0x02,
    TP_CMD_SETUP_STABILITY = 0x03, TP_CMD_AUTO_SAMPLING = 0x10,
};
enum {
    PM_CMD_SYNC = 0x60, PM_CMD_SLEEP_START = 0x61, PM_CMD_SLEEP_END = 0x62, PM_CMD_UTILITY = 0x63,
    PM_CMD_REG_WRITE = 0x64, PM_CMD_REG_READ = 0x65, PM_CMD_SELF_BLINK = 0x66, PM_CMD_GET_BLINK = 0x67,
    PM_CMD_REG0VALUE = 0x70,
};
#define PM_REGS 5

enum {
    MIC_CMD_SAMPLING = 0x40, MIC_CMD_AUTO_ON = 0x41, MIC_CMD_AUTO_OFF = 0x42,
    MIC_CMD_AUTO_ADJUST = 0x43, MIC_CMD_BUFFER_FULL = 0x51,
};

#define MIC_TYPE_12BIT  0x01
#define MIC_TYPE_SIGNED 0x02
#define MIC_TYPE_LOOP   0x10

/* ARM7 cycles per frame: 263 lines * 355 dots * 6 cycles */
#define ARM7_CYCLES_PER_FRAME 560190u

/* Do not queue more auto-sampling messages while the ARM9 is not draining the
 * FIFO (e.g. interrupts disabled during loading): replies from other channels
 * such as the card must never be crowded out. */
#define QUEUE_SOFT_LIMIT 8

static HostInput host;

/* A multi-packet command being received */
typedef struct {
    int active;
    uint32_t cmd;
    uint16_t arg[8];
} Packet;

static Packet tp_pkt, mic_pkt, pm_pkt;

static struct {
    int auto_on;
    unsigned frequency;     /* samples per frame (1..4) */
    unsigned index;
} tp;

/* PMIC registers (GBATEK "DS Power Management"):
 * 0 control (bit0 sound amp, bit2/3 lower/upper backlight, bit6 power),
 * 1 battery status (0 = okay), 2 mic amp enable, 3 mic amp gain,
 * 4 backlight level (DS Lite). */
static uint8_t pm_regs[PM_REGS];
static uint32_t pm_blink;

static struct {
    int auto_on;
    uint32_t flags, buf, size, span;
    uint32_t pos;           /* byte offset of the next sample */
    uint64_t cycle_acc;     /* ARM7 cycles not yet turned into samples */
    uint32_t rng;
} mic;

/* ---------------------------------------------------------------- helpers */

static void spi_reply(uint32_t tag, uint32_t cmd, uint32_t result) {
    arm7_reply(tag, 0, PXI_END | PXI_RESULT_COMMAND_BIT | (cmd & 0x7f) << 8 | (result & 0xff));
}

/* Collects packets; returns 1 when the END packet has arrived. */
static int packet_feed(Packet *p, uint32_t data) {
    unsigned index = (data >> 16) & 0xf;
    if (data & PXI_START) {
        memset(p, 0, sizeof *p);
        p->active = 1;
        p->cmd = (data >> 8) & 0x7f;
        index = 0;
    }
    if (!p->active) return 0;
    if (index < 8) p->arg[index] = (uint16_t)(data & 0xffff);
    if (data & PXI_END) { p->active = 0; return 1; }
    return 0;
}

static void wr16_le(uint32_t a, uint16_t v) { wr8(a, v & 0xff); wr8(a + 1, v >> 8); }
static uint16_t rd16_le(uint32_t a) { return (uint16_t)(rd8(a) | rd8(a + 1) << 8); }

/* ---------------------------------------------------------------- public */

void arm7_spi_reset(void) {
    memset(&host, 0, sizeof host);
    memset(&tp_pkt, 0, sizeof tp_pkt);
    memset(&mic_pkt, 0, sizeof mic_pkt);
    memset(&pm_pkt, 0, sizeof pm_pkt);
    pm_regs[0] = 0x0d;   /* amp on, both backlights on */
    pm_regs[1] = 0x00;   /* battery okay */
    pm_regs[2] = 0x00;   /* mic amp off */
    pm_regs[3] = 0x00;   /* mic gain lowest */
    pm_regs[4] = 0x03;   /* brightest */
    pm_blink = 0;
    memset(&tp, 0, sizeof tp);
    memset(&mic, 0, sizeof mic);
    mic.rng = 0x2545f491u;
}

void arm7_spi_set_input(const HostInput *in) {
    host = *in;
    if (host.touch_x < 0) host.touch_x = 0;
    if (host.touch_x > 255) host.touch_x = 255;
    if (host.touch_y < 0) host.touch_y = 0;
    if (host.touch_y > 191) host.touch_y = 191;
}

const HostInput *arm7_spi_input(void) { return &host; }

int arm7_spi_tp_auto_active(void) { return tp.auto_on; }
int arm7_spi_mic_auto_active(void) { return mic.auto_on; }

/* ---------------------------------------------------------------- touch */

/* Calibration points: pixel (32,32) <-> raw (0x200,0x200),
 * pixel (224,160) <-> raw (0xe00,0xa00): raw = 16 * pixel. */
#define CAL_X1 32
#define CAL_Y1 32
#define CAL_X2 224
#define CAL_Y2 160

uint16_t arm7_spi_raw_from_screen_x(int x) { return (uint16_t)(x * 16 + 8); }
uint16_t arm7_spi_raw_from_screen_y(int y) { return (uint16_t)(y * 16 + 8); }

void arm7_spi_init_firmware(void) {
    uint32_t a = SPI_TP_CALIB_ADDR;
    wr16_le(a + 0, (uint16_t)(CAL_X1 * 16));   /* raw_x1 */
    wr16_le(a + 2, (uint16_t)(CAL_Y1 * 16));   /* raw_y1 */
    wr8(a + 4, CAL_X1);                        /* dx1 */
    wr8(a + 5, CAL_Y1);                        /* dy1 */
    wr16_le(a + 6, (uint16_t)(CAL_X2 * 16));   /* raw_x2 */
    wr16_le(a + 8, (uint16_t)(CAL_Y2 * 16));   /* raw_y2 */
    wr8(a + 10, CAL_X2);                       /* dx2 */
    wr8(a + 11, CAL_Y2);                       /* dy2 */
    HLE(SIMULIERT, "Firmware: Touch-Kalibrierung (raw = 16 * Pixel)");
}

/* BISR: firmware language (NVRAMConfigOption.language, bits 0-2 of the u16 at
 * nvramUserInfo + 0x64). The game reads it with OS_GetOwnerInfo at start-up. */
int arm7_spi_language_code(const char *name) {
    static const char *names[] = {"japanese", "english", "french", "german", "italian", "spanish"};
    if (!name) return -1;
    for (int i = 1; i < 6; i++) {   /* Japanese is not offered: the European ROM has no Japanese text */
        const char *a = names[i], *b = name;
        while (*a && (*b | 0x20) == *a) { a++; b++; }
        if (!*a && !*b) return i;
    }
    if (name[0] >= '1' && name[0] <= '5' && !name[1]) return name[0] - '0';
    return -1;
}

void arm7_spi_set_language(int code) {
    if (code < 0 || code > 5) return;
    uint32_t a = SPI_NVRAM_OPTION_ADDR;
    uint16_t v = (uint16_t)(rd16_le(a) & ~7u);
    wr16_le(a, (uint16_t)(v | (unsigned)code));
    HLE(SIMULIERT, "Firmware: Sprache in den Benutzereinstellungen (BISR --language)");
}

uint32_t arm7_spi_touch_word(const HostInput *in) {
    if (!in->touch_down) return 0;   /* not touched: x = y = 0, validity 0 */
    uint32_t x = arm7_spi_raw_from_screen_x(in->touch_x) & 0xfff;
    uint32_t y = arm7_spi_raw_from_screen_y(in->touch_y) & 0xfff;
    return x | y << 12 | 1u << 24;   /* validity 0 = valid */
}

static void write_touch_sample(void) {
    uint32_t w = arm7_spi_touch_word(&host);
    wr16_le(SPI_TOUCH_PANEL_BUF, (uint16_t)w);
    wr16_le(SPI_TOUCH_PANEL_BUF + 2, (uint16_t)(w >> 16));
}

void arm7_spi_tp_command(uint32_t data) {
    if (!packet_feed(&tp_pkt, data)) return;
    uint32_t cmd = tp_pkt.cmd;
    switch (cmd) {
    case TP_CMD_SAMPLING:
        write_touch_sample();
        HLE(SIMULIERT, "ARM7 Touch: Einzelmessung (Maus)");
        spi_reply(TAG_TP, cmd, RES_SUCCESS);
        return;
    case TP_CMD_AUTO_ON: {
        unsigned f = tp_pkt.arg[0] & 0xff;
        if (f < 1 || f > 4) { spi_reply(TAG_TP, cmd, RES_INVALID_PARAMETER); return; }
        if (tp.auto_on) { spi_reply(TAG_TP, cmd, RES_ILLEGAL_STATUS); return; }
        tp.auto_on = 1;
        tp.frequency = f;
        tp.index = 0;
        HLE(SIMULIERT, "ARM7 Touch: Auto-Abtastung an");
        spi_reply(TAG_TP, cmd, RES_SUCCESS);
        return;
    }
    case TP_CMD_AUTO_OFF:
        if (!tp.auto_on) { spi_reply(TAG_TP, cmd, RES_ILLEGAL_STATUS); return; }
        tp.auto_on = 0;
        HLE(SIMULIERT, "ARM7 Touch: Auto-Abtastung aus");
        spi_reply(TAG_TP, cmd, RES_SUCCESS);
        return;
    case TP_CMD_SETUP_STABILITY:
        HLE(SIMULIERT, "ARM7 Touch: Stabilitaet einstellen (ohne Wirkung)");
        spi_reply(TAG_TP, cmd, RES_SUCCESS);
        return;
    default:
        HLE(FEHLT, "ARM7 Touch: unbekannter Befehl");
        spi_reply(TAG_TP, cmd, RES_INVALID_COMMAND);
        return;
    }
}

static void tp_vblank(void) {
    if (!tp.auto_on) return;
    for (unsigned i = 0; i < tp.frequency; i++) {
        if (arm7_recv_count() >= QUEUE_SOFT_LIMIT) {
            HLE(SIMULIERT, "ARM7 Touch: Messung ausgelassen (ARM9 liest die FIFO gerade nicht)");
            return;
        }
        write_touch_sample();
        arm7_reply(TAG_TP, 0, PXI_END | PXI_RESULT_COMMAND_BIT | TP_CMD_AUTO_SAMPLING << 8 | (tp.index & 0xff));
        tp.index = (tp.index + 1) % tp.frequency;
        HLE(SIMULIERT, "ARM7 Touch: Auto-Abtastung, Messung gesendet");
    }
}

/* ---------------------------------------------------------------- microphone */

static uint32_t mic_noise(void) {   /* xorshift32 */
    uint32_t x = mic.rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return mic.rng = x;
}

/* One sample as the game expects it for `flags`. 12-bit samples are stored
 * left-aligned in 16 bits. Silence = centre value; "blowing" = loud noise. */
static uint16_t mic_sample(uint32_t flags) {
    int32_t v = 0;   /* signed, full 16-bit scale */
    if (host.mic_active) {
        uint32_t r = mic_noise();
        v = (int32_t)(r & 0x7fff) - 0x4000;          /* +-16384 */
        v += (r & 0x10000) ? 0x3000 : -0x3000;       /* push towards the rails */
    }
    if (flags & MIC_TYPE_12BIT) {
        int32_t s = v & ~0xf;
        return (uint16_t)((flags & MIC_TYPE_SIGNED) ? s : s + 0x8000);
    }
    int32_t s8 = v >> 8;
    return (uint16_t)(((flags & MIC_TYPE_SIGNED) ? s8 : s8 + 0x80) & 0xff);
}

static unsigned mic_sample_bytes(uint32_t flags) { return (flags & MIC_TYPE_12BIT) ? 2 : 1; }

void arm7_spi_mic_command(uint32_t data) {
    if (!packet_feed(&mic_pkt, data)) return;
    uint32_t cmd = mic_pkt.cmd;
    const uint16_t *a = mic_pkt.arg;
    switch (cmd) {
    case MIC_CMD_SAMPLING: {
        uint32_t flags = a[0] & 0xff;
        uint16_t s = mic_sample(flags);
        wr16_le(SPI_MIC_SAMPLE_DATA, s);
        HLE(SIMULIERT, "ARM7 Mikrofon: Einzelmessung");
        spi_reply(TAG_MIC, cmd, RES_SUCCESS);
        return;
    }
    case MIC_CMD_AUTO_ON: {
        uint32_t flags = a[0] & 0xff;
        uint32_t buf = (uint32_t)a[1] << 16 | a[2];
        uint32_t size = (uint32_t)a[3] << 16 | a[4];
        uint32_t span = (uint32_t)a[5] << 16 | a[6];
        if (mic.auto_on) { spi_reply(TAG_MIC, cmd, RES_ILLEGAL_STATUS); return; }
        if (!buf || size < mic_sample_bytes(flags) || span == 0) {
            spi_reply(TAG_MIC, cmd, RES_INVALID_PARAMETER);
            return;
        }
        mic.auto_on = 1;
        mic.flags = flags;
        mic.buf = buf;
        mic.size = size - size % mic_sample_bytes(flags);
        mic.span = span;
        mic.pos = 0;
        mic.cycle_acc = 0;
        HLE(SIMULIERT, "ARM7 Mikrofon: Auto-Abtastung an");
        spi_reply(TAG_MIC, cmd, RES_SUCCESS);
        return;
    }
    case MIC_CMD_AUTO_OFF:
        if (!mic.auto_on) { spi_reply(TAG_MIC, cmd, RES_ILLEGAL_STATUS); return; }
        mic.auto_on = 0;
        HLE(SIMULIERT, "ARM7 Mikrofon: Auto-Abtastung aus");
        spi_reply(TAG_MIC, cmd, RES_SUCCESS);
        return;
    case MIC_CMD_AUTO_ADJUST: {
        uint32_t span = (uint32_t)a[1] << 16 | a[2];
        if (!mic.auto_on) { spi_reply(TAG_MIC, cmd, RES_ILLEGAL_STATUS); return; }
        if (span == 0) { spi_reply(TAG_MIC, cmd, RES_INVALID_PARAMETER); return; }
        mic.span = span;
        HLE(SIMULIERT, "ARM7 Mikrofon: Abtastrate angepasst");
        spi_reply(TAG_MIC, cmd, RES_SUCCESS);
        return;
    }
    default:
        HLE(FEHLT, "ARM7 Mikrofon: unbekannter Befehl");
        spi_reply(TAG_MIC, cmd, RES_INVALID_COMMAND);
        return;
    }
}

static void mic_vblank(void) {
    if (!mic.auto_on) return;
    unsigned bytes = mic_sample_bytes(mic.flags);
    mic.cycle_acc += ARM7_CYCLES_PER_FRAME;
    while (mic.auto_on && mic.cycle_acc >= mic.span) {
        mic.cycle_acc -= mic.span;
        uint16_t s = mic_sample(mic.flags);
        uint32_t at = mic.buf + mic.pos;
        if (bytes == 2) wr16_le(at, s); else wr8(at, s & 0xff);
        wr8(SPI_MIC_LAST_ADDR, at & 0xff);
        wr8(SPI_MIC_LAST_ADDR + 1, (at >> 8) & 0xff);
        wr8(SPI_MIC_LAST_ADDR + 2, (at >> 16) & 0xff);
        wr8(SPI_MIC_LAST_ADDR + 3, at >> 24);
        mic.pos += bytes;
        if (mic.pos >= mic.size) {
            if (mic.flags & MIC_TYPE_LOOP) {
                mic.pos = 0;
            } else {
                mic.auto_on = 0;
                spi_reply(TAG_MIC, MIC_CMD_BUFFER_FULL, RES_SUCCESS);
                HLE(SIMULIERT, "ARM7 Mikrofon: Puffer voll gemeldet");
            }
        }
    }
    HLE(SIMULIERT, host.mic_active ? "ARM7 Mikrofon: Abtastung (Pusten)" : "ARM7 Mikrofon: Abtastung (Stille)");
}

/* ---------------------------------------------------------------- power management */

uint8_t arm7_spi_pm_register(unsigned reg) { return reg < PM_REGS ? pm_regs[reg] : 0; }

void arm7_spi_pm_command(uint32_t data) {
    if (!packet_feed(&pm_pkt, data)) return;
    uint32_t cmd = pm_pkt.cmd;
    const uint16_t *a = pm_pkt.arg;
    switch (cmd) {
    case PM_CMD_SYNC:
        HLE(SIMULIERT, "ARM7 Power: Synchronisation");
        spi_reply(TAG_PM, cmd, RES_SUCCESS);
        return;
    case PM_CMD_SLEEP_START:
        /* Lid closed: the real DS sleeps until the wake trigger. We wake at once. */
        HLE(SIMULIERT, "ARM7 Power: Schlafmodus (sofort wieder aufgeweckt)");
        spi_reply(TAG_PM, PM_CMD_SLEEP_END, RES_SUCCESS);
        return;
    case PM_CMD_UTILITY:
        HLE(SIMULIERT, "ARM7 Power: Hilfsbefehl bestaetigt");
        spi_reply(TAG_PM, cmd, RES_SUCCESS);
        return;
    case PM_CMD_REG_WRITE: {
        unsigned reg = a[0] & 0xff;
        if (reg >= PM_REGS) { spi_reply(TAG_PM, cmd, RES_INVALID_PARAMETER); return; }
        pm_regs[reg] = (uint8_t)(a[1] & 0xff);
        HLE(SIMULIERT, "ARM7 Power: PMIC-Register schreiben (z. B. Mikrofon-Verstaerker)");
        spi_reply(TAG_PM, cmd, RES_SUCCESS);
        return;
    }
    case PM_CMD_REG_READ: {
        unsigned reg = a[0] & 0xff;
        if (reg >= PM_REGS) { spi_reply(TAG_PM, cmd, RES_INVALID_PARAMETER); return; }
        HLE(SIMULIERT, "ARM7 Power: PMIC-Register lesen");
        spi_reply(TAG_PM, PM_CMD_REG0VALUE + reg, pm_regs[reg]);   /* value in the result byte */
        return;
    }
    case PM_CMD_SELF_BLINK:
        pm_blink = a[0] & 0xff;
        HLE(SIMULIERT, "ARM7 Power: LED-Blinkmuster setzen");
        spi_reply(TAG_PM, cmd, RES_SUCCESS);
        return;
    case PM_CMD_GET_BLINK:
        HLE(SIMULIERT, "ARM7 Power: LED-Blinkmuster lesen");
        spi_reply(TAG_PM, cmd, pm_blink);
        return;
    default:
        HLE(FEHLT, "ARM7 Power: unbekannter Befehl");
        spi_reply(TAG_PM, cmd, RES_INVALID_COMMAND);
        return;
    }
}

void arm7_spi_vblank(void) {
    tp_vblank();
    mic_vblank();
}
