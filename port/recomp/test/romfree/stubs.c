/* BISR: ROM-free stubs for the generated functions declared in funcs.h and an
 * empty function table. Only used for compile/link checks without a ROM. */
#include "funcs.h"

#define STUB(name) void name(CPU *c) { (void)c; }
STUB(rc_main)
STUB(rc_CP_SaveContext)
STUB(rc_CP_RestoreContext)
STUB(rc_OS_RescheduleThread)
STUB(rc_orig_OS_SelectThread)
STUB(rc_orig_func_01ff8d18)
STUB(rc_orig_func_0200ef50)
STUB(rc_orig_func_02017758)
STUB(rc_orig_func_0201793c)
STUB(rc_orig_func_020179a4)
STUB(rc_orig_func_020179d8)
STUB(rc_orig_func_02017a54)
STUB(rc_orig_func_02017a88)
STUB(rc_orig_func_02017b0c)
STUB(rc_orig_func_02017b50)
STUB(rc_orig_func_02017b60)
STUB(rc_orig_func_02017ba4)
STUB(rc_orig_func_02017bec)
STUB(rc_orig_func_0201fc40)
STUB(rc_orig_func_0201fc98)
STUB(rc_orig_func_0201f708)
STUB(rc_orig_func_0201fb68)
STUB(rc_orig_func_ov008_02063b00)
STUB(rc_orig_func_020057ac)
STUB(rc_orig_func_ov004_020cf8d0)
STUB(rc_orig_func_ov004_020cf998)
STUB(rc_orig_func_ov129_02070ff0)
STUB(rc_orig_func_ov129_0206e3f0)
STUB(rc_orig_func_ov008_02063d58)
STUB(rc_orig_func_ov008_020640a0)
STUB(rc_orig_func_ov008_02064198)
STUB(rc_orig_func_ov008_0206457c)
STUB(rc_orig_func_ov008_02064638)
STUB(rc_func_02019a18)
STUB(rc_func_02045cb8)
STUB(rc_func_020471dc)

const RcFuncEntry rc_functable[] = { { 0, 0, 0, 0 } };
const unsigned rc_functable_count = 0;
