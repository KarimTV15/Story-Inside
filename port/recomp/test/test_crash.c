/* BISR 0.3.0: crash report (bisr_install_crash_handler). The test starts itself again with
 * --crash; that child installs the handler and writes through a null pointer. The parent checks
 * that the child printed "BISR CRASH", ran the report callback (in the game: last functions and
 * the save) and, on Windows, wrote a minidump into BISR_CRASH_DIR. Synthetic, no game. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bisr_io.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

static void report(const char *what) { fprintf(stderr, "REPORT CALLED: %s\n", what); }

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--crash") == 0) {
        bisr_install_crash_handler(report);
#ifdef _WIN32
        volatile int *p = (volatile int *)(size_t)(argc - 2);   /* 0, opaque to the compiler */
        *p = 1;   /* a real access violation */
#else
        raise(SIGSEGV);   /* the sanitizer build would stop a null write before it crashes */
#endif
        return 0;
    }
    char dir[512], cmd[1200], out[512];
#ifdef _WIN32
    GetTempPathA(sizeof dir - 32, dir);
    strcat(dir, "bisr_crash_test");
    CreateDirectoryA(dir, NULL);
    snprintf(out, sizeof out, "%s\\out.txt", dir);
    SetEnvironmentVariableA("BISR_CRASH_DIR", dir);
    snprintf(cmd, sizeof cmd, "\"\"%s\" --crash 2> \"%s\"\"", argv[0], out);
#else
    snprintf(dir, sizeof dir, "%s", "/tmp");
    snprintf(out, sizeof out, "/tmp/bisr_crash_test_%d.txt", (int)getpid());
    snprintf(cmd, sizeof cmd, "'%s' --crash 2> '%s'", argv[0], out);
#endif
    int rc = system(cmd);
    FILE *f = fopen(out, "rb");
    char text[4096] = { 0 };
    if (f) { size_t n = fread(text, 1, sizeof text - 1, f); text[n] = 0; fclose(f); }
    remove(out);
    printf("child exit %d, output:\n%s\n", rc, text);
    int fail = 0;
    if (rc == 0) { printf("FAIL: the child did not crash\n"); fail++; }
    if (!strstr(text, "BISR CRASH:")) { printf("FAIL: no crash line\n"); fail++; }
    if (!strstr(text, "REPORT CALLED:")) { printf("FAIL: report not called\n"); fail++; }
#ifdef _WIN32
    if (!strstr(text, "minidump written:")) { printf("FAIL: no minidump\n"); fail++; }
    char pat[600];
    snprintf(pat, sizeof pat, "%s\\bisr-crash-*.dmp", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { printf("FAIL: minidump file missing\n"); fail++; }
    else {
        do { char p[800]; snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName); DeleteFileA(p); } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#endif
    printf(fail ? "FAILED\n" : "OK - crash report (synthetic crash)\n");
    return fail ? 1 : 0;
}
