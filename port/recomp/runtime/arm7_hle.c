/* ARM7-Ersatz: beantwortet PXI-Nachrichten des ARM9.
 *
 * Auf dem DS läuft auf dem ARM7 ein eigenes Programm, das Karte, Sound, Touch,
 * Mikrofon, Uhr und Power verwaltet. Der ARM9 schickt ihm über die IPC-FIFO
 * 32-Bit-Wörter im Format des NitroSDK:
 *     Bits 0-4  Kanal (PXI-Tag)
 *     Bit  5    Flag (beim Kartenprotokoll: "Befehl"/"Antwort")
 *     Bits 6-31 Daten
 * Antworten landen in der Empfangs-FIFO (0x04100000) und lösen beim ARM9
 * Interrupt-Bit 18 aus. Der PXI-Interrupt-Handler des Spiels verteilt sie dann
 * an die registrierten Callbacks.
 *
 * Wir führen keinen ARM7-Code aus, sondern antworten so, wie der ARM7 es täte.
 * Jede Antwort ist im HLE-Bericht als SIMULIERT oder FEHLT gekennzeichnet.
 */
#include "bisr_io.h"   /* BISR */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform.h"
#include "arm7_hle.h"
#include "sound.h"
#include "arm7_spi.h"
#include "diag.h"   /* BISR 0.3.2 */

#define TAG_FS 11

/* ---------------------------------------------------------------- Empfangs-FIFO */

#define RECV_MAX 64
static uint32_t recv_q[RECV_MAX];
static unsigned recv_head, recv_tail;

static void reply(uint32_t tag, uint32_t flag, uint32_t data) {
    if (recv_tail - recv_head >= RECV_MAX) {
        HLE(FEHLT, "ARM7: Empfangs-FIFO voll, Antwort verworfen");
        diag_hw.ipc_full_drops++;   /* BISR 0.3.2 */
        DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_IPC, DIAG_SEV_ERROR, "IPC_RECV_FIFO_FULL",
                     "tag=%u data=0x%07x depth=%u reply_dropped=yes", tag & 0x1f, data, recv_tail - recv_head);
        return;
    }
    recv_q[recv_tail++ % RECV_MAX] = (tag & 0x1f) | (flag & 1) << 5 | data << 6;
    unsigned depth = recv_tail - recv_head;
    if (depth > diag_hw.ipc_max_depth) diag_hw.ipc_max_depth = depth;
    if (DIAG_ON(DIAG_TRACE))
        diag_event(DIAG_TRACE, DIAG_CPU_ARM7, DIAG_SUB_IPC, DIAG_SEV_TRACE, "IPC_FIFO_WRITE",
                   "direction=arm7_to_arm9 tag=%u flag=%u data=0x%07x depth=%u", tag & 0x1f, flag & 1, data, depth);
}
void arm7_reply(uint32_t tag, uint32_t flag, uint32_t data) { reply(tag, flag, data); }   /* sound.c: Alarme */

int arm7_recv_empty(void) { return recv_head == recv_tail; }
unsigned arm7_recv_count(void) { return recv_tail - recv_head; }   /* BISR: Füllstand (arm7_spi.c) */

uint32_t arm7_recv_pop(void) {
    if (arm7_recv_empty()) {   /* BISR 0.3.2: the game read an empty FIFO */
        DIAG_LIMITED(20, DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_IPC, DIAG_SEV_WARN, "IPC_FIFO_READ_EMPTY",
                     "register=0x04100000 value=0 note=\"read while the receive FIFO was empty\"");
        return 0;
    }
    diag_hw.ipc_received++;
    uint32_t w = recv_q[recv_head++ % RECV_MAX];
    if (arm7_recv_empty() && DIAG_ON(DIAG_TRACE))
        diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_IPC, DIAG_SEV_TRACE, "IPC_FIFO_EMPTY", "last_tag=%u", w & 0x1f);
    return w;
}

/* ---------------------------------------------------------------- Kanal 11: Karte */

/* Befehlsnummern von CARDi_Request (NitroSDK, CARDRequest). BISR 0.2.9: Reihenfolge mit der
 * CC0-Dekompilierung von Bowser's Inside Story (mlbis-decomp, deren NitroSDK-Header) und dem
 * Spielcode abgeglichen: das Spiel (backup.c, backupInit(1)) meldet einen 64-kbit-EEPROM an
 * und nutzt nur IDENTIFY, READ_BACKUP, PROGRAM_BACKUP + VERIFY_BACKUP. */
enum {
    CARD_REQ_INIT = 0, CARD_REQ_ACK, CARD_REQ_IDENTIFY, CARD_REQ_READ_ID, CARD_REQ_READ_ROM,
    CARD_REQ_WRITE_ROM, CARD_REQ_READ_BACKUP, CARD_REQ_WRITE_BACKUP,
    CARD_REQ_PROGRAM_BACKUP, CARD_REQ_VERIFY_BACKUP,
    CARD_REQ_ERASE_PAGE_BACKUP, CARD_REQ_ERASE_SECTOR_BACKUP, CARD_REQ_ERASE_CHIP_BACKUP,
    CARD_REQ_READ_STATUS, CARD_REQ_WRITE_STATUS, CARD_REQ_ERASE_SUBSECTOR_BACKUP,
};
/* CARDResult */
enum { CARD_OK = 0, CARD_FAILURE = 1, CARD_UNSUPPORTED = 3 };

