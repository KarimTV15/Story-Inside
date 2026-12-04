# Audio in BISR

Status: **0.2.5-preview**. Everything below was tested with synthetic data only
(`port_sound`, `port_frontend_sdl`); none of it has been heard with the game yet.

## Architecture

```
game (ARM9, recompiled) --IPC channel 7--> sound.c (replaces the NitroSDK ARM7 sound driver)
    command lists                              sequencer (SSEQ), 16 channels, envelopes,
                                               ADPCM/PCM/PSG/noise, alarms for streams,
                                               mixer 32728 Hz stereo -> ring buffer (2 s)
frontend_sdl.c: once per shown frame takes that frame's samples (~547) -> SDL audio stream
    (SDL resamples to the device rate) ; frontend_pace waits until the queue is below the
    "Sound buffer" setting, so the sound card sets the game's speed (59.83 Hz).
```

* `sound.c` comes from bis-recomp (GPL-3.0); BISR changes are marked `BISR`.
* Everything runs on the game's thread, once per emulated frame. There is no audio callback
  in BISR's code: SDL's own audio thread only reads the stream. Nothing in the audio path
  allocates memory per frame or takes a lock of BISR's.
* The game's sample data is played from the game's memory at run time; BISR contains no
  game audio.

## Crackling: causes found and what was done

| Cause | Effect | Status |
|---|---|---|
| Sound queue ran dry after a slow frame; every later frame started too late | crackle on every frame until restart | 0.2.3: after running dry, half the buffer is refilled with silence (one short gap instead of continuous crackle) |
| Queue too short for some PCs | frequent underruns | 0.2.3: *Sound buffer* setting (85–270 ms); it changes the pacing target, i.e. how much sound is queued |
| VSync on a monitor slower than 59.83 Hz (e.g. 50 Hz) | the game produced less sound than played: underrun every frame | 0.2.5: VSync is switched off on such monitors (message in game.log) |
| Missing effects (vibrato, portamento, sweep) | wrong-sounding music rather than crackle | 0.2.5: implemented, see below |
| Mixer clipping (16 channels summed, then halved) | distortion in loud passages | 0.2.5: **counted**, not changed: the FPS display (F8) shows `clip N`, and game.log gets a line per second with underruns/clipped samples. Changing the mix level without knowing the DS mixer's exact scaling would be guesswork |

Underruns and clipping are now visible separately, so a play-test report can show which of
the two remains.

## Effects added in 0.2.5

Implemented from the public meaning of the SSEQ commands (format documentation of the
community, not from Nintendo SDK source code):

| Command | Meaning | Implementation |
|---|---|---|
| 0xCA / 0xCB / 0xCC / 0xCD | modulation depth / speed / type (pitch, volume, pan) / range | sine LFO per note, advanced each driver frame (5.2 ms); default speed 16, range 1 |
| 0xE0 | modulation delay | LFO starts after the given number of driver frames |
| 0xC9 / 0xCE / 0xCF | portamento key / on-off / time | the note starts at the previous key and glides; time 0 = over the whole note, otherwise time²·distance/2048 frames |
| 0xE3 | pitch sweep | the note starts the given 1/64 semitones away and glides to its key |

The exact scaling (how much pitch change one unit of depth gives, glide curve) follows that
documentation and is **not verified against real hardware or the game**. If music sounds
off, compare with a DS and report it.

Still missing: sound capture (echo/reverb effects some games use), some rarely used
sequence commands (they are skipped, as before).

## Sample interpolation (setting)

*Sound interpolation*: **Original (DS)** (default) holds each sample, as the DS hardware
does. **Smooth** interpolates linearly between samples, which softens the harsh high tones
of low-rate samples but changes the sound. Interpolation is computed between the previous
and the current sample (no look-ahead into ADPCM data; ~30 µs delay) and handles loop
points.

## Tests (`port/recomp/test/test_sound.c`, synthetic)

Pitch of a plain note (C4 within 1.5 samples), vibrato, modulation delay, tremolo (volume),
portamento (time 0 and timed), portamento off, pitch sweep, interpolation on a looped PCM16
direct channel (as used by streams), clip counter, sample queue (exact hand-out,
overflow). The effect tests fail with the 0.2.4 `sound.c`.
