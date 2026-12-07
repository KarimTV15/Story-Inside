/* BISR 0.3.2: structured diagnostics - see diag.h and docs/DIAGNOSTICS.md.
 *
 * Design rules:
 *  - one mutex around sequence number, history and files, so the SEQ order is the order in
 *    every file and events from the audio thread cannot interleave half lines;
 *  - files are opened once; writes are buffered (64 KiB), and flushed at once for WARN+ events
 *    and for every save event, so the newest save step is on disk even if the process is killed;
 *  - a size limit per file (default 16 MiB) with a reserve for errors and save events;
 *  - the previous session's files are renamed to *.prev.* only after this session found its log
 *    directory writable, so a failed start never destroys the logs of the last session;
 *  - the crash path takes no lock it cannot get (try-lock) and allocates nothing.
 * No game data and no save contents are written: only addresses, sizes, counters and CRC-32s. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "diag.h"
#include "bisr_io.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
typedef CRITICAL_SECTION diag_mutex;
static void mtx_init(diag_mutex *m) { InitializeCriticalSection(m); }
static void mtx_lock(diag_mutex *m) { EnterCriticalSection(m); }
static int mtx_trylock(diag_mutex *m) { return TryEnterCriticalSection(m) != 0; }
static void mtx_unlock(diag_mutex *m) { LeaveCriticalSection(m); }
static unsigned long host_thread(void) { return (unsigned long)GetCurrentThreadId(); }
static unsigned long host_pid(void) { return (unsigned long)GetCurrentProcessId(); }
#else
#define BISR_WANT_SYSTEM_SCHED_H   /* see sched.h */
#include <pthread.h>
#undef BISR_WANT_SYSTEM_SCHED_H
#include <unistd.h>
typedef pthread_mutex_t diag_mutex;
static void mtx_init(diag_mutex *m) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);   /* an event inside a summary writer */
    pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
}
static void mtx_lock(diag_mutex *m) { pthread_mutex_lock(m); }
static int mtx_trylock(diag_mutex *m) { return pthread_mutex_trylock(m) == 0; }
static void mtx_unlock(diag_mutex *m) { pthread_mutex_unlock(m); }
static unsigned long host_thread(void) { return (unsigned long)(uintptr_t)pthread_self(); }
static unsigned long host_pid(void) { return (unsigned long)getpid(); }
#endif

/* ---------------------------------------------------------------- state */

volatile int diag_level_now = DIAG_NORMAL;
DiagSaveCounters diag_save;
DiagBattleCounters diag_battle;
DiagHwCounters diag_hw;
DiagGfxCounters diag_gfx;
DiagAudioCounters diag_audio;
DiagPerfCounters diag_perf;

static diag_mutex mtx;
static int mtx_ready, inited, shut_down, crashed_once, hang_reported;
static DiagConfig cfg;
static char dir[1024];
static char version[64] = "?", build_format[16] = "?", game[96] = "?", region[16] = "?", settings[512] = "";
static char session_id[40], start_utc[32];
static unsigned long main_thread;
static uint64_t seq;
static uint64_t t0_us;
static uint64_t suppressed;
static DiagSub last_sub = DIAG_SUB_SYSTEM;
static char last_event[64] = "";
static int (*thread_fn)(void);
static void (*state_fn)(char *, unsigned);
static void (*cpu_fn)(char *, unsigned);

typedef struct {
    FILE *f;
    uint64_t bytes, events, warnings, errors, dropped;
    int capped, to_stderr;
} LogFile;
static LogFile files[DIAG_FILE_COUNT];

static char history[DIAG_HISTORY][640];
static unsigned hist_pos, hist_count;

/* save correlation */
static uint32_t save_op_next = 1, save_op_open;
static DiagSaveStage save_op_stage, save_last_stage = DIAG_SAVE_NEVER_REQUESTED;
static uint64_t save_op_t0;
static uint32_t battle_next = 1, battle_open;
static uint64_t battle_t0;

#define WARN_MAX 32
static struct { char text[200]; unsigned count; } warns[WARN_MAX];
static unsigned nwarns, warns_dropped;

#define SLOW_MAX 10
static struct { char name[64]; double ms; } slow[SLOW_MAX];
static double slow_threshold_ms = 100.0;

static char priv_home[512], priv_home_alt[512], priv_user[128];
static int priv_ready;

static const char *const sub_names[DIAG_SUB_COUNT] = {
    "GAME", "SYSTEM", "SAVE", "CARD", "EEPROM", "SAVEMEM", "PERSIST", "SAVETHREAD", "BATTLE",
    "CPU", "MEM", "IPC", "DMA", "IRQ", "GFX", "VRAM", "OAM", "TEX", "AUDIO", "PERF",
};
static const DiagFile sub_files[DIAG_SUB_COUNT] = {
    DIAG_FILE_GAME, DIAG_FILE_GAME, DIAG_FILE_SAVE, DIAG_FILE_SAVE, DIAG_FILE_SAVE, DIAG_FILE_SAVE,
    DIAG_FILE_SAVE, DIAG_FILE_SAVE, DIAG_FILE_BATTLE, DIAG_FILE_HARDWARE, DIAG_FILE_HARDWARE,
    DIAG_FILE_HARDWARE, DIAG_FILE_HARDWARE, DIAG_FILE_HARDWARE, DIAG_FILE_GRAPHICS, DIAG_FILE_GRAPHICS,
    DIAG_FILE_GRAPHICS, DIAG_FILE_GRAPHICS, DIAG_FILE_AUDIO, DIAG_FILE_PERF,
};
static const char *const file_names[DIAG_FILE_COUNT] = {
    "game.log", "save.log", "battle.log", "hardware.log", "graphics.log", "audio.log", "performance.log",
};
static const char *const stage_names[DIAG_SAVE_STAGE_COUNT] = {
    "GAME_NEVER_REQUESTED_SAVE", "GAME_SAVE_FUNCTION_CALLED", "CARD_WRITE_REQUESTED",
    "EEPROM_WRITE_RECEIVED", "EEPROM_WRITE_COMPLETED", "SAVE_MEMORY_MODIFIED", "FILE_WRITE_COMPLETED",
    "FILE_FLUSH_COMPLETED", "SAVE_VERIFIED",
};

