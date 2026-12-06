/* Sound-Treiber des ARM7 (Ersatz für den NitroSDK-SND-Treiber).
 *
 * Der ARM9 schickt über IPC-Kanal 7 Adressen von Befehlslisten (SND_FlushCommand). Der echte
 * ARM7 arbeitet sie ab, spielt Sequenzen (SSEQ) mit seinem Sequencer und betreibt die 16
 * Hardware-Kanäle. Über den gemeinsamen Speicher (SNDSharedWork) meldet er Spieler- und
 * Kanalstatus, Tick-Zähler und Sequenz-Variablen zurück; Alarme (für das Nachfüllen von
 * Streams) meldet er über die IPC-FIFO.
 *
 * Umfang: Befehle, Sequencer (Timing, Variablen, Sprünge, Schleifen), Noten mit Instrumenten
 * aus der Bank (SBNK: PCM/PSG/Rauschen, Drum-Sets, Key-Splits; Samples aus SWAR), Hüllkurven
 * (ADSR), Lautstärke/Pan/Tonhöhe in den Einheiten des SDK, Kanalvergabe nach Priorität,
 * direkte Kanäle (Streams), Alarme, Mixer (32728 Hz Stereo).
 * BISR 0.2.5: Modulation (LFO auf Tonhöhe/Lautstärke/Pan: 0xCA-0xCD, Verzögerung 0xE0),
 * Portamento (0xC9, 0xCE, 0xCF) und Tonhöhen-Sweep (0xE3), umgesetzt nach der öffentlich
 * dokumentierten Bedeutung der SSEQ-Befehle (nicht aus SDK-Quelltext; siehe
 * docs/AUDIO.md). BISR 0.2.6: checked against SSEQPlayer (independent, BSD; behaviour only),
 * master volume (command 23). Capture (echo/reverb, command 17) is not implemented because
 * the game never starts it (SND_SetupCapture is not in its code; see docs/AUDIO.md).
 * Alles läuft im Takt der VBlanks des Spiels, also deterministisch. Speicherzugriffe gehen
 * an der Zeitmessung des ARM9 vorbei (der ARM7 läuft parallel). Siehe docs/sound.md.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform.h"
#include "sound.h"
#include "diag.h"   /* BISR 0.3.2 */

void arm7_reply(uint32_t tag, uint32_t flag, uint32_t data);   /* arm7_hle.c */
uint8_t *platform_mem(uint32_t addr);                           /* boot_test.c: ohne Zeitverbrauch */

#define TAG_SND 7

/* ---------------------------------------------------------------- Speicher (ARM7-Sicht) */

static uint8_t m8(uint32_t a) { uint8_t *p = platform_mem(a); return p ? *p : 0; }
static uint16_t m16(uint32_t a) { return (uint16_t)(m8(a) | m8(a + 1) << 8); }
static uint32_t m32(uint32_t a) { return m16(a) | (uint32_t)m16(a + 2) << 16; }
static void w8(uint32_t a, uint8_t v) { uint8_t *p = platform_mem(a); if (p) *p = v; }
static void w16(uint32_t a, uint16_t v) { w8(a, (uint8_t)v); w8(a + 1, (uint8_t)(v >> 8)); }
static void w32(uint32_t a, uint32_t v) { w16(a, (uint16_t)v); w16(a + 2, (uint16_t)(v >> 16)); }

/* SNDSharedWork: +0 finishCommandTag, +4 playerStatus, +8 channelStatus (16 Bit),
 * +0x20 je Spieler 0x24 Bytes (16 lokale Variablen s16, Tick-Zähler u32), +0x260 globale Variablen */
static uint32_t shared;
#define SW_PLAYER(p) (shared + 0x20u + (uint32_t)(p) * 0x24u)
#define SW_GLOBAL (shared + 0x260u)

/* ---------------------------------------------------------------- Zeit */

#define CYCLES_PER_FRAME 560190u          /* 33,513982 MHz / 59,8261 Hz */
#define SND_FRAME_CYCLES (64u * 2728u)     /* Sequencer-Takt des Treibers, ~5,21 ms */
#define OS_TICK_CYCLES 64u                 /* OS_SetPeriodicAlarm-Ticks */
#define MIX_RATE 32728u
static uint64_t now_cycles, next_snd_frame = SND_FRAME_CYCLES;

/* ---------------------------------------------------------------- Dezibel (0,1 dB) */

#define DB_MIN (-723)
static int db_of(int x) {   /* Lautstärke 0..127 -> 0,1 dB (quadratisch wie das SDK) */
    if (x <= 0) return DB_MIN;
    if (x >= 127) return 0;
    int d = (int)lround(400.0 * log10(x / 127.0));
    /* BISR 0.2.7: a volume of 1 is quiet but not silent (-72.2 dB, as in the independent
     * SSEQPlayer/FeOS Sound System driver); only 0 mutes. */
    return d <= DB_MIN ? DB_MIN + 1 : d;
}
/* BISR 0.2.7: the DS channel has a 7-bit volume (n/128) and a divider (1, 2, 4 or 16); the
 * driver picks the largest divider whose 7-bit volume still fits. Reproducing those steps
 * changes the level by at most ~0.12 dB above -24 dB, but makes very quiet notes as coarse
 * as on the hardware (one step = up to ~6 dB near -72 dB). Derived from the formula, not a
 * copied table; checked offline against the independent SSEQPlayer table (719 of 724
 * entries equal, the rest one step apart). */
static double gain_of_db(int db) {
    if (db <= DB_MIN) return 0.0;
    double g = pow(10.0, db / 200.0);
    static const int divs[] = { 16, 4, 2, 1 };
    for (int i = 0; i < 4; i++) {
        long v = lround(128.0 * g * divs[i]);
        if (v <= 127 || divs[i] == 1) return (double)(v > 127 ? 127 : v) / 128.0 / divs[i];
    }
    return g;
}

/* ---------------------------------------------------------------- Kanäle */

enum { ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE };
typedef struct {
    int active, format, loop;       /* format: 0 PCM8, 1 PCM16, 2 IMA-ADPCM, 3 PSG/Rauschen */
    uint32_t data, loop_start, length;   /* Bytes */
    uint32_t period;                /* Takte (16,76 MHz) pro Sample */
    int volume, shift, pan;         /* direkte Kanäle (Befehle 14-16) */
    double gain_l, gain_r;          /* Mischgewichte */
    uint64_t pos;                   /* Position in Samples, 32.32 */
    uint64_t step;                  /* pro Ausgabe-Sample (aus period, siehe set_period) */
    const uint8_t *host;            /* Daten im PC-Speicher (Hauptspeicher ist zusammenhängend) */
    uint32_t total_s, loop_s;       /* Länge / Schleifenstart in Samples */
    int adpcm_sample, adpcm_index, adpcm_loop_sample, adpcm_loop_index;
    int adpcm_prev;                 /* BISR: sample before adpcm_sample (interpolation) */
    int looped;                     /* BISR: has wrapped to the loop start at least once */
    int adpcm_end_sample;           /* BISR: last ADPCM sample before the latest wrap */
    uint32_t adpcm_at;
    int duty;                       /* PSG: 0-7, Rauschen: -1 */
    uint16_t lfsr;
    /* Sequencer-Note (owner >= 0) */
    int owner, track, key, velocity, prio, length_ticks, base_key, inst_pan;
    uint32_t base_period;
    int env, env_phase, attack, decay_rate, sustain_db, release_rate;
    /* BISR: LFO und Sweep je Note */
    uint16_t lfo_counter;
    int lfo_delay_left;
    int sweep_pitch, sweep_len, sweep_cnt;   /* 1/64 Halbton; Treiber-Takte, bzw. Ticks (sweep_manual) */
    int sweep_manual;               /* BISR 0.2.6: portamento time 0: counted per sequence tick */
    int detached;                   /* BISR 0.2.7: track freed; keep the values below */
    int last_db, last_pan;          /* BISR 0.2.7: track-derived volume and pan (for detached notes) */
    int params_set;                 /* BISR 0.2.7: chan_params has run at least once */
} Chan;
static Chan ch[16];
static uint16_t locked;
/* BISR 0.2.6: master volume (SND command 23, NNS_SndSetMasterVolume; 0..127). The game calls
 * it in overlays 081, 101 and 131 (microphone scenes). 127 = full, as before 0.2.6. */
