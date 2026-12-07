/* BISR 0.3.4: the frame clock's VCount/VBlank decision while every thread waits
 * (runtime/scanline.h, used by boot_test.c halt_to_vcount).
 *
 * Part 1 checks the decision itself. Part 2 is a model, written for this test, of how the
 * game uses the VCount interrupt (behaviour as documented by the CC0 mlbis-decomp:
 * itcm/mainLoop.cpp runVCountTasks/vcountIntr, main/frameSync.c waitFrameSync): a sorted
 * list of per-line tasks; the interrupt handler runs the tasks due, reprograms the match
 * line to the next task's line and only sets the "V_COUNT happened" check flag once it has
 * gone through the whole list. waitFrameSync clears that flag and sleeps until it is set.
 * The model runs with a clock that only moves when everybody waits (as in the field's exit
 * fade after the Save Album) and checks that waitFrameSync returns. With the old decision
 * it never did - that is the regression (game froze before the save screen).
 *
 * Synthetic data only; no game code or data. This proves the runtime decision, not the game. */
#include <stdio.h>
#include <string.h>
#include "scanline.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* the decision before 0.3.4, kept here only to show the regression */
static int old_vcount_before_vblank(int cur, int lyc, int irq_on) {
    if (!irq_on || lyc >= 263) return 0;
    int d_lyc = (lyc - cur + 263) % 263, d_vb = (192 - cur + 263) % 263;
    return !(d_lyc == 0 || d_lyc >= d_vb);
}

/* ---- model: the game's VCount task dispatcher and waitFrameSync ---- */
typedef struct {
    int (*decide)(int, int, int);
    int line;          /* current scanline */
    int lyc;           /* DISPSTAT match line */
    int irq_on;        /* DISPSTAT bit 5 */
    int task_lines[8], ntasks, next;   /* sorted task list; next = index of vcountNext */
    int check_flag;    /* OS_SetIrqCheckFlag(OS_IE_V_COUNT) */
    int vcount_irqs, vblanks, task_runs;
} Model;

static void vcount_irq(Model *m) {
    m->vcount_irqs++;
    /* runVCountTasks: run the due tasks; stop at the first one whose line is still ahead */
    while (m->next < m->ntasks) {
        m->task_runs++;
        m->next++;
        if (m->next < m->ntasks && m->task_lines[m->next] > m->line) { m->lyc = m->task_lines[m->next]; return; }
    }
    m->next = 0;                       /* vcountNext = vcountHead */
    m->check_flag = 1;                 /* vcountIntr: whole list done -> check flag */
    m->lyc = m->ntasks ? m->task_lines[0] : SCAN_VBLANK_LINE;
}

/* one idle step of the runtime: jump to the VCount line or to the next VBlank */
static void idle_step(Model *m) {
    if (m->decide(m->line, m->lyc, m->irq_on)) {
        m->line = m->lyc;
        vcount_irq(m);
    } else {
        m->line = SCAN_VBLANK_LINE;
        m->vblanks++;
        if (m->lyc == SCAN_VBLANK_LINE && m->irq_on) vcount_irq(m);   /* line_reset_vblank */
    }
}

/* waitFrameSync: clear the flag, sleep until it is set; returns the VBlanks it took, -1 = hang */
static int wait_frame_sync(Model *m, int max_vblanks) {
    m->check_flag = 0;
    int start = m->vblanks;
    while (!m->check_flag) {
        if (m->vblanks - start > max_vblanks) return -1;
        idle_step(m);
    }
    return m->vblanks - start;
}

static Model field(int (*decide)(int, int, int), const int *lines, int n) {
    Model m;
    memset(&m, 0, sizeof m);
    m.decide = decide;
    m.line = SCAN_VBLANK_LINE;   /* we just had a VBlank: this is the case that broke */
    m.irq_on = 1;
    if (n) memcpy(m.task_lines, lines, (size_t)n * sizeof *lines);
    m.ntasks = n;
    m.lyc = n ? lines[0] : SCAN_VBLANK_LINE;
    return m;
}