const char *diag_sub_name(DiagSub s) { return (unsigned)s < DIAG_SUB_COUNT ? sub_names[s] : "?"; }
DiagFile diag_file_of(DiagSub s) { return (unsigned)s < DIAG_SUB_COUNT ? sub_files[s] : DIAG_FILE_GAME; }
const char *diag_file_name(DiagFile f) { return (unsigned)f < DIAG_FILE_COUNT ? file_names[f] : "?"; }
const char *diag_save_stage_name(DiagSaveStage s) { return (unsigned)s < DIAG_SAVE_STAGE_COUNT ? stage_names[s] : "?"; }
const char *diag_sev_name(DiagSev s) {
    static const char *const n[] = { "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "CRITICAL" };
    return (unsigned)s < 6 ? n[s] : "?";
}
const char *diag_cpu_name(DiagCpu c) { return c == DIAG_CPU_ARM9 ? "ARM9" : c == DIAG_CPU_ARM7 ? "ARM7" : "SYSTEM"; }
const char *diag_level_name(DiagLevel l) { return l == DIAG_TRACE ? "TRACE" : l == DIAG_DETAILED ? "DETAILED" : "NORMAL"; }
DiagLevel diag_level(void) { return (DiagLevel)diag_level_now; }
int diag_active(void) { return inited && !shut_down; }

int diag_parse_level(const char *s, DiagLevel *out) {
    if (!s) return 0;
    char b[16];
    unsigned i = 0;
    for (; s[i] && i + 1 < sizeof b; i++) b[i] = (char)tolower((unsigned char)s[i]);
    b[i] = 0;
    DiagLevel l;
    if (!strcmp(b, "normal") || !strcmp(b, "0")) l = DIAG_NORMAL;
    else if (!strcmp(b, "detailed") || !strcmp(b, "1")) l = DIAG_DETAILED;
    else if (!strcmp(b, "trace") || !strcmp(b, "2")) l = DIAG_TRACE;
    else return 0;
    if (out) *out = l;
    return 1;
}

/* ---------------------------------------------------------------- time */

uint64_t diag_now_us(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER c;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e6 / (double)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}
uint64_t diag_elapsed_us(void) { return t0_us ? diag_now_us() - t0_us : 0; }
uint64_t diag_seq(void) { return seq; }

static void ensure_mutex(void) {
    if (!mtx_ready) { mtx_init(&mtx); mtx_ready = 1; if (!t0_us) t0_us = diag_now_us(); }
}

/* ---------------------------------------------------------------- privacy */

static void privacy_init(void) {
    if (priv_ready) return;
    priv_ready = 1;
    const char *h = getenv("USERPROFILE");
    if (!h || !*h) h = getenv("HOME");
    const char *u = getenv("USERNAME");
    if (!u || !*u) u = getenv("USER");
    diag_set_privacy_words(h, u);
}

void diag_set_privacy_words(const char *home, const char *user) {
    priv_ready = 1;
    priv_home[0] = priv_home_alt[0] = priv_user[0] = 0;
    /* a home of "/" or "C:\" would replace every path separator: only real folders */
    if (home && strlen(home) >= 4) {
        snprintf(priv_home, sizeof priv_home, "%s", home);
        size_t n = strlen(priv_home);
        while (n > 1 && (priv_home[n - 1] == '/' || priv_home[n - 1] == '\\')) priv_home[--n] = 0;
        snprintf(priv_home_alt, sizeof priv_home_alt, "%s", priv_home);
        for (char *p = priv_home_alt; *p; p++) *p = *p == '\\' ? '/' : *p == '/' ? '\\' : *p;
    }
    if (user && strlen(user) >= 3) snprintf(priv_user, sizeof priv_user, "%s", user);
}

static int ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

static void replace_all(char *text, unsigned size, const char *what, const char *with) {
    size_t wl = strlen(what), rl = strlen(with);
    if (!wl) return;
    for (char *p = text; *p;) {
        size_t rest = strlen(p);
        if (rest >= wl && ieq_n(p, what, wl) && strlen(text) - wl + rl + 1 <= size) {
            memmove(p + rl, p + wl, rest - wl + 1);
            memcpy(p, with, rl);
            p += rl;
        } else {
            p++;
        }
    }
}

void diag_privacy_filter(char *text, unsigned size) {
    if (!text || !size) return;
    privacy_init();
    if (priv_home[0]) replace_all(text, size, priv_home, "<HOME>");
    if (priv_home_alt[0]) replace_all(text, size, priv_home_alt, "<HOME>");
    if (priv_user[0]) replace_all(text, size, priv_user, "<USER>");
}

/* ---------------------------------------------------------------- files */

static void path_in_dir(char *out, size_t size, const char *name) {
    snprintf(out, size, "%s/%s", dir, name);
}

static int file_exists(const char *path) {
    FILE *f = bisr_fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

/* x.log -> x.prev.log (an older .prev is replaced) */
static void rotate(const char *name) {
    char from[1200], to[1200], prev[128];
    path_in_dir(from, sizeof from, name);
    if (!file_exists(from)) return;
    const char *dot = strrchr(name, '.');
    size_t stem = dot ? (size_t)(dot - name) : strlen(name);
    snprintf(prev, sizeof prev, "%.*s.prev%s", (int)stem, name, dot ? dot : "");
    path_in_dir(to, sizeof to, prev);
    bisr_rename_replace(from, to);
}

static void write_header(FILE *f, const char *what) {
    fprintf(f, "# BISR %s - %s\n", version, what);
    fprintf(f, "# build format %s, session %s, started %s (UTC), log level %s\n",
            build_format, session_id, start_utc, diag_level_name(diag_level()));
    fprintf(f, "# game %s, region %s\n", game, region);
    if (settings[0]) fprintf(f, "# settings: %s\n", settings);
    fprintf(f, "# format: [elapsed s.us][SEQ][T:ds-thread][CPU][SUBSYSTEM][SEVERITY] EVENT key=value ...\n");
}

static uint64_t max_bytes(void) { return cfg.max_file_bytes ? cfg.max_file_bytes : 16ull << 20; }

int diag_init(const DiagConfig *c) {
    ensure_mutex();
    if (inited) return 1;
    mtx_lock(&mtx);
    cfg = *c;
    diag_level_now = c->level;
    snprintf(version, sizeof version, "%s", c->version ? c->version : "?");
    snprintf(build_format, sizeof build_format, "%s", c->build_format ? c->build_format : "?");
    snprintf(game, sizeof game, "%s", c->game ? c->game : "?");
    snprintf(region, sizeof region, "%s", c->region ? c->region : "?");
    snprintf(settings, sizeof settings, "%s", c->settings ? c->settings : "");
    diag_privacy_filter(settings, sizeof settings);
    main_thread = host_thread();
    t0_us = diag_now_us();
    time_t now = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    tmv = *gmtime(&now);   /* only at start, before any other thread exists */
#else
    gmtime_r(&now, &tmv);
#endif
    strftime(start_utc, sizeof start_utc, "%Y-%m-%dT%H:%M:%SZ", &tmv);
    snprintf(session_id, sizeof session_id, "%04d%02d%02d-%02d%02d%02d-%04lx", tmv.tm_year + 1900, tmv.tm_mon + 1,
             tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec, (host_pid() ^ (unsigned long)(t0_us & 0xffff)) & 0xffff);
    int ok = 1;
    dir[0] = 0;
    if (c->log_dir && *c->log_dir) {
        snprintf(dir, sizeof dir, "%s", c->log_dir);
        bisr_mkdir(dir);
        /* writable? only then are the previous session's files rotated */
        char probe[1200];
        path_in_dir(probe, sizeof probe, "diag.probe");
        FILE *p = bisr_fopen(probe, "wb");
        ok = p != NULL;
        if (p) { fclose(p); bisr_remove(probe); }
        if (ok) {
            for (int i = 0; i < DIAG_FILE_COUNT; i++)
                if (!(i == DIAG_FILE_GAME && c->game_log_is_stderr)) rotate(file_names[i]);
            rotate("crash_report.log");
            rotate("crash_report.json");
            rotate("diagnostic_summary.txt");
            rotate("diagnostic_snapshot.log");
            for (int i = 0; i < DIAG_FILE_COUNT; i++) {
                LogFile *lf = &files[i];
                memset(lf, 0, sizeof *lf);
                if (i == DIAG_FILE_GAME && c->game_log_is_stderr) { lf->to_stderr = 1; continue; }
                char path[1200];
                path_in_dir(path, sizeof path, file_names[i]);
                lf->f = bisr_fopen(path, "wb");
                if (!lf->f) { ok = 0; continue; }
                setvbuf(lf->f, NULL, _IOFBF, 64 * 1024);
                write_header(lf->f, file_names[i]);
            }
        } else {
            fprintf(stderr, "  [diag] log directory not writable: structured logs only in memory\n");
        }
    } else {
        files[DIAG_FILE_GAME].to_stderr = c->game_log_is_stderr;
    }
    if (c->game_log_is_stderr) {
        write_header(stderr, "game.log (structured events are mixed with the classic [save]/[irq] lines)");
        fflush(stderr);
    }
    inited = 1;
    shut_down = 0;
    mtx_unlock(&mtx);
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_SYSTEM, DIAG_SEV_INFO, "DIAG_START",
               "level=%s session=%s files=%s max_file_bytes=%llu", diag_level_name(diag_level()), session_id,
               dir[0] ? (ok ? "yes" : "partial") : "no", (unsigned long long)max_bytes());
    return ok;
}

void diag_set_thread_provider(int (*fn)(void)) { thread_fn = fn; }
void diag_set_state_provider(void (*fn)(char *, unsigned)) { state_fn = fn; }
static void (*snapshot_extra)(FILE *);   /* BISR 0.3.3 */
void diag_set_snapshot_extra(void (*fn)(FILE *)) { snapshot_extra = fn; }
void diag_set_cpu_provider(void (*fn)(char *, unsigned)) { cpu_fn = fn; }
void diag_note_suppressed(void) { suppressed++; }

/* ---------------------------------------------------------------- events */

static void thread_label(char *out, size_t size) {
    if (main_thread && host_thread() != main_thread) { snprintf(out, size, "aux"); return; }
    int t = thread_fn ? thread_fn() : -1;
    if (t < 0) snprintf(out, size, "--");
    else snprintf(out, size, "%02d", t > 99 ? 99 : t);   /* DS thread ids are small */
}

static int is_save_sub(DiagSub s) { return s >= DIAG_SUB_SAVE && s <= DIAG_SUB_SAVETHREAD; }

static void emit_line(DiagFile fi, DiagSev sev, DiagSub sub, const char *line, size_t len) {
    LogFile *lf = &files[fi];
    if (lf->to_stderr) {
        fwrite(line, 1, len, stderr);
        if (sev >= DIAG_SEV_WARN) fflush(stderr);
    } else if (lf->f) {
        uint64_t limit = max_bytes();
        int important = sev >= DIAG_SEV_ERROR || is_save_sub(sub);
        if (lf->bytes + len > limit && !lf->capped) {
            lf->capped = 1;
            fprintf(lf->f, "# LOG_LIMIT_REACHED %llu bytes: only errors and save events from here on\n",
                    (unsigned long long)limit);
        }
        if (lf->capped && (!important || lf->bytes + len > limit + (1u << 20))) { lf->dropped++; return; }
        fwrite(line, 1, len, lf->f);
        lf->bytes += len;
        if (sev >= DIAG_SEV_WARN || fi == DIAG_FILE_SAVE) fflush(lf->f);
    }
    lf->events++;
    if (sev == DIAG_SEV_WARN) lf->warnings++;
    if (sev >= DIAG_SEV_ERROR) lf->errors++;
    /* the launcher's game.log (stderr) also shows every warning of the other files */
    if (cfg.echo_stderr && sev >= DIAG_SEV_WARN && !lf->to_stderr) {
        fwrite(line, 1, len, stderr);
        fflush(stderr);
    }
}

void diag_eventv(DiagLevel min_level, DiagCpu cpu, DiagSub sub, DiagSev sev, const char *name, const char *fmt,
                 va_list ap) {
    int to_file = (int)min_level <= diag_level_now || sev >= DIAG_SEV_WARN;
    int to_history = to_file || (int)min_level <= DIAG_DETAILED;
    if (!to_history) return;
    ensure_mutex();
    char args[480] = "";
    if (fmt && *fmt) vsnprintf(args, sizeof args, fmt, ap);
    char th[8];
    thread_label(th, sizeof th);
    mtx_lock(&mtx);
    uint64_t us = diag_elapsed_us();
    uint64_t n = ++seq;
    char corr[48] = "";
    if (is_save_sub(sub) && save_op_open) snprintf(corr, sizeof corr, " save_op=S%04u", save_op_open);
    else if ((sub == DIAG_SUB_BATTLE || sub == DIAG_SUB_TEX) && battle_open)
        snprintf(corr, sizeof corr, " battle_id=B%04u", battle_open);
    char line[640];
    int len = snprintf(line, sizeof line, "[%06llu.%06llu][SEQ:%08llu][T:%s][%s][%s][%s] %s%s%s%s\n",
                       (unsigned long long)(us / 1000000u), (unsigned long long)(us % 1000000u),
                       (unsigned long long)n, th, diag_cpu_name(cpu), diag_sub_name(sub), diag_sev_name(sev), name,
                       args[0] ? " " : "", args, corr);
    if (len < 0) { mtx_unlock(&mtx); return; }
    if ((size_t)len >= sizeof line) { len = (int)sizeof line - 1; line[len - 1] = '\n'; }
    if (strchr(line, '/') || strchr(line, '\\')) {
        diag_privacy_filter(line, sizeof line);
        len = (int)strlen(line);
    }
    /* history (crash report): without the newline */
    snprintf(history[hist_pos], sizeof history[0], "%.*s", len - 1, line);
    hist_pos = (hist_pos + 1) % DIAG_HISTORY;
    if (hist_count < DIAG_HISTORY) hist_count++;
    last_sub = sub;
    snprintf(last_event, sizeof last_event, "%s", name);
    if (to_file && inited && !shut_down) {
        emit_line(diag_file_of(sub), sev, sub, line, (size_t)len);
        /* texture problems belong to graphics.log and, for the battle investigation, battle.log */
        if (sub == DIAG_SUB_TEX && sev >= DIAG_SEV_WARN) emit_line(DIAG_FILE_BATTLE, sev, sub, line, (size_t)len);
    }
    else if (to_file && !inited && sev >= DIAG_SEV_WARN) { fwrite(line, 1, (size_t)len, stderr); }
    mtx_unlock(&mtx);
}

void diag_event(DiagLevel min_level, DiagCpu cpu, DiagSub sub, DiagSev sev, const char *name, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    diag_eventv(min_level, cpu, sub, sev, name, fmt, ap);
    va_end(ap);
}

void diag_cpu_snapshot(DiagCpu cpu, DiagSub sub, const char *why) {
    char b[300] = "no CPU state available";
    if (cpu_fn) cpu_fn(b, sizeof b);
    diag_event(DIAG_NORMAL, cpu, sub, DIAG_SEV_INFO, "CPU_SNAPSHOT", "reason=\"%s\" %s", why, b);
}

unsigned diag_history_count(void) { return hist_count; }
const char *diag_history_line(unsigned i) {
    if (i >= hist_count) return "";
    return history[(hist_pos + DIAG_HISTORY - hist_count + i) % DIAG_HISTORY];
}

/* ---------------------------------------------------------------- correlation */

uint32_t diag_save_op_begin(const char *trigger) {
    ensure_mutex();
    mtx_lock(&mtx);
    if (save_op_open) { uint32_t id = save_op_open; mtx_unlock(&mtx); return id; }
    save_op_open = save_op_next++;
    save_op_stage = DIAG_SAVE_NEVER_REQUESTED;
    save_op_t0 = diag_now_us();
    diag_save.save_attempts++;
    mtx_unlock(&mtx);
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_SAVE, DIAG_SEV_INFO, "SAVE_OP_BEGIN", "trigger=%s",
               trigger ? trigger : "?");
    return save_op_open;
}