static int master_volume = 127;


static void set_period(Chan *c, uint32_t period) {
    if (period == c->period && c->step) return;
    c->period = period;
    c->step = period ? ((uint64_t)16756991u << 32) / ((uint64_t)period * MIX_RATE) : 0;
}
/* Datenzeiger und Längen in Samples nach dem Einrichten eines Kanals */
/* BISR 0.2.7: how many of `want` bytes from `addr` lie contiguously in host memory. The
 * mixer reads samples through one host pointer; main RAM is a 4 MiB array reached through a
 * mirror mask, so a sample near its end with a too-large length (or one in another memory
 * area) would be read past the end of the array. Found by test_sound_fuzz. */
static uint32_t host_span(uint32_t addr, const uint8_t *host, uint32_t want) {
    if (!host || !want) return 0;
    if (addr + (want - 1) >= addr && platform_mem(addr + (want - 1)) == host + (want - 1)) return want;
    uint32_t lo = 1, hi = want - 1;   /* byte 0 is valid; find the last contiguous one */
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo + 1) / 2;
        if (addr + (mid - 1) >= addr && platform_mem(addr + (mid - 1)) == host + (mid - 1)) lo = mid; else hi = mid - 1;
    }
    return lo;
}

static void chan_prepare(Chan *c) {
    c->host = c->data ? platform_mem(c->data) : NULL;
    uint32_t total = c->loop_start + c->length;
    if (total < c->loop_start) total = 0xffffffffu;           /* BISR 0.2.7: no wrap-around */
    total = host_span(c->data, c->host, total);                /* BISR 0.2.7 */
    if (c->loop_start > total) c->loop_start = total;
    if (c->format == 2) {
        c->total_s = total > 4 ? (total - 4) * 2 : 0;
        c->loop_s = c->loop_start > 4 ? (c->loop_start - 4) * 2 : 0;
    } else {
        uint32_t per = c->format == 0 ? 1 : 2;
        c->total_s = total / per; c->loop_s = c->loop_start / per;
    }
}            /* LOCK_CHANNEL: vom Sequencer nicht benutzen */

/* ---------------------------------------------------------------- Alarme */

typedef struct { int set, running; uint32_t tick, period; uint8_t id; uint64_t next; } Alarm;
static Alarm alarm_[8];

/* ---------------------------------------------------------------- Sequencer */

#define PLAYERS 16
#define TRACKS 32
typedef struct {
    int used, ended, note_wait, tie, mute, cmp, depth;
    uint32_t base, pc, stack[3];
    uint8_t loops[3];
    int32_t wait;
    int player;
    int8_t transpose, bend, ext_pan;
    uint8_t volume, volume2, pan, prio, bend_range;
    int16_t ext_volume, ext_pitch;
    int attack, decay, sustain, release;   /* 255 = vom Instrument */
    uint16_t program, chmask;
    int tie_chan;
    /* BISR: Modulation (LFO), Portamento, Sweep */
    uint8_t mod_depth, mod_speed, mod_type, mod_range;
    int mod_delay;
    int porta, porta_key, porta_time;
    int16_t sweep_pitch;
} Track;
typedef struct {
    int active, prepared, paused;
    uint32_t seq_base, bank;
    int track[16];
    uint16_t tempo, tempo_ratio, tempo_counter, allow;
    uint8_t prio, volume;
    int16_t ext_fader;
    uint32_t ticks;
} Player;
static Player pl[PLAYERS];
static Track tr[TRACKS];
static uint32_t rand_state = 0x12345678u;

static uint16_t snd_rand(void) { rand_state = rand_state * 1664525u + 1013904223u; return (uint16_t)(rand_state >> 16); }

static int16_t get_var(int p, int v) {
    if (!shared || v < 0 || v >= 32) return 0;
    return (int16_t)(v < 16 ? m16(SW_PLAYER(p) + (uint32_t)v * 2) : m16(SW_GLOBAL + (uint32_t)(v - 16) * 2));
}
static void set_var(int p, int v, int16_t x) {
    if (!shared || v < 0 || v >= 32) return;
    if (v < 16) w16(SW_PLAYER(p) + (uint32_t)v * 2, (uint16_t)x); else w16(SW_GLOBAL + (uint32_t)(v - 16) * 2, (uint16_t)x);
}

/* ---------------------------------------------------------------- Hüllkurve (SDK-Tabellen) */

static int attack_rate(int a) {
    static const uint8_t tab[19] = { 0, 1, 5, 14, 26, 38, 51, 63, 73, 84, 92, 100, 109, 116, 123, 127, 132, 137, 143 };
    if (a < 0) a = 0;
    if (a > 127) a = 127;
    return a < 109 ? 255 - a : tab[127 - a];
}
static int fall_rate(int x) {   /* Decay/Release */
    if (x == 127) return 0xffff;
    if (x == 126) return 0x3c00;
    if (x < 50) return x * 2 + 1;
    return 0x1e00 / (126 - x);
}
#define ENV_MIN (-92544)   /* -723 dB*128 */

/* ---------------------------------------------------------------- Bank (SBNK) / Wellen (SWAR) */

typedef struct { int type; uint16_t wave, arc; uint8_t key, a, d, s, r, pan; } Inst;

/* Instrument zu Programm und Taste. 0 = keins */
static int bank_inst(uint32_t bank, int prg, int key, Inst *in) {
    if (!bank) return 0;
    uint32_t n = m32(bank + 0x38);
    if ((uint32_t)prg >= n) return 0;
    uint32_t rec = m32(bank + 0x3c + (uint32_t)prg * 4);
    int type = rec & 0xff;
    uint32_t off = bank + (rec >> 8);
    if (type == 16) {   /* Drum-Set: min, max, je Taste 12 Bytes */
        int lo = m8(off), hi = m8(off + 1);
        if (key < lo || key > hi) return 0;
        off += 2 + (uint32_t)(key - lo) * 12;
        type = m8(off); off += 2;
    } else if (type == 17) {   /* Key-Split: 8 Grenzen, dann Einträge */
        int i = 0;
        while (i < 8 && m8(off + (uint32_t)i) && key > m8(off + (uint32_t)i)) i++;
        if (i >= 8) return 0;
        off += 8 + (uint32_t)i * 12;
        type = m8(off); off += 2;
    }
    if (type < 1 || type > 4) return 0;
    in->type = type;
    in->wave = m16(off); in->arc = m16(off + 2);
    in->key = m8(off + 4); in->a = m8(off + 5); in->d = m8(off + 6); in->s = m8(off + 7); in->r = m8(off + 8); in->pan = m8(off + 9);
    return 1;
}

/* Welle (SWAV-Kopf + Daten) aus dem SWAR der Bank. 0 = nicht geladen */
static uint32_t bank_wave(uint32_t bank, const Inst *in) {
    if (in->type == 4) return 0;   /* direktes PCM (Adresse): hier nicht unterstützt */
    if (in->arc >= 4) return 0;
    uint32_t arc = m32(bank + 0x18 + (uint32_t)in->arc * 8);   /* SNDWaveArcLink.waveArc */
    if (!arc) return 0;
    if (in->wave >= m32(arc + 0x38)) return 0;
    uint32_t off = m32(arc + 0x3c + (uint32_t)in->wave * 4);
    return off ? arc + off : 0;
}

/* ---------------------------------------------------------------- Kanalvergabe */

