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
