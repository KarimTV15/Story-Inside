# Audio in BISR

Status: **0.2.7-preview**. Everything below was tested with synthetic data only
(`port_sound`, `port_sound_fuzz`, `port_frontend_sdl`, `port_whole_app`). **None of it has been heard with the game yet**: that
needs a play test with the ROM.

## Architecture

```
game (ARM9, recompiled) --IPC channel 7--> sound.c (replaces the NitroSDK ARM7 sound driver)
    command lists                              sequencer (SSEQ), 16 channels, envelopes,
                                               ADPCM/PCM/PSG/noise, alarms for streams,
                                               master volume, mixer 32728 Hz stereo
                                               -> ring buffer (2 s)
frontend_sdl.c: once per shown frame takes that frame's samples (~547) -> SDL audio stream
    (SDL converts 32728 Hz to the device rate) ; frontend_pace waits until the queue is below
    the "Sound buffer" setting, so the sound card's clock sets the game's speed (59.83 Hz).
```

* `sound.c` comes from bis-recomp (GPL-3.0); BISR changes are marked `BISR`.
* Everything runs on the game's thread, once per emulated frame. There is no audio callback
  in BISR's code; SDL's own audio thread only reads the stream (SDL locks it). Nothing in the
  audio path allocates memory per frame.
* **No drift**: the mixer produces exactly 32728 samples per emulated second of DS clock
  (33.513982 MHz, 560190 cycles per frame; checked over 10 minutes by `port_sound`), and the
  game is paced by the sound queue, so it can neither run ahead of nor fall behind the
  sound card.
* The game's sample data is played from the game's memory at run time; BISR contains no
  game audio.

## Echo / reverb: not used by this game

On the DS, echo and reverb are made with the two hardware **capture** units: they record
the mixer output into memory, and channels 1 and 3 play it back delayed (NitroSystem's
`NNS_SndCaptureStartReverb`, or effects via `NNS_SndCaptureStartEffect`; the low-level call
is `SND_SetupCapture`, driver command 17).

Evidence that *Bowser's Inside Story* (EUR) does not use it, from the symbol and relocation
tables (`port/config/eur`, mlbis-decomp):

* `SND_SetupCapture` is not in the game's code at all, so driver command 17 can never be
  sent.
* Of NitroSystem's capture module, only `NNSi_SndCaptureInit`, `NNSi_SndCaptureMain`,
  `NNSi_SndCaptureStop` and the sleep hooks are linked (0x0203004c–0x020302c0, followed
  directly by `NNS_SndArcInit`). They are called by `NNS_SndInit`/`NNS_SndMain`. None of the
  functions that *start* a reverb, an effect or sampling is in the binary.
* `SND_SetOutputSelector` (command 25) is called only from `NNSi_SndCaptureStop`.
* One data word in overlay 013 equals the address of `NNSi_SndCaptureStop`; it lies inside
  a large data block and is most likely a value that only looks like a pointer. Without the
  ROM it could not be inspected.

