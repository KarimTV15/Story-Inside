/* BISR 0.2.10: trace of the game's save functions (save_trace.c) */
#pragma once

typedef struct {
    unsigned init, read_calls, read_refused, read_failed;
    unsigned write_calls, write_started, write_refused, write_done_ok, write_done_failed;
    unsigned lock_failed, waits, wait_failed, status_polls, slot_writes, commits;
} SaveTraceCounts;

const SaveTraceCounts *save_trace_counts(void);
/* Prints the save summary (game calls, card commands, file) and where the chain stopped. */
void save_trace_summary(void);
/* The last line of the summary: where the chain game -> card -> file stopped */
const char *save_trace_verdict(void);

/* The wrappers named in hle.txt (called by the generated rc_func_... in place of the original) */
struct CPU;
void hle_save_backupInit(struct CPU *c);
void hle_save_backupRead(struct CPU *c);
void hle_save_readDone(struct CPU *c);
void hle_save_backupWrite(struct CPU *c);
void hle_save_writeDone(struct CPU *c);
void hle_save_lockBackup(struct CPU *c);
void hle_save_backupWait(struct CPU *c);
void hle_save_getStatus(struct CPU *c);
void hle_save_writePrimary(struct CPU *c);
void hle_save_writeBackup(struct CPU *c);
void hle_save_commitSave(struct CPU *c);
/* BISR 0.3.3: the way to the save screen (game mode change, field exit, save screen constructors) */
void hle_flow_mode_change(struct CPU *c);
void hle_flow_field_exit_a(struct CPU *c);
void hle_flow_field_exit_b(struct CPU *c);
void hle_flow_save_screen9(struct CPU *c);
void hle_flow_save_screen10(struct CPU *c);
