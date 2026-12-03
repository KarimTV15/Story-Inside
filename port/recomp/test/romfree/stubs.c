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
STUB(rc_func_02019a18)
STUB(rc_func_02045cb8)
STUB(rc_func_020471dc)

const RcFuncEntry rc_functable[] = { { 0, 0, 0, 0 } };
const unsigned rc_functable_count = 0;
