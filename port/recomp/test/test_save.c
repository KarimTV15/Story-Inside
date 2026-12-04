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

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
static void rmdir_portable(const char *p) { _rmdir(p); }
#else
#include <unistd.h>
static void rmdir_portable(const char *p) { rmdir(p); }
#endif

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

    /* BISR 0.2.9: past the end the address wraps around like on a serial EEPROM (it was
     * refused before). Written back with the original bytes, so the file is unchanged. */
    for (uint32_t i = 0; i < 0x20; i++) wr8(RAM_SRC + 0x3000 + i, i < 0x10 ? pattern(0x1ff0 + i) : (uint8_t)(0xa0 + i));
    CHECK(request(WRITE_BACKUP, RAM_SRC + 0x3000, 0x1ff0, 0x20) == 0);
    CHECK(request(READ_BACKUP, 0x0000, RAM_DST, 0x10) == 0);
    CHECK(rd8(RAM_DST) == 0xb0 && rd8(RAM_DST + 0xf) == 0xbf);
    CHECK(request(READ_BACKUP, 0x1ff0, RAM_DST, 0x10) == 0);
    CHECK(rd8(RAM_DST) == pattern(0x1ff0) && rd8(RAM_DST + 0xf) == pattern(0x1fff));
    CHECK(request(VERIFY_BACKUP, RAM_SRC, 0x0000, 0x2000) != 0);   /* 0x0000-0x000f overwritten */
    wr8(RAM_SRC + 5, pattern(5));
    CHECK(request(WRITE_BACKUP, RAM_SRC, 0x0000, 0x10) == 0);
    CHECK(request(VERIFY_BACKUP, RAM_SRC, 0x0000, 0x2000) == 0);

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

/* ---------------------------------------------------------------- BISR 0.2.9
 * The game's own save sequence, replayed with synthetic data. Order and shape of the card
 * requests follow the game's backup.c / saveIO.c (mlbis-decomp, CC0) and the NitroSDK of the
 * game: CARD_IdentifyBackup(EEPROM 64 kbit) = spec filled by the ARM9, IDENTIFY, READ 1 byte;
 * CARD_ReadEepromAsync = READ_BACKUP in 256-byte steps through the SDK's page buffer;
 * CARD_WriteAndVerifyEepromAsync = PROGRAM_BACKUP + VERIFY_BACKUP per 256-byte step.
 * Layout: header 8 bytes at 0, info at 8, field at 0x0c, 4 copies of 0x5f4 bytes (stride 0x7ec)
 * from 0x10, last 2 bytes of each block a 16-bit checksum. No game data is used. */
#define CACHE_BUF 0x02130000u   /* CARDiCommon.backup_cache_page_buf */
#define GAME_RAM  0x02140000u   /* the game's SaveData in RAM */
#define COPY_SIZE 0x5f4u
#define COPY_STRIDE 0x7ecu
enum { ERASE_SECTOR = 11, READ_STATUS = 13 };

static void sdk_identify_eeprom_64k(void) {
    for (uint32_t i = 0x04; i < 0x60; i += 4) wr32(CMD_BUF + i, 0);
    wr32(CMD_BUF + 0x04, 0x0d01);           /* CARD_BACKUP_TYPE_EEPROM_64KBITS */
    wr32(CMD_BUF + 0x18, 0x2000);           /* total_size */
    wr32(CMD_BUF + 0x1c, 0x20);             /* sect_size */
    wr32(CMD_BUF + 0x24, 0x20);             /* page_size */
    wr32(CMD_BUF + 0x28, 2);                /* addr_width */
    wr8(CMD_BUF + 0x54, 0x00);              /* initial_status */
    wr32(CMD_BUF + 0x58, 0x3fu | 1u << 6 | 1u << 8 | 1u << 9 | 1u << 13 | 1u << 14);   /* caps */
    CHECK(request(IDENTIFY, 0, 0, 0) == 0);
    CHECK(request(READ_BACKUP, 0, CACHE_BUF, 1) == 0);
}

