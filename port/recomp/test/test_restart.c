/* BISR: the soft-reset restart passes the original arguments unchanged,
 * including spaces, quotes and backslashes (Windows quoting rules). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "restart.h"
#ifdef _WIN32
#include <process.h>
#endif

static const char *expected[] = { "--child", "C:\\Program Files\\BIS\\extract\\eur", "with \"quotes\"",
                                  "trailing\\", "a\\\\\"b", "", "plain" };
#define N (int)(sizeof expected / sizeof expected[0])

static int check_args(int argc, char **argv) {
    if (argc != N + 1) { printf("FEHLER: %d Argumente statt %d\n", argc - 1, N); return 1; }
    for (int i = 0; i < N; i++) {
        if (strcmp(argv[i + 1], expected[i]) != 0) {
            printf("FEHLER: Argument %d ist [%s] statt [%s]\n", i + 1, argv[i + 1], expected[i]);
            return 1;
        }
    }
    puts("OK – Neustart uebergibt alle Argumente unveraendert");
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--child")) return check_args(argc, argv);

    char *args[N + 2];
    args[0] = argv[0];
    for (int i = 0; i < N; i++) args[i + 1] = (char *)expected[i];
    args[N + 1] = NULL;
    restart_remember_args(N + 1, args);
#ifdef _WIN32
    const char *exe;
    char **cmd = restart_command_args(&exe);
    if (!cmd) { puts("FEHLER: keine Argumente"); return 1; }
    intptr_t r = _spawnv(_P_WAIT, exe, (const char *const *)cmd);
    return r == 0 ? 0 : 1;
#else
    restart_self();   /* replaces this process; the child checks the arguments */
    puts("FEHLER: exec fehlgeschlagen");
    return 1;
#endif
}