static int chan_free_for(int type, int prio, uint16_t allowed) {
    static const int pcm_order[16] = { 4, 5, 6, 7, 2, 0, 3, 1, 8, 9, 10, 11, 14, 12, 15, 13 };
    int best = -1, best_score = 1 << 30;
    for (int k = 0; k < 16; k++) {
        int i = type == 2 ? 8 + k : type == 3 ? 14 + k : pcm_order[k];
        if (type == 2 && i > 13) break;
        if (type == 3 && i > 15) break;
        if (!(allowed >> i & 1) || (locked >> i & 1)) continue;
        Chan *c = &ch[i];
        int score;
        if (!c->active) score = -1;
        else if (c->owner < 0) continue;                      /* direkter Kanal (Stream) */
        else score = c->prio * 4 + (c->env_phase == ENV_RELEASE ? 0 : 2);
        if (score < best_score) { best_score = score; best = i; }
    }
    if (best >= 0 && ch[best].active && ch[best].prio > prio && ch[best].env_phase != ENV_RELEASE) return -1;
    return best;
}

/* BISR: pitch sweep / portamento of a new or tied note. The note starts sweep_pitch (1/64
 * semitone) away from its key and glides to it linearly.
 * BISR 0.2.6, checked against an independent reimplementation of the DS sequence player
 * (SSEQPlayer by Naram Qashat, after fincs' FeOS Sound System; BSD licensed, read for its
 * behaviour, no code copied):
 *  - nothing glides unless the track's portamento flag is on (0xCE, also set by 0xC9 and 0xE3);
 *  - the start offset is the sweep pitch (0xE3) plus (previous key - new key) * 64;
 *  - portamento time 0: the glide lasts the note's length and advances once per sequence
 *    tick; otherwise it lasts time*time*|offset|/2048 driver frames;
 *  - the previous key is updated after every note, with or without portamento. */
static void note_sweep_start(Track *t, Chan *c, int key, int len) {
    int sweep = t->sweep_pitch;
    if (t->porta) sweep += (t->porta_key - key) * 64;
    t->porta_key = key;
    c->sweep_pitch = sweep;
    c->sweep_cnt = 0;
    c->sweep_manual = 0;
    c->sweep_len = 0;
    if (!t->porta || sweep == 0) return;
    if (t->porta_time) {
        int a = sweep < 0 ? -sweep : sweep;
        c->sweep_len = (int)(((int64_t)t->porta_time * t->porta_time * a) >> 11);
    } else {
        c->sweep_len = len > 0 ? len : 0;   /* endless or tied note: no glide */
        c->sweep_manual = 1;
    }
}

/* BISR: sine of the LFO counter's top 7 bits (one period = 128 steps), -127..127 */
static int lfo_sine(int idx) {
    static int8_t tab[128];
    static int ready;
    if (!ready) {
        for (int i = 0; i < 128; i++) tab[i] = (int8_t)lround(127.0 * sin(6.283185307179586 * i / 128.0));
        ready = 1;
    }
    return tab[idx & 127];
}

/* BISR: current LFO value scaled for its target; advances the LFO by one driver frame.
 * Units: pitch 1/64 semitone, volume 0.1 dB, pan 1/127. depth 127 at range 1 is about
 * +-1 semitone, +-5.9 dB or +-63 pan steps. */
static int lfo_step(Chan *c, const Track *t) {
    if (t->mod_depth == 0) return 0;
    if (c->lfo_delay_left > 0) { c->lfo_delay_left--; return 0; }
    int64_t x = (int64_t)lfo_sine(c->lfo_counter >> 8) * t->mod_depth * t->mod_range;
    c->lfo_counter = (uint16_t)((c->lfo_counter + ((uint32_t)t->mod_speed << 6)) & 0x7fff);
    switch (t->mod_type) {
    case 1: return (int)((x * 60) >> 14);   /* volume */
    case 2: return (int)((x * 64) >> 14);   /* pan (BISR 0.2.6: same scale as pitch, was 64x too small) */
    default: return (int)((x * 64) >> 14);  /* pitch */
    }
}

static void note_on(Track *t, int key, int vel, int len) {
    Player *P = &pl[t->player];
    Inst in;
    if (!bank_inst(P->bank, t->program, key, &in)) return;
    int prio = P->prio + t->prio; if (prio > 255) prio = 255;
    int i = chan_free_for(in.type, prio, (uint16_t)(P->allow & t->chmask));
    if (i < 0) return;
    /* BISR 0.2.7: check the wave before taking the channel (an unusable wave used to stop the
     * note that held the channel); SWAV formats are 0-2 (PCM8, PCM16, ADPCM) */
    uint32_t w = in.type == 1 ? bank_wave(P->bank, &in) : 0;
    if (in.type == 1 && (!w || m8(w) > 2)) return;
    Chan *c = &ch[i];
    memset(c, 0, sizeof *c);
    if (in.type == 1) {
        c->format = m8(w); c->loop = m8(w + 1) ? 1 : 2;
        c->base_period = m16(w + 4);
        c->data = w + 12;
        c->loop_start = (uint32_t)m16(w + 6) * 4;
        c->length = m32(w + 8) * 4;
        if (c->format == 2) {
            uint32_t h = m32(c->data);
            c->adpcm_sample = (int16_t)h; c->adpcm_index = (h >> 16) & 0x7f; if (c->adpcm_index > 88) c->adpcm_index = 88;
        }
    } else {
        c->format = 3; c->duty = in.type == 2 ? in.wave & 7 : -1;
        c->base_period = 8006; c->lfsr = 0x7fff;
    }
    c->active = 1; c->owner = t->player; c->track = (int)(t - tr);
    c->key = key; c->velocity = vel; c->prio = prio; c->length_ticks = len;
    c->base_key = in.key; c->inst_pan = in.pan;
    c->attack = attack_rate(t->attack != 255 ? t->attack : in.a);
    c->decay_rate = fall_rate(t->decay != 255 ? t->decay : in.d);
    c->sustain_db = db_of(t->sustain != 255 ? t->sustain : in.s) * 128;
    c->release_rate = fall_rate(t->release != 255 ? t->release : in.r);
    c->env = ENV_MIN; c->env_phase = ENV_ATTACK;
    chan_prepare(c);
    note_sweep_start(t, c, key, len);
    c->lfo_counter = 0;
    c->lfo_delay_left = t->mod_delay;
    set_period(c, c->base_period);
    if (t->tie) t->tie_chan = i;
}

static void chan_params(Chan *c, int lfo, int sweep);   /* BISR 0.2.7 */
static void release_track_notes(int track, int hard) {
    for (int i = 0; i < 16; i++) if (ch[i].active && ch[i].owner >= 0 && !ch[i].detached && ch[i].track == track) {
        if (hard) ch[i].active = 0; else ch[i].env_phase = ENV_RELEASE;
    }
}
/* BISR 0.2.7: a track is freed (sequence ended or stopped). Its notes keep fading out with
 * the volume, pan and pitch they had, and no longer follow the track slot, which a new
 * sequence may take over at once (as SSEQPlayer does: released channels lose their track). */
static void free_track(int track) {
    release_track_notes(track, 0);
    for (int i = 0; i < 16; i++) {
        Chan *c = &ch[i];
        if (!c->active || c->owner < 0 || c->detached || c->track != track) continue;
        if (!c->params_set) chan_params(c, 0, c->sweep_len > 0 ? c->sweep_pitch : 0);   /* not yet updated */
        c->detached = 1;
    }
    tr[track].used = 0;
}

