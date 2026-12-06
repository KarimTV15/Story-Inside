# Diagnostics and logging (0.3.2-preview)

BISR's game program writes structured diagnostic logs. They help the developer find out why
saving or a battle fails on your PC. **The logs observe; they do not fix anything.** A log line
or the summary saying a step happened is not proof that saving or battles work in the game.

All of this is unit-tested with synthetic inputs (no ROM). **It has not yet been run with the
real game.**

## Levels

| Level | Default | What is logged | Cost |
|---|---|---|---|
| `NORMAL` | yes | warnings, errors, every save step, battle start/end/state changes, summaries | negligible |
| `DETAILED` | | + per-call details (card requests and replies, EEPROM pages, IPC, VRAM bank changes, display mode, audio sequences, slow operations) | small |
| `TRACE` | | + every IPC FIFO word, DMA transfer, interrupt delivery and sound command | large logs, slower |

Use `TRACE` only to reproduce one problem; it is never the default.

## How to enable DETAILED or TRACE

Any of these (the first one that is set wins):

1. **BISR.exe command line** (applies to every game started from that window):

   ```bat
   BISR.exe --log-level detailed
   ```

   ```bat
   BISR.exe --log-level trace
   ```

2. **Environment variable** (Command Prompt, then start BISR.exe from the same window):

   ```bat
   set BIS_LOG_LEVEL=trace
   ```

   ```bat
   BISR.exe
   ```

3. **Launcher setting**: Settings → *Advanced* → *Diagnostic log level* → Normal / Detailed / Trace.
   Applies the next time you click PLAY.

The game program itself also accepts `--log-level normal|detailed|trace`, `--log-dir <folder>`
and `--log-max-mb <n>` (the launcher passes the level for you).

## Files

All in the `logs` folder (Settings → Advanced → *LOGS FOLDER*; normally
`%LOCALAPPDATA%\BISR\logs`).

| File | Contents |
|---|---|
| `game.log` | everything the game prints (the previous run is kept as `game.prev.log`) |
| `save.log` | GAME, CARD, EEPROM, SAVE MEMORY, PERSISTENCE and SAVE THREAD events |
| `battle.log` | battle start, init, state changes, cleanup, texture transfer warnings |
| `hardware.log` | CPU, memory, IPC, DMA, interrupts |
| `graphics.log` | VRAM banks, display mode, unsupported layers |
| `audio.log` | sequences, invalid commands, underruns |
| `performance.log` | slow frames and slow operations |
| `diagnostic_summary.txt` | written at exit: counts, warnings and the final save status |
| `crash_report.log`, `crash_report.json` | written if the game crashes: the last 2000 events |
| `diagnostic_snapshot.log` | written on request or after 15 s without a frame (hang) |

Each file starts with a header (version, build format, game code, region, level, settings) and
ends with a footer with its part of the summary. Files are limited to 16 MiB each
(`--log-max-mb`); a reserve of 1 MiB stays for errors and save events, so those are never lost
to a chatty subsystem. The previous run's files are renamed to `*.prev.*`. Writes are buffered;
critical and save events are flushed at once.

## Event format

```
[000012.384921][SEQ:00001284][T:03][ARM7][EEPROM][INFO] EEPROM_WRITE_BEGIN address=0x0120 length=32 page=9 save_op=S0002
```