uint32_t diag_save_op_current(void) { return save_op_open; }

void diag_save_stage(DiagSaveStage s) {
    if (s <= DIAG_SAVE_NEVER_REQUESTED || s >= DIAG_SAVE_STAGE_COUNT) return;
    if (!save_op_open) diag_save_op_begin("first_seen_at_later_stage");
    if (s <= save_op_stage) return;
    DiagSaveStage before = save_op_stage;
    save_op_stage = s;
    save_last_stage = s;
    diag_event(DIAG_DETAILED, DIAG_CPU_SYSTEM, DIAG_SUB_SAVE, DIAG_SEV_INFO, "SAVE_STAGE", "from=%s to=%s elapsed_ms=%.1f",
               diag_save_stage_name(before), diag_save_stage_name(s), (double)(diag_now_us() - save_op_t0) / 1000.0);
    if (s == DIAG_SAVE_VERIFIED) diag_save_op_end(1, "file read back and compared");
}

void diag_save_op_end(int ok, const char *why) {
    if (!save_op_open) return;
    double ms = (double)(diag_now_us() - save_op_t0) / 1000.0;
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_SAVE, ok ? DIAG_SEV_INFO : DIAG_SEV_ERROR, "SAVE_OP_END",
               "result=%s stage=%s duration_ms=%.1f reason=\"%s\"", ok ? "OK" : "FAILED",
               diag_save_stage_name(save_op_stage), ms, why ? why : "");
    mtx_lock(&mtx);
    save_op_open = 0;
    mtx_unlock(&mtx);
}

