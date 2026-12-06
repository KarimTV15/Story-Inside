/* BISR: UTF-8 file paths and crash-safe file replacement (see bisr_io.h). */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE   /* BISR 0.3.0: sigaltstack, SA_ONSTACK (crash report) */
#endif
#include "bisr_io.h"

#include <stdlib.h>
#include <string.h>

/* BISR 0.2.9: why the last file operation failed (shown in the log, the window and BISR.exe) */
static char last_error[256] = "no error";
static unsigned replace_patience_ms = 1000;
void bisr_set_replace_patience_ms(unsigned ms) { replace_patience_ms = ms; }
void bisr_set_error(const char *text) { snprintf(last_error, sizeof last_error, "%s", text); }
const char *bisr_last_error(void) { return last_error; }

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <io.h>
#include <direct.h>

static wchar_t *widen(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) { free(w); w = NULL; }
    return w;
}

static char *narrow(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *s = malloc((size_t)n);
    if (s && WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL) <= 0) { free(s); s = NULL; }
    return s;
}

void bisr_utf8_args(int *argc, char ***argv) {
    int n = 0;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!wargv || n <= 0) return;
    char **out = calloc((size_t)n + 1, sizeof *out);   /* kept for the whole run */
    if (!out) { LocalFree(wargv); return; }
    for (int i = 0; i < n; i++) {
        out[i] = narrow(wargv[i]);
        if (!out[i]) { LocalFree(wargv); return; }   /* keep the CRT's argv */
    }
    LocalFree(wargv);
    *argc = n;
    *argv = out;
}

FILE *bisr_fopen(const char *path, const char *mode) {
    wchar_t *wp = widen(path), *wm = widen(mode);
    FILE *f = wp && wm ? _wfopen(wp, wm) : NULL;
    free(wp);
    free(wm);
    return f;
}

int bisr_mkdir(const char *path) {
    wchar_t *wp = widen(path);
    if (!wp) return -1;
    int r = CreateDirectoryW(wp, NULL) || GetLastError() == ERROR_ALREADY_EXISTS ? 0 : -1;
    free(wp);
    return r;
}

static void set_win_error(const char *what, DWORD code) {
    char msg[200] = "";
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, msg, sizeof msg, NULL);
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r' || msg[n - 1] == ' ' || msg[n - 1] == '.')) msg[--n] = 0;
    snprintf(last_error, sizeof last_error, "%s: Windows error %lu (%s)", what, (unsigned long)code, msg);
}

/* BISR 0.2.9: a virus scanner, search indexer or backup/sync program can keep the save open
 * for a moment; MoveFileEx then fails with "sharing violation" / "access denied". Retried for
 * about a second before the write counts as failed (the caller keeps the data and tries again). */
static int replace_file(const char *from, const char *to) {
    wchar_t *wf = widen(from), *wt = widen(to);
    int ok = 0;
    if (wf && wt) {
        for (unsigned waited = 0; !ok; waited += 50) {
            ok = MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
            if (!ok) {
                DWORD e = GetLastError();
                set_win_error("replacing the save file", e);
                if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION) break;
                if (waited >= replace_patience_ms) break;
                Sleep(50);
            }
        }
    } else {
        bisr_set_error("path is not valid UTF-8");
    }
    free(wf);
    free(wt);
    return ok;
}

static int flush_to_disk(FILE *f) { return _commit(_fileno(f)) == 0; }
static void set_errno_error(const char *what) { set_win_error(what, GetLastError()); }
void bisr_sleep_ms(unsigned ms) { Sleep(ms); }

void bisr_remove(const char *path) {
    wchar_t *wp = widen(path);
    if (wp) _wremove(wp);
    free(wp);
}

/* BISR 0.3.2: log rotation (diag.c) */
int bisr_rename_replace(const char *from, const char *to) {
    wchar_t *wf = widen(from), *wt = widen(to);
    int ok = wf && wt && MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING) != 0;
    free(wf);
    free(wt);
    return ok;
}
#else
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

void bisr_utf8_args(int *argc, char ***argv) { (void)argc; (void)argv; }
FILE *bisr_fopen(const char *path, const char *mode) { return fopen(path, mode); }
int bisr_mkdir(const char *path) { return mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -1; }
#include <time.h>
static void set_errno_error(const char *what) { snprintf(last_error, sizeof last_error, "%s: %s", what, strerror(errno)); }
static int replace_file(const char *from, const char *to) {
    if (rename(from, to) == 0) return 1;
    set_errno_error("replacing the save file");
    return 0;
}
static int flush_to_disk(FILE *f) { return fsync(fileno(f)) == 0; }
void bisr_remove(const char *path) { remove(path); }
int bisr_rename_replace(const char *from, const char *to) { return rename(from, to) == 0; }   /* BISR 0.3.2 */
void bisr_sleep_ms(unsigned ms) {
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}
#endif

/* BISR 0.3.2: each step of a save-file write, for the diagnostics (diag.c via arm7_hle.c) */
static BisrIoObserver io_observer;
void bisr_set_io_observer(BisrIoObserver fn) { io_observer = fn; }
static void observe(const char *step, int ok, unsigned long long bytes) {
    if (io_observer) io_observer(step, ok, bytes, ok ? NULL : last_error);
}

static char *tmp_name(const char *path) {
    size_t n = strlen(path);
    char *t = malloc(n + 5);
    if (t) { memcpy(t, path, n); memcpy(t + n, ".tmp", 5); }
    return t;
}

