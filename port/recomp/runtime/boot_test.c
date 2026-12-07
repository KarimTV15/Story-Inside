/* Start-Test: lässt den recompilierten Spielcode ab dem Start laufen und
 * berichtet, wie weit er kommt.
 *
 * Das ist die Keimzelle der Plattform-Schicht:
 *   - Speicherkarte: ITCM, Haupt-RAM (+Spiegel), Shared WRAM, DTCM, I/O,
 *     Paletten, VRAM, OAM
 *   - I/O: VCOUNT/DISPSTAT, Timer, Hardware-Divider/Sqrt, DMA (sofort), IF/IE/IME
 *   - BIOS: die SWIs, die das Spiel benutzt
 *   - VBlank-Interrupt: ruft den Interrupt-Handler des Spiels auf
 *   - Funktionstabelle für indirekte Aufrufe, Overlays werden anhand des
 *     RAM-Inhalts erkannt
 *   - Wachhund: bricht nach einem Speicherzugriffs-Budget oder N Frames ab
 *   - Threads: jeder SDK-Thread läuft in einem eigenen Fiber (sched.c,
 *     threads_hle.c); Interrupts nur an sicheren Punkten (deterministisch)
 *
 * Aufruf: boot_test.exe <extract/eur-Ordner> [frames] [budget_mio] [funktion_hex]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>      /* _mkdir */
#else
#include <sys/stat.h>    /* mkdir */
#endif
#include "recomp.h"
#include "funcs.h"
#include "platform.h"
#include "sched.h"
#include "arm7_hle.h"
#include "arm7_spi.h"
#include "card.h"
#include "vram.h"
#include "render2d.h"
#include "gpu3d.h"
#include "sound.h"
#include "png.h"
#include "restart.h"
#include "text_speed.h"
#include "save_trace.h"   /* BISR 0.2.10 */
#include "game_guards.h"  /* BISR 0.3.1 */
#include "diag.h"         /* BISR 0.3.2: structured diagnostics */
#include "scanline.h"     /* BISR 0.3.4: VCount/VBlank wait decision */
void hostprof_start(void);
void hostprof_stop(void);
extern volatile int hostprof_active;
#include "input_map.h"   /* BISR: input_map_xy_buffer (also headless) */
#include "bisr_io.h"     /* BISR: UTF-8 paths, atomic save (also headless) */
#ifdef PLATFORM_SDL
#include "frontend.h"
#endif

/* Fehlersuche-Schalter, einmal beim Start gelesen (getenv ist zu langsam fuer heisse Pfade) */
static int dbg_div, dbg_dmalog, dbg_cardlog, spin_off;
/* Aufrufstatistik fuer den Bericht: im Testprogramm an, in der spielbaren Version nur mit BIS_PROFILE */
static int profile_calls = 1;


static uint32_t irq_pending_extra;   /* von Geräten angeforderte Interrupts (z. B. Karte fertig) */
#define IRQ_CARD_DONE (1u << 19)

/* ================================================================ HLE-Register
 *
 * Jeder Hardware-Ersatz wird einer von drei Kategorien zugeordnet und gezählt:
 *   ORIGINAL   – verhält sich wie die echte Hardware (z. B. Hardware-Divider)
 *   SIMULIERT  – bewusst vereinfachte Antwort, damit der Code weiterläuft
 *                (z. B. "alle ARM7-Kanäle bereit"). Mögliche Fehlerquelle!
 *   FEHLT      – noch nicht implementiert, Zugriff wird nur verworfen/protokolliert
 * Der Bericht listet alle benutzten Einträge. So sieht man bei Fehlern sofort,
 * welche Vereinfachungen im Spiel waren.
 */
static const char *const hle_cat_name[] = { "ORIGINAL ", "SIMULIERT", "FEHLT    " };
#define HLE_MAX 128
static struct { HleCat cat; const char *what; uint64_t n; } hle[HLE_MAX];

void hle_hit(HleCat cat, const char *what) {
    /* Schnellweg: eine Aufrufstelle übergibt immer denselben Zeiger (kleiner Zeiger-Cache);
     * sonst Suche per Textvergleich, weil derselbe Text an mehreren Stellen stehen kann */
    static const char *cache_key[256];
    static unsigned char cache_idx[256];
    unsigned h = (unsigned)(((uintptr_t)what >> 2) & 255);
    if (cache_key[h] == what) { hle[cache_idx[h]].n++; return; }
    for (int i = 0; i < HLE_MAX; i++) {
        if (!hle[i].what) { hle[i].cat = cat; hle[i].what = what; hle[i].n = 0; }
        if (hle[i].what == what || strcmp(hle[i].what, what) == 0) {
            cache_key[h] = what; cache_idx[h] = (unsigned char)i;
            hle[i].n++;
            return;
        }
    }
}

/* ================================================================ Speicher */

static uint8_t itcm[0x8000];
static uint8_t ram[0x400000];
static uint8_t swram[0x8000];
static uint8_t dtcm[0x4000];
static uint8_t io[0x2000];
static uint8_t pal[0x800];
static uint8_t oam[0x800];

static uint64_t mem_accesses, mem_budget;
static const char *stop_reason = "?";
static CPU cpu;              /* der eine CPU-Kontext, den alle Threads teilen */

/* Beendet den Lauf aus jedem Thread: zurück in den Wurzel-Fiber, dann Bericht.
 * (longjmp wäre über Fiber-Grenzen hinweg nicht erlaubt.) */
static void stop(const char *why) {
    stop_reason = why;
    sched_stop(&cpu);
}
void platform_stop(const char *why) { stop(why); }
/* BISR: Soft-Reset (L+R+Start+Select -> OS_ResetSystem), siehe main() */
static int reset_requested;
void platform_request_reset(void) {
    reset_requested = 1;
    stop("Soft-Reset");
}

/* Zählerbasierter Takt: alle 2^22 Speicherzugriffe ein Frame, auch wenn kein
 * Thread schläft (für Warteschleifen, die ohne zu schlafen auf Interrupts warten).
 * Ausgeliefert wird er erst am nächsten sicheren Punkt (Funktionsanfang). */
#define TICK_MASK ((1ull << 22) - 1)
static int tick_pending;

static inline uint8_t *ptr(uint32_t a) {
    switch (a >> 24) {
    case 0x01: return &itcm[a & 0x7fff];
    case 0x02:
        if ((a & 0xffffc000u) == 0x027e0000u) return &dtcm[a & 0x3fff];
        return &ram[a & 0x3fffff];
    case 0x03: return &swram[a & 0x7fff];
    case 0x05: return &pal[a & 0x7ff];
    case 0x06: return vram_cpu_ptr(a);   /* Bänke A-I nach VRAMCNT */
    case 0x07: return &oam[a & 0x7ff];
    default: return NULL;
    }
}

/* Speicherzugriff ohne Zeitverbrauch (für den ARM7-Ersatz, der parallel zum ARM9 läuft) */
uint8_t *platform_mem(uint32_t a) { return ptr(a); }

/* ---- I/O-Statistik */
#define IO_STAT 4096
static struct { uint32_t addr; uint64_t rd, wr; } io_stat[IO_STAT];
static void io_count(uint32_t a, int write) {
    uint32_t h = (a * 2654435761u) % IO_STAT;
    for (int i = 0; i < IO_STAT; i++) {
        uint32_t k = (h + i) % IO_STAT;
        if (io_stat[k].addr == a || io_stat[k].addr == 0) {
            io_stat[k].addr = a;
            if (write) io_stat[k].wr++; else io_stat[k].rd++;
            return;
        }
    }
}

static uint32_t unmapped_count;
static const char *current_fn_name(void);   /* BISR 0.3.0: for the [mem] report */
static void unmapped(const char *op, uint32_t a) {
    if ((a >> 24) == 0x08 || (a >> 24) == 0x09 || (a >> 24) == 0x0a) {
        HLE(SIMULIERT, "GBA-Slot leer (liefert 0 statt Open-Bus)");
        return;
    }
    if ((a >> 24) == 0x06) {
        /* Bereich ohne zugeordnete VRAM-Bank: auch die Hardware ignoriert das */
        HLE(ORIGINAL, "VRAM-Zugriff ohne zugeordnete Bank (ignoriert wie Hardware)");
        return;
    }
    HLE(FEHLT, "Zugriff auf nicht nachgebildeten Speicher");
    diag_hw.unmapped++;   /* BISR 0.3.2 */
    if (unmapped_count < 15) {
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_MEM, DIAG_SEV_WARN, "MEM_UNMAPPED_ACCESS",
                   "access=%s address=0x%08x function=%s", op, a, current_fn_name());
        if (unmapped_count < 3) diag_cpu_snapshot(DIAG_CPU_ARM9, DIAG_SUB_MEM, "unmapped memory access");
    }
    if (unmapped_count++ < 15) fprintf(stderr, "  [mem] %s ungemappt 0x%08x (in %s)\n", op, a, current_fn_name());
}

/* ---- I/O-Register */
static inline uint16_t io16(uint32_t off) { return (uint16_t)(io[off] | io[off + 1] << 8); }
static inline uint32_t io32(uint32_t off) { return io16(off) | (uint32_t)io16(off + 2) << 16; }
static inline void set_io16(uint32_t off, uint16_t v) { io[off] = (uint8_t)v; io[off + 1] = v >> 8; }
static inline void set_io32(uint32_t off, uint32_t v) { set_io16(off, (uint16_t)v); set_io16(off + 2, v >> 16); }

static uint16_t vcount;
/* Bildzeilen-Zeitmodell (siehe line_event) */
#define LINE_LEN ((TICK_MASK + 1) / 263)
int cur_line = 192;   /* auch für gpu3d.c (Fehlersuche: BIS_SWAPLOG, BIS_RENDERLOG) */
static uint64_t next_line_at = LINE_LEN;
static uint16_t timer_cnt[4];

static void hw_div(void) {
    uint32_t cnt = io16(0x280) & 3;
    int64_t num, den;
    if (cnt == 0) { num = (int32_t)io32(0x290); den = (int32_t)io32(0x298); }
    else { num = (int64_t)(io32(0x290) | (uint64_t)io32(0x294) << 32);
           den = cnt == 1 ? (int32_t)io32(0x298) : (int64_t)(io32(0x298) | (uint64_t)io32(0x29c) << 32); }
    int64_t q, r;
    if (den == 0) { q = num < 0 ? 1 : -1; r = num; }
    else if (num == INT64_MIN && den == -1) { q = num; r = 0; }
    else { q = num / den; r = num % den; }
    if (dbg_div && (q > 0x40000000ll || q < -0x40000000ll)) {
        static int shown;
        if (shown++ < 30) fprintf(stderr, "  [div] Modus %u: %lld / %lld = %lld  (DIVCNT %04x)\n", cnt, (long long)num, (long long)den, (long long)q, io16(0x280));
    }
    set_io32(0x2a0, (uint32_t)q); set_io32(0x2a4, (uint32_t)((uint64_t)q >> 32));
    set_io32(0x2a8, (uint32_t)r); set_io32(0x2ac, (uint32_t)((uint64_t)r >> 32));
}

static void hw_sqrt(void) {
    uint64_t v = (io16(0x2b0) & 1) ? (io32(0x2b8) | (uint64_t)io32(0x2bc) << 32) : io32(0x2b8);
    uint64_t r = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    set_io32(0x2b4, (uint32_t)r);
}

static uint64_t dma_count;
static void dma_copy(int ch);
static uint64_t watch_frames(void);
static uint32_t ring_last(void);
static const char *fn_name(uint32_t addr);

/* Start-Zeitpunkt (Bits 27-29): 0 sofort, 1 VBlank, 2 HBlank, 5 Karte, 7 GX-FIFO */
static void dma_run(int ch) {
    uint32_t cnt = io32(0xb0 + ch * 12 + 8);
    if (!(cnt & 0x80000000u)) return;
    uint32_t timing = (cnt >> 27) & 7;
    if (timing == 0) { HLE(ORIGINAL, "DMA sofort"); dma_copy(ch); return; }
    if (timing == 7) {
        /* Hardware: Blöcke zu 112 Worten, sobald die GX-FIFO halb leer ist. Unsere
         * Geometrie-Engine nimmt alles sofort an, also läuft der DMA am Stück. */
        HLE(SIMULIERT, "DMA in die GX-FIFO: am Stueck statt in Bloecken");
        dma_copy(ch);
        return;
    }
    if (timing == 1 || timing == 5) return;   /* VBlank: in vblank(), Karte: dma_card() */
    /* BISR 0.3.1: HBlank (2) and start of display (3) run per line in dma_line() */
    if (timing == 2 || timing == 3) return;
    {   /* 4 = main memory display FIFO, 6 = GBA slot: not emulated; say so once per CNT */
        static uint32_t shown[8]; static int nshown;
        int seen = 0;
        for (int i = 0; i < nshown; i++) if (shown[i] == cnt) seen = 1;
        if (!seen && nshown < 8) {
            shown[nshown++] = cnt;
            diag_hw.dma_unsupported++;   /* BISR 0.3.2 */
            diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_DMA, DIAG_SEV_WARN, "DMA_MODE_UNSUPPORTED",
                       "channel=%d trigger=%u cnt=0x%08x src=0x%08x dst=0x%08x", ch, timing, cnt,
                       io32(0xb0 + (uint32_t)ch * 12), io32(0xb4 + (uint32_t)ch * 12));
            fprintf(stderr, "  [dma] channel %d start mode %u is not emulated (CNT %08x, SRC %08x, DST %08x)\n", ch, timing,
                    cnt, io32(0xb0 + (uint32_t)ch * 12), io32(0xb4 + (uint32_t)ch * 12));
        }
    }
    HLE(FEHLT, "DMA mit Start bei Hauptspeicher-Anzeige/GBA-Slot");
}

/* Interne Adresszähler je Kanal (ORIGINAL nach GBATEK) */
static uint32_t dma_isrc[4], dma_idst[4];
static void dma_latch(int ch) {
    uint32_t base = 0xb0 + (uint32_t)ch * 12;
    dma_isrc[ch] = io32(base); dma_idst[ch] = io32(base + 4);
}

static void dma_copy(int ch) {
    uint32_t base = 0xb0 + ch * 12;
    uint32_t cnt = io32(base + 8);
    if (((cnt >> 21) & 3) == 3) dma_idst[ch] = io32(base + 4);   /* Ziel "Inkrement+Neuladen" */
    uint32_t src = dma_isrc[ch], dst = dma_idst[ch];
    uint32_t n = cnt & 0x1fffff; if (!n) n = 0x200000;
    if (dbg_dmalog) {
        static int shown;
        if (shown++ < 40) fprintf(stderr, "  [dma] Kanal %d: %08x -> %08x, %u x %d Bytes, CNT %08x (Frame %llu)\n", ch, src, dst, n,
                                  (cnt >> 26) & 1 ? 4 : 2, cnt, (unsigned long long)watch_frames());
    }
    int w32 = (cnt >> 26) & 1;
    int dctl = (cnt >> 21) & 3, sctl = (cnt >> 23) & 3;
    int step = w32 ? 4 : 2;
    {   /* BISR 0.3.2: DMA diagnostics */
        static const char *const trig[8] = { "immediate", "vblank", "hblank", "display_start", "main_display",
                                             "card", "gba_slot", "gx_fifo" };
        uint32_t t = (cnt >> 27) & 7;
        diag_hw.dma_transfers++;
        if (t == 0) diag_hw.dma_immediate++;
        else if (t == 1) diag_hw.dma_vblank++;
        else if (t == 2) diag_hw.dma_hblank++;
        else if (t == 3) diag_hw.dma_display++;
        else if (t == 7) diag_hw.dma_gxfifo++;
        int bad_src = !ptr(src) && (src >> 24) != 0x04, bad_dst = !ptr(dst) && (dst >> 24) != 0x04;
        if (bad_src || bad_dst || n == 0x200000)
            DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_DMA, DIAG_SEV_WARN, "DMA_SUSPICIOUS",
                         "channel=%d src=0x%08x dst=0x%08x count=%u width=%d trigger=%s cnt=0x%08x reason=%s function=%s",
                         ch, src, dst, n, step * 8, trig[t], cnt,
                         bad_src ? "source_unmapped" : bad_dst ? "destination_unmapped" : "maximum_count", current_fn_name());
        if (DIAG_ON(DIAG_TRACE) && t != 2 && t != 3)
            diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_DMA, DIAG_SEV_TRACE, "DMA_TRANSFER",
                       "channel=%d src=0x%08x dst=0x%08x count=%u width=%d trigger=%s line=%d", ch, src, dst, n, step * 8,
                       trig[t], cur_line);
    }
    for (uint32_t i = 0; i < n; i++) {
        if (w32) wr32(dst, rd32(src)); else wr16(dst, rd16(src));
        if (sctl == 0) src += step; else if (sctl == 1) src -= step;
        if (dctl == 0 || dctl == 3) dst += step; else if (dctl == 1) dst -= step;
    }
    dma_isrc[ch] = src; dma_idst[ch] = dst;
    dma_count++;
    if (cnt & 0x40000000u) {   /* Bit 30: Interrupt am Ende (IF Bit 8 + Kanal) */
        HLE(ORIGINAL, "DMA-Ende-Interrupt");
        diag_hw.dma_end_irq++;
        irq_pending_extra |= 1u << (8 + ch);
    }
    /* Repeat (Bit 25) bei VBlank-DMA: bleibt aktiv, startet beim nächsten VBlank erneut.
     * BISR 0.3.1: likewise HBlank (2) and start of display (3), see dma_line() */
    uint32_t t = (cnt >> 27) & 7;
    if (!((t == 1 || t == 2 || t == 3) && ((cnt >> 25) & 1))) set_io32(base + 8, cnt & ~0x80000000u);
}

