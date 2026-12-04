# Testing BISR

BISR is tested on every push by GitHub Actions without a ROM. **No automated test uses the
game or any data from it**: every test runs on synthetic input written for the test. Passing
tests therefore say nothing about whether a feature works *in the game*. The project only
calls a feature "works in game" after the owner has tried it with their own cartridge dump
([PROJECT_STATE.md](../PROJECT_STATE.md) records which ones).

| Kind | What it is | What it can show |
|---|---|---|
| **Real gameplay test** | The owner builds the game from their ROM and plays | The game works |
| **Simulated test** | Code of BISR runs on synthetic data (this page) | BISR's own code does what it should, does not crash, leak or hang |
| **Package test** | The Windows zip is unpacked and its tools are started (CI, no ROM) | The package is complete and starts |

## Running the tests

```bash
cmake -S . -B build
cmake --build build --parallel 2
ctest --test-dir build
```

With `-DBISR_SANITIZE=ON` (GCC/Clang) every test runs under AddressSanitizer and
UndefinedBehaviorSanitizer, with leak detection on Linux. The SDL-based tests need SDL 3
(`-DCMAKE_PREFIX_PATH=<SDL3 install>`); without it they are skipped.

## The tests

| CTest name | Source | Covers |
|---|---|---|
| `bisr_unit_tests` | `tests/` | ROM header parser, CRC-16, SHA-1/SHA-256, ROM profiles and verdicts, launcher logic (settings, build cache, arguments) |
| `port_rom_check` | `port/recomp/test/test_rom_check.py` | Alternate-dump checks, secure-area detection, build info (synthetic ROM images) |
| `port_sched` | `test_sched.c` | Thread scheduler replacement |
| `port_arm7_spi` | `test_arm7_spi.c` | Touch-screen auto-sampling, microphone, firmware settings |
| `port_input_map` | `test_input_map.c` | Controller mapping, virtual stylus, screen layouts and touch mapping (`view_compute`) |
| `port_save` | `test_save.c` | Save round trip through the card protocol, file written 10 frames after the last write (and every 120 frames while writing), atomic save, recovery from interrupted saves, non-ASCII paths, **200 random process kills during saving** (POSIX); 0.2.9: the game's own save sequence replayed (format, two saves, close before the timed write, reload in a new process, checksums), save folder blocked (error shown, data kept, written after the fix), file locked by another program (Windows), address wrap-around, unsupported commands |
| `port_sound` | `test_sound.c` | Sound driver: pitch, vibrato, tremolo, pan LFO, portamento, sweep, master volume, ties, envelopes, volume and pitch-bend arithmetic, interpolation, clipping, 10 minutes of playback, stop, the sample queue; 0.2.9: DS mixer level, pan 0/64/127, clipping of three loud channels, the old halved level, slow attack |
| `port_sound_fuzz` | `test_sound_fuzz.c` | Sound driver with **random** banks, waves, sequences and commands (200 iterations in CI): memory safety, no hang, exact sample count, silence after stopping |
| `port_frontend_sdl` | `test_frontend_sdl.c` | SDL frontend alone: controller, stylus, focus loss, unplugging, every layout (pixel checks of screenshots), 0.2.9 save notice |
| `port_render2d` | `test_render2d.c` | 2D renderer (0.2.9) with synthetic VRAM/OAM: sprite placement, movement, determinism, screen-edge wrap, OAM order and priority, affine and double-size sprites, bitmap sprites, windows, mosaic, affine and extended backgrounds |
| `port_whole_app`, `port_whole_app_immersive` | `test/romfree/harness_main.c` | **The complete windowed program** with a synthetic stand-in for the game; see below |
| `port_text_speed`, `port_restart` | | Text-speed hook flags; soft-reset restart arguments |
| `port_region_config`, `bisr_branding` | | USA configuration consistency (0.2.8); branding assets |