int main(void) {
    /* ---- part 1: the decision ---- */
    CHECK(scan_lines_until(192, 192) == 263);
    CHECK(scan_lines_until(192, 0) == 71);
    CHECK(scan_lines_until(0, 192) == 192);
    CHECK(scan_lines_until(262, 0) == 1);

    CHECK(scan_vcount_before_vblank(192, 0, 1) == 1);     /* the regression: was 0 */
    CHECK(scan_vcount_before_vblank(192, 100, 1) == 1);   /* was 0 */
    CHECK(scan_vcount_before_vblank(192, 191, 1) == 1);   /* was 0 */
    CHECK(scan_vcount_before_vblank(192, 230, 1) == 1);   /* was 0 */
    CHECK(scan_vcount_before_vblank(192, 192, 1) == 0);   /* comes with the VBlank */
    CHECK(scan_vcount_before_vblank(50, 100, 1) == 1);
    CHECK(scan_vcount_before_vblank(100, 50, 1) == 0);    /* VBlank first */
    CHECK(scan_vcount_before_vblank(100, 100, 1) == 0);   /* already happened on this line */
    CHECK(scan_vcount_before_vblank(200, 250, 1) == 1);
    CHECK(scan_vcount_before_vblank(200, 10, 1) == 1);    /* wraps past 262, before 192 */
    CHECK(scan_vcount_before_vblank(200, 195, 1) == 0);   /* behind us: VBlank first */
    CHECK(scan_vcount_before_vblank(191, 192, 1) == 0);   /* same line as the VBlank */
    CHECK(scan_vcount_before_vblank(192, 0, 0) == 0);     /* interrupt off */
    CHECK(scan_vcount_before_vblank(192, 300, 1) == 0);   /* line beyond the frame never matches */
    CHECK(scan_vcount_before_vblank(192, -1, 1) == 0);

    /* the old decision agrees everywhere except when standing on line 192 */
    int differ = 0, differ_off_192 = 0;
    for (int cur = 0; cur < 263; cur++)
        for (int lyc = 0; lyc < 263; lyc++)
            if (old_vcount_before_vblank(cur, lyc, 1) != scan_vcount_before_vblank(cur, lyc, 1)) {
                differ++;
                if (cur != 192) differ_off_192++;
            }
    printf("scanline: old and new decision differ in %d of %d cases (%d not on line 192)\n", differ, 263 * 263,
           differ_off_192);
    CHECK(differ_off_192 == 0);
    CHECK(differ == 262);   /* every lyc except 192 itself, on line 192 */

    /* ---- part 2: model of the game's frame sync ---- */
    static const int one[] = {0}, several[] = {0, 96, 160, 200}, late[] = {230}, at192[] = {192};
    struct { const char *name; const int *lines; int n; } cases[] = {
        {"one task on line 0", one, 1}, {"tasks on 0/96/160/200", several, 4},
        {"one task on line 230", late, 1}, {"match line 192 (boot)", at192, 1}, {"no tasks", NULL, 0},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        Model m = field(scan_vcount_before_vblank, cases[i].lines, cases[i].n);
        int ok_syncs = 0, worst = 0;
        for (int f = 0; f < 60; f++) {   /* a 60-frame fade, one waitFrameSync per frame */
            int took = wait_frame_sync(&m, 10);
            if (took < 0) break;
            ok_syncs++;
            if (took > worst) worst = took;
        }
        Model o = field(old_vcount_before_vblank, cases[i].lines, cases[i].n);
        int old_ok = 0;
        for (int f = 0; f < 60; f++) { if (wait_frame_sync(&o, 10) < 0) break; old_ok++; }
        printf("scanline: %-24s new: %2d/60 syncs (at most %d VBlank(s) each, %d VCount IRQs)  old: %2d/60\n",
               cases[i].name, ok_syncs, worst, m.vcount_irqs, old_ok);
        CHECK(ok_syncs == 60);
        CHECK(worst <= 1);   /* about one frame per sync, as on hardware */
        if (cases[i].n && cases[i].lines[0] != SCAN_VBLANK_LINE) CHECK(old_ok == 0);   /* the old hang */
        if (cases[i].n) CHECK(m.task_runs >= 60 * cases[i].n);   /* every task ran every frame */
    }

    if (failures) { printf("scanline: %d FAILED\n", failures); return 1; }
    printf("scanline: OK\n");
    return 0;
}