static const char *card_req_name(uint32_t r) {
    static const char *const n[] = {
        "INIT", "ACK", "IDENTIFY", "READ_ID", "READ_ROM", "WRITE_ROM", "READ_BACKUP", "WRITE_BACKUP",
        "PROGRAM_BACKUP", "VERIFY_BACKUP", "ERASE_PAGE", "ERASE_SECTOR", "ERASE_CHIP", "READ_STATUS",
        "WRITE_STATUS", "ERASE_SUBSECTOR",
    };
    return r < sizeof n / sizeof n[0] ? n[r] : "?";
}

static uint32_t card_cmd_buf;     /* Adresse des gemeinsamen Befehlspuffers */
static int card_expect_ptr;       /* nach INIT kommt als nächstes die Pufferadresse */

/* Befehlspuffer CARDiCommandArg (Layout aus dem NitroSDK des Spiels, mit den beobachteten
 * Zugriffen übereinstimmend):
 *   +0x00 result   +0x04 type (0x0d01 = EEPROM, 2^13 Bytes)   +0x08 id
 *   +0x0c src      +0x10 dest      +0x14 len
 *   +0x18 spec.total_size (0x2000)  +0x1c sect_size  +0x24 page_size (0x20)
 *   +0x54 spec.initial_status (u8)  +0x58 spec.caps (Bit n = Befehl n erlaubt)
 * Die spec-Felder füllt der ARM9 (CARDi_IdentifyBackupCore) vor IDENTIFY.
 * Beim Lesen ist src eine Spielstand-Adresse und dest eine RAM-Adresse,
 * beim Schreiben umgekehrt. */
#define CMD_TYPE 0x04
#define CMD_SRC  0x0c
#define CMD_DEST 0x10
#define CMD_LEN  0x14
#define CMD_SIZE 0x18
#define CMD_PAGE 0x24
#define CMD_INITIAL_STATUS 0x54
#define CMD_CAPS 0x58

/* Spielstandspeicher: leerer EEPROM-Baustein liefert 0xFF */
#define BACKUP_MAX 0x80000
static uint8_t backup[BACKUP_MAX];
static uint32_t backup_size = 0x2000;
static int backup_ready;
static const char *backup_path;
static int backup_dirty;
static uint32_t backup_quiet_frames, backup_dirty_frames;   /* BISR 0.2.7: see arm7_save_vblank */
static uint8_t backup_status_reg;                          /* BISR 0.2.9: READ/WRITE_STATUS */

/* BISR 0.2.9: save diagnostics. Everything the game does with its save memory and everything
 * BISR does with the save file is counted and logged with the prefix "[save]" (stderr, which
 * the launcher writes to logs/game.log). BIS_SAVELOG=1 also logs every single card command. */
static struct {
    unsigned reads, writes, verifies, verify_failed, unsupported, wrapped;
    uint32_t lo, hi;              /* bytes the game changed since the last file write */
    unsigned file_writes, file_errors;
    int error;                    /* 1 = the newest game data is NOT in the file */
    char message[384];            /* last status for the window and the launcher */
    unsigned serial;              /* changes whenever message changes */
} sv = { .lo = UINT32_MAX };
static int save_log_verbose = -1;
static unsigned save_frames;          /* BISR 0.2.10: frames since start (arm7_save_vblank) */
static unsigned save_lines;           /* BISR 0.2.10: always-on lines written so far (capped) */
static unsigned save_last_file_frame; /* frame of the last successful file write */
static uint32_t save_last_file_crc;

/* BISR 0.2.10: CRC-32 (IEEE) of the save memory, so a log line identifies the exact contents */
static uint32_t save_crc32(const uint8_t *p, uint32_t n) {
    uint32_t c = 0xffffffffu;
    for (uint32_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static int save_verbose(void) {
    if (save_log_verbose < 0) save_log_verbose = getenv("BIS_SAVELOG") && strcmp(getenv("BIS_SAVELOG"), "0") != 0;
    return save_log_verbose;
}

static void save_message(int error, const char *text) {
    sv.error = error;
    snprintf(sv.message, sizeof sv.message, "%s", text);
    sv.serial++;
}

void arm7_set_save_path(const char *path) { backup_path = path; }
const char *arm7_get_save_path(void) { return backup_path; }

static void persist_step(const char *step, int ok, unsigned long long bytes, const char *error);

static void backup_init(void) {
    if (backup_ready) return;
    backup_ready = 1;
    memset(backup, 0xff, sizeof backup);
    if (!backup_path) {
        fprintf(stderr, "  [save] no save file (--no-save): progress is not kept\n");
        return;
    }
    fprintf(stderr, "  [save] save file: %s\n", backup_path);
    /* BISR: UTF-8 path (Windows), and a crash during the very first save is recovered */
    uint64_t t0 = diag_now_us();
    bisr_set_io_observer(persist_step);   /* BISR 0.3.2: also reports a recovered .tmp file */
    long n = bisr_read_file(backup_path, backup, sizeof backup, backup_size);
    diag_perf.save_load_ms = (double)(diag_now_us() - t0) / 1000.0;   /* BISR 0.3.2 */
    diag_save.has_file = 1;
    if (n >= 0)
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_PERSIST, DIAG_SEV_INFO, "SAVE_FILE_LOADED",
                   "path=%s bytes=%ld expected=%lu crc32=%08lx duration_ms=%.2f", backup_path, n,
                   (unsigned long)backup_size, (unsigned long)save_crc32(backup, backup_size), diag_perf.save_load_ms);
    else
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_PERSIST, DIAG_SEV_INFO, "SAVE_FILE_ABSENT",
                   "path=%s os_error=\"%s\" result=empty_save_memory", backup_path, bisr_last_error());
    if (n >= 0) {
        fprintf(stderr, "  [arm7] Spielstand geladen: %s (%ld Bytes)\n", backup_path, n);
        if (n != (long)backup_size)
            fprintf(stderr, "  [save] WARNING: the save file has %ld bytes, the game's save memory has %lu; "
                            "missing bytes read as empty (0xFF)\n", n, (unsigned long)backup_size);
    } else {
        fprintf(stderr, "  [save] no save file yet (%s): the game starts with empty save memory\n",
                bisr_last_error());
    }
}

