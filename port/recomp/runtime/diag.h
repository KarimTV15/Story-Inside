/* BISR 0.3.2: structured diagnostics (diag.c, docs/DIAGNOSTICS.md).
 *
 * One event = one line, the same format in every file:
 *   [000012.384921][SEQ:00001284][T:03][ARM7][EEPROM][INFO] EEPROM_WRITE_BEGIN address=0x0120 length=32 page=9 save_op=S0002
 *   elapsed seconds since start (monotonic, microseconds), global sequence number, DS thread
 *   ("--" none, "aux" another host thread), CPU, subsystem, severity, stable event name, key=value args.
 * Levels: NORMAL (default; warnings, errors, milestones), DETAILED (state transitions, every save
 * step), TRACE (individual commands; narrow and expensive). Chosen with --log-level or BIS_LOG_LEVEL.
 * Files in the log directory: game.log (or stderr when the launcher redirects it there), save.log,
 * battle.log, hardware.log, graphics.log, audio.log, performance.log, and at exit or on a crash
 * diagnostic_summary.txt, crash_report.log, crash_report.json. Independent of the recompiled game:
 * unit-tested in port/recomp/test/test_diag.c. */
#pragma once
#include <stdarg.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* the runtime's version; kept equal to the launcher's kVersion/kBuildFormat (checked by test_rom_check.py) */
#define BISR_RUNTIME_VERSION "0.3.3-preview"
#define BISR_RUNTIME_BUILD_FORMAT "15"

typedef enum { DIAG_NORMAL = 0, DIAG_DETAILED = 1, DIAG_TRACE = 2 } DiagLevel;
typedef enum { DIAG_SEV_TRACE, DIAG_SEV_DEBUG, DIAG_SEV_INFO, DIAG_SEV_WARN, DIAG_SEV_ERROR, DIAG_SEV_CRITICAL } DiagSev;
typedef enum { DIAG_CPU_SYSTEM, DIAG_CPU_ARM9, DIAG_CPU_ARM7 } DiagCpu;
typedef enum {
    DIAG_SUB_GAME, DIAG_SUB_SYSTEM,
    DIAG_SUB_SAVE, DIAG_SUB_CARD, DIAG_SUB_EEPROM, DIAG_SUB_SAVEMEM, DIAG_SUB_PERSIST, DIAG_SUB_SAVETHREAD,
    DIAG_SUB_BATTLE,
    DIAG_SUB_CPU, DIAG_SUB_MEM, DIAG_SUB_IPC, DIAG_SUB_DMA, DIAG_SUB_IRQ,
    DIAG_SUB_GFX, DIAG_SUB_VRAM, DIAG_SUB_OAM, DIAG_SUB_TEX,
    DIAG_SUB_AUDIO, DIAG_SUB_PERF,
    DIAG_SUB_COUNT
} DiagSub;
typedef enum {
    DIAG_FILE_GAME, DIAG_FILE_SAVE, DIAG_FILE_BATTLE, DIAG_FILE_HARDWARE, DIAG_FILE_GRAPHICS,
    DIAG_FILE_AUDIO, DIAG_FILE_PERF, DIAG_FILE_COUNT
} DiagFile;

/* The stages of one save, in order. The final status names the highest stage the newest save
 * reached. SAVE_VERIFIED only after the file was read back and compared byte for byte. */
typedef enum {
    DIAG_SAVE_NEVER_REQUESTED = 0,   /* GAME_NEVER_REQUESTED_SAVE */
    DIAG_SAVE_GAME_CALLED,           /* GAME_SAVE_FUNCTION_CALLED */
    DIAG_SAVE_CARD_REQUESTED,        /* CARD_WRITE_REQUESTED */
    DIAG_SAVE_EEPROM_RECEIVED,       /* EEPROM_WRITE_RECEIVED */
    DIAG_SAVE_EEPROM_COMPLETED,      /* EEPROM_WRITE_COMPLETED */
    DIAG_SAVE_MEMORY_MODIFIED,       /* SAVE_MEMORY_MODIFIED */
    DIAG_SAVE_FILE_WRITTEN,          /* FILE_WRITE_COMPLETED */
    DIAG_SAVE_FILE_FLUSHED,          /* FILE_FLUSH_COMPLETED */
    DIAG_SAVE_VERIFIED,              /* SAVE_VERIFIED */
    DIAG_SAVE_STAGE_COUNT
} DiagSaveStage;

