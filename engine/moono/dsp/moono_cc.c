#include "moono_cc.h"

#include <math.h>

const moono_cc_t MOONO_CCS[] = {
    {  14, "cutoff", MP_CUTOFF, MOONO_CC_DIAL },
    {  15, "emphasis", MP_EMPHASIS, MOONO_CC_DIAL },
    {  16, "contour", MP_CONTOUR, MOONO_CC_DIAL },
    {  17, "glide", MP_GLIDE, MOONO_CC_DIAL },
    {  18, "osc2_tune", MP_OSC2_TUNE, MOONO_CC_SEMIS },
    {  19, "sub_lvl", MP_SUB_LVL, MOONO_CC_DIAL },
    {  20, "drive", MP_DRIVE, MOONO_CC_DIAL },
    {  21, "osc1_wave", MP_OSC1_WAVE, MOONO_CC_WAVE },
    {  22, "osc1_lvl", MP_OSC1_LVL, MOONO_CC_DIAL },
    {  23, "pw", MP_PW, MOONO_CC_DIAL },
    {   8, "pw2", MP_PW2, MOONO_CC_DIAL },
    {  24, "osc2_wave", MP_OSC2_WAVE, MOONO_CC_WAVE },
    {  25, "osc2_lvl", MP_OSC2_LVL, MOONO_CC_DIAL },
    {  26, "noise_lvl", MP_NOISE_LVL, MOONO_CC_DIAL },
    {  27, "a_attack", MP_A_ATTACK, MOONO_CC_DIAL },
    {  28, "a_decay", MP_A_DECAY, MOONO_CC_DIAL },
    {  29, "a_sustain", MP_A_SUSTAIN, MOONO_CC_DIAL },
    {  30, "a_release", MP_A_RELEASE, MOONO_CC_DIAL },
    {  31, "f_attack", MP_F_ATTACK, MOONO_CC_DIAL },
    {  79, "f_decay", MP_F_DECAY, MOONO_CC_DIAL },
    {  80, "f_sustain", MP_F_SUSTAIN, MOONO_CC_DIAL },
    {  81, "f_release", MP_F_RELEASE, MOONO_CC_DIAL },
    {  82, "lfo_wave", MP_LFO_WAVE, MOONO_CC_ENUM },
    {  83, "lfo_rate", MP_LFO_RATE, MOONO_CC_DIAL },
    {  84, "lfo_trig", MP_LFO_TRIG, MOONO_CC_ENUM },
    {  85, "lfo_fade", MP_LFO_FADE, MOONO_CC_BIPOLAR },
    /* (86 was Mod Ctrl, gone: unmapped, so an old sequence's CC 86 does nothing) */
    {  87, "lfo_pitch", MP_LFO_PITCH, MOONO_CC_DIAL },
    {  88, "lfo_filt", MP_LFO_FILT, MOONO_CC_DIAL },
    {  89, "vel_filt", MP_VEL_FILT, MOONO_CC_DIAL },
    {  90, "vel_amp", MP_VEL_AMP, MOONO_CC_DIAL },
    { 102, "press_filt", MP_PRESS_FILT, MOONO_CC_DIAL },
    { 103, "env_reset", MP_ENV_RESET, MOONO_CC_ENUM },
    { 104, "age", MP_AGE, MOONO_CC_DIAL },
    { 105, "level", MP_LEVEL, MOONO_CC_DIAL },
    { 106, "quality", MP_OVERSAMPLE, MOONO_CC_QUALITY },
    {  54, "filter", MP_FILTER, MOONO_CC_FILTER },          /* Clean (Pair) / Grit (Stages) */
    {  55, "osc2_ffm", MP_OSC2_FFM, MOONO_CC_DIAL },
    {  56, "ffm_src", MP_FFM_SRC, MOONO_CC_ENUM },
    {  57, "ffm_ncol", MP_FFM_NCOL, MOONO_CC_DIAL },
    {  58, "comp", MP_COMP, MOONO_CC_DIAL },                /* the FX page's glue (59 was COLR, gone 2026-12-19) */
    {  60, "prio", MP_PRIO, MOONO_CC_ENUM },                /* Note Priority: Last / Low / High */
    {  61, "a_loop", MP_A_LOOP, MOONO_CC_ENUM },
    {  62, "f_loop", MP_F_LOOP, MOONO_CC_ENUM },
    {  63, "comp_rel", MP_COMP_REL, MOONO_CC_DIAL },
    { 107, "keytrack", MP_KEYTRACK, MOONO_CC_DIAL },
    { 108, "bass_comp", MP_BASS_COMP, MOONO_CC_DIAL },
    { 109, "legato", MP_LEGATO, MOONO_CC_ENUM },
    { 110, "a_dshape", MP_A_DSHAPE, MOONO_CC_DIAL },
    { 111, "f_dshape", MP_F_DSHAPE, MOONO_CC_DIAL },
    { 112, "sub_wave", MP_SUB_WAVE, MOONO_CC_ENUM },
    { 113, "lfo_sync", MP_LFO_SYNC, MOONO_CC_ENUM },
    { 114, "osc_sync", MP_OSC_SYNC, MOONO_CC_ENUM },
    { 115, "osc2_lo", MP_OSC2_LO, MOONO_CC_ENUM },
    { 116, "noise_pink", MP_NOISE_PINK, MOONO_CC_ENUM },
    { 117, "f_reset", MP_F_RESET, MOONO_CC_ENUM },
    { 118, "lfo_pol", MP_LFO_POL, MOONO_CC_ENUM },
    { 119, "f_invert", MP_F_INVERT, MOONO_CC_ENUM },
    {   9, "pitch", MP_PITCH, MOONO_CC_SEMIS },             /* (120 and 123 are all-notes-off) */
    /* the delay: CCs nothing else here uses (not 96-101: data entry, NRPN, RPN) */
    {  12, "dly_time", MP_DLY_TIME, MOONO_CC_DIAL },
    {  13, "dly_fdbk", MP_DLY_FDBK, MOONO_CC_DIAL },
    {  91, "dly_mix", MP_DLY_MIX, MOONO_CC_DIAL },
    {  92, "dly_tone", MP_DLY_TONE, MOONO_CC_BIPOLAR },
    {  93, "dly_space", MP_DLY_SPACE, MOONO_CC_BIPOLAR },
    {  94, "dly_sync", MP_DLY_SYNC, MOONO_CC_ENUM },
    {  95, "dly_ping", MP_DLY_PING, MOONO_CC_ENUM },
    {   3, "dly_mode", MP_DLY_MODE, MOONO_CC_ENUM },
    {  35, "dly_type", MP_DLY_TYPE, MOONO_CC_ENUM },        /* Clean / Dub */
    {  36, "spr_mix", MP_SPR_MIX, MOONO_CC_DIAL },
    {  37, "spr_type", MP_SPR_TYPE, MOONO_CC_ENUM },        /* BIG / SML */
    {  96, "osc_reset", MP_OSC_RESET, MOONO_CC_ENUM },
    {  97, "voice",     MP_VOICE,     MOONO_CC_ENUM },
    /* LFO> / MOD> (49-53: free, and clear of what Move reserves: 64-78 are its knobs and pedals) */
    {  49, "lfo_amt",   MP_LFO_AMT,   MOONO_CC_BIPOLAR },
    {  50, "lfo_dest",  MP_LFO_DEST,  MOONO_CC_ENUM },
    {  51, "mod_amt",   MP_MOD_AMT,   MOONO_CC_BIPOLAR },
    {  52, "mod_dest",  MP_MOD_DEST,  MOONO_CC_ENUM },
    {  53, "mod_src",   MP_MOD_SRC,   MOONO_CC_ENUM },
};
const int MOONO_NCCS = (int)(sizeof MOONO_CCS / sizeof MOONO_CCS[0]);