/* Writes the save memory to the file and reads it back. 1 = the file now holds exactly the
 * game's save memory. */
/* BISR 0.3.2: every step of bisr_write_file_atomic as a PERSIST event (see bisr_io.h) */
static int persist_flushed;
static void persist_step(const char *step, int ok, unsigned long long bytes, const char *error) {
    if (!strcmp(step, "flush") && ok) { persist_flushed = 1; diag_save.file_flushes++; }
    if (!strcmp(step, "recovered_tmp")) diag_save.recoveries++;
    diag_event(ok ? DIAG_DETAILED : DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_PERSIST, ok ? DIAG_SEV_INFO : DIAG_SEV_ERROR,
               "PERSIST_STEP", "step=%s result=%s bytes=%llu%s%s%s", step, ok ? "OK" : "FAILED", bytes,
               error ? " os_error=\"" : "", error ? error : "", error ? "\"" : "");
}

static int save_write_file(void) {
    static uint8_t check[BACKUP_MAX];
    bisr_set_io_observer(persist_step);
    uint64_t t0 = diag_now_us();
    uint32_t crc = save_crc32(backup, backup_size);
    diag_save.file_write_attempts++;
    persist_flushed = 0;
    diag_event(DIAG_DETAILED, DIAG_CPU_SYSTEM, DIAG_SUB_PERSIST, DIAG_SEV_INFO, "PERSIST_WRITE_BEGIN",
               "path=%s temp=%s.tmp bytes=%lu crc32=%08lx", backup_path, backup_path, (unsigned long)backup_size,
               (unsigned long)crc);
    if (!bisr_write_file_atomic(backup_path, backup, backup_size)) return 0;
    diag_save.file_write_ok++;
    diag_save_stage(DIAG_SAVE_FILE_WRITTEN);
    if (persist_flushed) diag_save_stage(DIAG_SAVE_FILE_FLUSHED);
    long n = bisr_read_file(backup_path, check, backup_size, backup_size);
    if (n != (long)backup_size || memcmp(check, backup, backup_size) != 0) {
        bisr_set_error("read-back check failed: the file does not contain what was written");
        diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_PERSIST, DIAG_SEV_ERROR, "PERSIST_VERIFY",
                   "result=MISMATCH bytes_read=%ld expected=%lu crc32_memory=%08lx crc32_file=%08lx", n,
                   (unsigned long)backup_size, (unsigned long)crc,
                   (unsigned long)(n > 0 ? save_crc32(check, (uint32_t)n) : 0));
        return 0;
    }
    diag_save.file_verifies_ok++;
    double ms = (double)(diag_now_us() - t0) / 1000.0;
    if (ms > diag_perf.save_write_ms_max) diag_perf.save_write_ms_max = ms;
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_PERSIST, DIAG_SEV_INFO, "PERSIST_VERIFY",
               "result=OK bytes=%lu crc32_memory=%08lx crc32_file=%08lx flushed=%s duration_ms=%.2f",
               (unsigned long)backup_size, (unsigned long)crc, (unsigned long)save_crc32(check, backup_size),
               persist_flushed ? "yes" : "no", ms);
    /* SAVE_VERIFIED only here: the file was read back and is byte for byte the save memory */
    if (persist_flushed) diag_save_stage(DIAG_SAVE_VERIFIED);
    else diag_save_op_end(0, "file verified, but the flush to disk was not confirmed");
    return 1;
}

void arm7_flush_save(void) {
    if (!backup_dirty || !backup_path) return;
    /* BISR: written to <save>.tmp and then swapped in, so a crash or power loss while
     * saving can no longer leave a truncated save file. On failure the old file stays and
     * the next flush tries again. BISR 0.2.9: the result is read back and compared. */
    uint32_t lo = sv.lo, hi = sv.hi;
    if (save_write_file()) {
        backup_dirty = 0;
        sv.file_writes++;
        save_last_file_frame = save_frames;
        save_last_file_crc = save_crc32(backup, backup_size);
        sv.lo = UINT32_MAX;
        sv.hi = 0;
        fprintf(stderr, "  [save] FILE_WRITTEN frame %u: %s (%lu bytes, read back and compared, CRC-32 %08lx; "
                        "game changed 0x%04lx-0x%04lx; %u writes, %u verifies, %u verify failures so far)\n",
                save_frames, backup_path, (unsigned long)backup_size, (unsigned long)save_last_file_crc,
                (unsigned long)(lo == UINT32_MAX ? 0 : lo), (unsigned long)hi, sv.writes, sv.verifies,
                sv.verify_failed);
        if (sv.error || sv.file_writes == 1 || sv.file_errors) {
            char m[384];
            snprintf(m, sizeof m, "Save file written (%s)", backup_path);
            save_message(0, m);
        }
        return;
    }
    sv.file_errors++;
    diag_save.file_failures++;   /* BISR 0.3.2 */
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_PERSIST, DIAG_SEV_ERROR, "PERSIST_WRITE_FAILED",
               "path=%s failures=%u os_error=\"%s\" previous_file=unchanged retry=yes", backup_path, sv.file_errors,
               bisr_last_error());
    diag_warning("The save file could not be written at least once (see save.log)");
    char m[384];
    snprintf(m, sizeof m, "SAVE FILE NOT WRITTEN: %s (%s). Retrying; do not close the game yet.",
             backup_path, bisr_last_error());
    fprintf(stderr, "  [save] ERROR %u: could not write %s: %s. The previous file is unchanged.\n",
            sv.file_errors, backup_path, bisr_last_error());
    if (!sv.error || sv.file_errors < 4) save_message(1, m);
}

