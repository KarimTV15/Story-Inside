/* BISR: ROM-free stand-in for the generated build/recomp/funcs.h.
 *
 * Declares only the generated functions that the runtime calls directly, so
 * the complete runtime (and the SDL frontend) can be compiled and linked in CI
 * without a ROM. The program built this way cannot run the game. */
#pragma once
#include "recomp.h"

void rc_main(CPU *c);
void rc_CP_SaveContext(CPU *c);
void rc_CP_RestoreContext(CPU *c);
void rc_OS_RescheduleThread(CPU *c);
void rc_orig_OS_SelectThread(CPU *c);
void rc_orig_func_01ff8d18(CPU *c);
void rc_orig_func_0200ef50(CPU *c);
/* BISR 0.2.10: originals of the game's save functions (save_trace.c) */
void rc_orig_func_02017758(CPU *c);
void rc_orig_func_0201793c(CPU *c);
void rc_orig_func_020179a4(CPU *c);
void rc_orig_func_020179d8(CPU *c);
void rc_orig_func_02017a54(CPU *c);
void rc_orig_func_02017a88(CPU *c);
void rc_orig_func_02017b0c(CPU *c);
void rc_orig_func_02017b50(CPU *c);
void rc_orig_func_02017b60(CPU *c);
void rc_orig_func_02017ba4(CPU *c);
void rc_orig_func_02017bec(CPU *c);
void rc_orig_func_0201fc40(CPU *c);   /* BISR 0.3.1: game_guards.c */
void rc_orig_func_0201fc98(CPU *c);
/* BISR 0.3.2: battle_trace.c, game_guards.c */
void rc_orig_func_0201f708(CPU *c);
void rc_orig_func_0201fb68(CPU *c);
void rc_orig_func_ov008_02063b00(CPU *c);
/* BISR 0.3.3: save_trace.c (way to the save screen) */
void rc_orig_func_020057ac(CPU *c);
void rc_orig_func_ov004_020cf8d0(CPU *c);
void rc_orig_func_ov004_020cf998(CPU *c);
void rc_orig_func_ov129_02070ff0(CPU *c);
void rc_orig_func_ov129_0206e3f0(CPU *c);
void rc_orig_func_ov008_02063d58(CPU *c);
void rc_orig_func_ov008_020640a0(CPU *c);
void rc_orig_func_ov008_02064198(CPU *c);
void rc_orig_func_ov008_0206457c(CPU *c);
void rc_orig_func_ov008_02064638(CPU *c);
void rc_func_02019a18(CPU *c);
void rc_func_02045cb8(CPU *c);
void rc_func_020471dc(CPU *c);