/* Lautstärke, Pan, Tonhöhe und Hüllkurve eines Sequencer-Kanals (einmal pro Treiber-Takt) */
static void chan_update(Chan *c) {
    Track *t = &tr[c->track];
    if (c->detached) {   /* BISR 0.2.7: only the envelope continues */
        if (c->env_phase == ENV_RELEASE) { c->env -= c->release_rate; if (c->env <= ENV_MIN) { c->active = 0; return; } }
        int db = c->last_db + (c->env >> 7);
        if (db > 0) db = 0;
        double g = gain_of_db(db < DB_MIN ? DB_MIN : db);
        c->gain_l = g * (128 - c->last_pan) / 128.0;   /* BISR 0.2.9: see chan_params */
        c->gain_r = g * c->last_pan / 128.0;
        return;
    }
    switch (c->env_phase) {
    case ENV_ATTACK:
        c->env = -((-c->env * c->attack) >> 8);
        if (c->env >= 0 || c->attack == 0) { c->env = 0; c->env_phase = ENV_DECAY; }
        break;
    case ENV_DECAY:
        c->env -= c->decay_rate;
        if (c->env <= c->sustain_db) { c->env = c->sustain_db; c->env_phase = ENV_SUSTAIN; }
        break;
    case ENV_SUSTAIN: break;
    case ENV_RELEASE:
        c->env -= c->release_rate;
        if (c->env <= ENV_MIN) { c->active = 0; return; }
        break;
    }
    int lfo = lfo_step(c, t);   /* BISR */
    int sweep = 0;
    if (c->sweep_len > 0 && c->sweep_cnt <= c->sweep_len) {
        sweep = (int)((int64_t)c->sweep_pitch * (c->sweep_len - c->sweep_cnt) / c->sweep_len);
        if (!c->sweep_manual) c->sweep_cnt++;   /* manual: counted in track_tick */
    }
    chan_params(c, lfo, sweep);
}

/* volume, pan and pitch of a sequencer note from its track and player (BISR 0.2.7: split out
 * of chan_update so a note can be detached from its track before its first update) */
static void chan_params(Chan *c, int lfo, int sweep) {
    Track *t = &tr[c->track];
    Player *P = &pl[c->owner];
    c->params_set = 1;
    int db = db_of(c->velocity) + db_of(t->volume) + db_of(t->volume2) + db_of(P->volume)
             + (c->env >> 7) + t->ext_volume + P->ext_fader + (t->mod_type == 1 ? lfo : 0);
    if (t->mute) db = DB_MIN;
    c->last_db = db - (c->env >> 7);   /* BISR 0.2.7 */
    if (db > 0) db = 0;   /* BISR 0.2.6: the driver clamps the total to full volume (tremolo cannot boost) */
    double g = gain_of_db(db < DB_MIN ? DB_MIN : db);
    int pan = (int)t->pan + t->ext_pan + c->inst_pan - 64 + (t->mod_type == 2 ? lfo : 0);
    if (pan < 0) pan = 0;
    if (pan > 127) pan = 127;
    c->last_pan = pan;   /* BISR 0.2.7 */
    /* BISR 0.2.9: the hardware pans (128-p)/128 left, p/128 right: 64 is exactly half on
     * both sides (GBATEK). Was /127, which put the centre 0.07 dB to the right. */
    c->gain_l = g * (128 - pan) / 128.0;
    c->gain_r = g * pan / 128.0;
    /* BISR 0.2.7: pitch bend rounds down like the driver's arithmetic shift (bend*range >> 1),
     * so a negative bend with an odd product is half a step lower than C's truncation gave */
    int bend_prod = t->bend * t->bend_range;
    int bend = bend_prod >= 0 ? bend_prod / 2 : -((-bend_prod + 1) / 2);
    int pitch = (c->key - c->base_key) * 64 + bend + t->ext_pitch
                + sweep + (t->mod_type == 0 ? lfo : 0);
    double per = c->base_period * pow(2.0, -pitch / 768.0);
    set_period(c, per < 16 ? 16 : per > 65535 ? 65535 : (uint32_t)per);
}

/* ---------------------------------------------------------------- Spuren */

static uint32_t rd_var_len(Track *t) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) { uint8_t b = m8(t->pc++); v = v << 7 | (b & 0x7f); if (!(b & 0x80)) break; }
    return v;
}
enum { ARG_U8, ARG_S16, ARG_VLV };
static int32_t rd_arg(Track *t, int type, int prefix) {
    if (prefix == 0xa0) {
        int16_t lo = (int16_t)m16(t->pc), hi = (int16_t)m16(t->pc + 2);
        t->pc += 4;
        return lo + (int32_t)((snd_rand() * (uint32_t)(hi - lo + 1)) >> 16);
    }
    if (prefix == 0xa1) return get_var(t->player, m8(t->pc++));
    if (type == ARG_U8) return m8(t->pc++);
    if (type == ARG_S16) { int16_t v = (int16_t)m16(t->pc); t->pc += 2; return v; }
    return (int32_t)rd_var_len(t);
}

static int alloc_track(void) {
    for (int i = 0; i < TRACKS; i++) if (!tr[i].used) { memset(&tr[i], 0, sizeof tr[i]); tr[i].used = 1; return i; }
    return -1;
}
static void track_init(Track *t, int p, uint32_t base, uint32_t pc) {
    t->player = p; t->base = base; t->pc = pc; t->note_wait = 1; t->volume = 127; t->volume2 = 127;
    t->pan = 64; t->prio = 64; t->bend_range = 2; t->chmask = 0xffff; t->tie_chan = -1;
    t->attack = t->decay = t->sustain = t->release = 255;
    t->mod_speed = 16; t->mod_range = 1;   /* BISR: LFO defaults (depth 0 = off) */
    t->porta_key = 60;
}

static void player_stop(int p) {
    Player *P = &pl[p];
    for (int i = 0; i < 16; i++) if (P->track[i] >= 0) { free_track(P->track[i]); P->track[i] = -1; }
    P->active = P->prepared = P->paused = 0;
}

static void player_prepare(int p, uint32_t seq_base, uint32_t offset, uint32_t bank) {
    if (p < 0 || p >= PLAYERS) return;
    player_stop(p);
    Player *P = &pl[p];
    for (int i = 0; i < 16; i++) P->track[i] = -1;
    P->seq_base = seq_base; P->bank = bank;
    P->tempo = 120; P->tempo_ratio = 256; P->tempo_counter = 240;
    P->volume = 127; P->prio = 64; P->ticks = 0; P->ext_fader = 0;
    if (!P->allow) P->allow = 0xffff;
    uint32_t pc = seq_base + offset;
    if (m8(pc) == 0xfe) pc += 3;   /* Spuren reservieren */
    int t = alloc_track();
    if (t < 0) return;
    track_init(&tr[t], p, seq_base, pc);
    P->track[0] = t;
    P->active = 1; P->prepared = 1;
    if (shared) w32(SW_PLAYER(p) + 0x20, 0);
}