DiagSaveStage diag_save_final_stage(void) { return save_last_stage; }

uint32_t diag_battle_begin(const char *from) {
    if (battle_open) diag_battle_end("new battle started before the previous one ended");
    battle_open = battle_next++;
    battle_t0 = diag_now_us();
    diag_battle.battles++;
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_BEGIN", "from=%s", from ? from : "?");
    return battle_open;
}
uint32_t diag_battle_current(void) { return battle_open; }
void diag_battle_end(const char *how) {
    if (!battle_open) return;
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_END", "how=\"%s\" duration_s=%.1f",
               how ? how : "?", (double)(diag_now_us() - battle_t0) / 1e6);
    battle_open = 0;
}

/* ---------------------------------------------------------------- warnings, performance */

void diag_warning(const char *text) {
    ensure_mutex();
    mtx_lock(&mtx);
    for (unsigned i = 0; i < nwarns; i++)
        if (!strcmp(warns[i].text, text)) { warns[i].count++; mtx_unlock(&mtx); return; }
    if (nwarns < WARN_MAX) {
        snprintf(warns[nwarns].text, sizeof warns[0].text, "%s", text);
        diag_privacy_filter(warns[nwarns].text, sizeof warns[0].text);
        warns[nwarns++].count = 1;
    } else {
        warns_dropped++;
    }
    mtx_unlock(&mtx);
}

void diag_set_slow_threshold_ms(double ms) { if (ms > 0) slow_threshold_ms = ms; }

void diag_frame_time(double ms) {
    diag_perf.frames++;
    diag_perf.frame_ms_sum += ms;
    if (ms > diag_perf.frame_ms_max) diag_perf.frame_ms_max = ms;
    /* one DS frame is 16.715 ms: 1 ms tolerance, so a frame paced to the DS rate is not counted */
    if (ms > 16.7 + 1.0) diag_perf.frames_over_16ms++;
    if (ms > 33.3 + 1.0) diag_perf.frames_over_33ms++;
    if (ms > 250.0)
        DIAG_LIMITED(50, DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_PERF, DIAG_SEV_WARN, "SLOW_FRAME",
                     "frame=%llu frame_ms=%.1f", (unsigned long long)diag_perf.frames, ms);
}