/* CARDi_RequestStreamCommandCore: returns the last cmd->result */
static uint32_t sdk_read(uint32_t src, uint32_t ram, uint32_t len) {
    while (len) {
        uint32_t n = len < 256 ? len : 256;
        uint32_t r = request(READ_BACKUP, src, CACHE_BUF, n);
        if (r) return r;
        for (uint32_t i = 0; i < n; i++) wr8(ram + i, rd8(CACHE_BUF + i));
        src += n; ram += n; len -= n;
    }
    return 0;
}
static uint32_t sdk_write_verify(uint32_t ram, uint32_t dst, uint32_t len) {
    while (len) {
        uint32_t n = len < 256 ? len : 256;
        for (uint32_t i = 0; i < n; i++) wr8(CACHE_BUF + i, rd8(ram + i));
        uint32_t r = request(PROGRAM_BACKUP, CACHE_BUF, dst, n);
        if (!r) r = request(VERIFY_BACKUP, CACHE_BUF, dst, n);
        if (r) return r;
        ram += n; dst += n; len -= n;
    }
    return 0;
}

static uint16_t sum16(uint32_t a, uint32_t len) {
    uint32_t s = 0;
    for (uint32_t i = 0; i + 1 < len; i += 2) s += rd16(a + i);
    return (uint16_t)(s + (s >> 16));
}
/* backupWrite(dst, src, len, addChecksum = TRUE) */
static uint32_t game_backup_write(uint32_t off, uint32_t len) {
    wr16(GAME_RAM + off + len - 2, sum16(GAME_RAM + off, len - 2));
    return sdk_write_verify(GAME_RAM + off, off, len);
}
static void game_fill_copy(int copy, int generation) {
    uint32_t base = GAME_RAM + 0x10 + (uint32_t)copy * COPY_STRIDE;
    for (uint32_t i = 0; i < COPY_SIZE - 2; i++) wr8(base + i, (uint8_t)(i * 7u + (uint32_t)copy * 31u + (uint32_t)generation * 101u));
}
/* the expected 8 KiB after the session in game_write */
static void expected_image(uint8_t *out) {
    static const uint8_t header[8] = { 'M', 'L', 'R', 'P', 'G', '3', 1, 0 };
    memset(out, 0xff, 0x2000);
    for (int c = 0; c < 4; c++) {
        game_fill_copy(c, c < 2 ? 2 : 0);   /* slot 0 (copies 0, 1) saved twice in game */
        uint32_t off = 0x10 + (uint32_t)c * COPY_STRIDE;
        wr16(GAME_RAM + off + COPY_SIZE - 2, sum16(GAME_RAM + off, COPY_SIZE - 2));
        for (uint32_t i = 0; i < COPY_SIZE; i++) out[off + i] = rd8(GAME_RAM + off + i);
    }
    memcpy(out, header, 8);
    memset(out + 8, 0, 8);   /* info and field0c cleared (zero data, zero checksum) */
}

static int phase_game_write(const char *path) {
    puts("3. The game's save sequence (synthetic data): format, save twice, close");
    bisr_remove(path);
    arm7_set_save_path(path);
    send(INIT); send(CMD_BUF); arm7_recv_pop();
    sdk_identify_eeprom_64k();
    /* boot: readSaveHeader -> empty memory -> formatSaveData */
    CHECK(sdk_read(0, GAME_RAM, 8) == 0);
    CHECK(rd8(GAME_RAM) == 0xff);
    static const uint8_t header[8] = { 'M', 'L', 'R', 'P', 'G', '3', 1, 0 };
    for (uint32_t i = 0; i < 8; i++) wr8(GAME_RAM + i, header[i]);
    CHECK(sdk_write_verify(GAME_RAM, 0, 8) == 0);               /* writeSaveHeader (no checksum) */
    for (uint32_t i = 8; i < 0x10; i++) wr8(GAME_RAM + i, 0);
    CHECK(game_backup_write(0x08, 4) == 0);                     /* clearSaveInfo */
    CHECK(game_backup_write(0x0c, 4) == 0);
    for (int c = 0; c < 4; c++) {                               /* clearSaveCopy */
        uint32_t off = 0x10 + (uint32_t)c * COPY_STRIDE;
        for (uint32_t i = 0; i < COPY_SIZE; i++) wr8(GAME_RAM + off + i, 0);
        CHECK(game_backup_write(off, COPY_SIZE) == 0);
    }
    for (int c = 2; c < 4; c++) {
        game_fill_copy(c, 0);
        CHECK(game_backup_write(0x10 + (uint32_t)c * COPY_STRIDE, COPY_SIZE) == 0);
    }
    for (int f = 0; f < 10; f++) arm7_save_vblank();
    const char *msg = NULL;
    unsigned serial0 = 0;
    CHECK(arm7_save_status(&msg, &serial0) == 0);
    CHECK(msg && strstr(msg, "Save file written") != NULL);
    /* in game: save menu writes slot 0 primary then backup (writeSavePrimary/-Backup) */
    for (int gen = 1; gen <= 2; gen++) {
        game_fill_copy(0, gen);
        game_fill_copy(1, gen);
        CHECK(game_backup_write(0x10, COPY_SIZE) == 0);
        CHECK(game_backup_write(0x10 + COPY_STRIDE, COPY_SIZE) == 0);
        if (gen == 1) for (int f = 0; f < 10; f++) arm7_save_vblank();
    }
    /* second save: the window is closed 2 frames later, before the 10-frame write */
    arm7_save_vblank();
    arm7_save_vblank();
    CHECK(arm7_flush_save_final() == 1);
    CHECK(arm7_save_status(NULL, NULL) == 0);
    /* EEPROM: erase is not supported (real ARM7: CARD_RESULT_UNSUPPORTED), memory unchanged */
    CHECK(request(ERASE_SECTOR, 0, 0x10, 0x100) == 3);
    CHECK(request(READ_BACKUP, 0x10, RAM_DST, 1) == 0 && rd8(RAM_DST) == rd8(GAME_RAM + 0x10));
    wr8(RAM_DST, 0x55);
    CHECK(request(READ_STATUS, 0, RAM_DST, 1) == 0 && rd8(RAM_DST) == 0x00);
    return failures != 0;
}

