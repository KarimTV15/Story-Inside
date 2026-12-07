"""Builds the PC version of the game from the player's own ROM (no window).

Used as the RecompLauncher "prepare" step and usable by hand. It does what
recomp/runtime/run_pc.bat does, without starting the game:

  1. extract the ROM with dsd            -> extract/<release> (eur, usa)
  2. disassemble with dsd                -> build/asm
  3. translate ARM to C (recomp.py)      -> build/recomp/*.c
  4. compile with Ninja + GCC            -> build/recomp/obj
  5. link the PC program with SDL3       -> build/pc/bis_pc.exe

Progress is printed as "progress <0..1> <text>" lines (RecompLauncher protocol);
the exit code is 0 on success. Nothing from the game is downloaded or shipped:
everything is made from the ROM given with --rom.

Usage: python -I recomp/setup_game.py --rom <path to .nds> [--root <project folder>]
                                       [--work <output folder>]

BISR: --work keeps everything made from the ROM (extract/, build/, a copy of config/) in a
separate folder, so the program folder (--root: tools, config, recompiler) can stay read-only.
"stage <name>" lines name the current step for the BISR launcher, and the finished build is
described in <work>/bisr_build.json (ROM SHA-1, program SHA-256) so a launcher can detect
incomplete or damaged builds.
"""
import argparse, hashlib, json, os, re, shutil, subprocess, sys, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # BISR: "python -I" leaves out the script folder
import rom_check                                             # noqa: E402


def progress(value, text):
    print(f"progress {value:.2f} {text}", flush=True)


def stage(name):
    # BISR: verify, tools, extract, disasm, recomp, compile, link, check
    print(f"stage {name}", flush=True)


def fail(msg, code=1):
    print(f"error: {msg}", file=sys.stderr, flush=True)
    sys.exit(code)


def run(cmd, cwd, env=None, on_line=None, known_errors=()):
    """Runs a command without a window; returns its output. Fails with the output on error.
    known_errors: (text in the output, message, exit code) for failures with a clear cause."""
    flags = 0x08000000 if os.name == "nt" else 0   # CREATE_NO_WINDOW
    p = subprocess.Popen([str(c) for c in cmd], cwd=cwd, env=env, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, errors="replace", creationflags=flags)
    out = []
    for line in p.stdout:
        out.append(line)
        if on_line:
            on_line(line)
    p.wait()
    if p.returncode != 0:
        tail = "".join(out[-30:])
        for text, message, code in known_errors:
            if text in tail:
                fail(f"{message}\n{tail}", code)
        fail(f"{Path(str(cmd[0])).name} failed (exit {p.returncode}):\n{tail}")
    return "".join(out)


def sha1_of(path, algo="sha1"):
    h = hashlib.new(algo)
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest().upper()


def verify_modules(dsd, work, extract, rom_sha1, env, region="eur"):
    """BISR: compares every code module of an alternate dump with the supported version.

    dsd init analyses the extracted ROM and writes, per module, the 64-bit fxhash of its code,
    the same value config/<release>/arm9/config.yaml holds for the supported dump. Only when all of
    them are equal is the dump the same game code, and the build goes on."""
    marker = extract / ".bisr-code-verified"
    if marker.exists() and marker.read_text().strip() == rom_sha1:
        print("ROM: code modules already verified for this dump", flush=True)
        return "modules"
    progress(0.05, "Comparing the game code with the supported version")
    out = work / "verify"
    shutil.rmtree(out, ignore_errors=True)
    run([dsd, "init", "--rom-config", extract / "config.yaml", "--output-path", out,
         "--build-path", out / "build"], work, env)
    generated = out / "arm9" / "config.yaml"
    if not generated.exists():
        fail(f"dsd init did not write {generated}", rom_check.EXIT_CODE_MISMATCH)
    rel = rom_check.RELEASES[region]
    expected = rom_check.module_hashes((work / "config" / region / "arm9" / "config.yaml").read_text())
    actual = rom_check.module_hashes(generated.read_text())
    problems = rom_check.compare_modules(expected, actual)
    if problems:
        shown = "\n".join("  " + p for p in problems[:20])
        more = f"\n  ... and {len(problems) - 20} more" if len(problems) > 20 else ""
        fail(f"This ROM is {rel.name}/{rel.game_code} by its header, but its game code is not the same as the "
             f"supported version: {len(problems)} of {len(expected)} code modules differ "
             f"(patched, hacked or damaged dump):\n{shown}{more}", rom_check.EXIT_CODE_MISMATCH)
    print(f"ROM: all {len(expected)} code modules match the supported version", flush=True)
    shutil.rmtree(out, ignore_errors=True)
    marker.write_text(rom_sha1 + "\n")
    return "modules"