void diag_timed_op(const char *name, double ms) {
    ensure_mutex();
    mtx_lock(&mtx);
    int k = -1;
    for (int i = 0; i < SLOW_MAX; i++) if (!strcmp(slow[i].name, name)) { k = i; break; }
    if (k < 0) {   /* the smallest entry makes room */
        k = 0;
        for (int i = 1; i < SLOW_MAX; i++) if (slow[i].ms < slow[k].ms) k = i;
        if (slow[k].ms > ms && slow[k].name[0]) k = -1;
        else snprintf(slow[k].name, sizeof slow[0].name, "%s", name);
    }
    if (k >= 0 && ms > slow[k].ms) slow[k].ms = ms;
    mtx_unlock(&mtx);
    int over = ms >= slow_threshold_ms;
    if (over) diag_perf.slow_ops++;
    diag_event(over ? DIAG_NORMAL : DIAG_DETAILED, DIAG_CPU_SYSTEM, DIAG_SUB_PERF, over ? DIAG_SEV_WARN : DIAG_SEV_INFO,
               "TIMED_OPERATION", "name=%s duration_ms=%.2f threshold_ms=%.0f", name, ms, slow_threshold_ms);
}

/* ---------------------------------------------------------------- summary */

typedef struct { char *p; size_t size, len; } Buf;
static void bp(Buf *b, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
static void bp(Buf *b, const char *fmt, ...) {
    if (b->len + 1 >= b->size) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b->p + b->len, b->size - b->len, fmt, ap);
    va_end(ap);
    if (n > 0) b->len = b->len + (size_t)n < b->size ? b->len + (size_t)n : b->size - 1;
}

static const char *exit_text = "running";

const char *diag_final_save_status(void) {
    const DiagSaveCounters *s = &diag_save;
    if (s->file_failures && s->unsaved_at_exit) return "FAILED: the newest save data could not be written to the file";
    if (s->unsaved_at_exit) return "UNSAVED: the game changed its save memory and the file was not updated";
    if (save_last_stage == DIAG_SAVE_NEVER_REQUESTED) return "the game did not save in this session";
    if (save_last_stage == DIAG_SAVE_VERIFIED) return "the newest save reached the file and was verified by read-back";
    if (save_last_stage < DIAG_SAVE_EEPROM_RECEIVED)
        return "the game started a save, but no write reached the save memory: please send the diagnostic report";
    if (save_last_stage < DIAG_SAVE_MEMORY_MODIFIED)
        return "a write reached the ARM7, but the save memory was not marked as changed and the file was not written";
    if (save_last_stage < DIAG_SAVE_FILE_WRITTEN) return "the save memory changed, but the file was not written yet";
    return "the file was written, but not verified";
}

static void section_save(Buf *b) {
    const DiagSaveCounters *s = &diag_save;
    bp(b, "SAVE\n");
    bp(b, "  Save operations:           %u\n", s->save_attempts);
    bp(b, "  Game save calls:           %u (write requests %u, refused %u, finished OK %u, with error %u)\n",
       s->game_calls, s->game_write_requests, s->game_write_refused, s->game_write_done_ok, s->game_write_done_failed);
    bp(b, "  Card requests:             %u (write %u)\n", s->card_requests, s->card_write_requests);
    bp(b, "  EEPROM writes:             %u, verifies %u (failed %u), reads %u\n", s->eeprom_writes, s->eeprom_verifies,
       s->eeprom_verify_failed, s->eeprom_reads);
    bp(b, "  Memory modifications:      %u (%u bytes changed, %u dirty pages)\n", s->memory_modifications,
       s->bytes_changed, s->dirty_pages);
    bp(b, "  File write attempts:       %u, successful %u, flushes %u, read-back verified %u, failures %u\n",
       s->file_write_attempts, s->file_write_ok, s->file_flushes, s->file_verifies_ok, s->file_failures);
    bp(b, "  Card replies held/woken:   %u/%u\n", s->held_replies, s->wakes);
    if (s->recoveries) bp(b, "  Recovered from .tmp:       %u\n", s->recoveries);
    if (s->final_crc_valid) bp(b, "  Final save checksum:       CRC-32 %08lx\n", (unsigned long)s->final_crc);
    bp(b, "  Save file:                 %s\n", s->has_file ? "yes" : "none (--no-save or not set)");
    bp(b, "  Final stage:               %s\n", diag_save_stage_name(save_last_stage));
    bp(b, "  Final status:              %s\n", diag_final_save_status());
}

static void section_battle(Buf *b) {
    const DiagBattleCounters *s = &diag_battle;
    bp(b, "BATTLE\n");
    bp(b, "  Battles started:           %u (init completed %u, cleanups %u)\n", s->battles, s->inits_ok, s->cleanups);
    bp(b, "  State changes:             %u\n", s->state_changes);
    bp(b, "  Frames in battle:          %llu\n", (unsigned long long)s->frames_in_battle);
    bp(b, "  Texture queue flushes:     %u, submits %u, queue full %u, jobs %u\n", s->tex_flushes, s->tex_submits,
       s->queue_full, s->jobs_queued);
    bp(b, "  Longest battle load:       %u ms\n", s->longest_load_ms);
    if (s->guard_fired)
        bp(b, "  !! TEXTURE GUARD FIRED:     %u time(s). Invalid texture transfers were SKIPPED (a texture may be\n"
              "     missing or stale) instead of crashing. This is containment, not a fix: see battle.log.\n",
           s->guard_fired);
    else
        bp(b, "  Texture guard:             did not fire\n");
}

static void section_hw(Buf *b) {
    const DiagHwCounters *s = &diag_hw;
    bp(b, "HARDWARE\n");
    bp(b, "  IPC words sent/received:   %llu/%llu (receive IRQs %llu, max queue depth %u, dropped %llu, unknown channel %llu)\n",
       (unsigned long long)s->ipc_sent, (unsigned long long)s->ipc_received, (unsigned long long)s->ipc_irq,
       s->ipc_max_depth, (unsigned long long)s->ipc_full_drops, (unsigned long long)s->ipc_unknown);
    bp(b, "  DMA transfers:             %llu (immediate %llu, VBlank %llu, HBlank %llu, display %llu, GX FIFO %llu, card %llu)\n",
       (unsigned long long)s->dma_transfers, (unsigned long long)s->dma_immediate, (unsigned long long)s->dma_vblank,
       (unsigned long long)s->dma_hblank, (unsigned long long)s->dma_display, (unsigned long long)s->dma_gxfifo,
       (unsigned long long)s->dma_card);
    bp(b, "  DMA end IRQs:              %llu; unsupported start modes %u; still enabled at exit %u\n",
       (unsigned long long)s->dma_end_irq, s->dma_unsupported, s->dma_never_completed);
    bp(b, "  IRQs raised/delivered:     %llu/%llu\n", (unsigned long long)s->irq_raised, (unsigned long long)s->irq_delivered);
    bp(b, "  IRQs latched while masked: %llu (delivered after re-enable %llu, acknowledged while masked %llu, VBlank %u)\n",
       (unsigned long long)s->irq_masked_latched, (unsigned long long)s->irq_late_delivered,
       (unsigned long long)s->irq_acked_while_masked, s->irq_vblank_while_masked);
    bp(b, "  VBlanks:                   %llu\n", (unsigned long long)s->vblanks);
    bp(b, "  Unmapped accesses:         %llu\n", (unsigned long long)s->unmapped);
}

