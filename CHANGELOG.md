# Changelog

## [Unreleased]

### 0.3.4-preview "Save Album freeze" (build format 16; untested in game)

Root cause of "the Save Album does not open the save screen": a timing bug in BISR's frame clock
(docs/SAVE_ROOT_CAUSE.md, 0.3.4 section).
- The field's exit fade waits for the VCount interrupt (`waitFrameSync` →
  `OS_WaitIrq(V_COUNT)`).
- When all threads waited on line 192, `halt_to_vcount` computed 0 lines to the next VBlank
  instead of 263, so it never jumped to the VCount line. The game froze before the save screen
  and never saved.
- `scanline.h` (new, BISR): pure decision `scan_vcount_before_vblank`.
- `boot_test.c` (BISR): `halt_to_vcount` uses it.
- `boot_test.c` (BISR): new `VCOUNT_IRQ_STARVED` warning (120 frames without the enabled VCount
  interrupt).
- `save_trace.c` (BISR): game mode 9 is labelled "file screen" (the title uses it). The verdict
  counts only save screens opened from the field.
- Tests:
  - `port_scanline` (new): all line pairs, plus a model of the game's frame sync; it hangs with
    the old decision and completes with the new one;
  - `port_whole_app`: the runtime delivers the VCount interrupt while waiting from line 192;
  - `port_save_trace`: title file screen versus field save screen.

### 0.3.3-preview "save trigger trace" (build format 15; untested in game)

The owner's 0.3.2 log shows 0 calls of the game's own save functions. The owner reports that the
Save Album reacts but no save screen opens. The failure is therefore before any save code;
docs/SAVE_ROOT_CAUSE.md. **No fix yet**: this build records the missing step.
- `save_trace.c`, `hle.txt` (BISR): wrappers (original code unchanged) for `clGameMain::change`
  (0x020057ac), the two field exits that call it (`func_ov004_020cf8d0`, `func_ov004_020cf998`)
  and the save screen constructors (`func_ov129_02070ff0` mode 9, `func_ov129_0206e3f0` mode
  10): `GAME_MODE_CHANGE`, `FIELD_EXIT`, `SAVE_SCREEN_OPEN`; save summary line "game flow";
  the verdict now says whether the save screen opened.
- `boot_test.c` (BISR): code trail: every function run for the first time (address + first
  code word, so overlays count separately), the newest 250 at the end of `game.log`, 400 in
  `diagnostic_snapshot.log`.
- `diag.c` (BISR): `diag_set_snapshot_extra`.
- Checked without the ROM: 22,000 more fuzzed instructions against Unicorn's ARM926 model, 0
  translation differences (unaligned word accesses differ only where Unicorn ignores the ARMv5
  rotate/align rule).
- Tests: `port_save_trace` (verdict when the save screen opens without a save call).

### 0.3.2-preview "diagnostics and deep logging" (build format 14; untested in game)

Observability only: no change to save or battle behaviour. docs/DIAGNOSTICS.md.
- `diag.c`, `diag.h` (new, BISR): structured event log. Levels NORMAL (default), DETAILED,
  TRACE (`--log-level`, `BIS_LOG_LEVEL`). Lines carry a microsecond monotonic timestamp, a global
  sequence number, DS thread, CPU (ARM9/ARM7/SYSTEM), subsystem, severity, event and arguments.
  Files per area (`save.log`, `battle.log`, `hardware.log`, `graphics.log`, `audio.log`,
  `performance.log`) with header and footer, 16 MiB cap each plus a 1 MiB reserve for errors and
  save events, rotation to `*.prev.*`, buffered writes with immediate flush for critical and save
  events. `diagnostic_summary.txt` at exit. History of the last 2000 events for
  `crash_report.log`/`.json`; hang snapshots (`diagnostic_snapshot.log`) on Ctrl+F10, on the
  `snapshot.request` file or after 15 s without a frame (`BIS_HANG_SECONDS`). User name and home
  folder replaced by `<USER>`/`<HOME>`.
- Save (BISR: `arm7_hle.c`, `save_trace.c`, `bisr_io.c`): save operation IDs and the stages
  GAME_NEVER_REQUESTED_SAVE ... SAVE_VERIFIED. SAVE_VERIFIED only after the read-back compare
  and a confirmed flush. Card request/response IDs, EEPROM pages with CRC-32, save memory
  changes, save thread waits, persistence steps through a new `bisr_io` observer.
- Battle (BISR: `battle_trace.c` new, `hle.txt`): wrappers for the battle system's constructor,
  3D init, run, VBlank handler, job queue and destructor (ov008, addresses from the CC0
  decompilation, same in EU and USA): battle IDs, BATTLE_BEGIN ... BATTLE_END, state changes.
  `game_guards.c`: wrappers for the texture transfer manager's flush (0x0201f708) and submit
  (0x0201fb68); the guard now logs the queue state, neighbours, a CPU snapshot and a hypothesis
  (QUEUE_STATE, MEMORY_CORRUPTION, TIMING, INTERPRETATION, INVALID_GAME_TRANSFER) and adds a
  summary warning. The skip itself is unchanged.