/* BISR 0.3.1: line-timed ARM9 DMA, after melonDS src/GPU.cpp (StartHBlank: CheckDMAs(0, 0x02)
 * on lines 0-191; StartScanline: CheckDMAs(0, 0x03) on lines 2-193, StopDMAs(0, 0x03) on line
 * 194) and GBATEK "DS DMA Transfers". Before, both modes were never run: their enable bit
 * stayed set for good, so code that waits for the channel to finish (or for its end
 * interrupt) never saw it, and HBlank tables were never consumed. SIMULIERT: the 2D
 * renderer draws the whole frame at once, so per-line register changes are not visible
 * per line; the transfers, the end interrupt and the enable bit now behave like hardware.
 * Called from line_event() with the new line number. */
static int dma_in_line;
static void dma_line(int line) {
    if (dma_in_line) return;
    dma_in_line = 1;
    platform_inhibit_irq++;   /* never deliver an interrupt from inside a game memory access */
    for (int ch = 0; ch < 4; ch++) {
        uint32_t base = 0xb0 + (uint32_t)ch * 12;
        uint32_t cnt = io32(base + 8);
        if (!(cnt & 0x80000000u)) continue;
        uint32_t t = (cnt >> 27) & 7;
        if (t == 2 && line < 192) { HLE(SIMULIERT, "DMA bei HBlank (zeilenweise)"); dma_copy(ch); }
        else if (t == 3 && line >= 2 && line < 194) { HLE(SIMULIERT, "DMA bei Bildanfang (zeilenweise)"); dma_copy(ch); }
        else if (t == 3 && line == 194) set_io32(base + 8, cnt & ~0x80000000u);
    }
    platform_inhibit_irq--;
    dma_in_line = 0;
}

static void dma_vblank(void) {
    for (int ch = 0; ch < 4; ch++) {
        uint32_t cnt = io32(0xb0 + (uint32_t)ch * 12 + 8);
        if ((cnt & 0x80000000u) && ((cnt >> 27) & 7) == 1) { HLE(ORIGINAL, "DMA bei VBlank"); dma_copy(ch); }
    }
}

/* DMA mit Start "Karte" (ARM9-Timing 5): kopiert vom Datenport, solange die
 * Karte Daten liefert */
static void dma_card(void) {
    for (int ch = 0; ch < 4; ch++) {
        uint32_t base = 0xb0 + (uint32_t)ch * 12;
        uint32_t cnt = io32(base + 8);
        if (!(cnt & 0x80000000u) || ((cnt >> 27) & 7) != 5) continue;
        int dctl = (cnt >> 21) & 3;
        if (dctl == 3) dma_idst[ch] = io32(base + 4);
        uint32_t dst = dma_idst[ch];
        HLE(ORIGINAL, "DMA vom Karten-Datenport");
        while (card_transfer_active()) {
            wr32(dst, card_read_data());
            if (dctl == 0 || dctl == 3) dst += 4; else if (dctl == 1) dst -= 4;
        }
        dma_idst[ch] = dst;
        dma_count++;
        if (cnt & 0x40000000u) irq_pending_extra |= 1u << (8 + ch);
        if (!((cnt >> 25) & 1)) set_io32(base + 8, cnt & ~0x80000000u);   /* ohne Repeat: fertig */
        return;
    }
}

/* Karten-DMA dauert auf der Hardware: ein 0x200-Byte-Block braucht grob 100 µs. Der
 * Streaming-Lader (0x0201c9ac) verlässt sich vermutlich darauf: Er wertet noch Reste im
 * Ringpuffer aus, während der nächste Block unterwegs ist. Kopieren wir sofort, werden
 * diese Reste überschrieben (Hänger nach "Neues Spiel", siehe docs/grafik.md).
 * BIS_CARD_DELAY=n verzögert die Übertragung um n Speicherzugriffe (Standard 2048, SIMULIERT:
 * Speicherzugriffe statt Takt). 0 = sofort; damit liest der Karten-DMA den falschen Block
 * (siehe docs/grafik.md). */
static uint32_t card_countdown, card_delay = 2048;   /* BIS_CARD_DELAY=0: altes Sofort-Verhalten */
static int card_fire_pending;
static int dma_card_armed(void) {
    for (int ch = 0; ch < 4; ch++) {
        uint32_t cnt = io32(0xb0 + (uint32_t)ch * 12 + 8);
        if ((cnt & 0x80000000u) && ((cnt >> 27) & 7) == 5) return 1;
    }
    return 0;
}
static void card_fire(void);
static void card_schedule(void) {
    if (dbg_cardlog) fprintf(stderr, "  [karte] planen? aktiv %d, DMA bereit %d, Countdown %u\n",
                                       card_transfer_active(), dma_card_armed(), card_countdown);
    if (card_transfer_active() && dma_card_armed() && !card_countdown && !card_fire_pending) {
        if (!card_delay) { card_fire(); return; }   /* BIS_CARD_DELAY=0: sofort (altes Verhalten) */
        card_countdown = card_delay;
        HLE(SIMULIERT, "Karten-DMA: Uebertragung nach fester Wartezeit (Speicherzugriffe statt Takt)");
    }
}
static void card_done_check(void);
static void card_fire(void) {
    card_fire_pending = 0;
    if (dbg_cardlog) fprintf(stderr, "  [karte] DMA ausgeloest (aktiv %d, DMA bereit %d)\n", card_transfer_active(), dma_card_armed());
    platform_inhibit_irq++;
    dma_card();
    card_done_check();
    platform_inhibit_irq--;
}

/* GX-FIFO-Interrupt (IF Bit 21): GXSTAT Bits 30-31 = 1 "weniger als halb voll", 2 "leer".
 * Unsere Geometrie-Engine nimmt alles sofort an, die FIFO ist also immer leer und beide
 * Bedingungen gelten dauernd. Genutzt vom SDK für asynchrones Senden von 3D-Befehlen
 * (0x0203a598, Handler 0x0203a690). Pegelgesteuert wie auf der Hardware. */
static void gx_fifo_irq(void) {
    uint32_t mode = io32(0x600) >> 30;
    unsigned lvl = gpu3d_fifo_level();   /* > 0 nur nach SWAP_BUFFERS bis zum VBlank */
    if ((mode == 1 && lvl < 128) || (mode == 2 && lvl == 0)) {
        HLE(SIMULIERT, "3D: GX-FIFO-Interrupt (FIFO-Stand bis zum VBlank, sonst leer)");
        irq_pending_extra |= 1u << 21;
    }
}

static void card_done_check(void) {
    if (!card_transfer_active() && (io16(0x1a0) & 0x4000)) irq_pending_extra |= IRQ_CARD_DONE;
}

/* Tasten (aktiv-niedrig): KEYINPUT Bits 0-9 = A, B, Select, Start, rechts, links,
 * hoch, runter, R, L. X/Y liest das Spiel nicht aus einem Register, sondern aus
 * dem vom ARM7 gefüllten Puffer HW_BUTTON_XY_BUF (0x027fffa8): Bit 10 = X, Bit 11 = Y.
 * (Pad_ReadAndUpdate: (KEYINPUT | XY_BUF) ^ Maske) */
static uint16_t keys_in = 0x03ff;
static uint16_t keys_xy = 0x0c00;
#define HW_BUTTON_XY_BUF 0x027fffa8u

static uint32_t io_read_inner(uint32_t a, int size) {
    io_count(a, 0);
    if (a >= 0x04100000u) {                         /* IPC-FIFO-Empfang, Karte */
        if (a == 0x04100000u) {
            HLE(ORIGINAL, "IPC-FIFO-Empfang: Antwort des ARM7-Ersatzes lesen");
            return arm7_recv_pop();
        }
        if (a == 0x04100010u) {
            HLE(ORIGINAL, "Karten-Datenport lesen");
            uint32_t v = card_read_data();
            card_done_check();
            return v;
        }
        HLE(FEHLT, "Unbekanntes Register ab 0x04100000");
        return 0;
    }
    uint32_t off = a & 0x1fff;
    switch (off) {
    case 0x004:   /* VBlank-Flag (Zeilen 192-261) und HBlank-Flag aus der Zeit; VCount-Flag setzt line_event */
    case 0x006: vcount = (uint16_t)cur_line; set_io16(6, vcount);
        HLE(ORIGINAL, "VCOUNT: aktuelle Bildzeile aus der verstrichenen Zeit"); break;
    case 0x100: case 0x104: case 0x108: case 0x10c:
        set_io16(off, timer_cnt[(off - 0x100) / 4] += 64);
        HLE(SIMULIERT, "Timer zaehlen pro Lesezugriff statt nach Zeit"); break;
    case 0x130: set_io16(0x130, keys_in);
#ifdef PLATFORM_SDL
        HLE(ORIGINAL, "Tasten: Tastatur (SDL)");
#else
        HLE(SIMULIERT, "Tasten: keine gedrueckt");
#endif
        break;
    case 0x184:   /* IPCFIFOCNT: Senden nie voll, Empfang = Zustand der Antwort-Warteschlange */
        set_io16(0x184, (uint16_t)((io16(0x184) & 0x8404) | 0x0001 | (arm7_recv_empty() ? 0x0100 : 0)));
        HLE(ORIGINAL, "IPC-FIFO-Status (Senden nie voll)"); break;
    case 0x180: {                                   /* IPCSYNC: ARM7-Ersatz für den PXI-Handshake */
        /* PXI_InitFifo (0x0203c080) zählt mit dem ARM7 herunter: ARM9 schreibt den
         * gelesenen Wert zurück, der ARM7 antwortet mit "Wert - 1". Das reicht für
         * den Handshake, ist aber nicht aus dem ARM7-Code rekonstruiert. */
        uint16_t v = io16(0x180);
        set_io16(0x180, (uint16_t)((v & 0xff00) | (((v >> 8) - 1) & 0x0f)));
        HLE(SIMULIERT, "ARM7: PXI-Handshake ueber IPCSYNC (Wert - 1)");
        break; }
    case 0x280: case 0x2b0: io[off + 1] &= 0x7f; break; /* Divider/Sqrt nie beschäftigt */
    case 0x1a4: case 0x1a6: set_io32(0x1a4, card_read_romctrl()); break;
    }
    if (off >= 0x600 && off < 0x6a4) { gpu3d_regs(); HLE(ORIGINAL, "3D: Status und Testergebnisse lesen"); }
    if (size == 1) return io[off];
    if (size == 2) return io16(off & ~1u);
    return io32(off & ~3u);
}

static void io_write_inner(uint32_t a, uint32_t v, int size) {
    io_count(a, 1);
    if (a >= 0x04100000u) return;
    uint32_t off = a & 0x1fff;
    if (off == 0x180 && DIAG_ON(DIAG_TRACE))   /* BISR 0.3.2 */
        diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_IPC, DIAG_SEV_TRACE, "IPC_SYNC_WRITE", "value=0x%04x", io16(0x180));
    if (off == 0x188) {
        static int shown;
        HLE(ORIGINAL, "IPC-FIFO-Senden an den ARM7-Ersatz");
        /* NitroSDK-PXI: Bits 0-4 Kanal (Tag), Bit 5 Flag, Bits 6-31 Daten */
        if (shown++ < 20)
            fprintf(stderr, "  [pxi] an ARM7: Kanal %2u, Flag %u, Daten 0x%07x\n", v & 0x1f, (v >> 5) & 1, v >> 6);
        arm7_pxi_send(v);
    }
    if ((off >= 0x290 && off < 0x2a0) || off == 0x280) HLE(ORIGINAL, "Hardware-Divider");
    if ((off >= 0x2b8 && off < 0x2c0) || off == 0x2b0) HLE(ORIGINAL, "Hardware-Wurzel");
    if (off >= 0x400 && off < 0x600) {
        if (size == 4) { HLE(ORIGINAL, "3D: GX-Befehle (Geometrie-Engine)"); gpu3d_write(off, v); }
        else HLE(FEHLT, "3D: GX-Befehl mit 8/16-Bit-Zugriff");
        return;
    }
    if ((off & ~3u) == 0x600 && off + (uint32_t)size > 0x601 && ((size == 1 ? v << 8 : v) & 0x8000)) gpu3d_ack_error();
    if ((off & ~3u) == 0x600 && off + (uint32_t)size > 0x603) {   /* GXSTAT Bits 30-31: FIFO-Interrupt */
        uint32_t keep = io32(0x600) & ~0xc0000000u;
        uint32_t nv = size == 4 ? v : size == 2 ? v << 16 : v << 24;
        set_io32(0x600, keep | (nv & 0xc0000000u));
        gx_fifo_irq();
        return;
    }
    if (off >= 0x214 && off < 0x218) {              /* IF: 1 schreiben = löschen */
        uint32_t mask = (size == 4 ? v : size == 2 ? (v & 0xffff) : (v & 0xff)) << ((off - 0x214) * 8);
        set_io32(0x214, io32(0x214) & ~mask);
        /* Noch nicht ausgelieferte Geräte-Anforderungen gelten damit ebenfalls als gelöscht
         * (OS_ResetRequestIrqMask). Sonst feuert ein altes "Karte fertig" in die nächste
         * Übertragung und der Karten-Handler überspringt einen Block. Das setzt voraus, dass
         * die Übertragung Zeit braucht (card_delay > 0), wie auf der Hardware. */
        if (card_delay) irq_pending_extra &= ~mask;
        gx_fifo_irq();   /* pegelgesteuert: kommt sofort wieder, solange die Bedingung gilt */
        return;
    }
    int dma_ch = (off >= 0xb8 && off < 0xe0 && (off - 0xb0) % 12 >= 8) ? (int)((off - 0xb0) / 12) : -1;
    uint32_t dma_was_on = dma_ch >= 0 ? io32(0xb8 + (uint32_t)dma_ch * 12) & 0x80000000u : 0;
    if (size == 1) io[off] = (uint8_t)v;
    else if (size == 2) set_io16(off & ~1u, (uint16_t)v);
    else set_io32(off & ~3u, v);
    /* Hardware: Quelle/Ziel werden nur beim Einschalten (Bit 31: 0 -> 1) in die internen
     * Zähler übernommen. Das SDK stoppt Karten-DMA, indem es den laufenden Kanal kurz auf
     * "sofort" stellt; das eine Dummy-Wort geht dann an die weitergezählte Adresse. */
    if (dma_ch >= 0 && !dma_was_on && (io32(0xb8 + (uint32_t)dma_ch * 12) & 0x80000000u)) dma_latch(dma_ch);
    if (off >= 0x290 && off < 0x2a0) hw_div();
    if (off == 0x280) hw_div();
    if (off >= 0x2b8 && off < 0x2c0) hw_sqrt();
    if (off == 0x2b0) hw_sqrt();
    if (off >= 0xb8 && off < 0xe0) {
        int ch = (off - 0xb0) / 12;
        if ((off - 0xb0) % 12 >= 8) {
            if (dbg_cardlog) fprintf(stderr, "  [dma] Kanal %d CNT = %08x (Schreiben %d Bytes auf %03x), SRC %08x DST %08x\n",
                                               ch, io32(0xb0 + (uint32_t)ch * 12 + 8), size, off, io32(0xb0 + (uint32_t)ch * 12), io32(0xb4 + (uint32_t)ch * 12));
            dma_run(ch);
            /* Karten-DMA kann auch nach dem Start der Karte eingerichtet werden */
            if (card_transfer_active()) card_schedule();
        }
    }
    /* VRAMCNT A-G (0x240-0x246), H/I (0x248/0x249); 0x247 ist WRAMCNT */
    for (uint32_t k = off & ~(uint32_t)(size - 1); k < (off & ~(uint32_t)(size - 1)) + (uint32_t)size; k++) {
        if ((k >= 0x240 && k <= 0x246) || k == 0x248 || k == 0x249) {   /* BISR 0.3.2 */
            static uint8_t last_cnt[10];
            int bank = k <= 0x246 ? (int)(k - 0x240) : (int)(k - 0x248 + 7);
            if (io[k] != last_cnt[bank]) {
                diag_gfx.vram_bank_changes++;
                if (DIAG_ON(DIAG_DETAILED))
                    diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_VRAM, DIAG_SEV_INFO, "VRAM_BANK_CHANGE",
                               "bank=%c from=0x%02x to=0x%02x enabled=%u mst=%u offset=%u function=%s", 'A' + bank,
                               last_cnt[bank], io[k], io[k] >> 7, io[k] & 7, (io[k] >> 3) & 3, current_fn_name());
                last_cnt[bank] = io[k];
            }
        }
        if (k >= 0x240 && k <= 0x246) { vram_set_cnt((int)(k - 0x240), io[k]); HLE(ORIGINAL, "VRAM-Baenke zuordnen (VRAMCNT)"); }
        if (k == 0x248 || k == 0x249) { vram_set_cnt((int)(k - 0x248 + 7), io[k]); HLE(ORIGINAL, "VRAM-Baenke zuordnen (VRAMCNT)"); }
    }
    if (off >= 0x1a8 && off < 0x1b0) card_write_cmd(off - 0x1a8, v, size);
    if ((off & ~3u) == 0x1a4 && (off + (uint32_t)size > 0x1a7)) {   /* oberes Byte (Start-Bit) geschrieben */
        /* Neue Übertragung: eine noch nicht ausgelieferte Fertigmeldung der vorigen
         * gehört nicht zu ihr (auf der Hardware kann die neue erst später kommen) */
        if (io[0x1a7] & 0x80) { irq_pending_extra &= ~IRQ_CARD_DONE; set_io32(0x214, io32(0x214) & ~IRQ_CARD_DONE); }
        set_io32(0x1a4, card_write_romctrl(io32(0x1a4)));
        if (dma_card_armed()) card_schedule();
        else card_done_check();
    }
}