static void section_gfx(Buf *b) {
    const DiagGfxCounters *s = &diag_gfx;
    bp(b, "GRAPHICS\n");
    bp(b, "  VRAM bank changes:         %llu\n", (unsigned long long)s->vram_bank_changes);
    bp(b, "  Display mode changes:      %llu\n", (unsigned long long)s->bg_mode_changes);
    bp(b, "  Texture transfers checked: %llu (suspicious %llu)\n", (unsigned long long)s->tex_transfers,
       (unsigned long long)s->tex_suspicious);
    bp(b, "  Frames rendered:           %llu (with layers the renderer cannot draw: %llu)\n",
       (unsigned long long)s->frames_rendered, (unsigned long long)s->render_missing);
}

static void section_audio(Buf *b) {
    const DiagAudioCounters *s = &diag_audio;
    bp(b, "AUDIO\n");
    bp(b, "  Command lists/commands:    %llu/%llu (invalid %llu)\n", (unsigned long long)s->command_lists,
       (unsigned long long)s->commands, (unsigned long long)s->invalid_commands);
    bp(b, "  Sequences started/stopped: %llu/%llu\n", (unsigned long long)s->seq_starts, (unsigned long long)s->seq_stops);
    bp(b, "  Channels started/stopped:  %llu/%llu (most at once %u)\n", (unsigned long long)s->channel_starts,
       (unsigned long long)s->channel_stops, s->max_active_channels);
    bp(b, "  Alarms:                    %llu\n", (unsigned long long)s->alarms);
    bp(b, "  Underruns/overruns:        %llu/%llu\n", (unsigned long long)s->underruns, (unsigned long long)s->overruns);
}

static void section_perf(Buf *b) {
    const DiagPerfCounters *s = &diag_perf;
    bp(b, "PERFORMANCE\n");
    bp(b, "  Frames timed:              %llu\n", (unsigned long long)s->frames);
    bp(b, "  Average/max frame time:    %.2f ms / %.2f ms\n", s->frames ? s->frame_ms_sum / (double)s->frames : 0.0,
       s->frame_ms_max);
    bp(b, "  Frames over 16.7 ms:       %llu (1 ms tolerance)\n", (unsigned long long)s->frames_over_16ms);
    bp(b, "  Frames over 33.3 ms:       %llu (1 ms tolerance)\n", (unsigned long long)s->frames_over_33ms);
    bp(b, "  ROM/data load:             %.1f ms; runtime init %.1f ms; save load %.1f ms; slowest save write %.1f ms\n",
       s->rom_load_ms, s->init_ms, s->save_load_ms, s->save_write_ms_max);
    bp(b, "  Slow operations:           %llu (threshold %.0f ms)\n", (unsigned long long)s->slow_ops, slow_threshold_ms);
    int order[SLOW_MAX], n = 0;
    for (int i = 0; i < SLOW_MAX; i++) if (slow[i].name[0]) order[n++] = i;
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && slow[order[j]].ms > slow[order[j - 1]].ms; j--) {
            int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
        }
    for (int i = 0; i < n && i < 5; i++) bp(b, "  Slowest #%d:                %s %.1f ms\n", i + 1, slow[order[i]].name, slow[order[i]].ms);
}

static unsigned total_warnings(void) {
    unsigned n = 0;
    for (int i = 0; i < DIAG_FILE_COUNT; i++) n += (unsigned)(files[i].warnings + files[i].errors);
    return n;
}

static void build_summary(Buf *b) {
    uint64_t us = diag_elapsed_us();
    unsigned s = (unsigned)(us / 1000000u);
    bp(b, "BISR DIAGNOSTIC SUMMARY\n=======================\n");
    bp(b, "Version:   %s (build format %s)\n", version, build_format);
    bp(b, "Session:   %s, started %s (UTC)\n", session_id, start_utc);
    bp(b, "Log level: %s\n", diag_level_name(diag_level()));
    bp(b, "Game:      %s\n", game);
    bp(b, "Region:    %s\n", region);
    bp(b, "Duration:  %02u:%02u:%02u\n", s / 3600, s / 60 % 60, s % 60);
    bp(b, "Exit:      %s\n", exit_text);
    bp(b, "Events:    %llu (suppressed repeats %llu)\n\n", (unsigned long long)seq, (unsigned long long)suppressed);
    section_save(b); bp(b, "\n");
    section_battle(b); bp(b, "\n");
    section_hw(b); bp(b, "\n");
    section_gfx(b); bp(b, "\n");
    section_audio(b); bp(b, "\n");
    section_perf(b); bp(b, "\n");
    bp(b, "WARNINGS\n");
    if (!nwarns) bp(b, "  none\n");
    for (unsigned i = 0; i < nwarns; i++) bp(b, "  - %s%s\n", warns[i].text, warns[i].count > 1 ? " (repeated)" : "");
    if (warns_dropped) bp(b, "  ... %u more\n", warns_dropped);
    for (int i = 0; i < DIAG_FILE_COUNT; i++)
        if (files[i].dropped) bp(b, "  - %s reached its size limit: %llu events not written\n", file_names[i],
                                 (unsigned long long)files[i].dropped);
    bp(b, "\nFINAL STATUS\n");
    if (crashed_once) bp(b, "  CRASH: see crash_report.log\n");
    else if (hang_reported) bp(b, "  NOT RESPONDING was detected: see diagnostic_snapshot.log\n");
    else if (diag_battle.guard_fired || diag_save.unsaved_at_exit || diag_save.file_failures)
        bp(b, "  PROBLEMS DETECTED: see the sections marked above\n");
    else if (total_warnings()) bp(b, "  %u warning(s) or error(s) were logged\n", total_warnings());
    else bp(b, "  No problems were detected (this alone does not prove that everything worked)\n");
    bp(b, "  Save: %s\n", diag_final_save_status());
}

