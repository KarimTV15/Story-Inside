/* BISR 0.2.10: trace of the game's own save code, and the save summary at exit.
 *
 * The owner's real-ROM logs (0.2.9 and 0.3.0, EU and USA) show the game reading its save
 * memory at start, but not one write command reaching the ARM7 replacement. From those logs
 * alone it cannot be told whether the game never tried to save, or tried and stopped before
 * the card command. These wrappers (hle.txt) log every call of the game's save functions and
 * what they returned, and run the original code unchanged.
 *
 * Function names, arguments and addresses are taken from the CC0 decompilation mlbis-decomp
 * (arm9/src/main/backup.c, savedata.c; EU addresses), and are identical in BISR's EU and USA
 * configurations (checked: all eleven addresses below are function starts in both):
 *   0x02017758 backupInit(type)                 0x0201793c backupRead(src, dst, len)
 *   0x020179a4 readDone(arg)                    0x020179d8 backupWrite(dst, src, len, sum)
 *   0x02017a54 writeDone(arg)                   0x02017a88 lockBackup()
 *   0x02017b0c backupWait()                     0x02017b50 getBackupStatus()
 *   0x02017b60 writeSavePrimary(slot)           0x02017ba4 writeSaveBackup(slot)
 *   0x02017bec commitSave(coins, gear1, gear2, useBackup)
 * Only names and the order of arguments come from there; no code is copied. */
#include <stdio.h>
#include "recomp.h"
#include "funcs.h"
#include "arm7_hle.h"
#include "save_trace.h"
#include "diag.h"   /* BISR 0.3.2 */

static SaveTraceCounts tc;
static unsigned lines;       /* trace lines written (capped, the save menu polls a lot) */
static int last_status = -1;

#define TRACE_MAX 300
#define LOG(...) do { if (lines < TRACE_MAX) { lines++; fprintf(stderr, __VA_ARGS__); } } while (0)

/* BISR 0.3.2: a game save function as a GAME_SAVE_CALL event (DETAILED) with its result and time */
static void call_event(const char *fn, uint32_t addr, uint64_t t0, const char *args, uint32_t ret) {
    diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_SAVE, DIAG_SEV_INFO, "GAME_SAVE_CALL",
               "function=%s address=0x%08x %s return=%u duration_us=%llu", fn, addr, args, ret,
               (unsigned long long)(diag_now_us() - t0));
}

static const char *status_name(uint32_t s) {
    return s == 0 ? "IDLE" : s == 1 ? "BUSY" : s == 2 ? "ERROR" : "?";
}

void hle_save_backupInit(CPU *c) {
    uint32_t type = c->r[0];
    tc.init++;
    rc_orig_func_02017758(c);
    LOG("  [save] game: backupInit(type %u%s)\n", type,
        type == 1 ? " = 64-kbit EEPROM" : type == 0 ? " = 4-kbit EEPROM" : type == 2 ? " = 2-Mbit FLASH" : "");
}

void hle_save_backupRead(CPU *c) {
    uint32_t src = c->r[0], dst = c->r[1], len = c->r[2];
    tc.read_calls++;
    rc_orig_func_0201793c(c);
    if (!c->r[0]) tc.read_refused++;
    if (!c->r[0]) LOG("  [save] game: backupRead(0x%04x, len %u) REFUSED (no lock ID)\n", src, len);
    (void)dst;
}

void hle_save_readDone(CPU *c) {
    rc_orig_func_020179a4(c);
    uint32_t r = arm7_card_result();
    if (r != 0) { tc.read_failed++; LOG("  [save] game: read finished with card result %u (error)\n", r); }
}