CI also builds the complete runtime against ROM-free stubs (`bis_runtime_romfree`,
`bis_pc_romfree`) on Windows (MinGW), Linux and macOS, builds the launcher with MSVC,
packages `BISR-Windows-x64.zip` and runs its smoke test (`scripts/smoke_test_package.py`),
and takes screenshots of the launcher.

## The ROM-free whole-application test

`bis_pc_harness` is the same program as the game build (`boot_test.c`, the SDL frontend,
sound driver, 2D renderer, ARM7 replacements, save code), but instead of the recompiled game
it links `harness_main.c`, which contains no game code. Its `rc_main` behaves like a very
small DS program: it switches on both screens with a solid colour each, starts a square-wave
tone through the sound driver's command interface and then waits for each frame with the
BIOS *Halt* call, which runs the runtime's per-frame work (sound, drawing, input, pacing).

Between frames it acts like a player through SDL and checks the result:

| Step | Checked |
|---|---|
| Start-up with empty synthetic `arm9.bin`/`itcm.bin`/`dtcm.bin` and a synthetic "ROM" file | Window and audio device open, frames are drawn |
| Tone for 120 frames | 65,646 sample pairs reach the audio device (32728 Hz × 120 / 59.83), all frames carry sound, no underrun, nothing dropped |
| Screenshot | Top screen shows engine A's colour, bottom screen engine B's |
| Two virtual controllers | A button reaches the emulated KEYINPUT register after 1 frame and is released after 1 frame; buttons of both pads count; unplugging a pad releases its buttons; nothing stays held; with five pads for four slots, the fifth is used once one is unplugged |
| F8, F9, F10, F11 | Statistics, overlay, swap and fullscreen toggle and toggle back |
| Window 320×240, 1920×1080, 1×1, 2560×1080, 600×1400, 512×384; minimise, restore | Drawing continues at every size |
| Mouse click | Touch on the touch screen (vertical layout); no touch on the big non-touch screen (immersive) |
| 300 more frames with sound | Frame pacing: average 16.6 ms, longest frame below 1 s (locally ~30 ms) |
| Window closed (SDL quit event) | The runtime stops, closes the sound device, controllers and window, and exits with code 0 |

The second variant starts in the immersive 16:9 layout and in fullscreen.

What it **cannot** show: anything that depends on the game's code (its threads, interrupts,
3D, data files, sound data, saves). Keyboard keys for DS buttons are not covered (SDL has
no way to inject keyboard state; function keys are events and are covered).

## Long runs done locally (not in CI)

| Run | Result |
|---|---|
| Sound fuzz, 4 seeds × 1500 iterations (~477,000 DS frames, ~2.2 hours of simulated sound) | No sanitizer finding, slowest frame 15 ms, exact sample count |
| Save kill test, 200 kills | 0 torn or missing saves (a deliberately non-atomic writer: 53 torn) |
| Whole-application test under ASan/UBSan/LSan | Passes, no leak |

## Input latency (measured in the harness, not in the game)

A controller button changes the emulated KEYINPUT register within **1 DS frame** (16.7 ms)
of SDL seeing it: input is read once per frame, right after the frame is shown, and the game
reads it during the next frame. On top of that come however long the game takes to react
(not measured), the display (VSync, monitor) and, for sound, the sound buffer (F8 shows the
estimated delay; default ~135 ms, setting *Sound buffer*).

## Frame cost (measured in the harness, not in the game)

On the Linux test machine the whole harness run (504 frames, including window sizes up to
2560×1080 drawn by SDL's *software* renderer) used about 2.3–2.6 s of CPU time, i.e.
**~5 ms per frame** for the runtime's per-frame work, the 2D renderer (with no background
layers enabled), scaling and presenting. The frame budget is 16.7 ms. In the real game the
recompiled game code, the 3D renderer and full 2D scenes come on top; their cost can only
be measured with the ROM (F8 shows the frame time while playing).
