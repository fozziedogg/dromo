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

    DF_WEST, DF_TIMBRE, DF_SYMMETRY, DF_FMAM, DF_LPG, DF_VACTROL,
    DF_WAVESHAPE, DF_WAVEMIX,
    DF_MODWAVE,
    DF_W_ATTACK, DF_W_SUSTAIN, DF_W_DECAY,
    DF_W_ENVMODE,

    DF_W_G2LVL, DF_W_G2CV, DF_W_G2MODE, DF_W_G2SRC, DF_W_G2VAC,
    DF_W_MRANGE,

    DF_W_PPER, DF_W_PTRIG, DF_W_PMODE, DF_W_PCV, DF_W_G1SRC, DF_W_G2CVSRC, DF_W_ETRIG,
    /* West: Quantize, each oscillator's: the pitch knob turns note to
     * note (the screen's doing: kept here with the patch, the engine doesn't read it) */
    DF_W_Q1, DF_W_Q2,                     /* (Bongo 2026-12-22: Q1 the one setting for Copy + a pitch knob, 0 Chromatic, 1 Scale; Q2 unused) */
    DF_W_GLIDE,
    DF_W_VG1, DF_W_VG2,                   /* Bongo: velocity into Gate 1 / Gate 2 (0: none, every note full; 1: a soft note's push that much less) */
    DF_W_MFINE, DF_W_CFINE,               /* Bongo: each oscillator's Fine: +-1 semitone, 0.5 none */

    DF_W_MPCV, DF_W_MMCV, DF_W_CPCV, DF_W_CTCV,
    /* Bongo's patch bay: 7 inputs (Mod Pitch, Modulation, Comp Pitch, Timbre, Gate 1, Gate 2, Period), two
     * cables each. Cable 1: its source (DF_W_S1*: Gate 1's DF_W_G1SRC, Gate 2's DF_W_G2CVSRC) and its amount (the knob's Shift:
     * DF_W_MPCV .. DF_VCF_EG, DF_W_G2CV, DF_W_PCV); cable 2: its source (DF_W_S2*, BS_OFF none) and amount (DF_W_A2*, bipolar) */
    DF_W_S1MP, DF_W_S1MM, DF_W_S1CP, DF_W_S1CT, DF_W_S1PP,
    DF_W_S2MP, DF_W_S2MM, DF_W_S2CP, DF_W_S2CT, DF_W_S2G1, DF_W_S2G2, DF_W_S2PP,
    DF_W_A2MP, DF_W_A2MM, DF_W_A2CP, DF_W_A2CT, DF_W_A2G1, DF_W_A2G2, DF_W_A2PP,
    DF_W_MKBD, DF_W_CKBD,
    DF_W_ST1, DF_W_ST2, DF_W_ST3, DF_W_ST4, DF_W_ST5,
    DF_W_SP1, DF_W_SP2, DF_W_SP3, DF_W_SP4, DF_W_SP5,   /*  each its Pulse switch 0 Off 1 On, what advances it 0 Clock 1 Pulser 2 Keys, stages used 0..2 = 3..5) */
    DF_W_SADV, DF_W_SLEN,
    DF_W_ROOT,                            /* (Bongo: the Pitch knob 0 Free, 1 Semi (semitones from A440), 2 Root (octaves of C:
                                           * a note plays its own pitch, C3 C3, A4 440 Hz)) */
    DF_W_SQNT, DF_W_SCALE,
    DF_W_SRST,
    DF_DW_BODY, DF_DW_ABSB,               /* (Dromo WEST, after the Strega's Time / Absorb (the 0-Coast's Multiply now wFLD's top half):
                                           * BODY a short delay tuned to the note, its loop darkened by ABSB) */
    DF_DWEST,                            /* (Bongo: STAGES on SYNC, Play: 0 from the song's place (stage 1 on its start), 1 on from where it stopped) */                /* (Bongo: STAGES into a pitch (mTUN, cTUN) quantized, 0 Off 1 Chromatic 2 Scale;
                                           * the song's scale, its notes a 12-bit mask over C..B (seque's, sent)) */
    DF_DW_MEG,
    DF_DW_LCV,                            /* (Dromo WEST's mEG: the fold's EG (wDEC's) into the FM amount, bipolar, 0.5 none: a bell's clang fading) */
    DF_COUNT
};
#define DFAM_NDIVS 7                      /* 1/4, 1/8, 1/16, 1/32, 1/8T, 1/16T, 1/32T */
#define DFAM_NLOOPS 4                     /* 1, 2, 4, 8 beats */

#define DFAM_NLFODIVS 11                  /* 4 bars .. 1/32 (Moono's) */

