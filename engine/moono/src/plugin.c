/* moono as a Schwung sound generator (plugin API v2).
 *
 * Every entry point runs on the SPI audio callback (plugin_api_v1.h, THREADING CONTRACT): nothing
 * here allocates, locks, logs or touches a file after create_instance. create_instance allocates
 * the instance and formats the two JSON contracts once; get_param only copies them.
 *
 * The panel: continuous controls read 0-10 like a Minimoog's dials (the engine's 0..1 times 10;
 * Detune -5..+5), enums go over the wire as their index (names accepted too). QUALITY picks the
 * oversampling (Normal 2x, High 4x). CPU is a read-only readout: this instance's average share of
 * the audio block over the last second, measured around render_block. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "plugin_api_v1.h"
#include "../dsp/moono_dsp.h"
#include "../dsp/moono_cc.h"
#include "../dsp/moono_delay.h"
#include "../dsp/dfam.h"

#define MODULE_ID "moono"

static const host_api_v1_t *g_host;   /* tempo and transport, for the LFO's Sync */

/* ---- the panel ---------------------------------------------------------------------------- */

enum { K_DIAL, K_BIPOLAR, K_ENUM, K_QUALITY, K_READOUT, K_SEMIS, K_FILTER };   /* K_FILTER: Clean (Pair) / Grit (Stages) */   /* K_SEMIS: -24..+24 semitones */

typedef struct {
    const char *key;
    const char *name;        /* the held-knob header */
    const char *short_name;  /* the knob cell: ~5 characters */
    int kind;
    int id;                  /* engine parameter, or -1 */
    const char *viz;         /* the knob grid's graphic (JSON), or NULL to let the host decide */
} panel_t;

static const panel_t PANEL[] = {
    { "cutoff",    "Cutoff",       "Cutoff", K_DIAL,    MP_CUTOFF, "{\"group\":\"vcf\",\"role\":\"cutoff\"}" },
    { "emphasis",  "Resonance",    "Res",   K_DIAL,    MP_EMPHASIS, "{\"group\":\"vcf\",\"role\":\"resonance\"}" },
    { "contour",   "Filter Env Amount", "EnvAmt", K_DIAL, MP_CONTOUR, NULL },
    { "drive",     "Drive",        "Drive",  K_DIAL,    MP_DRIVE, NULL },
    { "glide",     "Glide",        "Glide",  K_DIAL,    MP_GLIDE, NULL },
    { "osc1_wave", "Osc 1 Wave",   "Wave 1", K_ENUM,    MP_OSC1_WAVE, "{\"kind\":\"waveform\"}" },
    { "osc2_wave", "Osc 2 Wave",   "Wave 2", K_ENUM,    MP_OSC2_WAVE, "{\"kind\":\"waveform\"}" },
    { "osc2_tune", "Osc 2 Tune",   "Tune 2", K_SEMIS,   MP_OSC2_TUNE, NULL },
    { "pw",        "Osc 1 Pulse Width", "PW 1", K_DIAL, MP_PW, NULL },
    { "pw2",       "Osc 2 Pulse Width", "PW 2", K_DIAL, MP_PW2, NULL },
    { "osc1_lvl",  "Osc 1 Level",  "Osc 1",  K_DIAL,    MP_OSC1_LVL, NULL },
    { "osc2_lvl",  "Osc 2 Level",  "Osc 2",  K_DIAL,    MP_OSC2_LVL, NULL },
    { "sub_lvl",   "Sub Level",    "Sub",    K_DIAL,    MP_SUB_LVL, NULL },
    { "sub_wave",  "Sub Wave",     "SubWav", K_ENUM,    MP_SUB_WAVE, "false" },
    { "noise_lvl", "Noise Level",  "Noise",  K_DIAL,    MP_NOISE_LVL, NULL },
    { "noise_pink","Noise Color",  "Color",  K_ENUM,    MP_NOISE_PINK, "false" },
    { "osc_sync",  "Osc Sync",     "Sync",   K_ENUM,    MP_OSC_SYNC, "{\"kind\":\"switch\"}" },
    { "osc2_lo",   "Osc 2 Lo",     "Lo 2",   K_ENUM,    MP_OSC2_LO, "{\"kind\":\"switch\"}" },
    { "osc2_ffm",  "Osc 2 > Filter", "2>Filt", K_DIAL,  MP_OSC2_FFM, NULL },
    { "ffm_src",   "Filter FM Source", "FMSrc", K_ENUM, MP_FFM_SRC, NULL },
    { "ffm_ncol",  "FM Noise Colour", "FMCol", K_DIAL,  MP_FFM_NCOL, NULL },
    { "bass_comp", "Bass Comp",    "BassC",  K_DIAL,    MP_BASS_COMP, NULL },
    { "level",     "Volume",       "Volume",  K_DIAL,    MP_LEVEL, "{\"kind\":\"fader\"}" },
    { "f_attack",  "Filter Attack",  "Attack",  K_DIAL, MP_F_ATTACK, "{\"group\":\"fenv\",\"role\":\"attack\"}" },
    { "f_decay",   "Filter Decay",   "F Decay", K_DIAL, MP_F_DECAY, "{\"group\":\"fenv\",\"role\":\"decay\"}" },
    { "f_sustain", "Filter Sustain", "Sustain", K_DIAL, MP_F_SUSTAIN, "{\"group\":\"fenv\",\"role\":\"sustain\"}" },
    { "f_release", "Filter Release", "Release", K_DIAL, MP_F_RELEASE, "{\"group\":\"fenv\",\"role\":\"release\"}" },
    { "a_attack",  "Amp Attack",     "Attack",  K_DIAL, MP_A_ATTACK, "{\"group\":\"aenv\",\"role\":\"attack\"}" },
    { "a_decay",   "Amp Decay",      "A Decay", K_DIAL, MP_A_DECAY, "{\"group\":\"aenv\",\"role\":\"decay\"}" },
    { "a_sustain", "Amp Sustain",    "Sustain", K_DIAL, MP_A_SUSTAIN, "{\"group\":\"aenv\",\"role\":\"sustain\"}" },
    { "a_release", "Amp Release",    "Release", K_DIAL, MP_A_RELEASE, "{\"group\":\"aenv\",\"role\":\"release\"}" },
    { "keytrack",  "Keyboard Tracking", "KeyTrk", K_DIAL, MP_KEYTRACK, NULL },
    { "vel_filt",  "Velocity > Filter", "Vel>F", K_DIAL, MP_VEL_FILT, "false" },
    { "vel_amp",   "Velocity > Amp",    "Vel>A", K_DIAL, MP_VEL_AMP, "false" },
    { "legato",    "Legato",       "Legato", K_ENUM,    MP_LEGATO, "{\"kind\":\"switch\"}" },
    { "prio",      "Note Priority","Prio",   K_ENUM,    MP_PRIO, "false" },
    { "a_loop",    "Amp Loop",     "aLoop",  K_ENUM,    MP_A_LOOP, "{\"kind\":\"switch\"}" },
    { "f_loop",    "Filt Loop",    "fLoop",  K_ENUM,    MP_F_LOOP, "{\"kind\":\"switch\"}" },
    { "env_reset", "Amp Reset",    "aReset", K_ENUM,    MP_ENV_RESET, "{\"kind\":\"switch\"}" },
    { "f_reset",   "Filt Reset",   "fReset", K_ENUM,    MP_F_RESET, "{\"kind\":\"switch\"}" },
    { "osc_reset", "Osc Reset",    "oReset", K_ENUM,    MP_OSC_RESET, "{\"kind\":\"switch\"}" },
    { "voice",     "Voice Mode",   "Voice",  K_ENUM,    MP_VOICE, NULL },
    { "age",       "Age",          "Age",    K_DIAL,    MP_AGE, NULL },
    { "quality",   "Quality",      "Qual",   K_QUALITY, MP_OVERSAMPLE, NULL },
    { "filter",    "Filter",       "Filter", K_FILTER,  MP_FILTER, NULL },
    { "lfo_rate",  "LFO Rate",     "Rate",   K_DIAL,    MP_LFO_RATE, NULL },
    { "lfo_wave",  "LFO Wave",     "Wave",   K_ENUM,    MP_LFO_WAVE, "false" },
    { "lfo_sync",  "LFO Sync",     "Sync",   K_ENUM,    MP_LFO_SYNC, "{\"kind\":\"switch\"}" },
    { "lfo_trig",  "LFO Trigger",  "Trig",   K_ENUM,    MP_LFO_TRIG, "false" },
    { "lfo_pitch", "Vibrato",      "Vibrato", K_DIAL,   MP_LFO_PITCH, NULL },
    { "lfo_filt",  "LFO > Filter", "LFO>F",  K_DIAL,    MP_LFO_FILT, NULL },
    { "lfo_fade",  "LFO Fade",     "Fade",   K_BIPOLAR, MP_LFO_FADE, NULL },
    { "lfo_amt",   "LFO > Amount", "LFO>",   K_BIPOLAR, MP_LFO_AMT, NULL },
    { "lfo_dest",  "LFO > Destination", "LFO>To", K_ENUM, MP_LFO_DEST, NULL },
    { "mod_amt",   "MOD > Amount", "MOD>",   K_BIPOLAR, MP_MOD_AMT, NULL },
    { "mod_dest",  "MOD > Destination", "MOD>To", K_ENUM, MP_MOD_DEST, NULL },
    { "mod_src",   "MOD Source",   "ModSrc", K_ENUM,    MP_MOD_SRC, NULL },
    { "a_dshape",  "Amp Decay Shape",  "aShape", K_DIAL, MP_A_DSHAPE, NULL },
    { "f_dshape",  "Filt Decay Shape", "fShape", K_DIAL, MP_F_DSHAPE, NULL },
    { "press_filt","Pressure > Filter", "Prs>F", K_DIAL, MP_PRESS_FILT, NULL },
    { "lfo_pol",   "LFO Polarity", "LFOPol", K_ENUM,    MP_LFO_POL, "false" },
    { "f_invert",  "Filt Env Invert", "fInv", K_ENUM,   MP_F_INVERT, "{\"kind\":\"switch\"}" },
    { "pitch",     "Pitch",        "Tune",   K_SEMIS,   MP_PITCH, NULL },
    { "dly_time",  "Delay Time",   "DTime",  K_DIAL,    MP_DLY_TIME, NULL },
    { "dly_sync",  "Delay Sync",   "DSync",  K_ENUM,    MP_DLY_SYNC, "{\"kind\":\"switch\"}" },
    { "dly_fdbk",  "Delay Feedback", "DFdbk", K_DIAL,   MP_DLY_FDBK, NULL },
    { "dly_tone",  "Delay Tone",   "DTone",  K_BIPOLAR, MP_DLY_TONE, NULL },
    { "dly_space", "L:R Ratio",    "LRRat",  K_BIPOLAR, MP_DLY_SPACE, NULL },
    { "dly_ping",  "Ping Pong",    "PingPg", K_ENUM,    MP_DLY_PING, "{\"kind\":\"switch\"}" },
    { "dly_mix",   "Delay Mix",    "DMix",   K_DIAL,    MP_DLY_MIX, NULL },
    { "comp",      "Comp",         "Comp",   K_DIAL,    MP_COMP, NULL },
    { "comp_rel",  "Comp Release", "Rel",    K_DIAL,    MP_COMP_REL, NULL },
    { "dly_mode",  "Delay Mix Mode", "DMode", K_ENUM,   MP_DLY_MODE, "true" },
    { "dly_type",  "Delay Type",   "DType",  K_ENUM,    MP_DLY_TYPE, "true" },
    { "spr_mix",   "Spring Reverb", "Sprng", K_DIAL,    MP_SPR_MIX, NULL },   /* (heard in seque: its mixer has the tanks) */
    { "spr_type",  "Spring Size",  "SprSz",  K_ENUM,    MP_SPR_TYPE, "true" },
    { "cpu",       "CPU",          "CPU",    K_READOUT, -1, NULL },
};
#define NPANEL ((int)(sizeof PANEL / sizeof PANEL[0]))