/* Eine Spur um einen Tick weiter; 1 = Spur zu Ende */
static int track_tick(Track *t) {
    Player *P = &pl[t->player];
    int ti = (int)(t - tr);
    for (int i = 0; i < 16; i++) {   /* Notenlängen */
        Chan *c = &ch[i];
        if (!c->active || c->owner < 0 || c->detached || c->track != ti) continue;
        if (c->env_phase != ENV_RELEASE && c->length_ticks > 0 && --c->length_ticks == 0) c->env_phase = ENV_RELEASE;
        if (c->sweep_manual && c->sweep_cnt < c->sweep_len) c->sweep_cnt++;   /* BISR 0.2.6 */
    }
    if (t->ended) return 1;
    if (t->wait > 0 && --t->wait > 0) return 0;
    int guard = 0;
    while (t->wait == 0 && !t->ended) {
        if (++guard > 10000) { t->ended = 1; break; }
        int cond = 1, prefix = 0;
        uint8_t cmd = m8(t->pc++);
        if (cmd == 0xa2) { cond = t->cmp; cmd = m8(t->pc++); }
        if (cmd == 0xa0 || cmd == 0xa1) { prefix = cmd; cmd = m8(t->pc++); }
        if (cmd < 0x80) {                              /* Note */
            int vel = m8(t->pc++);
            int32_t len = rd_arg(t, ARG_VLV, prefix);
            if (!cond) continue;
            int key = cmd + t->transpose;
            if (key < 0) key = 0;
            if (key > 127) key = 127;
            if (t->tie && t->tie_chan >= 0 && ch[t->tie_chan].active && ch[t->tie_chan].owner >= 0 && !ch[t->tie_chan].detached && ch[t->tie_chan].track == ti) {   /* BISR 0.2.7: owner: not a stream channel */
                Chan *c = &ch[t->tie_chan];
                c->key = key; c->velocity = vel;   /* gebundene Note: nur umstimmen */
                note_sweep_start(t, c, key, 0);    /* BISR 0.2.6: glide (if on) and restart the LFO */
                c->lfo_counter = 0; c->lfo_delay_left = t->mod_delay;
            } else if (!t->mute) note_on(t, key, vel, t->tie ? 0 : len);
            if (t->note_wait) t->wait = len;
            continue;
        }
        switch (cmd & 0xf0) {
        case 0x80: {
            int32_t v = rd_arg(t, ARG_VLV, prefix);
            if (!cond) break;
            if (cmd == 0x80) t->wait = v;
            else if (cmd == 0x81) t->program = (uint16_t)v;
            break; }
        case 0x90: {
            if (cmd == 0x93) {
                uint8_t no = m8(t->pc); uint32_t off = m16(t->pc + 1) | (uint32_t)m8(t->pc + 3) << 16;
                t->pc += 4;
                if (!cond || no >= 16 || P->track[no] >= 0) break;
                int n = alloc_track();
                if (n < 0) break;
                track_init(&tr[n], t->player, t->base, t->base + off);
                P->track[no] = n;
            } else if (cmd == 0x94 || cmd == 0x95) {
                uint32_t off = m16(t->pc) | (uint32_t)m8(t->pc + 2) << 16;
                t->pc += 3;
                if (!cond) break;
                if (cmd == 0x95) { if (t->depth >= 3) break; t->stack[t->depth++] = t->pc; }
                t->pc = t->base + off;
            }
            break; }
        case 0xb0: {
            int v = m8(t->pc++);
            int32_t x = rd_arg(t, ARG_S16, prefix);
            if (!cond) break;
            int16_t cur = get_var(t->player, v);
            switch (cmd) {
            case 0xb0: set_var(t->player, v, (int16_t)x); break;
            case 0xb1: set_var(t->player, v, (int16_t)(cur + x)); break;
            case 0xb2: set_var(t->player, v, (int16_t)(cur - x)); break;
            case 0xb3: set_var(t->player, v, (int16_t)(cur * x)); break;
            case 0xb4: if (x) set_var(t->player, v, (int16_t)(cur / x)); break;
            case 0xb5: {   /* BISR 0.2.7: shifts of 16+ bits were undefined behaviour in C */
                int32_t r = x >= 0 ? (x >= 16 ? 0 : (int32_t)((uint32_t)(uint16_t)cur << x))
                                   : (x <= -15 ? (cur < 0 ? -1 : 0) : cur >> -x);
                set_var(t->player, v, (int16_t)r); break; }
            case 0xb6: {
                int neg = x < 0; if (neg) x = -x;
                int32_t r = (int32_t)((snd_rand() * (uint32_t)(x + 1)) >> 16);
                set_var(t->player, v, (int16_t)(neg ? -r : r)); break; }
            case 0xb8: t->cmp = cur == x; break;
            case 0xb9: t->cmp = cur >= x; break;
            case 0xba: t->cmp = cur > x; break;
            case 0xbb: t->cmp = cur <= x; break;
            case 0xbc: t->cmp = cur < x; break;
            case 0xbd: t->cmp = cur != x; break;
            default: break;
            }
            break; }
        case 0xc0: case 0xd0: {
            int32_t x = rd_arg(t, ARG_U8, prefix);
            if (!cond) break;
            switch (cmd) {
            case 0xc0: t->pan = (uint8_t)x; break;
            case 0xc1: t->volume = (uint8_t)x; break;
            case 0xc2: P->volume = (uint8_t)x; break;
            case 0xc3: t->transpose = (int8_t)x; break;
            case 0xc4: t->bend = (int8_t)x; break;
            case 0xc5: t->bend_range = (uint8_t)x; break;
            case 0xc6: t->prio = (uint8_t)x; break;
            case 0xc7: t->note_wait = x != 0; break;
            case 0xc8: t->tie = x != 0; if (!t->tie) { release_track_notes(ti, 0); t->tie_chan = -1; } break;
            case 0xd0: t->attack = x; break;
            case 0xd1: t->decay = x; break;
            case 0xd2: t->sustain = x; break;
            case 0xd3: t->release = x; break;
            case 0xd4: if (t->depth < 3) { t->stack[t->depth] = t->pc; t->loops[t->depth] = (uint8_t)x; t->depth++; } break;
            case 0xd5: t->volume2 = (uint8_t)x; break;
            /* BISR: Portamento und Modulation */
            case 0xc9: t->porta_key = (int)(uint8_t)x + t->transpose; t->porta = 1; break;
            case 0xca: t->mod_depth = (uint8_t)x; break;
            case 0xcb: t->mod_speed = (uint8_t)x; break;
            case 0xcc: t->mod_type = (uint8_t)x <= 2 ? (uint8_t)x : 0; break;
            case 0xcd: t->mod_range = (uint8_t)x; break;
            case 0xce: t->porta = x != 0; break;
            case 0xcf: t->porta_time = (uint8_t)x; break;
            default: break;
            }
            break; }
        case 0xe0: {
            int32_t x = rd_arg(t, ARG_S16, prefix);
            if (!cond) break;
            if (cmd == 0xe1) P->tempo = (uint16_t)x;
            else if (cmd == 0xe0) t->mod_delay = x;          /* BISR: Modulation delay */
            else if (cmd == 0xe3) { t->sweep_pitch = (int16_t)x; t->porta = 1; }   /* BISR: pitch sweep (turns portamento on) */
            break; }
        case 0xf0:
            if (!cond) { if (cmd == 0xfe) t->pc += 2; break; }
            switch (cmd) {
            case 0xfc:
                if (t->depth == 0) break;
                if (t->loops[t->depth - 1] == 0) { t->pc = t->stack[t->depth - 1]; break; }
                if (--t->loops[t->depth - 1] == 0) { t->depth--; break; }
                t->pc = t->stack[t->depth - 1];
                break;
            case 0xfd: if (t->depth > 0) t->pc = t->stack[--t->depth]; break;
            case 0xfe: t->pc += 2; break;
            case 0xff: t->ended = 1; return 1;
            default: break;
            }
            break;
        default: break;
        }
    }
    return t->ended;
}

static void player_step(int p) {
    Player *P = &pl[p];
    int alive = 0;
    for (int i = 0; i < 16; i++) {
        int t = P->track[i];
        if (t < 0) continue;
        if (track_tick(&tr[t])) { free_track(t); P->track[i] = -1; } else alive++;
    }
    P->ticks++;
    if (!alive) player_stop(p);
}

/* Ein Treiber-Takt (~5,21 ms): Sequenzen und Hüllkurven */
static void sequencer_frame(void) {
    for (int p = 0; p < PLAYERS; p++) {
        Player *P = &pl[p];
        if (!P->active || P->prepared || P->paused) continue;
        while (P->tempo_counter >= 240 && P->active) { P->tempo_counter -= 240; player_step(p); }
        if (P->active) P->tempo_counter = (uint16_t)(P->tempo_counter + (((uint32_t)P->tempo * P->tempo_ratio) >> 8));   /* BISR 0.2.7: no int overflow */
    }
    for (int i = 0; i < 16; i++) if (ch[i].active && ch[i].owner >= 0) chan_update(&ch[i]);
}

/* ---------------------------------------------------------------- Status */