/* I/O-Zugriffe (inkl. DMA und Karte) laufen am Stück, ohne Interrupt dazwischen */
static uint32_t io_read(uint32_t a, int size) {
    platform_inhibit_irq++;
    uint32_t v = io_read_inner(a, size);
    platform_inhibit_irq--;
    return v;
}
static void io_write(uint32_t a, uint32_t v, int size) {
    platform_inhibit_irq++;
    io_write_inner(a, v, size);
    platform_inhibit_irq--;
}

/* ---- Bildzeilen: ein Frame (2^22 Zugriffe) hat 263 Zeilen, Zeile 192 = Beginn VBlank.
 * VCOUNT und DISPSTAT folgen der verstrichenen Zeit; der VCount-Interrupt kommt in der
 * eingestellten Zeile (DISPSTAT Bit 5, Zeile = Bit 7 + Bits 8-15). Das Spiel synchronisiert
 * sich mehrmals pro Bild auf solche Zeilen – kam er nur einmal pro Frame, brauchte jeder
 * Spielschritt drei Frames (Ruckeln). */
static int vcount_line(void) { return io[5] | ((io[4] >> 7) & 1) << 8; }
/* BISR 0.3.4: watchdog - a VCount interrupt was requested in this frame (see vblank) */
static int vcount_irq_seen;
static unsigned vcount_starved;
#ifdef PLATFORM_SDL
static int present_pending, present_mode_vblank;   /* BISR 0.2.9: see present_frame */
static uint64_t present_count, present_at_line0;
static void present_frame(void);
#endif
static void line_event(void) {
    next_line_at += LINE_LEN;
    cur_line = (cur_line + 1) % 263;
    dma_line(cur_line);   /* BISR 0.3.1 */
#ifdef PLATFORM_SDL
    if (cur_line == 0 && present_pending) { present_at_line0++; present_frame(); }   /* BISR 0.2.9 */
#endif
    if (cur_line == vcount_line()) {
        io[4] |= 4;
        if (io[4] & 0x20) { HLE(ORIGINAL, "VCount-Interrupt in der eingestellten Bildzeile"); irq_pending_extra |= 4; vcount_irq_seen = 1; }
    } else io[4] &= ~4;
}
static void line_reset_vblank(void) {   /* Frame-Beginn (VBlank) */
    /* BISR 0.3.1: time jumps to the next line 192 (Halt, wait for VBlank): the lines in
     * between still get their HBlank / start-of-display DMA */
    for (int l = (cur_line + 1) % 263;; l = (l + 1) % 263) { dma_line(l); if (l == 192) break; }
    cur_line = 192;
    next_line_at = mem_accesses + LINE_LEN;
    if (vcount_line() == 192) { io[4] |= 4; if (io[4] & 0x20) { irq_pending_extra |= 4; vcount_irq_seen = 1; } } else io[4] &= ~4;
}
/* Prozessor wartet (OS_Halt/Leerlauf): kommt die VCount-Zeile vor dem nächsten VBlank,
 * vergeht die Zeit nur bis dorthin. Rückgabe 1, wenn ein VCount-Interrupt ansteht. */
static int halt_to_vcount(void) {
    /* BISR 0.3.4: on line 192 the next VBlank is a whole frame away, not 0 lines (scanline.h);
     * before, the VCount interrupt never came while all threads waited (waitFrameSync hang) */
    int lyc = vcount_line();
    if (!scan_vcount_before_vblank(cur_line, lyc, io[4] & 0x20)) return 0;
#ifdef PLATFORM_SDL
    if (present_pending && cur_line >= 192 && lyc < 192) { present_at_line0++; present_frame(); }   /* BISR 0.2.9: passes line 0 */
#endif
    for (int l = (cur_line + 1) % 263;; l = (l + 1) % 263) { dma_line(l); if (l == lyc) break; }   /* BISR 0.3.1 */
    cur_line = lyc;
    next_line_at = mem_accesses + LINE_LEN;
    io[4] |= 4;
    irq_pending_extra |= 4;
    vcount_irq_seen = 1;
    HLE(SIMULIERT, "Warten bis zur VCount-Zeile (Zeit springt dorthin)");
    return 1;
}

static uint64_t ev_stamp;   /* zählt Ereignisse, die Speicher oder Interrupts ändern können (rc_spin) */
static void prof_sample(void);   /* Stichprobe: wo verbraucht das Spiel seine Zugriffe? */
#define BUDGET() do { \
        if (++mem_accesses > mem_budget) stop("Speicherzugriffs-Budget aufgebraucht"); \
        if (mem_accesses >= next_line_at) { line_event(); ev_stamp++; } \
        if ((mem_accesses & 0xffff) == 0) prof_sample(); \
        if ((mem_accesses & TICK_MASK) == 0) { tick_pending = 1; ev_stamp++; } \
        if (card_countdown && !--card_countdown) { card_fire(); ev_stamp++; } \
        if (arm7_card_countdown && !--arm7_card_countdown) { arm7_card_reply_release_reason("countdown"); ev_stamp++; } \
    } while (0)

/* Interrupts auch in engen Warteschleifen ohne Funktionsaufruf: Steht etwas an,
 * wird es beim nächsten Lesezugriff des Spielcodes ausgeliefert (nie aus eigenem
 * Ersatz-Code heraus, nie mit gesperrten Interrupts, nie mit Thread-Wechsel). */
int platform_inhibit_irq;
static int in_irq;
static int sched_active;
static int deliver_pending(CPU *c);
static void vblank(CPU *c);
static uint64_t poll_irqs;

/* Welche Funktion lief, als in einer Warteschleife unterbrochen wurde? */
static struct { uint32_t addr; uint64_t n; } poll_where[16];
static uint32_t ring_last(void);

static void poll_deliver(void) {
    uint32_t w = ring_last();
    for (int i = 0; i < 16; i++)
        if (poll_where[i].addr == w || !poll_where[i].addr) { poll_where[i].addr = w; poll_where[i].n++; break; }
    ev_stamp++;
    platform_inhibit_irq++;
    if (deliver_pending(&cpu)) {
        poll_irqs++;
        HLE(SIMULIERT, "Interrupt in einer Warteschleife ausgeliefert (beim Lesezugriff)");
    } else if (tick_pending) {
        tick_pending = 0;
        HLE(SIMULIERT, "Zeit-Takt in einer Warteschleife (beim Lesezugriff)");
        vblank(&cpu);
    }
    platform_inhibit_irq--;
}

#define POLL_IRQ() do { \
        if (((irq_pending_extra & io32(0x210)) || tick_pending || !arm7_recv_empty()) && sched_active && !in_irq && \
            !platform_inhibit_irq && (io[0x208] & 1) && !(cpu.cpsr_ctrl & 0x80)) poll_deliver(); \
    } while (0)

/* Watchpoint (Fehlersuche): Schreibzugriffe auf [watch_lo, watch_hi) protokollieren */
static uint32_t watch_lo, watch_hi;
static uint32_t ctx_addr;   /* optional: Funktion, deren Vorgeschichte/Argumente gezeigt werden */
static uint32_t ctx_more[8];   /* weitere Adressen (Argument "a,b,c") */
static uint32_t ring_last(void);
static const char *fn_name(uint32_t addr);
static uint64_t watch_frames(void);
static uint32_t ring[64];      /* (vorläufige Definition, siehe unten) */
static unsigned ring_pos;
static void watch(uint32_t a, uint32_t v, int size) {
    static int shown;
    static long long from = -1;
    if (from < 0) from = getenv("BIS_WATCH_FROM") ? atoll(getenv("BIS_WATCH_FROM")) : 0;   /* ab Frame */
    if (a + (uint32_t)size <= watch_lo || a >= watch_hi || (long long)watch_frames() < from || shown++ >= 4000) return;
    fprintf(stderr, "  [watch] wr%d %08x = %08x  in %s  (Frame %llu Zeile %d, lr=%08x sp=%08x)  davor:", size * 8, a, v,
            fn_name(ring_last()), (unsigned long long)watch_frames(), cur_line, cpu.r[14], cpu.r[13]);
    for (int i = 5; i >= 2; i--) fprintf(stderr, " %s", fn_name(ring[(ring_pos - i) & 63]));
    fprintf(stderr, "\n");
}
#define WATCH(a, v, s) do { if (watch_hi) watch(a, v, s); } while (0)

static uint32_t rwatch_addr, rwatch_len = 4;   /* Fehlersuche: BIS_RWATCH=adresse[:laenge] (Lesezugriffe) */
static void rwatch_hit(uint32_t a, int size);
static uint32_t rd_ring[16], rd_pos;   /* letzte Lesezugriffe außerhalb von Interrupts (Bericht) */
#define RWATCH(a, s) do { if (!in_irq) rd_ring[rd_pos++ & 15] = (a); \
    if (rwatch_addr && (uint32_t)((a) - rwatch_addr) < rwatch_len) rwatch_hit(a, s); } while (0)
/* Warteschleifen (vom Recompiler erkannt, siehe spin_loop in recomp.py): Die Schleife
 * liest nur Speicher und hängt nur von den gelesenen Werten ab. Lief die letzte Runde ohne
 * Ereignis dazwischen und las sie nur RAM, laufen alle weiteren Runden bis zum nächsten
 * Ereignis (Bildzeile, Takt, Karte, Stichprobe, Budget) genauso ab. Diese Runden werden
 * übersprungen: Die Zugriffe werden gezählt, aber nicht ausgeführt. Es bleiben immer
 * weniger Zugriffe als bis zum Ereignis übrig, also kommt es beim selben Zugriff wie
 * ohne Abkürzung - der Ablauf ist bitgleich, nur schneller. */
static uint32_t spin_loop_at;
static uint64_t spin_at, spin_stamp, spin_skipped;
/* Darf eine Warteschleife hier lesen? RAM, und GXSTAT: das ändert sich nur durch GX-Befehle
 * (schreibt die Schleife nicht) oder im VBlank (ein Ereignis, vor dem wir ohnehin anhalten). */
static int ram_addr(uint32_t a) { return (a >> 24) == 0x02 || (a >> 24) == 0x01 || (a & ~3u) == 0x04000600u; }
static uint64_t until(uint64_t d, uint64_t m) { return m < d ? m : d; }
void rc_spin(CPU *c, uint32_t loop, uint32_t n) {
    (void)c;
    if (spin_off) return;
    if (loop != spin_loop_at || spin_at + n != mem_accesses || spin_stamp != ev_stamp || in_irq) {
        spin_loop_at = loop; spin_at = mem_accesses; spin_stamp = ev_stamp;   /* erste Runde: nur merken */
        return;
    }
    spin_at = mem_accesses;
    for (uint32_t i = 1; i <= n; i++) if (!ram_addr(rd_ring[(rd_pos - i) & 15])) return;
    if (((irq_pending_extra & io32(0x210)) || tick_pending || !arm7_recv_empty()) && sched_active &&
        !platform_inhibit_irq && (io[0x208] & 1) && !(cpu.cpsr_ctrl & 0x80)) return;   /* POLL_IRQ käme */
    uint64_t d = next_line_at > mem_accesses ? next_line_at - mem_accesses : 1;
    d = until(d, 0x10000 - (mem_accesses & 0xffff));
    d = until(d, TICK_MASK + 1 - (mem_accesses & TICK_MASK));
    if (card_countdown) d = until(d, card_countdown);
    if (arm7_card_countdown) d = until(d, arm7_card_countdown);   /* BISR 0.3.1 */
    if (mem_budget != UINT64_MAX) d = until(d, mem_budget >= mem_accesses ? mem_budget - mem_accesses + 1 : 1);
    uint64_t skip = (d - 1) / n * n;
    if (!skip) return;
    mem_accesses += skip;
    if (card_countdown) card_countdown -= (uint32_t)skip;
    if (arm7_card_countdown) arm7_card_countdown -= (uint32_t)skip;
    spin_at = mem_accesses;
    spin_skipped += skip;
    HLE(SIMULIERT, "Warteschleife: Runden bis zum naechsten Ereignis uebersprungen (bitgleich)");
}

uint8_t rd8(uint32_t a) {
    BUDGET(); POLL_IRQ(); RWATCH(a, 1);
    uint8_t *p = ptr(a); if (p) return *p;
    if ((a >> 24) == 4) return (uint8_t)io_read(a, 1);
    unmapped("rd8", a); return 0;
}
uint16_t rd16(uint32_t a) {
    BUDGET(); POLL_IRQ(); RWATCH(a, 2); a &= ~1u;
    uint8_t *p = ptr(a); if (p) return (uint16_t)(p[0] | p[1] << 8);
    if ((a >> 24) == 4) return (uint16_t)io_read(a, 2);
    unmapped("rd16", a); return 0;
}
static void rwatch_hit(uint32_t a, int size) {
    static int shown;
    static long long from = -1;
    if (from < 0) from = getenv("BIS_WATCH_FROM") ? atoll(getenv("BIS_WATCH_FROM")) : 0;   /* ab Frame */
    if ((long long)watch_frames() < from) return;
    if (shown++ < 400) fprintf(stderr, "  [rwatch] rd%d %08x in %s (Frame %llu, lr=%08x)\n", size * 8, a,
                              fn_name(ring_last()), (unsigned long long)watch_frames(), cpu.r[14]);
}
uint32_t rd32(uint32_t a) {
    BUDGET(); POLL_IRQ(); RWATCH(a, 4);
    uint32_t rot = (a & 3) * 8; a &= ~3u;
    uint32_t v;
    uint8_t *p = ptr(a);
    if (p) v = p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
    else if ((a >> 24) == 4) v = io_read(a, 4);
    else { unmapped("rd32", a); v = 0; }
    return ROR32(v, rot);
}
void wr8(uint32_t a, uint32_t v) {
    BUDGET(); WATCH(a, v, 1);
    uint8_t *p = ptr(a); if (p) { *p = (uint8_t)v; return; }
    if ((a >> 24) == 4) { io_write(a, v, 1); return; }
    unmapped("wr8", a);
}
void wr16(uint32_t a, uint32_t v) {
    BUDGET(); a &= ~1u; WATCH(a, v, 2);
    uint8_t *p = ptr(a); if (p) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); return; }
    if ((a >> 24) == 4) { io_write(a, v, 2); return; }
    unmapped("wr16", a);
}
void wr32(uint32_t a, uint32_t v) {
    BUDGET(); a &= ~3u; WATCH(a, v, 4);
    uint8_t *p = ptr(a);
    if (p) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); return; }
    if ((a >> 24) == 4) { io_write(a, v, 4); return; }
    unmapped("wr32", a);
}

