"""Checks a built BISR-Windows-x64.zip on Windows without any ROM (used by CI).

1. unpacks the zip
2. BISR.exe --selftest-full: every bundled file present and matching tools/manifest.txt, and
   the package contains no compiler (w64devkit is downloaded, never bundled: BISR 0.2.6)
3. BISR.exe --fetch-toolchain (portable mode) downloads w64devkit from its official release,
   checks its SHA-256 and extracts it, the same code path as BUILD GAME; then every tool
   starts (dsd, Ninja, GCC, Python)
4. the bundled GCC + SDL3 compile and link the complete game runtime the same way
   recomp/setup_game.py does, against ROM-free stubs instead of recompiled game code,
   and the result starts (without arguments it prints its usage, exit code 2)
5. setup_game.py rejects a synthetic non-game ROM (exit code 3) after "stage verify"
   4b. recomp/gen_ninja.py --gcc + Ninja compile a C file with the downloaded GCC
6. setup_game.py asks for an ARM7 BIOS for a synthetic CLJP dump with an encrypted secure area (exit 4)
7. the same for a synthetic CLJE (USA) dump, which is identified as USA and marked untested (0.2.8)

Usage: python scripts/smoke_test_package.py <BISR-Windows-x64.zip> <scratch folder>
"""
import os, shutil, struct, subprocess, sys, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def run(cmd, expect=0, **kw):
    print(">", " ".join(str(c) for c in cmd), flush=True)
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, errors="replace", **kw)
    out = (p.stdout + p.stderr).strip()
    print("\n".join(out.splitlines()[-15:]))
    if expect is not None and p.returncode != expect:
        sys.exit(f"FAILED: exit code {p.returncode}, expected {expect}")
    return p.returncode, out


def crc16(d):
    c = 0xFFFF
    for b in d:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if c & 1 else c >> 1
    return c


