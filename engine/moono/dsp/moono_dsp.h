/* moono: an analog-style mono synth voice. Plain C11, no allocation, no I/O, no locks:
 * every function here is safe on a realtime audio thread. One moono_t is one instrument. */
#ifndef MOONO_DSP_H
#define MOONO_DSP_H

#include <stdint.h>
#include "params.h"

#define MOONO_CTRL     8     /* base-rate samples per control tick (cutoff, pitch, smoothing) */
#define MOONO_MAX_OS   4
#define MOONO_STACK    16    /* held notes remembered for last-note priority */
#define MOONO_HB_MAXJ  16    /* halfband: up to 16 nonzero coefficients per side (63 taps) */

typedef struct {
    float h[MOONO_HB_MAXJ];
    int   J, L;              /* nonzero pairs; taps = 4J-1 */
    int   pos;
    float buf[2 * (4 * MOONO_HB_MAXJ)];
} moono_hb_t;

typedef struct {
    int   stage;             /* 0 idle, 1 attack, 2 decay/sustain, 3 release, 4 reset (fast drop, then attack) */
    float v;
    float ca, cd, cr, sus;   /* per-sample coefficients */
    float aim;               /* the attack's target, re the peak */
    float u[3];              /* the capacitor's absorbed charge, three branches */
    float ab[3], ab_c[3], ab_u[3];
    float cdump;             /* the reset's drop to zero, ~2 ms */
    float dshape;            /* decay shape: how much faster it falls near the peak (0..12) */
    int   loop;              /* Loop (Sub 37 style): held, once the decay has reached the sustain level, attack again */
    float under, fall;       /* falling to silence, how far under it it aims (0: never quite there), and the rate that keeps its half-way time */
} moono_env_t;

typedef struct {
    float v, target, coef;   /* one wandering value (pitch drift) */
    int   countdown;
} moono_drift_t;

typedef struct {
    /* parameters, raw and smoothed */
    float p[MP_COUNT];
    float s_cut, s_emph, s_contour, s_drive, s_tune, s_pw, s_pw2, s_bc, s_level;
    float s_l1, s_l2, s_lsub, s_lnoise;
    float smooth_a;
    float k_cut, k_emph, k_contour, k_drive;   /* first stage of the knob glide (two-pole) */
    float smooth_k;                            /* its coefficient: knob detents arrive 25-150 ms apart */

    float sr;                /* base rate, 44.1 kHz on Move */
    int   os;                /* oversampling factor in use */
    float fs;                /* sr * os */

    /* voice */
    uint8_t stack[MOONO_STACK];
    int   nstack;
    int   gate;
    float vel;
    float vel_s, vel_g, vel_c, vel_cs; int vel_snap;   /* velocity glided (~2 ms) when a note lands on one still sounding */
    float pitch, pitch_target, glide_coef;   /* MIDI note numbers, fractional (Osc 1's; Mono: both) */
    /* Duo / Para: Osc 2's own note; Para: each oscillator's note (-1: released, fading), when it
     * took it (the oldest is the one a third note takes), its gate's gain; the keytracked note */
    float pitch2, pitch2_target;
    int   n1, n2;
    uint32_t age1, age2, nage;
    float g1, g2, g_att;
    float kt_note;
    float bend;                               /* semitones */

    /* modulation */
    float lfo_ph, lfo_sh;                     /* phase 0..1; the S&H's held value */
    float lfo_out, lfo_hold;                  /* its last value; Hold's frozen value */
    int   lfo_run;                            /* One / Half: still running */
    float bpm;                                /* the host's tempo */
    double beat;                              /* beats since transport start, < 0 = stopped */
    uint32_t lfo_rng;                         /* its own, so the drift is the same with or without it */
    uint32_t fm_rng;                          /* filter FM's noise: its own too */
    float lfo_fade;                           /* 0..1, the LFO Fade's level since the last trigger */
    /* audio rate (free, above LFO_FAST_HZ): the LFO runs per sample, on pitch and cutoff directly */
    int   lfo_fast;
    float lfo_inc;                            /* phase per base-rate sample */
    float fm_p, fm_f;                         /* octaves of pitch / cutoff at full LFO */
    float fc_base, g_base;                    /* the tick's cutoff without the LFO, and its tan */
    /* LFO> / MOD>: what they pushed this tick (taken back after it), and LFO> per sample at audio rate */
    float *mod_ptr[2], mod_d[2];
    int   lmod_id;                            /* LFO>'s control when it runs per sample (PW / Level), else -1 */
    float lmod_amt;
    /* LFO> on a control read outside the tick's push (Age: read before the LFO; the delay: after
     * the engine): its offset, engine units, kept until the next tick */
    int   lout_id;                            /* MP_AGE / MP_DLY_TIME / MP_DLY_FDBK / MP_DLY_SPACE, else -1 */
    float lout_d;
    float press, s_press;                     /* pad pressure 0..1: as received, smoothed */
    float wheel, s_wheel;                     /* mod wheel 0..1: as received, smoothed */
    float smooth_m;                           /* their smoothing (aftertouch arrives in 7-bit steps) */

    moono_env_t fenv, aenv;
    moono_drift_t drift[3];                   /* osc1, osc2, filter */
    float tol[4];                             /* ladder stage mismatch, -1..1 */
    float osc2_trim;                          /* fixed mistuning of osc2, -1..1 */
    float note_rnd[3];                        /* Age: this note's own offsets (osc 1, osc 2, cutoff), -1..1 */

    /* oscillators (free-running, oversampled rate) */
    float ph1, ph2, inc1, inc2;
    float o2_prev, o2_res;                    /* Osc 2 with Sync: its last naive sample, the BLEP owed to it */
    float lo_ph;                              /* Osc 2 in Lo: its phase */
    float pk[3];                              /* pink noise: Kellet's three poles */
    float pk_hx, pk_hy;                       /* and its 30 Hz high-pass */
    float nz;                                 /* the noise source's sample, at the base rate */
    float sub, sub2;                          /* sub flip-flops: an octave down, two octaves down */
    uint32_t rng;
    float noise_lp;
    float fm_nz;                              /* filter FM's noise: white, coloured by its one-pole */

    /* ladder */
    float G[4], dG[4];                         /* per-stage coefficient, ramped per OS sample */
    float k, dk;
    float st[4];                               /* stage states */
    float y_est[5];                            /* last solve: input pair and four stages */

    /* output */
    moono_hb_t hb[2];
    float dc_x, dc_y, dc_a;
    float ac_x, ac_y, ac_a;      /* the oscillators' coupling into the ladder (AC_HZ) */
    float sq_x, sq_y, sq_a, sq_c, sq_e[6];   /* the squares' own (SQ_HZ), and their edges (SQ_TOP_HZ) */

    float outq[MOONO_CTRL];
    int   outq_n, outq_pos;
} moono_t;