/* ================================================================ Funktionen */

typedef struct {
    uint32_t addr; int ov; RcFunc fn; const char *name; uint64_t calls;
    uint32_t first_ctx[12];   /* die 12 Funktionen vor dem ersten Aufruf */
} FnInfo;
static FnInfo *fns;
static unsigned nfns;

/* Overlay-Inhalte, um zu erkennen, welches Overlay gerade im RAM liegt */
static struct { uint32_t base; uint32_t size; uint8_t *data; } ovl[256];

static int cmp_fn(const void *a, const void *b) {
    const FnInfo *x = a, *y = b;
    return x->addr < y->addr ? -1 : x->addr > y->addr;
}

static int overlay_present(int id, uint32_t addr) {
    if (id < 0) return 1;
    if (!ovl[id].data || addr < ovl[id].base || addr + 16 > ovl[id].base + ovl[id].size) return 0;
    uint8_t *p = ptr(addr);
    return p && memcmp(p, ovl[id].data + (addr - ovl[id].base), 16) == 0;
}

static FnInfo *find_fn(uint32_t addr) {
    addr &= ~1u;
    unsigned lo = 0, hi = nfns;
    while (lo < hi) { unsigned m = (lo + hi) / 2; if (fns[m].addr < addr) lo = m + 1; else hi = m; }
    FnInfo *best = NULL;
    for (unsigned i = lo; i < nfns && fns[i].addr == addr; i++) {
        if (fns[i].ov < 0) return &fns[i];
        if (overlay_present(fns[i].ov, addr)) best = &fns[i];
    }
    return best;
}

static const char *fn_name(uint32_t addr) {
    FnInfo *f = find_fn(addr);
    if (f) return f->name;
    static char buf[4][16]; static int k;
    snprintf(buf[k & 3], sizeof buf[0], "?%08x", addr);
    return buf[k++ & 3];
}

static uint32_t ring[64];
static unsigned ring_pos;
static uint64_t fn_entries;
static void resched_if_pending(CPU *c);
static uint32_t last_outside_irq;   /* zuletzt betretene Funktion außerhalb von Interrupts */
static uint32_t ring_last(void) { return last_outside_irq; }

/* Stichproben-Profil: alle 65536 Zugriffe die Funktion, in der das Spiel gerade steht
 * (außerhalb von Interrupts; Interrupts zählen als eigene Zeile). Zeigt, wohin die
 * Zugriffe eines Frames gehen – auch Warteschleifen ohne Funktionsaufruf. */
#define PSAMP 128
static struct { uint32_t addr; uint64_t n; } psamp[PSAMP];
static uint64_t psamp_total;
static struct { uint32_t addr; uint64_t n; } psamp_rd[PSAMP];
static void prof_sample(void) {
    uint32_t a = in_irq ? 1u : last_outside_irq;
    psamp_total++;
    if (!in_irq) {   /* zuletzt gelesene Adresse: zeigt die Speicherstelle einer Warteschleife */
        uint32_t r = rd_ring[(rd_pos - 1) & 15];
        for (int i = 0; i < PSAMP; i++)
            if (psamp_rd[i].addr == r || !psamp_rd[i].addr) { psamp_rd[i].addr = r; psamp_rd[i].n++; break; }
    }
    for (int i = 0; i < PSAMP; i++)
        if (psamp[i].addr == a || !psamp[i].addr) { psamp[i].addr = a; psamp[i].n++; return; }
}
static void prof_reset(void) { memset(psamp, 0, sizeof psamp); memset(psamp_rd, 0, sizeof psamp_rd); psamp_total = 0; }

/* BISR 0.3.3: code trail. Every function the game runs for the first time (keyed by address and
 * its first code word, so overlays at the same address count separately), with time, frame and
 * caller. Hitting a Save Album runs code that ran never before; the newest entries at exit or in
 * a snapshot (Ctrl+F10) show which part of that code ran and where it stopped. */
static uint64_t frames;   /* defined below (tentative definition) */
static FnInfo *fn_containing(uint32_t addr);
#define TRAIL_HASH 65536u
#define TRAIL_RING 400u
static uint64_t trail_key[TRAIL_HASH];
static struct { uint32_t addr, lr; uint64_t frame, us; } trail[TRAIL_RING];
static unsigned trail_n;
static uint64_t trail_total;
static void trail_note(CPU *c, uint32_t addr) {
    const uint8_t *p = ptr(addr & ~1u);
    uint32_t w = p ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24 : 0;
    uint64_t key = ((uint64_t)w << 32 | addr) | 1u;   /* never 0 */
    uint32_t h = (uint32_t)((key * 0x9e3779b97f4a7c15ull) >> 48);
    for (unsigned k = 0; k < TRAIL_HASH; k++, h = (h + 1) & (TRAIL_HASH - 1)) {
        if (trail_key[h] == key) return;
        if (!trail_key[h]) { trail_key[h] = key; break; }
    }
    unsigned i = trail_n++ % TRAIL_RING;
    trail[i].addr = addr; trail[i].lr = c->r[14]; trail[i].frame = frames; trail[i].us = diag_now_us();
    trail_total++;
}
static void trail_print(FILE *f, unsigned max) {
    unsigned n = trail_n < TRAIL_RING ? trail_n : TRAIL_RING;
    if (n > max) n = max;
    fprintf(f, "  [trail] %llu different functions ran; the newest %u first runs (time s, frame, function, caller):\n",
            (unsigned long long)trail_total, n);
    for (unsigned k = n; k >= 1; k--) {
        unsigned i = (trail_n - k) % TRAIL_RING;
        FnInfo *in = fn_containing(trail[i].lr);
        fprintf(f, "  [trail] %9.3f %7llu %08x %-28s from %08x (%s)\n", (double)trail[i].us / 1e6,
                (unsigned long long)trail[i].frame, trail[i].addr, fn_name(trail[i].addr), trail[i].lr,
                in ? in->name : "?");
    }
}
static void trail_snapshot(FILE *f) { trail_print(f, TRAIL_RING); }

void rc_enter(CPU *c, uint32_t addr) {
    trail_note(c, addr);
    /* Antwort des ARM7 oder Geräte-Interrupt liegt bereit: am sicheren Punkt ausliefern */
    if (!in_irq && (!arm7_recv_empty() || (irq_pending_extra & io32(0x210))) && (io[0x208] & 1) && !(c->cpsr_ctrl & 0x80)) {
        if (deliver_pending(c)) resched_if_pending(c);
    }
    /* Sicherer Punkt für den zählerbasierten Takt: nur wenn Interrupts erlaubt
     * sind (IME an, I-Bit im CPSR aus) – so wie auf der echten Hardware. */
    if (tick_pending && !in_irq && (io[0x208] & 1) && !(c->cpsr_ctrl & 0x80)) {
        tick_pending = 0;
        HLE(SIMULIERT, "Zeit-Takt alle 2^22 Speicherzugriffe (an Funktionsanfaengen)");
        vblank(c);
        resched_if_pending(c);
    }
    ring[ring_pos++ & 63] = addr;
    if (!in_irq) last_outside_irq = addr;
    int ctx_hit = addr == ctx_addr;
    for (int k = 0; k < 8 && ctx_more[k] && !ctx_hit; k++) ctx_hit = addr == ctx_more[k];
    if (ctx_hit) {
        static int shown;
        if (shown++ < 100000) {
            fprintf(stderr, "  [args] %08x(r0=%08x r1=%08x r2=%08x r3=%08x) lr=%08x  Frame %llu  davor:",
                    addr, c->r[0], c->r[1], c->r[2], c->r[3], c->r[14], (unsigned long long)watch_frames());
            for (int i = 6; i >= 2; i--) fprintf(stderr, " %s", fn_name(ring[(ring_pos - i) & 63]));
            fprintf(stderr, "\n");
            /* BIS_CTXMEM="ac*:40,c00:10": Worte ab r0+off ausgeben ("*": erst Zeiger lesen) */
            platform_inhibit_irq++;
            for (const char *s = getenv("BIS_CTXMEM"); s && *s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL) {
                char *e;
                uint32_t off = (uint32_t)strtoul(s, &e, 16), a = c->r[0] + off;
                if (*e == '*') { a = rd32(a); e++; }
                uint32_t n = *e == ':' ? (uint32_t)strtoul(e + 1, NULL, 16) : 0x10;
                fprintf(stderr, "        [%x%s] %08x:", off, strchr(s, '*') && strchr(s, '*') < e ? "*" : "", a);
                for (uint32_t i = 0; i < n; i += 4) fprintf(stderr, " %08x", rd32(a + i));
                fprintf(stderr, "\n");
            }
            platform_inhibit_irq--;
        }
    }
    fn_entries++;
    if (!profile_calls) return;   /* Aufrufstatistik (teuer: Suche bei jedem Aufruf) */
    FnInfo *f = find_fn(addr);
    if (f) {
        if (f->calls++ == 0)
            for (int i = 0; i < 12; i++) f->first_ctx[i] = ring[(ring_pos - 13 + i) & 63];
    }
}

static const char *current_fn_name(void) { return fn_name(ring[(ring_pos - 1) & 63]); }
int platform_is_function(uint32_t addr) { return find_fn(addr) != NULL; }

/* BISR 0.3.0: the loaded function that contains addr (for "no target" reports) */
static FnInfo *fn_containing(uint32_t addr) {
    addr &= ~1u;
    unsigned lo = 0, hi = nfns;
    while (lo < hi) { unsigned m = (lo + hi) / 2; if (fns[m].addr <= addr) lo = m + 1; else hi = m; }
    for (unsigned i = lo; i-- > 0 && addr - fns[i].addr < 0x4000;) {
        if (fns[i].ov < 0 || overlay_present(fns[i].ov, fns[i].addr)) return &fns[i];
    }
    return NULL;
}

static uint64_t indirect_fail;
/* BISR 0.3.0: every distinct missing target once (was: only the first 10 failures) */
static struct { uint32_t addr; uint64_t n; } miss[64];
static unsigned nmiss;
void rc_call_indirect(CPU *c, uint32_t addr) {
    FnInfo *f = find_fn(addr);
    if (!f) {
        indirect_fail++;
        unsigned k = 0;
        while (k < nmiss && miss[k].addr != addr) k++;
        if (k < nmiss) miss[k].n++;
        else if (nmiss < 64) {
            miss[nmiss].addr = addr; miss[nmiss++].n = 1;
            FnInfo *in = fn_containing(addr);
            fprintf(stderr, "  [call] kein Ziel fuer 0x%08x (aus %s)", addr, fn_name(ring[(ring_pos - 1) & 63]));
            if (in) fprintf(stderr, ", liegt in %s+0x%x", in->name, addr - in->addr);
            fprintf(stderr, "\n         r0=%08x r1=%08x r2=%08x r3=%08x sp=%08x lr=%08x\n",
                    c->r[0], c->r[1], c->r[2], c->r[3], c->r[13], c->r[14]);
        }
        if (addr == 0) stop("Aufruf ueber Nullzeiger");
        return;
    }
    f->fn(c);
}
void rc_jump_indirect(CPU *c, uint32_t addr) { rc_call_indirect(c, addr); }

static uint64_t fallthroughs;
void rc_fallthrough(CPU *c, uint32_t addr) {
    fallthroughs++;
    rc_call_indirect(c, addr);
}

#define TODO_MAX 64
static struct { const char *what; uint64_t n; } todos[TODO_MAX];
void rc_todo(CPU *c, const char *what) {
    (void)c;
    for (int i = 0; i < TODO_MAX; i++) {
        if (todos[i].what == what || !todos[i].what) { todos[i].what = what; todos[i].n++; return; }
    }
}

/* ================================================================ Interrupts */

#define IRQ_HANDLER_PTR 0x027e3ffcu
#define IRQ_CHECK_FLAGS 0x027e3ff8u
#define IRQ_STACK_TOP   0x027e3f80u

static uint64_t frames, frame_limit;
static uint64_t watch_frames(void) { return frames; }

/* Läuft innerhalb von sched_irq: CPU-Kontext wird davor gesichert und danach
 * wiederhergestellt, ein Thread-Wechsel im Interrupt wäre ein Verstoß. */
static void irq_entry(CPU *c, void *arg) {
    uint32_t handler = (uint32_t)(uintptr_t)arg;
    in_irq = 1;
    c->r[13] = IRQ_STACK_TOP;
    c->r[14] = 0;
    c->cpsr_ctrl = 0x92;      /* IRQ-Modus, weitere IRQs gesperrt */
    rc_call_indirect(c, handler);
    in_irq = 0;
}

/* force = Interrupt auch bei gesetztem I-Bit ausliefern (nur für den simulierten
 * Leerlauf in OS_SelectThread, der innerhalb einer gesperrten Sektion läuft) */
static int irq_force;

/* BISR 0.3.1: interrupts the game has masked in IE stay latched in IF and are delivered as
 * soon as IE enables them, unless the game acknowledges them in IF first (hardware: the IRQ
 * line is IME && (IE & IF), re-evaluated on every IE/IF change; melonDS src/NDS.cpp
 * NDS::UpdateIRQ, GBATEK "DS Interrupts"). Before, a VBlank arriving while the game had
 * masked it was lost for good. The battle loop masks VBlank around its manual texture
 * flush (mlbis-decomp ov008 clBtlSys::run, OS_DisableIrqMask(OS_IE_V_BLANK)); losing the
 * VBlank there skipped clBtlSys::onVBlank for that frame. */
static uint32_t irq_deferred;      /* subset of irq_pending_extra that is already set in IF */
static uint64_t irq_deferred_delivered;
static uint64_t irq_latched_us[32];   /* BISR 0.3.2: when a masked interrupt was latched */
static int irq_ctz(uint32_t b) { int i = 0; while (i < 31 && !(b >> i & 1)) i++; return i; }
static int raise_irq(CPU *c, uint32_t bits) {
    set_io32(0x214, io32(0x214) | bits);
    diag_hw.irq_raised++;
    uint32_t masked = bits & ~io32(0x210);
    if (masked) {
        uint32_t fresh = masked & ~irq_deferred;
        irq_pending_extra |= masked; irq_deferred |= masked;
        if (fresh) {   /* BISR 0.3.2 */
            diag_hw.irq_masked_latched++;
            if (fresh & 1) diag_hw.irq_vblank_while_masked++;
            for (uint32_t b = fresh; b; b &= b - 1) irq_latched_us[irq_ctz(b)] = diag_now_us();
            if (DIAG_ON(DIAG_DETAILED))
                diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_IRQ, DIAG_SEV_INFO, "IRQ_LATCHED_WHILE_MASKED",
                           "bits=0x%06x ie=0x%06x if=0x%06x ime=%u line=%d function=%s", fresh, io32(0x210), io32(0x214),
                           io32(0x208) & 1, cur_line, current_fn_name());
        }
    }
    if (in_irq || !(io32(0x208) & 1) || !(io32(0x210) & bits)) return 0;
    if ((c->cpsr_ctrl & 0x80) && !irq_force) return 0;   /* I-Bit: Interrupts gesperrt */
    platform_inhibit_irq++;
    uint32_t handler = rd32(IRQ_HANDLER_PTR);
    diag_hw.irq_delivered++;
    if (DIAG_ON(DIAG_TRACE))
        diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_IRQ, DIAG_SEV_TRACE, "IRQ_DELIVER",
                   "bits=0x%06x ie=0x%06x if=0x%06x line=%d handler=0x%08x", bits, io32(0x210), io32(0x214), cur_line, handler);
    if (handler) sched_irq(c, bits, irq_entry, (void *)(uintptr_t)handler);
    platform_inhibit_irq--;
    return 1;
}

#define IRQ_IPC_RECV (1u << 18)   /* IPC-Empfangs-FIFO nicht leer */

/* Liefert anstehende Interrupts aus, die nicht vom Frame-Takt kommen
 * (bisher: Antworten des ARM7). Rückgabe 1, wenn etwas ausgeliefert wurde. */