- Hardware/graphics/audio (BISR: `boot_test.c`, `sound.c`, `frontend_sdl.c`): IPC, DMA, IRQ
  (latched while masked, delivery delay), VBlank/HBlank, VRAM bank and display mode changes,
  unsupported layers, invalid sound commands, underruns, frame-time and slow-operation counters.
- `sched.h` (BISR): includes the system `<sched.h>` when `BISR_WANT_SYSTEM_SCHED_H` is set
  (needed for `<pthread.h>` in `diag.c`).
- BISR.exe: *Diagnostic log level* setting; `--log-level`; `--diagnostic-snapshot`;
  **EXPORT DIAGNOSTIC REPORT** (ZIP with system info and filtered logs; save size and CRC-32
  only, no ROM or save contents, user name and folders replaced); `game.log` of the previous run
  kept as `game.prev.log`.
- Tests: `port_diag` (ordering, save/battle IDs, rotation, crash history, summary, size limits,
  concurrency, shutdown flush, privacy), `port_whole_app_logs`, `port_game_guards` (hypotheses,
  queue overflow), launcher core tests (log level, privacy filter, ZIP, export).

### 0.3.1-preview "emulator comparison: saves and battles" (build format 13; untested in game)

Compared BISR's hardware behaviour with melonDS (`8818c4f`), DeSmuME (`b549f71`) and GBATEK,
read only; no code copied (docs/EMULATOR_COMPARISON.md). Fixes:
- `arm7_hle.c`, `boot_test.c` (BISR): **save status stuck at BUSY** (probable cause of "saving
  does not work"). The ARM7 replacement answered card requests inside the ARM9's write to the
  send FIFO. NitroSDK's card thread sends a request and only then sleeps until the reply
  (`CARDi_Request`), so with an instant reply it never slept: the whole asynchronous request,
  including the game's `writeDone`/`readDone`, finished before `backupWrite`/`backupRead`
  continued with `status = BACKUP_BUSY`. The status then stayed BUSY; the save menu (ov129)
  polls it after `writeSavePrimary`. The card reply is now held for `BIS_CARD_REPLY_DELAY`
  memory accesses (default 4096), released at once when every thread waits, and at the next
  VBlank at the latest. `cmd->result` is still written at once. docs/SAVE_ROOT_CAUSE.md.
- `boot_test.c` (BISR): **interrupts masked in IE were lost.** IF was set, but the interrupt was
  never delivered once IE enabled it (hardware: IME && (IE & IF); melonDS `NDS::UpdateIRQ`).
  The battle loop (`clBtlSys::run`) masks VBlank around its manual texture flush, so the VBlank
  task of such a frame never ran. Latched bits are dropped when the game acknowledges them in
  IF. Count at exit: `[irq] n interrupt(s) delivered after the game re-enabled them in IE`.
- `boot_test.c` (BISR): **DMA start modes 2 (HBlank) and 3 (start of display) never ran** and
  their channels stayed enabled for ever. Now run per line (lines 0-191, resp. 2-193 and
  stopped on line 194, as melonDS `GPU.cpp`), also for lines skipped by Halt/VBlank waits;
  repeat keeps them enabled. Mode 4 (main memory display) is logged once per CNT value.
- `recomp.py` (BISR): **four CPU instruction bugs** found by a differential fuzzer against
  Unicorn's ARM926 model: `mrs rd, cpsr` returned no N/Z/C/V; `msr cpsr_f` did not set them;
  logical ops with S and a rotated immediate did not set C from bit 31 of the immediate;
  `ldm rn!` with rn in the list never wrote back (ARMv5: writes back if rn is the only or
  not the last register; GBATEK, melonDS `A_LDM`).
- `game_guards.c` (new, BISR, hle.txt): **battle crash containment.** `doTilesToLinear4bpp`
  (0x0201fc40) and `doTilesToLinear8bpp` (0x0201fc98) check the transfer entry first; an
  impossible one (the crash had 0x1ff0 tiles per row) is logged with all fields and skipped.
  Not a root-cause fix: docs/BATTLE_CRASH_ANALYSIS.md.
- Tests: `port_recomp_semantics` (fixed cases for the four bugs, all failing on the old
  recompiler; `--fuzz N seed` mode, 10,000 random instructions, 0 differences);
  `port_save_trace` (held card reply; the game's order of operations replayed with the real
  ARM7 code: old = BUSY for good, new = IDLE); `port_game_guards`; `port_whole_app` (HBlank and
  start-of-display DMA).
- Version 0.3.1-preview; build format 13 (existing builds are rebuilt once).


### Save diagnostics (build format 12; untested in game)

The owner's newest EU log (0.3.0 build, 24,000 frames, normal exit, no crash, 0 calls without
target) again shows 34 save reads and **no write command**. The ARM7 side (`arm7_hle.c`)
handles PROGRAM_BACKUP/WRITE_BACKUP/VERIFY_BACKUP and is covered by `port_save`; the game's
ARM9 card library uses the same task thread for reads (which work) and writes. So the write
never started on the game's side, or stopped before the card command: the logs could not tell
which. New:
- `save_trace.c` (BISR, hle.txt): logs every call of the game's save functions
  (`backupInit/Read/Write/Wait`, `writeDone`, `lockBackup`, `getBackupStatus`,
  `writeSavePrimary/Backup`, `commitSave`; names and addresses from the CC0 decompilation,
  identical in the EU and USA configurations) with arguments and results. The original code
  runs unchanged.
