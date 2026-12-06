/* ARM7-Ersatz (siehe arm7_hle.c) */
#pragma once
#include <stdint.h>

void arm7_pxi_send(uint32_t word);   /* ARM9 schreibt in die Sende-FIFO (0x04000188) */
int arm7_recv_empty(void);           /* Empfangs-FIFO leer? */
uint32_t arm7_recv_pop(void);        /* ARM9 liest 0x04100000 */

/* Spielstand: Datei (optional) für den 8-KB-Spielstandspeicher der Karte.
 * Ohne Datei verhält sich der Speicher wie ein leerer Baustein (0xFF). */
void arm7_set_save_path(const char *path);
const char *arm7_get_save_path(void);   /* BISR: NULL = kein Spielstand-Datei */
void arm7_flush_save(void);
/* BISR 0.2.7: once per frame: writes the file shortly after the game stopped writing */
void arm7_save_vblank(void);
/* BISR 0.2.9: at exit: writes the save, retrying for a few seconds. 1 = file is up to date */
int arm7_flush_save_final(void);
/* BISR 0.2.9: last save status for the window ("Save file written" / an error).
 * Returns 1 while the newest game data is not in the file. serial changes with the message. */
int arm7_save_status(const char **message, unsigned *serial);
/* BISR 0.2.10: counters for the save summary at exit */
typedef struct {
    unsigned reads, writes, verifies, verify_failed, unsupported, file_writes, file_errors;
    int dirty, has_file;
    unsigned frames, last_file_frame;
    uint32_t size, crc, last_file_crc;
} Arm7SaveStats;
void arm7_save_stats(Arm7SaveStats *s);
uint32_t arm7_card_result(void);   /* cmd->result of the last card command */