static int deliver_pending(CPU *c) {
    /* BISR 0.3.1: latched interrupts the game acknowledged in IF while masked are gone */
    uint32_t acked = irq_deferred & ~io32(0x214);
    irq_pending_extra &= ~acked; irq_deferred &= ~acked;
    for (uint32_t b = acked; b; b &= b - 1) diag_hw.irq_acked_while_masked++;   /* BISR 0.3.2 */
    if (acked && DIAG_ON(DIAG_DETAILED))
        diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_IRQ, DIAG_SEV_INFO, "IRQ_ACKED_WHILE_MASKED", "bits=0x%06x", acked);
    uint32_t bits = (arm7_recv_empty() ? 0 : IRQ_IPC_RECV) | irq_pending_extra;
    bits &= io32(0x210);
    if (!bits) return 0;
    if (bits & IRQ_IPC_RECV) diag_hw.ipc_irq++;
    if (bits & irq_deferred) {
        irq_deferred_delivered++;
        diag_hw.irq_late_delivered++;
        HLE(ORIGINAL, "Interrupt nach Freigabe in IE nachgeliefert (stand in IF)");
        if (DIAG_ON(DIAG_DETAILED)) {
            uint32_t late = bits & irq_deferred;
            diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_IRQ, DIAG_SEV_INFO, "IRQ_DELIVERED_AFTER_ENABLE",
                       "bits=0x%06x waited_us=%llu ie=0x%06x line=%d", late,
                       (unsigned long long)(diag_now_us() - irq_latched_us[irq_ctz(late)]), io32(0x210), cur_line);
        }
    }
    irq_deferred &= ~bits;
    irq_pending_extra &= ~bits;
    raise_irq(c, bits);
    return 1;
}

/* ---- Bild ausgeben: beide Engines als PNG (oben/unten nach POWCNT1 Bit 15) */
static char frames_dir[1024];
static uint64_t dump_every = 100, dump_from;   /* BIS_DUMP_FROM: erst ab diesem Frame */

static void dump_frame(const char *tag) {
    static uint32_t top[256 * 192], bottom[256 * 192], both[256 * 384];
    static int warned;
    Gfx2D g = { io, pal, oam, gpu3d_frame() };
    unsigned missing = 0;
    int a_on_top = (io16(0x304) >> 15) & 1;
    int bright = getenv("BIS_NOBRIGHT") ? 0 : 1;   /* Fehlersuche: Master-Helligkeit ignorieren */
    render2d_engine(&g, a_on_top ? 0 : 1, top, bright, &missing);
    render2d_engine(&g, a_on_top ? 1 : 0, bottom, bright, &missing);
    memcpy(both, top, sizeof top);
    memcpy(both + 256 * 192, bottom, sizeof bottom);
    char path[1200];
    snprintf(path, sizeof path, "%s/frame_%s.png", frames_dir, tag);
    if (!png_write_rgb(path, 256, 384, both) && !warned++) fprintf(stderr, "  [bild] kann %s nicht schreiben\n", path);
    if (getenv("BIS_3DPNG")) {   /* Fehlersuche: reines 3D-Bild (Alpha 0 = magenta) */
        const Px3D *d = gpu3d_frame();
        for (int i = 0; i < 256 * 192; i++) {
            uint16_t c = d[i].color;
            uint32_t r = (c & 31) << 3, g = ((c >> 5) & 31) << 3, b = ((c >> 10) & 31) << 3;
            top[i] = d[i].alpha ? r << 16 | g << 8 | b : 0xff00ff;
        }
        snprintf(path, sizeof path, "%s/frame_%s_3d.png", frames_dir, tag);
        png_write_rgb(path, 256, 192, top);
    }
    static const char *const miss_name[] = {
        "Renderer: affine/erweiterte Hintergruende", "Renderer: 3D-Ebene (BG0 von Engine A)",
        "Renderer: affine Sprites", "Renderer: Bitmap-Sprites", "Renderer: Fenster",
        "Renderer: Alpha-Blending", "Renderer: Anzeigemodus 2/3 (VRAM/Hauptspeicher)", "Renderer: Mosaik" };
    if (getenv("BIS_LAYERPNG")) {   /* Fehlersuche: jede Ebene einzeln (BG0-3, Sprites) */
        unsigned keep = render2d_layer_mask, m2 = 0;
        for (int l = 0; l < 5; l++) {
            render2d_layer_mask = 1u << l;
            render2d_engine(&g, a_on_top ? 0 : 1, both, 0, &m2);
            render2d_engine(&g, a_on_top ? 1 : 0, both + 256 * 192, 0, &m2);
            snprintf(path, sizeof path, "%s/frame_%s_L%d.png", frames_dir, tag, l);
            png_write_rgb(path, 256, 384, both);
        }
        render2d_layer_mask = keep;
        for (int e = 0; e < 2; e++) {
            uint32_t b = e ? 0x1000 : 0;
            fprintf(stderr, "  [2d] Bild %s Engine %c: DISPCNT %08x BGCNT %04x %04x %04x %04x BLDCNT %04x WININ %04x WINOUT %04x\n",
                    tag, 'A' + e, io32(b), io16(b + 8), io16(b + 10), io16(b + 12), io16(b + 14), io16(b + 0x50), io16(b + 0x48), io16(b + 0x4a));
        }
    }
    if (missing && getenv("BIS_MISSLOG"))   /* Fehlersuche: was fehlt in welchem Bild */
        fprintf(stderr, "  [2d] Bild %s: fehlt %02x  DISPCNT A %08x B %08x\n", tag, missing, io32(0x000), io32(0x1000));
    for (int i = 0; i < 8; i++) if (missing & (1u << i)) HLE(FEHLT, miss_name[i]);
    HLE(ORIGINAL, "Renderer: Text-Hintergruende, Sprites, Paletten, Helligkeit, Blending");
    static const char *const g3d_name[] = {
        "3D: Schatten-Polygone", "3D: Nebel", "3D: Kantenmarkierung", "3D: Anti-Aliasing",
        "3D: Texturkoordinaten aus Normale/Vertex (Skalierung ungeprueft)", "3D: Rear-Plane-Bitmap",
        "3D: Box-Test (meldet immer sichtbar)", "3D: Polygon-/Vertex-Speicher voll" };
    unsigned gf = gpu3d_flags();
    for (int i = 0; i < 8; i++) if (gf & (1u << i)) HLE(i == 6 ? SIMULIERT : FEHLT, g3d_name[i]);
}

void platform_idle(CPU *c) {
    irq_force = 1;
    HLE(SIMULIERT, "Leerlauf in OS_SelectThread: Interrupt trotz gesperrtem I-Bit");
    if (arm7_card_reply_held()) arm7_card_reply_release_reason("idle");   /* BISR 0.3.1: all threads wait for it */
    if (card_countdown || card_fire_pending) {   /* alle warten: die Karten-Übertragung wird fertig */
        card_countdown = 0;
        card_fire();
    }
    if (!deliver_pending(c)) { if (halt_to_vcount()) deliver_pending(c); else vblank(c); }
    irq_force = 0;
}

/* Interrupt hat einen Thread geweckt: wie beim Verlassen eines echten IRQs neu
 * planen. Der unterbrochene Thread wird komplett gesichert. */
static void resched_if_pending(CPU *c) {
    if (!platform_resched_pending) return;
    platform_resched_pending = 0;
    CPU keep = *c;
    rc_OS_RescheduleThread(c);
    *c = keep;
}

/* ---- Eingabe-Automatik (Tests ohne Fenster), Umgebungsvariable BIS_INPUT:
 *   "1100:start,1300:a,1500:a"  -> Taste ab diesem Frame für 6 Frames gedrückt
 * Tasten: a b x y start select up down left right l r. Reproduzierbar, da an Frames gebunden. */
/* BISR: kind 0 = Taste, 1 = Touch (tx/ty), 2 = Mikrofon */
static struct { uint64_t frame; uint16_t keybit; int xy; int kind, tx, ty; } script[1024];
static int script_n;

static void script_load(void) {
    if (getenv("BIS_RWATCH")) {
        char *colon;
        rwatch_addr = (uint32_t)strtoul(getenv("BIS_RWATCH"), &colon, 16) & ~3u;
        if (*colon == ':') rwatch_len = (uint32_t)strtoul(colon + 1, NULL, 16);
    }
    if (getenv("BIS_LAYERS")) render2d_layer_mask = (unsigned)strtoul(getenv("BIS_LAYERS"), NULL, 16);
    const char *s = getenv("BIS_INPUT");
    static const struct { const char *name; uint16_t bit; int xy; } names[] = {
        { "a", 1 << 0, 0 }, { "b", 1 << 1, 0 }, { "select", 1 << 2, 0 }, { "start", 1 << 3, 0 },
        { "right", 1 << 4, 0 }, { "left", 1 << 5, 0 }, { "up", 1 << 6, 0 }, { "down", 1 << 7, 0 },
        { "r", 1 << 8, 0 }, { "l", 1 << 9, 0 }, { "x", 0x400, 1 }, { "y", 0x800, 1 } };
    while (s && *s && script_n < 1024) {
        char key[16] = { 0 };
        unsigned long long f;
        if (sscanf(s, "%llu:%15[a-z]", &f, key) != 2) break;
        /* BISR: "F:touch@X/Y" (Stift auf dem unteren Bildschirm) und "F:mic" (Pusten) */
        if (!strcmp(key, "touch")) {
            int tx = 0, ty = 0;
            const char *at = strchr(s, '@');
            if (at && sscanf(at, "@%d/%d", &tx, &ty) == 2) {
                script[script_n].frame = f; script[script_n].kind = 1;
                script[script_n].tx = tx; script[script_n].ty = ty; script_n++;
            }
        } else if (!strcmp(key, "mic")) {
            script[script_n].frame = f; script[script_n].kind = 2; script_n++;
        }
        for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
            if (!strcmp(key, names[i].name)) { script[script_n].frame = f; script[script_n].keybit = names[i].bit; script[script_n].xy = names[i].xy; script_n++; }
        s = strchr(s, ',');
        if (s) s++;
    }
}

static void script_apply(void) {
    if (!script_n) return;
    keys_in = 0x03ff;
    keys_xy = 0x0c00;
    HostInput hi = { 0, 0, 0, 0 };
    for (int i = 0; i < script_n; i++) {
        if (frames >= script[i].frame && frames < script[i].frame + 6) {
            if (script[i].kind == 1) { hi.touch_down = 1; hi.touch_x = script[i].tx; hi.touch_y = script[i].ty; }
            else if (script[i].kind == 2) hi.mic_active = 1;
            else if (script[i].xy) keys_xy &= (uint16_t)~script[i].keybit; else keys_in &= (uint16_t)~script[i].keybit;
            HLE(SIMULIERT, "Tasten: Eingabe-Automatik (BIS_INPUT)");
        }
    }
    arm7_spi_set_input(&hi);
}

#ifdef PLATFORM_SDL
/* BISR 0.2.9: WHEN the picture is taken.
 * On the DS the frame shown after a VBlank is drawn line by line from line 0 on, with the OAM,
 * scroll and blend registers as the game's VBlank code has just set them, and with the 3D image
 * the game finished before that VBlank (swapped at the VBlank, rendered during the next frame).
 * Until 0.2.8 BISR drew the 2D layers at the very START of VBlank, before the game's VBlank
 * code ran, but already with the new 3D image: sprites and backgrounds were one frame older
 * than the 3D layer, so 2D sprites jittered against 3D-drawn parts whenever the camera or
 * an object moved. Now the frame is taken when line 0 is reached, or earlier when the game
 * goes to sleep until the next VBlank before that (nothing can change in between).
 * BIS_PRESENT=vblank restores the old moment, for comparison. */
static void present_frame(void) {
    present_pending = 0;
    present_count++;
    /* Echtzeit: Bild zeigen, Tastatur lesen, auf 60 Bilder/s bremsen */
    static uint32_t top[256 * 192], bottom[256 * 192];
    Gfx2D g = { io, pal, oam, gpu3d_frame() };
    unsigned missing = 0;
    int a_on_top = (io16(0x304) >> 15) & 1;
    platform_inhibit_irq++;
    render2d_engine(&g, a_on_top ? 0 : 1, top, 1, &missing);
    render2d_engine(&g, a_on_top ? 1 : 0, bottom, 1, &missing);
    diag_gfx.frames_rendered++;   /* BISR 0.3.2 */
    if (missing) {
        static unsigned last_missing;
        diag_gfx.render_missing++;
        if (missing != last_missing)
            DIAG_LIMITED(30, DIAG_DETAILED, DIAG_CPU_SYSTEM, DIAG_SUB_GFX, DIAG_SEV_WARN, "RENDER_UNSUPPORTED_LAYER",
                         "missing_mask=0x%02x dispcnt_a=0x%08x dispcnt_b=0x%08x frame=%llu", missing, io32(0x000),
                         io32(0x1000), (unsigned long long)frames);
        last_missing = missing;
    }
    frontend_set_main_screen(a_on_top);   /* BISR: immersive 16:9 follows the main engine */
    {   /* BISR 0.2.9: save file status in the window (errors stay until a write succeeds) */
        static unsigned seen_serial;
        const char *msg;
        unsigned serial;
        int err = arm7_save_status(&msg, &serial);
        if (serial != seen_serial) { seen_serial = serial; frontend_notice(msg, err); }
    }
    frontend_present(top, bottom);
    if (!frontend_poll(&keys_in, &keys_xy)) { platform_inhibit_irq--; stop("Fenster geschlossen"); }
    {   /* BISR: Maus als Touchscreen, Taste/Knopf als Mikrofon */
        HostInput hi;
        frontend_host_input(&hi);
        arm7_spi_set_input(&hi);
        /* BISR: the first touches go to the log with what the game's touch buffer holds
         * (samplingBufs, 0x0205bac4 in EUR per mlbis-decomp), to diagnose touch problems */
        static int was_down, logged;
        if (hi.touch_down != was_down && logged < 12) {
            const uint8_t *b = ptr(0x0205bac4u);
            fprintf(stderr, "  [touch] %s x=%d y=%d auto=%d game buffer %02x%02x %02x%02x %02x%02x %02x%02x\n",
                    hi.touch_down ? "down" : "up", hi.touch_x, hi.touch_y, arm7_spi_tp_auto_active(),
                    b[1], b[0], b[3], b[2], b[5], b[4], b[7], b[6]);
            logged++;
        }
        was_down = hi.touch_down;
    }
    frontend_pace();
    platform_inhibit_irq--;
}
#endif

/* ---------------------------------------------------------------- BISR 0.3.2: diagnostics glue */

/* DS threads as small numbers in the order they first run (T:01, T:02 ...): the SDK thread
 * structure's address is in the THREAD_SEEN event. */
static int diag_thread_id(void) {
    static uint32_t keys[64];
    static int n;
    if (!sched_active) return -1;
    uint32_t k = sched_current();
    for (int i = 0; i < n; i++) if (keys[i] == k) return i + 1;
    if (n >= 64) return 99;
    keys[n++] = k;
    diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_CPU, DIAG_SEV_INFO, "THREAD_SEEN", "thread=%d key=0x%08x", n, k);
    return n;
}

/* compact ARM9 state: the recompiled code has no program counter; "fn" is the function entered last */
static void diag_cpu_state(char *b, unsigned size) {
    const CPU *c = &cpu;
    uint32_t cpsr = (c->n << 31) | (c->z << 30) | (c->cf << 29) | (c->v << 28) | c->cpsr_ctrl;
    snprintf(b, size, "fn=0x%08x(%s) sp=0x%08x lr=0x%08x cpsr=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x "
             "r4=0x%08x r12=0x%08x in_irq=%d", ring_last(), current_fn_name(), c->r[13], c->r[14], cpsr, c->r[0],
             c->r[1], c->r[2], c->r[3], c->r[4], c->r[12], in_irq);
}

static void diag_game_state(char *b, unsigned size) {
    char fns_txt[200] = "";
    size_t o = 0;
    for (int i = 6; i >= 1 && o < sizeof fns_txt - 40; i--)
        o += (size_t)snprintf(fns_txt + o, sizeof fns_txt - o, "%s%s", i == 6 ? "" : " > ", fn_name(ring[(ring_pos - (unsigned)i) & 63]));
    snprintf(b, size, "frame %llu, line %d, battle %s, last functions: %s", (unsigned long long)frames, cur_line,
             diag_battle_current() ? "yes" : "no", fns_txt);
}

