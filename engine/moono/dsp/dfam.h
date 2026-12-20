/*
 * The DFAM track's engine (moono/DFAM_PLAN.md): a percussion voice after the Moog DFAM's panel and
 * its two-row 8-step sequencer, with the patch bay. Its own engine beside Moono's (Moono's melodic
 * sound is untouched by it).
 *
 * The voice: two VCOs (triangle / square), a pitch envelope (VCO EG) to each, VCO 1 -> 2 FM, hard
 * sync, noise; a 4-pole ladder (low- or high-pass) with its decay envelope and VCF MOD (noise, or
 * what's patched); the VCA's envelope (attack fast / slow, decay) times the velocity. Run at twice
 * the sample rate and brought down through a 4-pole low-pass.
 *
 * The sequencer: 8 steps, a pitch and a velocity each, every step fires the envelopes (a muted
 * step, ours, is out of the sequence: the loop is the others). Its clock: Sync (seque's grid, as a DFAM clocked into ADV/CLOCK), Free
 * (its own analog clock, TEMPO knob and input) or Locked (ours: TEMPO stretches the steps as Free
 * would, and they fill a loop length, step 1 on the downbeat).
 *
 * The patch bay: 10 outputs, 17 inputs, one cable per jack, in volts as on the panel: envelopes,
 * velocity and triggers 0..5 V, the VCOs and the VCA +-5 V, pitch 1 V an octave. An input with
 * nothing in it plays the DFAM's normal (internal wiring).
 */
#ifndef DFAM_H
#define DFAM_H

#include <stdint.h>

enum {
    DF_VCO_DECAY, DF_VCO1_EG, DF_VCO1_FREQ, DF_VCO1_WAVE, DF_FM, DF_VCO2_EG, DF_VCO2_FREQ, DF_VCO2_WAVE,
    DF_SYNC, DF_SEQ_PMOD,                 /* hard sync off / on; the step's pitch to: off, VCO 1 & 2, VCO 2 */
    DF_VCO1_LVL, DF_NOISE_LVL, DF_VCO2_LVL,
    DF_CUTOFF, DF_RES, DF_VCF_EG, DF_VCF_DECAY, DF_VCF_MOD, DF_VCF_MODE,   /* mode: 0 low-pass, 1 high-pass */
    DF_VCA_ATTACK, DF_VCA_DECAY, DF_VOLUME,                                 /* attack: 0 fast, 1 slow */
    DF_TEMPO,                             /* Free: 0.25 .. 40 steps a second */
    DF_CLOCK, DF_DIV, DF_LOOP, DF_RANGE,  /* 0 Sync, 1 Free, 2 Locked; Sync's step (DFAM_DIVS); Locked's loop (DFAM_LOOPS); pitch knobs' spread, octaves 1..10, centred */
    DF_SWING,                             /* ours: Free's swing, the odd steps long: 0 = the host's feel, as Sync .. 1 = 75 % */
    DF_DRIVE,                             /* ours: after the filter, into a soft ceiling before the VCA: 1x .. 8x */
    /* ours: an LFO, a source in the patch bay. Wave: triangle, saw, square, sample & hold; rate free
     * (0.05 Hz .. 1 kHz, Moono's curve) or a division (DFAM_LFO_DIVS) of the song's beat; its amount, the volts it sends */
    DF_LFO_WAVE, DF_LFO_RATE, DF_LFO_SYNC, DF_LFO_AMT,
    DF_COUNT
};
#define DFAM_NDIVS 7                      /* 1/4, 1/8, 1/16, 1/32, 1/8T, 1/16T, 1/32T */
#define DFAM_NLOOPS 4                     /* 1, 2, 4, 8 beats */

#define DFAM_NLFODIVS 11                  /* 4 bars .. 1/32 (Moono's) */

/* (saved by number: new ones at the end) */
enum { DFO_VCA, DFO_VCA_EG, DFO_VCF_EG, DFO_VCO_EG, DFO_VCO1, DFO_VCO2, DFO_TRIG, DFO_VEL, DFO_PITCH, DFO_LFO, DFO_COUNT };
enum { DFI_TRIG, DFI_VCA_CV, DFI_VEL, DFI_VCA_DECAY, DFI_EXT, DFI_VCF_DECAY, DFI_NOISE, DFI_VCO_DECAY, DFI_VCF_MOD,
       DFI_VCO1_CV, DFI_FM, DFI_VCO2_CV, DFI_TEMPO, DFI_RUN, DFI_ADV,
       DFI_DRIVE, DFI_DLY, DFI_COUNT };       /* (ours: DRIVE, full at 5 V over its knob, and the delay's send: dfam_send) */