/* BISR 0.2.9: at exit. Retries for a few seconds (a virus scanner or backup program can keep the
 * file open for a moment). 1 = everything the game wrote is in the file. */
int arm7_flush_save_final(void) {
    if (!backup_dirty || !backup_path) return 1;
    for (int attempt = 0; attempt < 10; attempt++) {
        arm7_flush_save();
        if (!backup_dirty) return 1;
        bisr_sleep_ms(300);
    }
    fprintf(stderr, "  [save] ERROR: the game's newest save could not be written to %s (%s)\n",
            backup_path, bisr_last_error());
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_PERSIST, DIAG_SEV_CRITICAL, "SAVE_LOST_AT_EXIT",
               "path=%s os_error=\"%s\"", backup_path, bisr_last_error());
    return 0;
}

/* BISR 0.2.10: counters for the exit summary (save_trace.c) */
void arm7_save_stats(Arm7SaveStats *s) {
    s->reads = sv.reads; s->writes = sv.writes; s->verifies = sv.verifies;
    s->verify_failed = sv.verify_failed; s->unsupported = sv.unsupported;
    s->file_writes = sv.file_writes; s->file_errors = sv.file_errors;
    s->dirty = backup_dirty; s->has_file = backup_path != NULL;
    s->frames = save_frames; s->last_file_frame = save_last_file_frame;
    s->size = backup_size;
    s->crc = save_crc32(backup, backup_size);
    s->last_file_crc = save_last_file_crc;
}

/* BISR 0.3.2: the save's final state for the diagnostic summary (after arm7_flush_save_final) */
void arm7_diag_final(void) {
    diag_save.has_file = backup_path != NULL;
    diag_save.unsaved_at_exit = backup_dirty && backup_path != NULL;
    if (backup_ready) { diag_save.final_crc = save_crc32(backup, backup_size); diag_save.final_crc_valid = 1; }
}

/* BISR 0.2.10: cmd->result of the last card command (CARD_GetResultCode on the ARM9) */
uint32_t arm7_card_result(void) { return card_cmd_buf ? rd32(card_cmd_buf) : 0xffffffffu; }

int arm7_save_status(const char **message, unsigned *serial) {
    if (message) *message = sv.message;
    if (serial) *serial = sv.serial;
    return sv.error;
}

/* BISR 0.2.7: once per frame. The game writes its save in many small card commands; the file
 * is written as soon as they have stopped for 10 frames (~170 ms), instead of only every
 * 2 seconds, so a crash or a killed process right after saving in game loses nothing. While
 * the game keeps writing, the file is still updated at least every 120 frames.
 * BISR 0.2.9: after a failed write the next try comes 30 frames later (was 120). */
static unsigned backup_retry_wait;   /* BISR 0.2.9: frames until the next try after a failure */

void arm7_save_vblank(void) {
    save_frames++;
    if (!backup_dirty) { backup_quiet_frames = backup_dirty_frames = backup_retry_wait = 0; return; }
    backup_quiet_frames++;
    backup_dirty_frames++;
    if (backup_retry_wait) { backup_retry_wait--; return; }
    if (backup_quiet_frames >= 10 || backup_dirty_frames >= 120) {
        bisr_set_replace_patience_ms(100);   /* in game: do not hold up the game for long */
        arm7_flush_save();
        bisr_set_replace_patience_ms(1000);
        if (!backup_dirty) backup_quiet_frames = backup_dirty_frames = 0;
        else backup_retry_wait = 30;   /* write failed: try again in 30 frames, not every frame */
    }
}

/* BISR 0.2.9: a serial EEPROM ignores the address bits above its size, so an address past the
 * end wraps around (the game never does this; logged when it happens). */
static uint32_t backup_addr(uint32_t addr) {
    if (addr < backup_size) return addr;
    sv.wrapped++;
    if (sv.wrapped <= 5) fprintf(stderr, "  [save] address 0x%x past the end of the %lu-byte save memory wraps around\n",
                                 addr, (unsigned long)backup_size);
    return (backup_size & (backup_size - 1)) == 0 ? addr & (backup_size - 1) : addr % backup_size;
}

/* BISR 0.3.1: the card reply (PXI tag FS) is held for a while instead of being in the receive
 * FIFO at once. NitroSDK's card thread sends a request and only then disables interrupts
 * and sleeps until the reply (CARDi_Request in libraries/card/src/card_request.c). The real
 * ARM7 needs far longer than those few instructions (it drives the SPI save chip; GBATEK,
 * melonDS CartRetail::SRAMWrite_EEPROM). An instant reply was delivered before the card
 * thread slept, so an asynchronous request ran to completion - callback included - inside
 * CARDi_SetTask, before the caller got control back. The game's backupWrite/backupRead
 * (mlbis-decomp main/backup.c) set "status = BACKUP_BUSY" right AFTER starting the
 * request, which then overwrote the IDLE that writeDone/readDone had already set: the
 * status stayed BUSY for good, and the save menu (ov129), which polls getBackupStatus after
 * writeSavePrimary, waited for ever. The host releases the reply after
 * arm7_card_reply_delay memory accesses, when every thread waits, or at the next VBlank. */
uint32_t arm7_card_countdown;
static uint32_t card_reply_delay;   /* 0 = reply at once (unit tests); the game uses 4096 */
static int card_reply_held;
void arm7_set_card_reply_delay(uint32_t accesses) { card_reply_delay = accesses; }
int arm7_card_reply_held(void) { return card_reply_held; }

