/* BISR: restart the program with its original arguments.
 *
 * The game's soft reset (L+R+Start+Select -> OS_ResetSystem) reboots the DS
 * from the cartridge. The recompiled runtime cannot reboot in place, so the
 * closest equivalent is a fresh process: same executable, same arguments,
 * everything re-initialised, save file reloaded. */
#include "restart.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ARGS 64
static int saved_argc;
static char *saved_argv[MAX_ARGS + 1];

void restart_remember_args(int argc, char **argv) {
    saved_argc = argc < MAX_ARGS ? argc : MAX_ARGS;
    for (int i = 0; i < saved_argc; i++) saved_argv[i] = argv[i];
    saved_argv[saved_argc] = NULL;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <wchar.h>

/* The CRT joins _execv arguments with spaces and no quoting: quote them
 * ourselves (rules of CommandLineToArgvW). */
static char *quote_arg(const char *a) {
    if (*a && !strpbrk(a, " \t\"")) return _strdup(a);
    size_t n = strlen(a);
    char *q = malloc(n * 2 + 3), *o = q;
    if (!q) return NULL;
    *o++ = '"';
    for (const char *p = a;; p++) {
        size_t bs = 0;
        while (*p == '\\') { bs++; p++; }
        if (!*p) { for (size_t i = 0; i < bs * 2; i++) *o++ = '\\'; break; }
        if (*p == '"') { for (size_t i = 0; i < bs * 2 + 1; i++) *o++ = '\\'; *o++ = '"'; }
        else { for (size_t i = 0; i < bs; i++) *o++ = '\\'; *o++ = *p; }
    }
    *o++ = '"';
    *o = 0;
    return q;
}

char **restart_command_args(const char **exe_out) {
    static char exe[MAX_PATH];
    static char *args[MAX_ARGS + 1];
    if (!saved_argc || !GetModuleFileNameA(NULL, exe, sizeof exe)) return NULL;
    for (int i = 0; i < saved_argc; i++) args[i] = quote_arg(i == 0 ? exe : saved_argv[i]);
    args[saved_argc] = NULL;
    *exe_out = exe;
    return args;
}

void restart_self(void) {
    const char *exe;
    char **args = restart_command_args(&exe);
    if (!args) { fprintf(stderr, "Neustart nicht moeglich\n"); return; }
    fflush(NULL);
    /* BISR: arguments are UTF-8 (bisr_utf8_args); _execv would pass them through the ANSI
     * code page and break paths with other characters, so use the wide version. */
    static wchar_t *wargs[MAX_ARGS + 1];
    static wchar_t wexe[MAX_PATH];
    int ok = GetModuleFileNameW(NULL, wexe, MAX_PATH) > 0;
    for (int i = 0; ok && args[i]; i++) {
        int n = MultiByteToWideChar(CP_UTF8, 0, i == 0 ? "" : args[i], -1, NULL, 0);
        wargs[i] = n > 0 ? malloc((size_t)n * sizeof(wchar_t)) : NULL;
        if (!wargs[i]) { ok = 0; break; }
        MultiByteToWideChar(CP_UTF8, 0, i == 0 ? "" : args[i], -1, wargs[i], n);
        wargs[i + 1] = NULL;
    }
    if (ok) {
        /* argv[0]: the quoted executable path in wide characters */
        size_t len = wcslen(wexe);
        wchar_t *q = malloc((len + 3) * sizeof(wchar_t));
        if (q) { q[0] = L'"'; wmemcpy(q + 1, wexe, len); q[len + 1] = L'"'; q[len + 2] = 0; free(wargs[0]); wargs[0] = q; }
        _wexecv(wexe, (const wchar_t *const *)wargs);
        perror("Neustart (_wexecv)");
        return;
    }
    _execv(exe, (const char *const *)args);
    perror("Neustart (_execv)");
}
#else
#include <unistd.h>

char **restart_command_args(const char **exe_out) {
    if (!saved_argc) return NULL;
    *exe_out = saved_argv[0];
    return saved_argv;
}

void restart_self(void) {
    if (!saved_argc) { fprintf(stderr, "Neustart nicht moeglich\n"); return; }
    fflush(NULL);
    if (strchr(saved_argv[0], '/')) execv(saved_argv[0], saved_argv);
    else execvp(saved_argv[0], saved_argv);
    perror("Neustart (execv)");
}
#endif
