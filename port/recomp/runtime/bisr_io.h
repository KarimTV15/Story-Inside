/* BISR: file helpers for the runtime.
 *
 * Paths are UTF-8 everywhere. On Windows the C runtime's fopen/argv use the ANSI code page,
 * so a ROM, save or install folder whose path has characters outside it (for example a
 * Cyrillic or Japanese user name) could not be opened. These helpers use the wide-character
 * Windows APIs instead. On other systems they are thin wrappers. */
#pragma once
#include <stddef.h>
#include <stdio.h>

/* Windows: replaces argc/argv with UTF-8 copies of the real (wide) command line.
 * Elsewhere: no change. Call first thing in main(). */
void bisr_utf8_args(int *argc, char ***argv);

FILE *bisr_fopen(const char *path, const char *mode);
int bisr_mkdir(const char *path);   /* 0 = created or already there */
void bisr_remove(const char *path);
int bisr_rename_replace(const char *from, const char *to);   /* BISR 0.3.2: 1 = renamed (target replaced) */

/* Writes the file completely to "<path>.tmp", flushes it to disk and then replaces <path>
 * in one step (rename / MoveFileEx). After a crash or power loss the file is either the
 * old or the new version, never a truncated one. 1 = ok. */
int bisr_write_file_atomic(const char *path, const void *data, size_t size);

/* Reads up to max bytes. If <path> is missing but a complete "<path>.tmp" of exactly
 * expect bytes exists (crash between writing and replacing on the very first save),
 * that one is used. Returns the number of bytes read, or -1 if there is no file. */
long bisr_read_file(const char *path, void *buf, size_t max, size_t expect);

/* BISR 0.3.2: called for every step of bisr_write_file_atomic ("create_temp", "write", "flush",
 * "close", "atomic_replace") and when bisr_read_file recovers a temp file ("recovered_tmp");
 * error = the OS error text when ok is 0. NULL = no observer. */
typedef void (*BisrIoObserver)(const char *step, int ok, unsigned long long bytes, const char *error);
void bisr_set_io_observer(BisrIoObserver fn);

/* BISR 0.2.9: text of the last failure of the functions above ("replacing the save file:
 * Windows error 32 (...)"); bisr_set_error replaces it. */
const char *bisr_last_error(void);
void bisr_set_error(const char *text);
void bisr_sleep_ms(unsigned ms);
/* Windows: how long a replace blocked by another program is retried (default 1000 ms) */
void bisr_set_replace_patience_ms(unsigned ms);

/* BISR 0.3.0: on a crash (Windows exception, POSIX signal) print "BISR CRASH: ..." to stderr,
 * call report (last functions, save) and on Windows write a minidump into %BISR_CRASH_DIR%. */
void bisr_install_crash_handler(void (*report)(const char *what));
