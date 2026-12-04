/* BISR: save-file round trip through the ARM7 card replacement (arm7_hle.c).
 *
 * Drives the CARDi_Request protocol on PXI channel 11 the way the game does
 * (INIT + buffer address, IDENTIFY, WRITE/PROGRAM, VERIFY, READ), flushes the
 * save to a file, then starts a fresh process that reads it back.
 *
 * Usage: test_save <dir-for-temporary-files>   (runs both phases itself) */
#include "bisr_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp.h"
#include "platform.h"
#include "arm7_hle.h"
#include "arm7_spi.h"

/* ---------------------------------------------------------------- fakes */

static uint8_t mem[0x400000];
static uint8_t *at(uint32_t a) { return &mem[a & 0x3fffff]; }
uint8_t rd8(uint32_t a) { return *at(a); }
uint16_t rd16(uint32_t a) { return (uint16_t)(rd8(a) | rd8(a + 1) << 8); }
uint32_t rd32(uint32_t a) { return rd16(a) | (uint32_t)rd16(a + 2) << 16; }
void wr8(uint32_t a, uint32_t v) { *at(a) = (uint8_t)v; }
void wr16(uint32_t a, uint32_t v) { wr8(a, v); wr8(a + 1, v >> 8); }
void wr32(uint32_t a, uint32_t v) { wr16(a, v); wr16(a + 2, v >> 16); }
void hle_hit(HleCat cat, const char *what) { (void)cat; (void)what; }
int platform_inhibit_irq;
void sound_command_list(uint32_t list) { (void)list; }
void platform_request_reset(void) { abort(); }

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define TAG_CARD 11
#define CMD_BUF 0x02100000u
#define RAM_SRC 0x02110000u
#define RAM_DST 0x02120000u
enum { INIT = 0, IDENTIFY = 2, READ_BACKUP = 6, WRITE_BACKUP = 7, PROGRAM_BACKUP = 8, VERIFY_BACKUP = 9 };

static void send(uint32_t data) { arm7_pxi_send(TAG_CARD | data << 6); }

/* Sends one request, returns cmd->result and checks that exactly one reply came. */
static uint32_t request(uint32_t req, uint32_t src, uint32_t dst, uint32_t len) {
    wr32(CMD_BUF + 0x0c, src);
    wr32(CMD_BUF + 0x10, dst);
    wr32(CMD_BUF + 0x14, len);
    wr32(CMD_BUF + 0x00, 0xdead);
    send(req);
    CHECK(!arm7_recv_empty());
    uint32_t r = arm7_recv_pop();
    CHECK((r & 0x1f) == TAG_CARD && ((r >> 5) & 1) == 1);
    CHECK(arm7_recv_empty());
    return rd32(CMD_BUF + 0x00);
}

static void card_init(void) {
    send(INIT);
    CHECK(arm7_recv_empty());          /* answer comes after the buffer address */
    send(CMD_BUF);
    CHECK(!arm7_recv_empty());
    arm7_recv_pop();
    wr32(CMD_BUF + 0x18, 0x2000);      /* 8 KiB backup memory */
    CHECK(request(IDENTIFY, 0, 0, 0) == 0);
}

static uint8_t pattern(uint32_t i) { return (uint8_t)(i * 37u + 11u); }

