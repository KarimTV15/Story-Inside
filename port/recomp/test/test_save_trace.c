/* BISR 0.2.10: the save trace (save_trace.c) together with the real ARM7 card code.
 *
 * The game's save functions are replaced here by small synthetic stand-ins that behave like
 * the CC0 decompilation describes them (writeSavePrimary -> backupWrite -> the NitroSDK card
 * task sends PROGRAM_BACKUP + VERIFY_BACKUP on PXI channel 11 -> writeDone). They run through
 * the trace wrappers, the real arm7_hle.c and the real file code, and the test checks the
 * summary's verdict and the save file:
 *   1. no save call            -> "did not try to save"
 *   2. backupWrite refused     -> "refused", nothing reaches the card
 *   3. a started write that never reaches the card -> "no write command reached the ARM7"
 *   4. a complete save          -> card writes, file written, CRC matches, verdict "saved"
 * No game code or data is used. Usage: test_save_trace <dir-for-temporary-files> */
#include "bisr_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp.h"
#include "funcs.h"
#include "platform.h"
#include "arm7_hle.h"
#include "save_trace.h"

static uint8_t mem[0x400000];
static uint8_t *at(uint32_t a) { return &mem[a & 0x3fffff]; }
uint8_t rd8(uint32_t a) { return *at(a); }
uint16_t rd16(uint32_t a) { return (uint16_t)(rd8(a) | rd8(a + 1) << 8); }
uint32_t rd32(uint32_t a) { return rd16(a) | (uint32_t)rd16(a + 2) << 16; }
void wr8(uint32_t a, uint32_t v) { *at(a) = (uint8_t)v; }
void wr16(uint32_t a, uint32_t v) { wr8(a, v); wr8(a + 1, v >> 8); }
void wr32(uint32_t a, uint32_t v) { wr16(a, v); wr16(a + 2, v >> 16); }
void hle_hit(HleCat cat, const char *what) { (void)cat; (void)what; }
int platform_inhibit_irq;
void sound_command_list(uint32_t list) { (void)list; }
void platform_request_reset(void) { abort(); }

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define TAG_CARD 11
#define CMD_BUF  0x02100000u
#define CACHE    0x02130000u
#define GAME_RAM 0x02140000u
#define COPY_SIZE 0x5f4u
#define COPY_STRIDE 0x7ecu
enum { INIT = 0, IDENTIFY = 2, READ_BACKUP = 6, PROGRAM_BACKUP = 8, VERIFY_BACKUP = 9 };

static void send(uint32_t data) { arm7_pxi_send(TAG_CARD | data << 6); }
static uint32_t request(uint32_t req, uint32_t src, uint32_t dst, uint32_t len) {
    wr32(CMD_BUF + 0x0c, src); wr32(CMD_BUF + 0x10, dst); wr32(CMD_BUF + 0x14, len);
    wr32(CMD_BUF + 0x00, 0xdead);
    send(req);
    CHECK(!arm7_recv_empty());
    while (!arm7_recv_empty()) arm7_recv_pop();
    return rd32(CMD_BUF);
}

/* ---- synthetic stand-ins for the game's code (behaviour as in the decompilation) */
static int lock_fails;        /* OS_GetLockID returns OS_LOCK_ID_ERROR */
static int card_task_stuck;   /* the card task never runs (a write is started but never sent) */

void rc_orig_func_02017a54(CPU *c) { (void)c; }   /* writeDone: result read from cmd->result */
void rc_orig_func_020179a4(CPU *c) { (void)c; }
void rc_orig_func_02017758(CPU *c) { (void)c; }
void rc_orig_func_0201793c(CPU *c) { c->r[0] = 1; }
void rc_orig_func_02017a88(CPU *c) { c->r[0] = !lock_fails; }
void rc_orig_func_02017b0c(CPU *c) { c->r[0] = 1; }
void rc_orig_func_02017b50(CPU *c) { c->r[0] = 0; }
void rc_orig_func_02017bec(CPU *c) { c->r[0] = 0; }
/* BISR 0.3.3: the way to the save screen */
void rc_orig_func_020057ac(CPU *c) { (void)c; }
void rc_orig_func_ov004_020cf8d0(CPU *c) { (void)c; }
void rc_orig_func_ov004_020cf998(CPU *c) { (void)c; }
void rc_orig_func_ov129_02070ff0(CPU *c) { (void)c; }
void rc_orig_func_ov129_0206e3f0(CPU *c) { (void)c; }

