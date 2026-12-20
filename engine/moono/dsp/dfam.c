#include "dfam.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

/* tanh, rational (|x| > 3: flat), and its slope (the ladder's Newton step) */
static inline float rtanh(float x) {
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
static inline float rtanh_slope(float x) {
    if (x > 3.0f || x < -3.0f) return 0.0f;
    const float x2 = x * x, d = 27.0f + 9.0f * x2;
    return ((27.0f + 3.0f * x2) * d - 18.0f * x2 * (27.0f + x2)) / (d * d);
}

/* the mixer AC-coupled into the ladder: squares droop */
#define AC_HZ 18.0f

/* for tools/dfamcal alone (-DDFAM_EXP; the Move's build has none of it) */
#ifdef DFAM_EXP
int dfam_exp_linfm = 1;   /* (0: the old exponential FM, for tools/dfamcal to compare) */
#else
#define dfam_exp_linfm 1
#endif

/* the mixer's noise, GRAIN: white with its top off and its lows up a little, so a hump at 2 - 4 kHz, as loud as white was
 * */
#define NZ_LO 120.0f
#define NZ_MID 900.0f
#define NZ_LOWS 0.33f
#define NZ_TOP 5000.0f
#define NZ_TOP2 8000.0f
#define NZ_G 1.8f
/* NOISE / VCF MOD's reach, noise or a cable */
#define VCF_MOD_G 0.6f

static inline float white(dfam_t *d) {
    d->rng ^= d->rng << 13; d->rng ^= d->rng >> 17; d->rng ^= d->rng << 5;
    return (float)(int32_t)d->rng * (1.0f / 2147483648.0f);
}

/* a step in a naive wave, rounded off over a sample (polyBLEP): t the phase, dt its increment */
static inline float blep(float t, float dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
/* the triangle, as measured off a DFAM playing it alone: its
 * corners rounded (3rd -23 dB, 5th -33, 7th -40, 9th -45), and rising 1 % longer than it falls, so a quiet row of even harmonics */
#define TRI_UP 0.51f
static inline float vco(float ph, float dt, int square) {
    if (!square) {                                                /* -1 at the reset */
        const float x = ph < TRI_UP ? ph * (2.0f / TRI_UP) - 1.0f : 1.0f - (ph - TRI_UP) * (2.0f / (1.0f - TRI_UP)), q = x * x;
        return 1.074f * x * (1.0f - q * (0.085f + 0.052f * q));
    }
    float s = ph < 0.5f ? 1.0f : -1.0f;
    s += blep(ph, dt);
    float h = ph + 0.5f; if (h >= 1.0f) h -= 1.0f;
    return s - blep(h, dt);
}

/* knob -> seconds for a decay to fall 60 dB: 6 ms .. 4 s, the middle where drums live (0.25: 70 ms,
 * 0.33: 150 ms, 0.5: 0.5 s). */
/* decay (to silence): 24 ms .. 24 s, exponential. The manual's "10 ms - 10 s", x4 by ear against recordings of its
 * patch sheets */
static inline float decay_s(float x) { x = clampf(x, 0.0f, 1.0f); return 0.0243f * exp2f(9.9658f * x); }
/* the VCO's: longer at the knob's bottom (51 ms), the same from ~0.3 up, as recordings of two DFAMs */
static inline float decay_vco_s(float x) { const float s = decay_s(x); return sqrtf(s * s + 0.045f * 0.045f); }
/* the EGs fall towards a little below zero (EG_BELOW) and stop there, a capacitor emptied past its bottom: loud for longer,
 * then gone, as the last hits ringing out in recordings of the manual's patches.
 *  0.05 fit closest) */
#define EG_BELOW 0.2f
#define VCF_BELOW 0.6f                    /* the filter's hangs longer still before it closes: 'HANG' */
static inline float decay_k(float s, float sr2, float below) {   /* s: seconds to nothing */
    return -expm1f(-logf((1.0f + below) / below) / (s * sr2));
}
static inline float eg_fall(float e, float k, float below) { return fmaxf(0.0f, e - (e + below) * k); }
static inline float bip(float x) { return 2.0f * x - 1.0f; }

static const float DIVS[DFAM_NDIVS] = { 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 1.0f / 12.0f };   /* beats */
static const float LOOPS[DFAM_NLOOPS] = { 1.0f, 2.0f, 4.0f, 8.0f };
/* VCO FREQUENCY: 10 octaves (the manual's), ~4.4 Hz .. 4.5 kHz: 57 Hz at 10:45, 33 Hz at 9:45, measured off
 * recordings of the manual's Sequenced Bass (56) and Talking Drum (32) */
#define VCO_LO 2.133f
#define VCO_SPAN 10.0f
#define TEMPO_OCT_V 1.0f                  /* TEMPO input: 1 V / octave, the DFAM's */
#define EG_V 8.0f                         /* EG outputs 0 .. 8 V, the DFAM's */
#define IN_8V 0.125f                      /* VCA CV, NOISE, FM AMT: full at 8 V, the DFAM's */
#define NOISE_CV 2.0f                     /* NOISE LEVEL's cable: the noise at 8 V (the knob's full: 1) */
#define RES_MIN 1.26f                     /* RESONANCE at the knob's bottom */
#define VOL_FULL (4.0f * 1.41f)           /* VOLUME at the knob's full */
/* VCA > EXT AUDIO: the feedback as if VOLUME were full, and 2x, so VOLUME is only loudness and NOISE / EXT LEVEL the
 * effect */
#define FB_GAIN 2.0f
#define TRIG_MS     2.0f
static const float LFO_BEATS[DFAM_NLFODIVS] = { 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 2.0f / 3.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f };   /* = Moono's LFO_DIVS */
/* free: Moono's curve, 0.05 Hz .. 1 kHz (moono_dsp.c lfo_free_hz) */
static float lfo_hz(float x) {
    x = clampf(x, 0.0f, 1.0f);
    float o = 9.3014f * x;
    if (x > 0.72f) { const float u = x - 0.72f; o += 63.6f * u * u; }
    return 0.05f * exp2f(o);
}

void dfam_defaults(float *p) {
    static const float D[DF_COUNT] = {
        [DF_VCO_DECAY] = 0.35f, [DF_VCO1_EG] = 0.68f, [DF_VCO1_FREQ] = 0.5487f, [DF_VCO1_WAVE] = 0.0f,
        [DF_FM] = 0.0f, [DF_VCO2_EG] = 0.5f, [DF_VCO2_FREQ] = 0.6367f, [DF_VCO2_WAVE] = 1.0f,
        [DF_SYNC] = 0.0f, [DF_SEQ_PMOD] = 1.0f,
        [DF_VCO1_LVL] = 0.8f, [DF_NOISE_LVL] = 0.0f, [DF_VCO2_LVL] = 0.0f,
        [DF_CUTOFF] = 0.575f, [DF_RES] = 0.0f, [DF_VCF_EG] = 0.7f, [DF_VCF_DECAY] = 0.35f, [DF_VCF_MOD] = 0.0f,
        [DF_VCF_MODE] = 0.0f, [DF_VCA_ATTACK] = 0.0f, [DF_VCA_DECAY] = 0.4f, [DF_VOLUME] = 0.95f,
        [DF_TEMPO] = 0.5f, [DF_CLOCK] = 0.0f, [DF_DIV] = 2.0f, [DF_LOOP] = 1.0f, [DF_RANGE] = 5.0f / 9.0f, [DF_SWING] = 0.0f, [DF_DRIVE] = 0.0f,
        [DF_LFO_WAVE] = 0.0f, [DF_LFO_RATE] = 0.5f, [DF_LFO_SYNC] = 0.0f, [DF_LFO_AMT] = 0.5f,
    };
    memcpy(p, D, sizeof D);
}

static void biquad_lp(float *c, float fc, float q, float fs) {
    const float w = 2.0f * (float)M_PI * fc / fs, cw = cosf(w), al = sinf(w) / (2.0f * q), a0 = 1.0f + al;
    c[0] = (1.0f - cw) * 0.5f / a0; c[1] = (1.0f - cw) / a0; c[2] = c[0];
    c[3] = -2.0f * cw / a0; c[4] = (1.0f - al) / a0;
}
static inline float section(float *s, const float *c, float x) {   /* transposed direct form II */
    const float y = c[0] * x + s[0];
    s[0] = c[1] * x - c[3] * y + s[1];
    s[1] = c[2] * x - c[4] * y;
    return y;
}

void dfam_init(dfam_t *d, float sr, uint32_t seed) {
    memset(d, 0, sizeof *d);
    d->still = 1;                                                  /* (a patch that plays itself waits for the song, RUN or a pad) */
    d->sr = sr; d->sr2 = 2.0f * sr;
    d->rng = seed ? seed : 0x9E3779B9u;
    dfam_defaults(d->p);
    for (int k = 0; k < 8; k++) { d->pitch[k] = 0.5f; d->vel[k] = 0.8f; }   /* (0.5: the VCO's own pitch) */
    for (int o = 0; o < DFO_COUNT; o++) d->dest[o] = -1;
    for (int i = 0; i < DFI_COUNT; i++) d->src[i] = -1;
    d->step = 7; d->run = 1; d->last_idx = INT64_MIN;
    d->feel_swing = 0.5f;                                          /* (straight until the host says) */
    biquad_lp(d->lpc[0], 18000.0f, 0.5412f, d->sr2);              /* the way down: 4-pole Butterworth, 18 kHz */
    biquad_lp(d->lpc[1], 18000.0f, 1.3066f, d->sr2);
}

void dfam_patch(dfam_t *d, int o, int i) {
    if (o < 0 || o >= DFO_COUNT) return;
    if (d->dest[o] >= 0) d->src[d->dest[o]] = -1;                  /* o's cable comes out */
    d->dest[o] = -1;
    if (i < 0 || i >= DFI_COUNT) return;
    if (d->src[i] >= 0) d->dest[d->src[i]] = -1;                   /* what was in i comes out */
    d->src[i] = (int8_t)o; d->dest[o] = (int8_t)i;
    d->high[i] = 0;
}

void dfam_set_step(dfam_t *d, int k, float pitch, float vel) {
    if (k < 0 || k > 7) return;
    if (pitch >= 0.0f) d->pitch[k] = clampf(pitch, 0.0f, 1.0f);
    if (vel >= 0.0f) d->vel[k] = clampf(vel, 0.0f, 1.0f);
}
void dfam_mute(dfam_t *d, int k, int on) { if (k >= 0 && k < 8) d->mute[k] = on ? 1 : 0; }

#define AMP_ROUND_S 0.0003f                                     /* the VCA level's rounding (a one-pole) */
#define SAT_BIAS 0.1f                     /* DRIVE's ceiling: its unevenness (even harmonics) */
#define KNEE_AT 0.89f                     /* the output's safety knee: from here, to 0.99 at most */
#define SAT_C 0.85f                       /* ... and its height (the negative side ~1.1 x this) */
/* a hit: the envelopes, from where they are, at the step's (or key's) velocity, held for the VCA. Velocity 0
 * is a rest: no hit, the last one rings on (it was cut in a sample: a click); VELOCITY
 * patched elsewhere into the VCA's VEL in: always a hit (the cable is its level) */
static void hit(dfam_t *d) {
    if (d->hush) return;
    const float v = d->key_on ? d->key_vel : clampf(d->vel[d->step] + d->gvel, 0.0f, 1.0f);
    if (v <= 0.001f && d->src[DFI_VEL] < 0) return;
    if (d->quiet) d->e_vco = d->e_vcf = d->e_vca = 0.0f;          /* (silenced: nothing left to ring on) */
    d->quiet = 0;
    d->vel_hit = v;
    /* each envelope rises to the hit's velocity from the level sounding; one still above it is left to fall: a soft hit
     * doesn't cut a loud one ringing.
     * VELOCITY patched: the cable is the level (dfam_process), so every hit rises. In 1 ms, the manual's */
    float *const e[3] = { &d->e_vco, &d->e_vcf, &d->e_vca };
    for (int i = 0; i < 3; i++) {
        if (d->src[DFI_VEL] < 0) {
            const float now = *e[i] * d->eg_v[i];
            if (now >= v) continue;
            *e[i] = now / v; d->eg_v[i] = v;
        }
        d->eg_up[i] = 1;
    }
}
/* a rise to 1 (a circuit's, aimed past it) */
static inline float eg_rise(float e, float a) { e += (1.2f - e) * a; return e > 1.0f ? 1.0f : e; }
static void fire(dfam_t *d) {                                    /* a step: its trigger out, its hit */
    d->key_on = 0;
    d->trig_n = (int)(TRIG_MS * 0.001f * d->sr);
    if (!d->mute[d->step]) hit(d);
}
static inline int mod8(int64_t x) { int r = (int)(x % 8); return r < 0 ? r + 8 : r; }

/* A muted step is out of the sequence: the loop is the others, that much shorter (a rest: velocity 0).
 * The steps in it, as bits; every one muted: all 8, going by silent */
static inline int in_seq(const dfam_t *d) { int m = 0; for (int k = 0; k < 8; k++) if (!d->mute[k]) m |= 1 << k; return m ? m : 255; }
/* n steps of the sequence on from step k (back if negative); n 0: k itself, or the next one in it */
static int walk(int mask, int k, int64_t n) {
    if (mask == 255) return mod8(k + n);
    const int len = __builtin_popcount((unsigned)mask), dir = n < 0 ? -1 : 1;
    if (n == 0) { while (!(mask >> mod8(k) & 1)) k++; return mod8(k); }
    int left = (int)((n < 0 ? -n : n) % len);
    if (left == 0) left = len;                                      /* (a whole turn: from a muted step, still onto one in it) */
    k = mod8(k);
    while (left) { k = mod8(k + dir); if (mask >> k & 1) left--; }
    return k;
}

static inline int mod_n(int64_t i, int mask) { const int n = __builtin_popcount((unsigned)mask), r = (int)(i % n); return r < 0 ? r + n : r; }

void dfam_advance(dfam_t *d, int dir) { d->step = walk(in_seq(d), d->step, dir); d->offset += dir; }
void dfam_jump(dfam_t *d, int k) {
    if (k < 0 || k > 7) return;
    d->still = 0;
    const int lk = (int)(d->p[DF_CLOCK] + 0.5f) == 2, mask = lk ? (d->lmask ? d->lmask : 255) : in_seq(d);
    if (mask != 255 && d->last_idx > INT64_MIN + 1) {               /* (steps out: the step isn't the grid's) */
        const int seg = mod8(d->last_idx);
        d->offset = lk ? walk(mask, k, -seg) : k - seg;
    }
    else d->offset += k - d->step;
    d->step = k; d->phase = 0.0; fire(d);
}

void dfam_tap(dfam_t *d, int k) { if (k < 0 || k > 7) return; d->start = k; dfam_jump(d, k); }
void dfam_hit(dfam_t *d) { d->still = 0; d->trig_n = (int)(TRIG_MS * 0.001f * d->sr); if (!d->mute[d->step]) hit(d); }
void dfam_feel(dfam_t *d, int swing_pct, int groove_on, int amount, int len, const int8_t *nud, const int8_t *vel) {
    d->feel_swing = clampf(swing_pct / 100.0f, 0.5f, 0.75f);
    d->g_on = groove_on && len > 0; d->g_amt = clampf(amount / 100.0f, 0.0f, 1.0f); d->g_len = len < 1 ? 1 : len > 32 ? 32 : len;
    for (int i = 0; i < 32; i++) { d->g_nud[i] = nud ? nud[i] : 0; d->g_vel[i] = vel ? vel[i] : 0; }
}
/* Sync: grid step idx's delay (beats) under the feel, and its groove accent (0..1 of velocity) */
static double feel_late(const dfam_t *d, int64_t idx, double div, float *acc) {
    if (acc) *acc = 0.0f;
    if (!d->g_on) return (idx & 1) ? div * (2.0 * d->feel_swing - 1.0) : 0.0;   /* swing: every second step late */
    const double q = idx * div / 0.25, r = floor(q + 0.5);
    if (fabs(q - r) > 1e-6) return 0.0;                                          /* (off the 16ths: nothing to move) */
    const int i = (int)(((int64_t)r % d->g_len + d->g_len) % d->g_len);
    if (acc) *acc = d->g_vel[i] * d->g_amt / 127.0f;
    double late = d->g_nud[i] * d->g_amt * 0.25 / 24.0;
    if (late > 0.45 * div) late = 0.45 * div; else if (late < -0.45 * div) late = -0.45 * div;
    return late;
}
/* Free: the share of a straight step this one lasts. Its own SWING up: the odd steps long; at 0 the host's swing or GROOVE,
 * a Free step its 16th; past FEEL_HZ steps a second it's a tone, not a rhythm: straight */
#define FEEL_HZ 30.0f
static double free_len(const dfam_t *d, float own, float hz) {
    const int out = in_seq(d) != 255;                                /* (steps out of the loop: long and short by the count) */
    if (own > 0.001f) { const double s = 0.5 + 0.25 * own; return 2.0 * (((out ? d->free_n : d->step - d->start) & 1) ? 1.0 - s : s); }   /* (long first, wherever the loop starts) */
    if (hz > FEEL_HZ) return 1.0;
    const int64_t n = d->g_on || out ? d->free_n : d->step;
    return 1.0 + 4.0 * (feel_late(d, n + 1, 0.25, NULL) - feel_late(d, n, 0.25, NULL));
}
float dfam_note_pitch(const dfam_t *d, int note) {
    const float base = VCO_LO + VCO_SPAN * d->p[(int)(d->p[DF_SEQ_PMOD] + 0.5f) == 2 ? DF_VCO2_FREQ : DF_VCO1_FREQ];   /* log2 Hz */
    return log2f(440.0f) + (note - 69) / 12.0f - base;
}
void dfam_key(dfam_t *d, float pitch, float vel) { d->still = 0; d->key_on = 1; d->key_pitch = pitch; d->key_vel = clampf(vel, 0.0f, 1.0f); hit(d); }
void dfam_runstop(dfam_t *d, int playing) {
    d->run = !d->run;
    if (d->run) d->still = 0;
    if (d->run && !playing && (int)(d->p[DF_CLOCK] + 0.5f) == 1) d->standalone = 1;
    if (!d->run) d->standalone = 0;
    d->last_idx = INT64_MIN + 1;                                   /* Sync / Locked: carry on from this step (below) */
}

void dfam_kill(dfam_t *d) { d->run = 0; d->standalone = 0; d->quiet = 1; d->still = 1; d->key_on = 0; d->last_idx = INT64_MIN + 1; }

/* the track muted: the delay's repeats ring out, as Moono's */
void dfam_hush(dfam_t *d, int on) { if (on && !d->hush) d->quiet = 1; d->hush = on ? 1 : 0; }

/* Locked: where each step ends in the loop (0..1), from the TEMPO input as each step would give it */
static int locked_bounds(const dfam_t *d, float *end) {          /* (how many steps share it) */
    float w[8], sum = 0.0f;
    const int mask = d->lmask ? d->lmask : 255, len = __builtin_popcount((unsigned)mask);
    const int s = d->src[DFI_TEMPO];
    const float range = 1.0f + 9.0f * d->p[DF_RANGE];
    for (int k = 0; k < len; k++) {
        const int st = walk(mask, walk(mask, d->rot, 0), k);       /* (the loop's k-th: from the step it started on) */
        float v = 0.0f;                                            /* what the step would send (a row's knob) */
        if (s == DFO_PITCH) v = (d->pitch[st] - 0.5f) * range;
        else if (s == DFO_VEL) v = d->vel[st] * 5.0f;
        w[k] = exp2f(-TEMPO_OCT_V * v);                            /* faster = shorter */
        sum += w[k];
    }
    float c = 0.0f;
    for (int k = 0; k < len; k++) { c += w[k] / sum; end[k] = c; }
    end[len - 1] = 1.0f;
    return len;
}

void dfam_process(dfam_t *d, float bpm, double beat, int playing, float *out, int n) {
    const float *p = d->p, sr2 = d->sr2;
    const int clock = (int)(p[DF_CLOCK] + 0.5f);
    const float div = DIVS[(int)clampf(p[DF_DIV], 0.0f, DFAM_NDIVS - 1)];
    const float loop = LOOPS[(int)clampf(p[DF_LOOP], 0.0f, DFAM_NLOOPS - 1)];
    const double bps = (bpm > 1.0f ? bpm : 120.0f) / 60.0 / d->sr;   /* beats a sample */
    const float range = 1.0f + 9.0f * p[DF_RANGE];                  /* the pitch knobs' spread, octaves (volts): 1 .. 10, centred on the VCO's pitch (as the DFAM's, -5 .. +5 V) */
    const float free_hz = 0.7f * exp2f(9.9658f * p[DF_TEMPO]);       /* 0.7 .. 700 steps a second, the DFAM's */
    const float swing = clampf(p[DF_SWING], 0.0f, 1.0f);
    double flen = clock == 1 ? free_len(d, swing, free_hz) : 1.0;    /* Free: how long this step is */
    const int8_t *src = d->src;

    /* the song starting: from step 1 (as every track), or the last pad tapped */
    if (playing && !d->was_playing) { d->step = mod8(d->start - 1); d->offset = d->rot = d->start; d->last_idx = d->lpass = INT64_MIN; d->phase = 1.0; d->free_n = -1; flen = 1.0; d->standalone = 0; d->run = 1; d->still = 0; }   /* (and running: stopped before, it played nothing) */
    if (!playing && d->was_playing) { d->standalone = 0; d->still = 1; }   /* (a patch that plays itself, VCO 2 > TRIGGER, stops with the song: user's presets, 2026-12-18) */
    d->was_playing = playing;
    const int seq = in_seq(d);
    float bounds[8]; int nb = 8; if (clock == 2) { if (!playing || !d->lmask) d->lmask = seq; nb = locked_bounds(d, bounds); }

    /* the block's settings */
    const float a_fast = 1.0f - expf(-1.0f / (0.0006f * sr2));
    const float a_vca = 1.0f - expf(-1.0f / ((p[DF_VCA_ATTACK] >= 0.5f ? 0.056f : 0.0006f) * sr2));   /* Fast ~1 ms, as the DFAM's */
    /* the VCA's level rounded: an envelope eases in, not from a corner */
    const float a_vel = 1.0f - expf(-1.0f / ((p[DF_VCA_ATTACK] >= 0.5f ? 0.056f : 0.0006f) * d->sr));   /* (as a_vca, at the host's rate) */
    const float wn = -2.0f * (float)M_PI / sr2;
    const float nz_lo = -expm1f(wn * NZ_LO), nz_mid = -expm1f(wn * NZ_MID), nz_top = -expm1f(wn * NZ_TOP), nz_top2 = -expm1f(wn * NZ_TOP2);
    const float a_amp = 1.0f - expf(-1.0f / (AMP_ROUND_S * sr2));
    const int pm = (int)(p[DF_SEQ_PMOD] + 0.5f);
    const float oct1 = VCO_LO + VCO_SPAN * p[DF_VCO1_FREQ], oct2 = VCO_LO + VCO_SPAN * p[DF_VCO2_FREQ];   /* log2 Hz */
    /* EG amounts: +-8 octaves at full */
    const float eg1 = 8.0f * bip(p[DF_VCO1_EG]), eg2 = 8.0f * bip(p[DF_VCO2_EG]);
    const int sq1 = p[DF_VCO1_WAVE] >= 0.5f, sq2 = p[DF_VCO2_WAVE] >= 0.5f, sync = p[DF_SYNC] >= 0.5f;
    const float l1 = p[DF_VCO1_LVL] * p[DF_VCO1_LVL], l2 = p[DF_VCO2_LVL] * p[DF_VCO2_LVL];
    const float egf = 8.0f * bip(p[DF_VCF_EG]), modf = 6.0f * VCF_MOD_G * p[DF_VCF_MOD] * p[DF_VCF_MOD];
    /* a cable into VCF MOD: the knob its depth, even;
 *  up to 6 octaves for 5 V. The noise keeps its squared curve */
    const float modc = 6.0f * VCF_MOD_G * clampf(p[DF_VCF_MOD], 0.0f, 1.0f);
    const int hp = p[DF_VCF_MODE] >= 0.5f;
    /* RES: past 4 it rings by itself; its last 5 % pushes on to 4.8:
 *  the ring builds in a second, then keeps on */
    /* (by ear against the manual's patches: a squelch with the knob down, and it sings from 3:00 (0.8), the
     * manual's: a line from RES_MIN through 4 there, 4.7 full. Was 4.1 x the knob) */
    const float rk = clampf(p[DF_RES], 0.0f, 1.0f), k = RES_MIN + (4.0f - RES_MIN) * rk / 0.8f;
    /* VOLUME 0.7: a hit peaks about -6 dBFS, as loud as a Moono; resonance thins the body, as the
     * DFAM's (the manual: "bass frequencies may be attenuated"; made up until 2026-12-18: it overdrove the ring; DRIVE brings it back) */
    /* DRIVE: the ladder runs clean (its
     * resonance, zaps and squelch kept: the mixer driven hot into it choked them), then a soft ceiling
     * between it and the VCA: DRIVE 0..1 = 1x..8x gain into it, louder and denser, the sub up, the peaks
     * held under ~0.95; a touch uneven (even harmonics). VOLUME pushes into it too, as an overdriven DFAM */
    const float drv_g = exp2f(3.0f * clampf(p[DF_DRIVE], 0.0f, 1.0f));
    const float sat_tb = rtanh(SAT_BIAS), sat_n = 1.0f / (1.0f - sat_tb * sat_tb);   /* (slope 1 at rest) */
    const float vol = p[DF_VOLUME] * p[DF_VOLUME] * VOL_FULL;
    const float fmax = 0.45f * sr2;
    const float ac_k = expf(-2.0f * (float)M_PI * AC_HZ / sr2);
    /* the LFO, and the cables into DRIVE and the delay's send */
    const int lfo_wave = (int)(clampf(p[DF_LFO_WAVE], 0.0f, 3.0f) + 0.5f), lfo_sync = p[DF_LFO_SYNC] >= 0.5f;
    const double lfo_beats = LFO_BEATS[(int)clampf(p[DF_LFO_RATE] * DFAM_NLFODIVS, 0.0f, DFAM_NLFODIVS - 1)];
    const float lfo_inc = lfo_sync ? (float)(bps / lfo_beats) : lfo_hz(p[DF_LFO_RATE]) / d->sr;
    const float lfo_v = 5.0f * p[DF_LFO_AMT] * p[DF_LFO_AMT];        /* (squared: fine at the bottom; 5 V full) */
    const float a_cv = 1.0f - expf(-1.0f / (0.001f * d->sr)), a_kill = 1.0f - expf(-1.0f / (0.001f * sr2));
    float k_vco = 1.0f, k_vcf = 1.0f, k_vca = 1.0f, kv_vel = -1.0f;   /* (set at the first sample: by the velocity) */

    for (int i = 0; i < n; i++) {
        const double b = beat + i * bps;
        /* ---- the patch bay: what each output sends (volts), then each input */
        const int st = d->step;
        const float vel_row = d->key_on ? d->key_vel : clampf(d->vel[st] + d->gvel, 0.0f, 1.0f);
        float o[DFO_COUNT];
        /* (velocity sets the EGs' amplitude: their outputs too) */
        o[DFO_VCA] = 5.0f * d->out_vca; o[DFO_VCA_EG] = EG_V * d->eg_v[2] * d->e_vca; o[DFO_VCF_EG] = EG_V * d->eg_v[1] * d->e_vcf;
        o[DFO_VCO_EG] = EG_V * d->eg_v[0] * d->e_vco; o[DFO_VCO1] = 5.0f * d->out1; o[DFO_VCO2] = 5.0f * d->out2;
        o[DFO_TRIG] = d->trig_n > 0 ? 5.0f : 0.0f; o[DFO_VEL] = 5.0f * vel_row;
        /* the LFO: synced, in step with the song while it plays (a new S&H value a cycle) */
        {
            int turn = 0;
            if (lfo_sync && playing) {
                const double c = b / lfo_beats, fl = floor(c);
                d->lfo_ph = (float)(c - fl);
                if ((int64_t)fl != d->lfo_cyc) { d->lfo_cyc = (int64_t)fl; turn = 1; }
            } else { d->lfo_ph += lfo_inc; if (d->lfo_ph >= 1.0f) { d->lfo_ph -= floorf(d->lfo_ph); turn = 1; } }
            const float ph = d->lfo_ph;
            if (turn) { d->lfo_rng = d->lfo_rng * 1664525u + 1013904223u; d->lfo_sh = (float)(int32_t)d->lfo_rng * (1.0f / 2147483648.0f); }   /* (its own dice: the noise stays as it was) */
            d->lfo = lfo_wave == 0 ? (ph < 0.25f ? 4.0f * ph : ph < 0.75f ? 2.0f - 4.0f * ph : 4.0f * ph - 4.0f)
                : lfo_wave == 1 ? 1.0f - 2.0f * ph : lfo_wave == 2 ? (ph < 0.5f ? 1.0f : -1.0f) : d->lfo_sh;
        }
        o[DFO_LFO] = lfo_v * d->lfo;
        o[DFO_PITCH] = d->key_on ? 0.0f : (d->pitch[st] - 0.5f) * range;
        float in[DFI_COUNT];
        for (int j = 0; j < DFI_COUNT; j++) in[j] = src[j] >= 0 ? o[src[j]] : 0.0f;
        if (d->trig_n > 0) d->trig_n--;
        int rise[DFI_COUNT] = { 0 };
        static const int EDGE[3] = { DFI_TRIG, DFI_RUN, DFI_ADV };
        for (int e = 0; e < 3; e++) {
            const int j = EDGE[e];
            if (src[j] < 0) continue;
            const float ev = src[j] == DFO_LFO ? 5.0f * d->lfo : in[j];   /* (the LFO as a clock: whatever its amount) */
            const int h = d->high[j] ? ev > 1.5f : ev > 2.5f;     /* (a little hysteresis) */
            rise[j] = h && !d->high[j] && !d->still; d->high[j] = (uint8_t)h;
        }

        /* ---- the clock */
        if (rise[DFI_RUN]) dfam_runstop(d, playing);
        if (src[DFI_ADV] >= 0) {                                    /* clocked from the patch: its own clock stops */
            if (rise[DFI_ADV]) { d->step = walk(seq, d->step, 1); fire(d); }
        } else if (d->run) {
            if (clock == 1) {                                       /* Free: the analog clock, TEMPO's CV on top */
                if (playing || d->standalone) {
                    d->phase += free_hz * exp2f(TEMPO_OCT_V * in[DFI_TEMPO]) / d->sr / flen;
                    if (d->phase >= 1.0) {
                        d->phase -= floor(d->phase); d->step = walk(seq, d->step, 1); d->free_n++;
                        flen = free_len(d, swing, free_hz);
                        if (swing > 0.001f || free_hz > FEEL_HZ) d->gvel = 0.0f; else feel_late(d, d->free_n, 0.25, &d->gvel);   /* (a groove's accent) */
                        fire(d);
                    }
                }
            } else if (playing) {
                int64_t idx; int seg;
                if (clock == 0) {                                   /* the grid, under the host's swing / GROOVE */
                    const int64_t i0 = (int64_t)floor(b / div);
                    idx = b >= (i0 + 1) * div + feel_late(d, i0 + 1, div, NULL) ? i0 + 1     /* (a groove's early step) */
                        : b >= i0 * div + feel_late(d, i0, div, NULL) ? i0 : i0 - 1;
                    seg = mod8(idx);
                }
                else {                                              /* Locked: each step's share of the loop */
                    const double lb = floor(b / loop);
                    const float pos = (float)(b / loop - lb);
                    if ((int64_t)lb != d->lpass) {                  /* (a mute counts from the loop's next pass: until then it's only silent) */
                        d->lpass = (int64_t)lb;
                        if (d->lmask != seq) { d->lmask = seq; nb = locked_bounds(d, bounds); }
                    }
                    seg = 0; while (seg < nb - 1 && pos >= bounds[seg]) seg++;
                    idx = (int64_t)lb * 8 + seg;
                }
                if (d->last_idx == INT64_MIN + 1) { d->offset = clock == 2 ? walk(d->lmask, d->step, -seg) : d->step - seg; d->last_idx = idx; }   /* after RUN: carry on */
                else if (idx != d->last_idx) {
                    if (clock == 2) d->step = walk(d->lmask, walk(d->lmask, mod8(d->offset), 0), seg);
                    else if (seq == 255) d->step = mod8(seg + d->offset);                  /* (all of them in: where the song has it) */
                    else if (d->last_idx == INT64_MIN) d->step = walk(seq, walk(seq, mod8(d->offset), 0), mod_n(idx, seq));
                    else d->step = walk(seq, d->step, idx - d->last_idx);                  /* the next one in the loop */
                    d->last_idx = idx;
                    if (clock == 0) feel_late(d, idx, div, &d->gvel); else d->gvel = 0.0f;   /* a groove's accent */
                    fire(d);
                }
            }
        }
        if (rise[DFI_TRIG]) hit(d);                                 /* TRIGGER in: the envelopes, no step */

        /* ---- the voice, twice */
        const float sp = d->key_on ? d->key_pitch : (d->pitch[d->step] - 0.5f) * range;
        const float p1 = oct1 + (pm == 1 ? sp : 0.0f) + in[DFI_VCO1_CV];
        const float p2 = oct2 + (pm >= 1 ? sp : 0.0f) + in[DFI_VCO2_CV];
        const float fmd = clampf(p[DF_FM] + IN_8V * in[DFI_FM], 0.0f, 1.0f), fm = 5.0f * fmd * fmd;
        /* a cable into NOISE LEVEL: straight to the level (the knob's squared), and 2x: a patched hit's noise towards the
         * manual's Kick/Snare recording */
        const float ncv = IN_8V * in[DFI_NOISE], lnz0 = clampf(p[DF_NOISE_LVL] + fminf(ncv, 0.0f), 0.0f, 1.0f);   /* (below 0 V: the knob turned down) */
        const float lnz = lnz0 * lnz0 + NOISE_CV * clampf(ncv, 0.0f, 1.0f);
        float vel_now = d->vel_hit;                                    /* (a hit's, held) */
        if (src[DFI_VEL] >= 0) {                                     /* patched: the cable's; a row's steps at the attack's speed */
            vel_now = clampf(0.2f * in[DFI_VEL], 0.0f, 1.0f);
            if (src[DFI_VEL] == DFO_VEL || src[DFI_VEL] == DFO_PITCH) {
                d->vel_s += (vel_now - d->vel_s) * a_vel;
                if (fabsf(vel_now - d->vel_s) < 1e-3f) d->vel_s = vel_now;
                vel_now = d->vel_s;
            }
            d->eg_v[0] = d->eg_v[1] = d->eg_v[2] = vel_now;
        } else d->vel_s = vel_now;
        /* DRIVE's cable (5 V: full), and the send's */
        float drv = drv_g;
        if (src[DFI_DRIVE] >= 0) {
            d->drv_s += (0.2f * in[DFI_DRIVE] - d->drv_s) * a_cv;
            drv = exp2f(3.0f * clampf(p[DF_DRIVE] + d->drv_s, 0.0f, 1.0f));
        } else d->drv_s = 0.0f;
        d->snd_s += (clampf((d->snd_on ? d->snd_k : src[DFI_DLY] >= 0 ? 0.0f : 1.0f) + 0.2f * in[DFI_DLY], 0.0f, d->snd_on ? 2.0f : 1.0f) - d->snd_s) * a_cv;
        const float vca_cv = IN_8V * in[DFI_VCA_CV];
        /* velocity sets all three EGs' amplitude, a loud hit's decays a touch longer.
 *  The decays: again only when the velocity or a cable moves */
        const float dv = 0.08f * (vel_now - 0.5f);
        const int cv_o = src[DFI_VCO_DECAY] >= 0, cv_f = src[DFI_VCF_DECAY] >= 0, cv_a = src[DFI_VCA_DECAY] >= 0;
        if (vel_now != kv_vel || cv_o) k_vco = decay_k(decay_vco_s(p[DF_VCO_DECAY] + (cv_o ? 0.2f * in[DFI_VCO_DECAY] : 0.0f) + dv), sr2, EG_BELOW);
        if (vel_now != kv_vel || cv_f) k_vcf = decay_k(decay_s(p[DF_VCF_DECAY] + (cv_f ? 0.2f * in[DFI_VCF_DECAY] : 0.0f) + dv), sr2, VCF_BELOW);
        if (vel_now != kv_vel || cv_a) k_vca = decay_k(decay_s(p[DF_VCA_DECAY] + (cv_a ? 0.2f * in[DFI_VCA_DECAY] : 0.0f) + dv), sr2, EG_BELOW);
        kv_vel = vel_now;
        const int ext = src[DFI_EXT] >= 0, fbk = src[DFI_EXT] == DFO_VCA;
        const int vmod = src[DFI_VCF_MOD] >= 0;
        float acc = 0.0f;
        for (int os = 0; os < 2; os++) {
            d->e_vco = d->eg_up[0] ? eg_rise(d->e_vco, a_fast) : eg_fall(d->e_vco, k_vco, EG_BELOW);
            d->e_vcf = d->eg_up[1] ? eg_rise(d->e_vcf, a_fast) : eg_fall(d->e_vcf, k_vcf, VCF_BELOW);
            d->e_vca = d->eg_up[2] ? eg_rise(d->e_vca, a_vca) : eg_fall(d->e_vca, k_vca, EG_BELOW);
            if (d->e_vco == 1.0f) d->eg_up[0] = 0;
            if (d->e_vcf == 1.0f) d->eg_up[1] = 0;
            if (d->e_vca == 1.0f) d->eg_up[2] = 0;
            const float vo = d->eg_v[0] * d->e_vco;
            const float f1 = clampf(exp2f(p1 + eg1 * vo), 1.0f, fmax);
            /* 1 -> 2 FM is linear: VCO 1 adds to VCO 2's frequency (up to 2x its own, stopping at 0 Hz), so a bell;
             * bending it in octaves was harsh at any depth */
            const float f2 = dfam_exp_linfm
                ? clampf(exp2f(p2 + eg2 * vo) * (1.0f + 2.0f * fmd * d->out1), 0.0f, fmax)
                : clampf(exp2f(p2 + eg2 * vo + fm * d->out1), 1.0f, fmax);
            const float d1 = f1 / sr2, d2 = f2 / sr2;
            d->ph1 += d1;
            int wrapped = 0;
            if (d->ph1 >= 1.0f) { d->ph1 -= 1.0f; wrapped = 1; }
            d->ph2 += d2;
            const float sy_ph = wrapped ? d->ph2 - d2 * (d->ph1 / d1) : 0.0f;   /* VCO 2 as VCO 1 restarts it */
            if (sync && wrapped) d->ph2 = d->ph1 * (d2 / d1);             /* hard sync: VCO 2 restarts with VCO 1 */
            while (d->ph2 >= 1.0f) d->ph2 -= 1.0f;
            const float o1 = vco(d->ph1, d1, sq1);
            float o2 = vco(d->ph2, d2, sq2);
            if (sync) {   /* the restart's jump, smoothed as the square's edges, a sample either side: no aliasing */
                const float rest = vco(0.0f, 0.0f, sq2);              /* (where it restarts) */
                if (wrapped) {                                        /* just after one */
                    const float u = d->ph1 / d1;
                    o2 -= 0.5f * (rest - vco(sy_ph - floorf(sy_ph), 0.0f, sq2) - (sq2 ? 2.0f : 0.0f)) * (1.0f - u) * (1.0f - u);   /* (the square's own edge at 0 is in vco()) */
                }
                if (d->ph1 + d1 >= 1.0f) {                            /* one before the next sample */
                    const float t = (1.0f - d->ph1) / d1, e = d->ph2 + d2 * t;
                    if (sq2 && e < 1.0f) o2 -= blep(d->ph2, d2) * (d->ph2 > 1.0f - d2);   /* (its own edge never comes) */
                    o2 += 0.5f * (rest - vco(e - floorf(e), 0.0f, sq2)) * (1.0f - t) * (1.0f - t);
                }
            }
            d->out1 = o1; d->out2 = o2;
            const float nz = white(d);
            d->nz[0] += nz_lo * (nz - d->nz[0]); d->nz[1] += nz_mid * (nz - d->nz[1]);
            d->nz[2] += nz_top * (nz + NZ_LOWS * (d->nz[1] + 2.0f * d->nz[0]) - d->nz[2]);
            d->nz[3] += nz_top2 * (d->nz[2] - d->nz[3]);
            /* the mixer: EXT AUDIO in takes the noise's place (its level knob) */
            float mix = l1 * o1 + l2 * o2 + lnz * (fbk ? FB_GAIN * d->fb_y : ext ? 0.2f * in[DFI_EXT] : NZ_G * d->nz[3]);
            d->ac_y = ac_k * (d->ac_y + mix - d->ac_x); d->ac_x = mix; mix = d->ac_y;
            /* the ladder: input pair (tanh), solved zero-delay; stage outputs for the high-pass. VCF
             * MOD: noise, or what's patched into it, by its knob */
            float fc = exp2f(4.5719f + 10.0f * p[DF_CUTOFF] + egf * d->eg_v[1] * d->e_vcf + (vmod ? modc * 0.2f * in[DFI_VCF_MOD] : modf * nz));
            fc = clampf(fc, 10.0f, fmax);
            const float G = tanf((float)M_PI * fc / sr2);
            const float a1 = G / (1.0f + G);
            float bb[4];
            for (int s = 0; s < 4; s++) bb[s] = d->st[s] / (1.0f + G);
            const float A = a1 * a1 * a1 * a1;
            const float B = a1 * (a1 * (a1 * bb[0] + bb[1]) + bb[2]) + bb[3];
            const float x = 0.5f * mix + 1e-5f * nz;
            const float q = k * A, vv = x - k * B;
            float pp = d->y_est;
            for (int it = 0; it < 4; it++) {
                const float u = vv - q * pp, r = pp - rtanh(u), dd = 1.0f + q * rtanh_slope(u), stp = r / dd;
                pp -= stp;
                if (fabsf(stp) < 1e-5f) break;
            }
            d->y_est = pp;
            float y[5]; y[0] = pp;
            for (int s = 0; s < 4; s++) { y[s + 1] = a1 * y[s] + bb[s]; d->st[s] = 2.0f * y[s + 1] - d->st[s]; }
            float f = hp ? y[0] - 4.0f * y[1] + 6.0f * y[2] - 4.0f * y[3] + y[4] : y[4];
            /* the VCA: its envelope times the velocity, plus VCA CV */
            if (d->quiet) d->amp_s -= d->amp_s * a_kill;
            else d->amp_s += (clampf(d->e_vca * d->eg_v[2] + vca_cv, 0.0f, 1.5f) - d->amp_s) * a_amp;
            const float amp = d->amp_s;
            if (fbk) { const float v = amp * SAT_C * sat_n * (rtanh(drv * VOL_FULL * f / SAT_C + SAT_BIAS) - sat_tb); d->fb = os ? 0.5f * (d->fb + v) : v; }
            f = amp * SAT_C * sat_n * (rtanh(drv * vol * f / SAT_C + SAT_BIAS) - sat_tb);   /* DRIVE's ceiling, then the VCA */
            f = section(d->lp[1], d->lpc[1], section(d->lp[0], d->lpc[0], f));   /* down to the host's rate */
            if (os == 1) acc = f;
        }
        float y = acc - d->dc_x + 0.9995f * d->dc_y;                /* DC (the high-pass, the mixer's offset) */
        d->dc_x = acc; d->dc_y = y;
        /* a safety knee: what DRIVE's ceiling lets through the down-sampling and the DC block (a clipped
         * noise or square overshoots a little) rounded off under full scale, never hard-clipped */
        if (fabsf(y) > KNEE_AT) {
            const float a = fabsf(y) - KNEE_AT, r = 0.99f - KNEE_AT;
            y = copysignf(KNEE_AT + r * rtanh(a / r), y);
        }
        d->out_vca = clampf(y, -1.0f, 1.0f);
        if (fbk) { d->fb_y = d->fb - d->fb_x + 0.9995f * d->fb_y; d->fb_x = d->fb; } else d->fb = d->fb_x = d->fb_y = 0.0f;
        out[i] = y;
        if (d->snd) d->snd[i] = y * d->snd_s;
    }
}