static int phase_write(const char *path) {
    puts("1. Spielstand schreiben, pruefen, in Datei sichern");
    remove(path);
    arm7_set_save_path(path);
    card_init();

    /* Empty chip reads 0xff */
    CHECK(request(READ_BACKUP, 0, RAM_DST, 0x40) == 0);
    CHECK(rd8(RAM_DST) == 0xff && rd8(RAM_DST + 0x3f) == 0xff);

    for (uint32_t i = 0; i < 0x2000; i++) wr8(RAM_SRC + i, pattern(i));
    CHECK(request(WRITE_BACKUP, RAM_SRC, 0x0000, 0x1000) == 0);
    CHECK(request(PROGRAM_BACKUP, RAM_SRC + 0x1000, 0x1000, 0x1000) == 0);
    CHECK(request(VERIFY_BACKUP, RAM_SRC, 0x0000, 0x2000) == 0);      /* identical */
    wr8(RAM_SRC + 5, (uint8_t)(pattern(5) ^ 1));
    CHECK(request(VERIFY_BACKUP, RAM_SRC, 0x0000, 0x2000) != 0);      /* mismatch detected */

    /* Out of range writes are refused without touching memory */
    request(WRITE_BACKUP, RAM_SRC, 0x1ff0, 0x20);

    /* BISR 0.2.7: written by the per-frame check 10 frames after the last write, not before */
    for (int i = 0; i < 9; i++) arm7_save_vblank();
    FILE *early = fopen(path, "rb");
    CHECK(early == NULL);
    if (early) fclose(early);
    arm7_save_vblank();
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (!f) return 1;
    uint8_t buf[0x2001];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    CHECK(n == 0x2000);
    int same = 1;
    for (uint32_t i = 0; i < 0x2000 && i < n; i++) same &= buf[i] == pattern(i);
    CHECK(same);

    /* BISR 0.2.7: a game that writes every frame still gets its file written every 120 frames */
    remove(path);
    int written_at = -1;
    for (int i = 0; i < 130 && written_at < 0; i++) {
        request(WRITE_BACKUP, RAM_SRC, 0x0000, 1);
        arm7_save_vblank();
        FILE *g = fopen(path, "rb");
        if (g) { fclose(g); written_at = i + 1; }
    }
    printf("  writing every frame: file written after %d frames\n", written_at);
    CHECK(written_at == 120);
    return failures != 0;
}

static int phase_read(const char *path) {
    puts("2. Neuer Prozess: Spielstand wird aus der Datei geladen");
    arm7_set_save_path(path);
    card_init();
    CHECK(request(READ_BACKUP, 0x0000, RAM_DST, 0x2000) == 0);
    int same = 1;
    for (uint32_t i = 0; i < 0x2000; i++) same &= rd8(RAM_DST + i) == pattern(i);
    CHECK(same);
    CHECK(request(READ_BACKUP, 0x1000, RAM_DST, 0x10) == 0);
    CHECK(rd8(RAM_DST) == pattern(0x1000));
    remove(path);
    return failures != 0;
}

