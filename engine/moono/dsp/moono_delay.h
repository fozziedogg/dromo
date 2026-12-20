/* moono_delay: Moono's own stereo delay, after the VCA. Modelled on the kind in a Moog Matriarch:
 * two bucket-brigade lines, dark, each repeat darker than the last, thickening and finally
 * self-oscillating as the feedback goes up, the pitch bending (never clicking) when the time
 * moves. Few controls (params.h DLY_*): Time (free 35 ms .. 2 s, or synced), Feedback, Tone,
 * L:R (left against right; Ping Pong), Mix,
 *
 * Type (Clean; Dub: each repeat more washed out, wobblier and dirtier (not its lows) than the last, Tone up taking the lows out instead of brightening).
 *
 * Plain C11, no allocation: the buffers are in the struct (MDLY_LEN a side, ~2 MB), so put it in
 * something allocated once (the plugin's instance), not on the stack. Realtime safe. */
#ifndef MOONO_DELAY_H
#define MOONO_DELAY_H
#include <stdint.h>

#define MDLY_LEN   (1 << 18)        /* 5.9 s at 44.1 kHz: a synced bar at 60 BPM (4 s) fits */
#define MDLY_MIN_S 0.035f           /* Time free: 35 ms .. 2 s, exponential */
#define MDLY_MAX_S 2.0f
#define MDLY_NDIVS 15               /* Time synced: 1/32 .. 1 bar (beats in moono_delay.c) */
#define MDLY_NRATIOS 7              /* Space synced: left against right, 1/2 .. 2 */

#define MDLY_AP 256                 /* the diffusers' buffers (samples; up to ~5.8 ms at 44.1k) */

#define MDLY_WASH 1024              /* Dub's longer ones (up to ~21 ms at 48k) */

typedef struct {
    float aa1, aa2, rec;            /* the bucket brigade's filters: in (two poles), out (one) */
    float hp_x, hp_y, tone;         /* the feedback path: low cut, then Tone's low pass */
    float d, dv;                    /* the delay in samples as it glides (< 0: not started); its speed */
    float drift, drift_to;          /* a slow wander of the time, -1..1 */
    int   drift_n;                  /* samples to its next target */
    uint32_t rng;
    float gate;                     /* 1; to 0 while it reads what was written before a kill */
    float env, env_s;               /* the compander's lag: the level, quick, and it slowed */
    float dc_x, dc_y;               /* warmth: the DC its even harmonics leave, blocked */
    float body;                     /* warmth: the low mids, lifted on the way out */
    float wc, ws;                   /* wow: a slow sine (a rotating pair: no sinf a sample) */
    float ap[2][MDLY_AP];           /* diffusion: two short allpasses */
    int   ap_i[2];
    float lo;                       /* Dub: the lows, round its drive */
    float thin;                     /* Dub, Tone up: the lows taken out */
    float wash[2][MDLY_WASH];       /* Dub: two longer allpasses */
    int   wash_i[2];
} mdly_line_t;

typedef struct {
    float sr;
    uint32_t w;                     /* write position */
    mdly_line_t ln[2];              /* 0 left, 1 right */
    float s_fb, s_dry, s_wet, s_in; /* smoothed gains (s_in: Send's, into the lines) */
    uint32_t since;                 /* samples since moono_delay_kill: older ones in the lines stay silent */
    float s_dub;                    /* Type: 0 Clean .. 1 Dub, gliding (< 0: not started) */
    float s_tone;                   /* Tone as it glides (< 0: not started): turning it never zips */
    float buf[2][MDLY_LEN];
} moono_delay_t;

void  moono_delay_init(moono_delay_t *d, float sample_rate, uint32_t seed);
/* in: mono (Moono's output); l, r: stereo out (may not alias in). p: the engine's parameters
 * (moono_t p[], engine units), bpm: the host's tempo (for Sync).
 * send: what goes into the lines, its level already on it (the DFAM's: dfam_send); NULL: in, by Mix on Send */
void  moono_delay_process(moono_delay_t *d, const float *p, float bpm, const float *in, const float *send, float *l, float *r, int n);
void  moono_delay_kill(moono_delay_t *d);   /* the repeats gone (faded in a few ms), the lines as if emptied */
/* the two times it is heading for, in seconds (for tests and pictures) */
float moono_delay_space_log2(float s);   /* Space synced: -1..1 -> log2 of the left/right ratio */
void  moono_delay_times(const float *p, float bpm, float *t_left, float *t_right);
extern const float MDLY_DIVS[MDLY_NDIVS];       /* beats */

/* The FX page's glue and iron,
 * mono, after the VCA, before the delay:
 *  COMP: a VCA-style compressor: RMS with a peak ear beside it (a note from silence is heard at
 *    once), soft knee, threshold -6 .. -36 dB and ratio 1:1 .. 5:1 with the knob; the detector
 *    ignores the deep lows. How sharp the sound's note fronts are (a fast against a slow envelope,
 *    held over the recent notes) sets the rest: a pluck gets a slow attack and its fronts up to
 *    +6 dB over the dry sound (its punch); a pad or a lead a quick attack and at most +3 dB.
 *    Release: 80 ms, and a slow stage once it keeps working. Make-up: the curve's guess at the
 *    sound's own level, trimmed by measuring what goes in against what comes out (~0.5 s, kept
 *    through silence) to match, plus 0.5 dB.
 *  COLR: a transformer's iron: the lows saturate, more the louder and lower. How much of the sound
 *    is low end (over ~0.3 s) picks the kind: bass-heavy, only the lows (as liked on Round Bass,
 *    Slow Pad); mid-heavy, the core reaches the mids too (as on Long Pluck, Glide Lead).
 * Both 0: nothing is done. Every setting glides (~20 ms): no crackle turning them while playing. */
typedef struct {
    float sr, sm, rms_a, hp_a, af_c, as_c, rs_c, g_c, tfa, tfr, tsa, shu, shd, lo_c, ph_c, fz_c, en_c, mk_c, tr_c, pk_r;
    float c_s, col_s;                  /* COMP, COLR as they glide */
    float hp1, hp2, hpx1, hpx2, ms, pk;   /* the detector: high-passed, its mean square, its peak */
    float gr, slow, g_s;               /* reduction (dB): now, the slow stage; the gain applied */
    float la, mk, trim;                /* make-up: the sound's level (dB), the curve's guess from it, the measured trim */
    float e_in, e_out;                 /* the loudness going in and coming out (~0.3 s) */
    float pk_in, env_in, pkr_c, enr_c; /* the peak guard: the dry sound's recent peak (~0.3 s), its level now (~5 ms) */
    float tf, ts, sharp;               /* the fronts: a fast (0.5 ms) and a medium (6 ms) envelope; how big they've been (dB) */
    float lo, e_lo, e_all;             /* the lows, their energy against the whole */
    float ph, ep, fz;                  /* the core's flux, its loss, smoothed */
} mglue_t;
void mglue_init(mglue_t *g, float sr);
/* comp, colr: 0..1 (the knobs); x: mono, in place */
/* rel: 0 AUTO (80 ms, a slow stage once it keeps working), else 40 ms .. 1.2 s */
void mglue_process(mglue_t *g, float comp, float colr, float rel, float *x, int n);
extern const float MDLY_RATIOS[MDLY_NRATIOS];
#endif