static void diag_vblank_tick(void) {
    static uint64_t last_us;
    uint64_t now = diag_now_us();
    if (last_us) diag_frame_time((double)(now - last_us) / 1000.0);
    last_us = now;
    diag_hw.vblanks++;
    diag_heartbeat();
    static uint32_t last_mode[2] = { 0xffffffffu, 0xffffffffu };
    for (int e = 0; e < 2; e++) {   /* BG mode, 3D, display mode, OBJ mapping */
        uint32_t m = io32(e ? 0x1000u : 0u) & 0x0003001fu;
        if (m != last_mode[e]) {
            if (last_mode[e] != 0xffffffffu) diag_gfx.bg_mode_changes++;
            if (DIAG_ON(DIAG_DETAILED))
                diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_GFX, DIAG_SEV_INFO, "DISPLAY_MODE_CHANGE",
                           "engine=%c bg_mode=%u bg0_3d=%u display_mode=%u dispcnt=0x%08x frame=%llu", e ? 'B' : 'A',
                           m & 7, (m >> 3) & 1, (m >> 16) & 3, io32(e ? 0x1000u : 0u), (unsigned long long)frames);
            last_mode[e] = m;
        }
    }
}

static void vblank(CPU *c) {
#ifdef PLATFORM_SDL
    if (present_pending) present_frame();   /* BISR 0.2.9: the game waited for VBlank before line 0 */
#endif
    /* BISR 0.3.4: the VCount interrupt is enabled for a line inside the frame but has not come
     * for 120 frames: the game's waitFrameSync would wait for good (the Save Album hang) */
    if ((io[4] & 0x20) && vcount_line() < 263 && !vcount_irq_seen) {
        if (++vcount_starved == 120)
            diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_IRQ, DIAG_SEV_WARN, "VCOUNT_IRQ_STARVED",
                       "line=%d frames=%u cur_line=%d ie=0x%06x function=%s", vcount_line(), vcount_starved, cur_line,
                       io32(0x210), current_fn_name());
    } else vcount_starved = 0;
    vcount_irq_seen = 0;
    sched_trace(TR_TICK, (uint32_t)frames, 0);
    frames++;
    diag_vblank_tick();   /* BISR 0.3.2: frame time, display mode, hang watchdog */
    if (arm7_card_reply_held()) arm7_card_reply_release_reason("vblank");   /* BISR 0.3.1: at the latest after a frame */
    arm7_save_vblank();   /* BISR 0.2.7: Spielstand kurz nach dem Schreiben sichern (nur mit --save) */
    {   /* Fehlersuche: BIS_PROFILE_FROM=frame zählt "Häufigste" erst ab diesem Frame */
        static long long prof_from = -2;
        if (prof_from == -2) prof_from = getenv("BIS_PROFILE_FROM") ? atoll(getenv("BIS_PROFILE_FROM")) : -1;
        if (prof_from >= 0 && (long long)frames == prof_from) {
            for (unsigned i = 0; i < nfns; i++) fns[i].calls = 0;
            prof_reset();
            hostprof_active = 1;
        }
        if (prof_from < 0) hostprof_active = 1;
    }
    platform_inhibit_irq++;
    gpu3d_vblank();     /* 3D: neue Liste übernehmen und sofort zeichnen */
    gx_fifo_irq();      /* FIFO wurde geleert: ggf. Interrupt */
    dma_vblank();
    sound_vblank();     /* ARM7-Sound: Sequenzen, Alarme, Status, Mixer */
    platform_inhibit_irq--;
#ifndef PLATFORM_SDL
    script_apply();
#endif
#ifdef PLATFORM_SDL
    /* BISR 0.2.9: shown at line 0 of the next frame (present_frame), see there */
    if (present_mode_vblank) present_frame();
    else present_pending = 1;
#endif
    /* BISR: ARM7-Ersatz für Touchscreen (Auto-Abtastung) und Mikrofon */
    platform_inhibit_irq++;
    arm7_spi_vblank();
    platform_inhibit_irq--;
    /* ARM7-Ersatz: X/Y-Tasten in den gemeinsamen Puffer (Bits 0-9 und 12-15 bleiben 0:
     * kein Debug-Knopf, Stift nicht unten, Klappe offen) */
    {
        uint8_t *xy = ptr(HW_BUTTON_XY_BUF);
        /* BISR: only X/Y (bits 10/11), Debug (13) and the lid (15) belong here, exactly as
         * the NitroSDK ARM7 writes it (pad_xyButton.c). The game reads KEYINPUT | this word,
         * so any bit 0-9 here hides a button: an earlier BISR "pen up" bit 6 blocked Up,
         * and while touching it reported Up as held. */
        uint16_t xyv = input_map_xy_buffer(keys_xy);   /* unit-tested in test_input_map.c */
        xy[0] = (uint8_t)xyv; xy[1] = (uint8_t)(xyv >> 8);
        /* ARM7-Ersatz: VBlank-Zähler im Systembereich (0x027FFC3C). Die Frame-Funktion
         * 0x01ff8d18 ruft daraus pro vergangenem Frame die Sound-Verwaltung (NNS) auf. */
        uint8_t *vc = ptr(0x027ffc3cu);
        uint32_t n = (vc[0] | vc[1] << 8 | vc[2] << 16 | (uint32_t)vc[3] << 24) + 1;
        vc[0] = (uint8_t)n; vc[1] = (uint8_t)(n >> 8); vc[2] = (uint8_t)(n >> 16); vc[3] = (uint8_t)(n >> 24);
        HLE(ORIGINAL, "ARM7: VBlank-Zaehler im Systembereich (0x027FFC3C)");
    }
    if (dump_every && frames % dump_every == 0 && frames >= dump_from) {
        char tag[32];
        snprintf(tag, sizeof tag, "%05llu", (unsigned long long)frames);
        platform_inhibit_irq++;
        dump_frame(tag);
        platform_inhibit_irq--;
    }
    if (frame_limit && frames >= frame_limit) stop("Frame-Limit erreicht");
    io[4] |= 1;
    /* VBlank (Bit 0); der VCount-Interrupt kommt in seiner Bildzeile (line_event) */
    HLE(SIMULIERT, "Frame-Takt: VBlank alle 2^22 Speicherzugriffe");
    line_reset_vblank();
    raise_irq(c, 1);
}

/* ================================================================ BIOS */

static uint64_t swi_count[0x40];

static void bios_lz77(uint32_t src, uint32_t dst) {
    uint32_t hdr = rd32(src); src += 4;
    uint32_t len = hdr >> 8, done = 0;
    while (done < len) {
        uint8_t flags = rd8(src++);
        for (int b = 0; b < 8 && done < len; b++, flags <<= 1) {
            if (flags & 0x80) {
                uint8_t b1 = rd8(src++), b2 = rd8(src++);
                uint32_t n = (b1 >> 4) + 3, disp = ((b1 & 0xf) << 8 | b2) + 1;
                for (uint32_t i = 0; i < n && done < len; i++, done++) wr8(dst + done, rd8(dst + done - disp));
            } else {
                wr8(dst + done++, rd8(src++));
            }
        }
    }
}

static void bios_rl(uint32_t src, uint32_t dst) {
    uint32_t len = rd32(src) >> 8, done = 0; src += 4;
    while (done < len) {
        uint8_t f = rd8(src++);
        if (f & 0x80) { uint32_t n = (f & 0x7f) + 3; uint8_t v = rd8(src++); while (n-- && done < len) wr8(dst + done++, v); }
        else { uint32_t n = (f & 0x7f) + 1; while (n-- && done < len) wr8(dst + done++, rd8(src++)); }
    }
}

void rc_swi(CPU *c, uint32_t n) {
    if (n > 0xff) n >>= 16;                         /* ARM-Modus: Nummer im oberen Byte */
    swi_count[n & 0x3f]++;
    static const char *const swi_name[0x20] = {
        [0x03] = "BIOS WaitByLoop", [0x04] = "BIOS IntrWait", [0x05] = "BIOS VBlankIntrWait",
        [0x06] = "BIOS Halt", [0x09] = "BIOS Div", [0x0b] = "BIOS CpuSet", [0x0c] = "BIOS CpuFastSet",
        [0x0d] = "BIOS Sqrt", [0x0f] = "BIOS IsDebugger", [0x11] = "BIOS LZ77UnComp (normal)",
        [0x14] = "BIOS RLUnComp (normal)",
    };
    if (n < 0x20 && swi_name[n]) HLE(n == 0x03 || n == 0x06 ? SIMULIERT : ORIGINAL, swi_name[n]);
    switch (n) {
    case 0x03: break;                               /* WaitByLoop */
    case 0x04: case 0x05: {                         /* IntrWait / VBlankIntrWait */
        uint32_t discard = n == 5 ? 1 : c->r[0];
        uint32_t mask = n == 5 ? 1 : c->r[1];
        if (discard) wr32(IRQ_CHECK_FLAGS, rd32(IRQ_CHECK_FLAGS) & ~mask);
        for (int i = 0; i < 1000; i++) {
            uint32_t f = rd32(IRQ_CHECK_FLAGS);
            if (f & mask) { wr32(IRQ_CHECK_FLAGS, f & ~mask); return; }
            if (mask & 1) vblank(c);
            else stop("IntrWait auf einen Interrupt ausser VBlank");
        }
        stop("IntrWait: Interrupt-Handler setzt die Flags nicht");
    }
    case 0x06: vblank(c); break;                    /* Halt */
    case 0x09: {                                    /* Div */
        int32_t a = (int32_t)c->r[0], b = (int32_t)c->r[1];
        if (b == 0) break;
        c->r[0] = (uint32_t)(a / b); c->r[1] = (uint32_t)(a % b);
        c->r[3] = (uint32_t)abs(a / b);
        break; }
    case 0x0b: case 0x0c: {                         /* CpuSet / CpuFastSet */
        uint32_t src = c->r[0], dst = c->r[1], ctl = c->r[2];
        uint32_t cnt = ctl & 0x1fffff;
        int fill = (ctl >> 24) & 1, w32 = n == 0x0c || ((ctl >> 26) & 1);
        int step = w32 ? 4 : 2;
        uint32_t v = w32 ? rd32(src) : rd16(src);
        for (uint32_t i = 0; i < cnt; i++) {
            if (!fill) v = w32 ? rd32(src + i * step) : rd16(src + i * step);
            if (w32) wr32(dst + i * step, v); else wr16(dst + i * step, v);
        }
        break; }
    case 0x0d: {                                    /* Sqrt */
        uint32_t v = c->r[0], r = 0;
        for (uint32_t bit = 1u << 30; bit; bit >>= 2) {
            if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        }
        c->r[0] = r;
        break; }
    case 0x0f: c->r[0] = 0; break;                  /* IsDebugger */
    case 0x11: bios_lz77(c->r[0], c->r[1]); break;  /* LZ77UnCompReadNormalWrite8bit */
    case 0x14: bios_rl(c->r[0], c->r[1]); break;    /* RLUnCompReadNormalWrite8bit */
    default:
        HLE(FEHLT, "BIOS-Aufruf ohne Implementierung (Callback-Dekompression, CRC16, ...)");
        break;
    }
}

uint32_t rc_mrs(CPU *c, int spsr) {
    (void)spsr;
    HLE(SIMULIERT, "CPSR lesen: nur gespeicherter Wert, Flags getrennt");
    return c->cpsr_ctrl;
}
void rc_msr(CPU *c, const char *field, uint32_t v) {
    (void)field;
    HLE(SIMULIERT, "CPSR schreiben: kein echter Moduswechsel (gemeinsamer Stack)");
    c->cpsr_ctrl = v;
}
uint32_t rc_mrc(CPU *c, int a, int b, int d, int e) {
    (void)c; (void)a; (void)b; (void)d; (void)e;
    HLE(SIMULIERT, "CP15 lesen (liefert 0)");
    return 0;
}
static uint64_t halts_locked;

void rc_mcr(CPU *c, int a, int b, int d, int e, uint32_t v) {
    (void)v;
    if (a == 0 && b == 7 && d == 0 && e == 4) {
        /* CP15 c7,c0,4 = "Warte auf Interrupt" (OS_Halt). Zeit vergeht bis zum
         * nächsten Interrupt; danach am sicheren Punkt neu planen. */
        HLE(ORIGINAL, "OS_Halt: warten bis zum naechsten Interrupt");
        if (c->cpsr_ctrl & 0x80) {
            /* Mit gesperrten Interrupts kommt nie wieder einer an (OS_Terminate) */
            if (++halts_locked > 3) stop("OS_Terminate: Prozessor mit gesperrten Interrupts angehalten");
        } else {
            halts_locked = 0;
        }
        /* Läuft eine Karten-Übertragung, ist sie lange vor dem nächsten VBlank fertig
         * (~0,1 ms je Block) und ihr Interrupt weckt den Prozessor. Ohne das zählte der
         * Countdown im Halt nicht weiter und jeder Block kostete einen Frame. */
        if (card_countdown || card_fire_pending) { card_countdown = 0; card_fire(); }
        if (arm7_card_reply_held()) arm7_card_reply_release_reason("halt");   /* BISR 0.3.1: likewise the ARM7 card reply */
        /* Steht schon ein Interrupt an (z. B. ARM7-Antwort), weckt der den
         * Prozessor sofort; sonst vergeht ein Frame. */
        if (!deliver_pending(c)) { if (halt_to_vcount()) deliver_pending(c); else vblank(c); }
        resched_if_pending(c);
        return;
    }
    HLE(SIMULIERT, "CP15 schreiben (Cache/MPU/TCM ohne Wirkung)");
}

/* ================================================================ Laden */

static long load_file(const char *dir, const char *name, uint8_t *dst, long max) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = bisr_fopen(path, "rb");   /* BISR: UTF-8 path on Windows */
    if (!f) { fprintf(stderr, "Kann %s nicht oeffnen\n", path); exit(2); }
    long n = (long)fread(dst, 1, (size_t)max, f);
    fclose(f);
    return n;
}

static void load_overlays(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/arm9_overlays/overlays.yaml", dir);
    FILE *f = bisr_fopen(path, "r");
    if (!f) return;
    char line[256];
    int id = -1;
    while (fgets(line, sizeof line, f)) {
        unsigned v;
        if (sscanf(line, " - id: %u", &v) == 1) id = (int)v;
        else if (id >= 0 && id < 256 && sscanf(line, " base_address: %u", &v) == 1) {
            ovl[id].base = v;
            char name[64];
            snprintf(name, sizeof name, "arm9_overlays/ov%03d.bin", id);
            ovl[id].data = malloc(0x100000);
            ovl[id].size = (uint32_t)load_file(dir, name, ovl[id].data, 0x100000);
        }
    }
    fclose(f);
}

/* ================================================================ Bericht */

static int cmp_calls(const void *a, const void *b) {
    const FnInfo *x = *(FnInfo *const *)a, *y = *(FnInfo *const *)b;
    return x->calls < y->calls ? 1 : x->calls > y->calls ? -1 : 0;
}

