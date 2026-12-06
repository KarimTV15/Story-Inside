/* BISR 0.3.2: battle life cycle for the diagnostics (battle.log, BATTLE_ID).
 *
 * The wrappers (hle.txt) run the original game code unchanged and only record what happened:
 * the battle system's constructor (field -> battle), init3D, the first frame of run() (battle
 * loaded and running), every change of the battle's frame function (its state machine: the
 * previous and the new function address), VBlank work, queued jobs, and the destructor (battle
 * -> field). Names, addresses and field offsets are taken from the CC0 decompilation
 * mlbis-decomp (arm9/include/ov008/clBtlSys.h: frameFn +0xc54, exitFn +0xc58, frameCt +0xc5c,
 * jobHead +0x1ce8, jobTail +0x1cea); the ov008 addresses are the same in BISR's EU and USA
 * configurations. No code is copied. Player/enemy setup, scripts and animations have no hook
 * yet: their functions are not identified in the decompilation (see docs/DIAGNOSTICS.md). */
#include <stdio.h>
#include "recomp.h"
#include "funcs.h"
#include "diag.h"
#include "battle_trace.h"

#define BTL_FRAME_FN 0xc54u
#define BTL_EXIT_FN  0xc58u
#define BTL_FRAME_CT 0xc5cu
#define BTL_JOB_HEAD 0x1ce8u
#define BTL_JOB_TAIL 0x1ceau

static uint32_t btl;                 /* this of the running battle system */
static uint64_t ctor_us, frames;
static uint32_t last_frame_fn;
static int running;

void hle_battle_ctor(CPU *c) {
    uint32_t self = c->r[0];
    diag_battle_begin("field");
    ctor_us = diag_now_us();
    frames = 0;
    running = 0;
    last_frame_fn = 0;
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_INIT_BEGIN",
               "function=clBtlSys::clBtlSys address=0x02063b00 this=0x%08x arg1=%u arg2=%u", self, c->r[1] & 0xffff,
               c->r[2] & 0xffff);
    rc_orig_func_ov008_02063b00(c);
    btl = self;
    diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_INIT_CONSTRUCTED",
               "this=0x%08x frame_fn=0x%08x exit_fn=0x%08x duration_ms=%.2f", self, rd32(self + BTL_FRAME_FN),
               rd32(self + BTL_EXIT_FN), (double)(diag_now_us() - ctor_us) / 1000.0);
}

void hle_battle_init3d(CPU *c) {
    uint64_t t0 = diag_now_us();
    rc_orig_func_ov008_020640a0(c);
    diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_3D_INIT",
               "function=clBtlSys::init3D address=0x020640a0 duration_us=%llu", (unsigned long long)(diag_now_us() - t0));
}

void hle_battle_run(CPU *c) {
    uint32_t self = c->r[0];
    if (!running) {
        running = 1;
        double ms = (double)(diag_now_us() - ctor_us) / 1000.0;
        diag_battle.inits_ok++;
        if (ms > diag_battle.longest_load_ms) diag_battle.longest_load_ms = (unsigned)ms;
        diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_INIT_COMPLETE",
                   "this=0x%08x load_ms=%.1f result=first_frame", self, ms);
        diag_timed_op("battle_load", ms);
        if (self != btl)
            diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_WARN, "BATTLE_SYSTEM_MISMATCH",
                       "constructed=0x%08x running=0x%08x", btl, self);
    }
    uint32_t before = rd32(self + BTL_FRAME_FN);
    rc_orig_func_ov008_02064198(c);
    frames++;
    diag_battle.frames_in_battle++;
    uint32_t after = rd32(self + BTL_FRAME_FN);
    if (after != before || (after != last_frame_fn && frames == 1)) {
        diag_battle.state_changes++;
        diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_STATE_CHANGE",
                   "previous_fn=0x%08x new_fn=0x%08x exit_fn=0x%08x battle_frame=%llu frame_ct=%u", before, after,
                   rd32(self + BTL_EXIT_FN), (unsigned long long)frames, rd32(self + BTL_FRAME_CT));
    }
    last_frame_fn = after;
}

void hle_battle_onvblank(CPU *c) {
    if (DIAG_ON(DIAG_TRACE))
        diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_TRACE, "BATTLE_VBLANK", "battle_frame=%llu",
                   (unsigned long long)frames);
    rc_orig_func_ov008_0206457c(c);
}

void hle_battle_queue_job(CPU *c) {
    uint32_t self = c->r[0], fn = c->r[1];
    rc_orig_func_ov008_02064638(c);
    diag_battle.jobs_queued++;
    if (DIAG_ON(DIAG_TRACE))
        diag_event(DIAG_TRACE, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_TRACE, "BATTLE_JOB_QUEUED",
                   "fn=0x%08x job=0x%08x head=%u tail=%u", fn, c->r[0], rd16(self + BTL_JOB_HEAD), rd16(self + BTL_JOB_TAIL));
    if (!c->r[0])
        DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_WARN, "BATTLE_JOB_QUEUE_FULL",
                     "fn=0x%08x head=%u tail=%u", fn, rd16(self + BTL_JOB_HEAD), rd16(self + BTL_JOB_TAIL));
}

void hle_battle_dtor(CPU *c) {
    uint32_t self = c->r[0];
    uint64_t t0 = diag_now_us();
    diag_event(DIAG_NORMAL, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_CLEANUP_BEGIN",
               "function=clBtlSys::~clBtlSys address=0x02063d58 this=0x%08x battle_frames=%llu", self,
               (unsigned long long)frames);
    rc_orig_func_ov008_02063d58(c);
    diag_battle.cleanups++;
    diag_event(DIAG_DETAILED, DIAG_CPU_ARM9, DIAG_SUB_BATTLE, DIAG_SEV_INFO, "BATTLE_CLEANUP_COMPLETE",
               "duration_ms=%.2f", (double)(diag_now_us() - t0) / 1000.0);
    if (self == btl) { btl = 0; running = 0; diag_battle_end("returned to field"); }
}