/* BISR: crash-safe save file (bisr_io.c) */
static int test_atomic_file(const char *dir) {
    char path[1024], tmp[1100], bad[1100];
    uint8_t a[64], b[64], r[64];
    memset(a, 0x11, sizeof a);
    memset(b, 0x22, sizeof b);
    snprintf(path, sizeof path, "%s/bisr_atomic_\xC3\xBC\xD0\x96\xE3\x81\x82.sav"   /* u-umlaut, Cyrillic, Japanese */, dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    bisr_remove(path);
    bisr_remove(tmp);
    int fail = 0;
    if (bisr_read_file(path, r, sizeof r, sizeof r) != -1) { puts("missing file not reported"); fail = 1; }
    if (!bisr_write_file_atomic(path, a, sizeof a)) { puts("write 1 failed"); fail = 1; }
    if (!bisr_write_file_atomic(path, b, sizeof b)) { puts("write 2 failed"); fail = 1; }
    if (bisr_read_file(path, r, sizeof r, sizeof r) != (long)sizeof r || memcmp(r, b, sizeof r)) { puts("read back"); fail = 1; }
    FILE *t = bisr_fopen(tmp, "rb");
    if (t) { fclose(t); puts("temporary file left behind"); fail = 1; }
    /* a half-written temp file from a crash must not replace or hide the real save */
    t = bisr_fopen(tmp, "wb");
    if (t) { fwrite(a, 1, 10, t); fclose(t); }
    if (bisr_read_file(path, r, sizeof r, sizeof r) != (long)sizeof r || memcmp(r, b, sizeof r)) { puts("tmp hid save"); fail = 1; }
    /* the first save crashed after writing the temp file: a complete temp file is used */
    bisr_remove(path);
    t = bisr_fopen(tmp, "wb");
    if (t) { fwrite(a, 1, sizeof a, t); fclose(t); }
    if (bisr_read_file(path, r, sizeof r, sizeof r) != (long)sizeof r || memcmp(r, a, sizeof r)) { puts("tmp recovery"); fail = 1; }
    /* an incomplete temp file alone is not a save */
    t = bisr_fopen(tmp, "wb");
    if (t) { fwrite(a, 1, 10, t); fclose(t); }
    if (bisr_read_file(path, r, sizeof r, sizeof r) != -1) { puts("incomplete tmp used"); fail = 1; }
    /* BISR 0.2.7: a save of the wrong size next to a complete temp file: the temp file wins */
    t = bisr_fopen(path, "wb");
    if (t) { fwrite(b, 1, 20, t); fclose(t); }
    t = bisr_fopen(tmp, "wb");
    if (t) { fwrite(a, 1, sizeof a, t); fclose(t); }
    if (bisr_read_file(path, r, sizeof r, sizeof r) != (long)sizeof r || memcmp(r, a, sizeof r)) { puts("short save + tmp"); fail = 1; }
    /* ... and without one, the short save is still loaded (the game's checksums decide) */
    bisr_remove(tmp);
    if (bisr_read_file(path, r, sizeof r, sizeof r) != 20) { puts("short save not loaded"); fail = 1; }
    bisr_remove(tmp);
    /* writing into a folder that does not exist fails and changes nothing */
    snprintf(bad, sizeof bad, "%s/no_such_dir/x.sav", dir);
    if (bisr_write_file_atomic(bad, a, sizeof a)) { puts("write to missing dir succeeded"); fail = 1; }
    bisr_remove(path);
    return fail;
}

/* BISR 0.2.7: crash recovery. A child process saves alternating versions as fast as it can
 * and is killed (SIGKILL: no cleanup) at a random moment, many times. After every kill the
 * save must be one complete version - never torn, never missing. POSIX only (fork/kill);
 * the Windows path uses MoveFileExW with write-through instead of rename. */
#ifndef _WIN32
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static int test_kill_during_save(const char *dir, int rounds) {
    char path[1024];
    snprintf(path, sizeof path, "%s/bisr_kill_test.sav", dir);
    enum { SIZE = 8192 };
    static uint8_t v[2][SIZE], r[SIZE + 16];
    for (int i = 0; i < SIZE; i++) { v[0][i] = (uint8_t)(i * 7 + 1); v[1][i] = (uint8_t)(i * 13 + 5); }
    if (!bisr_write_file_atomic(path, v[0], SIZE)) return 1;
    unsigned seed = 12345;
    int torn = 0, missing = 0;
    for (int k = 0; k < rounds; k++) {
        pid_t pid = fork();
        if (pid < 0) return 1;
        if (pid == 0) {
            for (int i = 0;; i++) bisr_write_file_atomic(path, v[i & 1], SIZE);
        }
        seed = seed * 1103515245u + 12345u;
        struct timespec ts = { 0, (long)(seed >> 8) % 3000000L };   /* 0-3 ms */
        nanosleep(&ts, NULL);
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        long n = bisr_read_file(path, r, sizeof r, SIZE);
        if (n < 0) missing++;
        else if (n != SIZE || (memcmp(r, v[0], SIZE) && memcmp(r, v[1], SIZE))) torn++;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    bisr_remove(tmp);
    bisr_remove(path);
    printf("  kill test: %d kills during saving, %d torn, %d missing\n", rounds, torn, missing);
    return torn || missing;
}
#endif

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--read")) {
        int r = phase_read(argv[2]);
        puts(r ? "FEHLER" : "OK");
        return r;
    }
    if (argc != 2) { fprintf(stderr, "usage: %s <temp-dir>\n", argv[0]); return 2; }
    char path[1024], cmd[2300];
    snprintf(path, sizeof path, "%s/bisr_test_save.sav", argv[1]);
    if (test_atomic_file(argv[1])) { puts("FEHLER: atomares Schreiben"); return 1; }
#ifndef _WIN32
    if (test_kill_during_save(argv[1], 200)) { puts("FEHLER: Spielstand nach Absturz beim Speichern"); return 1; }
#else
    puts("  kill test: skipped on Windows (POSIX fork/kill)");
#endif
    if (phase_write(path)) { puts("FEHLER beim Schreiben"); return 1; }
#ifdef _WIN32
    /* cmd.exe drops the outer quotes of a command that starts with one */
    snprintf(cmd, sizeof cmd, "\"\"%s\" --read \"%s\"\"", argv[0], path);
#else
    snprintf(cmd, sizeof cmd, "\"%s\" --read \"%s\"", argv[0], path);
#endif
    int r = system(cmd);
    if (r != 0) { puts("FEHLER beim Lesen"); return 1; }
    puts("OK – Spielstand-Test bestanden");
    return 0;
}
