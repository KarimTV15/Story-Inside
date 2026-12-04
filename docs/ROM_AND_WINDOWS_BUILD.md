# Identifying your ROM and building the game on Windows

BISR never needs your ROM uploaded anywhere. Everything below runs locally on
your PC. Nothing from the ROM is ever committed to git.

## 1. Which ROM is supported

| | |
|---|---|
| Game | Mario & Luigi: Bowser's Inside Story (Nintendo DS) |
| Region | Europe |
| Game code | `CLJP` |
| Revision | `0` |
| File size | `134217728` bytes (128 MiB, untrimmed) |
| SHA-1 | `5F35BFBF79A0947740795DD770D99E8EEA3AC85E` |
| CRC32 | `9C2F90A6` |

The USA version (`CLJE`), the Japanese version, other revisions and trimmed
dumps do not work. The recompiler's configuration (`port/config/eur`) describes
exactly this binary.

### Other dumps of the same cartridge (different SHA-1)

Dumps of the same European cartridge can have a different SHA-1 without different
game code: the ARM9 *secure area* can be stored encrypted (as on the cartridge) or
decrypted, and the unused space at the end can be filled with `0xFF` or `0x00`.
BISR shows such a file as **ALTERNATE DUMP - CODE CHECKED DURING BUILD** (with
"Secure area" and "Padding" lines) when game code, revision and size match.

It is not treated as supported by its header. BUILD GAME:

1. extracts it with dsd. If the secure area is **encrypted**, dsd needs the
   Nintendo DS **ARM7 BIOS** to decrypt it: BISR asks for your own dump
   (`biosnds7.rom`, 16384 bytes). It only reads the file; it is never bundled,
   copied or uploaded. The path is remembered in `arm7_bios.txt` in the data folder.
2. runs `dsd init` on the extracted game and compares the hash of **every code
   module** (main ARM9 program, ITCM, DTCM and all 141 overlays) with the hashes in
   `port/config/eur/arm9/config.yaml`, which were made from the supported dump.
3. continues only if all 144 match. Otherwise it stops (exit code 5) and lists the
   modules that differ: the dump is patched, translated, hacked or damaged.

`bisr_build.json` records how the ROM was verified (`"verification": "sha1"` or
`"modules"`). Exit codes of `setup_game.py`: 3 = not the supported release,
4 = ARM7 BIOS needed or not usable, 5 = game code differs.

## 2. Easiest: BISR.exe (preview)

1. Get `BISR-Windows-x64.zip` (GitHub Actions run of this repository, job
   *Windows package*, artifact `BISR-Windows-x64`; it contains the zip and its
   `.sha256`). Extract it to a folder you can write to.
2. Double-click `BISR.exe`, click **SELECT ROM** (or drop the `.nds` file on the
   window). BISR shows game, region, revision, game code, size, SHA-1, SHA-256 and
   one of SUPPORTED / ALTERNATE DUMP - CODE CHECKED DURING BUILD /
   IDENTIFIED BUT UNSUPPORTED / INVALID ROM / UNKNOWN ROM (see above).
3. **BUILD GAME** runs the stages below with the bundled tools; the log is in
   `%LOCALAPPDATA%\BISR\logs\build-*.log`.
4. **PLAY**. Saves: `%LOCALAPPDATA%\BISR\saves\eur\bis.sav`, with up to 10
   automatic backups in `backups\` (made each time you click PLAY).

With a file `portable.txt` next to `BISR.exe`, everything goes to `data\` next
to it instead. `BISR.exe --selftest-full` checks every bundled file against
`tools\manifest.txt`.

Please report: the build log if a build fails, `logs\game.log` and the scene
you reached if the game stops. They contain paths and hashes, no game data.

## 3. Checking your ROM by hand

### Quickest: PowerShell, nothing to build

```powershell
Get-FileHash -Algorithm SHA1 "C:\path\to\your.nds"
```

```powershell
(Get-Item "C:\path\to\your.nds").Length
```

The hash must be `5F35BFBF79A0947740795DD770D99E8EEA3AC85E` and the length
`134217728`.

### Detailed: `bisr-rominfo`

`bisr-rominfo` prints the cartridge header (game code, revision, ARM9/ARM7
layout, overlay table), the SHA-1 and CRC32, and a verdict. It reads the file
and writes nothing. Exit code 0 means "supported".

With CMake and a compiler (Visual Studio 2022 or MinGW), from the repository root:

```powershell
cmake -S . -B build
```

```powershell
cmake --build build --config Release --target bisr-rominfo
```

```powershell
.\build\Release\bisr-rominfo.exe "C:\path\to\your.nds"
```

(With a single-config generator such as Ninja or MinGW Makefiles the program
is `build\bisr-rominfo.exe`.)

Without CMake, using the w64devkit compiler the game build needs anyway
(`port\tools\w64devkit`), from the repository root:

```bat
port\tools\w64devkit\bin\g++.exe -std=c++20 -O2 -I include src\rom\crc16.cpp src\rom\nds_header.cpp src\rom\hash.cpp src\rom\supported.cpp src\rom\profiles.cpp tools\bisr-rominfo\main.cpp -o bisr-rominfo.exe
```

```bat
bisr-rominfo.exe "C:\path\to\your.nds"
```

Expected last line for the right dump:

```
Result:         SUPPORTED
                Mario & Luigi: Bowser's Inside Story, Europe (CLJP), verified by SHA-1.