static const char *const QUALITY_OPTS[] = { "Normal", "High" };   /* oversample 2x, 4x */
/* the ladder: Clean = the input pair saturating (Pair), Grit = every stage (Stages, one pass).
 * A blind test: Grit on driven sounds, bass and leads; Clean on resonance, plucks, pads. */
static const char *const FILTER_OPTS[] = { "Clean", "Grit" };

/* (level key, page name, knobs 1-8) */
typedef struct { const char *key, *name; const char *knobs[8]; } page_t;
static const char *const ROOT_KNOBS[8] = { "glide", "age", "drive", "sub_lvl", "f_decay", "contour", "cutoff", "emphasis" };
static const page_t PAGES[] = {   /* the same pages as ui/pages.mjs (PLAY is the root); NULL = a blank knob */
    { "env",   "Env",   { "a_attack", "a_decay", "a_sustain", "a_release", "f_attack", "f_decay", "f_sustain", "f_release" } },
    { "osc",   "Osc",   { "osc1_lvl", "pitch", "pw", "sub_lvl", "osc2_lvl", "osc2_tune", "pw2", "noise_lvl" } },
    { "filter","Filter",{ "osc2_ffm", "ffm_src", "ffm_ncol", "press_filt", "keytrack", "filter", "cutoff", "emphasis" } },
    { "fx", "FX", { "dly_time", "dly_fdbk", "dly_tone", "dly_space", "dly_mix", "comp", "spr_mix", "level" } },
    { "mod",   "LFO",   { "lfo_wave", "lfo_rate", "lfo_trig", "lfo_fade", "lfo_amt", NULL, "lfo_pitch", "lfo_filt" } },
    { "misc",  "Misc",  { "glide", "age", "mod_amt", NULL, "vel_filt", "vel_amp", NULL, NULL } },   /* (VEL>, KEY>: seque's screen) */
};
#define NPAGES ((int)(sizeof PAGES / sizeof PAGES[0]))

/* ---- presets: overrides on the defaults, engine units (0..1, enum index) ------------------- */

typedef struct { const char *name; const char *state; } preset_t;
/* Engine units (0..1, an option's index); what isn't listed is the default (dsp/params.h: Init's
 * sound). Tuned on the Move by the user and locked (2026-12-12); Dub Stab and Acid Echo dropped.
 * Levels: peaks as before Bass Comp started at 10 (2026-12-19).
 * Osc 1 and 2 at the same level in all (their default, 0.8). Filter (2026-12-13): Grit is the
 * default; Long Pluck, Slow Pad, Duo Lead and Para Keys keep Clean, as tuned (filter=1). */
static const preset_t PRESETS[] = {
    { "Init", "" },
    /* a ringing pluck, a synced echo opening out */
    { "Long Pluck", "filter=1;cutoff=.55;emphasis=.2;contour=.55;drive=.25;sub_wave=0;f_decay=.5;f_sustain=.1;"
                    "a_decay=.55;a_sustain=0;a_release=.565;level=.603;lfo_rate=.7;lfo_sync=0;press_filt=.4;"
                    "dly_time=.16667;dly_fdbk=.375;dly_tone=.063;dly_space=.62;dly_mix=.485;osc_reset=1" },
    /* saw and square an octave down, a sine sub, a little drive: dry, for the low end */
    { "Round Bass", "cutoff=.425;emphasis=.315;contour=.43;drive=.285;osc2_wave=2;osc2_tune=.25;"
                    "sub_lvl=.515;f_attack=.02;f_decay=.3;f_sustain=0;a_attack=.19;a_decay=.4;a_sustain=.7;"
                    "a_release=.475;keytrack=.46;vel_filt=.305;vel_amp=.135;age=.4;level=.545;lfo_rate=.7;lfo_sync=0;"
                    "dly_time=.555;dly_sync=0" },
    /* two saws a few cents apart, glide, a vibrato that fades in; a free echo, wide */
    { "Glide Lead", "level=.582;cutoff=.7;emphasis=.26;contour=.35;drive=.25;glide=.68;osc2_tune=.50208;sub_wave=0;"
                    "f_attack=.1;f_decay=.45;f_sustain=.5;a_sustain=.9;a_release=.25;vel_amp=0;legato=1;age=.48;"
                    "lfo_rate=.714;lfo_sync=0;lfo_pitch=.07;lfo_fade=.3;press_filt=.435;dly_time=.605;dly_sync=0;"
                    "dly_fdbk=.215;dly_tone=.106;dly_space=.705;dly_mix=.51" },
    /* slow in, slow out, mellow; a long dark echo */
    { "Slow Pad", "filter=1;level=.605;cutoff=.46;emphasis=.1;contour=.74;drive=.25;osc1_wave=0;osc2_tune=.49792;"
                  "sub_wave=0;f_attack=.935;f_decay=.835;f_sustain=.8;a_attack=.815;a_sustain=.85;a_release=.55;"
                  "f_reset=1;age=.4;lfo_rate=.25;lfo_sync=0;lfo_filt=.38;press_filt=.41;dly_time=.8;dly_sync=0;"
                  "dly_fdbk=.55;dly_tone=.164;dly_space=.35;dly_mix=.61" },
    /* Duo: two saws a few cents apart, each gliding to its own note, legato; hold one pad, play
     * the other over it (Osc 2's tuning applies to its note: unison here) */
    { "Duo Lead", "filter=1;voice=1;level=.599;osc2_tune=.50208;cutoff=.58;emphasis=.3;contour=.4;drive=.3;"
                  "f_attack=.05;f_decay=.45;f_sustain=.45;a_sustain=.9;a_release=.3;glide=.4;legato=1;"
                  "age=.35;lfo_rate=.7;lfo_sync=0;lfo_pitch=.05;lfo_fade=.3;press_filt=.4;"
                  "dly_fdbk=.3;dly_tone=.3;dly_mix=.35" },
    /* Para: a square and a saw, each pad struck and let go on its own (a let-go note fades at
     * A Release); a soft keyboard sound for two-note chords, a free echo, wide */
    { "Para Keys", "filter=1;voice=2;level=.635;osc1_wave=2;osc2_wave=1;osc2_tune=.49896;cutoff=.5;emphasis=.15;"
                   "contour=.45;f_decay=.5;f_sustain=.35;a_attack=.1;a_decay=.6;a_sustain=.7;a_release=.5;"
                   "keytrack=.5;age=.4;lfo_rate=.3;lfo_sync=0;lfo_filt=.1;press_filt=.4;"
                   "dly_sync=0;dly_time=.6;dly_fdbk=.35;dly_tone=.25;dly_space=.6;dly_mix=.45" },
};
#define NPRESETS ((int)(sizeof PRESETS / sizeof PRESETS[0]))

/* ---- instance ----------------------------------------------------------------------------- */

#define NMACROS 8
#define MACRO_T 6                 /* targets a macro can move */
/* A macro: Delta (its knob centred: each target offset by up to +-depth, on top of the sound,
 * never saved into it; "up" = the right half only) or Absolute (0..10 moves each target from
 * a to b, written into the sound). Depths and ends in panel units. */
enum { MACRO_NONE, MACRO_DELTA, MACRO_ABS, MACRO_VEL, MACRO_KEY };
/* VEL> (MACRO_VEL): each note's velocity pushes one control by up to its whole range; KEY>
 * (MACRO_KEY): the note, from C1 up, likewise (the whole range two octaves up). The knob
 * (-5..5, centre none) is how far and which way; these are the controls they may push. */
static const char *const VEL_DESTS[] = { "contour", "emphasis", "pitch", "osc2_tune", "pw", "osc2_lvl",
                                         "noise_lvl", "drive", "glide", "lfo_rate", "lfo_pitch", "osc2_ffm",
                                         "f_decay", "a_decay" };
static int vel_dest(const char *key) {
    for (size_t k = 0; k < sizeof VEL_DESTS / sizeof *VEL_DESTS; k++) if (!strcmp(VEL_DESTS[k], key)) return 1;
    return 0;
}
typedef struct { const void *pp; float a, b; int up; } macro_tgt_t;
typedef struct { int mode; char name[8]; int n; macro_tgt_t t[MACRO_T]; float val; } macro_t;
/* knobs 1-4 out of the box (and after "factory"); 5-8 start empty */
/* The macro knobs are fixed: 1-2 BRIT LEN (3, THIK, gone 2026-12-14), 5 VEL>, 7 KEY> (seque 0.4: one of each; 4, 6, 8
 * none, so a saved 6 or 8 loads as none). Only VEL> and KEY>'s control (Shift + turn) and every
 * knob's setting change; these are where they start. LEN leads with the amp (its ring: green). */