static void update_shared(void) {
    if (!shared) return;
    uint32_t ps = 0;
    for (int p = 0; p < PLAYERS; p++) {
        if (pl[p].active) ps |= 1u << p;
        w32(SW_PLAYER(p) + 0x20, pl[p].ticks);
    }
    w32(shared + 4, ps);
    uint16_t cs = 0;
    for (int i = 0; i < 16; i++) if (ch[i].active) cs |= (uint16_t)(1u << i);
    w16(shared + 8, cs);
}

/* ---------------------------------------------------------------- Befehle */

static void direct_gain(Chan *c) {
    static const int div[4] = { 1, 2, 4, 16 };
    /* BISR 0.2.9: volume n/128 and pan (128-p)/128 : p/128 as on the hardware (was /127) */
    double g = c->volume / 128.0 / div[c->shift];
    c->gain_l = g * (128 - c->pan) / 128.0;
    c->gain_r = g * c->pan / 128.0;
}

static void chan_start(int i) {
    Chan *c = &ch[i];
    if (!c->data && c->format != 3) return;
    c->active = 1; c->pos = 0; c->adpcm_at = 0; c->owner = -1;
    if (c->format == 2) {
        uint32_t h = m32(c->data);
        c->adpcm_sample = (int16_t)h; c->adpcm_index = (h >> 16) & 0x7f; if (c->adpcm_index > 88) c->adpcm_index = 88;
    }
    c->lfsr = 0x7fff;
    diag_audio.channel_starts++;
    chan_prepare(c);
    c->step = 0; set_period(c, c->period);
    direct_gain(c);
}

static void timer_cmd(int start, uint32_t chmask, uint32_t alarmmask) {
    for (int i = 0; i < 16; i++) if (chmask >> i & 1) { if (start) chan_start(i); else ch[i].active = 0; }
    for (int i = 0; i < 8; i++) if (alarmmask >> i & 1) {
        Alarm *a = &alarm_[i];
        if (start && a->set) { a->running = 1; a->next = now_cycles + (uint64_t)a->tick * OS_TICK_CYCLES; }
        else a->running = 0;
    }
}

static void track_param(uint32_t a0, uint32_t mask, uint32_t off, uint32_t val) {
    int p = a0 & 0xff;
    if (p >= PLAYERS) return;
    for (int i = 0; i < 16; i++) {
        if (!(mask >> i & 1) || pl[p].track[i] < 0) continue;
        Track *t = &tr[pl[p].track[i]];
        switch (off) {
        case 0x04: t->volume = (uint8_t)val; break;
        case 0x05: t->volume2 = (uint8_t)val; break;
        case 0x06: t->bend = (int8_t)val; break;
        case 0x07: t->bend_range = (uint8_t)val; break;
        case 0x08: t->pan = (uint8_t)val; break;
        case 0x09: t->ext_pan = (int8_t)val; break;
        case 0x0a: t->ext_volume = (int16_t)val; break;
        case 0x0c: t->ext_pitch = (int16_t)val; break;
        case 0x13: t->transpose = (int8_t)val; break;
        default: break;
        }
    }
}

/* BISR 0.3.2: audio diagnostics. DETAILED: sequence start/stop, alarms, channel locks; TRACE:
 * every command except the per-frame volume/pan/driver-info ones (BIS_LOG_AUDIO_ALL=1: those too). */
static void diag_command(uint32_t id, const uint32_t *a) {
    static int all = -1;
    diag_audio.commands++;
    if (id > 33) {
        diag_audio.invalid_commands++;
        DIAG_LIMITED(20, DIAG_NORMAL, DIAG_CPU_ARM7, DIAG_SUB_AUDIO, DIAG_SEV_WARN, "AUDIO_COMMAND_INVALID",
                     "id=%u args=0x%08x,0x%08x,0x%08x,0x%08x action=ignored", id, a[0], a[1], a[2], a[3]);
        return;
    }
    if (id == 0 || id == 3) {
        diag_audio.seq_starts++;
        if (DIAG_ON(DIAG_DETAILED))
            diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_AUDIO, DIAG_SEV_INFO, "AUDIO_SEQ_START",
                       "player=%u command=%s seq=0x%08x bank=0x%08x arg=0x%08x player_active=%u", a[0],
                       id == 0 ? "START_SEQ" : "START_PREPARED_SEQ", a[1], a[2], a[3],
                       a[0] < PLAYERS ? (unsigned)pl[a[0]].active : 0u);
    } else if (id == 1) {
        diag_audio.seq_stops++;
        if (DIAG_ON(DIAG_DETAILED))
            diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_AUDIO, DIAG_SEV_INFO, "AUDIO_SEQ_STOP", "player=%u was_active=%u",
                       a[0], a[0] < PLAYERS ? (unsigned)pl[a[0]].active : 0u);
    } else if (id == 18) {
        diag_audio.alarms++;
        if (DIAG_ON(DIAG_DETAILED))
            diag_event(DIAG_DETAILED, DIAG_CPU_ARM7, DIAG_SUB_AUDIO, DIAG_SEV_INFO, "AUDIO_ALARM_SETUP",
                       "alarm=%u tick=%u period=%u id=%u", a[0], a[1], a[2], a[3] & 0xff);
    } else if (id == 26 || id == 28) {
        unsigned n = 0;
        for (int i = 0; i < 16; i++) if ((a[0] >> i & 1) && ch[i].active) n++;
        diag_audio.channel_stops += n;
    }
    if (!DIAG_ON(DIAG_TRACE)) return;
    if (all < 0) all = getenv("BIS_LOG_AUDIO_ALL") != NULL;
    if (!all && (id == 20 || id == 21 || id == 33 || id == 19)) return;
    diag_event(DIAG_TRACE, DIAG_CPU_ARM7, DIAG_SUB_AUDIO, DIAG_SEV_TRACE, "AUDIO_COMMAND",
               "id=%u args=0x%08x,0x%08x,0x%08x,0x%08x", id, a[0], a[1], a[2], a[3]);
}