static int phase_game_read(const char *path) {
    puts("4. New process: the game's boot reads its save back unchanged");
    static uint8_t want[0x2000];
    expected_image(want);
    arm7_set_save_path(path);
    send(INIT); send(CMD_BUF); arm7_recv_pop();
    sdk_identify_eeprom_64k();
    CHECK(sdk_read(0, RAM_DST, 0x2000) == 0);
    uint32_t bad = UINT32_MAX;
    for (uint32_t i = 0; i < 0x2000 && bad == UINT32_MAX; i++) if (rd8(RAM_DST + i) != want[i]) bad = i;
    if (bad != UINT32_MAX) printf("  first difference at 0x%04x: %02x, expected %02x\n", bad, rd8(RAM_DST + bad), want[bad]);
    CHECK(bad == UINT32_MAX);
    /* the game's checksum test (verifyChecksum) passes for every copy */
    for (int c = 0; c < 4; c++) {
        uint32_t a = RAM_DST + 0x10 + (uint32_t)c * COPY_STRIDE;
        CHECK(sum16(a, COPY_SIZE - 2) == rd16(a + COPY_SIZE - 2));
    }
    bisr_remove(path);
    return failures != 0;
}

/* A save that cannot be written is reported (status, message) and kept; the write is retried
 * and succeeds once the problem is gone. The problem here: a file where the save folder
 * should be (fails for every user, also root, on every system). */