static const char *const MACRO_FACTORY[NMACROS] = {
    "d|BRIT|cutoff:3|contour:1.5|emphasis:-1",
    "d|LEN|a_decay:3|f_decay:3|a_release:3|f_release:3",
    "",                                          /* (THIK, gone 2026-12-14: an old sound's loads as none) */
    "",
    "v|VEL>|contour", "", "k|KEY>|emphasis", "",
};
#define STATE_VERSION 9           /* 2: decay and release 5 ms .. 10 s (0.4.0); 3: decay shape turned down = percussive (0.6.2);
                                   * 4: fixed macro knobs, VEL> on 5 (0.10);
                                   * 5: Delay Tone centred (seque 0.4.1);
                                   * 6: Filter Grit the default (seque 0.6.2): older sounds were Clean;
                                   * 7: keytracking from C1, not middle C: older sounds' cutoff lowered to match;
                                   * 8: Resonance's top spread out (moono_res_k): older sounds keep their loop gain;
                                   * 9: the DFAM's step pitches centred on the VCO's (0.5 = it), RANGE 1 .. 10 octaves: older ones as they were */
#define PRESET_VERSION 6          /* the factory presets were voiced in version 6's units (migrated as they load) */
#define FILTER_DEFAULT FILTER_STAGES   /* Grit */
typedef struct {
    moono_t m;
    int preset;
    char pname[24];               /* a saved sound's own name (the host's presets): "" = the preset's */
    int state_ver;                /* while a state is applied: the version it was saved by */
    macro_t macro[NMACROS];
    /* the sound as set (state, screen, presets) and the delta macros' offsets on top of it:
     * the engine plays base + moff; nothing saves moff */
    float base[MP_COUNT], moff[MP_COUNT];
    /* a host's sequenced values (seque's steps), over the sound as set: NaN = none. Moono's own
     * screen never sets them. ovr: a control's (engine units); mlock: a macro knob's (panel) */
    float ovr[MP_COUNT], mlock[NMACROS];
    float vel;                    /* the last note's velocity, 0..1 (VEL>) */
    moono_delay_t dly;            /* the delay after the VCA (its buffers: ~2 MB, so it lives here) */
    mglue_t glue;                 /* the FX page's COMP and COLR, before the delay */
    int engine;                   /* 0 Moono, 1 the DFAM (moono/DFAM_PLAN.md): its voice and sequencer, Moono's FX after */
    dfam_t df;
    uint8_t held[16]; int nheld;  /* Bongo, MEL: the keys down, oldest first (mono, the last one sounds) */
    int in_state;                 /* (a state landing: its engine= is no switch) */
    int fresh;
    int killed; float kill_g;     /* "kill": silent at once, until the next note */
    float key;                    /* and its distance from middle C, in two-octave units (KEY>) */
    int mig_vel4;                 /* (a state before 4 had VEL> on knob 4: its setting goes to 5) */
    int mig_lfo_off;              /* (a state with Mod Ctrl Off: no LFO) */
    char chain_params[12288];
    char hierarchy[4096];
    int chain_len, hier_len;
    /* CPU: render_block time over the last ~second */
    double acc_us, block_us;
    int acc_n;
    float cpu_pct, cpu_peak_pct, peak_window;
} inst_t;

static const panel_t *panel_find(const char *key) {
    for (int i = 0; i < NPANEL; i++) if (!strcmp(PANEL[i].key, key)) return &PANEL[i];
    return NULL;
}

/* ---- the sound as set, and the delta macros on top ------------------------------------------ */
/* a value as the engine keeps it: clamped, an enum's whole */
static float pnorm(int id, float v) {
    const char *o = MOONO_PARAM_INFO[id].opts;
    if (!o) return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    int n = 1;
    for (; *o; o++) n += *o == ',';
    v = floorf(v + 0.5f);
    return v < 0.0f ? 0.0f : v > (float)(n - 1) ? (float)(n - 1) : v;
}
/* the engine plays: the sound as set (or a host's step value), plus the delta macros */
static void push(inst_t *s, int id, int snap) {
    float v = (isnan(s->ovr[id]) ? s->base[id] : s->ovr[id]) + s->moff[id];
    if (snap) moono_snap(&s->m, id, v); else moono_set(&s->m, id, v);
}
static void pset(inst_t *s, int id, float v) {
    if (id < 0 || id >= MP_COUNT || !isfinite(v)) return;
    s->base[id] = pnorm(id, v);
    push(s, id, 0);
}
static float pget(inst_t *s, int id) { return id >= 0 && id < MP_COUNT ? s->base[id] : 0.0f; }
/* what a knob shows: a host's step value while it holds, else the sound as set */
static float pview(inst_t *s, int id) { return id >= 0 && id < MP_COUNT ? (isnan(s->ovr[id]) ? s->base[id] : s->ovr[id]) : 0.0f; }

/* panel units <-> engine units */
static float panel_to_engine(const panel_t *pp, float f) {
    switch (pp->kind) {
    case K_DIAL:    return f / 10.0f;
    case K_BIPOLAR: return f / 10.0f + 0.5f;
    case K_SEMIS:   return f / 48.0f + 0.5f;
    case K_QUALITY: return f >= 0.5f ? 2.0f : 1.0f;
    case K_FILTER:  return f >= 0.5f ? (float)FILTER_STAGES : (float)FILTER_PAIR;
    default:        return (float)moono_wave_to_engine(pp->id, (int)floorf(f + 0.5f));   /* (an enum: as is, a wave: the knob's order) */
    }
}
static float span_to_engine(const panel_t *pp, float d) {   /* a distance, for a delta's depth */
    switch (pp->kind) {
    case K_DIAL: case K_BIPOLAR: return d / 10.0f;
    case K_SEMIS: return d / 48.0f;
    default:      return d;
    }
}
static void panel_range(const panel_t *pp, float *lo, float *hi) {
    *lo = 0.0f; *hi = 10.0f;
    if (pp->kind == K_BIPOLAR) { *lo = -5.0f; *hi = 5.0f; }
    else if (pp->kind == K_SEMIS) { *lo = -24.0f; *hi = 24.0f; }
    else if (pp->kind == K_QUALITY || pp->kind == K_FILTER) *hi = 1.0f;
    else if (pp->kind == K_ENUM) {
        int n = 1;
        for (const char *c = MOONO_PARAM_INFO[pp->id].opts; *c; c++) n += *c == ',';
        moono_wave_order(pp->id, &n);                    /* (a wave: its own list's length) */
        *hi = (float)(n - 1);
    }
}

/* every delta macro's offsets, pushed to the engine where they changed */
static void macros_apply_at(inst_t *s, int snap) {
    float off[MP_COUNT];
    memset(off, 0, sizeof off);
    for (int i = 0; i < NMACROS; i++) {
        const macro_t *mc = &s->macro[i];
        float mv = isnan(s->mlock[i]) ? mc->val : s->mlock[i];
        if (mv == 0.0f) continue;
        if ((mc->mode == MACRO_VEL || mc->mode == MACRO_KEY) && mc->n) {   /* the whole range at full */
            const panel_t *pp = mc->t[0].pp;
            float lo, hi;
            panel_range(pp, &lo, &hi);
            /* on a pitch (Tune, Osc 2 Tune) the amount is squared: 0.1 a couple of cents, 5 the whole
             * 48 semitones */
            float a = mv / 5.0f;
            if (pp->id == MP_PITCH || pp->id == MP_OSC2_TUNE) a *= fabsf(a);
            off[pp->id] += span_to_engine(pp, hi - lo) * a * (mc->mode == MACRO_VEL ? s->vel : s->key);
            continue;
        }
        if (mc->mode != MACRO_DELTA) continue;
        float amt = mv / 5.0f;
        for (int k = 0; k < mc->n; k++) {
            const panel_t *pp = mc->t[k].pp;
            if (mc->t[k].up && amt < 0.0f) continue;
            off[pp->id] += span_to_engine(pp, mc->t[k].a) * amt;
        }
    }
    for (int id = 0; id < MP_COUNT; id++)
        if (off[id] != s->moff[id]) { s->moff[id] = off[id]; push(s, id, snap); }
}
static void macros_apply(inst_t *s) { macros_apply_at(s, 0); }

/* "macro1".."macro8" -> 0..7, else -1; "macro1_v".. (its knob) likewise */
static int macro_index(const char *key) {
    if (strncmp(key, "macro", 5) || key[5] < '1' || key[5] > '0' + NMACROS || key[6]) return -1;
    return key[5] - '1';
}
static int macro_v_index(const char *key) {
    if (strncmp(key, "macro", 5) || key[5] < '1' || key[5] > '0' + NMACROS || strcmp(key + 6, "_v")) return -1;
    return key[5] - '1';
}

/* the macro's definition: "d|NAME|key:depth[:u]|..", "a|NAME|key:from:to|..", "v|NAME|key" (VEL>), "" (none),
 * "factory" (knobs 1-4's own, else none), or a bare key (0.6's single target: that control's
 * whole range). Keys that aren't controls are dropped; a readout never; Quality is never a delta. */
static void macro_assign(inst_t *s, int i, const char *def) {
    macro_t mc;
    memset(&mc, 0, sizeof mc);
    if (!strcmp(def, "factory")) def = MACRO_FACTORY[i];
    if (def[0] && !strchr(def, '|')) {
        const panel_t *pp = panel_find(def);
        if (!pp || pp->kind == K_READOUT) return;          /* (refused: the old macro stays) */
        mc.mode = MACRO_ABS; mc.n = 1; mc.t[0].pp = pp;
        panel_range(pp, &mc.t[0].a, &mc.t[0].b);
    } else if (def[0]) {
        mc.mode = def[0] == 'd' ? MACRO_DELTA : def[0] == 'a' ? MACRO_ABS : def[0] == 'v' ? MACRO_VEL : def[0] == 'k' ? MACRO_KEY : MACRO_NONE;
        if (mc.mode == MACRO_NONE || def[1] != '|') return;
        const char *c = def + 2, *bar = strchr(c, '|');
        int nl = bar ? (int)(bar - c) : (int)strlen(c);
        snprintf(mc.name, sizeof mc.name, "%.*s", nl < 7 ? nl : 7, c);
        while (bar && mc.n < MACRO_T) {
            c = bar + 1; bar = strchr(c, '|');
            char tok[48], *f[4] = { 0 };
            int tl = bar ? (int)(bar - c) : (int)strlen(c);
            if (tl <= 0 || tl >= (int)sizeof tok) continue;
            memcpy(tok, c, (size_t)tl); tok[tl] = 0;
            int nf = 0;
            for (char *q = tok; nf < 4 && q; nf++) { f[nf] = q; q = strchr(q, ':'); if (q) *q++ = 0; }
            const panel_t *pp = panel_find(f[0]);
            if (mc.mode == MACRO_VEL || mc.mode == MACRO_KEY) {   /* one control, from the list */
                if (pp && vel_dest(pp->key) && mc.n == 0) mc.t[mc.n++].pp = pp;
                continue;
            }
            if (!pp || pp->kind == K_READOUT || (mc.mode == MACRO_DELTA && (pp->kind == K_QUALITY || pp->kind == K_FILTER)) || nf < 2) continue;
            macro_tgt_t *t = &mc.t[mc.n];
            t->pp = pp; t->a = strtof(f[1], NULL);
            if (mc.mode == MACRO_ABS) { if (nf < 3) continue; t->b = strtof(f[2], NULL); }
            else t->up = nf >= 3 && f[2][0] == 'u';
            if (!isfinite(t->a) || !isfinite(t->b)) continue;
            mc.n++;
        }
    }
    /* same kind: the knob stays where it was; otherwise centre (delta) or 0 */
    mc.val = mc.mode == s->macro[i].mode ? s->macro[i].val : 0.0f;
    s->macro[i] = mc;
    macros_apply(s);
}