void hle_save_backupWrite(CPU *c) {
    uint32_t dst = c->r[0], src = c->r[1], len = c->r[2], sum = c->r[3];
    tc.write_calls++;
    uint64_t t0 = diag_now_us();
    diag_save.game_write_requests++;
    diag_save_op_begin("backupWrite");
    diag_save_stage(DIAG_SAVE_GAME_CALLED);
    LOG("  [save] game: WRITE_REQUEST backupWrite(save 0x%04x, from %08x, len %u%s)\n", dst, src, len,
        sum ? ", with checksum" : "");
    rc_orig_func_020179d8(c);
    {
        char a[96];
        snprintf(a, sizeof a, "save_address=0x%04x source=0x%08x length=%u checksum=%s", dst, src, len, sum ? "yes" : "no");
        call_event("backupWrite", 0x020179d8u, t0, a, c->r[0]);
    }
    if (c->r[0]) {
        tc.write_started++;
        diag_save_stage(DIAG_SAVE_CARD_REQUESTED);
    } else {
        tc.write_refused++;
        diag_save.game_write_refused++;
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_SAVE, DIAG_SEV_ERROR, "GAME_SAVE_REFUSED",
                   "function=backupWrite reason=no_lock_id card_request_sent=no");
        LOG("  [save] game: backupWrite REFUSED by the game (no lock ID): nothing was sent to the card\n");
    }
}

void hle_save_writeDone(CPU *c) {
    rc_orig_func_02017a54(c);
    uint32_t r = arm7_card_result();
    if (r == 0) tc.write_done_ok++;
    else tc.write_done_failed++;
    if (r == 0) diag_save.game_write_done_ok++;
    else diag_save.game_write_done_failed++;
    diag_event(r == 0 ? DIAG_DETAILED : DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_SAVETHREAD, r == 0 ? DIAG_SEV_INFO : DIAG_SEV_ERROR,
               "SAVE_THREAD_CALLBACK", "callback=writeDone address=0x02017a54 card_result=%u completion=%s", r,
               r == 0 ? "success" : "error");
    LOG("  [save] game: write finished, card result %u (%s)\n", r, r == 0 ? "success" : "ERROR");
}

void hle_save_lockBackup(CPU *c) {
    rc_orig_func_02017a88(c);
    if (!c->r[0]) diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_SAVE, DIAG_SEV_ERROR, "GAME_SAVE_LOCK_FAILED",
                             "function=lockBackup address=0x02017a88 return=0");
    if (!c->r[0]) { tc.lock_failed++; LOG("  [save] game: lockBackup FAILED (no free lock ID)\n"); }
}

void hle_save_backupWait(CPU *c) {
    uint64_t t0 = diag_now_us();
    rc_orig_func_02017b0c(c);
    tc.waits++;
    diag_event(c->r[0] ? DIAG_TRACE : DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_SAVETHREAD, c->r[0] ? DIAG_SEV_TRACE : DIAG_SEV_ERROR,
               "SAVE_WAIT", "function=backupWait result=%s wait_us=%llu", c->r[0] ? "OK" : "FAILURE",
               (unsigned long long)(diag_now_us() - t0));
    if (!c->r[0]) { tc.wait_failed++; LOG("  [save] game: backupWait returned FAILURE\n"); }
}

void hle_save_getStatus(CPU *c) {
    rc_orig_func_02017b50(c);
    tc.status_polls++;
    if ((int)c->r[0] != last_status) {
        if (last_status >= 0 || c->r[0] != 0)
            LOG("  [save] game: backup status %s\n", status_name(c->r[0]));
        diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_SAVE, DIAG_SEV_INFO, "GAME_SAVE_STATUS",
                   "from=%s to=%s polls=%u", last_status < 0 ? "none" : status_name((uint32_t)last_status),
                   status_name(c->r[0]), tc.status_polls);
        last_status = (int)c->r[0];
    }
}