static int phase_fail(const char *dir) {
    puts("5. Save folder blocked: error reported, data kept, written after the problem is fixed");
    char blocker[1024], path[1100];
    snprintf(blocker, sizeof blocker, "%s/bisr_blocked_dir", dir);
    snprintf(path, sizeof path, "%s/bis.sav", blocker);
    bisr_remove(path);
    rmdir_portable(blocker);
    FILE *b = bisr_fopen(blocker, "wb");
    CHECK(b != NULL);
    if (b) fclose(b);
    arm7_set_save_path(path);
    card_init();
    for (uint32_t i = 0; i < 0x100; i++) wr8(RAM_SRC + i, (uint8_t)(0x5a ^ i));
    CHECK(request(PROGRAM_BACKUP, RAM_SRC, 0x100, 0x100) == 0);
    for (int f = 0; f < 10; f++) arm7_save_vblank();
    const char *msg = NULL;
    unsigned s1 = 0, s2 = 0;
    CHECK(arm7_save_status(&msg, &s1) == 1);
    printf("  status: %s\n", msg ? msg : "(none)");
    CHECK(msg && strstr(msg, "SAVE FILE NOT WRITTEN") != NULL);
    /* fixed: the folder exists now; the retry within 30 frames writes the file */
    bisr_remove(blocker);
    CHECK(bisr_mkdir(blocker) == 0);
    int written_after = -1;
    for (int f = 1; f <= 40 && written_after < 0; f++) {
        arm7_save_vblank();
        if (arm7_save_status(NULL, NULL) == 0) written_after = f;
    }
    printf("  written %d frames after the folder was fixed\n", written_after);
    CHECK(written_after >= 25 && written_after <= 31);   /* not every frame: every 30 */
    CHECK(arm7_save_status(&msg, &s2) == 0 && s2 != s1);
    uint8_t buf[0x2000];
    CHECK(bisr_read_file(path, buf, sizeof buf, sizeof buf) == 0x2000);
    CHECK(buf[0x100] == 0x5a && buf[0x1ff] == (0x5a ^ 0xff) && buf[0] == 0xff);
    CHECK(arm7_flush_save_final() == 1);   /* nothing left to write */
    bisr_remove(path);
    rmdir_portable(blocker);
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


#ifdef _WIN32
/* BISR 0.2.9: Windows. Another program (virus scanner, indexer, backup or sync tool) has the
 * save open without sharing it: the replace is retried; released within ~1 s the write
 * succeeds, held longer it fails with a readable reason and the old file stays intact. */
static HANDLE lock_file(const char *path) {
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1100);
    return CreateFileW(w, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}
static DWORD WINAPI release_later(LPVOID h) { Sleep(300); CloseHandle((HANDLE)h); return 0; }
static int test_windows_locked_save(const char *dir) {
    puts("6. Windows: save file held open by another program");
    char path[1024];
    snprintf(path, sizeof path, "%s/bisr_locked.sav", dir);
    uint8_t a[64], b[64], r[64];
    memset(a, 0x11, sizeof a);
    memset(b, 0x22, sizeof b);
    int fail = 0;
    if (!bisr_write_file_atomic(path, a, sizeof a)) { puts("  first write failed"); return 1; }
    HANDLE h = lock_file(path);
    if (h == INVALID_HANDLE_VALUE) { puts("  could not lock"); return 1; }
    if (bisr_write_file_atomic(path, b, sizeof b)) { puts("  write over a locked file reported success"); fail = 1; }
    printf("  locked: %s\\n", bisr_last_error());
    if (!strstr(bisr_last_error(), "Windows error")) fail = 1;
    CloseHandle(h);
    if (bisr_read_file(path, r, sizeof r, sizeof r) != (long)sizeof r || memcmp(r, a, sizeof r)) { puts("  old save damaged"); fail = 1; }
    h = lock_file(path);
    HANDLE t = CreateThread(NULL, 0, release_later, h, 0, NULL);
    if (!bisr_write_file_atomic(path, b, sizeof b)) { printf("  briefly locked file: %s\\n", bisr_last_error()); fail = 1; }
    if (t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
    if (bisr_read_file(path, r, sizeof r, sizeof r) != (long)sizeof r || memcmp(r, b, sizeof r)) { puts("  new save missing"); fail = 1; }
    bisr_remove(path);
    puts(fail ? "  FAIL" : "  ok: retried until the other program let go");
    return fail;
}
#endif

int main(int argc, char **argv) {
    if (argc == 3 && (!strcmp(argv[1], "--game-write") || !strcmp(argv[1], "--game-read") || !strcmp(argv[1], "--fail"))) {
        int r = !strcmp(argv[1], "--game-write") ? phase_game_write(argv[2])
              : !strcmp(argv[1], "--game-read") ? phase_game_read(argv[2]) : phase_fail(argv[2]);
        puts(r ? "FEHLER" : "OK");
        return r;
    }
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
    /* BISR 0.2.9: each phase in its own process (the card replacement has process-wide state) */
    static const char *const phases[] = { "--game-write", "--game-read", "--fail" };
    for (int k = 0; k < 3; k++) {
        const char *arg = k == 2 ? argv[1] : path;
#ifdef _WIN32
        snprintf(cmd, sizeof cmd, "\"\"%s\" %s \"%s\"\"", argv[0], phases[k], arg);
#else
        snprintf(cmd, sizeof cmd, "\"%s\" %s \"%s\"", argv[0], phases[k], arg);
#endif
        if (system(cmd) != 0) { printf("FEHLER in %s\n", phases[k]); return 1; }
    }
#ifdef _WIN32
    if (test_windows_locked_save(argv[1])) { puts("FEHLER: gesperrte Datei (Windows)"); return 1; }
#endif
    puts("OK – Spielstand-Test bestanden");
    return 0;
}