static int macro_format(const inst_t *s, int i, char *buf, int n) {
    const macro_t *mc = &s->macro[i];
    if (mc->mode == MACRO_NONE) return snprintf(buf, (size_t)n, "%s", "");
    int w = snprintf(buf, (size_t)n, "%c|%s", mc->mode == MACRO_DELTA ? 'd' : mc->mode == MACRO_VEL ? 'v' : mc->mode == MACRO_KEY ? 'k' : 'a', mc->name);
    for (int k = 0; k < mc->n && w < n; k++) {
        const panel_t *pp = mc->t[k].pp;
        if (mc->mode == MACRO_VEL || mc->mode == MACRO_KEY) w += snprintf(buf + w, (size_t)(n - w), "|%s", pp->key);
        else if (mc->mode == MACRO_DELTA) w += snprintf(buf + w, (size_t)(n - w), "|%s:%g%s", pp->key, mc->t[k].a, mc->t[k].up ? ":u" : "");
        else w += snprintf(buf + w, (size_t)(n - w), "|%s:%g:%g", pp->key, mc->t[k].a, mc->t[k].b);
    }
    return w;
}

/* A knob's macro as the fixed set allows: 1-3 and 4 always their own; 5-8 keep their kind, and
 * take the control a definition names ("v|..|key" / "k|..|key", or just "key") if it is one
 * they may push; "factory" puts back the one they start with. */
static void slot_assign(inst_t *s, int i, const char *def) {
    const char kind = MACRO_FACTORY[i][0];
    if (kind != 'v' && kind != 'k') { macro_assign(s, i, MACRO_FACTORY[i]); return; }
    const char *key = strrchr(def, '|');
    key = key ? key + 1 : def;
    if (!strcmp(def, "factory") || (strchr(def, '|') && def[0] != kind) || !vel_dest(key)) {
        if (!strcmp(def, "factory") || s->macro[i].mode == MACRO_NONE || !s->macro[i].n) macro_assign(s, i, MACRO_FACTORY[i]);
        return;                                          /* (not one it may push: it stays) */
    }
    char buf[48];
    snprintf(buf, sizeof buf, "%c|%s|%s", kind, kind == 'v' ? "VEL>" : "KEY>", key);
    macro_assign(s, i, buf);
}

static void set_panel(inst_t *s, const panel_t *pp, float f);

/* the macro's knob: Delta -5..5 (centre = the sound as set), Absolute 0..10 (writes its targets
 * unless only being restored from a state) */
static void macro_turn(inst_t *s, int i, float v, int write) {
    macro_t *mc = &s->macro[i];
    if (!isfinite(v) || mc->mode == MACRO_NONE) return;
    float lo = mc->mode == MACRO_ABS ? 0.0f : -5.0f, hi = mc->mode == MACRO_ABS ? 10.0f : 5.0f;   /* (Delta, VEL>: centred) */
    mc->val = v < lo ? lo : v > hi ? hi : v;
    if (mc->mode == MACRO_ABS && write)
        for (int k = 0; k < mc->n; k++) set_panel(s, mc->t[k].pp, mc->t[k].a + (mc->t[k].b - mc->t[k].a) * mc->val / 10.0f);
    macros_apply(s);
}

/* A host's sequenced value (seque's steps): id an engine parameter (engine units), or
 * MP_COUNT + i for macro i's knob (panel units); NaN gives it back to the sound as set. A delta
 * macro's value moves its offsets; an absolute one's holds its controls where it puts them.
 * snap: at once (a step's value), else through the knob glide (a recorded move). */
__attribute__((unused)) static void plugin_lock(inst_t *s, int id, float v, int snap) {
    if (id >= 0 && id < MP_COUNT) { s->ovr[id] = isnan(v) ? NAN : pnorm(id, v); push(s, id, snap); return; }
    int i = id - MP_COUNT;
    if (i < 0 || i >= NMACROS) return;
    macro_t *mc = &s->macro[i];
    if (!isnan(v)) {
        float lo = mc->mode == MACRO_ABS ? 0.0f : -5.0f, hi = mc->mode == MACRO_ABS ? 10.0f : 5.0f;   /* (Delta, VEL>: centred) */
        v = v < lo ? lo : v > hi ? hi : v;
    }
    s->mlock[i] = v;
    if (mc->mode == MACRO_ABS)
        for (int k = 0; k < mc->n; k++) {
            const panel_t *pp = mc->t[k].pp;
            s->ovr[pp->id] = isnan(v) ? NAN : pnorm(pp->id, panel_to_engine(pp, mc->t[k].a + (mc->t[k].b - mc->t[k].a) * v / 10.0f));
            push(s, pp->id, snap);
        }
    macros_apply(s);
}

/* the engine parameter's options, as JSON strings, into buf */
static int opts_json(char *buf, size_t n, const char *opts, int shorten);
/* a wave control's options in the knob's order */
static int wave_opts_json(char *buf, size_t n, int id, int shorten) {
    int cnt = 0; const int *o = moono_wave_order(id, &cnt);
    if (!o) return snprintf(buf, n, "[]");
    int w = snprintf(buf, n, "[");
    for (int i = 0; i < cnt; i++) {
        const char *c = MOONO_PARAM_INFO[id].opts;
        for (int k = 0; k < o[i]; k++) c = strchr(c, ',') + 1;
        const char *e = strchr(c, ',');
        int len = e ? (int)(e - c) : (int)strlen(c);
        if (shorten && len > 3) len = 3;
        w += snprintf(buf + w, n - w, "%s\"%.*s\"", i ? "," : "", len, c);
    }
    return w + snprintf(buf + w, n - w, "]");
}
static int opts_json(char *buf, size_t n, const char *opts, int shorten) {
    int w = 0;
    w += snprintf(buf + w, n - w, "[");
    for (const char *c = opts; *c;) {
        const char *e = strchr(c, ',');
        int len = e ? (int)(e - c) : (int)strlen(c);
        int show = len;
        if (shorten && len > 3) show = 3;   /* Tri Saw Squ Pul */
        w += snprintf(buf + w, n - w, "%s\"%.*s\"", c == opts ? "" : ",", show, c);
        if (!e) break;
        c = e + 1;
    }
    w += snprintf(buf + w, n - w, "]");
    return w;
}

static void build_contracts(inst_t *s) {
    char *b = s->chain_params;
    size_t n = sizeof s->chain_params;
    int w = snprintf(b, n, "[");
    for (int i = 0; i < NPANEL; i++) {
        const panel_t *p = &PANEL[i];
        w += snprintf(b + w, n - w, "%s{\"key\":\"%s\",\"name\":\"%s\",\"short_name\":\"%s\",",
                      i ? "," : "", p->key, p->name, p->short_name);
        if (p->viz) w += snprintf(b + w, n - w, "\"viz\":%s,", p->viz);
        float def = p->id >= 0 ? MOONO_PARAM_INFO[p->id].def : 0.0f;
        switch (p->kind) {
        case K_DIAL:
            w += snprintf(b + w, n - w, "\"type\":\"float\",\"min\":0,\"max\":10,\"step\":0.1,\"default\":%.2f}", def * 10);
            break;
        case K_BIPOLAR:
            w += snprintf(b + w, n - w, "\"type\":\"float\",\"min\":-5,\"max\":5,\"step\":0.1,\"default\":%.2f}", (def - 0.5f) * 10);
            break;
        case K_SEMIS:
            w += snprintf(b + w, n - w, "\"type\":\"float\",\"min\":-24,\"max\":24,\"step\":0.01,\"unit\":\"st\",\"default\":%.2f}", (def - 0.5f) * 48);
            break;
        case K_ENUM: {
            const char *opts = MOONO_PARAM_INFO[p->id].opts;
            w += snprintf(b + w, n - w, "\"type\":\"enum\",\"options\":");
            if (p->id == MP_OSC1_WAVE || p->id == MP_OSC2_WAVE) {   /* in the knob's order */
                w += wave_opts_json(b + w, n - w, p->id, 0);
                w += snprintf(b + w, n - w, ",\"short_options\":");
                w += wave_opts_json(b + w, n - w, p->id, 1);
            } else w += opts_json(b + w, n - w, opts, 0);
            w += snprintf(b + w, n - w, ",\"default\":%d}", moono_wave_to_panel(p->id, (int)def));
            break;
        }
        case K_QUALITY:
            w += snprintf(b + w, n - w, "\"type\":\"enum\",\"options\":[\"%s\",\"%s\"],\"default\":1}",
                          QUALITY_OPTS[0], QUALITY_OPTS[1]);
            break;
        case K_FILTER:
            w += snprintf(b + w, n - w, "\"type\":\"enum\",\"options\":[\"%s\",\"%s\"],\"default\":%d}",
                          FILTER_OPTS[0], FILTER_OPTS[1], FILTER_DEFAULT == FILTER_STAGES);
            break;
        case K_READOUT:
            w += snprintf(b + w, n - w, "\"type\":\"float\",\"min\":0,\"max\":100,\"step\":0.1,\"unit\":\"%%\",\"access\":\"read\",\"default\":0}");
            break;
        }
    }
    w += snprintf(b + w, n - w, ",{\"key\":\"preset\",\"name\":\"Preset\",\"type\":\"int\",\"min\":0,\"max\":%d,\"default\":0}]",
                  NPRESETS - 1);
    s->chain_len = w;

    b = s->hierarchy;
    n = sizeof s->hierarchy;
    w = snprintf(b, n, "{\"modes\":null,\"levels\":{\"root\":{\"name\":\"Moono\",\"list_param\":\"preset\","
                       "\"count_param\":\"preset_count\",\"name_param\":\"preset_name\",\"params\":[");
    for (int i = 0; i < NPAGES; i++)
        w += snprintf(b + w, n - w, "%s{\"level\":\"%s\",\"label\":\"%s\"}", i ? "," : "", PAGES[i].key, PAGES[i].name);
    w += snprintf(b + w, n - w, "],\"knobs\":[");
    for (int k = 0; k < 8; k++) w += snprintf(b + w, n - w, "%s\"%s\"", k ? "," : "", ROOT_KNOBS[k]);
    w += snprintf(b + w, n - w, "]}");
    for (int i = 0; i < NPAGES; i++) {
        const page_t *pg = &PAGES[i];
        w += snprintf(b + w, n - w, ",\"%s\":{\"name\":\"%s\",\"params\":[", pg->key, pg->name);
        int first = 1;
        for (int k = 0; k < 8; k++) {
            if (!pg->knobs[k]) continue;
            w += snprintf(b + w, n - w, "%s{\"key\":\"%s\",\"name\":\"%s\"}", first ? "" : ",", pg->knobs[k],
                          panel_find(pg->knobs[k])->short_name);
            first = 0;
        }
        if (!strcmp(pg->key, "misc")) w += snprintf(b + w, n - w, ",{\"key\":\"cpu\",\"name\":\"CPU\"}");
        w += snprintf(b + w, n - w, "],\"knobs\":[");
        for (int k = 0; k < 8; k++) w += snprintf(b + w, n - w, k ? ",%s%s%s" : "%s%s%s", pg->knobs[k] ? "\"" : "", pg->knobs[k] ? pg->knobs[k] : "null", pg->knobs[k] ? "\"" : "");
        w += snprintf(b + w, n - w, "]}");
    }
    w += snprintf(b + w, n - w, "}}");
    s->hier_len = w;
}