void  moono_init(moono_t *m, float sample_rate, uint32_t seed);
void  moono_set(moono_t *m, int id, float value);
/* As moono_set, but at once (a sequencer step's value): no 40 ms knob glide, only the filter's own
 * per-sample interpolation over one control tick (under 1 ms), so it lands but doesn't click.
 * Levels keep their short 6 ms smoothing (an amplitude jump would click). */
void  moono_snap(moono_t *m, int id, float value);
float moono_get(const moono_t *m, int id);
void  moono_note_on(moono_t *m, int note, int velocity);
void  moono_note_off(moono_t *m, int note);
void  moono_all_notes_off(moono_t *m);
void  moono_bend(moono_t *m, float semitones);
void  moono_pressure(moono_t *m, float v);      /* pad pressure 0..1 */
void  moono_modwheel(moono_t *m, float v);      /* mod wheel 0..1 */
int   moono_sounding_note(const moono_t *m);    /* the note being played, or -1 */
void  moono_render(moono_t *m, float *out, int frames);   /* mono, overwrites */
/* the parameters the delay should use after moono_render: m->p with LFO> on Delay Time / Feedback / L:R
 * applied (into q, MP_COUNT long); returns q */
const float *moono_fx_params(const moono_t *m, float *q);
/* the host's tempo and transport, once a block before moono_render: beat < 0 when stopped */
void  moono_tempo(moono_t *m, float bpm, double beat);
/* the ladder's loop gain for Resonance e (0..1; it self-oscillates past 4). As it was (4.6 e) up to 8;
 * 8..9.5 the singing range; the last half
 * step self-oscillates (was everything past 8.7). State 8 moves older sounds' Resonance to match. */
static inline float moono_res_k(float e) {
    if (e <= 0.8f) return e * 4.6f;
    if (e <= 0.95f) return 3.68f + (e - 0.8f) * (0.32f / 0.15f);
    return 4.0f + (e - 0.95f) * (0.6f / 0.05f);
}
static inline float moono_res_from_k(float k) {         /* its inverse (k 0..4.6 -> e 0..1) */
    if (k <= 3.68f) return k / 4.6f;
    if (k <= 4.0f) return 0.8f + (k - 3.68f) * (0.15f / 0.32f);
    return k >= 4.6f ? 1.0f : 0.95f + (k - 4.0f) * (0.05f / 0.6f);
}
float moono_lfo_value(const moono_t *m);       /* the LFO now, -1..1 (for a pulsing knob ring) */

/* helpers for hosts: set by key, with a number or an option label; returns 0 if unknown */
int   moono_param_index(const char *key);
int   moono_set_by_key(moono_t *m, const char *key, const char *value);

#endif