int diag_write_summary(const char *path) {
    static char text[16384];
    Buf b = { text, sizeof text, 0 };
    text[0] = 0;
    build_summary(&b);
    diag_privacy_filter(text, sizeof text);
    char p[1200];
    if (!path) { if (!dir[0]) return 0; path_in_dir(p, sizeof p, "diagnostic_summary.txt"); path = p; }
    FILE *f = bisr_fopen(path, "wb");
    if (!f) return 0;
    fputs(text, f);
    int ok = fclose(f) == 0;
    return ok;
}

static void write_footer(DiagFile fi) {
    LogFile *lf = &files[fi];
    FILE *f = lf->to_stderr ? stderr : lf->f;
    if (!f) return;
    static char text[8192];
    Buf b = { text, sizeof text, 0 };
    text[0] = 0;
    switch (fi) {
    case DIAG_FILE_SAVE: section_save(&b); break;
    case DIAG_FILE_BATTLE: section_battle(&b); break;
    case DIAG_FILE_HARDWARE: section_hw(&b); break;
    case DIAG_FILE_GRAPHICS: section_gfx(&b); break;
    case DIAG_FILE_AUDIO: section_audio(&b); break;
    case DIAG_FILE_PERF: section_perf(&b); break;
    default: break;
    }
    fprintf(f, "# ==== end of %s: %llu events, %llu warnings, %llu errors, %llu dropped (size limit); exit: %s\n",
            file_names[fi], (unsigned long long)lf->events, (unsigned long long)lf->warnings,
            (unsigned long long)lf->errors, (unsigned long long)lf->dropped, exit_text);
    if (b.len) {
        for (char *line = text; *line;) {
            char *nl = strchr(line, '\n');
            if (!nl) break;
            fprintf(f, "# %.*s\n", (int)(nl - line), line);
            line = nl + 1;
        }
    }
    fflush(f);
}

void diag_shutdown(const char *exit_reason) {
    if (!inited || shut_down) return;
    diag_stop_watchdog();
    exit_text = exit_reason ? exit_reason : "normal exit";
    if (save_op_open) diag_save_op_end(0, "session ended before the save was verified");
    if (battle_open) diag_battle_end("session ended during the battle");
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_SYSTEM, DIAG_SEV_INFO, "DIAG_END", "exit=\"%s\" events=%llu",
               exit_text, (unsigned long long)seq);
    mtx_lock(&mtx);
    for (int i = 0; i < DIAG_FILE_COUNT; i++) write_footer((DiagFile)i);
    diag_write_summary(NULL);
    for (int i = 0; i < DIAG_FILE_COUNT; i++) {
        if (files[i].f) { fclose(files[i].f); files[i].f = NULL; }
    }
    shut_down = 1;
    mtx_unlock(&mtx);
}

/* ---------------------------------------------------------------- crash and snapshot reports */

static void json_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; s && *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') { fputc('\\', f); fputc(ch, f); }
        else if (ch < 0x20) fprintf(f, "\\u%04x", ch);
        else fputc(ch, f);
    }
    fputc('"', f);
}

static void report_text(FILE *f, const char *kind, const char *what, const char *cpu, const char *state) {
    fprintf(f, "BISR %s\n", kind);
    fprintf(f, "Version %s (build format %s), session %s, log level %s, game %s, region %s\n", version, build_format,
            session_id, diag_level_name(diag_level()), game, region);
    fprintf(f, "What: %s\n", what);
    fprintf(f, "Elapsed: %.3f s, events so far %llu\n", (double)diag_elapsed_us() / 1e6, (unsigned long long)seq);
    fprintf(f, "CPU (ARM9): %s\n", cpu);
    fprintf(f, "Game state: %s\n", state);
    fprintf(f, "Battle: %s", battle_open ? "" : "not in battle\n");
    if (battle_open) fprintf(f, "B%04u\n", battle_open);
    fprintf(f, "Save operation: ");
    if (save_op_open) fprintf(f, "S%04u at stage %s\n", save_op_open, diag_save_stage_name(save_op_stage));
    else fprintf(f, "none open (last stage %s)\n", diag_save_stage_name(save_last_stage));
    fprintf(f, "Last subsystem: %s, last event: %s\n", diag_sub_name(last_sub), last_event);
    fprintf(f, "Pending: card reply held %s, unsaved save data %s, IPC sent/received %llu/%llu, IRQs latched %llu\n",
            diag_save.held_replies > diag_save.wakes ? "yes" : "no", diag_save.unsaved_at_exit ? "yes" : "unknown",
            (unsigned long long)diag_hw.ipc_sent, (unsigned long long)diag_hw.ipc_received,
            (unsigned long long)diag_hw.irq_masked_latched);
    fprintf(f, "Unmapped memory accesses: %llu\n", (unsigned long long)diag_hw.unmapped);
    fprintf(f, "\nLast %u events (oldest first):\n", hist_count);
    for (unsigned i = 0; i < hist_count; i++) fprintf(f, "%s\n", diag_history_line(i));
}

static void report_json(FILE *f, const char *kind, const char *what, const char *cpu, const char *state) {
    fprintf(f, "{\n  \"kind\": "); json_str(f, kind);
    fprintf(f, ",\n  \"version\": "); json_str(f, version);
    fprintf(f, ",\n  \"build_format\": "); json_str(f, build_format);
    fprintf(f, ",\n  \"session\": "); json_str(f, session_id);
    fprintf(f, ",\n  \"log_level\": "); json_str(f, diag_level_name(diag_level()));
    fprintf(f, ",\n  \"game\": "); json_str(f, game);
    fprintf(f, ",\n  \"region\": "); json_str(f, region);
    fprintf(f, ",\n  \"what\": "); json_str(f, what);
    fprintf(f, ",\n  \"elapsed_us\": %llu", (unsigned long long)diag_elapsed_us());
    fprintf(f, ",\n  \"cpu\": \"ARM9\",\n  \"registers\": "); json_str(f, cpu);
    fprintf(f, ",\n  \"game_state\": "); json_str(f, state);
    fprintf(f, ",\n  \"battle_id\": %u", battle_open);
    fprintf(f, ",\n  \"save_op_id\": %u", save_op_open);
    fprintf(f, ",\n  \"save_stage\": "); json_str(f, diag_save_stage_name(save_op_open ? save_op_stage : save_last_stage));
    fprintf(f, ",\n  \"last_subsystem\": "); json_str(f, diag_sub_name(last_sub));
    fprintf(f, ",\n  \"last_event\": "); json_str(f, last_event);
    fprintf(f, ",\n  \"unmapped_accesses\": %llu", (unsigned long long)diag_hw.unmapped);
    fprintf(f, ",\n  \"history\": [");
    for (unsigned i = 0; i < hist_count; i++) {
        fprintf(f, "%s\n    ", i ? "," : "");
        json_str(f, diag_history_line(i));
    }
    fprintf(f, "\n  ]\n}\n");
}