/* ---- presets and state -------------------------------------------------------------------- */

/* Controls that were replaced, in states saved before 0.4: folded into what replaced them.
 * osc2_oct (index, 2 = 0) and detune (0..1, +-50 cents on a squared curve) add into Osc 2 Tune;
 * lfo_delay (fade-in time) becomes a Fade to the left. States list them after osc2_tune's
 * default, so adding onto the current tune is right. */
static int legacy_pair(inst_t *s, const char *key, float v) {
    if (!isfinite(v)) return 1;
    /* Mod Ctrl (gone 2026-12-12): Wheel / Pressure scaled the LFO; now MOD> on LFO Amt, all the way, from
     * that source. Off silenced it: the state's Vibrato / LFO>Filt are zeroed when it ends (apply_pairs) */
    if (!strcmp(key, "mod_ctrl")) {
        int mc = (int)(v + 0.5f);
        if (mc == 1 || mc == 2) { pset(s, MP_MOD_DEST, 0.0f); pset(s, MP_MOD_AMT, 1.0f); pset(s, MP_MOD_SRC, mc == 1 ? 0.0f : 1.0f); }
        if (mc == 3) s->mig_lfo_off = 1;
        pset(s, MP_MOD_CTRL, 0.0f);
        return 1;
    }
    /* before state version 2, decay and release ran 0.5 ms .. 10 s; now 5 ms .. 10 s: same time */
    if (s->state_ver < 2 && (!strcmp(key, "f_decay") || !strcmp(key, "a_decay") ||
                             !strcmp(key, "f_release") || !strcmp(key, "a_release"))) {
        float x = (4.3f * v - 1.0f) / 3.3f;
        pset(s, moono_param_index(key), x < 0.0f ? 0.0f : x);
        return 1;
    }
    /* before state version 3, Env Reset reset both contours: now Amp Reset and Filt Reset */
    if (s->state_ver < 3 && !strcmp(key, "env_reset")) {
        pset(s, MP_ENV_RESET, v); pset(s, MP_F_RESET, v);
        return 1;
    }
    /* before state version 3, decay shape 0 was natural and 1 percussive: now the other way */
    if (s->state_ver < 3 && (!strcmp(key, "a_dshape") || !strcmp(key, "f_dshape"))) {
        pset(s, moono_param_index(key), 1.0f - v);
        return 1;
    }
    /* before state version 5 (seque 0.4.0), Delay Tone ran 0 (dark) .. 1 (bright), its low pass
     * 500 Hz * 32^v; now it is centred (0.5: 7 kHz, a light touch): the same low pass */
    if (s->state_ver < 5 && !strcmp(key, "dly_tone")) {
        float f = 500.0f * powf(32.0f, v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v);
        float c = f < 7000.0f ? -logf(7000.0f / f) / logf(14.0f) : logf(f / 7000.0f) / logf(16000.0f / 7000.0f);
        pset(s, MP_DLY_TONE, 0.5f + 0.5f * (c < -1.0f ? -1.0f : c > 1.0f ? 1.0f : c));
        return 1;
    }
    float tune = pget(s, MP_OSC2_TUNE);
    if (!strcmp(key, "osc2_oct")) { pset(s, MP_OSC2_TUNE, tune + (v - 2.0f) * 12.0f / 48.0f); return 1; }
    if (!strcmp(key, "detune")) {
        float d = (v - 0.5f) * 2.0f;
        pset(s, MP_OSC2_TUNE, tune + d * fabsf(d) * 0.5f / 48.0f);
        return 1;
    }
    if (!strcmp(key, "lfo_delay")) { if (v > 0.0f) pset(s, MP_LFO_FADE, 0.5f - 0.5f * v); return 1; }
    return 0;
}

/* apply "key=value;key=value" in engine units; unknown keys are ignored */

/* ---- the DFAM engine's keys (moono/DFAM_PLAN.md) -----------------------------------------------
 * engine=dfam|moono; df_<control>=0..1 (its panel: dsp/dfam.h, DF_*); df_p1..8 / df_v1..8 the rows
 * (0..1); df_m1..8 mutes; df_c<output>=<input> a cable (-1 none). df_start the step the song starts on (0..7).
 * Actions: df_adv (+-1), df_jump k (and starts there from now on),
 * df_hit, df_run, df_kill, df_strike "k vel". Reads: the same, and df_pos (the step playing), df_running. */
static const char *const DF_KEYS[DF_COUNT] = { "vco_decay", "vco1_eg", "vco1_freq", "vco1_wave", "fm", "vco2_eg", "vco2_freq",
    "vco2_wave", "sync", "seq_pmod", "vco1_lvl", "noise", "vco2_lvl", "cutoff", "res", "vcf_eg", "vcf_decay", "vcf_mod",
    "vcf_mode", "vca_attack", "vca_decay", "volume", "tempo", "clock", "div", "loop", "range", "swing", "drive", "lfo_wave", "lfo_rate", "lfo_sync", "lfo_amt",
    "west", "timbre", "symmetry", "fmam", "lpg", "vactrol", "waveshape", "wavemix", "modwave", "w_attack", "w_sustain", "w_decay", "w_envmode",
    "w_g2lvl", "w_g2cv", "w_g2mode", "w_g2src", "w_g2vac", "w_mrange",
    "w_pper", "w_ptrig", "w_pmode", "w_pcv", "w_g1src", "w_g2cvsrc", "w_etrig", "w_q1", "w_q2", "w_glide", "w_vg1", "w_vg2", "w_mfine", "w_cfine", "w_mpcv", "w_mmcv", "w_cpcv", "w_ctcv",
    "w_s1mp", "w_s1mm", "w_s1cp", "w_s1ct", "w_s1pp", "w_s2mp", "w_s2mm", "w_s2cp", "w_s2ct", "w_s2g1", "w_s2g2", "w_s2pp", "w_a2mp", "w_a2mm", "w_a2cp", "w_a2ct", "w_a2g1", "w_a2g2", "w_a2pp", "w_mkbd", "w_ckbd", "w_st1", "w_st2", "w_st3", "w_st4", "w_st5", "w_sp1", "w_sp2", "w_sp3", "w_sp4", "w_sp5", "w_sadv", "w_slen", "w_root", "w_sqnt", "w_scale", "w_srst", "dw_body", "dw_absb", "dwest", "dw_meg", "dw_lcv" };