static void report(void) {
    printf("\n==== Ergebnis ====\n");
    printf("Abbruch:            %s\n", stop_reason);
    printf("Frames (VBlank):    %llu\n", (unsigned long long)frames);
    printf("Funktionsaufrufe:   %llu\n", (unsigned long long)fn_entries);
    printf("Speicherzugriffe:   %llu (in Warteschleifen uebersprungen: %llu)\n", (unsigned long long)mem_accesses,
           (unsigned long long)spin_skipped);
    printf("DMA-Kopien:         %llu\n", (unsigned long long)dma_count);
    printf("Fall-throughs:      %llu\n", (unsigned long long)fallthroughs);
    printf("Ungemappt:          %u\n", unmapped_count);
    printf("Indirekt ohne Ziel: %llu\n", (unsigned long long)indirect_fail);
    for (unsigned k = 0; k < nmiss; k++)   /* BISR 0.3.0 */
        printf("    0x%08x  %llu mal\n", miss[k].addr, (unsigned long long)miss[k].n);

    printf("\nLetzte Funktionen (neueste zuletzt):\n");
    for (unsigned i = 0; i < 24; i++) {
        uint32_t a = ring[(ring_pos - 24 + i) & 63];
        if (a) printf("  0x%08x  %s\n", a, fn_name(a));
    }

    printf("Zuletzt ausserhalb von Interrupts: %s, gelesen:", fn_name(last_outside_irq));
    for (unsigned i = 0; i < 16; i++) printf(" %08x", rd_ring[(rd_pos + i) & 15]);
    printf("\n");

    if (psamp_total) {   /* Stichproben-Profil (Zugriffe pro Funktion) */
        printf("Zugriffs-Profil (%llu Stichproben, je 65536 Zugriffe):\n", (unsigned long long)psamp_total);
        for (int k = 0; k < 14; k++) {
            int best = -1;
            for (int i = 0; i < PSAMP; i++)
                if (psamp[i].n && (best < 0 || psamp[i].n > psamp[best].n)) best = i;
            if (best < 0) break;
            printf("  %5.1f %%  %s\n", 100.0 * (double)psamp[best].n / (double)psamp_total,
                   psamp[best].addr == 1 ? "(Interrupt-Handler)" : fn_name(psamp[best].addr));
            psamp[best].n = 0;
        }
    }
    if (psamp_total) {
        printf("Zuletzt gelesene Adresse bei der Stichprobe:\n");
        for (int k = 0; k < 8; k++) {
            int best = -1;
            for (int i = 0; i < PSAMP; i++) if (psamp_rd[i].n && (best < 0 || psamp_rd[i].n > psamp_rd[best].n)) best = i;
            if (best < 0) break;
            printf("  %5.1f %%  %08x\n", 100.0 * (double)psamp_rd[best].n / (double)psamp_total, psamp_rd[best].addr);
            psamp_rd[best].n = 0;
        }
    }
    FnInfo **sorted = malloc(nfns * sizeof *sorted);
    unsigned used = 0;
    for (unsigned i = 0; i < nfns; i++) if (fns[i].calls) sorted[used++] = &fns[i];
    qsort(sorted, used, sizeof *sorted, cmp_calls);
    printf("\nVerschiedene Funktionen ausgefuehrt: %u\nHaeufigste:\n", used);
    for (unsigned i = 0; i < used && i < 15; i++)
        printf("  %10llu  0x%08x  %s\n", (unsigned long long)sorted[i]->calls, sorted[i]->addr, sorted[i]->name);
    FnInfo *ctx_fn = ctx_addr ? find_fn(ctx_addr) : (used ? sorted[0] : NULL);
    if (ctx_fn && ctx_fn->calls) {
        printf("\nWas vor dem ersten Aufruf von %s lief:\n", ctx_fn->name);
        for (int i = 0; i < 12; i++)
            if (ctx_fn->first_ctx[i])
                printf("  0x%08x  %s\n", ctx_fn->first_ctx[i], fn_name(ctx_fn->first_ctx[i]));
    }
    free(sorted);

    printf("\nI/O-Register (haeufigste):\n");
    for (int k = 0; k < 20; k++) {
        int best = -1; uint64_t bn = 0;
        for (int i = 0; i < IO_STAT; i++) {
            uint64_t n = io_stat[i].rd + io_stat[i].wr;
            if (io_stat[i].addr && n > bn) { bn = n; best = i; }
        }
        if (best < 0) break;
        printf("  0x%08x  lesen %10llu  schreiben %10llu\n", io_stat[best].addr,
               (unsigned long long)io_stat[best].rd, (unsigned long long)io_stat[best].wr);
        io_stat[best].rd = io_stat[best].wr = 0;
        io_stat[best].addr |= 0;   /* bleibt belegt */
        io_stat[best].rd = io_stat[best].wr = 0;
    }

    printf("\nBIOS-Aufrufe:");
    for (int i = 0; i < 0x40; i++) if (swi_count[i]) printf(" 0x%02x:%llu", i, (unsigned long long)swi_count[i]);
    printf("\n\nHardware-Ersatz (HLE) nach Kategorie:\n");
    for (int cat = ORIGINAL; cat <= FEHLT; cat++)
        for (int i = 0; i < HLE_MAX && hle[i].what; i++)
            if ((int)hle[i].cat == cat)
                printf("  %s %10llu  %s\n", hle_cat_name[cat], (unsigned long long)hle[i].n, hle[i].what);
    printf("\nRecompiler-TODOs (nicht uebersetzte Befehle):\n");
    for (int i = 0; i < TODO_MAX && todos[i].what; i++)
        printf("  %8llu  %s\n", (unsigned long long)todos[i].n, todos[i].what);

    /* Spiel-Heap 0 (Tabelle 0x0205b7f0): Blockkette ab dem ersten Block.
     * Block: +0 vorheriger, +4 nächster, +8 Größe (Bits 0-24) | frei (Bit 25) | Kennung (Bits 26-31) */
    printf("\nSpiel-Heap 0 (erste Bloecke):\n");
    {
        uint32_t b = rd32(0x0205b7f0u);
        for (int i = 0; i < 24 && b; i++) {
            uint32_t w = rd32(b + 8);
            printf("  %08x  vor %08x  nach %08x  groesse %07x  %s  kennung %u\n", b, rd32(b), rd32(b + 4),
                   w & 0x1ffffff, (w >> 25) & 1 ? "frei " : "belegt", w >> 26);
            b = rd32(b + 4);
        }
    }

    /* Fehlersuche: BIS_DUMP="adresse:laenge" (hex) zeigt Speicher am Ende */
    for (const char *s = getenv("BIS_DUMP"); s && *s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL) {   /* auch "a:n,b:m" */
        char *colon;
        uint32_t a = (uint32_t)strtoul(s, &colon, 16);
        uint32_t n = *colon == ':' ? (uint32_t)strtoul(colon + 1, NULL, 16) : 0x40;
        printf("\nSpeicher ab %08x:\n", a);
        for (uint32_t i = 0; i < n; i += 16) {
            char asc[17] = {0};
            printf("  %08x ", a + i);
            for (uint32_t j = 0; j < 16; j++) {
                uint8_t b = rd8(a + i + j);
                printf(" %02x", b);
                asc[j] = b >= 0x20 && b < 0x7f ? (char)b : '.';
            }
            printf("  %s\n", asc);
        }
    }

    /* Anzeige: Wie nah sind wir an einem Bild? */
    printf("\nAnzeige-Register:\n");
    printf("  DISPCNT A %08x  B %08x   POWCNT1 %04x   VRAMCNT A-D %02x %02x %02x %02x  E-I %02x %02x %02x %02x %02x\n",
           io32(0x000), io32(0x1000), io16(0x304), io[0x240], io[0x241], io[0x242], io[0x243],
           io[0x244], io[0x245], io[0x246], io[0x248], io[0x249]);
    {
        unsigned nz_pal = 0, nz_oam = 0;
        for (unsigned i = 0; i < sizeof pal; i++) nz_pal += pal[i] != 0;
        for (unsigned i = 0; i < sizeof oam; i++) nz_oam += oam[i] != 0;
        printf("  Nicht-Null-Bytes: Paletten %u / %u, OAM %u\n", nz_pal, (unsigned)sizeof pal, nz_oam);
        {
            unsigned gp, gv; uint64_t gc;
            gpu3d_stats(&gp, &gv, &gc);
            if (getenv("BIS_3D")) gpu3d_debug();
            printf("  3D: letztes Bild %u Polygone, %u Vertices; %llu GX-Befehle gesamt; DISP3DCNT %04x CLEAR %08x/%04x\n",
                   gp, gv, (unsigned long long)gc, io16(0x60), io32(0x350), io16(0x354));
        }
        for (int e = 0; e < 2; e++) {
            uint32_t b = e ? 0x1000 : 0;
            printf("  Engine %c: BGCNT %04x %04x %04x %04x  BLDCNT %04x BLDALPHA %04x BLDY %04x"
                   "  WININ %04x WINOUT %04x  Hintergrundfarbe %04x\n", e ? 'B' : 'A',
                   io16(b + 8), io16(b + 10), io16(b + 12), io16(b + 14), io16(b + 0x50), io16(b + 0x52),
                   io16(b + 0x54), io16(b + 0x48), io16(b + 0x4a), pal[e ? 0x400 : 0] | pal[(e ? 0x400 : 0) + 1] << 8);
        }
    }

    printf("\nIn Warteschleifen unterbrochen (zuletzt betretene Funktion):\n");
    for (int i = 0; i < 16 && poll_where[i].addr; i++)
        printf("  %8llu  0x%08x  %s\n", (unsigned long long)poll_where[i].n, poll_where[i].addr, fn_name(poll_where[i].addr));

    printf("\nThreads:\n");
    printf("  Scheduler-Verstoesse: %u\n", sched_violations);
    printf("  Trace: %llu Ereignisse, Pruefsumme %016llx\n",
           (unsigned long long)sched_trace_count(), (unsigned long long)sched_trace_hash());
    printf("  Letzte Thread-Ereignisse (ohne TICK/IRQ):\n");
    sched_trace_dump_filtered(stdout, 25);
}

/* ================================================================ Start */

static void boot_entry(CPU *c, void *arg) {
    (void)arg;
    c->r[13] = 0x027e3c00u;               /* System-Stack im DTCM */
    c->cpsr_ctrl = 0x1f;                  /* System-Modus, Interrupts erlaubt */
    sched_active = 1;
    /* Reihenfolge wie am Ende von Entry */
    rc_func_02045cb8(c);
    rc_func_02019a18(c);
    rc_func_020471dc(c);
    rc_main(c);
    stop_reason = "main ist zurueckgekehrt";
}

/* Optionen für Launcher (z. B. RecompLauncher). Nur wirksam, wenn angegeben – ohne sie
 * verhält sich das Programm wie vorher. Sie werden vor der Auswertung der festen
 * Positionsargumente aus argv entfernt.
 *   --scale N             Fenstergröße (wie BIS_SCALE)
 *   --fullscreen          im Vollbild starten (wie BIS_FULLSCREEN=1)
 *   --filter sharp|smooth Pixelfilter (wie BIS_FILTER)
 *   --card-delay N        Karten-Timing (wie BIS_CARD_DELAY, 0 = altes Sofort-Verhalten)
 *   --save DATEI          Spielstand in dieser Datei laden/speichern (Ordner wird angelegt)
 *   --no-save             BISR: ohne Spielstand-Datei (Fenster-Version speichert sonst
 *                         standardmaessig nach <extract>/../../saves/bis.sav) */
static int no_save;
static const char *rom_override;   /* BISR: --rom, the player's ROM where it is (no copy needed) */
static int language_opt = -1;      /* BISR: --language, firmware language code (1 = English ...) */
static void set_option_env(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}
static void make_parent_dir(const char *path) {
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/' && *p != '\\') continue;
        char keep = *p;
        *p = 0;
        bisr_mkdir(buf);   /* BISR: UTF-8 path on Windows */
        *p = keep;
    }
}
static int take_options(int argc, char **argv) {
    int out = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--scale") && i + 1 < argc) { set_option_env("BIS_SCALE", argv[++i]); continue; }
        if (!strcmp(a, "--fullscreen")) { set_option_env("BIS_FULLSCREEN", "1"); continue; }
        if (!strcmp(a, "--filter") && i + 1 < argc) { set_option_env("BIS_FILTER", argv[++i]); continue; }
        if (!strcmp(a, "--card-delay") && i + 1 < argc) { set_option_env("BIS_CARD_DELAY", argv[++i]); continue; }
        /* BISR: launcher settings */
        if (!strcmp(a, "--volume") && i + 1 < argc) { set_option_env("BIS_VOLUME", argv[++i]); continue; }
        if (!strcmp(a, "--ff-speed") && i + 1 < argc) { set_option_env("BIS_FF_SPEED", argv[++i]); continue; }
        if (!strcmp(a, "--ff-mode") && i + 1 < argc) { set_option_env("BIS_FF_MODE", argv[++i]); continue; }
        if (!strcmp(a, "--pad-layout") && i + 1 < argc) { set_option_env("BIS_PAD_LAYOUT", argv[++i]); continue; }
        if (!strcmp(a, "--text-speed") && i + 1 < argc) { set_option_env("BIS_TEXT_SPEED", argv[++i]); continue; }
        if (!strcmp(a, "--layout") && i + 1 < argc) { set_option_env("BIS_LAYOUT", argv[++i]); continue; }
        if (!strcmp(a, "--audio-buffer") && i + 1 < argc) { set_option_env("BIS_AUDIO_BUFFER", argv[++i]); continue; }
        if (!strcmp(a, "--vsync")) { set_option_env("BIS_VSYNC", "1"); continue; }
        if (!strcmp(a, "--hide-fps")) { set_option_env("BIS_SHOW_FPS", "0"); continue; }
        if (!strcmp(a, "--swap-screens")) { set_option_env("BIS_SWAP", "1"); continue; }
        if (!strcmp(a, "--integer-scale")) { set_option_env("BIS_INTEGER", "1"); continue; }
        /* BISR 0.2.4: immersive 16:9 and controller stylus (read in frontend_sdl.c) */
        {
            static const char *const map[][2] = {
                {"--overlay", "BIS_OVERLAY"}, {"--overlay-pos", "BIS_OVERLAY_POS"},
                {"--overlay-size", "BIS_OVERLAY_SIZE"}, {"--overlay-opacity", "BIS_OVERLAY_OPACITY"},
                {"--backdrop", "BIS_BACKDROP"}, {"--stylus-speed", "BIS_STYLUS_SPEED"},
                {"--stylus-precise", "BIS_STYLUS_PRECISE"}, {"--touch-assist", "BIS_TOUCH_ASSIST"},
                {"--cursor", "BIS_CURSOR"}, {"--hints", "BIS_HINTS"},
                {"--audio-interp", "BIS_AUDIO_INTERP"},   /* BISR 0.2.5, read in sound.c */
            };
            int hit = 0;
            for (unsigned k = 0; k < sizeof map / sizeof map[0]; k++)
                if (!strcmp(a, map[k][0]) && i + 1 < argc) { set_option_env(map[k][1], argv[++i]); hit = 1; break; }
            if (hit) continue;
        }
        /* BISR 0.3.2: diagnostics (diag.c) */
        if (!strcmp(a, "--log-level") && i + 1 < argc) { set_option_env("BIS_LOG_LEVEL", argv[++i]); continue; }
        if (!strcmp(a, "--log-dir") && i + 1 < argc) { set_option_env("BIS_LOG_DIR", argv[++i]); continue; }
        if (!strcmp(a, "--log-max-mb") && i + 1 < argc) { set_option_env("BIS_LOG_MAX_MB", argv[++i]); continue; }
        if (!strcmp(a, "--no-save")) { no_save = 1; continue; }
        if (!strcmp(a, "--rom") && i + 1 < argc) { rom_override = argv[++i]; continue; }
        if (!strcmp(a, "--language") && i + 1 < argc) { language_opt = arm7_spi_language_code(argv[++i]); continue; }
        if (!strcmp(a, "--save") && i + 1 < argc) { make_parent_dir(argv[i + 1]); arm7_set_save_path(argv[++i]); continue; }
        argv[out++] = argv[i];
    }
    return out;
}

/* BISR 0.3.0: crash report (bisr_install_crash_handler): where the game was, and its save */
static void crash_report(const char *what) {
    fprintf(stderr, "BISR CRASH: last functions (newest last):");
    for (int i = 16; i >= 1; i--) fprintf(stderr, "%s%s", i % 4 == 0 ? "\n   " : " ", fn_name(ring[(ring_pos - i) & 63]));
    fprintf(stderr, "\nBISR CRASH: frame %llu; writing the save if the game changed it\n", (unsigned long long)frames);
    fflush(stderr);
    arm7_flush_save();   /* atomic and read back: a crash never leaves a half-written file */
    save_trace_summary();   /* BISR 0.2.10 */
    fflush(stderr);
    arm7_diag_final();
    diag_crash(what);   /* BISR 0.3.2: crash_report.log/.json with the last 2000 events */
}

/* BISR 0.3.2: the options of this run for the log headers (paths are not kept) */
static char diag_settings[600];
static void diag_note_settings(int argc, char **argv) {
    size_t o = 0;
    for (int i = 2; i < argc && o + 64 < sizeof diag_settings; i++) {
        const char *a = argv[i];
        if (strncmp(a, "--", 2) != 0) continue;
        int path = !strcmp(a, "--rom") || !strcmp(a, "--save") || !strcmp(a, "--log-dir");
        int value = i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0;
        o += (size_t)snprintf(diag_settings + o, sizeof diag_settings - o, "%s%s%s%.40s", o ? " " : "", a,
                              value ? " " : "", value ? (path ? "<path>" : argv[i + 1]) : "");
        if (value) i++;
    }
    const char *env[] = { "BIS_CARD_REPLY_DELAY", "BIS_PRESENT", "BIS_NOSPIN" };
    for (unsigned k = 0; k < sizeof env / sizeof env[0]; k++)
        if (getenv(env[k]) && o + 64 < sizeof diag_settings)
            o += (size_t)snprintf(diag_settings + o, sizeof diag_settings - o, " %s=%.20s", env[k], getenv(env[k]));
}