/* BISR 0.3.2: request/response correlation of card commands */
static uint32_t card_req_id, card_req_cmd, card_req_result;
static uint64_t card_req_t0;
static int card_req_is_write;

static void card_response(const char *wake_reason) {
    double us = (double)(diag_now_us() - card_req_t0);
    diag_event(card_req_cmd == CARD_REQ_READ_BACKUP ? DIAG_TRACE : DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_CARD,
               card_req_result == CARD_OK ? DIAG_SEV_INFO : DIAG_SEV_WARN, "CARD_RESPONSE",
               "request_id=%u response_id=%u command=%s result=%u wait_us=%.0f wake=%s", card_req_id, card_req_id,
               card_req_name(card_req_cmd), card_req_result, us, wake_reason);
    if (card_req_is_write) {
        card_req_is_write = 0;
        diag_save_stage(DIAG_SAVE_EEPROM_COMPLETED);
    }
}

void arm7_card_reply_release_reason(const char *why) {
    arm7_card_countdown = 0;
    if (!card_reply_held) return;
    card_reply_held = 0;
    diag_save.wakes++;
    reply(TAG_FS, 1, 0);
    if (DIAG_ON(DIAG_DETAILED) && card_req_cmd != CARD_REQ_READ_BACKUP)
        diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_SAVETHREAD, DIAG_SEV_INFO, "SAVE_THREAD_WAKE",
                   "request_id=%u reason=%s pending_replies=%u", card_req_id, why, arm7_recv_count());
    card_response(why);
}
void arm7_card_reply_release(void) { arm7_card_reply_release_reason("host"); }

static void card_finish(uint32_t result) {
    if (card_cmd_buf) wr32(card_cmd_buf + 0, result);   /* cmd->result */
    card_req_result = result;
    if (card_reply_delay) {
        card_reply_held = 1;
        arm7_card_countdown = card_reply_delay;
        diag_save.held_replies++;
        if (DIAG_ON(DIAG_DETAILED) && card_req_cmd != CARD_REQ_READ_BACKUP)
            diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_SAVETHREAD, DIAG_SEV_INFO, "SAVE_THREAD_WAIT",
                       "request_id=%u state=waiting_for_card_reply delay_accesses=%u", card_req_id, card_reply_delay);
        HLE(SIMULIERT, "ARM7 Karte: Antwort nach kurzer Bearbeitungszeit");
        return;
    }
    reply(TAG_FS, 1, 0);
    card_response("immediate");
}

static void save_changed(uint32_t dst, uint32_t len) {
    if (!len) return;
    if (!backup_dirty)   /* BISR 0.3.2 */
        diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_SAVEMEM, DIAG_SEV_INFO, "SAVEMEM_DIRTY",
                   "from=clean to=dirty first_address=0x%04x", dst);
    backup_dirty = 1;
    diag_save_stage(DIAG_SAVE_MEMORY_MODIFIED);
    backup_quiet_frames = 0;   /* BISR 0.2.7 */
    uint32_t end = dst + len - 1;
    if (dst >= backup_size || len > backup_size - dst) { dst = 0; end = backup_size - 1; }   /* wrapped */
    if (dst < sv.lo) sv.lo = dst;
    if (end > sv.hi) sv.hi = end;
}

