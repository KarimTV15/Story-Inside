/* BISR: restart the program with its original arguments (soft reset). */
#pragma once

/* Must be called first thing in main() with the unmodified argc/argv. */
void restart_remember_args(int argc, char **argv);
/* Replaces the running process with a fresh copy. Returns only on failure. */
void restart_self(void);

/* Arguments restart_self passes to the new process (quoted on Windows).
 * argv[0] is the executable. NULL-terminated. For tests. */
char **restart_command_args(const char **exe_out);