static void diag_start(const char *dir, const char *rom_path) {
    DiagLevel level = DIAG_NORMAL;
    const char *lv = getenv("BIS_LOG_LEVEL");
    if (lv && *lv && !diag_parse_level(lv, &level))
        fprintf(stderr, "  [diag] unknown log level \"%s\" (normal, detailed or trace): using normal\n", lv);
    static char log_dir[1100];
    const char *d = getenv("BIS_LOG_DIR");
    if (!d || !*d) d = getenv("BISR_CRASH_DIR");   /* BISR.exe: next to game.log */
#ifdef PLATFORM_SDL
    if (!d || !*d) { snprintf(log_dir, sizeof log_dir, "%s/../../logs", dir); d = log_dir; }
#endif
    if (d != log_dir && d) snprintf(log_dir, sizeof log_dir, "%s", d);
    char game[96] = "?", region[16] = "?";
    const uint8_t *h = card_rom();
    if (h) {   /* game code and title from the ROM header (not game data) */
        char code[5] = { 0 }, title[13] = { 0 };
        for (int i = 0; i < 4; i++) code[i] = (h[0x0c + i] >= 0x20 && h[0x0c + i] < 0x7f) ? (char)h[0x0c + i] : '?';
        for (int i = 0; i < 12; i++) title[i] = (h[i] >= 0x20 && h[i] < 0x7f) ? (char)h[i] : 0;
        snprintf(game, sizeof game, "%s (%s)", title, code);
        snprintf(region, sizeof region, "%s", code[3] == 'E' ? "USA" : code[3] == 'P' ? "EUR" : code[3] == 'J' ? "JPN" : code[3] == 'K' ? "KOR" : "?");
    }
    (void)rom_path;
    DiagConfig cfg = { 0 };
    cfg.log_dir = d && *d ? log_dir : NULL;
    cfg.level = level;
    cfg.version = BISR_RUNTIME_VERSION;
    cfg.build_format = BISR_RUNTIME_BUILD_FORMAT;
    cfg.game = game;
    cfg.region = region;
    cfg.settings = diag_settings;
    cfg.game_log_is_stderr = getenv("BISR_GAME_LOG_STDERR") != NULL;   /* BISR.exe writes stderr to logs/game.log */
    cfg.echo_stderr = 1;
    cfg.max_file_bytes = getenv("BIS_LOG_MAX_MB") ? strtoull(getenv("BIS_LOG_MAX_MB"), NULL, 0) << 20 : 0;
    if (getenv("BIS_SLOW_MS")) diag_set_slow_threshold_ms(atof(getenv("BIS_SLOW_MS")));
    diag_set_thread_provider(diag_thread_id);
    diag_set_cpu_provider(diag_cpu_state);
    diag_set_state_provider(diag_game_state);
    diag_set_snapshot_extra(trail_snapshot);   /* BISR 0.3.3: code trail in diagnostic_snapshot.log */
    diag_init(&cfg);
    diag_start_watchdog(getenv("BIS_HANG_SECONDS") ? (unsigned)atoi(getenv("BIS_HANG_SECONDS")) : 15u);
    fprintf(stderr, "  [diag] log level %s, logs in %s\n", diag_level_name(level), cfg.log_dir ? "the log folder" : "memory only");
}

int main(int argc, char **argv) {
    uint64_t t_main = diag_now_us();   /* BISR 0.3.2 */
    bisr_utf8_args(&argc, &argv);   /* BISR: Windows paths outside the ANSI code page */
    bisr_install_crash_handler(crash_report);   /* BISR 0.3.0 */
    restart_remember_args(argc, argv);   /* BISR: für den Soft-Reset */
    diag_note_settings(argc, argv);   /* BISR 0.3.2 */
    argc = take_options(argc, argv);
    dbg_div = getenv("BIS_DIV") != NULL;
    dbg_dmalog = getenv("BIS_DMALOG") != NULL; dbg_cardlog = getenv("BIS_CARDLOG") != NULL;
    spin_off = getenv("BIS_NOSPIN") != NULL;   /* Fehlersuche: Warteschleifen nicht abkuerzen */
#ifdef PLATFORM_SDL
    profile_calls = getenv("BIS_PROFILE") != NULL;
#else
    profile_calls = getenv("BIS_NOPROFILE") == NULL;
#endif
    if (argc < 2) {
        fprintf(stderr, "Aufruf: %s <extract/eur> [--rom <rom.nds>] [frames] [budget_mio]\n", argv[0]);
        return 2;
    }
    const char *dir = argv[1];
#ifdef PLATFORM_SDL
    /* BISR: Spielstand immer sichern, auch wenn der Start ohne --save erfolgt
     * (BISLauncher, run_pc.bat). Sonst ginge der Fortschritt beim Schliessen verloren. */
    if (!no_save && !arm7_get_save_path()) {
        static char default_save[1024];
        snprintf(default_save, sizeof default_save, "%s/../../saves/bis.sav", dir);
        make_parent_dir(default_save);
        arm7_set_save_path(default_save);
        printf("Spielstand: %s\n", default_save);
    }
#endif
    if (no_save) arm7_set_save_path(NULL);
    frame_limit = argc > 2 ? strtoull(argv[2], NULL, 0) : 600;
    mem_budget = (argc > 3 ? strtoull(argv[3], NULL, 0) : 2000) * 1000000ull;
    ctx_addr = argc > 4 ? (uint32_t)strtoul(argv[4], NULL, 16) : 0;
    if (argc > 4) {   /* "a,b,c": mehrere Funktionen verfolgen */
        const char *s = strchr(argv[4], ',');
        for (int k = 0; s && k < 8; k++, s = strchr(s + 1, ',')) ctx_more[k] = (uint32_t)strtoul(s + 1, NULL, 16);
    }
    if (argc > 5) {   /* Watchpoint "adresse:laenge" (hex) */
        char *colon;
        watch_lo = (uint32_t)strtoul(argv[5], &colon, 16);
        watch_hi = watch_lo + (*colon == ':' ? (uint32_t)strtoul(colon + 1, NULL, 16) : 4);
    }
    text_speed_set(text_speed_parse(getenv("BIS_TEXT_SPEED")));   /* BISR */
    if (getenv("BIS_CARD_DELAY")) card_delay = (uint32_t)strtoul(getenv("BIS_CARD_DELAY"), NULL, 0);
    /* BISR 0.3.1: ARM7 save/card request time (memory accesses); BIS_CARD_REPLY_DELAY=0 = the old
     * instant reply, for comparison only (it leaves the game's save status stuck at BUSY) */
    arm7_set_card_reply_delay(getenv("BIS_CARD_REPLY_DELAY") ? (uint32_t)strtoul(getenv("BIS_CARD_REPLY_DELAY"), NULL, 0) : 4096u);
    if (getenv("BIS_DUMP_EVERY")) dump_every = strtoull(getenv("BIS_DUMP_EVERY"), NULL, 0);   /* Bild alle N Frames */
    if (getenv("BIS_DUMP_FROM")) dump_from = strtoull(getenv("BIS_DUMP_FROM"), NULL, 0);
#ifdef PLATFORM_SDL
    /* Fenster-Modus: ohne Frame-Limit und Budget, keine PNG-Ausgabe */
    if (argc <= 2) frame_limit = 0;
    if (argc <= 3) mem_budget = UINT64_MAX;
    dump_every = 0;
    uint64_t t_fe = diag_now_us();
    if (!frontend_init()) return 3;
    diag_perf.render_init_ms = (double)(diag_now_us() - t_fe) / 1000.0;   /* BISR 0.3.2: window, renderer, audio */
    {   /* BISR 0.2.9 */
        const char *pm = getenv("BIS_PRESENT");
        present_mode_vblank = pm && !strcmp(pm, "vblank");
        fprintf(stderr, "  [video] frames are shown %s\n", present_mode_vblank
                ? "at the start of VBlank (BIS_PRESENT=vblank, timing before 0.2.9)"
                : "at line 0 after the game's VBlank work, with the matching 3D image");
    }
#endif

    /* Funktionstabelle sortieren */
    nfns = rc_functable_count;
    fns = calloc(nfns, sizeof *fns);
    for (unsigned i = 0; i < nfns; i++) {
        fns[i].addr = rc_functable[i].addr; fns[i].ov = rc_functable[i].overlay;
        fns[i].fn = rc_functable[i].fn;     fns[i].name = rc_functable[i].name;
    }
    qsort(fns, nfns, sizeof *fns, cmp_fn);

    /* Abbilder laden (entspricht Autoload + BSS-Löschen aus Entry) */
    load_file(dir, "arm9/arm9.bin", &ram[0x4000], sizeof ram - 0x4000);
    load_file(dir, "arm9/itcm.bin", itcm, sizeof itcm);
    load_file(dir, "arm9/dtcm.bin", dtcm, sizeof dtcm);
    load_overlays(dir);
    gpu3d_init(io);

    /* Was die Firmware vor dem Spielstart macht: ROM-Header nach 0x027FFE00,
     * Chip-ID der Karte, Boot-Typ "normales Modul" */
    /* BISR: the game reads its data files from the cartridge while it runs, so the ROM is
     * needed at run time. --rom (or BIS_ROM) names it; otherwise upstream's orig/baserom.nds.
     * Exit code 4 (not 2, which means "wrong arguments") so a launcher can say what is wrong. */
    char rom_path[1024];
    if (!rom_override) rom_override = getenv("BIS_ROM");
    if (rom_override) snprintf(rom_path, sizeof rom_path, "%s", rom_override);
    else snprintf(rom_path, sizeof rom_path, "%s/../../orig/baserom.nds", dir);
    uint64_t t_rom = diag_now_us();
    if (!card_load_rom(rom_path)) {
        fprintf(stderr, "BISR: cannot read the ROM %s (pass it with --rom <file.nds>)\n", rom_path);
        return 4;
    }
    diag_perf.rom_load_ms = (double)(diag_now_us() - t_rom) / 1000.0;
    diag_start(dir, rom_path);   /* BISR 0.3.2 */
    diag_timed_op("rom_load", diag_perf.rom_load_ms);
    if (diag_perf.render_init_ms > 0) diag_timed_op("render_audio_init", diag_perf.render_init_ms);
    for (uint32_t i = 0; i < 0x170; i++) wr8(0x027ffe00u + i, card_rom()[i]);
    wr32(0x027ff800u, card_chip_id());
    wr32(0x027ffc00u, card_chip_id());
    wr16(0x027ffc40u, 1);
    HLE(ORIGINAL, "Firmware: ROM-Header, Chip-ID und Boot-Typ im Systembereich");
    /* WLAN-MAC-Adresse der Konsole (0x027FFCF4). Jedes DS hat eine eigene; der
     * Kopierschutz (DSProtect, ov138) wertet 00:00:00:00:00:00 und eine bekannte
     * Emulator-Adresse als Kopie und schaltet dann die Tasten in der Dateiauswahl ab. */
    {
        static const uint8_t mac[6] = { 0x00, 0x09, 0xbf, 0x5a, 0x3c, 0x71 };   /* Nintendo-OUI, frei gewählt */
        for (int i = 0; i < 6; i++) wr8(0x027ffcf4u + (uint32_t)i, mac[i]);
        HLE(SIMULIERT, "Firmware: WLAN-MAC-Adresse (feste, frei gewaehlte Adresse)");
    }

    /* Was Entry an Hardware-Einstellungen macht */
    wr32(IRQ_HANDLER_PTR, 0x01ff8d70u);   /* OS-Interrupt-Handler im ITCM */
    wr32(0x027fff9cu, 0);
    /* ARM7-Ersatz: alle PXI-Kanäle des ARM7 gelten als bereit
     * (PXI_IsCallbackReady prüft 0x027ffc00 + 0x388 + proc*4) */
    wr32(0x027ffc00u + 0x388 + 4, 0xffffffffu);
    HLE(SIMULIERT, "ARM7: alle PXI-Kanaele als bereit gemeldet (ohne echte Gegenstelle)");
    set_io16(0x130, 0x03ff);
    wr16(HW_BUTTON_XY_BUF, input_map_xy_buffer(keys_xy));   /* BISR: X/Y not pressed (active-low), no other bits */
    arm7_spi_reset();
    arm7_spi_init_firmware();   /* BISR: Touch-Kalibrierung in den Benutzereinstellungen */
    if (language_opt >= 0) arm7_spi_set_language(language_opt);   /* BISR: --language */
    script_load();

    printf("Funktionen: %u, Frame-Limit %llu, Budget %llu Mio. Speicherzugriffe\n",
           nfns, (unsigned long long)frame_limit, (unsigned long long)(mem_budget / 1000000));
    /* Der Start-Thread läuft als erster Fiber; er bindet sich beim ersten
     * OS_SaveContext an seine SDK-Thread-Struktur. */
    snprintf(frames_dir, sizeof frames_dir, "%s/../../build/frames", dir);
    hostprof_start();   /* Fehlersuche: BIS_HOSTPROF=datei (Rechenzeit auf dem PC) */
    diag_perf.init_ms = (double)(diag_now_us() - t_main) / 1000.0;   /* BISR 0.3.2 */
    diag_timed_op("runtime_start", diag_perf.init_ms);
    sched_run(&cpu, BOOT_THREAD_KEY, boot_entry, NULL);
    hostprof_stop();
#ifdef PLATFORM_SDL
    fprintf(stderr, "  [video] %llu frames shown, %llu of them when line 0 was reached\n",
            (unsigned long long)present_count, (unsigned long long)present_at_line0);
#endif
    /* BISR 0.3.1: interrupts that waited in IF for the game to enable them in IE */
    fprintf(stderr, "  [irq] %llu interrupt(s) delivered after the game re-enabled them in IE\n",
            (unsigned long long)irq_deferred_delivered);
    if (bisr_guard_skipped())   /* BISR 0.3.1: game_guards.c */
        fprintf(stderr, "  [battle] %u impossible texture transfer(s) skipped (see the [battle] lines above)\n",
                bisr_guard_skipped());
    /* Spielstand sichern (nur mit --save). BISR 0.2.9: with retries; if it still fails, the
     * exit code is 5 so BISR.exe can say so (the game's own "saved" message is not enough). */
    int save_ok = arm7_flush_save_final();
    save_trace_summary();   /* BISR 0.2.10: game save calls, card commands, file, verdict */
    trail_print(stderr, 250);   /* BISR 0.3.3: the newest code the game ran for the first time */
    {   /* BISR 0.3.2: final state for the diagnostic summary */
        arm7_diag_final();
        for (int ch = 0; ch < 4; ch++) {   /* enabled one-shot transfers that never ran */
            uint32_t cnt = io32(0xb0 + (uint32_t)ch * 12 + 8);
            uint32_t t = (cnt >> 27) & 7;
            if ((cnt & 0x80000000u) && !((t == 1 || t == 2 || t == 3) && (cnt >> 25 & 1))) {
                diag_hw.dma_never_completed++;
                diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_DMA, DIAG_SEV_WARN, "DMA_NEVER_COMPLETED",
                           "channel=%d cnt=0x%08x trigger=%u src=0x%08x dst=0x%08x", ch, cnt, t,
                           io32(0xb0 + (uint32_t)ch * 12), io32(0xb4 + (uint32_t)ch * 12));
            }
        }
        if (bisr_guard_skipped())
            diag_warning("Battle texture guard fired: invalid texture transfers were skipped (see battle.log/graphics.log)");
        if (!save_ok) diag_warning("The newest save could not be written to the save file");
        char why[160];
        snprintf(why, sizeof why, "%s (%s)", reset_requested ? "soft reset" : "normal exit", stop_reason);
        diag_shutdown(why);
    }
    if (!save_ok) {
        const char *msg = "";
        arm7_save_status(&msg, NULL);
        fprintf(stderr, "BISR: YOUR LAST SAVE COULD NOT BE WRITTEN: %s\n", msg);
    }
#ifdef PLATFORM_SDL
    /* BISR: Soft-Reset im Spiel = Programm mit denselben Argumenten neu starten */
    if (reset_requested && save_ok && !getenv("BIS_NO_RESTART")) {   /* BISR 0.2.9: not after a failed save */
        printf("Soft-Reset: Neustart\n");
        frontend_shutdown();
        /* BISR.exe restarts the game itself (it waits for this process): exit code 75 */
        if (getenv("BISR_RESTART_EXIT")) return 75;
        restart_self();   /* kehrt nur bei einem Fehler zurück */
        return 1;
    }
#endif
#ifndef PLATFORM_SDL
    dump_frame("ende");
#endif
    report();
#ifdef PLATFORM_SDL
    /* Nur beim echten Spielen (kein Frame-Limit) und nur bei einem Fehler offen lassen;
     * Testläufe mit Frame-Limit sollen sich selbst beenden. */
    if (!frame_limit && strcmp(stop_reason, "Fenster geschlossen") != 0) frontend_wait_close(stop_reason);
    else frontend_shutdown();   /* BISR 0.2.7: close the sound device, controllers and window properly */
    printf("BISR: normal exit\n");
#endif
    return save_ok ? 0 : 5;
}