typedef struct {
    const char *log_dir;        /* NULL: no files (events only to the history and, if set, stderr) */
    DiagLevel level;
    const char *version, *build_format, *game, *region, *settings;   /* header lines (may be NULL) */
    int game_log_is_stderr;     /* the launcher writes stderr to logs/game.log: GAME events go there */
    uint64_t max_file_bytes;    /* per file; 0 = 16 MiB */
    int echo_stderr;            /* also copy WARN+ events of every file to stderr */
} DiagConfig;

/* ---- life cycle */
int diag_init(const DiagConfig *cfg);   /* 1 = files open (or no log_dir); safe to call once */
void diag_shutdown(const char *exit_reason);   /* summaries, footers, flush; idempotent */
int diag_active(void);
DiagLevel diag_level(void);
int diag_parse_level(const char *s, DiagLevel *out);   /* "normal"/"detailed"/"trace" (case-insensitive), "0".."2" */
const char *diag_level_name(DiagLevel l);
extern volatile int diag_level_now;   /* fast check for hot paths */
#define DIAG_ON(lvl) (diag_level_now >= (int)(lvl))

/* Context for the thread field: returns the DS thread id (or -1). Set by the runtime. */
void diag_set_thread_provider(int (*fn)(void));
/* Short text of the game state for crash reports (frame, function, overlay ...). */
/* BISR 0.3.3: extra text at the end of diagnostic_snapshot.log (the game's code trail) */
#include <stdio.h>
void diag_set_snapshot_extra(void (*fn)(FILE *));
void diag_set_state_provider(void (*fn)(char *buf, unsigned size));
/* CPU snapshot for crash reports and suspicious events ("pc=0x... sp=... lr=... cpsr=..."). */
void diag_set_cpu_provider(void (*fn)(char *buf, unsigned size));

/* ---- events. A NORMAL-level event or any WARN+ event is always written. */
void diag_event(DiagLevel min_level, DiagCpu cpu, DiagSub sub, DiagSev sev, const char *name, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 6, 7)))
#endif
    ;
void diag_eventv(DiagLevel min_level, DiagCpu cpu, DiagSub sub, DiagSev sev, const char *name, const char *fmt, va_list ap);
/* At most n times per call site (counts the rest as suppressed). */
#define DIAG_LIMITED(n, ...) do { static unsigned diag_l_; if (diag_l_ < (n)) { diag_l_++; diag_event(__VA_ARGS__); } \
                                  else diag_note_suppressed(); } while (0)
void diag_note_suppressed(void);
/* The CPU snapshot (cpu provider) as an event, after a suspicious one */
void diag_cpu_snapshot(DiagCpu cpu, DiagSub sub, const char *why);

const char *diag_sub_name(DiagSub s);
const char *diag_sev_name(DiagSev s);
const char *diag_cpu_name(DiagCpu c);
DiagFile diag_file_of(DiagSub s);
const char *diag_file_name(DiagFile f);
uint64_t diag_seq(void);              /* last sequence number given out */
uint64_t diag_elapsed_us(void);

/* ---- correlation */
uint32_t diag_save_op_begin(const char *trigger);   /* opens a save operation (or returns the open one) */
uint32_t diag_save_op_current(void);                /* 0 = none */
void diag_save_stage(DiagSaveStage s);               /* the open operation reached s (opens one if needed) */
void diag_save_op_end(int ok, const char *why);
DiagSaveStage diag_save_final_stage(void);            /* stage of the newest operation */
const char *diag_save_stage_name(DiagSaveStage s);
uint32_t diag_battle_begin(const char *from);         /* new BATTLE_ID */
uint32_t diag_battle_current(void);                    /* 0 = not in battle */
void diag_battle_end(const char *how);