- `arm7_hle.c` (BISR): every write, verify, status and erase command is logged (not only with
  `BIS_SAVELOG=1`), with the changed address range and pages; file writes are logged with a
  CRC-32 of the save memory.
- At exit (and in a crash report) a save summary: game save calls, card commands, file writes,
  and one verdict line saying where the chain game -> card -> file stopped. BISR.exe shows that
  verdict after the game ends ("Save check: ...").
- Tests: `port_save_trace` (synthetic stand-ins for the game's save code through the trace,
  the real card code and the real file code: no call, refused, started but never sent,
  complete save with file contents and CRC); launcher `save_verdict` test.

### 0.3.0-preview "first GitHub pre-release" (fixes untested in game)

From the owner's first `game.log` of the USA build (0.2.9, about 18,800 frames, real ROM):
- `port/recomp/recomp.py` (BISR): **C++ virtual methods were never called.** dsd merges a
  function into the one before it when nothing points at it with a relocation; vtable slots
  that point at such a function get no relocation either. The game's object update loop
  (`clYanaCtrlSys`, 0x02020608) then called e.g. 0x020d13c8 (slot +8 of the ov004 vtable
  0x0210fbf0, inside `func_ov004_020d13b8`) and the runtime found no function there: the
  log counted 1392 such calls, each one skipped. Affects the European configuration in the
  same way (the module is identical). Code after an unconditional return or branch that no
  branch of the function reaches is now an entry of its own and a target of indirect calls;
  entries reached by branches from other functions are indirect-call targets as well.
- `recomp.py` (BISR): `add pc, ip, r3, lsl #2` (a branch table through a register) was left
  untranslated and skipped: 1908 times in the log. Now a computed jump (switch over the
  function, otherwise an indirect jump).
