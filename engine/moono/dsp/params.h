/* moono parameter table, shared by the engine, the desktop harness and the Schwung wrapper.
 *
 * Every parameter is stored as a float. Continuous ones run 0..1 (the knob's travel; the engine
 * maps them to Hz, seconds, dB). Enums store their option index, 0..nopts-1.
 *
 * X(ID, key, name, default, options)  -- options NULL for a continuous parameter, else a
 * comma-separated list of labels. */
#ifndef MOONO_PARAMS_H
#define MOONO_PARAMS_H

#include <stddef.h>

/* LFO> and MOD>'s lists (moono_dsp.c LFO_DEST_IDS / MOD_DEST_IDS, ui/pages.mjs) */
#define LFO_DEST_OPTS "PW,Volume,Osc 2 Tune,Osc 1 Lvl,Osc 2 Lvl,Sub Lvl,Noise Lvl,Res,Drive,Env Amt,Tune,Filter FM,Delay Time,Delay Fdbk,Age,Delay L:R"
#define MOD_DEST_OPTS "LFO Amt,Cutoff,Vibrato,LFO>Filt,LFO Rate,PW,Volume,Res,Drive,Env Amt,Osc 2 Tune,Noise Lvl,Filter FM"
#define MOONO_PARAMS(X) \
    /* main page */ \
    X(CUTOFF,     "cutoff",     "Cutoff",     0.805f, NULL) \
    X(EMPHASIS,   "emphasis",   "Resonance",   0.0f, NULL) \
    X(CONTOUR,    "contour",    "Env Amt",    0.0f, NULL) \
    X(DRIVE,      "drive",      "Drive",      0.0f, NULL) \
    X(GLIDE,      "glide",      "Glide",      0.00f, NULL) \
    /* oscillators */ \
    /* (2026-12-13: Shark, the Minimoog's triangle-saw, and Narrow, a fixed thin pulse, added at the \
     * end so saved sounds keep their waves) */ \
    X(OSC1_WAVE,  "osc1_wave",  "Osc1 Wave",  1.0f,  "Tri,Saw,Square,Pulse,Shark,Narrow") \
    X(OSC2_WAVE,  "osc2_wave",  "Osc2 Wave",  1.0f,  "Tri,Saw,Square,Pulse,Shark,Narrow") \
    /* Osc 2's pitch against Osc 1: 0..1 = -24..+24 semitones (0.5 = unison), cents included */ \
    X(OSC2_TUNE,  "osc2_tune",  "Osc2 Tune",  0.50f, NULL) \
    X(OSC1_LVL,   "osc1_lvl",   "Osc1 Lvl",   0.80f, NULL) \
    X(OSC2_LVL,   "osc2_lvl",   "Osc2 Lvl",   0.80f, NULL)   /* = Osc 1's: the two equal */ \
    X(SUB_LVL,    "sub_lvl",    "Sub",        0.00f, NULL) \
    /* Shift + SUB: Square is the flip-flop (a Moog's divider); Sine and Tri are rounder weight */ \
    X(SUB_WAVE,   "sub_wave",   "Sub Wave",   1.0f,  "Sq -1,Sine -1,Tri -1,Sq -2,Sine -2,Tri -2") \
    X(NOISE_LVL,  "noise_lvl",  "Noise",      0.00f, NULL) \
    /* MENU > Settings: white, or pink (-3 dB an octave, the Minimoog's other colour) */ \
    X(NOISE_PINK, "noise_pink", "Noise Color", 0.0f, "White,Pink") \
    /* Shift + 1PW: Osc 2 restarts with every cycle of Osc 1; 2TUN then sweeps its harmonics */ \
    X(OSC_SYNC,   "osc_sync",   "Osc Sync",   0.0f,  "Off,On") \
    /* Shift + 2PW: Osc 2 leaves the keyboard and the mix, and runs at 0.5..8 Hz (2TUN) sweeping
     * the filter by 2LVL: the Minimoog's third oscillator in Lo */ \
    X(OSC2_LO,    "osc2_lo",    "Osc2 Lo",    0.0f,  "Off,On") \
    X(PW,         "pw",         "PW",         0.50f, NULL)   /* Osc 1's (Osc 2's: PW2) */ \
    /* envelopes */ \
    X(F_ATTACK,   "f_attack",   "F Attack",   0.00f, NULL) \
    X(F_DECAY,    "f_decay",    "F Decay",    0.283f, NULL) \
    X(F_SUSTAIN,  "f_sustain",  "F Sustain",  0.30f, NULL) \
    X(F_RELEASE,  "f_release",  "F Release",  0.153f, NULL) \
    X(A_ATTACK,   "a_attack",   "A Attack",   0.00f, NULL) \
    X(A_DECAY,    "a_decay",    "A Decay",    0.348f, NULL) \
    X(A_SUSTAIN,  "a_sustain",  "A Sustain",  0.80f, NULL) \
    X(A_RELEASE,  "a_release",  "A Release",  0.423f, NULL) \
    /* voice */ \
    X(KEYTRACK,   "keytrack",   "Keytrack",   0.33f, NULL) \
    X(VEL_FILT,   "vel_filt",   "Vel>Filt",   0.30f, NULL) \
    X(VEL_AMP,    "vel_amp",    "Vel>Amp",    0.30f, NULL) \
    X(LEGATO,     "legato",     "Legato",     0.0f,  "Off,On") \
    X(ENV_RESET,  "env_reset",  "Amp Reset",  0.0f,  "Off,On") /* (the amp contour; was both before state 3) */ \
    X(F_RESET,    "f_reset",    "Filt Reset", 0.0f,  "Off,On") \
    X(AGE,        "age",        "Age",        0.0f, NULL) \
    X(BASS_COMP,  "bass_comp",  "Bass Comp",  1.0f, NULL)   /* 10: a Grandmother keeps its bass as RES rises (0 .. -2 dB at mid RES; ours -3, was -6.5) */ \
    X(LEVEL,      "level",      "Volume",     0.65f, NULL)   /* 6.5: headroom, so two Moonos rarely meet the limiter */ \
    /* modulation: one LFO (free-running, like a Minimoog's Osc 3 as a mod source) and pressure */ \
    X(LFO_RATE,   "lfo_rate",   "LFO Rate",   0.40909f, NULL) \
    X(LFO_WAVE,   "lfo_wave",   "LFO Wave",   0.0f,  "Tri,Saw,Square,S&H") \
    /* Time: Rate in Hz. Tempo: Rate picks a division (LFO_DIVS), locked to the beat while the
     * transport runs */ \
    X(LFO_SYNC,   "lfo_sync",   "LFO Sync",   1.0f,  "Time,Tempo") \
    /* Elektron's trigger modes: Free runs on; Trig restarts each note; Hold freezes the value at
     * each note; One and Half restart and stop after a cycle, or half of one */ \
    X(LFO_TRIG,   "lfo_trig",   "LFO Trig",   0.0f,  "Free,Trig,Hold,One,Half") \
    X(LFO_PITCH,  "lfo_pitch",  "Vibrato",    0.00f, NULL) \
    X(LFO_FILT,   "lfo_filt",   "LFO>Filt",   0.00f, NULL) \
    /* Elektron-style fade, from each trigger: below 0.5 fades in, above fades out, 0.5 = none */ \
    X(LFO_FADE,   "lfo_fade",   "LFO Fade",   0.50f, NULL) \
    /* the decays' shape (Shift + aDEC / fDEC): 0 the capacitor's own curve, 1 percussive: a fast
     * drop from the peak, then the same tail */ \
    X(A_DSHAPE,   "a_dshape",   "Amp Decay Shape",  1.0f, NULL) /* 1 natural .. 0 percussive (state 3) */ \
    X(F_DSHAPE,   "f_dshape",   "Filt Decay Shape", 1.0f, NULL) \
    /* (gone from the panel 2026-12-12: LFO> / MOD> instead; an old sound's is turned into MOD> on load) */ \
    X(MOD_CTRL,   "mod_ctrl",   "Mod Ctrl",   0.0f,  "Always,Wheel,Pressure,Off") \
    X(PRESS_FILT, "press_filt", "Press>Filt", 0.0f, NULL) \
    /* engine options (harness; not on the panel unless they earn a place) */ \
    X(FILTER,     "filter",     "Filter",     1.0f,  "Linear,Pair,Stages") \
    X(OVERSAMPLE, "oversample", "Oversample", 2.0f,  "1x,2x,4x") \
    X(PASSES,     "passes",     "Passes",     1.0f,  "One,Two") \
    /* (added 0.7: at the end, so the older ids keep their numbers) */ \
    /* Unipolar: the LFO runs 0..1, so Vibrato only bends up and LFO>Filt only opens the filter */ \
    X(LFO_POL,    "lfo_pol",    "LFO Polarity", 0.0f, "Bipolar,Unipolar") \
    /* Shift + fATK: the filter contour turned upside down: it closes the filter from Cutoff */ \
    X(F_INVERT,   "f_invert",   "Filt Env Invert", 0.0f, "Off,On") \
    /* TUNE (OSC): both oscillators' pitch, 0..1 = -24..+24 semitones (0.5 = as played); VEL> on
     * it gives velocity-to-pitch (DFAM-style) */ \
    X(PITCH,      "pitch",      "Pitch",      0.50f, NULL) \
    /* the delay (moono_delay.c), after the VCA: Mix 0 = none, so older sounds are as they were */ \
    X(DLY_TIME,   "dly_time",   "Delay Time", 0.5f, NULL) \
    X(DLY_SYNC,   "dly_sync",   "Delay Sync", 1.0f,  "Time,Tempo") \
    X(DLY_FDBK,   "dly_fdbk",   "Delay Feedback", 0.35f, NULL) \
    X(DLY_TONE,   "dly_tone",   "Delay Tone", 0.50f, NULL)   /* centred: 0.5 a light touch */ \
    X(DLY_SPACE,  "dly_space",  "L:R Ratio", 0.50f, NULL) \
    X(DLY_PING,   "dly_ping",   "Ping Pong",  0.0f,  "Off,On") \
    X(DLY_MIX,    "dly_mix",    "Delay Mix",  0.0f,  NULL) \
    X(DLY_MODE,   "dly_mode",   "Delay Mix Mode", 1.0f, "Blend,Send") \
    X(OSC_RESET,  "osc_reset",  "Osc Reset",  0.0f,  "Off,On")   /* each note: the oscillators from the same point */ \
    /* Shift + 1PW: Mono (both oscillators on the note); Duo (two notes: the lower on Osc 1 and the \
     * sub, the higher on Osc 2; one filter, one pair of envelopes); Para (as Duo, each oscillator \
     * with its own gate: a released note's oscillator fades at A Release) */ \
    X(VOICE,      "voice",      "Voice Mode", 0.0f,  "Mono,Duo,Para") \
    /* LFO> and MOD>: the LFO, and the mod wheel (or pressure), \
     * each push one control chosen from a list, by up to its whole range (amount centred: none). \
     * MOD> on LFO Amt scales the LFO itself (all the way: the wheel brings it in, Mod Ctrl's Wheel) */ \
    X(LFO_AMT,    "lfo_amt",    "LFO> Amount", 0.5f, NULL) \
    X(LFO_DEST,   "lfo_dest",   "LFO> Dest",  0.0f,  LFO_DEST_OPTS) \
    X(MOD_AMT,    "mod_amt",    "MOD> Amount", 0.5f, NULL) \
    X(MOD_DEST,   "mod_dest",   "MOD> Dest",  0.0f,  MOD_DEST_OPTS) \
    X(MOD_SRC,    "mod_src",    "MOD Source", 0.0f,  "Wheel,Pressure,Both") \
    /* (2026-12-13) filter FM: Osc 2's wave moves the cutoff at audio rate, up to +-4 octaves at full \
     * (amount squared); heard or not, as its level says. 0: none, as every older sound */ \
    X(OSC2_FFM,   "osc2_ffm",   "Osc2>Filter", 0.0f, NULL) \
    /* (2026-12-14) filter FM's source: Osc 2's wave, noise, or both; and the noise's colour \
     * (a one-pole low-pass, 20 Hz .. 20 kHz: dark a slow wobble, bright fizz) */ \
    X(FFM_SRC,    "ffm_src",    "FM Source",   0.0f, "Osc 2,Noise,Both") \
    X(FFM_NCOL,   "ffm_ncol",   "Noise Colour", 0.5f, NULL) \
    /* (2026-12-15) the FX page's: glue and a transformer's iron, after the VCA, before the delay \
     * (moono_delay.c mglue_*), each knowing the sound it's on (punch, how much low end). 0: none, \
     * as every older sound */ \
    X(COMP,       "comp",       "Comp",        0.0f, NULL) \
    X(COLR,       "colr",       "Colour",      0.0f, NULL) \
    X(PRIO,       "prio",       "Priority",    0.0f, "Last,Low,High") /* Mono: which held note sounds */ \
    X(A_LOOP,     "a_loop",     "Amp Loop",    0.0f, "Off,On")        /* while held: attack, decay to sustain, again */ \
    X(F_LOOP,     "f_loop",     "Filt Loop",   0.0f, "Off,On") \
    X(COMP_REL,   "comp_rel",   "Comp Release", 0.0f, NULL)       /* 0 AUTO, then 40 ms .. 1.2 s */ \
    X(PW2,        "pw2",        "PW 2",        0.5f, NULL)       /* Osc 2's pulse width (2026-12-18); 0.5: what it was fixed at */ \
    X(DLY_TYPE,   "dly_type",   "Delay Type",  0.0f, "Clean,Dub")   /* (2026-12-19) Clean: as it was */ \
    X(SPR_MIX,    "spr_mix",    "Spring",      0.0f, NULL)       /* (2026-12-19) how much goes into the shared spring tanks (moono_spring.h) */ \
    X(SPR_TYPE,   "spr_type",   "Spring Size", 0.0f, "BIG,SML")  /* ... and which */ \

