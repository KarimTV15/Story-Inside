/* BISR 0.3.2: structured diagnostics (diag.c) with synthetic events only.
 * Checks: event format and ordering (SEQ, monotonic time), save-operation and battle IDs,
 * save stages (SAVE_VERIFIED only when reached), log rotation, size limits, crash report and
 * bounded history, snapshot request, summary built from the counters, privacy filter,
 * concurrent logging from several threads, and that shutdown flushes everything.
 * Usage: test_diag <dir-for-temporary-files> */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "diag.h"
#include "bisr_io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#else
#define BISR_WANT_SYSTEM_SCHED_H
#include <pthread.h>
#undef BISR_WANT_SYSTEM_SCHED_H
#endif

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static char base[900];

static char *slurp(const char *dir, const char *name) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = bisr_fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = malloc((size_t)n + 1);
    size_t got = fread(s, 1, (size_t)n, f);
    s[got] = 0;
    fclose(f);
    return s;
}

static int exists(const char *dir, const char *name) {
    char *s = slurp(dir, name);
    free(s);
    return s != NULL;
}

static void put(const char *dir, const char *name, const char *text) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = bisr_fopen(p, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

static unsigned count(const char *s, const char *what) {
    unsigned n = 0;
    for (const char *p = s; p && (p = strstr(p, what)); p += strlen(what)) n++;
    return n;
}

/* every event line: [ssssss.uuuuuu][SEQ:nnnnnnnn][T:..][CPU][SUB][SEV] NAME; SEQ and time rise */
static int check_order(const char *s, unsigned long long *last_seq) {
    int ok = 1;
    double last_t = -1;
    for (const char *line = s; line && *line;) {
        const char *nl = strchr(line, '\n');
        if (line[0] == '[') {
            double t; unsigned long long sq;
            if (sscanf(line, "[%lf][SEQ:%llu]", &t, &sq) != 2) ok = 0;
            else {
                if (sq <= *last_seq || t < last_t) ok = 0;
                *last_seq = sq;
                last_t = t;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    return ok;
}

static int fake_thread(void) { return 7; }
static void fake_cpu(char *b, unsigned n) { snprintf(b, n, "pc=0x0201fc40 sp=0x027e3f00 lr=0x0201f7a0 cpsr=0x0000001f"); }
static void fake_state(char *b, unsigned n) { snprintf(b, n, "frame 1234, overlay 8"); }

static void make_dir(const char *name, char *out, size_t size) {
    snprintf(out, size, "%s/%s", base, name);
    bisr_mkdir(base);
    bisr_mkdir(out);
}

#ifdef _WIN32
static unsigned __stdcall worker(void *arg)
#else
static void *worker(void *arg)
#endif
{
    int id = (int)(intptr_t)arg;
    for (int i = 0; i < 500; i++)
        diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_AUDIO, DIAG_SEV_INFO, "CONCURRENT_EVENT", "worker=%d i=%d", id, i);
    return 0;
}

int main(int argc, char **argv) {
    snprintf(base, sizeof base, "%s/diag_test", argc > 1 ? argv[1] : ".");
    char dir[1000];
    make_dir("logs", dir, sizeof dir);
    /* a previous session's files: must survive as *.prev.* */
    put(dir, "save.log", "OLD SESSION SAVE LOG\n");
    put(dir, "crash_report.log", "OLD CRASH\n");

    diag_set_privacy_words("/home/alice", "alice");
    diag_set_thread_provider(fake_thread);
    diag_set_cpu_provider(fake_cpu);
    diag_set_state_provider(fake_state);
    DiagConfig cfg = { 0 };
    cfg.log_dir = dir;
    cfg.level = DIAG_DETAILED;
    cfg.version = "0.3.2-test";
    cfg.build_format = "14";
    cfg.game = "synthetic";
    cfg.region = "EUR";
    cfg.settings = "--save /home/alice/saves/bis.sav";
    cfg.max_file_bytes = 64 * 1024;
    CHECK(diag_init(&cfg) == 1);

    /* rotation: the old file moved away, not overwritten */
    char *prev = slurp(dir, "save.prev.log");
    CHECK(prev && strstr(prev, "OLD SESSION SAVE LOG"));
    free(prev);
    CHECK(exists(dir, "crash_report.prev.log"));
    CHECK(!exists(dir, "crash_report.log"));

    /* level parsing */
    DiagLevel l;
    CHECK(diag_parse_level("TRACE", &l) && l == DIAG_TRACE);
    CHECK(diag_parse_level("detailed", &l) && l == DIAG_DETAILED);
    CHECK(diag_parse_level("1", &l) && l == DIAG_DETAILED);
    CHECK(!diag_parse_level("verbose", &l));

    /* save operation with correlation ID and stages */
    CHECK(diag_save_final_stage() == DIAG_SAVE_NEVER_REQUESTED);
    uint32_t op = diag_save_op_begin("writeSavePrimary");
    CHECK(op == 1);
    CHECK(diag_save_op_begin("again") == op);   /* the open operation is reused */
    diag_save_stage(DIAG_SAVE_GAME_CALLED);
    diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_EEPROM, DIAG_SEV_INFO, "EEPROM_WRITE_BEGIN",
               "address=0x%04x length=%u page=%u", 0x120u, 32u, 9u);
    diag_save_stage(DIAG_SAVE_EEPROM_RECEIVED);
    diag_save_stage(DIAG_SAVE_CARD_REQUESTED);   /* lower: ignored */
    diag_save_stage(DIAG_SAVE_MEMORY_MODIFIED);
    diag_save_stage(DIAG_SAVE_FILE_WRITTEN);
    CHECK(diag_save_final_stage() == DIAG_SAVE_FILE_WRITTEN);   /* not verified yet */
    CHECK(diag_save_op_current() == op);
    diag_save_stage(DIAG_SAVE_VERIFIED);
    CHECK(diag_save_final_stage() == DIAG_SAVE_VERIFIED);
    CHECK(diag_save_op_current() == 0);   /* closed by the verification */
    /* a second save that stops early: the final stage is the newest one's */
    uint32_t op2 = diag_save_op_begin("writeSaveBackup");
    CHECK(op2 == 2);
    diag_save_stage(DIAG_SAVE_EEPROM_RECEIVED);
    CHECK(diag_save_final_stage() == DIAG_SAVE_EEPROM_RECEIVED);
    diag_save_op_end(0, "test: abandoned");

    /* battle IDs */
    CHECK(diag_battle_current() == 0);
    uint32_t b1 = diag_battle_begin("field");
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_STATE_CHANGE", "from=0x0 to=0x02064000");
    diag_battle.guard_fired++;
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_TEX, DIAG_SEV_WARN, "TEXTURE_TRANSFER_INVALID", "src=0x02100000");
    diag_battle_end("returned to field");
    uint32_t b2 = diag_battle_begin("field");
    CHECK(b1 == 1 && b2 == 2);
    diag_battle_end("returned to field");

    /* level gating: TRACE events are not written at DETAILED */
    diag_event(DIAG_TRACE, DIAG_CPU_ARM7, DIAG_SUB_AUDIO, DIAG_SEV_TRACE, "AUDIO_COMMAND_HIDDEN", "id=20");

    /* privacy: paths of the user are replaced */
    char t[200];
    snprintf(t, sizeof t, "file /home/alice/saves/bis.sav of ALICE");
    diag_privacy_filter(t, sizeof t);
    CHECK(strcmp(t, "file <HOME>/saves/bis.sav of <USER>") == 0);
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_PERSIST, DIAG_SEV_INFO, "PERSIST_PATH", "path=/home/alice/x/bis.sav");

    /* performance */
    diag_frame_time(10.0);
    diag_frame_time(16.9);   /* a DS frame: within the tolerance */
    diag_frame_time(20.0);
    diag_frame_time(40.0);
    diag_timed_op("battle_load", 250.0);
    diag_timed_op("scene_load", 30.0);
    CHECK(diag_perf.frames == 4 && diag_perf.frames_over_16ms == 2 && diag_perf.frames_over_33ms == 1);
    CHECK(diag_perf.slow_ops == 1);

    /* warnings are deduplicated */
    diag_warning("synthetic warning");
    diag_warning("synthetic warning");

    /* snapshot on request (as BISR.exe --diagnostic-snapshot does it) */
    put(dir, DIAG_SNAPSHOT_REQUEST, "1");
    diag_poll_snapshot_request();
    CHECK(!exists(dir, DIAG_SNAPSHOT_REQUEST));
    char *snap = slurp(dir, "diagnostic_snapshot.log");
    CHECK(snap && strstr(snap, "DIAGNOSTIC SNAPSHOT") && strstr(snap, "pc=0x0201fc40"));
    free(snap);

    /* concurrent logging: 4 threads x 500 events, no lost or broken lines */
#ifdef _WIN32
    HANDLE th[4];
    for (int i = 0; i < 4; i++) th[i] = (HANDLE)_beginthreadex(NULL, 0, worker, (void *)(intptr_t)i, 0, NULL);
    WaitForMultipleObjects(4, th, TRUE, INFINITE);
    for (int i = 0; i < 4; i++) CloseHandle(th[i]);
#else
    pthread_t th[4];
    for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, worker, (void *)(intptr_t)i);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