- `recomp.py` (BISR): conditional branches written by dsd as a raw offset that leave the
  function (`bmi #0x954`, 78 times skipped in the owner's EU game.log) were left untranslated.
  They now jump to the entry inside the function there, or go through the runtime's table of
  call targets (logged once if nothing is there) instead of being skipped. Build format 11.
- `boot_test.c` (BISR): every distinct missing call target is logged once with the function it
  lies in, and a summary at exit; unmapped memory accesses name the function.
- Crash report (`bisr_io.c`, BISR): on a crash the game logs "BISR CRASH", the last functions,
  writes the save if the game changed it, and on Windows writes a minidump next to
  `game.log` (`BISR_CRASH_DIR`, set by BISR.exe). BISR.exe explains a crash exit code.
- Tests: `test_recomp_entries.py` (synthetic assembly through the real recompiler, generated
  C compiled), `test_crash.c` (synthetic crash in a child process; minidump on Windows).
- Whether this fixes saving, the null-pointer accesses (27556 in the log) or the sprite
  problems is **not known** until the game is rebuilt and played.
- Sound: 30-minute synthetic session under heavy load (looping sequence with vibrato plus six
  channels): exact sample count (no drift), no clipping, no dropout; mixing cost printed.
- Release: first GitHub release (pre-release) with the Windows zip and its SHA-256. The zip's
  README.txt lists the supported releases (Europe, USA) and says that the configuration
  files are included and why (`docs/LEGAL.md`). SDL's test library, CMake and pkg-config
  files are no longer bundled (not needed to build the game).
- BISR.exe: the USA release is described as "not fully tested in game (short play test)"
  instead of "nobody has played it" (the owner ran it with 0.2.9).
- Version 0.3.0-preview; build format 10 (existing builds are rebuilt once, so they get the
  recompiler fixes above).

### Added / fixed (develop) - 0.2.9-preview "saving, sprites, sound" (untested in game)

Saving (owner's report with the real ROM: "saving does not work"):
- `port/recomp/runtime/arm7_hle.c` (BISR): card/save replacement checked command by command
  against the game's own save code (CC0 decomp `backup.c`, `saveIO.c`) and its NitroSDK
  version: 64-kbit EEPROM, IDENTIFY + 1-byte read, PROGRAM + VERIFY in 256-byte steps. The
  numbering and buffer layout were right; no wrong command was found. Changed to behave like
  the real ARM7: commands the memory does not support answer `CARD_RESULT_UNSUPPORTED` (were
  silently "successful"), addresses past the end wrap around like on the chip (were ignored),
  READ_STATUS / WRITE_STATUS / ERASE are handled.
- Each save file write is read back and compared; a failed write is retried every 30 frames
  (it was retried every frame after the first failure), at exit for up to ~3 s. If it still
  fails the game exits with code 5 and does not soft-reset.
- `bisr_io.c` (BISR): reasons for failures (Windows error text, errno); on Windows a save
  held open by another program (virus scanner, indexer, sync tool) is retried instead of
  failing at once.
- `[save]` log lines in `logs/game.log`: file path, loaded size, the game's memory type, what
  the game changed, every file write with its check, every error. `BIS_SAVELOG=1` also logs
  each card command.
- Save errors are shown in the game window (red line at the bottom, stays until a write
  succeeds); "Save file written" is shown briefly after the first write.
- BISR.exe: after the game ends it says whether the save file was written in that session
  (no longer always "Your progress is saved"), explains exit code 5, copies the session's
  `[save]` lines into its log; Home shows "Save file found" / "Save file size unexpected".
- Tests: the game's save sequence replayed with synthetic data (format, two in-game saves,
  close before the timed write, reload in a new process, checksums), a blocked save folder
  (error reported, data kept, written after the fix), Windows file locked by another program,
  wrap-around, unsupported erase, the window notice.
Sprites (owner's report with the real ROM: "sprites glitching"; causes found by reading the
renderer, none of the changes has been checked in the game yet):
- `port/recomp/runtime/boot_test.c` (BISR): frame timing. The 2D screens were drawn at the
  start of VBlank, before the game's VBlank handler had written the new OAM/scroll values,
  while the 3D image was already the new one, so 2D was one frame behind 3D (sprites on
  3D scenes shook or slid). A frame is now drawn and shown when line 0 of the next frame
  starts, like the real LCD. `BIS_PRESENT=vblank` restores the old timing for comparison;
  `[video]` lines in the log say which timing ran.
- `port/recomp/runtime/render2d.c` (BISR): features that were not drawn at all and now are:
  rotated/scaled (affine) sprites incl. double size, bitmap sprites (1D and 2D mapping,
  alpha), sprite Y/X wrap-around at the screen edges, windows WIN0/WIN1/OBJ window
  (layers and effects per area), mosaic (BG and sprites), affine and extended backgrounds
  (8-bit maps, 16-bit maps with extended palettes, 256-colour and direct-colour bitmaps).
  Display mode 6 (large bitmap) is still not drawn.
- Tests: `test_render2d.c` (synthetic VRAM/OAM: placement, movement, determinism, wrap,
  OAM order/priority, affine identity/scale/rotation/double size, bitmap sprites, windows,
  mosaic, affine/extended BGs).

Sound (owner's report with the real ROM: "audio not completely accurate"; synthetic tests
only, not compared with a DS):
- `port/recomp/runtime/sound.c` (BISR): mixer level as on the DS (channels added, master
  volume n/128, clipped at 16 bits). BISR halved the mix before, 6 dB quieter than the DS;
  `BIS_AUDIO_HEADROOM=1` restores that. Pan and stream volume use /128 like the hardware
  (the centre was 0.07 dB to the right). See `docs/AUDIO.md`.
- Tests: hardware level, pan 0/64/127, clipping of three loud channels, the old level, slow
  attack curve.

Version: 0.2.9-preview; build format 9 (existing builds are rebuilt once, so they get the
runtime changes above).

### Added / fixed (develop) - 0.2.8-preview "USA build, branding, launcher redesign" (USA untested in game)
- **USA release buildable** (untested in game): `port/config/usa` generated by
  `scripts/make_region_config.py` from the European configuration plus the changed parts of
  26 modules taken from the CC0-1.0 USA decompilation (istornz/bowsers-inside-story-decomp
  @ c161ec5); 117 modules have identical code. Test `port_region_config`.
- `port/recomp/rom_check.py` (BISR): release table (EU pinned by SHA-1, revision, size; USA
  by the decompilation's SHA-1); Japan/Korea identified as unsupported; files shorter than
  their header's size rejected.
- `port/recomp/setup_game.py` (BISR): release read from the header (`--region` confirms),
  `config/` and `extract/` per release, untested releases always get the module-by-module
  code check; build format 8.
- `port/recomp/recomp.py` (BISR): `--region`; literal-pool entries `sym+0x8` resolved.
- `run_pc.bat`, `run_boot.bat` (BISR): `BISR_REGION` (default `eur`).
- BISR.exe: USA profile (playable, marked untested in game); redesigned window with a
  sidebar (Home, Game / ROM, Display, Touchscreen, Controller, Sound, Advanced, About),
  home status and build card (progress only from the build's own output), per-monitor DPI,
  smaller minimum window; CI screenshots of every page.
- Original branding (`assets/branding/`, `scripts/branding/`): B mark, wordmarks, icon,
  avatar, banner drawn from BISR's own strokes (no font, no game artwork); test
  `bisr_branding`.

### Added / fixed (develop) - 0.2.7-preview "robustness and test harness" (untested in game)
- **Sound driver robustness** (`sound.c`, BISR: comments), found with a new random-input
  test (`test_sound_fuzz.c`, synthetic data) under AddressSanitizer/UBSan:
  - sample data was read past the end of main memory when a wave's length reached beyond
    it (the mixer reads through one host pointer; main RAM is a mirrored 4 MiB array).
    Channels are now limited to the bytes that are really there;
  - 8-bit PCM samples were converted with a left shift of a negative value, and sequence
    variable shifts (0xB5) by 16 bits or more were undefined behaviour in C;
  - tempo × tempo ratio could overflow; SKIP_SEQ had no upper bound;
  - a tied note could retune a stream channel that had taken over its channel;
  - an unusable wave (missing, or format above 2) stopped the note that held the channel
    it was going to use;
  - notes of a stopped sequence took over the volume, pan and mute of whatever new
    sequence reused their track slot (e.g. were cut off). They now keep fading with their
    own values, as in SSEQPlayer.
- **Sound accuracy** (`sound.c`), second comparison with SSEQPlayer and DeSmuME
  (`docs/AUDIO.md`): volume 1 is now very quiet instead of silent; pitch bend rounds
  down like the driver (negative bends were up to 1/64 semitone sharp); channel volume
  uses the DS hardware's 7-bit steps and divider (≤ 0.12 dB difference above -24 dB,
  coarser like the DS for very quiet notes). Three new synthetic checks fail on the
  0.2.6 code.
- **Whole-application test without a ROM** (`port_whole_app`, `port_whole_app_immersive`,
  `test/romfree/harness_main.c`): the complete windowed runtime is built with a synthetic
  stand-in for the game (no game code or data) and run with SDL's offscreen video and dummy
  audio drivers. It checks start-up, a tone through the sound driver to the audio device
  (exact sample count, no underruns), the rendered colours of both screens in a screenshot,
  two virtual controllers (input reaches the emulated KEYINPUT register within 1 frame;
  unplugging releases held buttons), F8/F9/F10/F11, six window sizes down to 1×1,
  minimise/restore, a mouse touch, frame pacing over 500 frames, and that closing the window
  ends the program normally. This proves nothing about the game itself.
- **Frontend**: closing the window now shuts down the sound device, controllers and window
  properly instead of leaving that to the operating system; the very first sound frame was
  counted as an underrun on every start; a controller reported twice by SDL is opened only
  once; a fifth controller connected while four were in use is taken over when one of them
  is unplugged (it was ignored until reconnected); new `frontend_get_stats()` (totals for tests and diagnostics).
- **Saves are written sooner**: the save file is now written 10 frames (~170 ms) after the
  game's last write to its save memory, instead of at the next 2-second mark, so closing,
  crashing or killing the program right after saving in game loses nothing; a game that
  writes continuously still gets its file written every 2 s (unit-tested; untested in game).
- **Saves**: if the save file has the wrong size and a complete temporary file from an
  interrupted later save exists, the complete one is used (a short save without one is
  still loaded and reported in game.log). New crash test: a process saving in a loop is
  killed 200 times at random moments; the save is always one complete version (a
  deliberately non-atomic writer fails it with 53 torn saves). POSIX only.
- **CI**: new job *Linux sanitizers* runs every test with AddressSanitizer,
  UndefinedBehaviorSanitizer and leak detection (`-DBISR_SANITIZE=ON`).
- **Docs**: `docs/TESTING.md` (what each automated test covers, simulated tests versus
  real gameplay tests); provenance of the sound references read for 0.2.7.
- Build format 7: builds from 0.2.6 must be rebuilt (sound driver and save changes).

### Added / fixed (develop) - 0.2.6-preview "sound, compiler download, legal" (untested in game)
- **Echo**: investigated, not added. The game never starts the DS capture units
  that make echo/reverb (`SND_SetupCapture` is not in its code; only NitroSystem's
  capture init/stop helpers are linked). An invented delay would be less faithful.
  Evidence in `docs/AUDIO.md`.
- **Sound effects corrected** (`sound.c`, BISR: comments), checked against the
  independent SSEQPlayer: pan modulation was 64 times too weak; pitch sweep (0xE3)
  now switches portamento on and does nothing while portamento is off; portamento
  with time 0 is counted in sequence ticks; tied notes restart the LFO and
  recompute the sweep; total volume is clamped at full volume (tremolo could make
  notes louder). Master volume (driver command 23, used by the game in microphone
  scenes) is now applied. Six new synthetic tests fail on the 0.2.5 code.
- **Sound output** (`frontend_sdl.c`): sound fades in over 2 ms after a gap
  (underrun, fast forward, dropped frames), so gaps no longer click. F8 shows a
  second line: queued sound and buffer use, estimated delay, underruns, dropped
  frames, clipped samples, or the audio error. The device's rate and buffer size
  are logged.
- **Compiler is downloaded, not bundled**: `BISR-Windows-x64.zip` no longer
  contains w64devkit (GCC, binutils). On the first build BISR.exe asks, downloads
  the pinned w64devkit 2.11.0 from its official GitHub release, checks SHA-256
  and unpacks it into its data folder (`BISR.exe --fetch-toolchain` does the same
  without a window). The package is ~69 MB smaller. Reason: `docs/LEGAL.md`.
- **Fixed**: building the game failed in folders whose path contains a space
  (e.g. `C:\Users\First Last`): `gen_ninja.py` quoted `$in`/`$out`, which Ninja
  already quotes. `gen_ninja.py` also always used the bundled compiler path
  (new `--gcc`; `setup_game.py --devkit`).
- **Launcher**: settings have their own *Sound* page.
- **Legal**: OpenSSL licence added to the package (OpenSSL is part of the
  bundled Python); package contents table in `THIRD_PARTY_NOTICES.md`; envelope
  table provenance documented in `docs/CODE_PROVENANCE.md`.
- **CI**: screenshots of the launcher and three settings pages.
- **CI**: the packaged BISR.exe is built with the pinned, hash-checked w64devkit
  2.11.0 (GCC 16.2.0) and Ninja 1.13.2 instead of MSYS2's current GCC, so the
  package can be rebuilt with the same compiler.
- Build format 6: builds from 0.2.5 must be rebuilt (corrected sound).

### Added / fixed (develop) - 0.2.5-preview "stability and release preparation" (untested in game)
- **Crash-safe saves** (`bisr_io.c`, new): the save is written to `bis.sav.tmp`,
  flushed to disk (`fsync` / `_commit`) and then swapped in with one rename
  (`MoveFileExW` with write-through on Windows). A failed write keeps the save
  marked dirty and is reported once instead of being lost silently. If `bis.sav`
  is missing but a complete `.tmp` exists (crash during the very first save), it
  is used.
- **Non-ASCII paths on Windows**: ROM, save and install folders whose path has
  characters outside the ANSI code page (e.g. Cyrillic or Japanese user names)
  could not be opened. The runtime now reads its command line as UTF-16 and opens
  files with the wide-character APIs; the soft-reset restart uses `_wexecv`.
- **Input**: a mouse touch or held stylus button no longer stays "pressed" when the
  window loses focus; unplugging the last controller resets stylus mode.
- **Sound**: modulation (vibrato, tremolo, pan LFO; SSEQ 0xCA-0xCD, 0xE0),
  portamento (0xC9, 0xCE, 0xCF) and pitch sweep (0xE3) are now played; they were
  parsed and ignored before. New *Sound interpolation* setting (Original (DS) /
  Smooth). VSync is switched off on monitors slower than 59.5 Hz (caused an
  underrun every frame). Clipped samples are counted (F8 display, game.log).
  Details: `docs/AUDIO.md`.
- **Build**: the headless build (`run_boot.bat`) failed to compile because two
  includes were inside `#ifdef PLATFORM_SDL`; implicit function declarations are
  now errors in all CMake builds, and `-w` was removed from the link checks (it
  hid them). The frontend test uses SDL's dummy video driver on macOS (it failed
  there since 0.2.4).
- **Package**: `BISR-Windows-x64.zip` now also contains `README.txt`,
  `VERSION.txt` (version, commit), `CHANGELOG.txt`, `SOURCES.txt` (source
  locations of the bundled tools), `SHA256SUMS.txt`, `licenses/LEGAL.md` and
  `licenses/CODE_PROVENANCE.md`; the version comes from the launcher source
  instead of a fixed string in CI. The zip is reproducible: fixed file order,
  timestamps (commit time or `SOURCE_DATE_EPOCH`) and attributes, and BISR.exe is
  linked without a build timestamp (`--no-insert-timestamp`, MSVC `/Brepro`).
  Checked locally (two packagings and two clean MinGW builds are byte-identical); CI
  uses MSYS2's current GCC, so builds made with a newer compiler differ.
- **Docs**: README rewritten; `docs/LEGAL.md`, `docs/CODE_PROVENANCE.md`,
  `docs/AUDIO.md`, `CONTRIBUTING.md`, `SECURITY.md`, issue and PR templates.
- Build format 5: builds from 0.2.4 must be rebuilt.
- Tests: `port_sound` (new, synthetic sound bank: pitch, vibrato, delay, tremolo,
  portamento, sweep, interpolation, clip counter, queue; the effect tests fail on
  the 0.2.4 `sound.c`), atomic save and recovery with a non-ASCII file name,
  focus loss and controller unplug. All tests also pass under AddressSanitizer
  and UndefinedBehaviorSanitizer (Linux).
- BISR: `port/` changes: `bisr_io.c/.h` (new), `arm7_hle.c`, `card.c`,
  `boot_test.c`, `restart.c`, `frontend_sdl.c`, `sound.c/.h`, build scripts.

### Added (develop) - 0.2.4-preview "PC experience" (untested in game)
- **Touch screen with a controller** (virtual stylus, `input_map.c` `stylus_update`):
  R3 toggles stylus mode; left/right stick move the cursor (speed and fine
  response configurable), A/LB/RT touch while held (tap, hold, drag), X rapid
  tapping, Y circles. Feeds the same ARM7 touch emulation as the mouse; no game
  memory is written. Mini-game auto-complete/skip not implemented (reason in
  `docs/PC_EXPERIENCE.md`).
- **Immersive 16:9** (new default layout for new installs): main screen large,
  follows the game's main engine (POWCNT1 bit 15, 10-frame hysteresis), second
  screen as overlay (auto/always/never, F9, corner, size, opacity), blurred
  backdrop of the main screen instead of black bars. Also "Main + overlay".
  All layouts are now placed in output pixels (`view_compute`); mouse touches
  work on the overlay. True widescreen 3D investigated: not feasible (2D layers
  are 256 px wide); see docs.
- **Timing audit**: game logic is frame-counted; the simulation stays at
  59.83 Hz on purpose. FPS display (F8) now shows game Hz, drawn fps, frame
  time, sound underruns and the monitor refresh rate.
- F12 screenshot; on-screen hints (stylus mode, microphone).
- Launcher: settings window split into pages General / Display /
  Touchscreen & Accessibility; new options passed to the game.
- Build format 4: builds from 0.2.3 must be rebuilt.
- Fixed: `frontend_init` now resets per-run display/touch state (matters after a
  soft reset); found by the new test.
- Tests: `port_frontend_sdl` runs the real SDL frontend with the offscreen video
  driver and an SDL virtual gamepad (controller, stylus, the 0.2.2 "Up" bug,
  layout pixel checks, screenshots); new unit tests for views, stylus and the
  XY word; launcher settings tests.
- BISR: `port/` changes: `input_map.c/.h`, `frontend_sdl.c`, `frontend.h`,
  `boot_test.c` (options, main-screen report, XY word helper),
  `input_map.c` now also in the headless build (`run_boot.bat`, cmake).

### Fixed / added (develop) - 0.2.3-preview (after the first play test)
- **Up did not work** (keyboard and controller): the runtime wrote a "pen up"
  flag into bit 6 of `HW_BUTTON_XY_BUF`, which the game ORs with KEYINPUT, so Up
  always read as released, and while the touch screen was held Up read as
  pressed. The word now holds only X/Y (and the lid bit) as the NitroSDK ARM7
  writes it (`pad_xyButton.c`). Bug introduced by BISR in `beb64c8`.
- Touch: the first touches are logged to `game.log` with the game's own touch
  buffer (`samplingBufs`, 0x0205bac4) for diagnosis.
- Settings: **Language** (English, French, German, Italian, Spanish; written to
  the firmware user settings the game reads with `OS_GetOwnerInfo`), **VSync**,
  **Show FPS**, **Sound buffer** (85-270 ms). After the sound runs dry it restarts
  with a short silence instead of crackling on every frame.
- Build format 3: builds made before 0.2.3 must be rebuilt (the game program
  needs the new options).

### Fixed (develop) - 0.2.2-preview
- 0.2.1 wrote `bisr_build.json` without `rom_sha1` and `profile` (a code comment
  hid them), so every build was reported as "belongs to a different ROM". The
  fields now come from `setup_game.build_info()`, which is unit-tested.

### Fixed (develop) - game did not start from BISR.exe (0.2.1-preview)
- The game program reads its data files from the ROM while it runs and looked
  only for `<build>/orig/baserom.nds`, which the BISR build never creates, so it
  exited at once with code 2. The runtime now takes `--rom <file>` (or `BIS_ROM`),
  the launcher passes the selected ROM, and a ROM that cannot be read gives exit
  code 4 with a message instead of 2 (= wrong arguments).
- Builds made by 0.2.0 (`bisr_build.json` format 1) are reported as needing
  BUILD GAME again instead of being offered for PLAY.
- After a failed start the launcher log shows the last lines of `game.log`.

### Added (develop) - alternate European dumps
- A CLJP revision 0, full-size ROM with a different SHA-1 is now shown as
  ALTERNATE DUMP - CODE CHECKED DURING BUILD instead of being rejected. It is not
  treated as supported: `setup_game.py` extracts it, runs `dsd init` and compares
  every code module hash (main, ITCM, DTCM, 141 overlays) with
  `port/config/eur`; the build continues only if all 144 match (else exit 5 with
  the list of differing modules). `bisr_build.json` records `verification`.
- Secure area (encrypted/decrypted) and padding detection in the launcher and
  `bisr-rominfo`. An encrypted secure area needs the player's own ARM7 BIOS:
  BISR.exe asks for it, `setup_game.py --arm7-bios` passes it to
  `dsd rom extract --arm7-bios` (exit 4 if missing or unusable). Never bundled.
- `port/recomp/rom_check.py` (BISR) with unit tests (`port_rom_check`), smoke
  test step 6 (encrypted synthetic dump asks for the BIOS).

### Added (develop) - Windows app
- `BISR.exe` (Win32, no runtime dependencies): select ROM (file dialog or drag
  and drop), identification (title, game code, region, revision, size, SHA-1,
  SHA-256; SUPPORTED / IDENTIFIED BUT UNSUPPORTED / INVALID ROM / UNKNOWN ROM),
  compatibility list, BUILD GAME with real build stages and log, cancel,
  hash-keyed build cache with damaged/incomplete detection, PLAY, settings,
  automatic save backups, log window, portable mode (`portable.txt`).
- ROM profiles: Europe CLJP rev 0 (playable), USA CLJE (recognised, not
  buildable yet: no recompiler profile), Japan, Korea. SHA-256 implementation.
- `scripts/windows_tools.json` + `fetch_windows_tools.py`: pinned dsd 0.12.1,
  Ninja 1.13.2, w64devkit 2.11.0 (GCC 16.2.0), SDL 3.4.20, Python 3.12.10,
  each download checked against SHA-256.
- `scripts/package_windows.py` builds `BISR-Windows-x64.zip`;
  `smoke_test_package.py` checks it in CI (self-test, tools start, bundled GCC
  builds the runtime, build script rejects a non-game ROM).
- `setup_game.py --work`: everything made from the ROM goes to a separate
  folder (default `%LOCALAPPDATA%\BISR`), `stage` lines, `bisr_build.json`;
  a half-finished extraction is redone instead of reused.
- Fast forward (Tab, hold or toggle, 2-4x; game logic runs every frame,
  drawing and sound are skipped) and a volume setting.
- Text speed (Original, 1.5x, 2x, Instant): hook on `clMesWin::advanceText`
  (EUR 0x0200ef50) that sets its reveal flags; the game keeps its speed.
- Screen layouts: vertical, side by side, top or bottom only, swap (F10),
  integer scaling; touch follows the bottom screen wherever it is drawn.

### Fixed (develop)
- Soft reset when started from BISR.exe: the game exits with code 75 and the
  launcher starts it again (re-executing itself would have looked like the
  game closed).
- `gen_ninja.py`: paths with spaces broke compilation.

### Added (develop)
- `port/`: bis-recomp imported from DenisTRW/bis-recomp@ac5c1da (GPL-3.0).
- Touch screen: ARM7 auto-sampling with per-frame samples, firmware touch
  calibration, mouse and controller stylus.
- Microphone: ARM7 MIC protocol on PXI channel 9 (was unanswered).
- Controller support via SDL3 gamepads.
- POSIX fiber backend: the runtime builds and runs its tests on Linux/macOS.
- `BIS_INPUT` headless scripts accept `touch@X/Y` and `mic`.
- `bisr-rominfo` reports SHA-1, CRC32 and whether the dump is the supported
  Europe CLJP revision 0.
- CMake targets and CI for runtime unit tests and ROM-free link checks.
- Power management (PXI channel 8): PMIC register model; the mic scenes'
  `PM_SetAmp`/`PM_SetAmpGain` calls no longer wait forever.
- Save file by default: the windowed game saves to `port/saves/bis.sav` even
  when started without `--save` (BISLauncher and `run_pc.bat` did not pass it,
  so progress was lost on exit). `--no-save` disables it.
- Save round-trip test through the ARM7 card protocol.
- Soft reset (L+R+Start+Select): `OS_ResetSystem` waited forever for the
  ARM7 on PXI channel 12. The windowed game now saves, closes and restarts
  itself with the same arguments (`BIS_NO_RESTART=1` disables this).

### Changed
- Project license: GPL-3.0-only (required by the bis-recomp import).

### Added
- CMake build (C++20) with warning flags and optional warnings-as-errors.
- `bisr_rom` library: NDS cartridge-header parser and header CRC-16.
- `bisr-rominfo` CLI to inspect a user-supplied ROM header.
- Dependency-free unit tests with synthetic fixtures (11 tests).
- GitHub Actions CI for Windows, Linux and macOS, plus a prohibited-data guard.
- `.gitignore` covering ROMs, saves, firmware, generated code, credentials.
- Project docs: README, CLAUDE.md, PROJECT_STATE.md, ROADMAP.md,
  references/REFERENCES.md, THIRD_PARTY_NOTICES.md.