static void card_command(uint32_t data) {
    if (card_expect_ptr) {
        card_expect_ptr = 0;
        card_cmd_buf = data;
        HLE(SIMULIERT, "ARM7 Karte: INIT (Befehlspuffer uebernommen, Erfolg gemeldet)");
        fprintf(stderr, "  [arm7] Karte: Befehlspuffer bei %08x\n", data);
        card_finish(CARD_OK);
        return;
    }
    backup_init();
    uint32_t src = card_cmd_buf ? rd32(card_cmd_buf + CMD_SRC) : 0;
    uint32_t dst = card_cmd_buf ? rd32(card_cmd_buf + CMD_DEST) : 0;
    uint32_t len = card_cmd_buf ? rd32(card_cmd_buf + CMD_LEN) : 0;
    uint32_t caps = card_cmd_buf ? rd32(card_cmd_buf + CMD_CAPS) : 0;
    if (len > backup_size) len = backup_size;   /* the SDK sends at most 256 bytes per command */
    /* BISR 0.3.2: request ID; the response (CARD_RESPONSE) carries the same ID */
    if (data != CARD_REQ_INIT) {
        if (card_reply_held)
            DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_CARD, DIAG_SEV_WARN, "CARD_REQUEST_WHILE_PENDING",
                         "new_command=%s pending_request_id=%u pending_command=%s", card_req_name(data), card_req_id,
                         card_req_name(card_req_cmd));
        card_req_id++;
        card_req_cmd = data;
        card_req_t0 = diag_now_us();
        diag_save.card_requests++;
        diag_event(data == CARD_REQ_READ_BACKUP ? DIAG_TRACE : DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_CARD,
                   DIAG_SEV_INFO, "CARD_REQUEST", "request_id=%u command=%s id=%u src=0x%08x dst=0x%08x length=%u",
                   card_req_id, card_req_name(data), data, src, dst, len);
    }
    /* BISR 0.2.10: every command that changes or checks the save memory is always logged
     * (reads only with BIS_SAVELOG=1: the game reads its whole save at start) */
    if (data != CARD_REQ_INIT && (save_verbose() || (data != CARD_REQ_READ_BACKUP && save_lines < 400))) {
        save_lines++;
        fprintf(stderr, "  [save] card %s frame %u: src %08x dst %08x len %u\n", card_req_name(data),
                save_frames, src, dst, len);
    }
    if (caps && data >= CARD_REQ_READ_BACKUP && data <= CARD_REQ_VERIFY_BACKUP && !(caps & (1u << data))) {
        static int warned;
        if (warned++ < 5)   /* still carried out: the save must not be lost because of this */
            fprintf(stderr, "  [save] note: card command %s is not in the memory's caps 0x%04x\n", card_req_name(data), caps);
    }
    switch (data) {
    case CARD_REQ_INIT:
        card_expect_ptr = 1;   /* Antwort erst nach der Pufferadresse */
        return;
    case CARD_REQ_IDENTIFY: {
        uint32_t size = card_cmd_buf ? rd32(card_cmd_buf + CMD_SIZE) : 0;
        if (size && size <= BACKUP_MAX) backup_size = size;
        uint8_t st = card_cmd_buf ? rd8(card_cmd_buf + CMD_INITIAL_STATUS) : 0;
        backup_status_reg = st == 0xff ? 0 : st;   /* CARDi_InitStatusRegister */
        static int shown;
        if (!shown++)
            fprintf(stderr, "  [save] game identified its save memory: type 0x%04x, %lu bytes, page %u, caps 0x%04x\n",
                    card_cmd_buf ? rd32(card_cmd_buf + CMD_TYPE) : 0, (unsigned long)backup_size,
                    card_cmd_buf ? rd32(card_cmd_buf + CMD_PAGE) : 0, caps);
        HLE(SIMULIERT, "ARM7 Karte: IDENTIFY (Spielstandspeicher vorhanden)");
        card_finish(CARD_OK);
        return;
    }
    case CARD_REQ_READ_BACKUP:
        sv.reads++;
        diag_save.eeprom_reads++;
        for (uint32_t i = 0; i < len; i++) wr8(dst + i, backup[backup_addr(src + i)]);
        HLE(SIMULIERT, "ARM7 Karte: Spielstand lesen (aus Datei bzw. leer = 0xFF)");
        card_finish(CARD_OK);
        return;
    case CARD_REQ_WRITE_BACKUP:
    case CARD_REQ_PROGRAM_BACKUP:
        /* beobachtet (Befehl 8): Quelle = RAM, Ziel = Spielstand-Adresse */
        sv.writes++;
        {   /* BISR 0.3.2: EEPROM write with page, payload checksum and the change it made */
            uint32_t page_size = card_cmd_buf ? rd32(card_cmd_buf + CMD_PAGE) : 0;
            if (!page_size || page_size > backup_size) page_size = 32;
            static uint8_t before[256];
            uint32_t n = len < sizeof before ? len : (uint32_t)sizeof before;
            for (uint32_t i = 0; i < n; i++) before[i] = backup[backup_addr(dst + i)];
            uint32_t crc_before = save_crc32(before, n);
            diag_save.card_write_requests++;
            diag_save.eeprom_writes++;
            diag_save_op_begin("eeprom_write");
            diag_save_stage(DIAG_SAVE_EEPROM_RECEIVED);
            card_req_is_write = 1;
            uint32_t pc = 0xffffffffu;   /* CRC-32 of the data the game sends (not the data itself) */
            for (uint32_t i = 0; i < len; i++) {
                pc ^= rd8(src + i);
                for (int k = 0; k < 8; k++) pc = (pc >> 1) ^ (0xedb88320u & (0u - (pc & 1u)));
            }
            diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_EEPROM, DIAG_SEV_INFO, "EEPROM_WRITE_BEGIN",
                       "request_id=%u address=0x%04x length=%u page=%u page_size=%u payload_crc32=%08lx wel=1 busy=0 "
                       "status=0x%02x", card_req_id, dst, len, dst / page_size, page_size, (unsigned long)~pc,
                       backup_status_reg);
            for (uint32_t i = 0; i < len; i++) backup[backup_addr(dst + i)] = rd8(src + i);
            uint32_t changed = 0;
            for (uint32_t i = 0; i < n; i++) changed += before[i] != backup[backup_addr(dst + i)];
            static uint8_t page_seen[BACKUP_MAX / 16];   /* pages changed in this session */
            for (uint32_t pg = dst / page_size; len && pg <= (dst + len - 1) / page_size && pg < sizeof page_seen; pg++)
                if (!page_seen[pg]) { page_seen[pg] = 1; diag_save.dirty_pages++; }
            for (uint32_t i = 0; i < n; i++) before[i] = backup[backup_addr(dst + i)];
            diag_save.bytes_changed += changed;
            if (changed) diag_save.memory_modifications++;
            diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_SAVEMEM, DIAG_SEV_INFO, "SAVEMEM_MODIFIED",
                       "request_id=%u range=0x%04x-0x%04x bytes=%u bytes_changed=%u crc32_before=%08lx crc32_after=%08lx "
                       "pages=%u-%u", card_req_id, dst, dst + (len ? len - 1 : 0), len, changed,
                       (unsigned long)crc_before, (unsigned long)save_crc32(before, n),
                       dst / page_size, (dst + (len ? len - 1 : 0)) / page_size);
        }
        save_changed(dst, len);
        if (len && save_lines < 400) {
            save_lines++;
            uint32_t page = card_cmd_buf ? rd32(card_cmd_buf + CMD_PAGE) : 0;
            if (!page) page = 32;
            fprintf(stderr, "  [save] MEMORY_UPDATED 0x%04x-0x%04x (%u bytes, page %u-%u), file pending\n",
                    dst, dst + len - 1, len, dst / page, (dst + len - 1) / page);
        }
        HLE(SIMULIERT, "ARM7 Karte: Spielstand schreiben/programmieren");
        card_finish(CARD_OK);
        return;
    case CARD_REQ_VERIFY_BACKUP: {
        /* beobachtet (Befehl 9, direkt nach 8 mit gleichen Werten): vergleichen */
        sv.verifies++;
        diag_save.eeprom_verifies++;
        uint32_t bad = UINT32_MAX;
        for (uint32_t i = 0; i < len && bad == UINT32_MAX; i++)
            if (backup[backup_addr(dst + i)] != rd8(src + i)) bad = i;
        if (bad != UINT32_MAX) diag_save.eeprom_verify_failed++;
        diag_event(bad == UINT32_MAX ? DIAG_DETAILED : DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_EEPROM,
                   bad == UINT32_MAX ? DIAG_SEV_INFO : DIAG_SEV_ERROR, "EEPROM_VERIFY",
                   "request_id=%u address=0x%04x length=%u result=%s%s", card_req_id, dst, len,
                   bad == UINT32_MAX ? "MATCH" : "MISMATCH", bad == UINT32_MAX ? "" : " (the game will retry or report an error)");
        HLE(SIMULIERT, "ARM7 Karte: Spielstand pruefen");
        if (bad != UINT32_MAX) {
            sv.verify_failed++;
            fprintf(stderr, "  [save] game's verify found a difference at 0x%04x (save memory %02x, RAM %02x)\n",
                    dst + bad, backup[backup_addr(dst + bad)], rd8(src + bad));
        }
        card_finish(bad == UINT32_MAX ? CARD_OK : CARD_FAILURE);
        return;
    }
    case CARD_REQ_READ_STATUS:
        /* BISR 0.2.9: status register (write-in-progress never set: writes finish at once) */
        wr8(dst, backup_status_reg);
        diag_event(DIAG_TRACE, DIAG_CPU_ARM7, DIAG_SUB_EEPROM, DIAG_SEV_TRACE, "EEPROM_STATUS_READ",
                   "status=0x%02x busy=0 wel=%u", backup_status_reg, (backup_status_reg >> 1) & 1);
        card_finish(CARD_OK);
        return;
    case CARD_REQ_WRITE_STATUS:
        backup_status_reg = (uint8_t)(rd8(src) & 0x0c);   /* block-protect bits */
        diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_EEPROM, DIAG_SEV_INFO, "EEPROM_STATUS_WRITE",
                   "status=0x%02x block_protect=%u", backup_status_reg, (backup_status_reg >> 2) & 3);
        card_finish(CARD_OK);
        return;
    case CARD_REQ_ERASE_SECTOR_BACKUP:
    case CARD_REQ_ERASE_SUBSECTOR_BACKUP:
    case CARD_REQ_ERASE_CHIP_BACKUP:
        /* BISR 0.2.9: FLASH only (this game's EEPROM has no erase: its caps forbid it, see below) */
        if (caps && !(caps & (1u << data))) break;
        if (data == CARD_REQ_ERASE_CHIP_BACKUP) { dst = 0; len = backup_size; }
        for (uint32_t i = 0; i < len; i++) backup[backup_addr(dst + i)] = 0xff;
        save_changed(dst, len);
        card_finish(CARD_OK);
        return;
    case CARD_REQ_ACK:
    case CARD_REQ_READ_ID:
        card_finish(CARD_OK);   /* as before 0.2.9 (the ARM9 reads the chip ID itself) */
        return;
    default:
        break;
    }
    /* BISR 0.2.9: like the real ARM7 (CARDi_TaskThread): a command the memory type does not
     * support is answered with CARD_RESULT_UNSUPPORTED (was: success without doing anything,
     * which a game could take for a completed save). */
    sv.unsupported++;
    HLE(FEHLT, "ARM7 Karte: Befehl nicht unterstuetzt (CARD_RESULT_UNSUPPORTED)");
    DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_CARD, DIAG_SEV_WARN, "CARD_COMMAND_UNSUPPORTED",
                 "request_id=%u command=%u name=%s caps=0x%04x result=UNSUPPORTED", card_req_id, data,
                 card_req_name(data), caps);
    if (sv.unsupported <= 10) {
        fprintf(stderr, "  [save] card command %u (%s) not supported: answered UNSUPPORTED. Buffer:", data,
                card_req_name(data));
        for (int i = 0; i < 12 && card_cmd_buf; i++) fprintf(stderr, " %08x", rd32(card_cmd_buf + 4 * (uint32_t)i));
        fprintf(stderr, "\n");
    }
    card_finish(CARD_UNSUPPORTED);
}