/* ---- counters (filled by the hooks; read by the summary) */
typedef struct {
    unsigned save_attempts, game_calls, game_write_requests, game_write_refused, game_write_done_ok,
        game_write_done_failed, card_requests, card_write_requests, eeprom_writes, eeprom_verifies,
        eeprom_verify_failed, eeprom_reads, memory_modifications, bytes_changed, dirty_pages,
        file_write_attempts, file_write_ok, file_flushes, file_verifies_ok, file_failures, recoveries,
        held_replies, wakes;
    uint32_t final_crc;
    int has_file, final_crc_valid, unsaved_at_exit;
} DiagSaveCounters;
typedef struct {
    unsigned battles, inits_ok, cleanups, state_changes, guard_fired, tex_flushes, tex_submits,
        queue_full, jobs_queued;
    uint64_t frames_in_battle;
    unsigned longest_load_ms;
} DiagBattleCounters;
typedef struct {
    uint64_t ipc_sent, ipc_received, ipc_irq, dma_transfers, dma_immediate, dma_vblank, dma_hblank,
        dma_display, dma_gxfifo, dma_card, dma_end_irq, irq_raised, irq_delivered, irq_masked_latched,
        irq_late_delivered, irq_acked_while_masked, vblanks, unmapped, ipc_full_drops, ipc_unknown;
    unsigned dma_unsupported, ipc_max_depth, dma_never_completed, irq_vblank_while_masked;
} DiagHwCounters;
typedef struct {
    uint64_t vram_bank_changes, oam_frames, bg_mode_changes, tex_transfers, tex_suspicious, frames_rendered,
        render_missing;
} DiagGfxCounters;
typedef struct {
    uint64_t command_lists, commands, invalid_commands, channel_starts, channel_stops, seq_starts,
        seq_stops, underruns, overruns, alarms, captures;
    unsigned max_active_channels;
} DiagAudioCounters;
typedef struct {
    uint64_t frames, frames_over_16ms, frames_over_33ms, slow_ops;
    double frame_ms_sum, frame_ms_max;
    double rom_load_ms, init_ms, audio_init_ms, render_init_ms, save_load_ms, save_write_ms_max;
} DiagPerfCounters;
extern DiagSaveCounters diag_save;
extern DiagBattleCounters diag_battle;
extern DiagHwCounters diag_hw;
extern DiagGfxCounters diag_gfx;
extern DiagAudioCounters diag_audio;
extern DiagPerfCounters diag_perf;

/* ---- performance */
uint64_t diag_now_us(void);
void diag_frame_time(double ms);   /* once per shown frame */
/* An operation that took ms: kept in the "slowest" list, logged if over the threshold. */
void diag_timed_op(const char *name, double ms);
void diag_set_slow_threshold_ms(double ms);   /* default 100 ms (BIS_SLOW_MS) */

/* ---- warnings for the summary (deduplicated by text) */
void diag_warning(const char *text);

/* ---- crash and hang reports */
void diag_crash(const char *what);               /* crash_report.log/.json; called from the crash handler */
int diag_snapshot(const char *why);              /* diagnostic snapshot on request (hang); 1 = written */
unsigned diag_history_count(void);                /* events in the history (<= DIAG_HISTORY) */
const char *diag_history_line(unsigned i);       /* 0 = oldest */
#define DIAG_HISTORY 2000
/* A file that, when it appears in the log directory, asks for a snapshot (BISR.exe --diagnostic-snapshot) */
#define DIAG_SNAPSHOT_REQUEST "snapshot.request"
void diag_poll_snapshot_request(void);            /* cheap; call about once per second */
/* A host thread that answers snapshot requests and writes a snapshot by itself when no frame
 * came for `seconds` (0 = only requests). diag_heartbeat() once per frame. */
void diag_start_watchdog(unsigned seconds);
void diag_stop_watchdog(void);
void diag_heartbeat(void);

/* ---- summary (also written by diag_shutdown) */
int diag_write_summary(const char *path);
const char *diag_final_save_status(void);   /* one sentence for the launcher */

/* ---- privacy: replaces the user's home folder and user name in text with <HOME>/<USER> */
void diag_privacy_filter(char *text, unsigned size);
void diag_set_privacy_words(const char *home, const char *user);   /* tests; normally from the environment */

#ifdef __cplusplus
}
#endif
