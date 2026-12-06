"""BISR 0.3.1: single-instruction semantics of recomp.py, synthetic instructions only.

Each case is one ARM instruction in dsd's pre-UAL syntax, followed by "bx lr", in a function
of its own. The real recomp.py translates the made-up assembly, the generated C is compiled
with a tiny flat-RAM harness and run, and registers, NZCV and memory are compared with the
expected ARMv5TE (ARM946E-S) result. No game data is involved.

The fixed cases are regressions for real translation bugs that a differential run against
Unicorn's ARM926 model found (see fuzz mode below):
  * "mrs rd, cpsr" returned only the mode bits, without N/Z/C/V
  * "msr cpsr_f, rm" did not change N/Z/C/V
  * a logical op with S and a rotated immediate (e.g. "movs r0, #0x80000000") did not set C
    from bit 31 of the immediate
  * "ldm rn!, {..., rn, ...}": on ARMv5 the written-back address wins when the base is the
    only register or not the last one (GBATEK, Block Data Transfer; melonDS A_LDM)

Fuzz mode (needs the Python package "unicorn" >= 2.1 and llvm-mc; not run in CI):
    python port/recomp/test/test_recomp_semantics.py --fuzz 3000 1
generates random data-processing, multiply, load/store, LDM/STM, SWP and MRS/MSR
instructions, assembles the UAL spelling with llvm-mc for Unicorn and the dsd spelling for
recomp.py, runs both and reports every difference.
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
RECOMP = HERE.parent
CODE = 0x02000000
RAMSZ = 0x400000
RAM_BASE = 0x02100000


def pattern_byte(a):
    i = a - 0x02000000
    return ((i * 2654435761) >> 13) & 0xff


def pattern():
    return bytes(((i * 2654435761) >> 13) & 0xff for i in range(RAMSZ))


def pat32(a):
    return sum(pattern_byte(a + k) << (8 * k) for k in range(4))


def find_cc():
    return os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")


def build_and_run(cases, tmp):
    """cases: list of (dsd_line, regs[16], flags_nzcv). Returns per case dict r/f/w/other."""
    root = tmp / "root"
    (root / "recomp").mkdir(parents=True)
    (root / "recomp" / "hle.txt").write_text("")
    work = tmp / "work"
    (work / "config" / "eur" / "arm9").mkdir(parents=True)
    (work / "build" / "asm" / "main").mkdir(parents=True)
    syms, asm = [], ["    .text"]
    for i, (d, _, _) in enumerate(cases):
        a = CODE + 0x10 * i
        name = f"func_{a:08x}"
        syms.append(f"{name} kind:function(arm,size=0x8) addr:0x{a:08x}")
        asm += [f"    arm_func_start {name}", f"{name}: ; 0x{a:08x}", f"    {d}", "    bx lr",
                f"    arm_func_end {name}", ""]
    (work / "config" / "eur" / "arm9" / "symbols.txt").write_text("\n".join(syms) + "\n")
    (work / "build" / "asm" / "main" / "synthetic.s").write_text("\n".join(asm) + "\n")
    r = subprocess.run([sys.executable, str(RECOMP / "recomp.py"), str(root), "--work", str(work)],
                       capture_output=True, text=True)
    if r.returncode:
        raise AssertionError("recomp.py failed:\n" + r.stdout[-3000:] + r.stderr[-3000:])
    rec = work / "build" / "recomp"
    h = ['#include <stdio.h>', '#include <string.h>', '#include "recomp.h"', '#include "funcs.h"',
         f'static uint8_t ram[{RAMSZ}], pristine[{RAMSZ}];',
         'static uint8_t *P(uint32_t a){ a -= 0x02000000u; return a < sizeof ram ? &ram[a] : 0; }',
         'uint8_t rd8(uint32_t a){ uint8_t*p=P(a); return p?*p:0; }',
         'uint16_t rd16(uint32_t a){ a&=~1u; return (uint16_t)(rd8(a)|rd8(a+1)<<8); }',
         'uint32_t rd32(uint32_t a){ uint32_t r=a&3; a&=~3u; uint32_t v=rd8(a)|rd8(a+1)<<8|rd8(a+2)<<16|'
         '(uint32_t)rd8(a+3)<<24; return ROR32(v,r*8); }',
         'static void W(uint32_t a,uint32_t v,int n){ printf("W %08x %d %08x\\n",a,n,v); '
         'for(int i=0;i<n;i++){uint8_t*p=P(a+i); if(p)*p=(uint8_t)(v>>(8*i));} }',
         'void wr8(uint32_t a,uint32_t v){W(a,v&0xff,1);} void wr16(uint32_t a,uint32_t v){W(a&~1u,v&0xffff,2);} '
         'void wr32(uint32_t a,uint32_t v){W(a&~3u,v,4);}',
         'void rc_call_indirect(CPU*c,uint32_t a){(void)c;printf("CALL %08x\\n",a);} '
         'void rc_jump_indirect(CPU*c,uint32_t a){(void)c;printf("JUMP %08x\\n",a);}',
         'void rc_spin(CPU*c,uint32_t l,uint32_t n){(void)c;(void)l;(void)n;} '
         'void rc_fallthrough(CPU*c,uint32_t a){(void)c;printf("FALL %08x\\n",a);}',
         'void rc_swi(CPU*c,uint32_t n){(void)c;(void)n;} uint32_t rc_mrs(CPU*c,int s){(void)s;return c->cpsr_ctrl;} '
         'void rc_msr(CPU*c,const char*f,uint32_t v){(void)f;c->cpsr_ctrl=v;}',
         'uint32_t rc_mrc(CPU*c,int a,int b,int d,int e){(void)c;(void)a;(void)b;(void)d;(void)e;return 0;} '
         'void rc_mcr(CPU*c,int a,int b,int d,int e,uint32_t v){(void)c;(void)a;(void)b;(void)d;(void)e;(void)v;}',
         'void rc_todo(CPU*c,const char*w){(void)c;printf("TODO %s\\n",w);}',
         'typedef struct { RcFunc fn; uint32_t r[16]; uint32_t f; } Case;',
         'static const Case cases[] = {']
    for i, (_, regs, fl) in enumerate(cases):
        h.append("  { rc_func_%08x, {%s}, %d }," % (CODE + 0x10 * i, ",".join(f"0x{v:08x}u" for v in regs), fl))
    h += ['};',
          'int main(int argc, char **argv){ (void)argc; FILE*f=fopen(argv[1],"rb"); '
          'if(!f||fread(pristine,1,sizeof pristine,f)!=sizeof pristine) return 2; fclose(f);',
          ' for(unsigned i=0;i<sizeof cases/sizeof cases[0];i++){ memcpy(ram,pristine,sizeof ram); CPU c; memset(&c,0,sizeof c);',
          '  memcpy(c.r,cases[i].r,sizeof c.r); c.n=cases[i].f>>3&1; c.z=cases[i].f>>2&1; c.cf=cases[i].f>>1&1; '
          'c.v=cases[i].f&1; c.cpsr_ctrl=0x1f;',
          '  printf("CASE %u\\n",i); cases[i].fn(&c);',
          '  printf("R"); for(int k=0;k<15;k++) printf(" %08x",c.r[k]); printf(" F %u%u%u%u\\n",c.n,c.z,c.cf,c.v); }',
          ' return 0; }']
    (rec / "harness_sem.c").write_text("\n".join(h) + "\n")
    (rec / "pattern.bin").write_bytes(pattern())
    exe = rec / ("sem.exe" if os.name == "nt" else "sem")
    cc = subprocess.run([find_cc(), "-std=c11", "-O1", "-w", "-I", str(RECOMP / "include"), "-I", str(rec),
                         "-o", str(exe), str(rec / "main.c"), str(rec / "harness_sem.c")],
                        capture_output=True, text=True)
    if cc.returncode:
        raise AssertionError("compile failed:\n" + cc.stderr[:4000])
    out = subprocess.run([str(exe), str(rec / "pattern.bin")], capture_output=True, text=True).stdout
    res, cur = {}, None
    for line in out.splitlines():
        if line.startswith("CASE"):
            cur = int(line.split()[1])
            res[cur] = {"w": {}, "other": []}
        elif line.startswith("W "):
            _, a, n, v = line.split()
            a, v = int(a, 16), int(v, 16)
            for k in range(int(n)):
                res[cur]["w"][a + k] = (v >> (8 * k)) & 0xff
        elif line.startswith("R "):
            p = line.split()
            res[cur]["r"] = [int(x, 16) for x in p[1:16]]
            res[cur]["f"] = p[17]
        elif cur is not None:
            res[cur]["other"].append(line)
    return res


def regs(**kw):
    r = [0] * 16
    r[13] = 0x023f0000
    r[14] = 0xdeadbeef
    for k, v in kw.items():
        r[int(k[1:])] = v
    return r


B = RAM_BASE + 0x100
# (dsd instruction, input regs, input NZCV, expected changed regs, expected NZCV, expected 32-bit stores)
FIXED = [
    ("mrs r0, cpsr", regs(), 0b1010, {0: 0xa000001f}, "1010", {}),
    ("mrs r3, cpsr", regs(), 0b0101, {3: 0x5000001f}, "0101", {}),
    ("msr cpsr_f, r1", regs(r1=0x50000000), 0b1010, {}, "0101", {}),
    ("msr cpsr_f, r1", regs(r1=0xf0000000), 0b0000, {}, "1111", {}),
    ("movs r0, #0x80000000", regs(), 0b0000, {0: 0x80000000}, "1010", {}),
    ("movs r0, #0xff", regs(), 0b0010, {0: 0xff}, "0010", {}),
    ("ands r0, r1, #0xf0000000", regs(r1=0x12345678), 0b0000, {0: 0x10000000}, "0010", {}),
    ("mvns r0, #0x3fc00000", regs(), 0b0010, {0: 0xc03fffff}, "1000", {}),
    # LDM with writeback, base in the list
    ("ldmia r8!, {r0, r8}", regs(r8=B), 0, {0: pat32(B), 8: pat32(B + 4)}, "0000", {}),
    ("ldmia r8!, {r8, r9}", regs(r8=B), 0, {8: B + 8, 9: pat32(B + 4)}, "0000", {}),
    ("ldmia r8!, {r8}", regs(r8=B), 0, {8: B + 4}, "0000", {}),
    ("ldmdb r9!, {r1, r9, r10}", regs(r9=B), 0,
     {1: pat32(B - 12), 9: B - 12, 10: pat32(B - 4)}, "0000", {}),
    ("ldmia r8, {r0, r8}", regs(r8=B), 0, {0: pat32(B), 8: pat32(B + 4)}, "0000", {}),
    # STM with writeback, base in the list: ARMv5 stores the old base
    ("stmia r8!, {r0, r8}", regs(r0=0x11111111, r8=B), 0, {8: B + 8}, "0000", {B: 0x11111111, B + 4: B}),
    ("stmia r8!, {r8, r9}", regs(r8=B, r9=0x22222222), 0, {8: B + 8}, "0000", {B: B, B + 4: 0x22222222}),
]


class FixedSemantics(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not find_cc():
            raise unittest.SkipTest("no C compiler")
        cls.tmp = Path(tempfile.mkdtemp(prefix="bisr_sem_"))
        cls.res = build_and_run([(d, r, f) for d, r, f, *_ in FIXED], cls.tmp)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_cases(self):
        for i, (d, r_in, _f, exp_r, exp_f, exp_w) in enumerate(FIXED):
            with self.subTest(insn=d):
                got = self.res[i]
                self.assertEqual(got["other"], [])
                want = list(r_in[:15])
                for k, v in exp_r.items():
                    want[k] = v
                self.assertEqual([f"{v:08x}" for v in got["r"]], [f"{v:08x}" for v in want])
                self.assertEqual(got["f"], exp_f)
                stores = {}
                for a, v in exp_w.items():
                    for k in range(4):
                        stores[a + k] = (v >> (8 * k)) & 0xff
                self.assertEqual(got["w"], stores)


# ---------------------------------------------------------------- fuzz mode (local only)
CONDS = ["eq", "ne", "cs", "cc", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", ""]
DP = ["and", "eor", "sub", "rsb", "add", "adc", "sbc", "rsc", "tst", "teq", "cmp", "cmn", "orr", "mov", "bic", "mvn"]
R = [f"r{i}" for i in range(13)]
BASES = ["r8", "r9", "r10", "r11"]


def rnd_imm(rng):
    v = rng.randrange(256)
    rot = rng.choice([0, 0, 0, rng.randrange(16)])
    return ((v >> (2 * rot)) | (v << (32 - 2 * rot))) & 0xffffffff if rot else v


def op2(rng):
    k = rng.randrange(8)
    if k == 0:
        v = rnd_imm(rng)
        return f"#0x{v:x}", f"#{v}"
    rm = rng.choice(R)
    if k == 1:
        return rm, rm
    if k in (2, 3, 4, 5):
        sh = ["lsl", "lsr", "asr", "ror"][k - 2]
        n = rng.randrange(1, 32) if sh in ("lsl", "ror") else rng.randrange(1, 33)
        return f"{rm}, {sh} #0x{n:x}", f"{rm}, {sh} #{n}"
    if k == 6:
        return f"{rm}, rrx", f"{rm}, rrx"
    sh = rng.choice(["lsl", "lsr", "asr", "ror"])
    rs = rng.choice(R)
    return f"{rm}, {sh} {rs}", f"{rm}, {sh} {rs}"


def gen_dp(rng):
    op, c, ss = rng.choice(DP), rng.choice(CONDS), rng.choice(["", "s"])
    o_d, o_u = op2(rng)
    if op in ("tst", "teq", "cmp", "cmn"):
        rn = rng.choice(R)
        return f"{op}{c} {rn}, {o_d}", f"{op}{c} {rn}, {o_u}"
    rd = rng.choice(R)
    if op in ("mov", "mvn"):
        return f"{op}{c}{ss} {rd}, {o_d}", f"{op}{ss}{c} {rd}, {o_u}"
    rn = rng.choice(R)
    return f"{op}{c}{ss} {rd}, {rn}, {o_d}", f"{op}{ss}{c} {rd}, {rn}, {o_u}"


def gen_mul(rng):
    c, ss, k = rng.choice(CONDS), rng.choice(["", "s"]), rng.randrange(8)
    g = rng.sample(R, 4)
    if k == 0:
        return f"mul{c}{ss} {g[0]}, {g[1]}, {g[2]}", f"mul{ss}{c} {g[0]}, {g[1]}, {g[2]}"
    if k == 1:
        return f"mla{c}{ss} {g[0]}, {g[1]}, {g[2]}, {g[3]}", f"mla{ss}{c} {g[0]}, {g[1]}, {g[2]}, {g[3]}"
    if k < 6:
        op = ["umull", "smull", "umlal", "smlal"][k - 2]
        return f"{op}{c}{ss} {g[0]}, {g[1]}, {g[2]}, {g[3]}", f"{op}{ss}{c} {g[0]}, {g[1]}, {g[2]}, {g[3]}"
    if k == 6:
        xy, op = rng.choice(["bb", "bt", "tb", "tt"]), rng.choice(["smul", "smla"])
        extra = f", {g[3]}" if op == "smla" else ""
        s = f"{op}{xy}{c} {g[0]}, {g[1]}, {g[2]}{extra}"
        return s, s
    y, op = rng.choice("bt"), rng.choice(["smulw", "smlaw"])
    extra = f", {g[3]}" if op == "smlaw" else ""
    s = f"{op}{y}{c} {g[0]}, {g[1]}, {g[2]}{extra}"
    return s, s


def gen_ldst(rng):
    c, op = rng.choice(CONDS), rng.choice(["ldr", "str"])
    sz = rng.choice(["", "b", "h", "sb", "sh", "d"] if op == "ldr" else ["", "b", "h", "d"])
    rn = rng.choice(BASES)
    if sz == "d":
        rt = rng.choice(["r0", "r2", "r4", "r6"])
        lst = f"{rt}, r{int(rt[1:]) + 1}"
    else:
        lst = rng.choice(R[:8])
    small = sz in ("h", "sb", "sh", "d")
    mode, sign = rng.randrange(3), rng.choice(["", "-"])
    if rng.random() < 0.5:
        al = 8 if sz == "d" else 2 if sz in ("h", "sh") else 1 if sz in ("b", "sb") else 4
        v = rng.randrange(256 if small else 4096) & ~(al - 1)
        off_d, off_u = f"#{sign}0x{v:x}", f"#{sign}{v}"
    elif small or rng.random() < 0.5:
        off_d = off_u = f"{sign}r12"
    else:
        n = rng.randrange(1, 8)
        off_d, off_u = f"{sign}r12, lsl #0x{n:x}", f"{sign}r12, lsl #{n}"
    md, mu = [(f"[{rn}, {off_d}]", f"[{rn}, {off_u}]"), (f"[{rn}, {off_d}]!", f"[{rn}, {off_u}]!"),
              (f"[{rn}], {off_d}", f"[{rn}], {off_u}")][mode]
    return f"{op}{c}{sz} {lst}, {md}", f"{op}{sz}{c} {lst}, {mu}"


def gen_ldm(rng):
    c, op, mode = rng.choice(CONDS), rng.choice(["ldm", "stm"]), rng.choice(["ia", "ib", "da", "db"])
    rn, wb = rng.choice(BASES), rng.random() < 0.5
    pool = R if rng.random() < 0.3 else [r for r in R if r != rn]
    regs_ = sorted(rng.sample(pool, rng.randrange(1, 6)), key=lambda r: int(r[1:]))
    if wb and rn in regs_ and (op == "ldm" or regs_[0] != rn):
        # UNPREDICTABLE in the ARM ARM: STM rn! with rn not first, LDM rn! with rn in the list.
        # The ARM9 rule for the latter is in the fixed cases; Unicorn (QEMU) keeps the loaded
        # value there, which is not what the ARM946E-S does (GBATEK, melonDS A_LDM).
        regs_.remove(rn)
    if not regs_:
        regs_ = ["r0"]
    lst = "{" + ", ".join(regs_) + "}"
    return f"{op}{c}{mode} {rn}{'!' if wb else ''}, {lst}", f"{op}{mode}{c} {rn}{'!' if wb else ''}, {lst}"


def gen_swp(rng):
    c, b, rn = rng.choice(CONDS), rng.choice(["", "b"]), rng.choice(BASES)
    a, d = rng.choice(R[:8]), rng.choice(R[:8])
    return f"swp{c}{b} {a}, {d}, [{rn}]", f"swp{b}{c} {a}, {d}, [{rn}]"


def gen_psr(rng):
    c = rng.choice(CONDS)
    if rng.randrange(2):
        rd = rng.choice(R)
        return f"mrs{c} {rd}, cpsr", f"mrs{c} {rd}, apsr"
    rm = rng.choice(R)
    return f"msr{c} cpsr_f, {rm}", f"msr{c} apsr_nzcvq, {rm}"


GENS = [(gen_dp, 40), (gen_mul, 12), (gen_ldst, 25), (gen_ldm, 12), (gen_swp, 3), (gen_psr, 3)]


def pick(rng):
    x = rng.randrange(sum(w for _, w in GENS))
    for g, w in GENS:
        if x < w:
            return g(rng)
        x -= w


def assemble(lines):
    r = subprocess.run(["llvm-mc", "-triple=armv5te", "-mattr=+v5te", "-show-encoding"],
                       input="\n".join(lines) + "\n", capture_output=True, text=True)
    enc = [bytes(int(x, 16) for x in m.group(1).split(","))
           for m in (re.search(r"encoding: \[(.*)\]", l) for l in r.stdout.splitlines()) if m]
    return enc if r.returncode == 0 and len(enc) == len(lines) else None


def fuzz(n, seed):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_MEM_WRITE
    from unicorn import arm_const as A
    rng = random.Random(seed)
    pairs = [pick(rng) for _ in range(n)]
    enc = assemble([u for _, u in pairs])
    if enc is None:
        good = []
        for d, u in pairs:
            e = assemble([u])
            if e:
                good.append((d, u, e[0]))
        cases = good
    else:
        cases = [(d, u, e) for (d, u), e in zip(pairs, enc)]
    states = []
    for _ in cases:
        r = [[0, 0xffffffff, 0x80000000, rng.randrange(40), rng.getrandbits(32), rng.getrandbits(32)][rng.randrange(6)]
             for _ in range(16)]
        for i in (8, 9, 10, 11):
            r[i] = RAM_BASE + (rng.randrange(0xf0000) & ~7)
        r[12], r[13], r[14], r[15] = rng.randrange(0x80) * 8, 0x023f0000, 0xdeadbeef, 0
        states.append((r, rng.randrange(16)))
    tmp = Path(tempfile.mkdtemp(prefix="bisr_fuzz_"))
    try:
        cres = build_and_run([(d, r, f) for (d, _, _), (r, f) in zip(cases, states)], tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    pat = pattern()
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM_926)
    mu.mem_map(0x02000000, RAMSZ)
    writes = {}
    mu.hook_add(UC_HOOK_MEM_WRITE, lambda uc, acc, addr, size, value, ud:
                writes.update({addr + k: (value >> (8 * k)) & 0xff for k in range(size)}))
    ids = [A.UC_ARM_REG_R0 + i for i in range(13)] + [A.UC_ARM_REG_SP, A.UC_ARM_REG_LR]
    bad = 0
    for i, ((d, u, e), (r, fl)) in enumerate(zip(cases, states)):
        mu.mem_write(0x02000000, pat)
        a = CODE + 0x10 * i
        mu.mem_write(a, e)
        # CPSR first: switching to System mode banks SP/LR, so they must be written after it
        mu.reg_write(A.UC_ARM_REG_CPSR, (fl << 28) | 0x1f)
        for k, rid in enumerate(ids):
            mu.reg_write(rid, r[k])
        writes.clear()
        mu.emu_start(a, a + 4, count=1)
        ur = [mu.reg_read(rid) for rid in ids]
        cp = mu.reg_read(A.UC_ARM_REG_CPSR)
        uf = "".join(str((cp >> b) & 1) for b in (31, 30, 29, 28))
        c = cres.get(i, {})
        msgs = list(c.get("other", []))
        if "r" not in c:
            msgs.append("no C result")
        else:
            msgs += [f"r{k} C={c['r'][k]:08x} UC={ur[k]:08x}" for k in range(15) if c["r"][k] != ur[k]]
            if c["f"] != uf:
                msgs.append(f"NZCV C={c['f']} UC={uf}")
            for addr in sorted(set(writes) | set(c["w"])):
                cv = c["w"].get(addr, pat[addr - 0x02000000])
                uv = writes.get(addr, pat[addr - 0x02000000])
                if cv != uv:
                    msgs.append(f"mem {addr:08x} C={cv:02x} UC={uv:02x}")
                    break
        if msgs:
            bad += 1
            if bad <= 60:
                print(f"#{i} {d}   [in: " + " ".join(f"{v:08x}" for v in r[:13]) + f" nzcv={fl:04b}]")
                for m in msgs[:4]:
                    print("     ", m)
    print(f"{len(cases)} cases, {bad} mismatches")
    return bad


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--fuzz":
        n = int(sys.argv[2]) if len(sys.argv) > 2 else 2000
        s = int(sys.argv[3]) if len(sys.argv) > 3 else 1
        sys.exit(1 if fuzz(n, s) else 0)
    unittest.main()