/* ---------------------------------------------------------------- Kanal 5: Uhr */

#define TAG_RTC 5
#define RTC_DATE 0x027ffde8u   /* BCD: Jahr | Monat<<8 | Tag<<16 | Wochentag<<24 */
#define RTC_TIME 0x027ffdecu   /* BCD: Stunde | Minute<<8 | Sekunde<<16 */

/* Feste Zeit für reproduzierbare Läufe: Fr, 09.10.2009, 12:00:00 */
#define FIXED_DATE (0x09u | 0x10u << 8 | 0x09u << 16 | 5u << 24)
#define FIXED_TIME (0x12u | 0x00u << 8 | 0x00u << 16)

static void rtc_command(uint32_t data) {
    uint32_t cmd = (data >> 8) & 0x7f;
    switch (cmd) {
    case 0x10: wr32(RTC_DATE, FIXED_DATE); wr32(RTC_TIME, FIXED_TIME);
        HLE(SIMULIERT, "ARM7 Uhr: Datum+Zeit lesen (feste Zeit 09.10.2009 12:00)"); break;
    case 0x11: wr32(RTC_DATE, FIXED_DATE);
        HLE(SIMULIERT, "ARM7 Uhr: Datum lesen (fest)"); break;
    case 0x12: wr32(RTC_TIME, FIXED_TIME);
        HLE(SIMULIERT, "ARM7 Uhr: Zeit lesen (fest)"); break;
    default: {
        static int shown;
        HLE(FEHLT, "ARM7 Uhr: Befehl ohne Implementierung (Erfolg gemeldet)");
        if (shown++ < 10) fprintf(stderr, "  [arm7] Uhr: Befehl %02x\n", cmd);
        break;
    }
    }
    reply(TAG_RTC, 0, cmd << 8);   /* Befehl zurück, Ergebnis 0 = Erfolg */
}