static void slot_write(CPU *c, int backup) {
    uint32_t slot = c->r[0];
    tc.slot_writes++;
    uint64_t t0 = diag_now_us();
    diag_save.game_calls++;
    diag_save_op_begin(backup ? "writeSaveBackup" : "writeSavePrimary");
    diag_save_stage(DIAG_SAVE_GAME_CALLED);
    LOG("  [save] game: SAVE writeSave%s(slot %u)\n", backup ? "Backup" : "Primary", slot);
    if (backup) rc_orig_func_02017ba4(c);
    else rc_orig_func_02017b60(c);
    if (!c->r[0]) LOG("  [save] game: writeSave%s returned FALSE (slot out of range)\n", backup ? "Backup" : "Primary");
    char a[32];
    snprintf(a, sizeof a, "slot=%u", slot);
    call_event(backup ? "writeSaveBackup" : "writeSavePrimary", backup ? 0x02017ba4u : 0x02017b60u, t0, a, c->r[0]);
}
void hle_save_writePrimary(CPU *c) { slot_write(c, 0); }
void hle_save_writeBackup(CPU *c) { slot_write(c, 1); }

void hle_save_commitSave(CPU *c) {
    tc.commits++;
    uint64_t t0 = diag_now_us();
    rc_orig_func_02017bec(c);
    uint32_t r = c->r[0];
    call_event("commitSave", 0x02017bec, t0, "", r);
    if (r == 2) diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_SAVE, DIAG_SEV_ERROR, "GAME_SAVE_COMMIT_FAILED", "return=2");
    LOG("  [save] game: commitSave -> %u (%s)\n", r,
        r == 0 ? "OK" : r == 1 ? "save slot not in use: nothing written" : r == 2 ? "FAILED" : "?");
}

const SaveTraceCounts *save_trace_counts(void) { return &tc; }

/* At exit (and in a crash report): what the game did with its save, what reached the card,
 * what reached the file, and one sentence that says where the chain stopped. */
void save_trace_summary(void) {
    Arm7SaveStats s;
    arm7_save_stats(&s);
    fprintf(stderr, "  [save] ==== save summary ====\n");
    fprintf(stderr, "  [save] game code: %u save calls (writeSavePrimary/Backup), %u write requests "
                    "(%u started, %u refused), %u writes finished OK, %u with error; %u read requests; "
                    "%u lock failures, %u failed waits\n",
            tc.slot_writes, tc.write_calls, tc.write_started, tc.write_refused, tc.write_done_ok,
            tc.write_done_failed, tc.read_calls, tc.lock_failed, tc.wait_failed);
    fprintf(stderr, "  [save] card commands: %u read, %u write, %u verify (%u failed), %u unsupported\n",
            s.reads, s.writes, s.verifies, s.verify_failed, s.unsupported);
    if (s.has_file)
        fprintf(stderr, "  [save] file: %u writes, %u failures, unsaved changes: %s, last written at frame %u "
                        "(of %u), CRC-32 now %08lx, last written %08lx\n",
                s.file_writes, s.file_errors, s.dirty ? "YES" : "no", s.last_file_frame, s.frames,
                (unsigned long)s.crc, (unsigned long)s.last_file_crc);
    else
        fprintf(stderr, "  [save] file: none (--no-save)\n");
    fprintf(stderr, "  [save] result: %s\n", save_trace_verdict());
}

const char *save_trace_verdict(void) {
    Arm7SaveStats s;
    arm7_save_stats(&s);
    const char *v;
    if (tc.write_calls == 0 && s.writes == 0)
        v = "the game did not try to save in this session (no backupWrite call)";
    else if (tc.write_started > 0 && s.writes == 0)
        v = "the game started a save, but no write command reached the ARM7: please send this log";
    else if (tc.write_calls > 0 && tc.write_started == 0)
        v = "the game refused to save (no lock ID): please send this log";
    else if (s.verify_failed)
        v = "the game's verify found a difference: please send this log";
    else if (s.writes && !s.has_file)
        v = "the game saved, but there is no save file (--no-save)";
    else if (s.writes && s.dirty)
        v = "the game saved, but the newest data is NOT in the file";
    else if (s.writes)
        v = "the game saved and the file holds its newest save data";
    else
        v = "no save data written";
    return v;
}