#endif

    /* size limit: graphics.log is limited to 64 KiB (+ reserve) */
    for (int i = 0; i < 3000; i++)
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_GFX, DIAG_SEV_INFO, "GFX_FLOOD", "i=%d padding=%s", i,
                   "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_GFX, DIAG_SEV_ERROR, "GFX_ERROR_AFTER_LIMIT", "kept=yes");

    /* counters for the summary */
    diag_save.eeprom_writes = 3;
    diag_save.file_write_ok = 1;
    diag_hw.ipc_sent = 42;
    diag_audio.underruns = 5;

    uint64_t seq_before = diag_seq();
    diag_shutdown("normal exit (test)");
    CHECK(diag_seq() > seq_before);

    unsigned long long last = 0;
    char *save = slurp(dir, "save.log");
    CHECK(save != NULL);
    if (save) {
        CHECK(strncmp(save, "# BISR 0.3.2-test - save.log", 28) == 0);
        CHECK(strstr(save, "[T:07][ARM7][EEPROM][INFO] EEPROM_WRITE_BEGIN address=0x0120 length=32 page=9 save_op=S0001") != NULL);
        CHECK(strstr(save, "SAVE_OP_END result=OK stage=SAVE_VERIFIED") != NULL);
        CHECK(strstr(save, "SAVE_OP_END result=FAILED stage=EEPROM_WRITE_RECEIVED") != NULL);
        CHECK(strstr(save, "save_op=S0002") != NULL);
        CHECK(strstr(save, "path=<HOME>/x/bis.sav") != NULL);
        CHECK(strstr(save, "alice") == NULL);
        CHECK(strstr(save, "# ==== end of save.log") != NULL);   /* footer: written at shutdown */
        CHECK(check_order(save, &last));
    }
    char *battle = slurp(dir, "battle.log");
    CHECK(battle && strstr(battle, "BATTLE_STATE_CHANGE from=0x0 to=0x02064000 battle_id=B0001"));
    CHECK(battle && strstr(battle, "BATTLE_BEGIN from=field battle_id=B0002"));
    free(battle);
    char *gfx = slurp(dir, "graphics.log");
    CHECK(gfx && strstr(gfx, "LOG_LIMIT_REACHED"));
    CHECK(gfx && strstr(gfx, "TEXTURE_TRANSFER_INVALID") && strstr(gfx, "battle_id=B0001"));
    CHECK(gfx && strstr(gfx, "GFX_ERROR_AFTER_LIMIT"));
    CHECK(gfx && strlen(gfx) < 64 * 1024 + (1 << 20) + 4096);
    CHECK(gfx && strstr(gfx, "dropped (size limit)"));
    free(gfx);
    char *audio = slurp(dir, "audio.log");
    /* every event is either written whole or counted as dropped by the size limit */
    if (audio) {
        unsigned long long ev = 0, w = 0, er = 0, dr = 0;
        const char *foot = strstr(audio, "# ==== end of audio.log: ");
        CHECK(foot && sscanf(foot, "# ==== end of audio.log: %llu events, %llu warnings, %llu errors, %llu dropped",
                             &ev, &w, &er, &dr) == 4);
        CHECK(count(audio, "CONCURRENT_EVENT") == ev);
        CHECK(ev + dr == 2000);
        CHECK(count(audio, "] CONCURRENT_EVENT worker=") == ev);   /* no torn lines */
    }
    CHECK(audio && !strstr(audio, "AUDIO_COMMAND_HIDDEN"));
    last = 0;
    CHECK(audio && check_order(audio, &last));
    free(audio);
    char *perf = slurp(dir, "performance.log");
    CHECK(perf && strstr(perf, "TIMED_OPERATION name=battle_load") && strstr(perf, "[WARN]"));
    free(perf);
    char *sum = slurp(dir, "diagnostic_summary.txt");
    CHECK(sum != NULL);
    if (sum) {
        CHECK(strstr(sum, "Version:   0.3.2-test (build format 14)") != NULL);
        CHECK(strstr(sum, "Log level: DETAILED") != NULL);
        CHECK(strstr(sum, "Final stage:               EEPROM_WRITE_RECEIVED") != NULL);
        CHECK(strstr(sum, "Save operations:           2") != NULL);
        CHECK(strstr(sum, "EEPROM writes:             3") != NULL);
        CHECK(strstr(sum, "IPC words sent/received:   42/0") != NULL);
        CHECK(strstr(sum, "Underruns/overruns:        5/0") != NULL);
        CHECK(strstr(sum, "TEXTURE GUARD FIRED") != NULL);
        CHECK(strstr(sum, "Frames over 33.3 ms:       1 (1 ms tolerance)") != NULL);
        CHECK(strstr(sum, "Slowest #1:                battle_load 250.0 ms") != NULL);
        CHECK(count(sum, "synthetic warning") == 1);
        CHECK(strstr(sum, "FINAL STATUS") && strstr(sum, "PROBLEMS DETECTED"));
        CHECK(strstr(sum, "alice") == NULL);
    }
    free(sum);
    free(save);
    /* events after shutdown are ignored, not written to closed files */
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_SAVE, DIAG_SEV_INFO, "AFTER_SHUTDOWN", "x=1");

    /* history: bounded and in order; crash report from it */
    CHECK(diag_history_count() == DIAG_HISTORY);
    unsigned long long hs = 0;
    int hist_ok = 1;
    for (unsigned i = 0; i < diag_history_count(); i++) {
        unsigned long long sq; double tt;
        if (sscanf(diag_history_line(i), "[%lf][SEQ:%llu]", &tt, &sq) != 2 || sq <= hs) hist_ok = 0;
        hs = sq;
    }
    CHECK(hist_ok);

    /* a second session in a new folder: the crash report */
    char dir2[1000];
    make_dir("logs2", dir2, sizeof dir2);
    printf("test_diag: %s\n", failures ? "FAILED" : "first session ok");
    /* diag_init only runs once per process; the crash writer uses the open session's folder.
     * The crash report of the shut-down session is still written (to the first folder). */
    diag_crash("synthetic crash (test)");
    char *crash = slurp(dir, "crash_report.log");
    CHECK(crash && strstr(crash, "CRASH REPORT") && strstr(crash, "synthetic crash (test)"));
    CHECK(crash && strstr(crash, "pc=0x0201fc40") && strstr(crash, "frame 1234, overlay 8"));
    CHECK(crash && strstr(crash, "Last 2000 events"));
    free(crash);
    char *json = slurp(dir, "crash_report.json");
    CHECK(json && strstr(json, "\"kind\": \"crash\"") && strstr(json, "\"history\": ["));
    CHECK(json && strstr(json, "\"save_stage\": \"EEPROM_WRITE_RECEIVED\""));
    free(json);
    (void)dir2;

    printf("test_diag: %s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}