int bisr_write_file_atomic(const char *path, const void *data, size_t size) {
    char *tmp = tmp_name(path);
    if (!tmp) return 0;
    FILE *f = bisr_fopen(tmp, "wb");
    int ok = f != NULL;
    if (!f) set_errno_error("creating the temporary save file");
    observe("create_temp", ok, 0);
    if (f) {
        ok = fwrite(data, 1, size, f) == size;
        if (!ok) set_errno_error("writing the temporary save file (disk full?)");
        ok = fflush(f) == 0 && ok;
        observe("write", ok, size);
        if (ok) {
            int flushed = flush_to_disk(f);
            if (!flushed) { set_errno_error("flushing the save file to disk"); ok = 0; }
            observe("flush", flushed, size);
        }
        if (fclose(f) != 0 && ok) { set_errno_error("closing the temporary save file"); ok = 0; observe("close", 0, 0); }
    }
    if (ok) { ok = replace_file(tmp, path); observe("atomic_replace", ok, size); }
    if (!ok) bisr_remove(tmp);   /* the old file stays as it was */
    free(tmp);
    return ok;
}

static long file_size(FILE *f) {
    if (fseek(f, 0, SEEK_END) != 0) return -1;
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    return n;
}

/* the temporary file of an interrupted save, if it is complete (expect bytes) */
static FILE *complete_tmp(const char *path, size_t expect) {
    if (expect == 0) return NULL;
    char *tmp = tmp_name(path);
    FILE *f = tmp ? bisr_fopen(tmp, "rb") : NULL;
    if (f && file_size(f) != (long)expect) { fclose(f); f = NULL; }
    if (f) { fprintf(stderr, "  [save] using the complete %s\n", tmp); observe("recovered_tmp", 1, expect); }
    free(tmp);
    return f;
}

long bisr_read_file(const char *path, void *buf, size_t max, size_t expect) {
    FILE *f = bisr_fopen(path, "rb");
    if (!f) {
        set_errno_error("opening the save file");
        f = complete_tmp(path, expect);   /* crash between writing and replacing on the first save */
    } else if (expect && file_size(f) != (long)expect) {
        /* BISR 0.2.7: a save of the wrong size (truncated by an old version or a disk
         * problem): a complete temp file from an interrupted later save is better */
        FILE *t = complete_tmp(path, expect);
        fprintf(stderr, "  [save] %s has %ld bytes, expected %lu%s\n", path, file_size(f),
                (unsigned long)expect, t ? "" : "; using it anyway");
        if (t) { fclose(f); f = t; }
    }
    if (!f) return -1;
    long n = (long)fread(buf, 1, max, f);
    if (ferror(f)) { set_errno_error("reading the save file"); n = -1; }
    fclose(f);
    return n;
}

/* ---------------------------------------------------------------- BISR 0.3.0: crash report */

static void (*crash_report)(const char *what);
static volatile int crashed;

#ifdef _WIN32
#include <dbghelp.h>   /* types only: MiniDumpWriteDump is looked up at run time (no extra link library) */
typedef BOOL (WINAPI *minidump_fn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                   PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
    if (crashed++) return EXCEPTION_CONTINUE_SEARCH;
    char what[160];
    snprintf(what, sizeof what, "Windows exception 0x%08lx at %p", (unsigned long)ep->ExceptionRecord->ExceptionCode,
             ep->ExceptionRecord->ExceptionAddress);
    fprintf(stderr, "\nBISR CRASH: %s\n", what);
    fflush(stderr);
    if (crash_report) crash_report(what);
    /* minidump next to game.log (BISR.exe sets BISR_CRASH_DIR); no game data beyond what is in
     * memory, so the player decides whether to share it */
    const wchar_t *dir = _wgetenv(L"BISR_CRASH_DIR");
    HMODULE dbg = dir ? LoadLibraryW(L"dbghelp.dll") : NULL;
    minidump_fn dump = dbg ? (minidump_fn)(void (*)(void))GetProcAddress(dbg, "MiniDumpWriteDump") : NULL;
    if (dump) {
        wchar_t path[1024];
        SYSTEMTIME t;
        GetLocalTime(&t);
        _snwprintf(path, 1023, L"%ls\\bisr-crash-%04u%02u%02u-%02u%02u%02u.dmp", dir, t.wYear, t.wMonth, t.wDay,
                   t.wHour, t.wMinute, t.wSecond);
        path[1023] = 0;
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei = { GetCurrentThreadId(), ep, FALSE };
            BOOL ok = dump(GetCurrentProcess(), GetCurrentProcessId(), f, MiniDumpNormal, &mei, NULL, NULL);
            CloseHandle(f);
            char *n = narrow(path);
            fprintf(stderr, "BISR CRASH: %s %s\n", ok ? "minidump written:" : "minidump FAILED:", n ? n : "?");
            free(n);
        }
    }
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;   /* ends the process with the exception code */
}

void bisr_install_crash_handler(void (*report)(const char *what)) {
    crash_report = report;
    SetUnhandledExceptionFilter(crash_filter);
}
#else
#include <signal.h>

static void crash_signal(int sig) {
    if (!crashed++) {
        char what[64];
        snprintf(what, sizeof what, "signal %d", sig);
        fprintf(stderr, "\nBISR CRASH: %s\n", what);
        if (crash_report) crash_report(what);
        fflush(stderr);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

void bisr_install_crash_handler(void (*report)(const char *what)) {
    crash_report = report;
    static char alt[65536];   /* the report also works after a stack overflow */
    stack_t ss = { 0 };
    ss.ss_sp = alt;
    ss.ss_size = sizeof alt;
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = crash_signal;
    sa.sa_flags = SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
}
#endif