const moono_cc_t *moono_cc_find(int cc) {
    for (int i = 0; i < MOONO_NCCS; i++) if (MOONO_CCS[i].cc == cc) return &MOONO_CCS[i];
    return 0;
}

float moono_cc_value(const moono_cc_t *c, int v) {
    v = v < 0 ? 0 : v > 127 ? 127 : v;
    switch (c->kind) {
    case MOONO_CC_BIPOLAR: return v <= 64 ? v / 128.0f : 0.5f + (v - 64) / 126.0f;
    case MOONO_CC_SEMIS: {                                    /* whole semitones, 64 = unison */
        int st = (int)lrintf((v - 64) * 24.0f / 63.0f);
        st = st < -24 ? -24 : st > 24 ? 24 : st;
        return st / 48.0f + 0.5f;
    }
    case MOONO_CC_ENUM: {
        int n = 1;
        for (const char *o = MOONO_PARAM_INFO[c->id].opts; *o; o++) n += *o == ',';
        return (float)(v * n / 128);
    }
    case MOONO_CC_QUALITY: return v >= 64 ? 2.0f : 1.0f;      /* Normal 2x, High 4x */
    case MOONO_CC_WAVE: {                                     /* in the knob's order */
        int n = 1; moono_wave_order(c->id, &n);
        return (float)moono_wave_to_engine(c->id, v * n / 128);
    }
    case MOONO_CC_FILTER:  return v >= 64 ? (float)FILTER_STAGES : (float)FILTER_PAIR;   /* Clean, Grit */
    default: return v / 127.0f;
    }
}

int moono_cc(moono_t *m, int cc, int v) {
    const moono_cc_t *c = moono_cc_find(cc);
    if (!c) return 0;
    moono_set(m, c->id, moono_cc_value(c, v));
    return 1;
}
