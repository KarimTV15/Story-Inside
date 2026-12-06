"""BISR 0.3.0: hidden function entries (recomp.find_hidden_entries), synthetic assembly only.

The owner's game.log (USA build, 0.2.9) had 1392 indirect calls with no target, e.g.
0x020d13c8: slot +8 of an ov004 C++ vtable, inside func_ov004_020d13b8 (size 0x50) in the EU
and USA configurations. dsd merged two functions because nothing pointed at the second one
with a relocation. recomp.py now gives code after an unconditional return or branch, that no
branch of the function reaches, an entry of its own in the table of indirect-call targets.

The test writes a tiny assembly tree in dsd's format (made-up code, no game data), runs the
real recomp.py on it, checks which addresses became entries and compiles the generated C.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
RECOMP = HERE.parent

ASM = """\
    .text
    arm_func_start func_ov004_020d13b8
func_ov004_020d13b8: ; 0x020d13b8
    ldr r0, [r0, #0x10]
    add r0, r0, #1
    str r0, [r1]
    bx lr
    ldr r1, [r0, #0xc]
    cmp r1, #0
    movne r0, #1
    bxne lr
    mov r0, #2
    bx lr
    arm_func_end func_ov004_020d13b8

    arm_func_start func_ov004_020d1500
func_ov004_020d1500: ; 0x020d1500
    mov r2, #0
.L_020d1504:
    add r2, r2, #1
    cmp r2, r0
    blt .L_020d1504
    b .L_020d151c
    mov r0, #7
.L_020d1518:
    bx lr
.L_020d151c:
    cmp r0, #2
    addls pc, pc, r0, lsl #0x2
    b .L_020d1518
    b .L_020d1518
    b .L_020d1518
    b .L_020d1518
    arm_func_end func_ov004_020d1500

    arm_func_start func_ov004_020d1540
func_ov004_020d1540: ; 0x020d1540
    and r3, r0, #3
    add ip, pc, #0x0
    add pc, ip, r3, lsl #0x2
    b .L_020d155c
    b .L_020d1564
    b .L_020d155c
    b .L_020d1564
.L_020d155c:
    mov r0, #1
    bx lr
.L_020d1564:
    mov r0, #2
    bx lr
    arm_func_end func_ov004_020d1540

    arm_func_start func_ov004_020d1580
func_ov004_020d1580: ; 0x020d1580
    cmp r0, #0
    bmi #-0x1b4
    beq #0x100
    bx lr
    arm_func_end func_ov004_020d1580
"""

SYMS = """\
func_ov004_020d13b8 kind:function(arm,size=0x28) addr:0x020d13b8
func_ov004_020d1500 kind:function(arm,size=0x38) addr:0x020d1500
func_ov004_020d1540 kind:function(arm,size=0x2c) addr:0x020d1540
func_ov004_020d1580 kind:function(arm,size=0x10) addr:0x020d1580
"""


class HiddenEntries(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix="bisr_entries_"))
        root = cls.tmp / "root"
        (root / "recomp").mkdir(parents=True)
        shutil.copy(RECOMP / "hle.txt", root / "recomp" / "hle.txt")
        work = cls.tmp / "work"
        cfg = work / "config" / "eur" / "arm9" / "overlays" / "ov004"
        cfg.mkdir(parents=True)
        (cfg / "symbols.txt").write_text(SYMS)
        asm = work / "build" / "asm" / "ov004"
        asm.mkdir(parents=True)
        (asm / "synthetic.s").write_text(ASM)
        r = subprocess.run([sys.executable, str(RECOMP / "recomp.py"), str(root), "--work", str(work)],
                           capture_output=True, text=True)
        cls.log = r.stdout + r.stderr
        if r.returncode != 0:
            raise AssertionError("recomp.py failed:\n" + cls.log)
        cls.out = work / "build" / "recomp"
        cls.table = (cls.out / "functable.c").read_text()

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_hidden_entry_after_return(self):
        # 0x020d13c8 follows "bx lr" and no branch goes there: a vtable target
        self.assertIn("0x020d13c8u, 4, rc_func_ov004_020d13b8__e020d13c8", self.table)
        self.assertIn('"func_ov004_020d13b8+0x10"', self.table)
        code = (self.out / "ov004.c").read_text()
        self.assertIn("case 0x020d13c8u: goto I_020d13c8;", code)

    def test_no_entry_after_conditional_return(self):
        # "bxne lr" may continue: 0x020d13d8 is part of the function
        self.assertNotIn("020d13d8", self.table)

    def test_branch_targets_and_jump_tables_are_not_entries(self):
        self.assertNotIn("020d1518", self.table)   # reached by branches
        self.assertNotIn("020d151c", self.table)   # reached by "b .L_020d151c"
        for a in ("020d1528", "020d152c", "020d1530", "020d1534"):   # jump-table rows
            self.assertNotIn(a, self.table)

    def test_dead_code_after_branch_is_an_entry(self):
        # "mov r0, #7" after "b": nothing in the function reaches it
        self.assertIn("rc_func_ov004_020d1500__e020d1514", self.table)

    def test_computed_jump_through_register(self):
        # "add pc, ip, r3, lsl #0x2" was a TODO (skipped); now a switch over the function
        code = (self.out / "ov004.c").read_text()
        body = code.split("func_ov004_020d1540 @")[1]
        self.assertNotIn("RC_TODO", body)
        self.assertIn("uint32_t tgt = ((c->r[12] + (c->r[3] << 2)) & ~3u);", body)
        self.assertIn("case 0x020d1550u: goto I_020d1550;", body)

    def test_raw_offset_branches(self):
        # BISR 0.3.1: "bmi #0x954" was an untranslated TODO in the owner's EU log
        code = (self.out / "ov004.c").read_text()
        body = code.split("func_ov004_020d1580 @")[1]
        self.assertNotIn("RC_TODO", body)
        # into the middle of another function: its entry 0x020d13d0
        self.assertIn("rc_func_ov004_020d13b8__at(c, 0x020d13d0u); return;", body)
        self.assertIn("case 0x020d13d0u: goto I_020d13d0;", code)
        # to no known code: through the runtime table, which logs it
        self.assertIn("rc_call_indirect(c, 0x020d1688u); return;", body)

    def test_count_reported(self):
        self.assertIn("Versteckte Einstiege (BISR 0.3.0, ueber Zeiger erreichbar): 2", self.log)

    def test_generated_c_compiles(self):
        cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
        if not cc:
            self.skipTest("no C compiler")
        for name in ("ov004.c", "functable.c"):
            r = subprocess.run([cc, "-std=c11", "-fsyntax-only", "-I", str(RECOMP / "runtime"),
                                "-I", str(RECOMP / "include"), "-I", str(self.out), str(self.out / name)],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, name + ":\n" + r.stderr)


if __name__ == "__main__":
    unittest.main()