static void df_reset(inst_t *s) {
    dfam_t *d = &s->df;
    dfam_defaults(d->p);
    for (int k = 0; k < 8; k++) { d->pitch[k] = 0.0f; d->vel[k] = 0.8f; d->mute[k] = 0; }
    for (int o = 0; o < DFO_COUNT; o++) dfam_patch(d, o, -1);
    d->start = 0;
}
static int df_param(const char *key) {
    if (strncmp(key, "df_", 3)) return -1;
    for (int i = 0; i < DF_COUNT; i++) if (!strcmp(key + 3, DF_KEYS[i])) return i;
    return -1;
}
static int df_set(inst_t *s, const char *key, const char *val) {
    dfam_t *d = &s->df;
    if (!strcmp(key, "engine")) { const int on = !strcmp(val, "dfam") || !strcmp(val, "1"); if (on && !s->engine && !s->in_state) dfam_kill(d); s->engine = on; return 1; }   /* (switched to: silent and stopped till a note, the safety) */
    if (strncmp(key, "df_", 3)) return 0;
    const float f = strtof(val, NULL);
    const int i = df_param(key);
    if (i >= 0) { if (isfinite(f)) d->p[i] = f; return 1; }
    if (!strcmp(key, "df_start")) { if (f >= 0.0f && f <= 7.0f) d->start = (int)lrintf(f); return 1; }
    if (!strcmp(key, "df_keys")) { dfam_keys(d, f >= 0.5f); s->nheld = 0; return 1; }   /* (Bongo's Type: MEL 1, DRUM 0; the track's, not the sound's) */
    const char c = key[3]; const int k = atoi(key + 4) - 1;
    if ((c == 'p' || c == 'v' || c == 'm') && key[4] >= '1' && key[4] <= '8' && !key[5]) {
        if (c == 'p') dfam_set_step(d, k, f, -1.0f); else if (c == 'v') dfam_set_step(d, k, -1.0f, f); else dfam_mute(d, k, f >= 0.5f);
        return 1;
    }
    if (c == 'c' && key[4] >= '0' && key[4] <= '9' && !key[5]) { dfam_patch(d, key[4] - '0', (int)lrintf(f)); return 1; }
    return 0;
}
static int df_action(inst_t *s, const char *key, const char *val) {
    dfam_t *d = &s->df;
    const int playing = g_host && g_host->get_beat_position && g_host->get_beat_position() >= 0.0;
    if (strcmp(key, "df_kill")) s->fresh = 0;          /* (a touch: no longer just made) */
    if (!strcmp(key, "df_adv")) { dfam_advance(d, atoi(val) < 0 ? -1 : 1); return 1; }
    if (!strcmp(key, "df_jump")) { dfam_tap(d, atoi(val)); return 1; }
    if (!strcmp(key, "df_hit")) { dfam_hit(d); return 1; }
    if (!strcmp(key, "df_kill")) { dfam_kill(d); moono_delay_kill(&s->dly); return 1; }   /* seque's Shift + Play: stopped, and silent */
    if (!strcmp(key, "df_run")) { s->killed = 0; dfam_runstop(d, playing); return 1; }
    if (!strcmp(key, "df_feel")) {                       /* the song's feel for Sync: "swing on amount len nud x32 vel x32" (seque) */
        long a[68] = { 0 }; int n = 0; char *e; const char *c = val;
        while (n < 68) { long x = strtol(c, &e, 10); if (e == c) break; a[n++] = x; c = e; }
        int8_t nud[32], vel[32];
        for (int i = 0; i < 32; i++) { nud[i] = (int8_t)(n > 4 + i ? a[4 + i] : 0); vel[i] = (int8_t)(n > 36 + i ? a[36 + i] : 0); }
        if (n >= 4) dfam_feel(d, (int)a[0], (int)a[1], (int)a[2], (int)a[3], nud, vel);
        return 1;
    }
    if (!strcmp(key, "df_strike")) {                     /* row 3: a step's velocity by the strike; stopped, heard */
        int k = -1, play = 1; float v = 0.0f;   /* "k vel [play]": play 0 = only set it (pressure) */
        if (sscanf(val, "%d %f %d", &k, &v, &play) >= 2 && k >= 0 && k < 8) { dfam_set_step(d, k, -1.0f, v); if (!playing && play) dfam_jump(d, k); }
        return 1;
    }
    return 0;
}
/* -2: not the DFAM's */
static int df_get(inst_t *s, const char *key, char *buf, int n) {
    const dfam_t *d = &s->df;
    if (!strcmp(key, "engine")) return snprintf(buf, (size_t)n, "%s", s->engine ? "dfam" : "moono");
    if (strncmp(key, "df_", 3)) return -2;
    if (!strcmp(key, "df_pos")) return snprintf(buf, (size_t)n, "%d", d->step);
    if (!strcmp(key, "df_stg")) return snprintf(buf, (size_t)n, "%d", d->stg);   /* (Bongo: STAGES' stage) */
    if (!strcmp(key, "df_start")) return snprintf(buf, (size_t)n, "%d", d->start);
    if (!strcmp(key, "df_keys")) return snprintf(buf, (size_t)n, "%d", d->keys);
    if (!strcmp(key, "df_running")) return snprintf(buf, (size_t)n, "%d", d->run);
    const int i = df_param(key);
    if (i >= 0) return snprintf(buf, (size_t)n, "%.5g", d->p[i]);   /* (5 digits: a fine turn is under a cent) */
    const char c = key[3]; const int k = atoi(key + 4) - 1;
    if ((c == 'p' || c == 'v' || c == 'm') && key[4] >= '1' && key[4] <= '8' && !key[5])
        return snprintf(buf, (size_t)n, "%.5g", c == 'p' ? d->pitch[k] : c == 'v' ? d->vel[k] : (float)d->mute[k]);
    if (c == 'c' && key[4] >= '0' && key[4] <= '9' && !key[5]) return snprintf(buf, (size_t)n, "%d", d->dest[key[4] - '0']);
    return -1;
}
static int df_state(inst_t *s, char *buf, int n) {
    const dfam_t *d = &s->df;
    int w = snprintf(buf, (size_t)n, ";engine=dfam");
    for (int i = 0; i < DF_COUNT && w < n; i++) w += snprintf(buf + w, (size_t)(n - w), ";df_%s=%.5g", DF_KEYS[i], d->p[i]);
    for (int k = 0; k < 8 && w < n; k++) w += snprintf(buf + w, (size_t)(n - w), ";df_p%d=%.5g;df_v%d=%.4g;df_m%d=%d", k + 1, d->pitch[k], k + 1, d->vel[k], k + 1, d->mute[k]);
    for (int o = 0; o < DFO_COUNT && w < n; o++) if (d->dest[o] >= 0) w += snprintf(buf + w, (size_t)(n - w), ";df_c%d=%d", o, d->dest[o]);
    if (d->start && w < n) w += snprintf(buf + w, (size_t)(n - w), ";df_start=%d", d->start);
    return w;
}

static void apply_pairs(inst_t *s, const char *str) {
    char key[32], val[32];
    const char *c = str;
    while (*c) {
        const char *eq = strchr(c, '='), *end = strchr(c, ';');
        if (!end) end = c + strlen(c);
        if (eq && eq < end && eq - c < (int)sizeof key && end - eq - 1 < (int)sizeof val) {
            memcpy(key, c, (size_t)(eq - c)); key[eq - c] = 0;
            memcpy(val, eq + 1, (size_t)(end - eq - 1)); val[end - eq - 1] = 0;
            if (!strcmp(key, "preset")) { s->preset = atoi(val); if (s->preset < 0 || s->preset >= NPRESETS) s->preset = 0; }   /* (a preset since dropped: none) */
            else if (!strcmp(key, "pname")) {            /* its name (no ; or | in it) */
                size_t k = 0;
                for (const char *q = val; *q && k < sizeof s->pname - 1; q++) if (*q != ';' && *q != '|') s->pname[k++] = *q;
                s->pname[k] = 0;
            }
            else if (!strcmp(key, "moono")) {
                s->state_ver = atoi(val);
                pset(s, MP_FILTER, s->state_ver >= 6 ? (float)FILTER_DEFAULT : (float)FILTER_PAIR);   /* (before 6: made on Clean) */
            }
            else if (macro_index(key) >= 0) {
                int i = macro_index(key);
                if (s->state_ver < 4) {                  /* before the fixed set: only VEL> on 4 carries over, to 5 */
                    if (i == 3 && val[0] == 'v') { s->mig_vel4 = 1; slot_assign(s, 4, val); }
                } else slot_assign(s, i, val);
            }
            else if (macro_v_index(key) >= 0) {
                int i = macro_v_index(key);
                if (s->state_ver < 4) {                  /* (BRIT LEN THIK kept; VEL> 4 -> 5) */
                    if (i < 3) macro_turn(s, i, strtof(val, NULL), 0);
                    else if (i == 3 && s->mig_vel4) macro_turn(s, 4, strtof(val, NULL), 0);
                } else macro_turn(s, i, strtof(val, NULL), 0);   /* (an absolute's controls are in the state) */
            }
            else if (df_set(s, key, val)) { /* the DFAM's */ }
            else if (!legacy_pair(s, key, strtof(val, NULL))) {
                int id = moono_param_index(key);
                float f = strtof(val, NULL);
                if (id == MP_FILTER && f < (float)FILTER_PAIR) f = (float)FILTER_PAIR;   /* Clean or Grit: Linear isn't a sound's */
                if (id >= 0) pset(s, id, f);
            }
        }
        c = *end ? end + 1 : end;
    }
    if (s->mig_lfo_off) { pset(s, MP_LFO_PITCH, 0.0f); pset(s, MP_LFO_FILT, 0.0f); pset(s, MP_LFO_AMT, 0.5f); s->mig_lfo_off = 0; }
    /* before 7, keytracking pivoted at middle C; from C1 (2 octaves lower) the same keytrack adds 2 x
     * its reach in octaves at every note, so the cutoff (0..1 = 10 octaves) comes down by as much:
     * the sound the same at every note */
    if (s->state_ver < 7) {
        const float kt = s->base[MP_KEYTRACK], r = kt + kt * kt * kt;
        pset(s, MP_CUTOFF, fmaxf(0.0f, s->base[MP_CUTOFF] - 0.2f * r));
    }
    /* before 8, Resonance was 4.6 x the knob all the way (self-oscillating past 8.7): the same loop gain,
     * on the new curve (below 8 nothing moves) */
    if (s->state_ver < 8) pset(s, MP_EMPHASIS, moono_res_from_k(4.6f * s->base[MP_EMPHASIS]));
    /* before 9, the DFAM's steps went up from the VCO's pitch (0 = it, 1 = RANGE's 1 .. 5 octaves up): now centred
     * over twice the spread, so each sounds where it did and a knob's turn moves it as far as it did */
    if (s->state_ver < 9 && s->engine) {
        dfam_t *d = &s->df;
        const float r_old = 1.0f + 4.0f * fminf(1.0f, fmaxf(0.0f, d->p[DF_RANGE]));
        d->p[DF_RANGE] = (2.0f * r_old - 1.0f) / 9.0f;
        for (int k = 0; k < 8; k++) d->pitch[k] = 0.5f + 0.5f * d->pitch[k];
    }
}

static void reset_to_defaults(inst_t *s) {
    s->engine = 0;                                             /* (a sound without engine=: Moono's) */
    df_reset(s);
    s->mig_vel4 = 0;
    s->pname[0] = 0;
    for (int i = 0; i < MP_COUNT; i++) s->ovr[i] = NAN;      /* a new sound: no step holds a control */
    for (int i = 0; i < NMACROS; i++) s->mlock[i] = NAN;
    memset(s->macro, 0, sizeof s->macro);
    for (int i = 0; i < NMACROS; i++) macro_assign(s, i, MACRO_FACTORY[i]);
    for (int i = 0; i < MP_COUNT; i++) {
        if (i == MP_OVERSAMPLE || i == MP_PASSES) continue;   /* the engine's, not a sound's */
        pset(s, i, MOONO_PARAM_INFO[i].def);
    }
    pset(s, MP_FILTER, (float)FILTER_DEFAULT);                 /* a sound's: Grit unless it says */
}

/* A whole sound (a preset, a saved state) lands at once, as a step's value does: no 40 ms knob
 * glide from the last sound, which a note played straight away would hear as a zap (the filter
 * sweeping). Levels keep their short anti-click smoothing (moono_snap). */
static void snap_all(inst_t *s) { for (int id = 0; id < MP_COUNT; id++) push(s, id, 1); }

static void load_preset(inst_t *s, int i) {
    if (i < 0 || i >= NPRESETS) return;
    reset_to_defaults(s);
    s->state_ver = PRESET_VERSION;               /* presets: in the units they were voiced in */
    apply_pairs(s, PRESETS[i].state);
    s->preset = i;
    snap_all(s);
    if (s->fresh) dfam_kill(&s->df);
}

/* ---- API ---------------------------------------------------------------------------------- */

