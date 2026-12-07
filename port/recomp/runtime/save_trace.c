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

/* ---------------------------------------------------------------- BISR 0.3.3: save trigger
 *
 * The owner's 0.3.2 log: hitting a Save Album in the field makes the album react, but the save
 * screen never opens and the game never calls a save function. The save screen is its own game
 * mode: clGameMain::change(mode) (0x020057ac) asks for it, clGameMain::run unloads the field
 * overlays and loads 0, 127 and 129, and constructs the screen: mode 9 -> 0x02070ff0, mode 10 ->
 * 0x0206e3f0 (mlbis-decomp arm9/src/main/clGameMain.cpp, CC0; the same addresses in BISR's EU and
 * USA configurations). The field leaves through func_ov004_020cf8d0 or func_ov004_020cf998 (the
 * only callers of change() in the field overlays, from BISR's relocation lists). These wrappers
 * run the original code unchanged and record which of these steps happen, so the next log shows
 * where the chain album -> save screen -> writeSavePrimary stops. No code is copied. */
#define GM_MODE 0x28u
#define GM_PREV 0x2au
static unsigned mode_changes, field_exits, save_screens, field_save_screens;
static int last_req_mode = -1;
static unsigned last_from = 0xffff;   /* BISR 0.3.4: mode the last change() left */

static const char *mode_name(unsigned m) {
    switch (m) {
    case 0: return "field (Mario & Luigi)";
    case 1: return "field (Bowser)";
    case 2: return "battle";
    /* BISR 0.3.4: the owner's 0.3.3 log shows mode 9 opened from the title screen (ov125) as
     * the file select; it is not by itself the field's save screen */
    case 9: return "file screen (overlay 129)";
    case 10: return "save screen (overlay 129)";
    default: return "other";
    }
}

void hle_flow_mode_change(CPU *c) {
    uint32_t self = c->r[0], to = c->r[1] & 0xffff, lr = c->r[14];
    uint32_t from = self ? rd16(self + GM_MODE) : 0xffff;
    mode_changes++;
    last_req_mode = (int)to;
    last_from = from;
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_GAME, DIAG_SEV_INFO, "GAME_MODE_CHANGE",
               "from=%u to=%u to_name=\"%s\" caller=0x%08x", from, to, mode_name(to), lr);
    LOG("  [flow] game mode %u -> %u (%s), called from %08x\n", from, to, mode_name(to), lr);
    rc_orig_func_020057ac(c);
}

static void field_exit(CPU *c, int which) {
    uint32_t lr = c->r[14];
    field_exits++;
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_GAME, DIAG_SEV_INFO, "FIELD_EXIT",
               "function=0x%08x caller=0x%08x r0=0x%08x r1=0x%08x", which ? 0x020cf998u : 0x020cf8d0u, lr,
               c->r[0], c->r[1]);
    LOG("  [flow] field exit %s (from %08x, r0=%08x r1=%08x)\n", which ? "020cf998" : "020cf8d0", lr, c->r[0], c->r[1]);
    if (which) rc_orig_func_ov004_020cf998(c);
    else rc_orig_func_ov004_020cf8d0(c);
}
void hle_flow_field_exit_a(CPU *c) { field_exit(c, 0); }
void hle_flow_field_exit_b(CPU *c) { field_exit(c, 1); }

static void save_screen(CPU *c, unsigned mode) {
    save_screens++;
    if (last_from <= 1) field_save_screens++;   /* BISR 0.3.4: opened from the field, not the title */
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_SAVE, DIAG_SEV_INFO, "SAVE_SCREEN_OPEN",
               "mode=%u constructor=0x%08x this=0x%08x", mode, mode == 9 ? 0x02070ff0u : 0x0206e3f0u, c->r[0]);
    LOG("  [save] game: save screen opened (game mode %u)\n", mode);
    if (mode == 9) rc_orig_func_ov129_02070ff0(c);
    else rc_orig_func_ov129_0206e3f0(c);
}
void hle_flow_save_screen9(CPU *c) { save_screen(c, 9); }
void hle_flow_save_screen10(CPU *c) { save_screen(c, 10); }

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
    fprintf(stderr, "  [save] game flow: %u game mode change(s) (last requested: %d), %u field exit(s), "
                    "%u save/file screen(s) opened (%u from the field)\n", mode_changes, last_req_mode, field_exits,
            save_screens, field_save_screens);
    fprintf(stderr, "  [save] result: %s\n", save_trace_verdict());
}

const char *save_trace_verdict(void) {
    Arm7SaveStats s;
    arm7_save_stats(&s);
    const char *v;
    if (tc.write_calls == 0 && s.writes == 0 && tc.slot_writes == 0 && field_save_screens == 0)
        v = "the game did not try to save in this session: its save screen never opened from the field "
            "(no backupWrite call)";
    else if (tc.write_calls == 0 && s.writes == 0 && tc.slot_writes == 0)
        v = "the save screen opened, but the game did not call its save function (no writeSavePrimary)";
    else if (tc.write_calls == 0 && s.writes == 0)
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