/* backupWrite(dst, src, len, addChecksum): lockBackup, then the card task sends the data in
 * 256-byte pieces (PROGRAM + VERIFY each), then calls writeDone */
void rc_orig_func_020179d8(CPU *c) {
    uint32_t dst = c->r[0], src = c->r[1], len = c->r[2];
    CPU l = *c;
    hle_save_lockBackup(&l);
    if (!l.r[0]) { c->r[0] = 0; return; }
    if (!card_task_stuck) {
        while (len) {
            uint32_t n = len < 256 ? len : 256;
            for (uint32_t i = 0; i < n; i++) wr8(CACHE + i, rd8(src + i));
            uint32_t r = request(PROGRAM_BACKUP, CACHE, dst, n);
            if (!r) r = request(VERIFY_BACKUP, CACHE, dst, n);
            if (r) break;
            src += n; dst += n; len -= n;
        }
        CPU d = *c;
        hle_save_writeDone(&d);
    }
    c->r[0] = 1;
}

/* writeSavePrimary(slot) / writeSaveBackup(slot) */
static void write_slot(CPU *c, uint32_t copy_off) {
    uint32_t slot = c->r[0];
    if (slot >= 2) { c->r[0] = 0; return; }
    uint32_t off = 0x10 + slot * 2 * COPY_STRIDE + copy_off;
    CPU w = *c;
    w.r[0] = off; w.r[1] = GAME_RAM + off; w.r[2] = COPY_SIZE; w.r[3] = 1;
    hle_save_backupWrite(&w);
    c->r[0] = 1;
}
void rc_orig_func_02017b60(CPU *c) { write_slot(c, 0); }
void rc_orig_func_02017ba4(CPU *c) { write_slot(c, COPY_STRIDE); }

const RcFuncEntry rc_functable[] = { { 0, 0, 0, 0 } };
const unsigned rc_functable_count = 0;

static int has(const char *text, const char *part) { return strstr(text, part) != NULL; }