/* (saved by number: new ones at the end) */
enum { DFO_VCA, DFO_VCA_EG, DFO_VCF_EG, DFO_VCO_EG, DFO_VCO1, DFO_VCO2, DFO_TRIG, DFO_VEL, DFO_PITCH, DFO_LFO, DFO_COUNT };
enum { DFI_TRIG, DFI_VCA_CV, DFI_VEL, DFI_VCA_DECAY, DFI_EXT, DFI_VCF_DECAY, DFI_NOISE, DFI_VCO_DECAY, DFI_VCF_MOD,
       DFI_VCO1_CV, DFI_FM, DFI_VCO2_CV, DFI_TEMPO, DFI_RUN, DFI_ADV,
       DFI_DRIVE, DFI_DLY, DFI_TIMBRE, DFI_MEG, DFI_BODY, DFI_LPG, DFI_COUNT };   /* (TIMBRE: West's fold, 5 V the whole knob) */       /* (ours: DRIVE, full at 5 V over its knob, and the delay's send: dfam_send) */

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
    int   keys;                         /* Bongo, Type MEL: seque's notes play it; its own steps never run */
    float key_gl;                       /* the keys' pitch, glided */
    float press, wheel, press_s, wheel_s, b_rnd, b_rnd4[4], stg_v;
    uint32_t b_rng; int stg, stg_key, pu_fired; double stg_ph; int64_t stg_cyc;   /* (STAGES: its stage, its voltage smoothed, a key / Pulser to advance it, Clock's phase) */
      /* Bongo's sources: pad pressure and the wheel (0..1, as sent; smoothed), RANDOM (a new value each hit) */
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
    float ap_x[2], ap_y[2];
    float lp[5][4], lpc[5][5];                     /* (the way down: 10-pole elliptic) */
    float aa_w1, aa_w2, kn_x, eq_x[2], eq_x2[2];                      /* (anti-aliased curves' last inputs: Bongo's ceiling, Gate 1's and Gate 2's; the knee) */
    /* West */
    float vac;                                     /* the vactrol: how lit, 0..1 */
    float g1, g2;                                  /* the gate's two poles */
    float body[4096], body_lp; int body_w;         /* Dromo WEST's BODY: its delay, its loop's low pass, where it writes */
    float g2_lit, g2_vac, g2_a, g2_b, g2_p[2], g2_v, g2_on;   /* Gate 2: its push (smoothed), vactrol, poles (gate; the path's tone), VCA's top, on (0 stopped) */
    float pu, pu_t, pu_top; double pu_ph; int64_t pu_cyc; int pu_st, pu_go;   /* the Pulser: level, time held, Sync's phase / cycle, stage (0 rest, 1 up, 2 held, 3 down), a start asked (1 hit, 2 step) */
    float wenv, wenv_t, wgate, wgate2, wg; int wenv_st, key_held;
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
void dfam_key_off(dfam_t *d);              /* the key let go (West, Sustained: its envelope's hold starts) */
void dfam_key_to(dfam_t *d, float pitch);  /* legato: the held key's pitch moves (another key still down), no new hit */
void dfam_keys(dfam_t *d, int on);         /* Bongo, Type MEL: played by notes, its own steps stopped */
/* Bongo's patch bay sources (values of DF_W_S1* / DF_W_S2*; ENV 0 and PULSER 1 as Gate 1 / 2's old From). STAGES A / B to come */
enum { BS_ENV, BS_PULS, BS_RAND, BS_PRESS, BS_VEL, BS_KEY, BS_WHEEL, BS_OFF, BS_STAGES, BS_COUNT };   /* (STAGES after OFF: saved patches keep their numbers) */
void  dfam_pressure(dfam_t *d, float v);   /* 0..1: pad pressure (aftertouch) */
void  dfam_wheel(dfam_t *d, float v);      /* 0..1: the mod wheel (CC 1) */
float dfam_keys_pitch(const dfam_t *d, int note);   /* in MEL: a note over Comp Pitch (the knob's pitch is C3's, note 48) */
/* a MIDI note as dfam_key's pitch: that note's frequency, over the VCO the sequence moves (SEQ PITCH MOD) */
float dfam_note_pitch(const dfam_t *d, int note);
/* Sync's feel: seque's swing (50..75 %), or a GROOVE (on, amount 0..100, its length in 16ths and its
 * nudges / velocities per 16th) */
void dfam_feel(dfam_t *d, int swing_pct, int groove_on, int amount, int len, const int8_t *nud, const int8_t *vel);
/* bpm and the song's beat at the block's first sample; playing: the transport */
void dfam_process(dfam_t *d, float bpm, double beat, int playing, float *out, int n);

#endif