enum {
#define X(id, key, name, def, opts) MP_##id,
    MOONO_PARAMS(X)
#undef X
    MP_COUNT
};

typedef struct {
    const char *key;
    const char *name;
    float def;
    const char *opts;   /* NULL: continuous 0..1 */
} moono_param_info_t;

static const moono_param_info_t MOONO_PARAM_INFO[MP_COUNT] = {
#define X(id, key, name, def, opts) { key, name, def, opts },
    MOONO_PARAMS(X)
#undef X
};

enum { FILTER_LINEAR, FILTER_PAIR, FILTER_STAGES };

/* The waves in the knob's order: Saw Square Pulse (Narrow) Tri Shark, each the
 * engine's index above. Sounds, presets and step values keep the engine's index, so nothing saved
 * moves; only the knob (and the CC) steps in this order. Narrow is Osc 2's only (Osc 1 has PW). */
static const int MOONO_WAVE1_ORDER[] = { 1, 2, 3, 0, 4 };
static const int MOONO_WAVE2_ORDER[] = { 1, 2, 3, 5, 0, 4 };
#define MOONO_WAVE1_N 5
#define MOONO_WAVE2_N 6
/* a wave control's order (NULL if it isn't one), its length in *n */
static inline const int *moono_wave_order(int id, int *n) {
    if (id == MP_OSC1_WAVE) { *n = MOONO_WAVE1_N; return MOONO_WAVE1_ORDER; }
    if (id == MP_OSC2_WAVE) { *n = MOONO_WAVE2_N; return MOONO_WAVE2_ORDER; }
    return NULL;
}
/* the knob's position <-> the engine's index (a wave Osc 1 doesn't offer, Narrow: shown as Pulse) */
static inline int moono_wave_to_engine(int id, int i) {
    int n = 0; const int *o = moono_wave_order(id, &n);
    if (!o) return i;
    return o[i < 0 ? 0 : i >= n ? n - 1 : i];
}
static inline int moono_wave_to_panel(int id, int e) {
    int n = 0; const int *o = moono_wave_order(id, &n);
    if (!o) return e;
    for (int i = 0; i < n; i++) if (o[i] == e) return i;
    return 2;   /* (Pulse) */
}
enum { LFO_FREE, LFO_TRIG, LFO_HOLD, LFO_ONE, LFO_HALF };

/* LFO Sync = Tempo: Rate 0..1 picks one of these, in beats per cycle (4 bars .. 1/32) */
#define LFO_NDIVS 11
static const float LFO_DIVS[LFO_NDIVS] = { 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 2.0f / 3.0f, 0.5f, 1.0f / 3.0f,
                                           0.25f, 1.0f / 6.0f, 0.125f };

#endif
