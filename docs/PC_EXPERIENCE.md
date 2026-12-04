# BISR 0.2.4 – PC experience: controller touch screen, 16:9, timing

This document records what was investigated for 0.2.4, what was implemented, how it is
tested, and where the limits are. "Unit-tested" and "integration-tested" below mean
tested **without** the game (synthetic data); nothing in this document was verified with
the real ROM unless it says so.

## 1. Touch screen without a touch screen

### How the game reads the touch screen

The game uses the NitroSDK touch-panel library. The data path in BISR is the real one:

1. The ARM9 game code asks the ARM7 for auto-sampling (PXI tag 6). BISR's ARM7
   replacement (`port/recomp/runtime/arm7_spi.c`) answers like the real ARM7 does.
2. Once per frame the ARM7 replacement writes a `SPITpData` sample (raw x/y,
   touch flag, validity) to `HW_TOUCHPANEL_BUF` (0x027FFFAA) and sends command 0x10.
3. The SDK callback copies it into the game's sample buffers; the game converts raw
   values with the firmware calibration that BISR writes at 0x027FFCD8.

Mouse and controller only decide *which* point is pressed (`HostInput`). No game memory
is changed to fake a touch, and nothing is patched per mini-game.

### Where the game uses it (from the relocation tables, `port/config/eur/arm9`)

| SDK function (EUR address)       | Called from overlays |
|---------------------------------|----------------------|
| start sampling (0x0201E380)      | 004 005 006 007 012 019 055 122 123 128 129 |
| stop sampling (0x0201E434)       | 004 006 007 011 012 122 123 128 |
| read touch point (0x0201E48C)    | 004 007 008 122 128 129 |

Overlays 003/004 are the field, 008 is the battle system; 122–129 are used by the
bottom-screen menus and the Bowser/body mini-games. Overlays that use the microphone
(PXI tag 9): 081, 101, 120, 125, 131. The exact mini-game each overlay belongs to was not
mapped: that needs the game running, which is not possible in CI.

### What every touch interaction needs, and what the controller stylus provides

| Interaction kind (DS)           | Controller (stylus mode, R3)           |
|---------------------------------|----------------------------------------|
| tap a button / menu item        | move cursor, press A (or LB/RT)        |
| hold                            | hold A                                 |
| drag / draw a line / slide      | hold A and move the left or right stick|
| rapid tapping                   | hold X (assist: 10 taps/s)      |
| circles / rubbing               | hold Y (assist: circle, r = 28 px)     |
| blow into the microphone        | L3 (or M on the keyboard)              |

Stylus options: speed, precise (curved) response, assists on/off, cursor visibility,
hints. The d-pad, B (east), R, Start and Select keep working in stylus mode; the left
stick and A/X/Y/LB/RT are taken by the stylus while it is on, and given back when R3
switches it off.

### Mini-game assist / auto-complete / skip

Not implemented. A safe "auto-complete" or "skip" needs, for each mini-game, the
variable that holds its result and the code path that hands the result back to the
story, so that rewards and progress are exactly those of a legitimate win. Finding those
requires reverse engineering each overlay with the game running; writing a guessed value
risks corrupting progress or save data, which the task forbids. The generic assists
above (rapid tap, circles, slow precise cursor) are the safe alternative: they produce
normal touch input that the game evaluates itself.

## 2. Display: Immersive 16:9

Layouts (`BIS_LAYOUT` / launcher "Screens"): Immersive 16:9 (new default), Original DS
(vertical), Side by side, Main + overlay, Main screen only, Bottom screen only.

* **Main screen** = the screen the game's main graphics engine draws on (POWCNT1 bit 15),
  so it follows the game when the action moves to the touch screen. A change is only
  followed after it has lasted 10 frames (no flicker during fades). F10 swaps manually.
* **Overlay** (second screen): Auto (shown in stylus mode, for 3 s after mouse use, and
  while the game samples the microphone), Always or Never; F9 toggles. Position (4
  corners), size (20–50 % of the window height) and opacity (40–100 %) are settings.
  Mouse touches on the overlay go to the touch screen at the right coordinates.
* **Backdrop**: the side bars show a blurred, darkened copy of the main screen (32x24
  box filter, scaled up). It only shows pixels the game drew; nothing is invented.
* Window: 16:9 (640x360 per scale step), resizable, F11 fullscreen at desktop resolution.
* Hints and the FPS display are drawn with SDL's built-in debug font.

### True widescreen rendering – investigated, not feasible

The DS draws each screen as 2D background layers and sprites (256 pixels wide, tile maps
and OAM coordinates fixed to that width) mixed with one 3D layer. Widening the 3D
projection alone would show 3D geometry beyond the 2D layers, which end at 256 pixels –
menus, HUD, text boxes and most backgrounds are 2D. Many areas are also built only as
wide as the camera can see (no scenery beyond the edges). A true widescreen mode would
need per-scene changes to the game's layer setup and culling; it is not done, and the
16:9 composition above is used instead.

## 3. Timing and frame rate

### Audit

* `mainLoop` runs the game's task list once per VBlank; the VBlank handler counts
  `frameSkips`. Movement, animation, physics, timers, battle timing (action commands),
  music sequencing and mini-game timing are all counted in frames. There is no
  delta-time in the game logic.
* BISR runs one emulated DS frame per presented frame, paced by the sound card queue
  (or by the clock at 16.715 ms when muted).

### Consequence

Running the simulation faster than 59.83 Hz would make the game run faster, not
smoother. Interpolating between two DS frames is not possible either: the runtime only
receives finished 256x192 pixel images (the game keeps no "previous position" for
objects that BISR could blend), and blending images produces ghosting, not motion.
Therefore the **simulation rate stays at the original 59.83 Hz**, as the task requires
when the game cannot be safely simulated faster.

What was done instead:

* VSync option: each new DS frame is shown at a monitor refresh (no tearing). On a
  120/144/165 Hz monitor a frame simply stays visible for two or more refreshes.
* FPS display (F8): `game` = simulated DS frames per second, `draw` = presented frames,
  `ms` = average time between presented frames, `underruns` = times per second the sound
  ran dry, `display` = monitor refresh rate (read from SDL, not hard-coded).
* Fast forward (Tab) is unchanged: it runs the simulation faster on purpose.

## 4. Tests

| Test | What it covers | Kind |
|------|----------------|------|
| `port_input_map` | view rectangles for all layouts, overlay corners/size/opacity clamps, touch mapping through overlay, stylus mode/move/press/drag/tap/circle, XY word never contains bits 0–9 | unit (pure C) |
| `port_frontend_sdl` | the real SDL frontend with SDL's offscreen video driver and an SDL virtual gamepad: D-pad/stick Up, stylus on/off, touch down/up, drag, rapid tap, circle, Up while touching (0.2.2 bug), A returns to a DS button after stylus mode, pixel checks of every layout, hysteresis state reset on re-init, screenshots | integration (no ROM) |
| `bisr_unit_tests` | launcher settings: immersive default, existing settings kept, all new options passed to the game, each setting on a settings page | unit |
| `port_rom_check` | build format 4 in `bisr_build.json` | unit |

Screenshots made by `port_frontend_sdl` (synthetic test pattern: red = top screen, blue =
bottom screen) are written to `build/frontend_shots/`. They show the layouts, not the
game.

Not tested without the ROM: how each mini-game reacts to the stylus assists, whether the
main-screen detection picks the expected screen in every scene, audio/video sync over a
long session, and saves/soft reset with the new frontend (code paths unchanged).