static void *v2_create(const char *module_dir, const char *json_defaults) {
    (void)module_dir; (void)json_defaults;
    inst_t *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->kill_g = 1.0f; s->fresh = 1;
    moono_init(&s->m, (float)MOVE_SAMPLE_RATE, 0x6d6f6f6eu);
    moono_delay_init(&s->dly, (float)MOVE_SAMPLE_RATE, 0x6d6f6f6eu);
    mglue_init(&s->glue, (float)MOVE_SAMPLE_RATE);
    dfam_init(&s->df, (float)MOVE_SAMPLE_RATE, 0x6466616du);
    moono_set(&s->m, MP_FILTER, FILTER_DEFAULT);
    moono_set(&s->m, MP_OVERSAMPLE, 2.0f);    /* 4x: Quality High (Normal, 2x, is the cheaper choice) */
    moono_set(&s->m, MP_PASSES, 0.0f);
    for (int i = 0; i < MP_COUNT; i++) { s->base[i] = moono_get(&s->m, i); s->ovr[i] = NAN; }
    s->vel = 0.0f;                              /* (before a note: full velocity, the sound as set) */
    for (int i = 0; i < NMACROS; i++) s->mlock[i] = NAN;
    for (int i = 0; i < NMACROS; i++) macro_assign(s, i, MACRO_FACTORY[i]);
    build_contracts(s);
    return s;
}

static void v2_destroy(void *p) { free(p); }

/* ---- MIDI CC: the shared map (dsp/moono_cc.c); macros 41-48 are the slot plugin's own -------- */
#define CC_MACRO1 41

static int cc_in(inst_t *s, int cc, int v) {
    if (cc >= CC_MACRO1 && cc < CC_MACRO1 + NMACROS) {   /* a macro's knob: Delta 64 = centre */
        int i = cc - CC_MACRO1;
        float f = s->macro[i].mode == MACRO_DELTA ? (v <= 64 ? (v - 64) * 5.0f / 64.0f : (v - 64) * 5.0f / 63.0f) : v * 10.0f / 127.0f;
        macro_turn(s, i, f, 1);
        return 1;
    }
    const moono_cc_t *c = moono_cc_find(cc);
    if (!c) return 0;
    pset(s, c->id, moono_cc_value(c, v));
    return 1;
}

static void v2_midi(void *p, const uint8_t *msg, int len, int source) {
    inst_t *s = p;
    if (!s || len < 1 || source == MOVE_MIDI_SOURCE_TOUCH) return;
    uint8_t st = msg[0] & 0xF0;
    if (st == 0x90 && len >= 3 && msg[2]) s->killed = 0;   /* (a kill lasts until the next note) */
    if (s->engine) {                                     /* the DFAM: a key plays its voice at that note's pitch */
        /* Bongo's patch bay sources from MIDI: pressure (channel or a pad's) and the mod wheel (CC 1) */
        if (st == 0x90 && len >= 3 && msg[2]) s->fresh = 0;   /* (a note: no longer just made) */
        if (st == 0xD0 && len >= 2) { dfam_pressure(&s->df, (msg[1] & 0x7F) / 127.0f); return; }
        if (st == 0xA0 && len >= 3) { dfam_pressure(&s->df, (msg[2] & 0x7F) / 127.0f); return; }
        if (st == 0xB0 && len >= 3 && msg[1] == 1) { dfam_wheel(&s->df, (msg[2] & 0x7F) / 127.0f); return; }
        if (s->df.keys) {                                /* Bongo, MEL: mono, the last key down sounds; letting it go, back to the one before (legato) */
            const int nt = len >= 2 ? msg[1] & 0x7F : 0;
            if (st == 0xB0 && len >= 3 && (msg[1] == 123 || msg[1] == 120)) { s->nheld = 0; dfam_key_off(&s->df); return; }
            if (st != 0x80 && st != 0x90) return;
            for (int i = 0; i < s->nheld; i++) if (s->held[i] == nt) { memmove(s->held + i, s->held + i + 1, (size_t)(s->nheld - i - 1)); s->nheld--; break; }
            if (st == 0x90 && len >= 3 && msg[2]) {
                if (s->nheld == 16) { memmove(s->held, s->held + 1, 15); s->nheld--; }
                s->held[s->nheld++] = (uint8_t)nt;
                dfam_key(&s->df, dfam_keys_pitch(&s->df, nt), (msg[2] & 0x7F) / 127.0f);
            } else if (s->nheld) dfam_key_to(&s->df, dfam_keys_pitch(&s->df, s->held[s->nheld - 1]));
            else dfam_key_off(&s->df);
            return;
        }
        if (st == 0x90 && len >= 3 && msg[2]) dfam_key(&s->df, dfam_note_pitch(&s->df, msg[1] & 0x7F), (msg[2] & 0x7F) / 127.0f);
        else if (st == 0x80 || (st == 0x90 && len >= 3)) dfam_key_off(&s->df);   /* (West, Sustained: the hold starts) */
        return;
    }
    switch (st) {
    case 0x90:
        if (len >= 3 && msg[2]) {
            /* VEL>, KEY>: this note's push, landed at once. VEL>: full velocity = the sound as set, softer
             * notes away from it (as VELF / VELA; was from velocity 0, so most of it pushed every note).
             * KEY>: as a Minimoog's keyboard, from C1 (MIDI 36) up, none below; the whole range 2 octaves up */
            s->vel = (msg[2] & 0x7F) / 127.0f - 1.0f;
            int kn = (msg[1] & 0x7F) - 36;
            s->key = (kn > 0 ? kn : 0) / 24.0f;
            for (int i = 0; i < NMACROS; i++)
                if (s->macro[i].mode == MACRO_VEL || s->macro[i].mode == MACRO_KEY) { macros_apply_at(s, 1); break; }
            moono_note_on(&s->m, msg[1] & 0x7F, msg[2] & 0x7F);
        } else if (len >= 3) moono_note_off(&s->m, msg[1] & 0x7F);
        break;
    case 0x80:
        if (len >= 2) moono_note_off(&s->m, msg[1] & 0x7F);
        break;
    case 0xE0:
        if (len >= 3) moono_bend(&s->m, (float)((((int)msg[2] << 7) | msg[1]) - 8192) / 8192.0f * 2.0f);
        break;
    case 0xB0:
        if (len >= 3 && (msg[1] == 120 || msg[1] == 123)) moono_all_notes_off(&s->m);
        else if (len >= 3 && msg[1] == 1) moono_modwheel(&s->m, (msg[2] & 0x7F) / 127.0f);
        else if (len >= 3 && source != MOVE_MIDI_SOURCE_INTERNAL) cc_in(s, msg[1] & 0x7F, msg[2] & 0x7F);   /* not Move's own knobs */
        break;
    case 0xD0:   /* channel pressure */
        if (len >= 2) moono_pressure(&s->m, (msg[1] & 0x7F) / 127.0f);
        break;
    case 0xA0:   /* per-pad pressure: only the pad that is sounding counts */
        if (len >= 3 && (msg[1] & 0x7F) == moono_sounding_note(&s->m)) moono_pressure(&s->m, (msg[2] & 0x7F) / 127.0f);
        break;
    }
}

static int enum_label_index(const char *opts, const char *val) {
    int i = 0;
    size_t n = strlen(val);
    for (const char *c = opts;; i++) {
        const char *e = strchr(c, ',');
        size_t len = e ? (size_t)(e - c) : strlen(c);
        if (len == n && !strncmp(c, val, n)) return i;
        if (!e) return -1;
        c = e + 1;
    }
}

static void v2_set(void *p, const char *key, const char *val) {
    if (p && key && !strcmp(key, "kill")) {               /* Shift + Sample: notes off, the voice and its delay silent (a few ms), until a note */
        inst_t *k = p; k->killed = 1; moono_delay_kill(&k->dly);
        if (k->engine) { k->nheld = 0; dfam_kill(&k->df); } else moono_all_notes_off(&k->m);
        return;
    }
    inst_t *s = p;
    if (!s || !key || !val) return;
    if (!strcmp(key, "state")) {
        const int was = s->engine; s->in_state = 1;
        reset_to_defaults(s);
        s->state_ver = 1;                        /* "moono=N" at its start says otherwise */
        pset(s, MP_FILTER, (float)FILTER_PAIR);  /* (an old sound: Clean) */
        pset(s, MP_BASS_COMP, 0.30f);            /* (a sound without it: from when it started at 3) */
        apply_pairs(s, val);
        if (s->engine && s->df.p[DF_WEST] > 0.5f && !strstr(val, "df_w_mkbd=")) {   /* (a Bongo saved before its Keyboard switches: from its Pitch To) */
            const int pm = (int)lroundf(s->df.p[DF_SEQ_PMOD]);
            s->df.p[DF_W_MKBD] = pm >= 1 ? 1.0f : 0.0f; s->df.p[DF_W_CKBD] = pm == 1 ? 1.0f : 0.0f;
        }
        s->state_ver = STATE_VERSION;
        snap_all(s);
        s->in_state = 0;
        if (s->engine && (s->fresh || !was)) dfam_kill(&s->df);   /* (the safety: just made, or switched to Bongo / Dromo) */
        return;
    }
    if (!strcmp(key, "preset")) { load_preset(s, atoi(val)); return; }
    if (df_set(s, key, val) || df_action(s, key, val)) return;
    if (macro_index(key) >= 0) { slot_assign(s, macro_index(key), val); return; }
    if (macro_v_index(key) >= 0) {
        char *e;
        float f = strtof(val, &e);
        if (!strcmp(val, "default")) f = 0.0f;           /* Delete + touch: centre, or 0 */
        else if (e == val) return;
        s->mlock[macro_v_index(key)] = NAN;              /* the knob turned: it, not a step, until the next */
        macro_turn(s, macro_v_index(key), f, 1);
        return;
    }
    const panel_t *pp = panel_find(key);
    if (!pp || pp->kind == K_READOUT) return;
    s->ovr[pp->id] = NAN;                                /* the knob turned: it, not a step, until the next */
    if (!strcmp(val, "default")) {                       /* Delete + touch on Moono's screen */
        if (pp->kind == K_QUALITY) pset(s, MP_OVERSAMPLE, 2.0f);
        else if (pp->kind == K_FILTER) pset(s, MP_FILTER, (float)FILTER_DEFAULT);
        else pset(s, pp->id, MOONO_PARAM_INFO[pp->id].def);
        return;
    }
    char *end;
    float f = strtof(val, &end);
    int numeric = end != val && isfinite(f);
    switch (pp->kind) {
    case K_DIAL: case K_BIPOLAR: case K_SEMIS: if (numeric) set_panel(s, pp, f); break;
    case K_ENUM: {
        int i = enum_label_index(MOONO_PARAM_INFO[pp->id].opts, val);   /* a label: the engine's index */
        if (i < 0 && numeric) i = moono_wave_to_engine(pp->id, (int)(f + 0.5f));   /* a number: the knob's position */
        if (i >= 0) pset(s, pp->id, (float)i);
        break;
    }
    case K_QUALITY: {
        int i = !strcmp(val, "High") ? 1 : !strcmp(val, "Normal") ? 0 : numeric ? (int)(f + 0.5f) : -1;
        if (i >= 0) pset(s, MP_OVERSAMPLE, i >= 1 ? 2.0f : 1.0f);
        break;
    }
    case K_FILTER: {
        int i = !strcmp(val, FILTER_OPTS[1]) ? 1 : !strcmp(val, FILTER_OPTS[0]) ? 0 : numeric ? (int)(f + 0.5f) : -1;
        if (i >= 0) pset(s, MP_FILTER, i >= 1 ? (float)FILTER_STAGES : (float)FILTER_PAIR);
        break;
    }
    }
}