static void collect(char *cpu, unsigned cs, char *state, unsigned ss) {
    snprintf(cpu, cs, "not available");
    snprintf(state, ss, "not available");
    if (cpu_fn) cpu_fn(cpu, cs);
    if (state_fn) state_fn(state, ss);
    diag_privacy_filter(state, ss);
}

void diag_crash(const char *what) {
    if (crashed_once++) return;
    ensure_mutex();
    int locked = mtx_trylock(&mtx);   /* never wait in a crash */
    char cpu[300], state[300], w[200];
    collect(cpu, sizeof cpu, state, sizeof state);
    snprintf(w, sizeof w, "%s", what ? what : "?");
    diag_privacy_filter(w, sizeof w);
    if (locked) mtx_unlock(&mtx);
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_SYSTEM, DIAG_SEV_CRITICAL, "CRASH", "what=\"%s\" %s", w, cpu);
    locked = mtx_trylock(&mtx);
    if (dir[0]) {
        char p[1200];
        path_in_dir(p, sizeof p, "crash_report.log");
        FILE *f = bisr_fopen(p, "wb");
        if (f) { report_text(f, "CRASH REPORT", w, cpu, state); fclose(f); }
        path_in_dir(p, sizeof p, "crash_report.json");
        f = bisr_fopen(p, "wb");
        if (f) { report_json(f, "crash", w, cpu, state); fclose(f); }
        fprintf(stderr, "BISR CRASH: crash_report.log and crash_report.json written to the log folder\n");
    } else {
        report_text(stderr, "CRASH REPORT", w, cpu, state);
    }
    for (int i = 0; i < DIAG_FILE_COUNT; i++) if (files[i].f) fflush(files[i].f);
    if (locked) mtx_unlock(&mtx);
    exit_text = "CRASH";
    diag_shutdown("CRASH");
}

int diag_snapshot(const char *why) {
    if (!dir[0]) return 0;
    ensure_mutex();
    /* wait a little for the lock, but never for ever: the game may be stuck holding it */
    int locked = 0;
    for (int i = 0; i < 40 && !(locked = mtx_trylock(&mtx)); i++) bisr_sleep_ms(25);
    char cpu[300], state[300], w[200];
    collect(cpu, sizeof cpu, state, sizeof state);
    snprintf(w, sizeof w, "%s", why ? why : "requested");
    char p[1200];
    path_in_dir(p, sizeof p, "diagnostic_snapshot.log");
    FILE *f = bisr_fopen(p, "wb");
    if (f) {
        report_text(f, "DIAGNOSTIC SNAPSHOT (the game kept running)", w, cpu, state);
        fprintf(f, "\n");
        static char text[16384];
        Buf b = { text, sizeof text, 0 };
        text[0] = 0;
        build_summary(&b);
        diag_privacy_filter(text, sizeof text);
        fputs(text, f);
        if (snapshot_extra) { fprintf(f, "\n"); snapshot_extra(f); }   /* BISR 0.3.3: code trail */
        fclose(f);
    }
    for (int i = 0; i < DIAG_FILE_COUNT; i++) if (files[i].f) fflush(files[i].f);
    if (locked) mtx_unlock(&mtx);
    diag_event(DIAG_NORMAL, DIAG_CPU_SYSTEM, DIAG_SUB_SYSTEM, DIAG_SEV_WARN, "DIAGNOSTIC_SNAPSHOT",
               "reason=\"%s\" written=%s", w, f ? "yes" : "no");
    return f != NULL;
}

void diag_poll_snapshot_request(void) {
    if (!dir[0] || shut_down) return;
    char p[1200];
    path_in_dir(p, sizeof p, DIAG_SNAPSHOT_REQUEST);
    if (!file_exists(p)) return;
    bisr_remove(p);
    diag_snapshot("requested (BISR.exe --diagnostic-snapshot or hotkey)");
}

/* ---------------------------------------------------------------- watchdog (hangs) */

static volatile uint64_t heartbeat_us;
static volatile int watchdog_run;
static unsigned hang_seconds;

void diag_heartbeat(void) { heartbeat_us = diag_now_us(); }

static void watchdog_tick(void) {
    diag_poll_snapshot_request();
    uint64_t hb = heartbeat_us;
    if (hang_seconds && hb && !hang_reported && diag_now_us() - hb > (uint64_t)hang_seconds * 1000000u) {
        hang_reported = 1;
        char why[96];
        snprintf(why, sizeof why, "NOT_RESPONDING: no frame for %u seconds", hang_seconds);
        diag_warning("The game stopped producing frames (not responding); a snapshot was written");
        diag_snapshot(why);
    }
    if (hang_reported && hb && diag_now_us() - hb < 1000000u) hang_reported = 2;   /* recovered: keep the note */
}

#ifdef _WIN32
static unsigned __stdcall watchdog_main(void *arg) {
    (void)arg;
    while (watchdog_run) { Sleep(500); if (watchdog_run) watchdog_tick(); }
    return 0;
}
static HANDLE watchdog_thread;
#else
static void *watchdog_main(void *arg) {
    (void)arg;
    while (watchdog_run) { bisr_sleep_ms(500); if (watchdog_run) watchdog_tick(); }
    return NULL;
}
static pthread_t watchdog_thread;
static int watchdog_started;
#endif

void diag_start_watchdog(unsigned seconds) {
    if (watchdog_run || !dir[0]) return;
    hang_seconds = seconds;
    watchdog_run = 1;
#ifdef _WIN32
    watchdog_thread = (HANDLE)_beginthreadex(NULL, 0, watchdog_main, NULL, 0, NULL);
    if (!watchdog_thread) watchdog_run = 0;
#else
    watchdog_started = pthread_create(&watchdog_thread, NULL, watchdog_main, NULL) == 0;
    if (!watchdog_started) watchdog_run = 0;
#endif
}

void diag_stop_watchdog(void) {
    if (!watchdog_run) return;
    watchdog_run = 0;
#ifdef _WIN32
    if (watchdog_thread) { WaitForSingleObject(watchdog_thread, 2000); CloseHandle(watchdog_thread); watchdog_thread = NULL; }
#else
    if (watchdog_started) { pthread_join(watchdog_thread, NULL); watchdog_started = 0; }
#endif
}