/* ---------------------------------------------------------------- Kanal 6: Touch, Kanal 9: Mikrofon */

/* BISR: Touch und Mikrofon sind nach arm7_spi.c umgezogen (Auto-Abtastung mit
 * Mausdaten, Kalibrierung, Mikrofon-Protokoll). */
#define TAG_TP  6
#define TAG_PM  8
#define TAG_OS  12
#define TAG_MIC 9

/* ---------------------------------------------------------------- Kanal 7: Sound */

#define TAG_SND 7
#define SND_SHARED_WORK_PTR 0x020624e0u   /* ARM9-Variable: Zeiger auf SNDSharedWork */

/* Der ARM9 schickt pro "Flush" die Adresse einer Befehlsliste. Der echte ARM7
 * arbeitet sie ab und erhöht danach SNDSharedWork.finishCommandTag (+0). Darauf
 * wartet der ARM9 (0x0203b9a8 liest den Zähler, dazwischen OS_SpinWait).
 * Abgearbeitet werden die Befehle vom Sound-Treiber-Ersatz (sound.c). */
static void snd_command(uint32_t data) {
    if (data == 0) {
        /* 0x0203b7cc: "jetzt verarbeiten"-Signal ohne neue Liste – zählt nicht */
        HLE(SIMULIERT, "ARM7 Sound: Verarbeiten-Signal (ohne neue Liste)");
        return;
    }
    uint32_t sw = rd32(SND_SHARED_WORK_PTR);
    if (getenv("BIS_SNDLOG")) {
        /* Fehlersuche: Befehlsliste ausgeben. SDK-Layout: next, id, arg[4] (0x18 Bytes) */
        static int shown;
        int n = 0;
        for (uint32_t c = data; c && n < 64 && shown < 3000; c = rd32(c), n++) {
            uint32_t id = rd32(c + 4);
            if (id == 20 || id == 21 || id == 33) continue;   /* Lautstärke/Pan/Treiberinfo: ständig */
            shown++;
            fprintf(stderr, "  [snd] Befehl %2u  %08x %08x %08x %08x\n", id, rd32(c + 8), rd32(c + 12), rd32(c + 16), rd32(c + 20));
        }
    }
    sound_command_list(data);
    sw = rd32(SND_SHARED_WORK_PTR);
    if (sw) {
        wr32(sw, rd32(sw) + 1);
        HLE(ORIGINAL, "ARM7 Sound: Befehlsliste als erledigt gemeldet");
    } else {
        HLE(FEHLT, "ARM7 Sound: Befehlsliste vor Einrichtung des gemeinsamen Speichers");
    }
}

/* ---------------------------------------------------------------- Eingang */

void arm7_pxi_send(uint32_t word) {
    uint32_t tag = word & 0x1f, flag = (word >> 5) & 1, data = word >> 6;
    (void)flag;
    diag_hw.ipc_sent++;   /* BISR 0.3.2 */
    if (DIAG_ON(DIAG_TRACE) && tag != TAG_SND)
        diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_IPC, DIAG_SEV_TRACE, "IPC_FIFO_WRITE",
                   "direction=arm9_to_arm7 tag=%u flag=%u data=0x%07x", tag, flag, data);
    platform_inhibit_irq++;   /* unser Ersatz-Code darf nicht unterbrochen werden */
    switch (tag) {
    case TAG_FS:
        card_command(data);
        break;
    case TAG_RTC:
        rtc_command(data);
        break;
    case TAG_TP:
        arm7_spi_tp_command(data);
        break;
    case TAG_MIC:
        arm7_spi_mic_command(data);
        break;
    case TAG_PM:
        arm7_spi_pm_command(data);   /* BISR */
        break;
    case TAG_OS:
        /* BISR: OS_ResetSystem sendet Befehl 0x10 und wartet dann endlos auf den ARM7,
         * der den DS von der Karte neu startet. Wir starten das Programm neu. */
        if (((data >> 8) & 0x7f) == 0x10) {
            HLE(SIMULIERT, "ARM7 OS: Soft-Reset (Programm startet neu)");
            platform_inhibit_irq--;
            platform_request_reset();   /* kehrt nicht zurück */
        } else {
            HLE(FEHLT, "ARM7 OS: unbekannter Befehl");
        }
        break;
    case TAG_SND:
        snd_command(data);
        break;
    default: {
        static int shown;
        HLE(FEHLT, "ARM7: Nachricht auf einem Kanal ohne Ersatz (verworfen)");
        diag_hw.ipc_unknown++;
        DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_IPC, DIAG_SEV_WARN, "IPC_UNHANDLED_CHANNEL",
                     "tag=%u flag=%u data=0x%07x response=none", tag, flag, data);
        if (shown++ < 10)
            fprintf(stderr, "  [arm7] Kanal %u ohne Ersatz: Daten %07x Flag %u\n", tag, data, flag);
        break;
    }
    }
    platform_inhibit_irq--;
}