typedef struct {
    float sr, sr2;                        /* the host's rate; twice it, where the voice runs */
    float p[DF_COUNT];
    /* the sequencer */
    float pitch[8], vel[8];               /* the knobs, 0..1 */
    uint8_t mute[8];
    int   step;                           /* playing now */
    int   run, standalone;                /* RUN/STOP; Free running with the song stopped */
    int   was_playing;
    int64_t last_idx;                     /* Sync / Locked: the grid's last step */
    int   offset;                         /* Sync / Locked: ADVANCE and jumps, against the grid */
    int   lmask; int64_t lpass;           /* Locked: the steps in this pass of the loop (bits), and which pass */
    int   start, rot;                     /* the step the song starts on (the last pad tapped); as it was when the song started */
    double phase;                         /* Free: through the step */
    int64_t free_n;                       /* Free: steps since the start (a GROOVE's place) */
    int   trig_n;                         /* TRIGGER out: samples left high */
    int   key_on; float key_pitch, key_vel;   /* a key played: its pitch and velocity till the next step */
    /* Sync's feel, the host's (seque's swing or GROOVE, dfam_feel): swing 0.5 .. 0.75; a groove's
     * nudge (24ths of a 16th) and velocity (MIDI) per 16th, at its amount */
    float feel_swing, g_amt, gvel;
    int   g_on, g_len;
    int8_t g_nud[32], g_vel[32];
    /* the patch bay */
    int8_t dest[DFO_COUNT];               /* each output's input, or -1 */
    int8_t src[DFI_COUNT];                /* each input's output, or -1 */
    uint8_t high[DFI_COUNT];              /* edge inputs (TRIGGER, RUN/STOP, ADV/CLOCK): above 2.5 V */
    /* the voice */
    float ph1, ph2, out1, out2, out_vca;
    float e_vco, e_vcf, e_vca;
    int   eg_up[3];                                /* the VCO, VCF, VCA EGs rising */
    float eg_v[3];                                 /* each one's velocity, its last rise's: a soft hit leaves one still above it */
    float nz[4];                                   /* the noise's colour */
    float ac_x, ac_y;                              /* the mixer's coupling into the ladder: squares droop */
    float vel_hit;
    float vel_s;                                   /* a row patched into VELOCITY, eased (no jump in a ringing sound) */
    int   quiet;                                   /* dfam_kill: silent till the next hit */
    int   hush;                                    /* the track muted: its steps go by, no hits */
    uint8_t still;                  /* stopped (the song, dfam_kill): a cable into TRIGGER, ADV or RUN plays nothing until the song, RUN or a pad starts it again */
    uint32_t lfo_rng;
    float lfo_ph, lfo_sh, lfo;                     /* the LFO: its phase, the value held (S&H), what it gives, -1 .. 1 */
    int64_t lfo_cyc;                               /* synced: the beat's cycle it is in */
    float fb, fb_x, fb_y;                          /* VCA > EXT AUDIO, the feedback's own tap, its DC taken out */
    float drv_s, snd_s;                            /* DRIVE's and the send's cables, eased */
    int snd_on; float snd_k;                       /* the delay's mode (1: Send) and its MIX (dfam_send) */
    float *snd;                                    /* the host's: what goes into the delay, n samples (NULL: nobody asks) */
    float amp_s;                          /* the VCA's level, rounded (AMP_ROUND_S) */
    float st[4], y_est;
    uint32_t rng;
    float dc_x, dc_y;
    float lp[2][4], lpc[2][5];
} dfam_t;

/* what goes into the delay. Blend: all of it, or with a cable in DELAY SEND what that lets through;
 * Send: MIX, the cable over it, to twice full. Each block, before dfam_process */
static inline void dfam_send(dfam_t *d, int send, float mix) { d->snd_on = send; d->snd_k = mix; }
void dfam_init(dfam_t *d, float sample_rate, uint32_t seed);
void dfam_defaults(float *p);
/* a cable from output o to input i (-1: pull o's); one a jack: what was in either goes */
void dfam_patch(dfam_t *d, int o, int i);
void dfam_set_step(dfam_t *d, int k, float pitch, float vel);
void dfam_mute(dfam_t *d, int k, int on);
void dfam_advance(dfam_t *d, int dir);     /* ADVANCE (1) / back (-1): moves, silent */
void dfam_jump(dfam_t *d, int k);          /* there, and hit it */
void dfam_hush(dfam_t *d, int on);         /* the track's mute: silent at once, its place kept */
void dfam_tap(dfam_t *d, int k);           /* a step pad: there, hit it, and the song starts on it from now on */
void dfam_hit(dfam_t *d);                  /* the current step again (TRIGGER) */
void dfam_kill(dfam_t *d);                 /* stopped, and what rings cut (in ~5 ms): silent till a hit */
void dfam_runstop(dfam_t *d, int playing); /* RUN/STOP; with the song stopped, Free runs by itself */
void dfam_key(dfam_t *d, float pitch, float vel);   /* a key: the voice at that pitch (octaves over the VCOs' own) */
/* a MIDI note as dfam_key's pitch: that note's frequency, over the VCO the sequence moves (SEQ PITCH MOD) */
float dfam_note_pitch(const dfam_t *d, int note);
/* Sync's feel: seque's swing (50..75 %), or a GROOVE (on, amount 0..100, its length in 16ths and its
 * nudges / velocities per 16th) */
void dfam_feel(dfam_t *d, int swing_pct, int groove_on, int amount, int len, const int8_t *nud, const int8_t *vel);
/* bpm and the song's beat at the block's first sample; playing: the transport */
void dfam_process(dfam_t *d, float bpm, double beat, int playing, float *out, int n);

#endif