- `000012.384921`: seconds since start, microseconds (monotonic clock)
- `SEQ`: global event number, in order across all files and threads
- `T`: DS thread number (`--` outside a game thread, `aux` for host threads such as audio)
- CPU: `ARM9`, `ARM7` (BISR's replacement for the second processor) or `SYSTEM`
- subsystem, severity (`TRACE`, `DEBUG`, `INFO`, `WARN`, `ERROR`, `CRITICAL`), event name, arguments
- `save_op=S0002`: every event of one save has the same save operation ID
- `battle_id=B0001`: every event of one battle has the same battle ID

## Save diagnostics

Every save gets an operation ID. Its stages, in order:

`GAME_NEVER_REQUESTED_SAVE` → `GAME_SAVE_FUNCTION_CALLED` → `CARD_WRITE_REQUESTED` →
`EEPROM_WRITE_RECEIVED` → `EEPROM_WRITE_COMPLETED` → `SAVE_MEMORY_MODIFIED` →
`FILE_WRITE_COMPLETED` → `FILE_FLUSH_COMPLETED` → `SAVE_VERIFIED`

The summary's FINAL STATUS names the highest stage the newest save reached and what that
means. `SAVE_VERIFIED` is only reported after the save file was written, flushed, read back and
compared byte for byte. It still only means the file on disk matches what the game wrote; whether
the game can load it is a separate test (load it in the game).

The existing protections are unchanged: temporary file + atomic replace, read-back compare,
retries, backup before each PLAY, `.tmp` recovery.

## Battle diagnostics

`BATTLE_BEGIN`, `BATTLE_INIT_BEGIN`, `BATTLE_CONSTRUCTED`, `BATTLE_INIT_COMPLETE` (with load
time), `BATTLE_STATE_CHANGE` (the battle loop's frame function changes), `BATTLE_CLEANUP`,
`BATTLE_END`. Addresses come from the CC0 decompilation (mlbis-decomp), the same in the European
and USA versions.

If the texture-transfer guard from 0.3.1 skips an impossible transfer, `battle.log` gets
`TEXTURE_TRANSFER_INVALID` and `TEXTURE_TRANSFER_CONTEXT`: the raw entry, its queue index, the
queue's head, tail and capacity, its neighbours, a CPU snapshot and a hypothesis:
`QUEUE_STATE`, `MEMORY_CORRUPTION`, `TIMING`, `INTERPRETATION` or `INVALID_GAME_TRANSFER`.
The hypothesis is a hint from the data, not a diagnosis. The summary shows a visible warning
whenever the guard fired. **The guard firing means the crash was avoided, not that the battle
works.**

Not yet hooked: player/enemy initialisation, battle scripts, animations, scene load timing.

## Hardware, graphics, audio and performance

Counted and summarised: ARM9/ARM7 IPC FIFO traffic (full/empty), DMA by start mode (and
transfers that never complete), interrupts latched while masked and delivered later, VBlank and
HBlank counts, VRAM bank changes, display mode changes, unsupported layers, audio sequences,
invalid sound commands, channel count, underruns, frame time (frames over 16.7 and 33.3 ms, with
1 ms tolerance; a DS frame is 16.715 ms), slow operations (`BIS_SLOW_MS`, default 50 ms).

## Crash reports and hang snapshots

- On a crash the game writes `crash_report.log` and `crash_report.json` (CPU state, game state,
  the last 2000 events), in addition to the minidump.
- **Hang snapshot**, while the game runs:
  - press **Ctrl+F10** in the game window (F10 alone still swaps the screens), or
  - run `BISR.exe --diagnostic-snapshot` in a Command Prompt (the game checks once a second), or
  - wait: after 15 s without a frame the game writes one by itself (`BIS_HANG_SECONDS`).

  The snapshot goes to `diagnostic_snapshot.log`.

## Exporting a report

Settings → Advanced → **EXPORT DIAGNOSTIC REPORT** writes `BISR-diagnostic-<date>.zip` to the
data folder and shows it in Explorer. It contains:

- `report_info.txt`: BISR version, build format, git commit, Windows version, CPU architecture,
  log level, game title/code/profile and ROM SHA-1, the save file's size and CRC-32;
- every `.log`, `.txt` and `.json` file in the logs folder (crash reports, summaries).

### Privacy

The report does **not** contain: ROM contents, game assets, your save data (only its size and
checksum), minidumps, documents, passwords or tokens. Your Windows user name, home folder, ROM
folder, data folder and program folder are replaced by `<USER>`, `<HOME>`, `<ROM_FOLDER>`,
`<DATA>` and `<INSTALL>` in every file. The game program already writes `<HOME>`/`<USER>` in its
own logs. Look inside the ZIP before you send it if you want to be sure.