BUILD_FORMAT = 16  # BISR: 2 = takes --rom <file>; 3 = --language, --audio-buffer, --vsync, --hide-fps;
#                   4 = immersive 16:9 layouts, --overlay*, --backdrop, controller stylus options;
#                   5 = --audio-interp, sound effects, crash-safe saves, UTF-8 paths (0.2.5)
#                   6 = --devkit, corrected sound effects, master volume, F8 sound line (0.2.6)
#                   7 = sound driver fixes (memory safety, volume steps), sooner saves (0.2.7)
#                   8 = release-specific builds (profile eur/usa, extract/<release>) (0.2.8)
#                   9 = save checks/retries/notices, 2D frame timing and renderer, DS mixer level (0.2.9)
#                  10 = vtable targets inside merged functions, computed jumps via a register, crash report (0.3.0)
#                  11 = branches to raw offsets outside the function (0.3.0, owner's EU log)
#                  12 = trace of the game's save functions, save summary at exit (save_trace.c)
#                  13 = recompiler CPU fixes (MRS/MSR flags, immediate carry, LDM writeback), battle texture guard (0.3.1)
#                  14 = structured diagnostics: --log-level/--log-dir, battle and transfer-queue hooks (0.3.2)
#                  15 = save trigger trace (game mode change, field exit, save screen), code trail (0.3.3)
#                  16 = VCount interrupt while all threads wait (Save Album -> save screen froze) (0.3.4)


def build_info(tag, rom_sha1, exe_sha256, verification, seconds, region="eur"):
    """BISR: contents of bisr_build.json, which the launcher checks before PLAY."""
    return {
        "format": BUILD_FORMAT, "bisr": tag, "profile": region, "rom_sha1": rom_sha1,
        "exe": "build/pc/bis_pc.exe", "exe_sha256": exe_sha256,
        "extract": f"extract/{region}", "verification": verification, "seconds": seconds,
    }