/* a control to a value in panel units */
static void set_panel(inst_t *s, const panel_t *pp, float f) {
    if (!pp || pp->kind == K_READOUT || !isfinite(f)) return;
    s->ovr[pp->id] = NAN;
    pset(s, pp->id, panel_to_engine(pp, f));
}

static int put(char *buf, int n, const char *src, int len) {
    if (len >= n) return -1;
    memcpy(buf, src, (size_t)len + 1);
    return len;
}

static int v2_get(void *p, const char *key, char *buf, int n) {
    inst_t *s = p;
    if (!s || !key || !buf || n < 2) return -1;
    if (!strcmp(key, "chain_params")) return put(buf, n, s->chain_params, s->chain_len);
    /* No ui_hierarchy: Schwung then loads Moono's own screen (ui_chain.js). The same pages are
     * served as ui_pages for control surfaces (E16, EC4). */
    if (!strcmp(key, "ui_hierarchy")) return -1;
    if (!strcmp(key, "ui_pages")) return put(buf, n, s->hierarchy, s->hier_len);
    if (macro_index(key) >= 0) { int w = macro_format(s, macro_index(key), buf, n); return w < n ? w : -1; }
    if (macro_v_index(key) >= 0) {                     /* (a step's value while one holds it) */
        int i = macro_v_index(key);
        return snprintf(buf, (size_t)n, "%.3f", isnan(s->mlock[i]) ? s->macro[i].val : s->mlock[i]);
    }
    if (!strcmp(key, "preset_names")) {
        int w = 0;
        for (int i = 0; i < NPRESETS && w < n; i++) w += snprintf(buf + w, (size_t)(n - w), "%s%s", i ? "|" : "", PRESETS[i].name);
        return w < n ? w : -1;
    }
    if (!strcmp(key, "module_id")) return snprintf(buf, (size_t)n, "%s", MODULE_ID);
    if (!strcmp(key, "preset")) return snprintf(buf, (size_t)n, "%d", s->preset);
    if (!strcmp(key, "preset_count")) return snprintf(buf, (size_t)n, "%d", NPRESETS);
    if (!strcmp(key, "preset_name")) return snprintf(buf, (size_t)n, "%s", s->pname[0] ? s->pname : PRESETS[s->preset].name);
    if (!strcmp(key, "cc_map")) {   /* [[cc,"key"],...]: the MIDI CC each control answers */
        int w = snprintf(buf, (size_t)n, "[");
        for (int i = 0; i < MOONO_NCCS && w < n; i++) w += snprintf(buf + w, (size_t)(n - w), "%s[%d,\"%s\"]", i ? "," : "", MOONO_CCS[i].cc, MOONO_CCS[i].key);
        if (w < n) w += snprintf(buf + w, (size_t)(n - w), "]");
        return w;
    }
    if (!strcmp(key, "lfo_value")) return snprintf(buf, (size_t)n, "%.3f", moono_lfo_value(&s->m));   /* the RATE ring */
    if (!strcmp(key, "cpu_peak")) return snprintf(buf, (size_t)n, "%.1f", s->cpu_peak_pct);
    { int w = df_get(s, key, buf, n); if (w != -2) return w; }
    if (!strcmp(key, "state")) {
        int w = snprintf(buf, (size_t)n, "moono=%d;preset=%d", STATE_VERSION, s->preset);
        if (s->pname[0] && w < n) w += snprintf(buf + w, (size_t)(n - w), ";pname=%s", s->pname);
        for (int i = 0; i < MP_COUNT && w < n; i++) {
            if (i == MP_PASSES) continue;
            w += snprintf(buf + w, (size_t)(n - w), ";%s=%.6g", MOONO_PARAM_INFO[i].key, pget(s, i));
        }
        for (int i = 0; i < NMACROS && w < n; i++) {   /* (after the controls: an absolute macro's knob doesn't rewrite them) */
            w += snprintf(buf + w, (size_t)(n - w), ";macro%d=", i + 1);
            if (w < n) w += macro_format(s, i, buf + w, n - w);
            if (w < n) w += snprintf(buf + w, (size_t)(n - w), ";macro%d_v=%.4g", i + 1, s->macro[i].val);
        }
        if (s->engine && w < n) w += df_state(s, buf + w, n - w);   /* the DFAM's voice, steps and cables */
        return w < n ? w : -1;
    }
    /* "live:<key>": what the engine plays, the delta macros included (the plain key: as set) */
    int live = !strncmp(key, "live:", 5);
    const panel_t *pp = panel_find(live ? key + 5 : key);
    if (!pp) return -1;
#define PV(id) (live ? moono_get(&s->m, (id)) : pview(s, (id)))
    switch (pp->kind) {
    case K_DIAL:    return snprintf(buf, (size_t)n, "%.3f", PV(pp->id) * 10.0f);
    case K_BIPOLAR: return snprintf(buf, (size_t)n, "%.3f", (PV(pp->id) - 0.5f) * 10.0f);
    case K_SEMIS:   return snprintf(buf, (size_t)n, "%.3f", (PV(pp->id) - 0.5f) * 48.0f);
    case K_ENUM:    return snprintf(buf, (size_t)n, "%d", moono_wave_to_panel(pp->id, (int)PV(pp->id)));
    case K_QUALITY: return snprintf(buf, (size_t)n, "%d", PV(MP_OVERSAMPLE) >= 1.5f ? 1 : 0);
    case K_FILTER:  return snprintf(buf, (size_t)n, "%d", PV(MP_FILTER) >= 1.5f ? 1 : 0);
    case K_READOUT: return snprintf(buf, (size_t)n, "%.1f", s->cpu_pct);
    }
#undef PV
    return -1;
}

static int v2_error(void *p, char *buf, int n) { (void)p; (void)buf; (void)n; return 0; }

static inline double now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);   /* vDSO on aarch64 Linux: no syscall */
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static void v2_render(void *p, int16_t *out, int frames) {
    inst_t *s = p;
    if (!s) { memset(out, 0, (size_t)frames * 4); return; }
    double t0 = now_us();
    if (g_host) {   /* the LFO's Sync: the tempo, and the beat while the transport runs */
        float bpm = g_host->get_bpm ? g_host->get_bpm() : 120.0f;
        double beat = g_host->get_beat_position ? g_host->get_beat_position() : -1.0;
        moono_tempo(&s->m, bpm, beat);
    }
    float send[MOVE_FRAMES_PER_BLOCK];                                   /* (the DFAM's: what goes into the delay: dfam_send) */
    float mono[MOVE_FRAMES_PER_BLOCK], L[MOVE_FRAMES_PER_BLOCK], R[MOVE_FRAMES_PER_BLOCK];
    for (int done = 0; done < frames;) {
        int k = frames - done > MOVE_FRAMES_PER_BLOCK ? MOVE_FRAMES_PER_BLOCK : frames - done;
        float q[MP_COUNT];                                               /* (LFO> on the delay) */
        if (s->engine) {                                                 /* the DFAM: the song's beat drives Sync / Locked */
            s->df.snd = send; dfam_send(&s->df, s->m.p[MP_DLY_MODE] >= 0.5f, s->m.p[MP_DLY_MIX]);
            float bpm = g_host && g_host->get_bpm ? g_host->get_bpm() : 120.0f;
            double beat = g_host && g_host->get_beat_position ? g_host->get_beat_position() : -1.0;
            dfam_process(&s->df, bpm, beat >= 0.0 ? beat + (double)done * bpm / 60.0 / MOVE_SAMPLE_RATE : 0.0, beat >= 0.0, mono, k);
        } else moono_render(&s->m, mono, k);
        const float *fx = moono_fx_params(&s->m, q);
        if (!s->engine || s->df.p[DF_WEST] >= 0.5f)
            mglue_process(&s->glue, fx[MP_COMP], s->engine ? 0.0f : fx[MP_COLR], fx[MP_COMP_REL], mono, k);      /* COMP, COLR (not Bongo's), REL */
        moono_delay_process(&s->dly, fx, s->m.bpm, mono, s->engine ? send : NULL, L, R, k);       /* stereo from here */
        const float kt = s->killed ? 0.0f : 1.0f;
        for (int i = 0; i < k; i++) {
            s->kill_g += (kt - s->kill_g) * 0.007f;                     /* (~3 ms: no click) */
            float vl = L[i] * s->kill_g * 32767.0f, vr = R[i] * s->kill_g * 32767.0f;
            out[2 * (done + i)] = vl > 32767.0f ? 32767 : vl < -32768.0f ? -32768 : (int16_t)vl;
            out[2 * (done + i) + 1] = vr > 32767.0f ? 32767 : vr < -32768.0f ? -32768 : (int16_t)vr;
        }
        done += k;
    }
    double dt = now_us() - t0;
    double budget = 1e6 * frames / MOVE_SAMPLE_RATE;
    float pct = (float)(100.0 * dt / budget);
    if (pct > s->peak_window) s->peak_window = pct;
    s->acc_us += dt;
    s->block_us += budget;
    if (++s->acc_n >= 344) {   /* about a second */
        s->cpu_pct = (float)(100.0 * s->acc_us / s->block_us);
        s->cpu_peak_pct = s->peak_window;
        s->acc_us = s->block_us = 0;
        s->acc_n = 0;
        s->peak_window = 0;
    }
}

static plugin_api_v2_t api = {
    .api_version = MOVE_PLUGIN_API_VERSION_2,
    .create_instance = v2_create,
    .destroy_instance = v2_destroy,
    .on_midi = v2_midi,
    .set_param = v2_set,
    .get_param = v2_get,
    .get_error = v2_error,
    .render_block = v2_render,
};

__attribute__((visibility("default")))
plugin_api_v2_t *move_plugin_init_v2(const host_api_v1_t *host) { g_host = host; return &api; }