```

## 4. Building by hand (Windows, developers)

The game build is the upstream bis-recomp process, kept unchanged in `port/`.
It recompiles **your** ROM's code to C on your PC; the result is never
committed or distributed.

Put these tools into `port\tools\` (they are git-ignored):

- [w64devkit](https://github.com/skeeto/w64devkit) 2.11.0 in `port\tools\w64devkit` (or copy the
  one BISR.exe downloaded: `%LOCALAPPDATA%\BISR\toolchain\w64devkit-2.11.0\w64devkit`)
- [Ninja](https://ninja-build.org/) as `port\tools\ninja.exe`
- [dsd](https://github.com/AetiasHax/ds-decomp) as `port\tools\dsd.exe`
- [SDL 3.4.20](https://github.com/libsdl-org/SDL/releases) MinGW build in `port\tools\SDL3-3.4.20`
- Python 3 on `PATH`

Then:

1. Copy your ROM to `port\orig\baserom.nds`.
2. Extract it:

   ```bat
   port\tools\dsd.exe rom extract --rom port\orig\baserom.nds --output-path port\extract\eur
   ```

3. Build and start:

   ```bat
   port\recomp\runtime\run_pc.bat
   ```

   Your save file is kept automatically in `port\saves\bis.sav` (the
   in-game save is written there within ~2 seconds and when you close the
   window). Use `--save <file>` for another location or `--no-save` to start
   without one. Back the file up before testing new builds.

Logs go to the console. Please report which scene you reached and any
"Stopped:" message shown in the window title.

## 5. Controls

| Input | DS |
|---|---|
| W A S D / arrow keys | D-pad |
| K / J | A / B |
| I / U | X / Y |
| Q / E | L / R |
| Enter / Backspace | Start / Select |
| Left mouse button on the bottom screen | Stylus (touch screen) |
| M (hold) | Microphone ("blow") |
| Tab | Fast forward (hold; "toggle" and 2x/3x/4x in BISR.exe settings) |
| F8 | FPS display on/off (game rate, drawn frames, frame time; sound buffer, delay, underruns, dropped frames, clipping) |
| F9 | Show/hide the second screen (16:9 layouts) |
| F10 | Swap the screens (layouts: BISR.exe settings) |
| F12 | Screenshot (BMP, in the game's working folder) |
| F11 / Esc | Fullscreen / Quit |
| L + R + Start + Select | The game's soft reset: the window closes and the game restarts (save is kept) |

Controllers (any SDL3-supported gamepad, plug in any time, up to 4):

| Controller | DS |
|---|---|
| Face buttons, by position: right / bottom / top / left | A / B / X / Y |
| D-pad or left stick | D-pad |
| LB or LT / RB or RT | L / R |
| Start / Back (View) | Start / Select |
| Right stick | Moves the stylus cursor on the bottom screen |
| Right stick click (R3) | Stylus mode on/off (see below) |
| Left stick click (L3) | Microphone ("blow") |

Stylus mode (0.2.4) plays the touch screen with the controller: the left stick also
moves the cursor, **A / LB / RT** touch while held (drag by moving), **X** taps
rapidly, **Y** draws circles. The d-pad, B, R, Start and Select keep working.
Speed, precision, assists, cursor and hints: BISR.exe settings, page
*Touchscreen / Accessibility*. Details and limits: [PC_EXPERIENCE.md](PC_EXPERIENCE.md).

Set the environment variable `BIS_PAD_LAYOUT=label` to map by the printed
labels instead (Xbox: A = A, B = B, X = X, Y = Y).

## 6. Headless test runs

`port\recomp\runtime\run_boot.bat` runs without a window and writes PNG frames.
`BIS_INPUT` scripts inputs by frame, for example:

```bat
set BIS_INPUT=300:start,420:a,600:touch@128/96,700:mic
```

`touch@X/Y` touches bottom-screen pixel X/Y and `mic` blows into the
microphone, each for 6 frames.