def find_sdl(root):
    for d in sorted((root / "tools").glob("SDL3-*"), reverse=True):
        mingw = d / "x86_64-w64-mingw32"
        if (mingw / "include" / "SDL3" / "SDL.h").exists():
            return mingw
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rom", required=True, help="your own ROM (.nds)")
    ap.add_argument("--root", default=str(Path(__file__).resolve().parent.parent), help="project folder")
    ap.add_argument("--work", default=None, help="output folder (default: the project folder)")
    ap.add_argument("--tag", default="", help="BISR version, recorded in bisr_build.json")
    ap.add_argument("--skip-check", action="store_true", help="do not check the ROM version")
    # BISR 0.2.8: the release is read from the ROM header; --region only confirms it (or, with
    # --skip-check, chooses it)
    ap.add_argument("--region", choices=sorted(rom_check.RELEASES), default=None,
                    help="expected release (default: from the ROM header)")
    ap.add_argument("--arm7-bios", default=None,
                    help="your own ARM7 BIOS dump (16 KiB); only needed for a ROM whose secure area is encrypted")
    # BISR 0.2.6: the compiler is no longer in the package; BISR.exe downloads it into its data folder
    ap.add_argument("--devkit", default=None, help="w64devkit folder (contains bin/gcc.exe); default <root>/tools/w64devkit")
    a = ap.parse_args()

    root = Path(a.root).resolve()
    work = Path(a.work).resolve() if a.work else root
    rom = Path(a.rom).resolve()
    tools = root / "tools"
    dsd = tools / "dsd.exe"
    ninja = tools / "ninja.exe"
    devkit = (Path(a.devkit).resolve() if a.devkit else tools / "w64devkit") / "bin"
    gcc = devkit / "gcc.exe"
    sdl = find_sdl(root)
    stage("tools")
    for need, what in ((rom, "ROM"), (dsd, "dsd"), (ninja, "Ninja"), (gcc, "GCC (w64devkit)")):
        if not need.exists():
            fail(f"{what} not found: {need}")
    if sdl is None:
        fail("SDL3 (MinGW build) not found in tools/SDL3-*")

    env = dict(os.environ)
    env["PATH"] = str(devkit) + os.pathsep + env.get("PATH", "")
    py = sys.executable
    t0 = time.time()

    stage("verify")
    progress(0.00, "Checking your game")
    rom_sha1 = sha1_of(rom)
    rominfo = None
    bios = None
    if not a.skip_check:
        # BISR: a different SHA-1 is not rejected outright: dumps of the same cartridge differ in
        # secure-area encryption and padding. The game code is compared module by module after
        # extraction instead (rom_check.py); anything else is rejected with the exact reason.
        try:
            rominfo = rom_check.inspect_rom(rom, rom_sha1)
            print(f"ROM: {rom_check.describe(rominfo)}, SHA-1 {rom_sha1}", flush=True)
            if not rom_check.RELEASES[rominfo["region"]].tested:
                print(f"ROM: the {rominfo['release']} release is supported by the build but UNTESTED IN GAME",
                      flush=True)
            if a.region and a.region != rominfo["region"]:
                raise rom_check.RomCheckError(f"This ROM is the {rominfo['release']} release, not {a.region}.")
            if rominfo["secure_area"] == "encrypted":
                if not a.arm7_bios:
                    raise rom_check.RomCheckError(
                        "This ROM's ARM9 secure area is encrypted (as stored on the cartridge). dsd needs the "
                        "Nintendo DS ARM7 BIOS to decrypt it. Select your own ARM7 BIOS dump (biosnds7.rom, "
                        "16 KiB); BISR only reads it and never copies it.", rom_check.EXIT_NEEDS_BIOS)
                bios = rom_check.check_arm7_bios(a.arm7_bios)
        except rom_check.RomCheckError as e:
            fail(str(e), e.code)
        region = rominfo["region"]
        if not rominfo["reference"]:
            print("ROM: not the reference dump (SHA-1 differs); the game code is checked module by module "
                  "after extraction", flush=True)
    else:
        region = a.region or "eur"
    work.mkdir(parents=True, exist_ok=True)
    info_path = work / "bisr_build.json"
    if info_path.exists():
        info_path.unlink()            # BISR: a build only counts once this file is rewritten
    if work != root:
        # BISR: the dsd configuration refers to ../../../extract and ../../../build, so it
        # needs to sit next to them in the output folder
        shutil.rmtree(work / "config", ignore_errors=True)
        shutil.copytree(root / "config", work / "config")

    stage("extract")
    extract = work / "extract" / region
    done = extract / ".bisr-extracted"
    if not (done.exists() and done.read_text().strip() == rom_sha1):
        progress(0.02, "Extracting game data")
        shutil.rmtree(extract, ignore_errors=True)    # BISR: never reuse a half-finished extract
        cmd = [dsd, "rom", "extract", "--rom", rom, "--output-path", extract]
        known = (("provide ARM7 BIOS", "dsd reports that this ROM's secure area is encrypted. Select your own "
                  "Nintendo DS ARM7 BIOS dump (biosnds7.rom, 16 KiB); BISR only reads it.", rom_check.EXIT_NEEDS_BIOS),)
        if bios:
            cmd += ["--arm7-bios", bios]
            known += (("decrypt", "The ARM7 BIOS could not decrypt this ROM's secure area. The file is probably not "
                      "a correct Nintendo DS ARM7 BIOS dump (biosnds7.rom); select a different one.",
                      rom_check.EXIT_NEEDS_BIOS),)
        run(cmd, work, env, known_errors=known)
        done.write_text(rom_sha1 + "\n")

    verification = "sha1" if (rominfo is None or rominfo["reference"]) else None
    if rominfo is not None and not rom_check.RELEASES[region].tested:
        # BISR 0.2.8: a release nobody has built yet (USA) always gets the module check, also for
        # its reference dump: it confirms that config/<release> matches the player's game code
        verification = None
    if a.skip_check:
        verification = "skipped"
    if verification is None:
        verification = verify_modules(dsd, work, extract, rom_sha1, env, region)

    stage("disasm")
    progress(0.08, "Reading the game code")
    shutil.rmtree(work / "build" / "asm", ignore_errors=True)
    run([dsd, "dis", "--config-path", work / "config" / region / "arm9" / "config.yaml",
         "--asm-path", work / "build" / "asm"], work, env)

    stage("recomp")
    progress(0.15, "Translating the game code to C")
    run([py, "-I", root / "recomp" / "recomp.py", root, "--work", work, "--region", region], work, env)
    run([py, "-I", root / "recomp" / "gen_ninja.py", root, "-O1", "--work", work, "--gcc", gcc], work, env)

    # Ninja prints "[done/total] ..." for every compiled file
    step = re.compile(r"\[(\d+)/(\d+)\]")
    last = [0.0]

    def on_ninja(line):
        m = step.search(line)
        if m:
            frac = int(m.group(1)) / max(1, int(m.group(2)))
            v = 0.20 + 0.70 * frac
            if v - last[0] >= 0.01:
                last[0] = v
                progress(v, f"Compiling ({m.group(1)}/{m.group(2)})")

    stage("compile")
    progress(0.20, "Compiling")
    run([ninja, "-C", work / "build" / "recomp"], work, env, on_ninja)

    stage("link")
    progress(0.92, "Linking the PC version")
    rt = root / "recomp" / "runtime"
    out = work / "build" / "pc"
    out.mkdir(parents=True, exist_ok=True)
    sources = ["boot_test.c", "sched.c", "threads_hle.c", "arm7_hle.c", "card.c", "vram.c",
               "render2d.c", "gpu3d.c", "smc.c", "png.c", "hostprof.c", "sound.c", "frontend_sdl.c",
               "arm7_spi.c", "input_map.c", "bisr_io.c", "restart.c", "text_speed.c", "save_trace.c", "game_guards.c",
               "diag.c", "battle_trace.c"]  # BISR: touch/mic/PM, controller, soft reset
    objs = sorted((work / "build" / "recomp" / "obj").glob("*.o"))
    if not objs:
        fail("no compiled objects found in build/recomp/obj")
    run([gcc, "-O2", "-w", "-DRC_TRACE", "-DPLATFORM_SDL",
         "-I", root / "recomp" / "include", "-I", work / "build" / "recomp", "-I", rt, "-I", sdl / "include",
         "-o", out / "bis_pc.exe", *[rt / s for s in sources], *objs, "-L", sdl / "lib", "-lSDL3", "-lwinmm"], work, env)
    shutil.copy2(sdl / "bin" / "SDL3.dll", out / "SDL3.dll")
    if (root / "recomplauncher.json").exists():
        shutil.copy2(root / "recomplauncher.json", out / "recomplauncher.json")

    stage("check")
    exe = out / "bis_pc.exe"
    if not exe.exists() or exe.stat().st_size == 0 or not (out / "SDL3.dll").exists():
        fail("the linker did not produce build/pc/bis_pc.exe")
    info_path.write_text(json.dumps(build_info(a.tag, rom_sha1, sha1_of(exe, "sha256").lower(), verification,
                                               round(time.time() - t0), region), indent=2) + "\n")
    progress(1.00, f"Done in {time.time() - t0:.0f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