static void run_command(uint32_t id, const uint32_t *a) {
    diag_command(id, a);
    switch (id) {
    case 0: player_prepare((int)a[0], a[1], a[2], a[3]); if (a[0] < PLAYERS) pl[a[0]].prepared = 0; break;   /* START_SEQ */
    case 1: if (a[0] < PLAYERS) player_stop((int)a[0]); break;                                             /* STOP_SEQ */
    case 2: player_prepare((int)a[0], a[1], a[2], a[3]); break;                                            /* PREPARE_SEQ */
    case 3: if (a[0] < PLAYERS) pl[a[0]].prepared = 0; break;                                              /* START_PREPARED_SEQ */
    case 4: if (a[0] < PLAYERS) pl[a[0]].paused = a[1] != 0; break;                                        /* PAUSE_SEQ */
    case 5: if (a[0] < PLAYERS) for (uint32_t k = 0; k < a[1] && k < 65536u && pl[a[0]].active; k++) player_step((int)a[0]); break;   /* SKIP_SEQ (BISR 0.2.7: bounded) */
    case 6: {                                                                                              /* PLAYER_PARAM */
        if (a[0] >= PLAYERS) break;
        Player *P = &pl[a[0]];
        if (a[1] == 4) P->prio = (uint8_t)a[2];
        else if (a[1] == 5) P->volume = (uint8_t)a[2];
        else if (a[1] == 6) P->ext_fader = (int16_t)a[2];
        else if (a[1] == 0x18) P->tempo = (uint16_t)a[2];
        else if (a[1] == 0x1a) P->tempo_ratio = (uint16_t)a[2];
        break; }
    case 7: track_param(a[0], a[1], a[2], a[3]); break;                                                    /* TRACK_PARAM */
    case 8: {                                                                                              /* MUTE_TRACK */
        if (a[0] >= PLAYERS) break;
        for (int i = 0; i < 16; i++) if ((a[1] >> i & 1) && pl[a[0]].track[i] >= 0) {
            tr[pl[a[0]].track[i]].mute = a[2] != 0;
            if (a[2]) release_track_notes(pl[a[0]].track[i], a[2] == 2);
        }
        break; }
    case 9: if (a[0] < PLAYERS) pl[a[0]].allow = (uint16_t)a[2]; break;                                   /* ALLOCATABLE_CHANNEL */
    case 10: if (a[0] < PLAYERS) set_var((int)a[0], (int)a[1], (int16_t)a[2]); break;                       /* PLAYER_LOCAL_VAR */
    case 11: set_var(0, (int)a[0] + 16, (int16_t)a[1]); break;                                             /* PLAYER_GLOBAL_VAR */
    case 12: timer_cmd(1, a[0], a[2]); break;                                                              /* START_TIMER */
    case 13: timer_cmd(0, a[0], a[2]); break;                                                              /* STOP_TIMER */
    case 14: {                                                                                             /* SETUP_CHANNEL_PCM */
        int i = a[0] & 15;
        Chan *c = &ch[i];
        memset(c, 0, sizeof *c);
        c->owner = -1;
        c->period = a[0] >> 16;
        c->data = a[1];
        c->length = (a[2] & 0x3fffff) * 4;
        c->shift = (a[2] >> 22) & 3;
        c->volume = (a[2] >> 24) & 0x7f;
        c->loop_start = (a[3] & 0xffff) * 4;
        c->pan = (a[3] >> 16) & 0x7f;
        c->format = (a[3] >> 24) & 3;
        c->loop = (a[3] >> 26) & 3;
        break; }
    case 15: case 16: {                                                                                    /* SETUP_CHANNEL_PSG / NOISE */
        int i = a[0] & 15;
        Chan *c = &ch[i];
        memset(c, 0, sizeof *c);
        c->owner = -1; c->format = 3;
        c->duty = id == 15 ? (int)(a[0] >> 8 & 7) : -1;
        c->period = a[0] >> 16;
        c->volume = a[1] & 0x7f; c->shift = (a[1] >> 8) & 3; c->pan = (a[1] >> 16) & 0x7f;
        break; }
    case 18: {                                                                                             /* SETUP_ALARM */
        if (a[0] >= 8) break;
        Alarm *al = &alarm_[a[0]];
        al->set = 1; al->running = 0; al->tick = a[1]; al->period = a[2]; al->id = (uint8_t)a[3];
        break; }
    case 19: for (int i = 0; i < 16; i++) if ((a[0] >> i & 1) && ch[i].owner < 0) set_period(&ch[i], a[1]); break;   /* CHANNEL_TIMER */
    case 20: for (int i = 0; i < 16; i++) if ((a[0] >> i & 1) && ch[i].owner < 0) { ch[i].volume = a[1] & 0x7f; ch[i].shift = (a[1] >> 8) & 3; direct_gain(&ch[i]); } break;   /* CHANNEL_VOLUME */
    case 21: for (int i = 0; i < 16; i++) if ((a[0] >> i & 1) && ch[i].owner < 0) { ch[i].pan = a[1] & 0x7f; direct_gain(&ch[i]); } break;   /* CHANNEL_PAN */
    case 26:                                                                                               /* LOCK_CHANNEL */
        locked |= (uint16_t)a[0];
        for (int i = 0; i < 16; i++) if ((a[0] >> i & 1) && ch[i].owner >= 0) ch[i].active = 0;
        break;
    case 27: locked &= (uint16_t)~a[0]; break;                                                             /* UNLOCK_CHANNEL */
    case 28: for (int i = 0; i < 16; i++) if ((a[0] >> i & 1) && !(locked >> i & 1)) ch[i].active = 0; break;   /* STOP_UNLOCKED_CHANNEL */
    case 23: master_volume = (int)(a[0] & 0x7f); break;                                                      /* MASTER_VOLUME (BISR 0.2.6) */
    case 29: shared = a[0]; break;                                                                         /* SHARED_WORK */
    default: break;   /* Master-Lautstärke, Cache-Hinweise, Treiberinfo */
    }
}

void sound_command_list(uint32_t list) {
    int n = 0;
    diag_audio.command_lists++;
    for (uint32_t c = list; c && n < 256; c = m32(c), n++) {
        uint32_t a[4] = { m32(c + 8), m32(c + 12), m32(c + 16), m32(c + 20) };
        run_command(m32(c + 4), a);
    }
    HLE(SIMULIERT, "ARM7 Sound: Befehlsliste ausgefuehrt (Sequencer, Kanaele, Alarme)");
    update_shared();
}

/* ---------------------------------------------------------------- Mixer */