So there is no echo for BISR to emulate. Echo you hear in the music is part of the
sequences themselves (delayed copies of notes), which BISR already plays. BISR therefore
does **not** add an echo effect: an invented delay would make the game sound less like the
DS, not more. (0.2.5's documentation called echo "missing"; that was wrong.)

Driver commands that BISR ignores, and why: 17 (capture, see above), 22 surround decay and
24 master pan (`SND_SetSurroundDecay`/`SND_SetMasterPan` are not in the game), 25 output
selector (only sent when stopping a capture that never starts), 30–33 cache/driver-info
hints (no effect on the sound).

## Effects: verified against an independent implementation

0.2.6 compared every effect with **SSEQPlayer** (Naram Qashat, BSD-licensed, an independent
reimplementation of the DS sequence player derived from fincs' FeOS Sound System). Only its
behaviour was used; no code was copied. Result:

| Effect | 0.2.5 | 0.2.6 |
|---|---|---|
| Vibrato (0xCA–0xCD, type 0): counter + speed·64 per driver frame, wrap 0x8000, sine of counter>>8, ·depth·range >>8 | matched | unchanged |
| Tremolo (type 1): ·60 >>14 in 0.1 dB | matched | unchanged |
| Pan modulation (type 2) | scaled >>14: **64 times too weak** (inaudible) | >>8, like pitch: depth 127 swings ~63 steps |
| Modulation delay (0xE0): counts driver frames, LFO paused meanwhile | matched | unchanged |
| LFO on tied notes | kept running | restarted (counter and delay), as the reference does |
| Portamento key/on/time (0xC9/0xCE/0xCF), glide (key distance·64, time²·distance/2048 frames) | matched | unchanged |
| Portamento with time 0 | glide length converted to driver frames | counted in sequence ticks, so it follows tempo changes |
| Pitch sweep (0xE3) | applied without portamento; did not change the flag | **turns portamento on**; no sweep while portamento is off |
| Tied notes with portamento off | no glide | sweep recomputed on every tied note (no glide unless on) |
| Previous key after each note (with or without portamento) | matched | unchanged |
| Total volume | could exceed full volume (positive tremolo) | clamped at full volume, as the driver does |
| Envelope (attack multiply, decay/release subtract, end at −92544) | matched | unchanged |
| Master volume (command 23) | ignored | applied (the game lowers it in overlays 081, 101, 131: microphone scenes) |

### 0.2.7: second comparison (volume, pitch, PSG, noise)

0.2.7 compared the remaining arithmetic with SSEQPlayer and, for the hardware side, with
DeSmuME's `SPU.cpp` (GPL, read only; nothing copied). Results:

| Item | Reference | BISR before | BISR 0.2.7 |
|---|---|---|---|
| Volume 0..127 → 0.1 dB (velocity, track, expression, player) | 400·log10(x/127); 1 → −72.2 dB, 0 → silent | same for 2..127; 1 was **silent** (−72.3 dB) | 1 → −72.2 dB (quiet, audible) |
| Pitch bend | (bend·range) >> 1, rounds down | rounded towards zero (negative bends up to 1/64 semitone sharp) | rounds down |
| 7-bit channel volume and divider (÷1/2/4/16) | hardware steps | exact gain | hardware steps from the formula "largest divider whose 7-bit value fits"; equal to SSEQPlayer's table in 719 of 724 entries, the other 5 one step apart (table compared offline, not copied). Above −24 dB the level changes ≤ 0.12 dB |
| Pan | trackPan + extPan + instrument pan + modulation, 0..127 | same | unchanged |
| PSG duty | DeSmuME: high for steps 0..duty of 8, duty 7 = always high. SSEQPlayer: high at the *end* of the cycle, duty 7 = always low | as DeSmuME | unchanged: the two sources disagree; DeSmuME (hardware emulator, agrees with GBATEK "high = (n+1)/8") was followed. The phase difference is inaudible; duty 7 would be a silent DC offset either way |
| Noise | LFSR start 0x7FFF, feedback ^0x6000 (both sources) | same | unchanged |
| Envelope attack | SSEQPlayer repeats the multiply in one update until the 7-bit level changes | one multiply per update | **not changed, not verified**: only matters for very slow attacks near silence |
| Random (0xA0/0xB6) | value % range | multiply-shift | not changed: same range, different sequence; the DS generator is not documented |

### 0.2.9: mixer level and pan

After the owner's real-ROM report ("audio not completely accurate"), the remaining mixer
difference was changed to the hardware behaviour:

| Item | Hardware (GBATEK sound block diagram; DeSmuME SPU agrees) | BISR up to 0.2.8 | BISR 0.2.9 |
|---|---|---|---|
| Mixer level | 16 channels added, master volume n/128, clipped at the 16-bit range (sum/64 into the 10-bit DAC) | sum **halved** (6 dB quieter, clipped later than the DS), master n/127 | DS level, master n/128; `BIS_AUDIO_HEADROOM=1` restores the halved level |
| Pan | left (128−p)/128, right p/128; 64 = exactly half on both sides | /127 (centre 0.07 dB to the right) | /128 |
| Direct channels (streams) | volume n/128 | n/127 | n/128 |

One full-volume channel in the centre now peaks at 16128 per side (0x7FFF·127/128·64/128·
127/128); three of them in phase clip, as they would on the DS (counted by `clip` on F8).
Clipping is part of the DS sound; if a scene clips audibly more than on a DS, the old level
can be compared with `BIS_AUDIO_HEADROOM=1`.

Still **not verified**: the attack-curve detail and the random generator (table above), and
the whole mixer against a real DS recording. Synthetic tests only.

## Crackling and clicks

| Cause | Status |
|---|---|
| Sound queue ran dry after a slow frame | 0.2.3: refilled with half the buffer of silence (one short gap). 0.2.6: the sound after the gap fades in over 2 ms, so the gap does not click |
| Sound dropped (fast forward, queue far over target) | 0.2.6: counted (`dropped` on F8) and faded in afterwards |
| Queue too short for the PC | *Sound buffer* setting |
| VSync on a monitor slower than 59.83 Hz | 0.2.5: VSync switched off on such monitors |
| Mixer clipping | counted (`clip` on F8, game.log); 0.2.9: clips where the DS clips (see above) |

## Diagnostics (F8)

Second line of the F8 display:

```
sound 120 ms (89% of buffer)  delay ~131 ms  underruns 0  dropped 0  clip 0
```

* `sound`: sound waiting in the queue, and how full it is compared with the *Sound buffer*
  target. Close to 100 % is normal; far below means the PC cannot keep up.
* `delay`: estimate of the delay from game to speaker: the queue plus one buffer of the sound
  device (as reported by SDL). Drivers add more that SDL cannot see.
* `underruns`, `dropped`, `clip`: per second. If there is no sound, the line says why
  (switched off, or the error from SDL).

game.log gets a line per second with underruns, dropped frames and clipped samples when any
occur, and at start the device's rate and buffer size.

## Settings

| Setting | Effect |
|---|---|
| Volume | gain of the SDL stream, 0–100 % |
| Sound buffer | target length of the queue: 85, 135, 200 or 270 ms. Larger prevents underruns and adds delay |
| Sound interpolation | **Original (DS)**: holds each sample like the hardware (default). **Smooth**: linear interpolation between samples, softer high tones |

Smooth vs Original, measured on a looped 8.2 kHz sine (`port_sound`): the largest jump
between output samples drops from 774 to 194, i.e. far less of the harsh aliasing of
low-rate samples. Smooth adds one sample (~30 µs) of delay and changes the character of
the sound; it is not what the DS does, so it stays optional. A higher-quality interpolation
setting was considered and not added: SDL already converts the 32728 Hz output to the
device rate with its own resampler, and a third option would have no clear benefit over
these two.

## Tests (`port/recomp/test/test_sound.c`, synthetic)

Synthetic PSG instrument bank and hand-written sequences (no game data). Checked: pitch of
a plain note; vibrato; modulation delay; tremolo; pan modulation depth; portamento (time 0
and timed); portamento off; pitch sweep; 0xE3 switching portamento on and 0xCE switching it
off; tremolo never louder than the plain note; master volume; LFO restart on tied notes;
interpolation on a looped PCM16 channel; clip counter; 10 minutes of a looping sequence
(exact sample count, no clipping); silence and free channels after stopping; the sample
queue (exact hand-out, overflow); 0.2.7: velocity 1 audible and on the same hardware step
as velocity 3, velocity 0 silent; pitch bend rounding (each fails on the 0.2.6 code). The six checks for the 0.2.6 fixes fail on the 0.2.5
`sound.c`. All tests also run under AddressSanitizer and UndefinedBehaviorSanitizer.

The fade-in after a gap and the F8 sound line are not covered by an automated test (they
need a real sound device); they are untested in game.