def main():
    zpath, scratch = Path(sys.argv[1]), Path(sys.argv[2]).resolve()
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True)
    with zipfile.ZipFile(zpath) as z:
        z.extractall(scratch)
    app = scratch / "BISR-Windows-x64"
    tools = app / "tools"

    print("== 2. self-test")
    if (tools / "w64devkit").exists():
        sys.exit("FAILED: the package contains w64devkit; it must be downloaded by BISR.exe instead")
    run([app / "BISR.exe", "--selftest-full"])
    print((app / "selftest.txt").read_text())

    print("== 3. compiler download (BISR.exe --fetch-toolchain) and tools start")
    (app / "portable.txt").write_text("")
    code, _ = run([app / "BISR.exe", "--fetch-toolchain"], expect=None, timeout=900)
    print((app / "data" / "toolchain.txt").read_text())
    if code != 0:
        sys.exit(f"FAILED: --fetch-toolchain exit code {code}")
    devkit = next((app / "data" / "toolchain").glob("w64devkit-*")) / "w64devkit"
    run([tools / "dsd.exe", "--version"])
    run([tools / "ninja.exe", "--version"])
    gcc = devkit / "bin" / "gcc.exe"
    run([gcc, "--version"])
    py = tools / "python" / "python.exe"
    run([py, "-I", "-c", "import sys, hashlib, json, zipfile; print(sys.version)"])
    run([py, "-I", app / "recomp" / "setup_game.py", "--help"])

    print("== 4. downloaded GCC + bundled SDL3 build the runtime (ROM-free stubs)")
    sdl = next(tools.glob("SDL3-*")) / "x86_64-w64-mingw32"
    rt = app / "recomp" / "runtime"
    stubs = ROOT / "port" / "recomp" / "test" / "romfree"
    sources = ["boot_test.c", "sched.c", "threads_hle.c", "arm7_hle.c", "card.c", "vram.c", "render2d.c",
               "gpu3d.c", "smc.c", "png.c", "hostprof.c", "sound.c", "frontend_sdl.c", "arm7_spi.c",
               "input_map.c", "bisr_io.c", "restart.c", "text_speed.c", "save_trace.c", "game_guards.c",
               "diag.c", "battle_trace.c"]
    out = scratch / "romfree"
    out.mkdir()
    env = dict(os.environ, PATH=str(gcc.parent) + os.pathsep + os.environ["PATH"])
    run([gcc, "-O1", "-w", "-DRC_TRACE", "-DPLATFORM_SDL", "-I", app / "recomp" / "include", "-I", stubs,
         "-I", rt, "-I", sdl / "include", "-o", out / "bis_pc_romfree.exe", *[rt / s for s in sources],
         stubs / "stubs.c", "-L", sdl / "lib", "-lSDL3", "-lwinmm"], env=env)
    shutil.copy2(sdl / "bin" / "SDL3.dll", out / "SDL3.dll")
    # Without arguments the program loads (incl. SDL3.dll) and stops with its usage message, exit 2.
    run([out / "bis_pc_romfree.exe"], expect=2, timeout=60)
    print("runtime program starts and loads SDL3.dll")

    print("== 4b. gen_ninja.py + Ninja compile with the downloaded GCC (path with a space)")
    rc = scratch / "ninja test" / "build" / "recomp"
    rc.mkdir(parents=True)
    (rc / "unit.c").write_text("int bisr_unit(int x) { return x * 2; }\n")
    run([py, "-I", app / "recomp" / "gen_ninja.py", app, "-O1", "--work", scratch / "ninja test", "--gcc", gcc])
    run([tools / "ninja.exe", "-C", rc], env=env)
    if not (rc / "obj" / "unit.o").exists():
        sys.exit("FAILED: gen_ninja.py/Ninja did not compile with the downloaded GCC")

    print("== 5. build script rejects a non-game ROM")
    h = bytearray(0x200)
    h[0:9] = b"SYNTHETIC"
    h[0x0C:0x10] = b"TEST"
    h[0x15E:0x160] = struct.pack("<H", crc16(h[:0x15E]))
    rom = scratch / "synthetic.nds"
    rom.write_bytes(bytes(h) + bytes(1 << 20))
    code, text = run([py, "-I", app / "recomp" / "setup_game.py", "--rom", rom, "--root", app,
                      "--work", scratch / "work", "--tag", "smoke", "--devkit", devkit], expect=3)
    if "stage verify" not in text or "not Mario & Luigi" not in text:
        sys.exit("FAILED: expected the verify stage and the wrong-game message")

    print("== 6. an alternate dump with an encrypted secure area asks for the ARM7 BIOS")
    h = bytearray(0x200)
    h[0:12] = b"MARIO&LUIGI3"
    h[0x0C:0x10] = b"CLJP"
    struct.pack_into("<I", h, 0x20, 0x4000)
    struct.pack_into("<I", h, 0x80, 0x8000)
    h[0x15E:0x160] = struct.pack("<H", crc16(h[:0x15E]))
    rom = scratch / "synthetic-cljp.nds"
    with open(rom, "wb") as f:
        f.write(h)
        f.seek(0x4000)
        f.write(bytes((i * 37 + 11) % 255 + 1 for i in range(0x800)))   # looks encrypted
        f.truncate(134217728)                                           # full size, sparse
    code, text = run([py, "-I", app / "recomp" / "setup_game.py", "--rom", rom, "--root", app,
                      "--work", scratch / "work2", "--tag", "smoke", "--devkit", devkit], expect=4)
    if "secure area is encrypted" not in text or "ARM7 BIOS" not in text:
        sys.exit("FAILED: expected the ARM7 BIOS message")

    print("== 7. a synthetic USA (CLJE) dump is recognised as the USA release (0.2.8, untested in game)")
    h[0x0C:0x10] = b"CLJE"
    h[0x15E:0x160] = struct.pack("<H", crc16(h[:0x15E]))
    with open(rom, "r+b") as f:
        f.write(h)
    code, text = run([py, "-I", app / "recomp" / "setup_game.py", "--rom", rom, "--root", app,
                      "--work", scratch / "work3", "--tag", "smoke", "--devkit", devkit], expect=4)
    if "USA, game code CLJE" not in text or "UNTESTED IN GAME" not in text:
        sys.exit("FAILED: expected the USA release to be identified and marked untested")
    if not (app / "config" / "usa" / "arm9" / "config.yaml").exists():
        sys.exit("FAILED: config/usa missing from the package")
    rom.unlink()
    print("OK: package smoke test passed")


if __name__ == "__main__":
    main()