static const int16_t adpcm_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767 };
static const int adpcm_idx[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static uint32_t clipped;   /* BISR: output samples that had to be clipped */
uint32_t sound_take_clip_count(void) { uint32_t n = clipped; clipped = 0; return n; }

#define RING 65536
static int16_t ring[RING * 2];
static uint32_t ring_w, ring_r;

/* BISR: BIS_AUDIO_INTERP=1 (launcher "Sound interpolation: Smooth"): linear interpolation
 * between neighbouring samples instead of holding each sample (what the DS hardware does).
 * Smooths the high-pitched aliasing of low-rate samples; changes the sound slightly, so it is
 * off by default. Implemented one sample late (between s-1 and s), which needs no look-ahead
 * into the ADPCM stream and delays the sound by ~30 us. */
static int interp_on = -1;
static double mix_level = -1;   /* BISR 0.2.9: 1.0 = DS level, 0.5 = halved (before 0.2.9) */
void sound_set_headroom(int on) { mix_level = on ? 0.5 : 1.0; }
void sound_set_interpolation(int on) { interp_on = on != 0; }

static int chan_sample_raw(Chan *c, int *alive, int *prev);

static int chan_sample(Chan *c, int *alive) {
    if (interp_on < 0) { const char *e = getenv("BIS_AUDIO_INTERP"); interp_on = e && atoi(e) != 0; }
    int prev = 0;
    int v = chan_sample_raw(c, alive, &prev);
    if (!interp_on || !*alive || c->format == 3) return v;
    int64_t frac = (int64_t)(c->pos & 0xffffffffu);
    return prev + (int)(((int64_t)(v - prev) * frac) >> 32);
}

static int chan_sample_raw(Chan *c, int *alive, int *prev) {
    uint32_t s = (uint32_t)(c->pos >> 32);
    if (c->format == 3) {
        if (c->duty >= 0) return ((s & 7) <= (uint32_t)c->duty) ? 0x7fff : -0x7fff;
        return (c->lfsr & 1) ? -0x7fff : 0x7fff;
    }
    if (s >= c->total_s) {
        if (c->loop == 1 && c->total_s > c->loop_s) {
            s = c->loop_s + (s - c->loop_s) % (c->total_s - c->loop_s);
            c->pos = (uint64_t)s << 32 | (c->pos & 0xffffffffu);
            c->looped = 1;
            if (c->format == 2) { c->adpcm_end_sample = c->adpcm_sample; c->adpcm_sample = c->adpcm_loop_sample; c->adpcm_index = c->adpcm_loop_index; c->adpcm_at = c->loop_s; }
        } else { *alive = 0; return 0; }
    }
    const uint8_t *d = c->host;
    if (!d) { *alive = 0; return 0; }
    /* BISR: the sample before s; at the loop start after a wrap that is the last sample */
    uint32_t ps = s == c->loop_s && c->looped && c->total_s ? c->total_s - 1 : s > 0 ? s - 1 : s;
    if (c->format == 0) { *prev = (int8_t)d[ps] * 256; return (int8_t)d[s] * 256; }   /* BISR 0.2.7: was << 8 on a negative value (undefined) */
    if (c->format == 1) {
        *prev = (int16_t)(d[ps * 2] | d[ps * 2 + 1] << 8);
        return (int16_t)(d[s * 2] | d[s * 2 + 1] << 8);
    }
    if (c->adpcm_at > s + 1) {   /* adpcm_at = Zahl dekodierter Samples; weiter zurück: neu dekodieren */
        c->adpcm_sample = (int16_t)(d[0] | d[1] << 8); c->adpcm_index = d[2] & 0x7f; if (c->adpcm_index > 88) c->adpcm_index = 88;
        c->adpcm_at = 0;
        c->adpcm_prev = c->adpcm_sample;
    }
    while (c->adpcm_at <= s) {
        if (c->adpcm_at == c->loop_s) { c->adpcm_loop_sample = c->adpcm_sample; c->adpcm_loop_index = c->adpcm_index; }
        uint8_t b = d[4 + c->adpcm_at / 2];
        int nib = (c->adpcm_at & 1) ? b >> 4 : b & 15;
        int step = adpcm_step[c->adpcm_index], diff = step >> 3;
        if (nib & 1) diff += step >> 2;
        if (nib & 2) diff += step >> 1;
        if (nib & 4) diff += step;
        int v = (nib & 8) ? c->adpcm_sample - diff : c->adpcm_sample + diff;
        c->adpcm_prev = c->adpcm_sample;
        c->adpcm_sample = v < -0x7fff ? -0x7fff : v > 0x7fff ? 0x7fff : v;
        c->adpcm_index += adpcm_idx[nib & 7];
        if (c->adpcm_index < 0) c->adpcm_index = 0;
        if (c->adpcm_index > 88) c->adpcm_index = 88;
        c->adpcm_at++;
    }
    *prev = s == c->loop_s && c->looped ? c->adpcm_end_sample : c->adpcm_prev;
    return c->adpcm_sample;
}

static void mix(uint32_t n) {
    for (uint32_t k = 0; k < n; k++) {
        double l = 0, r = 0;
        for (int i = 0; i < 16; i++) {
            Chan *c = &ch[i];
            if (!c->active || !c->step) continue;
            int alive = 1;
            int v = chan_sample(c, &alive);
            if (!alive) { c->active = 0; continue; }
            l += v * c->gain_l;
            r += v * c->gain_r;
            uint32_t before = (uint32_t)(c->pos >> 32);
            c->pos += c->step;
            if (c->format == 3 && c->duty < 0)
                for (uint32_t s = before; s < (uint32_t)(c->pos >> 32); s++)
                    c->lfsr = (uint16_t)((c->lfsr & 1) ? (c->lfsr >> 1) ^ 0x6000 : c->lfsr >> 1);
        }
        /* BISR 0.2.9: DS level. The hardware adds the 16 channels, applies the master volume
         * (n/128) and clips at the 16-bit range (GBATEK sound block diagram: sum / 64 into a
         * 10-bit DAC; DeSmuME's SPU agrees). Up to 0.2.8 BISR halved the sum, 6 dB quieter
         * than the DS and clipping later than it; BIS_AUDIO_HEADROOM=1 restores that. */
        if (mix_level < 0) { const char *e = getenv("BIS_AUDIO_HEADROOM"); mix_level = e && atoi(e) ? 0.5 : 1.0; }
        double mv = mix_level * master_volume / 128.0;
        l *= mv; r *= mv;
        if (l < -32768 || l > 32767 || r < -32768 || r > 32767) clipped++;   /* BISR: diagnosis */
        if (ring_w - ring_r < RING) {
            uint32_t w = ring_w++ % RING;
            ring[w * 2] = (int16_t)(l < -32768 ? -32768 : l > 32767 ? 32767 : l);
            ring[w * 2 + 1] = (int16_t)(r < -32768 ? -32768 : r > 32767 ? 32767 : r);
        }
    }
}

int sound_take_samples(int16_t *out, int max) {
    int n = 0;
    while (n < max && ring_r != ring_w) {
        uint32_t i = ring_r++ % RING;
        out[n * 2] = ring[i * 2]; out[n * 2 + 1] = ring[i * 2 + 1];
        n++;
    }
    return n;
}

/* ---------------------------------------------------------------- Takt */

static void debug_wav(void);
static void debug_stat(void);

void sound_vblank(void) {
    static uint64_t mixed;
    uint64_t end = now_cycles + CYCLES_PER_FRAME;
    for (;;) {
        uint64_t t = next_snd_frame;
        int which = -1;
        for (int i = 0; i < 8; i++) if (alarm_[i].running && alarm_[i].next < t) { t = alarm_[i].next; which = i; }
        if (t > end) break;
        uint64_t want = t * MIX_RATE / 33513982u;
        if (want > mixed) { mix((uint32_t)(want - mixed)); mixed = want; }
        now_cycles = t;
        if (which < 0) { sequencer_frame(); next_snd_frame += SND_FRAME_CYCLES; }
        else {
            Alarm *a = &alarm_[which];
            arm7_reply(TAG_SND, 0, (uint32_t)which | (uint32_t)a->id << 8);
            HLE(SIMULIERT, "ARM7 Sound: Alarm an den ARM9 (Stream nachfuellen)");
            if (a->period) a->next += (uint64_t)a->period * OS_TICK_CYCLES; else a->running = 0;
        }
    }
    now_cycles = end;
    uint64_t want = end * MIX_RATE / 33513982u;
    if (want > mixed) { mix((uint32_t)(want - mixed)); mixed = want; }
    update_shared();
    {   /* BISR 0.3.2 */
        unsigned act = 0;
        for (int i = 0; i < 16; i++) act += ch[i].active != 0;
        if (act > diag_audio.max_active_channels) diag_audio.max_active_channels = act;
    }
    debug_stat();
    debug_wav();
}

/* ---------------------------------------------------------------- Fehlersuche */

/* BIS_SNDSTAT=n: alle n Bilder aktive Spieler und Kanäle */
static void debug_stat(void) {
    static int every = -1; static unsigned fr;
    if (every < 0) every = getenv("BIS_SNDSTAT") ? atoi(getenv("BIS_SNDSTAT")) : 0;
    if (every <= 0 || ++fr % (unsigned)every) return;
    fprintf(stderr, "  [sndstat] Bild %u:", fr);
    for (int p = 0; p < PLAYERS; p++) if (pl[p].active)
        fprintf(stderr, " P%d(seq %08x tick %u%s)", p, pl[p].seq_base, pl[p].ticks, pl[p].prepared ? " vorbereitet" : "");
    for (int i = 0; i < 16; i++) if (ch[i].active) fprintf(stderr, " K%d%s", i, ch[i].owner >= 0 ? "" : "d");
    fputc('\n', stderr);
}

/* BIS_WAV=datei: ohne Fenster den Ton in eine WAV-Datei schreiben (zum Anhören) */
static void debug_wav(void) {
    static FILE *f; static int checked; static uint32_t bytes;
    if (!checked) {
        checked = 1;
        const char *path = getenv("BIS_WAV");
        if (path && (f = fopen(path, "wb"))) { uint8_t hdr[44] = { 0 }; fwrite(hdr, 1, 44, f); }
    }
    if (!f) return;
    int16_t buf[4096 * 2];
    int n;
    while ((n = sound_take_samples(buf, 4096)) > 0) { fwrite(buf, 4, (size_t)n, f); bytes += (uint32_t)n * 4; }
    /* Kopf jedes Mal aktualisieren: die Datei bleibt auch bei Abbruch abspielbar */
    long pos = ftell(f);
    uint8_t h[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 2,0,
                      0,0,0,0, 0,0,0,0, 4,0, 16,0, 'd','a','t','a', 0,0,0,0 };
    uint32_t v[3] = { bytes + 36, MIX_RATE, MIX_RATE * 4 };
    memcpy(h + 4, &v[0], 4); memcpy(h + 24, &v[1], 4); memcpy(h + 28, &v[2], 4); memcpy(h + 40, &bytes, 4);
    fseek(f, 0, SEEK_SET); fwrite(h, 1, 44, f); fseek(f, pos, SEEK_SET);
    fflush(f);
}
