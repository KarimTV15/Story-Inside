/* BISR: UTF-8 file paths and crash-safe file replacement (see bisr_io.h). */
#include "bisr_io.h"

#include <stdlib.h>
#include <string.h>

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

static int replace_file(const char *from, const char *to) {
    wchar_t *wf = widen(from), *wt = widen(to);
    int ok = wf && wt && MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    free(wf);
    free(wt);
    return ok;
}

static int flush_to_disk(FILE *f) { return _commit(_fileno(f)) == 0; }

void bisr_remove(const char *path) {
    wchar_t *wp = widen(path);
    if (wp) _wremove(wp);
    free(wp);
}
#else
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

void bisr_utf8_args(int *argc, char ***argv) { (void)argc; (void)argv; }
FILE *bisr_fopen(const char *path, const char *mode) { return fopen(path, mode); }
int bisr_mkdir(const char *path) { return mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -1; }
static int replace_file(const char *from, const char *to) { return rename(from, to) == 0; }
static int flush_to_disk(FILE *f) { return fsync(fileno(f)) == 0; }
void bisr_remove(const char *path) { remove(path); }
#endif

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
    if (f) {
        ok = fwrite(data, 1, size, f) == size;
        ok = fflush(f) == 0 && ok;
        ok = flush_to_disk(f) && ok;
        ok = fclose(f) == 0 && ok;
    }
    if (ok) ok = replace_file(tmp, path);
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
    if (f) fprintf(stderr, "  [save] using the complete %s\n", tmp);
    free(tmp);
    return f;
}

long bisr_read_file(const char *path, void *buf, size_t max, size_t expect) {
    FILE *f = bisr_fopen(path, "rb");
    if (!f) {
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
    fclose(f);
    return n;
}