int main(int argc, char **argv) {
    char path[1024];
    snprintf(path, sizeof path, "%s/bisr_save_trace_test.sav", argc > 1 ? argv[1] : ".");
    bisr_remove(path);
    arm7_set_save_path(path);
    send(INIT); send(CMD_BUF); arm7_recv_pop();
    wr32(CMD_BUF + 0x04, 0x0d01); wr32(CMD_BUF + 0x18, 0x2000); wr32(CMD_BUF + 0x1c, 0x20);
    wr32(CMD_BUF + 0x24, 0x20); wr32(CMD_BUF + 0x58, 0x637f);
    CHECK(request(IDENTIFY, 0, 0, 0) == 0);
    CHECK(request(READ_BACKUP, 0, CACHE, 1) == 0);

    puts("1. no save call");
    CHECK(has(save_trace_verdict(), "did not try to save"));
    CHECK(has(save_trace_verdict(), "save screen never opened"));

    puts("1a. BISR 0.3.4: the title opens the file screen (mode 9 from mode 4): not a field save");
    {
        uint32_t gm = CMD_BUF + 0x200;        /* a clGameMain: gameMode at +0x28 */
        wr16(gm + 0x28, 4);
        CPU m; memset(&m, 0, sizeof m);
        m.r[0] = gm; m.r[1] = 9; m.r[14] = 0x0207d22c;
        hle_flow_mode_change(&m);
        CPU sc; memset(&sc, 0, sizeof sc);
        hle_flow_save_screen9(&sc);
        CHECK(has(save_trace_verdict(), "save screen never opened from the field"));
    }

    puts("1b. BISR 0.3.3: the field asks for the save screen, the screen opens, but no save call");
    {
        uint32_t gm = CMD_BUF + 0x200;
        wr16(gm + 0x28, 0);
        CPU m; memset(&m, 0, sizeof m);
        m.r[0] = gm; m.r[1] = 10; m.r[14] = 0x020cf98c;
        hle_flow_mode_change(&m);
        CPU sc; memset(&sc, 0, sizeof sc);
        hle_flow_save_screen10(&sc);
        CHECK(has(save_trace_verdict(), "save screen opened, but the game did not call its save function"));
    }

    puts("2. backupWrite refused (no lock ID)");
    lock_fails = 1;
    CPU c; memset(&c, 0, sizeof c);
    c.r[0] = 0;
    hle_save_writePrimary(&c);
    lock_fails = 0;
    CHECK(save_trace_counts()->write_refused == 1);
    CHECK(has(save_trace_verdict(), "refused to save"));

    puts("3. write started, but the card task never sends it");
    card_task_stuck = 1;
    memset(&c, 0, sizeof c);
    hle_save_writePrimary(&c);
    card_task_stuck = 0;
    CHECK(has(save_trace_verdict(), "no write command reached the ARM7"));

    puts("4. complete save: slot 0 primary and backup");
    for (uint32_t i = 0; i < 2 * COPY_STRIDE; i++) wr8(GAME_RAM + 0x10 + i, (uint8_t)(i * 13u + 5u));
    memset(&c, 0, sizeof c);
    hle_save_writePrimary(&c);
    memset(&c, 0, sizeof c);
    hle_save_writeBackup(&c);
    const SaveTraceCounts *t = save_trace_counts();
    CHECK(t->slot_writes == 4 && t->write_calls == 4 && t->write_started == 3 && t->write_done_ok == 2);
    Arm7SaveStats s;
    arm7_save_stats(&s);
    CHECK(s.writes == 2 * 6 && s.verifies == 2 * 6 && s.verify_failed == 0);   /* 0x5f4 = 6 pieces */
    CHECK(s.dirty);
    CHECK(has(save_trace_verdict(), "NOT in the file"));
    CHECK(arm7_flush_save_final() == 1);
    arm7_save_stats(&s);
    CHECK(!s.dirty && s.file_writes == 1 && s.last_file_crc == s.crc);
    CHECK(has(save_trace_verdict(), "file holds its newest save data"));
    static uint8_t file[0x2000];
    CHECK(bisr_read_file(path, file, sizeof file, sizeof file) == 0x2000);
    int same = 1;
    for (uint32_t i = 0; i < 2 * COPY_STRIDE; i++) {
        uint32_t off = 0x10 + i;
        int in_copy = (i % COPY_STRIDE) < COPY_SIZE;
        uint8_t want = in_copy ? rd8(GAME_RAM + off) : 0xff;
        if (file[off] != want) same = 0;
    }
    CHECK(same);
    for (uint32_t i = 0x10 + 2 * COPY_STRIDE; i < 0x2000; i++) if (file[i] != 0xff) { same = 0; break; }
    CHECK(same);   /* untouched save memory stays empty */
    save_trace_summary();
    bisr_remove(path);

    /* ---- BISR 0.3.1: the card reply takes time. Model of the game's order (mlbis-decomp
     * main/backup.c backupWrite and NitroSDK card_request.c CARDi_Request): the card thread
     * sends the request and runs on until it sleeps; a reply that is already there is
     * delivered first and writeDone sets IDLE. Only then does backupWrite continue with
     * "status = BUSY". The completion that arrives later sets IDLE again. */
    for (int delay = 0; delay <= 1; delay++) {
        enum { ST_IDLE = 0, ST_BUSY = 1 };
        arm7_set_card_reply_delay(delay ? 4096u : 0u);
        int status = ST_IDLE;
        wr32(CMD_BUF + 0x0c, GAME_RAM); wr32(CMD_BUF + 0x10, 0x1f00); wr32(CMD_BUF + 0x14, 32);
        send(PROGRAM_BACKUP);                                                 /* card thread: CARDi_SendPxi */
        if (!arm7_recv_empty()) { arm7_recv_pop(); status = ST_IDLE; }       /* reply before the thread slept */
        status = ST_BUSY;                                                     /* backupWrite after CARDi_SetTask */
        if (delay) {
            CHECK(arm7_card_reply_held());
            CHECK(arm7_recv_empty());
            CHECK(arm7_card_countdown == 4096u);
            CHECK(rd32(CMD_BUF) == 0);           /* cmd->result is already written, as on hardware */
            arm7_card_reply_release();          /* the host: countdown over, all threads wait, or VBlank */
            CHECK(!arm7_card_reply_held());
        }
        if (!arm7_recv_empty()) { arm7_recv_pop(); status = ST_IDLE; }       /* writeDone */
        printf("  reply delay %s: backup status after the write: %s\n", delay ? "4096" : "0 (old)",
               status == ST_IDLE ? "IDLE" : "BUSY (stuck: the save menu waits for ever)");
        CHECK(status == (delay ? ST_IDLE : ST_BUSY));
    }
    arm7_set_card_reply_delay(0);

    if (failures) { printf("test_save_trace: %d FAILURES\n", failures); return 1; }
    puts("test_save_trace: all checks passed");
    return 0;
}
