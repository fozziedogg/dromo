/* moono engine. See SPEC.md for the architecture.
 *
 * Signal path per oversampled sample: two free-running PolyBLEP/BLAMP oscillators, a sub
 * flip-flop and noise are mixed, scaled by DRIVE into the ladder's units, and run through one of
 * three ladder models (linear / input-pair / per-stage nonlinear), all zero-delay. A halfband
 * cascade brings it back to the base rate, where the DC blocker, VCA, level and soft clip run.
 *
 * Realtime: everything is in moono_t; no allocation, no I/O, no libm call per sample except in
 * the control tick (tanf, exp2f) and the envelope coefficient updates on a parameter change. */
#include "moono_dsp.h"

#include <math.h>

#ifndef M_PI                     /* strict C11 (gcc -std=c11, as seque builds it) hides it */
#define M_PI 3.14159265358979323846
#endif
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265358979f
#define RES_TUNE 0.0533f   /* octaves per unit of loop gain past 3.9: self-oscillation in tune (within 6 cents to 1.3 kHz; was 40-45 flat) */
/* the oscillators reach the ladder through a coupling capacitor, as on a Minimoog: 18 Hz, one pole.
 * The saw's ramp curves after each reset (its crest 2.25 -> 3.06 at C1; Diva 3.16): low notes punch. */
#define AC_HZ       23.0f      /* (with the DC blocker's 3: as the 18 and 8 it was tuned at) */
/* squares, pulses and the square Subs have their own, as measured off a Moog Grandmother:
 *  lower, so a low note's tops stay flat and its fundamental whole, and their edges rounded, two poles */
#define SQ_HZ       5.0f
#define SQ_TOP_HZ   15600.0f
#define DC_HZ       3.0f
#define SQUARISH(w) ((w) >= 2 && (w) != W_SHARK)

/* ---- small math ---------------------------------------------------------------------------- */

static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

/* tanh, rational: within 2.4 % of it, exactly odd, +-1 beyond +-3 (as CA-72's light voice). */
static inline float ftanh(float x) {
    x = clampf(x, -3.0f, 3.0f);
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/* tanh(x)/x for the linearized solve: 1 at 0, 1/|x| beyond 3. Continuous. */
static inline float ftanh_ratio(float x) {
    float a = fabsf(x);
    if (a >= 3.0f) return 1.0f / a;
    float x2 = x * x;
    return (27.0f + x2) / (27.0f + 9.0f * x2);
}

/* d/dx ftanh */
static inline float ftanh_slope(float x) {
    if (fabsf(x) >= 3.0f) return 0.0f;
    float x2 = x * x;
    float d = (x2 - 9.0f) / (x2 + 3.0f);
    return d * d / 9.0f;
}

static inline float rnd(uint32_t *s) {          /* xorshift32, uniform -1..1 */
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

/* ---- band-limiting residuals (two-sample, per sample units) -------------------------------- */

/* step of height 2 (the saw's reset), residual = 2 * r(t) */
static inline float blep(float t, float dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}

/* integrated blep: residual of a slope change of 2 per sample (peak 1/3 at the corner) */
static inline float blamp(float t, float dt) {
    if (t < dt) { float x = t / dt - 1.0f; return -x * x * x * (1.0f / 3.0f); }
    if (t > 1.0f - dt) { float x = (t - 1.0f) / dt + 1.0f; return x * x * x * (1.0f / 3.0f); }
    return 0.0f;
}

static inline float wrap1(float t) { return t >= 1.0f ? t - 1.0f : t < 0.0f ? t + 1.0f : t; }

/* Shark: rises over SHARK_RISE of the cycle, falls over the rest (a triangle leaning toward a saw).
 * Narrow: a pulse of NARROW_W, whatever PW says (Osc 1's PW still shapes Pulse). */
#define SHARK_RISE 0.75f
#define NARROW_W   0.10f
#define W_SHARK    4
#define W_NARROW   5

/* the triangle as a real DFAM's (Dromo's vco(), measured off recordings of two): its corners rounded, rising 51 % of the cycle, so
 * a quiet row of even harmonics; the Sub's Tri too. */
#define TRI_UP 0.51f
static inline float tri_round(float p) {
    const float x = p < TRI_UP ? p * (2.0f / TRI_UP) - 1.0f : 1.0f - (p - TRI_UP) * (2.0f / (1.0f - TRI_UP)), q = x * x;
    return 1.074f * x * (1.0f - q * (0.085f + 0.052f * q));
}
#define TRI_END 0.5209f   /* (the rounding's slope at the corners) */
/* one oscillator sample at phase p (0..1), increment dt, wave 0 tri 1 saw 2 square 3 pulse 4 shark 5 narrow */
static inline float osc_sample(float p, float dt, int wave, float w) {
    switch (wave) {
    case W_SHARK: {
        const float r = SHARK_RISE;
        float v = p < r ? -1.0f + 2.0f * p / r : 1.0f - 2.0f * (p - r) / (1.0f - r);   /* mean 0 */
        /* its two corners, each a slope change of 2/r + 2/(1-r) per cycle: BLAMPs, as the triangle's */
        v += (1.0f / r + 1.0f / (1.0f - r)) * dt * (blamp(p, dt) - blamp(wrap1(p - r + 1.0f), dt));
        return v;
    }
    case 0: {
        float v = tri_round(p);
        v += TRI_END * (1.0f / TRI_UP + 1.0f / (1.0f - TRI_UP)) * dt * (blamp(p, dt) - blamp(wrap1(p - TRI_UP + 1.0f), dt));
        return v;
    }
    case 1:
        return 2.0f * p - 1.0f - blep(p, dt);
    default: {
        if (wave == 2) w = 0.5f; else if (wave == W_NARROW) w = NARROW_W;
        float v = p < w ? 1.0f : -1.0f;
        v += blep(p, dt) - blep(wrap1(p - w + 1.0f), dt);
        return v - (2.0f * w - 1.0f);                            /* AC-coupled */
    }
    }
}

/* the same waves without band-limiting: Osc 2 in Lo, and under Sync (which band-limits itself) */
static inline float osc_naive(float p, int wave, float w) {
    switch (wave) {
    case 0: return tri_round(p);
    case 1: return 2.0f * p - 1.0f;
    case W_SHARK: return p < SHARK_RISE ? -1.0f + 2.0f * p / SHARK_RISE : 1.0f - 2.0f * (p - SHARK_RISE) / (1.0f - SHARK_RISE);
    default:
        if (wave == 2) w = 0.5f; else if (wave == W_NARROW) w = NARROW_W;
        return (p < w ? 1.0f : -1.0f) - (2.0f * w - 1.0f);
    }
}

/* Osc 2 hard-synced to Osc 1, one sample late so each step can be smoothed on both sides of it
 * (a two-sample PolyBLEP). `ts`: where in this sample Osc 1 wrapped (0..1), or > 1 if it didn't.
 * Its edges (the saw's wrap, the pulse's two) and the reset itself are all value steps; the
 * triangle's corners are left sharp (their aliasing is -40 dB down, and oversampled). */
static inline float osc2_sync(moono_t *m, float dt, int wave, float w, float ts) {
    float p = m->ph2, t = 0.0f, owed_prev = 0.0f, owed_now = 0.0f;
    if (wave == 2) w = 0.5f; else if (wave == W_NARROW) w = NARROW_W;
    const int pulse = wave == 2 || wave == 3 || wave == W_NARROW;   /* (Tri, Shark: corners only, left sharp) */
    for (int guard = 0; guard < 8; guard++) {
        float te = 2.0f, h = 0.0f, np = p;   /* the next event: when, its step, the phase after */
        int reset = 0;
        if (wave == 1) { float e = t + (1.0f - p) / dt; if (e < te) { te = e; h = -2.0f; np = 0.0f; } }
        else if (pulse) {
            float e = p < w ? t + (w - p) / dt : t + (1.0f - p) / dt;
            if (e < te) { te = e; h = p < w ? -2.0f : 2.0f; np = p < w ? w : 0.0f; }
        }
        if (ts > t && ts <= te) {
            float at = p + (ts - t) * dt;
            te = ts; reset = 1; np = 0.0f;
            h = osc_naive(0.0f, wave, w) - osc_naive(at >= 1.0f ? at - 1.0f : at, wave, w);
        }
        if (te > 1.0f) { p += (1.0f - t) * dt; break; }
        float d = 1.0f - te;                 /* from the step to this sample */
        /* the sample before the step (te before it) is owed h(1-te)^2/2, the one after it (d after)
         * -h(1-d)^2/2. (These were the wrong way round until 2026-12-12: Sync aliased worse than
         * naive, -14 dB off-harmonic at Normal; now -48 dB.) */
        owed_prev += h * d * d * 0.5f;
        owed_now -= h * (1.0f - d) * (1.0f - d) * 0.5f;
        p = np; t = te;
        if (reset) ts = 2.0f;
        if (np >= 1.0f) p = 0.0f;
    }
    if (p >= 1.0f) p -= floorf(p);
    m->ph2 = p;
    float out = m->o2_prev + m->o2_res + owed_prev;
    m->o2_prev = osc_naive(p, wave, w);
    m->o2_res = owed_now;
    return out;
}

/* ---- halfband decimator --------------------------------------------------------------------- */

static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; k++) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; }
    return sum;
}

static void hb_design(moono_hb_t *hb, int J, double beta) {
    memset(hb, 0, sizeof *hb);
    hb->J = J;
    hb->L = 4 * J - 1;
    int M = 2 * J - 1;                         /* largest offset */
    double sum = 0.0;
    for (int j = 0; j < J; j++) {
        int n = 2 * j + 1;
        double x = (double)n / (M + 1);
        double win = bessel_i0(beta * sqrt(1.0 - x * x)) / bessel_i0(beta);
        double s = sin(M_PI * n / 2.0) / (M_PI * n / 2.0) * 0.5;
        hb->h[j] = (float)(s * win);
        sum += s * win;
    }
    for (int j = 0; j < J; j++) hb->h[j] = (float)(hb->h[j] * 0.25 / sum);   /* DC gain 1 */
}

static inline void hb_push(moono_hb_t *hb, float x) {
    hb->pos = hb->pos + 1 == hb->L ? 0 : hb->pos + 1;
    hb->buf[hb->pos] = x;
    hb->buf[hb->pos + hb->L] = x;
}

static inline float hb_out(const moono_hb_t *hb) {
    const float *w = &hb->buf[hb->pos + 1];    /* oldest .. newest, L samples */
    int c = 2 * hb->J - 1;                     /* centre */
    float y = 0.5f * w[c];
    for (int j = 0; j < hb->J; j++) {
        int n = 2 * j + 1;
        y += hb->h[j] * (w[c - n] + w[c + n]);
    }
    return y;
}

/* ---- envelopes ------------------------------------------------------------------------------ */

static float knob_time(float x) { return 0.0005f * powf(10.0f, x * 4.3f); }   /* attack: 0.5 ms .. 10 s */
static float knob_time_dr(float x) { return 0.005f * powf(10.0f, x * 3.3f); } /* decay, release: 5 ms .. 10 s */

/* The Minimoog's contour, after CA-72's light voice (fitted to the circuit):
 * - the attack charges toward AIM times the peak and stops at the peak (filter 1.82, loudness
 *   1.40), so it rises nearly straight and stops hard;
 * - the timing capacitor's dielectric absorption: three branches (0.6 ms, 6 ms, 52 ms) that hold
 *   about 11 % of its charge and lag behind it. After a fast attack they pull the level down
 *   quickly before the decay proper: the snap of a Moog pluck. They also leave a small, slow
 *   tail at the end of a release.
 * - falling to silence, the loudness contour aims under it (AMP_UNDER) and stops dead there, as measured off a Mother-32 (0.13;
 *   a Grandmother about 0.5): notes end, no faint tail under the next one. Half way down comes when it did.
 *
 * The capacitor's own times are shortened (0.885 / 0.85 / 0.893) so the totals match the knob. */
#define AMP_UNDER 0.15f
static const double ABSORB_C[3] = { 0.769e-6, 0.202e-6, 0.223e-6 };   /* F, across 10 uF */
static const double ABSORB_R[3] = { 779.0, 28.26e3, 237.6e3 };        /* ohm */

static void env_times(moono_env_t *e, float aim, float a, float d, float s, float r, float sr) {
    e->aim = aim;
    e->ca = 1.0f - expf(-logf(aim / (aim - 1.0f)) / (0.885f * knob_time(a) * sr));
    e->cd = 1.0f - expf(-3.0f / (0.85f * knob_time_dr(d) * sr));  /* ~-26 dB of the way in `d` */
    e->cr = 1.0f - expf(-3.0f / (0.893f * knob_time_dr(r) * sr));
    e->sus = s * s;                                                /* audio taper */
    e->cdump = 1.0f - expf(-1.0f / (0.0003f * sr));                /* to -60 dB in ~2 ms */
    const double c = 10e-6;
    for (int b = 0; b < 3; b++) {
        double tau = ABSORB_R[b] * c * ABSORB_C[b] / (c + ABSORB_C[b]);
        e->ab[b] = (float)(1.0 - exp(-1.0 / (tau * sr)));
        e->ab_c[b] = (float)(ABSORB_C[b] / (c + ABSORB_C[b]));     /* what the capacitor gives */
        e->ab_u[b] = (float)(c / (c + ABSORB_C[b]));               /* what the branch takes */
    }
}

static inline float env_tick(moono_env_t *e) {
    switch (e->stage) {
    case 1:
        e->v += (e->aim - e->v) * e->ca;
        if (e->v >= 1.0f) { e->v = 1.0f; e->stage = 2; }
        break;
    case 2:
        if (e->under > 0.0f && e->sus < 0.1f && !e->loop) {   /* to silence, or near it: less so the higher SUS, none from 0.1; a percussive one keeps its tail */
            const float q = (1.0f - 10.0f * e->sus) * (1.0f - e->dshape * (1.0f / 12.0f)), aim = e->sus - e->under * q;
            float c = 1.0f + (e->fall - 1.0f) * q;
            if (e->dshape > 0.0f && e->v > e->sus) { const float x = (e->v - e->sus) / (1.0f - e->sus + 1e-4f); c += e->dshape * x * x; }
            c *= e->cd;
            e->v += (aim - e->v) * (c > 0.5f ? 0.5f : c);
            if (e->v < e->sus) { e->v = e->sus; if (e->sus < 1e-4f) e->u[0] = e->u[1] = e->u[2] = 0.0f; }
        } else if (e->dshape > 0.0f && e->v > e->sus) {   /* percussive: faster the further it has to fall */
            float x = (e->v - e->sus) / (1.0f - e->sus + 1e-4f);
            float c = e->cd * (1.0f + e->dshape * x * x);
            e->v += (e->sus - e->v) * (c > 0.5f ? 0.5f : c);
        } else e->v += (e->sus - e->v) * e->cd;
        /* Loop: where the decay's knob time ends (-26 dB of the way), attack again from there */
        if (e->loop && e->v - e->sus < 0.05f * (1.0f - e->sus) + 1e-4f && e->sus < 0.98f) e->stage = 1;
        break;
    case 4:   /* ENV RESET: fall to silence quickly (no click), forget the absorbed charge, attack */
        e->v -= e->v * e->cdump;
        if (e->v < 1e-3f) { e->v = e->u[0] = e->u[1] = e->u[2] = 0.0f; e->stage = 1; }
        return e->v;
    case 3:
        if (e->under > 0.0f) {
            e->v -= (e->v + e->under) * e->cr * e->fall;
            if (e->v <= 0.0f) { e->v = e->u[0] = e->u[1] = e->u[2] = 0.0f; e->stage = 0; return 0.0f; }
        } else e->v -= e->v * e->cr;
        if (e->v < 1e-6f && fabsf(e->u[0]) + fabsf(e->u[1]) + fabsf(e->u[2]) < 1e-5f) {
            e->v = e->u[0] = e->u[1] = e->u[2] = 0.0f;
            e->stage = 0;
        }
        break;
    default:
        return 0.0f;
    }
    for (int b = 0; b < 3; b++) {          /* the absorbed charge catching up, or giving itself back */
        float x = (e->v - e->u[b]) * e->ab[b];
        e->v -= x * e->ab_c[b];
        e->u[b] += x * e->ab_u[b];
    }
    return e->v;
}

/* ---- drift: a value that wanders to a new random target, every 0.4-2 s at Age 0, 0.3-1 s at 10 -- */

static inline float drift_tick(moono_drift_t *d, uint32_t *rng, int samples, float sr, float age) {
    d->countdown -= samples;
    if (d->countdown <= 0) {
        d->target = rnd(rng);
        d->countdown = (int)(((1.2f - 0.55f * age) + (0.8f - 0.45f * age) * rnd(rng)) * sr);
    }
    d->v += (d->target - d->v) * d->coef;
    return d->v;
}

/* ---- parameters ----------------------------------------------------------------------------- */

static void update_derived(moono_t *m) {
    env_times(&m->fenv, 1.82f, m->p[MP_F_ATTACK], m->p[MP_F_DECAY], m->p[MP_F_SUSTAIN], m->p[MP_F_RELEASE], m->sr);
    env_times(&m->aenv, 1.40f, m->p[MP_A_ATTACK], m->p[MP_A_DECAY], m->p[MP_A_SUSTAIN], m->p[MP_A_RELEASE], m->sr);
    m->fenv.dshape = 12.0f * (1.0f - m->p[MP_F_DSHAPE]);   /* turned down: percussive */
    m->aenv.dshape = 12.0f * (1.0f - m->p[MP_A_DSHAPE]);
    m->aenv.under = AMP_UNDER; m->aenv.fall = 0.8231f;   /* log2((1 + AMP_UNDER) / (0.5 + AMP_UNDER)) */
    m->aenv.loop = m->p[MP_A_LOOP] >= 0.5f; m->fenv.loop = m->p[MP_F_LOOP] >= 0.5f;
    float g = m->p[MP_GLIDE];
    m->g_att = 1.0f - expf(-1.0f / (0.003f * m->sr));   /* Para: an oscillator's gate opens in ~3 ms */
    /* Age: the drift glides to its targets in 0.7 s at 0, 0.3 s at 10 */
    for (int i = 0; i < 3; i++) m->drift[i].coef = 1.0f - expf(-(float)MOONO_CTRL / ((0.7f - 0.4f * m->p[MP_AGE]) * m->sr));
    m->glide_coef = g <= 0.0f ? 1.0f : 1.0f - expf(-1.0f / (0.001f * powf(10.0f, g * 3.3f) * 0.33f * m->sr));
}

static int nopts(const char *opts) {
    int n = 1;
    for (const char *c = opts; *c; c++) n += *c == ',';
    return n;
}

void moono_snap(moono_t *m, int id, float v) {
    moono_set(m, id, v);
    if (id < 0 || id >= MP_COUNT || !isfinite(v)) return;
    v = m->p[id];
    switch (id) {
    case MP_CUTOFF:    m->k_cut = m->s_cut = v; break;
    case MP_EMPHASIS:  m->k_emph = m->s_emph = v; break;
    case MP_CONTOUR:   m->k_contour = m->s_contour = v; break;
    case MP_DRIVE:     m->k_drive = m->s_drive = v; break;
    case MP_OSC2_TUNE: m->s_tune = v; break;
    case MP_PW:        m->s_pw = v; break;
    case MP_PW2:       m->s_pw2 = v; break;
    default: break;
    }
}

void moono_set(moono_t *m, int id, float v) {
    if (id < 0 || id >= MP_COUNT || !isfinite(v)) return;   /* NaN would stick in the filter */
    const char *opts = MOONO_PARAM_INFO[id].opts;
    v = opts ? clampf(floorf(v + 0.5f), 0.0f, (float)(nopts(opts) - 1)) : clampf(v, 0.0f, 1.0f);
    if (id == MP_VOICE && v != m->p[id]) { m->n1 = m->n2 = -1; m->pitch2 = m->pitch; m->pitch2_target = m->pitch_target; }
    m->p[id] = v;
    if (id == MP_OVERSAMPLE) {
        int os = v < 0.5f ? 1 : v < 1.5f ? 2 : 4;
        if (os != m->os) {
            m->os = os; m->fs = m->sr * os;
            m->dc_a = 1.0f - 2.0f * PI_F * DC_HZ / m->fs;   /* DC blocker */
            m->ac_a = expf(-2.0f * PI_F * AC_HZ / m->fs);
            m->sq_a = expf(-2.0f * PI_F * SQ_HZ / m->fs);
            m->sq_c = 1.0f - expf(-2.0f * PI_F * SQ_TOP_HZ / m->fs);
        }
    }
    update_derived(m);
}

float moono_get(const moono_t *m, int id) { return id >= 0 && id < MP_COUNT ? m->p[id] : 0.0f; }

int moono_param_index(const char *key) {
    for (int i = 0; i < MP_COUNT; i++)
        if (!strcmp(MOONO_PARAM_INFO[i].key, key)) return i;
    return -1;
}

int moono_set_by_key(moono_t *m, const char *key, const char *val) {
    int id = moono_param_index(key);
    if (id < 0 || !val) return 0;
    const char *opts = MOONO_PARAM_INFO[id].opts;
    char *end;
    float f = strtof(val, &end);
    int numeric = end != val && *end == 0;
    if (!opts) { if (numeric) moono_set(m, id, f); return numeric; }
    int i = 0;
    size_t n = strlen(val);
    for (const char *c = opts;; i++) {
        const char *e = strchr(c, ',');
        size_t len = e ? (size_t)(e - c) : strlen(c);
        if (len == n && !strncmp(c, val, n)) { moono_set(m, id, (float)i); return 1; }
        if (!e) break;
        c = e + 1;
    }
    if (numeric) { moono_set(m, id, f); return 1; }   /* an option index */
    return 0;
}

/* ---- init ----------------------------------------------------------------------------------- */

void moono_init(moono_t *m, float sr, uint32_t seed) {
    memset(m, 0, sizeof *m);
    m->lout_id = -1;
    m->sr = sr;
    m->rng = seed ? seed : 0x12345678u;
    m->os = 0;
    for (int i = 0; i < MP_COUNT; i++) m->p[i] = MOONO_PARAM_INFO[i].def;
    moono_set(m, MP_OVERSAMPLE, m->p[MP_OVERSAMPLE]);

    m->smooth_a = 1.0f - expf(-(float)MOONO_CTRL / (0.006f * sr));
    m->smooth_k = 1.0f - expf(-(float)MOONO_CTRL / (0.020f * sr));
    m->smooth_m = 1.0f - expf(-(float)MOONO_CTRL / (0.015f * sr));
    m->vel_c = 1.0f - expf(-1.0f / (0.002f * sr));                  /* per sample */
    m->vel_cs = 1.0f - expf(-(float)MOONO_CTRL / (0.002f * sr));    /* per tick */
    m->lfo_fade = 1.0f;
    m->bpm = 120.0f; m->beat = -1.0;
    m->lfo_rng = (seed ? seed : 0x12345678u) ^ 0x9e3779b9u;
    m->fm_rng = (seed ? seed : 0x12345678u) ^ 0x85ebca6bu;
    m->s_cut = m->p[MP_CUTOFF]; m->s_emph = m->p[MP_EMPHASIS]; m->s_contour = m->p[MP_CONTOUR];
    m->k_cut = m->p[MP_CUTOFF]; m->k_emph = m->p[MP_EMPHASIS]; m->k_contour = m->p[MP_CONTOUR]; m->k_drive = m->p[MP_DRIVE];
    m->s_drive = m->p[MP_DRIVE]; m->s_tune = m->p[MP_OSC2_TUNE]; m->s_pw = m->p[MP_PW]; m->s_pw2 = m->p[MP_PW2];
    m->s_bc = m->p[MP_BASS_COMP]; m->s_level = m->p[MP_LEVEL];
    m->s_l1 = m->p[MP_OSC1_LVL]; m->s_l2 = m->p[MP_OSC2_LVL];
    m->s_lsub = m->p[MP_SUB_LVL]; m->s_lnoise = m->p[MP_NOISE_LVL];

    m->pitch = m->pitch_target = 48.0f;
    m->pitch2 = m->pitch2_target = m->kt_note = 48.0f;
    m->n1 = m->n2 = -1; m->g1 = m->g2 = 1.0f;
    m->sub = m->sub2 = 1.0f;
    m->ph1 = 0.5f * (rnd(&m->rng) + 1.0f);
    m->ph2 = 0.5f * (rnd(&m->rng) + 1.0f);
    for (int i = 0; i < 4; i++) m->tol[i] = rnd(&m->rng);
    m->osc2_trim = rnd(&m->rng);
    for (int i = 0; i < 3; i++) {
        m->drift[i].v = m->drift[i].target = rnd(&m->rng);
        m->drift[i].countdown = (int)((0.5f + 0.5f * rnd(&m->rng)) * sr);
    }

    hb_design(&m->hb[0], 4, 7.0);              /* 4x first stage: wide transition, 15 taps */
    hb_design(&m->hb[1], 16, 8.0);             /* final stage: 63 taps, ~-80 dB */
    update_derived(m);
}

/* ---- notes ---------------------------------------------------------------------------------- */

static void stack_remove(moono_t *m, int note) {
    int j = 0;
    for (int i = 0; i < m->nstack; i++)
        if (m->stack[i] != note) m->stack[j++] = m->stack[i];
    m->nstack = j;
}

/* A Minimoog restarts its contours from wherever they are. AMP RESET / FILT RESET drop the amp /
 * filter contour to zero first (over ~2 ms, so it doesn't click), so every note hits the same. */
static void trigger(moono_t *m, int oscs) {   /* oscs: the oscillators taking a new note (1, 2: bits) */
    int st = m->p[MP_ENV_RESET] >= 0.5f ? 4 : 1;       /* Amp Reset */
    int fst = m->p[MP_F_RESET] >= 0.5f ? 4 : 1;        /* Filt Reset */
    float fd = m->p[MP_LFO_FADE] - 0.5f;               /* the LFO fades in (or out) again each note */
    if (fd < -0.01f) m->lfo_fade = 0.0f; else if (fd > 0.01f) m->lfo_fade = 1.0f;
    switch ((int)m->p[MP_LFO_TRIG]) {                  /* Elektron's trigger modes */
    case LFO_TRIG: case LFO_ONE: case LFO_HALF:
        m->lfo_ph = 0.0f; m->lfo_run = 1; m->lfo_sh = rnd(&m->lfo_rng); break;
    case LFO_HOLD: m->lfo_hold = m->lfo_out; break;
    default: break;
    }
    for (int i = 0; i < 3; i++) m->note_rnd[i] = rnd(&m->rng);   /* Age: this note's own tuning and cutoff */
    m->fenv.stage = m->fenv.v > 1e-3f ? fst : 1;
    m->aenv.stage = m->aenv.v > 1e-3f ? st : 1;
    if (m->p[MP_OSC_RESET] >= 0.5f) {                  /* Osc Reset: every attack the same */
        if (oscs & 1) { m->ph1 = 0.0f; m->sub = m->sub2 = 1.0f; }   /* (Duo/Para: the other one plays on) */
        if (oscs & 2) m->ph2 = 0.0f;
        /* the oscillators run into the filter all the time (the VCA after it): with the amp
         * closed, the filter forgets them too, so the attack starts from the same place. (A
         * note still sounding keeps it: no click.) */
        if (m->aenv.v < 1e-3f && oscs == 3) {
            memset(m->st, 0, sizeof m->st); memset(m->y_est, 0, sizeof m->y_est);
            m->ac_x = m->ac_y = m->sq_x = m->sq_y = 0.0f; memset(m->sq_e, 0, sizeof m->sq_e);   /* (and the coupling capacitors) */
            m->o2_prev = 0.0f; m->o2_res = 0.0f; m->dc_x = m->dc_y = 0.0f;
        }
    }
}

static int voice_mode(const moono_t *m) { return m->p[MP_OSC2_LO] >= 0.5f ? 0 : (int)m->p[MP_VOICE]; }   /* (Osc 2 an LFO: one note) */

/* Duo: the two newest held notes, the lower on Osc 1, the higher on Osc 2; one held: both on it */
static void duo_assign(moono_t *m) {
    if (m->nstack <= 0) return;
    int a = m->stack[m->nstack - 1], b = m->nstack > 1 ? m->stack[m->nstack - 2] : a;
    m->pitch_target = (float)(a < b ? a : b);
    m->pitch2_target = (float)(a < b ? b : a);
}

/* Para: a new note to the oscillator that's free (both free: both on it; both on one note: Osc 2),
 * else to the one that has held its note longest. Returns the oscillators that took it. */
static int para_on(moono_t *m, int note) {
    m->nage++;
    int take;
    if (note == m->n1 || note == m->n2) take = (note == m->n1 ? 1 : 0) | (note == m->n2 ? 2 : 0);   /* (played again: where it is) */
    else if (m->n1 < 0 && m->n2 < 0) take = 3;
    else if (m->n1 == m->n2) take = 2;
    else if (m->n1 < 0) take = 1;
    else if (m->n2 < 0) take = 2;
    else take = m->age1 <= m->age2 ? 1 : 2;
    if (take & 1) { m->n1 = note; m->age1 = m->nage; m->pitch_target = (float)note; }
    if (take & 2) { m->n2 = note; m->age2 = m->nage; m->pitch2_target = (float)note; }
    return take;
}

/* Mono: which held note sounds: the last pressed, the lowest (a
 * Minimoog's: hold a bass note and the ones tapped above it don't speak) or the highest */
static int mono_note(const moono_t *m) {
    const int pr = (int)m->p[MP_PRIO];
    int n = m->stack[m->nstack - 1];
    if (pr == 1) { for (int i = 0; i < m->nstack; i++) if (m->stack[i] < n) n = m->stack[i]; }
    else if (pr == 2) { for (int i = 0; i < m->nstack; i++) if (m->stack[i] > n) n = m->stack[i]; }
    return n;
}

void moono_note_on(moono_t *m, int note, int velocity) {
    if (velocity <= 0) { moono_note_off(m, note); return; }
    int was_held = m->nstack > 0;
    const int mode = voice_mode(m);
    const float t1 = m->pitch_target, t2 = m->pitch2_target;
    const int before = was_held && mode == 0 ? mono_note(m) : -1;
    stack_remove(m, note);
    if (m->nstack == MOONO_STACK) memmove(m->stack, m->stack + 1, MOONO_STACK - 1), m->nstack--;
    m->stack[m->nstack++] = (uint8_t)note;
    int oscs = 3;
    if (mode == 0 && was_held && m->p[MP_PRIO] >= 0.5f && mono_note(m) == before) return;   /* Low / High: not this one: held, silent */
    if (mode == 0) m->pitch_target = m->pitch2_target = (float)mono_note(m);
    else if (mode == 1) {
        duo_assign(m);
        if (was_held) oscs = (m->pitch_target != t1 ? 1 : 0) | (m->pitch2_target != t2 ? 2 : 0);
        if (!oscs) oscs = 3;
    } else {
        if (!was_held) m->n1 = m->n2 = -1;               /* (all released: a fresh start) */
        oscs = para_on(m, note);
        /* a free oscillator takes its note at once (it was fading: no glide in from silence) */
        if (m->p[MP_GLIDE] <= 0.0f || !was_held) { if (oscs & 1) m->pitch = m->pitch_target; if (oscs & 2) m->pitch2 = m->pitch2_target; }
    }
    m->vel = velocity / 127.0f;
    /* from silence the note takes its velocity at once; on a note still sounding (its release, a
     * legato line) the level glides there over ~2 ms: an accent after soft notes clicked (user
     * 2026-12-15, a melody's high accents; Osc Reset only hid it) */
    if (m->aenv.v < 1e-3f) m->vel_snap = 1;
    m->press = 0.0f;                                      /* a new pad starts unpressed */
    if (!was_held && m->p[MP_GLIDE] <= 0.0f) { m->pitch = m->pitch_target; m->pitch2 = m->pitch2_target; }
    if (!was_held || m->p[MP_LEGATO] < 0.5f) trigger(m, mode ? oscs : 3);
    m->gate = 1;
}

void moono_note_off(moono_t *m, int note) {
    stack_remove(m, note);
    const int mode = voice_mode(m);
    if (mode == 2) {                                      /* its oscillator goes; a held note none plays: it takes that */
        if (m->n1 == note) m->n1 = -1;
        if (m->n2 == note) m->n2 = -1;
        for (int k = 1; k <= 2; k++) {
            int *nk = k == 1 ? &m->n1 : &m->n2;
            if (*nk >= 0) continue;
            for (int i = m->nstack - 1; i >= 0; i--) {
                int s = m->stack[i];
                if (s == m->n1 || s == m->n2) continue;
                *nk = s;
                if (k == 1) { m->age1 = ++m->nage; m->pitch_target = (float)s; } else { m->age2 = ++m->nage; m->pitch2_target = (float)s; }
                break;
            }
        }
    }
    if (m->nstack > 0) {
        if (mode == 0) m->pitch_target = m->pitch2_target = (float)mono_note(m);            /* back to the held note, no retrigger */
        else if (mode == 1) duo_assign(m);
        return;
    }
    if (m->gate) {
        m->gate = 0;
        if (m->fenv.stage) m->fenv.stage = 3;
        if (m->aenv.stage) m->aenv.stage = 3;
    }
}

void moono_all_notes_off(moono_t *m) {
    m->nstack = 0;
    m->n1 = m->n2 = -1;
    m->gate = 0;
    if (m->fenv.stage) m->fenv.stage = 3;
    if (m->aenv.stage) m->aenv.stage = 3;
}

void moono_bend(moono_t *m, float semis) { if (isfinite(semis)) m->bend = semis; }
void moono_tempo(moono_t *m, float bpm, double beat) {
    if (isfinite(bpm) && bpm >= 20.0f && bpm <= 400.0f) m->bpm = bpm;
    m->beat = isfinite(beat) ? beat : -1.0;
}
float moono_lfo_value(const moono_t *m) { return (int)m->p[MP_LFO_TRIG] == LFO_HOLD ? m->lfo_hold : m->lfo_out; }

void moono_pressure(moono_t *m, float v) { if (isfinite(v)) m->press = clampf(v, 0.0f, 1.0f); }
void moono_modwheel(moono_t *m, float v) { if (isfinite(v)) m->wheel = clampf(v, 0.0f, 1.0f); }
int moono_sounding_note(const moono_t *m) { return m->nstack <= 0 ? -1 : voice_mode(m) == 0 ? mono_note(m) : m->stack[m->nstack - 1]; }

/* ---- ladder models ---------------------------------------------------------------------------
 * All three take x (the input in the ladder's units, ~1 = the knee), per-stage coefficients
 * G[i] = tan(pi fc_i / fs) and loop gain k, and return the 4th stage. State update is the
 * trapezoidal one: s' = 2y - s. */

#define PAIR_BIAS 0.10f   /* the input pair's offset: its 2nd harmonic (CA-72: -37..-32 dB) */

static inline float ladder_linear(moono_t *m, float x, const float *G, float k) {
    float a[4], b[4];
    for (int i = 0; i < 4; i++) { float d = 1.0f / (1.0f + G[i]); a[i] = G[i] * d; b[i] = m->st[i] * d; }
    float A = a[0] * a[1] * a[2] * a[3];
    float B = a[3] * (a[2] * (a[1] * b[0] + b[1]) + b[2]) + b[3];
    float y4 = (A * x + B) / (1.0f + k * A);
    float y = x - k * y4;
    for (int i = 0; i < 4; i++) { y = a[i] * y + b[i]; m->st[i] = 2.0f * y - m->st[i]; }
    return y;
}

/* CA-72 light: tanh at the input pair only, the loop solved by Newton on the pair's output. */
static inline float ladder_pair(moono_t *m, float x, const float *G, float k) {
    float a[4], b[4];
    for (int i = 0; i < 4; i++) { float d = 1.0f / (1.0f + G[i]); a[i] = G[i] * d; b[i] = m->st[i] * d; }
    float A = a[0] * a[1] * a[2] * a[3];
    float B = a[3] * (a[2] * (a[1] * b[0] + b[1]) + b[2]) + b[3];
    /* y4 = A*p + B, p = tanh(x - k*y4 + bias) - tanh(bias)  =>  solve p = f(v - q p) */
    const float tb = ftanh(PAIR_BIAS);
    float q = k * A, v = x - k * B + PAIR_BIAS;
    float p = m->y_est[0];
    for (int it = 0; it < 4; it++) {
        float u = v - q * p;
        float r = p - (ftanh(u) - tb);
        float d = 1.0f + q * ftanh_slope(u);
        float step = r / d;
        p -= step;
        if (fabsf(step) < 1e-5f) break;
    }
    m->y_est[0] = p;
    float y = p;
    for (int i = 0; i < 4; i++) { y = a[i] * y + b[i]; m->st[i] = 2.0f * y - m->st[i]; }
    return y;
}

/* Huovilainen's topology, solved zero-delay: each stage is y = s + G (tanh(in) - tanh(y)) and
 * shares tanh(y_i) with the next stage's input. Every tanh is linearized as v * T(v_est), which
 * makes the loop linear and solvable in closed form (Mystran); a second pass re-estimates from
 * the first pass's values. The input pair carries the bias. */
static inline float ladder_stages(moono_t *m, float x, const float *G, float k, int passes) {
    const float tb = ftanh(PAIR_BIAS);
    float *e = m->y_est;                       /* e[0] = pair input u, e[1..4] = y1..y4 */
    float y[5];
    for (int pass = 0; pass < passes; pass++) {
        float T0;
        if (fabsf(e[0]) < 1e-4f) T0 = ftanh_slope(PAIR_BIAS);
        else T0 = (ftanh(e[0] + PAIR_BIAS) - tb) / e[0];
        float T[5] = { T0, ftanh_ratio(e[1]), ftanh_ratio(e[2]), ftanh_ratio(e[3]), ftanh_ratio(e[4]) };
        float a[4], b[4];
        for (int i = 0; i < 4; i++) {
            float d = 1.0f / (1.0f + G[i] * T[i + 1]);
            a[i] = G[i] * T[i] * d;
            b[i] = m->st[i] * d;
        }
        float A = a[0] * a[1] * a[2] * a[3];
        float B = a[3] * (a[2] * (a[1] * b[0] + b[1]) + b[2]) + b[3];
        float u = (x - k * B) / (1.0f + k * A);
        y[0] = u;
        for (int i = 0; i < 4; i++) y[i + 1] = a[i] * y[i] + b[i];
        for (int i = 0; i < 5; i++) e[i] = y[i];
    }
    for (int i = 0; i < 4; i++) m->st[i] = 2.0f * y[i + 1] - m->st[i];
    return y[4];
}

/* ---- render --------------------------------------------------------------------------------- */

/* mixer units -> ladder units at DRIVE 0. Was 0.55: a full-level oscillator overdrove the ladder, so
 * high resonance smeared over two harmonics that beat once a cycle ("struggling to establish the
 * note"); 7 dB less, the resonance sings one harmonic, as Diva's Minimoog-style ladder measured.
 * The output takes it back: as loud as before. */
#define LADDER_IN   0.2475f
#define HISS        1.5e-5f   /* the mixer's own noise floor: the ladder sings from it */
/* keytracking's pivot: C1 (Move's naming; MIDI 36), as a Minimoog's keyboard voltage starts at its
 * bottom key: the cutoff as set there, higher notes brighter */
#define KT_PIVOT    36.0f
#define VEL_FILT_OCT 3.0f   /* Vel>Filt: velocity 1 -> up to 2 x this many octaves under the cutoff */
/* VELF, VELA, KTRK: the top of each knob reaches further, the low
 * end as before: x + x^3 (KTRK, VELF: 200% at full), VELA velocity^(x + 2x^3) (cubed at full). */
static inline float reach(float x) { return x + x * x * x; }
#define OUT_GAIN    1.4f      /* LEVEL 0.7 -> about -8 dBFS for one saw; the clip is a safety */

/* LFO Rate, free: 0.05 Hz .. 1 kHz. Up to 0.72 the curve it always had (0.05 .. 5.2 Hz, so the
 * presets keep their speed), then bending smoothly up into audio rate. */
#define LFO_FAST_HZ 20.0f
#define PINK_GAIN   0.280f     /* pink as loud as white at the output (measured: tests/host_sim.c) */
#define NOISE_GAIN  0.747f     /* white as loud as it was at Normal quality, now that it's the same at High */      /* above this the LFO runs per sample (audio rate) */
static float lfo_free_hz(float x) {
    float o = 9.3014f * x;
    if (x > 0.72f) { float u = x - 0.72f; o += 63.6f * u * u; }
    return 0.05f * exp2f(o);
}
/* LFO> / MOD>'s lists, as params.h LFO_DEST_OPTS / MOD_DEST_OPTS (-1: the LFO's own amount) */
static const int LFO_DEST_IDS[] = { MP_PW, MP_LEVEL, MP_OSC2_TUNE, MP_OSC1_LVL, MP_OSC2_LVL, MP_SUB_LVL, MP_NOISE_LVL,
                                    MP_EMPHASIS, MP_DRIVE, MP_CONTOUR, MP_PITCH, MP_OSC2_FFM,
                                    MP_DLY_TIME, MP_DLY_FDBK, MP_AGE, MP_DLY_SPACE };   /* (new ones last: saved sounds keep theirs) */
static const int MOD_DEST_IDS[] = { -1, MP_CUTOFF, MP_LFO_PITCH, MP_LFO_FILT, MP_LFO_RATE, MP_PW, MP_LEVEL, MP_EMPHASIS,
                                    MP_DRIVE, MP_CONTOUR, MP_OSC2_TUNE, MP_NOISE_LVL, MP_OSC2_FFM };
#define NLFO_DEST ((int)(sizeof LFO_DEST_IDS / sizeof *LFO_DEST_IDS))
#define NMOD_DEST ((int)(sizeof MOD_DEST_IDS / sizeof *MOD_DEST_IDS))
/* where a pushed control is read: its smoothed value, or the parameter itself (read where it's used) */
static float *mod_slot(moono_t *m, int id) {
    switch (id) {
    case MP_PW: return &m->s_pw;           case MP_LEVEL: return &m->s_level;     case MP_OSC2_TUNE: return &m->s_tune;
    case MP_OSC1_LVL: return &m->s_l1;     case MP_OSC2_LVL: return &m->s_l2;     case MP_SUB_LVL: return &m->s_lsub;
    case MP_NOISE_LVL: return &m->s_lnoise; case MP_EMPHASIS: return &m->s_emph;  case MP_DRIVE: return &m->s_drive;
    case MP_CONTOUR: return &m->s_contour; case MP_CUTOFF: return &m->s_cut;
    default: return id >= 0 && id < MP_COUNT ? &m->p[id] : NULL;
    }
}
/* push one control by d (engine units, its whole range = 1) for this tick, clamped; taken back by mod_undo */
static void mod_push(moono_t *m, int slot, int id, float d) {
    float *x = mod_slot(m, id);
    m->mod_ptr[slot] = x; m->mod_d[slot] = 0.0f;
    if (!x || d == 0.0f) return;
    float v = clampf(*x + d, 0.0f, 1.0f);
    m->mod_d[slot] = v - *x; *x = v;
}
static void mod_undo(moono_t *m) {
    for (int k = 1; k >= 0; k--) { if (m->mod_ptr[k]) *m->mod_ptr[k] -= m->mod_d[k]; m->mod_ptr[k] = NULL; m->mod_d[k] = 0.0f; }
}
static int opt_index(float v, int n) { int i = (int)(v + 0.5f); return i < 0 ? 0 : i >= n ? n - 1 : i; }

/* the LFO's wave at its phase, -1..1 */
static float lfo_wave(const moono_t *m) {
    switch ((int)m->p[MP_LFO_WAVE]) {
    case 0:  return 1.0f - 4.0f * fabsf(m->lfo_ph - 0.5f);                /* triangle */
    case 1:  return 2.0f * m->lfo_ph - 1.0f;                              /* saw, rising */
    case 2:  return m->lfo_ph < 0.5f ? 1.0f : -1.0f;                      /* square */
    default: return m->lfo_sh;                                            /* sample & hold */
    }
}

static void control_tick(moono_t *m) {
    const float a = m->smooth_a;
    /* The knobs you sweep glide through two 20 ms stages: an encoder sends a jump per
     * detent (up to an octave of cutoff when turned fast), and one short stage left a staircase. */
    const float ak = m->smooth_k;
    m->k_cut     += (m->p[MP_CUTOFF]    - m->k_cut)     * ak;  m->s_cut     += (m->k_cut     - m->s_cut)     * ak;
    m->k_emph    += (m->p[MP_EMPHASIS]  - m->k_emph)    * ak;  m->s_emph    += (m->k_emph    - m->s_emph)    * ak;
    m->k_contour += (m->p[MP_CONTOUR]   - m->k_contour) * ak;  m->s_contour += (m->k_contour - m->s_contour) * ak;
    m->k_drive   += (m->p[MP_DRIVE]     - m->k_drive)   * ak;  m->s_drive   += (m->k_drive   - m->s_drive)   * ak;
    m->s_tune    += (m->p[MP_OSC2_TUNE] - m->s_tune)    * a;
    m->s_pw      += (m->p[MP_PW]        - m->s_pw)      * a;
    m->s_pw2     += (m->p[MP_PW2]       - m->s_pw2)     * a;
    m->s_bc      += (m->p[MP_BASS_COMP] - m->s_bc)      * a;
    m->s_level   += (m->p[MP_LEVEL]     - m->s_level)   * a;
    m->s_l1      += (m->p[MP_OSC1_LVL]  - m->s_l1)      * a;
    m->s_l2      += (m->p[MP_OSC2_LVL]  - m->s_l2)      * a;
    m->s_lsub    += (m->p[MP_SUB_LVL]   - m->s_lsub)    * a;
    m->s_lnoise  += (m->p[MP_NOISE_LVL] - m->s_lnoise)  * a;

    /* (LFO> on Age: last tick's offset, as Age is read before the LFO runs) */
    const float age = m->lout_id == MP_AGE ? clampf(m->p[MP_AGE] + m->lout_d, 0.0f, 1.0f) : m->p[MP_AGE];
    float d1 = drift_tick(&m->drift[0], &m->rng, MOONO_CTRL, m->sr, age);
    float d2 = drift_tick(&m->drift[1], &m->rng, MOONO_CTRL, m->sr, age);
    float df = drift_tick(&m->drift[2], &m->rng, MOONO_CTRL, m->sr, age);

    /* modulation: LFO -1..1, faded in after a trigger, scaled by the Mod Ctrl source */
    const float dt = (float)MOONO_CTRL / m->sr;
    m->s_press += (m->press - m->s_press) * m->smooth_m;
    m->s_wheel += (m->wheel - m->s_wheel) * m->smooth_m;
    /* MOD>: the wheel (or pressure) pushes its control, before anything reads it; on LFO Amt it scales
     * the LFO (amount + : the wheel brings it in, all the way at full; - : the wheel takes it away) */
    const int msrc = (int)m->p[MP_MOD_SRC];
    const float mw = msrc == 1 ? m->s_press : msrc == 2 ? fmaxf(m->s_wheel, m->s_press) : m->s_wheel;
    const float mamt = (m->p[MP_MOD_AMT] - 0.5f) * 2.0f;
    const int mdest = MOD_DEST_IDS[opt_index(m->p[MP_MOD_DEST], NMOD_DEST)];
    float lfo_mult = 1.0f;
    if (mdest < 0) lfo_mult = mamt >= 0.0f ? 1.0f - mamt + mamt * mw : 1.0f + mamt * mw;
    else mod_push(m, 1, mdest, (mdest == MP_OSC2_TUNE ? mamt * fabsf(mamt) : mamt) * mw);   /* (a pitch: squared) */
    const int trig = (int)m->p[MP_LFO_TRIG], synced = m->p[MP_LFO_SYNC] >= 0.5f;
    float beats = 4.0f;
    if (synced) {
        int d = (int)(m->p[MP_LFO_RATE] * LFO_NDIVS);
        beats = LFO_DIVS[d < 0 ? 0 : d >= LFO_NDIVS ? LFO_NDIVS - 1 : d];
    }
    if (m->beat >= 0.0) m->beat += (double)m->bpm / 60.0 * dt;              /* between host updates */
    const float prev = m->lfo_ph;
    const float fhz = lfo_free_hz(m->p[MP_LFO_RATE]);
    /* audio rate: free, fast, and running (not One / Half / Hold): the render loop moves it per sample */
    m->lfo_fast = !synced && fhz > LFO_FAST_HZ && (trig == LFO_FREE || trig == LFO_TRIG);
    m->lfo_inc = fhz / m->sr;
    if (synced && m->beat >= 0.0 && trig != LFO_TRIG && trig != LFO_ONE && trig != LFO_HALF) {
        /* the transport runs: the phase is the beat's, so the LFO lands on the bar */
        double c = m->beat / beats;
        m->lfo_ph = (float)(c - floor(c));
        if (m->lfo_ph < prev) m->lfo_sh = rnd(&m->lfo_rng);
    } else if (m->lfo_fast) {
        /* audio rate: the render loop moves it */
    } else if ((trig != LFO_ONE && trig != LFO_HALF) || m->lfo_run) {
        float hz = synced ? m->bpm / 60.0f / beats : fhz;
        m->lfo_ph += hz * dt;
        float end = trig == LFO_HALF ? 0.5f : 1.0f;
        if ((trig == LFO_ONE || trig == LFO_HALF) && m->lfo_ph >= end) { m->lfo_ph = end >= 1.0f ? 0.0f : end; m->lfo_run = 0; }
        if (m->lfo_ph >= 1.0f) { m->lfo_ph -= floorf(m->lfo_ph); m->lfo_sh = rnd(&m->lfo_rng); }
    }
    float lfo = lfo_wave(m);
    m->lfo_out = lfo;
    if (trig == LFO_HOLD) lfo = m->lfo_hold;
    if (m->p[MP_LFO_POL] >= 0.5f) lfo = 0.5f * (lfo + 1.0f);           /* unipolar: 0..1 */
    /* Fade: the knob's distance from centre (0..1) is the time, 0.05 .. 3 s; left in, right out */
    float fd = (m->p[MP_LFO_FADE] - 0.5f) * 2.0f, ft = 0.05f + fd * fd * 3.0f;
    if (fd < -0.02f) { if (m->lfo_fade < 1.0f) m->lfo_fade = fminf(1.0f, m->lfo_fade + dt / ft); }
    else if (fd > 0.02f) { if (m->lfo_fade > 0.0f) m->lfo_fade = fmaxf(0.0f, m->lfo_fade - dt / ft); }
    else m->lfo_fade = 1.0f;
    float depth = m->lfo_fade * lfo_mult;
    /* LFO>: its control, by up to its whole range; at audio rate PW and Level per sample (below) */
    const int ldest = LFO_DEST_IDS[opt_index(m->p[MP_LFO_DEST], NLFO_DEST)];
    m->lmod_amt = depth * (m->p[MP_LFO_AMT] - 0.5f) * 2.0f;
    m->lmod_id = m->lfo_fast && (ldest == MP_PW || ldest == MP_LEVEL) && m->lmod_amt != 0.0f ? ldest : -1;
    const int lout = ldest == MP_AGE || ldest == MP_DLY_TIME || ldest == MP_DLY_FDBK || ldest == MP_DLY_SPACE;
    m->lout_id = lout ? ldest : -1;
    m->lout_d = lout ? m->lmod_amt * lfo : 0.0f;
    if (lout) m->mod_ptr[0] = NULL;
    /* on a pitch (Tune, Osc 2 Tune) the amount is squared: fine at the bottom (cents), the whole range
     * at the top */
    else if (m->lmod_id < 0) mod_push(m, 0, ldest, (ldest == MP_PITCH || ldest == MP_OSC2_TUNE ? m->lmod_amt * fabsf(m->lmod_amt) : m->lmod_amt) * lfo);
    else m->mod_ptr[0] = NULL;
    float lp = m->p[MP_LFO_PITCH], lf = m->p[MP_LFO_FILT], pf = m->p[MP_PRESS_FILT];
    m->fm_p = depth * lp * lp;                                            /* up to an octave */
    m->fm_f = depth * lf * lf * 5.0f;                                     /* up to 5 octaves of cutoff */
    const float l_tick = m->lfo_fast ? 0.0f : lfo;                        /* audio rate: per sample, below */
    float mod_semis = l_tick * m->fm_p * 12.0f;
    float mod_oct = l_tick * m->fm_f + m->s_press * pf * pf * 6.0f;
    const int lo2 = m->p[MP_OSC2_LO] >= 0.5f;
    if (lo2) {   /* Osc 2 in Lo: 0.5..8 Hz on 2TUN, sweeping the filter up to 3 octaves on 2LVL */
        m->lo_ph += 2.0f * exp2f((m->s_tune - 0.5f) * 4.0f) * dt;
        m->lo_ph -= floorf(m->lo_ph);
        mod_oct += osc_naive(m->lo_ph, (int)m->p[MP_OSC2_WAVE], 0.275f) * m->s_l2 * m->s_l2 * 3.0f;
    }

    /* pitch: glide was advanced per sample by the caller */
    const float tune = m->bend + mod_semis + (m->p[MP_PITCH] - 0.5f) * 48.0f;   /* bend, LFO, Tune */
    float note = m->pitch + tune, note2 = m->pitch2 + tune;
    /* Age, straight up to 10: each
     * oscillator drifts up to +-20 cents, Osc 2 sits up to 10 off, each note lands up to 8 cents off */
    float cents1 = age * (20.0f * d1 + 8.0f * m->note_rnd[0]);
    float cents2 = age * (20.0f * d2 + 10.0f * m->osc2_trim + 8.0f * m->note_rnd[1]);
    float oct2 = (m->s_tune - 0.5f) * 4.0f;                     /* Osc 2 Tune: +-24 semitones */
    float f1 = 440.0f * exp2f((note - 69.0f) / 12.0f + cents1 / 1200.0f);
    float f2 = 440.0f * exp2f((note2 - 69.0f) / 12.0f + oct2 + cents2 / 1200.0f);
    m->inc1 = clampf(f1 / m->fs, 0.0f, 0.45f);
    m->inc2 = clampf(f2 / m->fs, 0.0f, 0.45f);

    /* cutoff, octaves above 20 Hz */
    float env = m->fenv.v;
    if (m->vel_snap) m->vel_s = m->vel; else m->vel_s += (m->vel - m->vel_s) * m->vel_cs;
    float vf = m->p[MP_VEL_FILT];
    float amount = m->s_contour * m->s_contour * 9.0f * (1.0f - vf + vf * m->vel_s);
    if (m->p[MP_F_INVERT] >= 0.5f) amount = -amount;                   /* the contour closes it instead */
    /* and the cutoff itself: a soft note up to VEL_FILT_OCT octaves darker (full velocity: as set),
     * so velocity reaches the filter with Contour at 0 too */
    float oct = m->s_cut * 10.0f + amount * env + reach(vf) * VEL_FILT_OCT * (m->vel_s - 1.0f)
              + reach(m->p[MP_KEYTRACK]) * (m->kt_note - KT_PIVOT) / 12.0f
              + age * (0.2f * df + 0.14f * m->note_rnd[2]) + mod_oct;   /* wander +-15 %, each note +-10 % */
    float fc = 20.0f * exp2f(oct);
    float fmax = 0.45f * m->fs < 24000.0f * m->os ? 0.45f * m->fs : 24000.0f * m->os;
    fc = clampf(fc, 8.0f, fmax);
    m->fc_base = fc;
    m->g_base = tanf(PI_F * clampf(fc, 8.0f, 0.47f * m->fs) / m->fs);

    int n = MOONO_CTRL * m->os;
    for (int i = 0; i < 4; i++) {
        /* self-oscillating, the loop rings flat (45 cents at the top): pulled back into tune */
        float fi = fc * (1.0f + age * 0.025f * m->tol[i]) * exp2f(RES_TUNE * fmaxf(0.0f, moono_res_k(m->s_emph) - 3.9f));
        float G = tanf(PI_F * clampf(fi, 8.0f, 0.47f * m->fs) / m->fs);
        m->dG[i] = (G - m->G[i]) / n;
    }
    float k = moono_res_k(m->s_emph);
    if ((int)m->p[MP_FILTER] == FILTER_LINEAR && k > 3.95f) k = 3.95f;   /* a linear loop past 4 grows without bound */
    m->dk = (k - m->k) / n;
}

static void render_ctrl(moono_t *m, float *out) {
    control_tick(m);

    const int os = m->os, n = MOONO_CTRL * os;
    const int w1 = (int)m->p[MP_OSC1_WAVE], w2 = (int)m->p[MP_OSC2_WAVE];
    float pw = 0.5f - 0.45f * m->s_pw;          /* Osc 1's pulse width (LFO> at audio rate: per sample) */
    const int lmod = m->lmod_id;
    float tgain = 1.0f;                         /* LFO> on Level at audio rate: the level's gain, per sample */
    const float pw2 = 0.5f - 0.45f * m->s_pw2;  /* Osc 2's pulse width (0.275 at its default) */
    const float drive = powf(10.0f, m->s_drive * 24.0f / 20.0f);
    const float in_gain = LADDER_IN * drive;
    const int model = (int)m->p[MP_FILTER];
    const int passes = (int)m->p[MP_PASSES] + 1;
    const int lo2 = m->p[MP_OSC2_LO] >= 0.5f;   /* Osc 2 in Lo: a modulator only (control_tick), not heard */
    const float l1 = m->s_l1 * m->s_l1, l2 = lo2 ? 0.0f : m->s_l2 * m->s_l2;
    const int sync = m->p[MP_OSC_SYNC] >= 0.5f, pink = m->p[MP_NOISE_PINK] >= 0.5f;
    const float ls = m->s_lsub * m->s_lsub, ln = m->s_lnoise * m->s_lnoise;
    /* The mixer: past one full oscillator's worth, the sum goes into the filter scaled down to one
     * and comes back up after it, so turning up Osc 2 or Sub adds to the sound without squashing it
     * (the input pair saturating harder). DRIVE is what overdrives. */
    const float mixsum = l1 + l2 + ls * 1.3f, mixg = mixsum > 1.0f ? mixsum : 1.0f;
    const float mix_in = 1.0f / mixg;
    const float noise_a = 1.0f - expf(-2.0f * PI_F * 9000.0f / m->fs);
    const float pink_h = expf(-2.0f * PI_F * 30.0f / m->sr);

    /* base rate first: envelopes and glide for this tick (the cutoff above read the filter envelope
     * where the tick starts; the VCA reads the amp envelope per sample) */
    const float va = m->p[MP_VEL_AMP];
    /* DRIVE's loudness rise, mostly taken back (measured: up to +11 dB open, +2 dB at high
     * emphasis, where the loop already saturates). What is left: +1..+4 dB, driven feels louder. */
    const float rise_db = 12.0f * (1.0f - expf(-2.6f * m->s_drive)) * (1.0f - 0.8f * m->s_emph);
    const float comp = powf(10.0f, -0.7f * rise_db / 20.0f);
    const float vtarget = va > 0.0f ? powf(m->vel > 1e-4f ? m->vel : 1e-4f, va + 2.0f * va * va * va) : 1.0f;
    if (m->vel_snap) { m->vel_g = vtarget; m->vel_snap = 0; }
    const float vscale = m->s_level * m->s_level * OUT_GAIN * comp;
    float amp[MOONO_CTRL], ga1[MOONO_CTRL], ga2[MOONO_CTRL];
    const int mode = voice_mode(m);
    /* Para: an oscillator's gate, open while its note is held, closing at A Release when it's let go;
     * all let go, they stay as they are (the amp contour releases them together) */
    const float t1 = mode < 2 ? 1.0f : m->n1 >= 0 ? 1.0f : m->nstack ? 0.0f : m->g1;
    const float t2 = mode < 2 ? 1.0f : m->n2 >= 0 ? 1.0f : m->nstack ? 0.0f : m->g2;
    for (int i = 0; i < MOONO_CTRL; i++) {
        env_tick(&m->fenv);
        m->vel_g += (vtarget - m->vel_g) * m->vel_c;
        amp[i] = env_tick(&m->aenv) * m->vel_g * vscale;
        m->pitch += (m->pitch_target - m->pitch) * m->glide_coef;
        m->pitch2 += (m->pitch2_target - m->pitch2) * m->glide_coef;
        m->g1 += (t1 - m->g1) * (t1 > m->g1 ? m->g_att : m->aenv.cr);
        m->g2 += (t2 - m->g2) * (t2 > m->g2 ? m->g_att : m->aenv.cr);
        ga1[i] = m->g1; ga2[i] = m->g2;
    }
    if (mode == 0) { m->pitch2 = m->pitch; m->pitch2_target = m->pitch_target; }
    /* the filter tracks the higher note sounding (Para: of those held) */
    if (mode == 0) m->kt_note = m->pitch;
    else if (mode == 1) m->kt_note = fmaxf(m->pitch, m->pitch2);
    else if (m->n1 >= 0 || m->n2 >= 0) m->kt_note = m->n1 < 0 ? m->pitch2 : m->n2 < 0 ? m->pitch : fmaxf(m->pitch, m->pitch2);

    float os_buf[MOONO_CTRL * MOONO_MAX_OS];
    const int sw = (int)m->p[MP_SUB_WAVE];
    const int sq1 = SQUARISH(w1), sq2 = SQUARISH(w2), sqs = sw == 0 || sw == 3;
    const int fast = m->lfo_fast, uni = m->p[MP_LFO_POL] >= 0.5f;
    float rp = 1.0f, q = 1.0f, lfo_oct = 0.0f, Gm[4];
    const float ffm = m->p[MP_OSC2_FFM] * m->p[MP_OSC2_FFM] * 4.0f;   /* filter FM: octaves per unit of Osc 2 */
    /* its source: Osc 2 (0), noise (1), both (2, each at 0.7 so the depth stays about the same).
     * The noise: white through a one-pole, 20 Hz .. 20 kHz, at the base rate, scaled back to Osc 2's
     * level (a saw's RMS, 0.577) whatever its colour, so Colour changes the character, not the depth */
    const int fsrc = (int)(m->p[MP_FFM_SRC] + 0.5f);
    const float w_o2 = fsrc == 0 ? 1.0f : fsrc == 2 ? 0.7f : 0.0f, w_nz = fsrc == 0 ? 0.0f : fsrc == 2 ? 0.7f : 1.0f;
    const int ffm_on = ffm > 0.0f && (w_nz > 0.0f || !lo2);
    float nz_a = 0.0f, nz_g = 0.0f;
    if (ffm_on && w_nz > 0.0f) {
        const float nfc = fminf(20.0f * exp2f(m->p[MP_FFM_NCOL] * 10.0f), 0.45f * m->sr);
        nz_a = 1.0f - expf(-6.2831853f * nfc / m->sr);
        nz_g = w_nz * sqrtf((2.0f - nz_a) / nz_a);        /* white (RMS 0.577) -> 0.577 after the pole */
    }
    for (int i = 0; i < n; i++) {
        if (fast && i % os == 0) {             /* audio rate: the LFO moves on per base-rate sample */
            m->lfo_ph += m->lfo_inc;
            if (m->lfo_ph >= 1.0f) { m->lfo_ph -= floorf(m->lfo_ph); m->lfo_sh = rnd(&m->lfo_rng); }
            float w = lfo_wave(m);
            m->lfo_out = w;
            if (uni) w = 0.5f * (w + 1.0f);
            rp = exp2f(w * m->fm_p);
            lfo_oct = w * m->fm_f;
            float fi = clampf(m->fc_base * exp2f(lfo_oct), 8.0f, 0.47f * m->fs);
            q = m->fm_f > 0.0f ? tanf(PI_F * fi / m->fs) / m->g_base : 1.0f;
            if (lmod == MP_PW) pw = 0.5f - 0.45f * clampf(m->s_pw + w * m->lmod_amt, 0.0f, 1.0f);
            else if (lmod == MP_LEVEL) {
                float lv = clampf(m->s_level + w * m->lmod_amt, 0.0f, 1.0f);
                tgain = m->s_level > 1e-4f ? (lv * lv) / (m->s_level * m->s_level) : 0.0f;
            }
        }
        float dt1 = m->inc1, dt2 = m->inc2;
        if (fast) { dt1 = clampf(dt1 * rp, 0.0f, 0.45f); dt2 = clampf(dt2 * rp, 0.0f, 0.45f); }
        float p1 = m->ph1 + dt1;
        int wrapped = p1 >= 1.0f;
        if (wrapped) { p1 -= 1.0f; m->sub = -m->sub; if (m->sub > 0.0f) m->sub2 = -m->sub2; }
        m->ph1 = p1;
        float o1 = osc_sample(p1, dt1, w1, pw);
        float o2;
        if (lo2) {                              /* silent: just its phase on, ready for Lo off (no band-limiting to pay for) */
            float p2 = m->ph2 + dt2;
            if (p2 >= 1.0f) p2 -= 1.0f;
            m->ph2 = p2; o2 = 0.0f;
            m->o2_prev = osc_naive(p2, w2, pw2); m->o2_res = 0.0f;
        } else if (sync) o2 = osc2_sync(m, dt2, w2, pw2, wrapped ? 1.0f - p1 / dt1 : 2.0f);
        else {
            float p2 = m->ph2 + dt2;
            if (p2 >= 1.0f) p2 -= 1.0f;
            m->ph2 = p2;
            o2 = osc_sample(p2, dt2, w2, pw2);
            m->o2_prev = osc_naive(p2, w2, pw2); m->o2_res = 0.0f;   /* ready if Sync comes on */
        }

        /* the ladder's coefficients: as ramped, moved by the LFO at audio rate, and by Osc 2 (filter FM:
         * its wave, before its level, so a silent Osc 2 can still move the filter; Lo: not an oscillator) */
        const float *G = m->G;
        if (ffm_on) {
            if (nz_a > 0.0f && i % os == 0) m->fm_nz += (rnd(&m->fm_rng) - m->fm_nz) * nz_a;   /* base rate */
            const float src = (lo2 ? 0.0f : w_o2 * o2) + nz_g * m->fm_nz;
            float fi = clampf(m->fc_base * exp2f((fast ? lfo_oct : 0.0f) + src * ffm), 8.0f, 0.47f * m->fs);
            float qf = tanf(PI_F * fi / m->fs) / m->g_base;
            for (int j = 0; j < 4; j++) Gm[j] = m->G[j] * qf;
            G = Gm;
        } else if (fast && q != 1.0f) { for (int j = 0; j < 4; j++) Gm[j] = m->G[j] * q; G = Gm; }

        /* sub: a flip-flop on osc 1's reset, its steps band-limited with osc 1's own timing */
        float sb;
        if (sw == 0) {
            sb = m->sub;
            if (p1 < dt1) sb += m->sub * blep(p1, dt1);          /* the step just taken: h = 2*sub */
            else if (p1 > 1.0f - dt1) sb -= m->sub * blep(p1, dt1);   /* the step to come: h = -2*sub */
        } else if (sw == 3) {                                    /* two octaves down: the second flip-flop */
            sb = m->sub2;
            if (p1 < dt1 && m->sub > 0.0f) sb += m->sub2 * blep(p1, dt1);            /* it just flipped */
            else if (p1 > 1.0f - dt1 && m->sub < 0.0f) sb -= m->sub2 * blep(p1, dt1); /* it is about to */
        } else {
            /* in phase with the squares: their high half is where these are positive */
            float sp = sw < 3 ? 0.5f * p1 + (m->sub > 0.0f ? 0.0f : 0.5f)
                              : 0.25f * p1 + (m->sub > 0.0f ? 0.0f : 0.25f) + (m->sub2 > 0.0f ? 0.0f : 0.5f);
            if (sw == 1 || sw == 4) sb = 1.3f * sinf(6.2831853f * sp);
            else sb = 1.3f * tri_round(wrap1(sp + 0.25f));
        }

        float wn = rnd(&m->rng);
        /* the noise source moves at the base rate, whatever the Quality: oversampled, white spread
         * its energy past the audio band and came out 3 dB quieter at High (and pink changed colour) */
        if (i % os == 0) m->nz = wn;
        if (pink) {   /* Kellet's economy pink: three poles, within 0.5 dB of -3 dB/oct */
            if (i % os == 0) {   /* at the base rate its poles are made for */
                const float w0 = m->nz;
                m->pk[0] = 0.99765f * m->pk[0] + w0 * 0.0990460f;
                m->pk[1] = 0.96300f * m->pk[1] + w0 * 0.2965164f;
                m->pk[2] = 0.57000f * m->pk[2] + w0 * 1.0526913f;
                float pn = m->pk[0] + m->pk[1] + m->pk[2] + w0 * 0.1848f;
                /* a quarter of its energy was below 20 Hz (the level wandered 2:1, and 4 dB over white):
                 * 30 Hz high-pass, then white's level */
                m->pk_hy = pink_h * (m->pk_hy + pn - m->pk_hx); m->pk_hx = pn;
            }
            m->noise_lp += (m->pk_hy * PINK_GAIN - m->noise_lp) * noise_a;
        } else m->noise_lp += (m->nz - m->noise_lp) * noise_a;

        const float g1 = ga1[i / os], g2 = ga2[i / os];
        /* the squares apart: their edges rounded */
        float sq = 0.0f;
        if (sq1) { m->sq_e[0] += (o1 - m->sq_e[0]) * m->sq_c; m->sq_e[1] += (m->sq_e[0] - m->sq_e[1]) * m->sq_c; sq += g1 * l1 * m->sq_e[1]; o1 = 0.0f; }
        if (sq2) { m->sq_e[2] += (o2 - m->sq_e[2]) * m->sq_c; m->sq_e[3] += (m->sq_e[2] - m->sq_e[3]) * m->sq_c; sq += g2 * l2 * m->sq_e[3]; o2 = 0.0f; }
        if (sqs) { m->sq_e[4] += (sb - m->sq_e[4]) * m->sq_c; m->sq_e[5] += (m->sq_e[4] - m->sq_e[5]) * m->sq_c; sq += g1 * ls * m->sq_e[5]; sb = 0.0f; }
        float mix = g1 * (l1 * o1 + ls * sb) + g2 * l2 * o2 + ln * (1.7f * NOISE_GAIN) * m->noise_lp + HISS * wn;
        {   /* AC coupling: the squares' and the rest's */
            const float hq = m->sq_a * (m->sq_y + sq - m->sq_x); m->sq_x = sq; m->sq_y = hq;
            const float hy = m->ac_a * (m->ac_y + mix - m->ac_x); m->ac_x = mix; m->ac_y = hy;
            mix = hy + hq;
        }
        float x = mix * in_gain * mix_in;
        float k = m->k;
        float xb = x * (1.0f + k * m->s_bc * 0.5f);              /* bass compensation */

        float y;
        if (model == FILTER_LINEAR) y = ladder_linear(m, xb, G, k);
        else if (model == FILTER_PAIR) y = ladder_pair(m, xb, G, k);
        else y = ladder_stages(m, xb, G, k, passes);
        y *= mixg / LADDER_IN;

        /* DC blocker, VCA, level, soft clip: in the oversampled domain, so clipping is band-limited too */
        float yd = y - m->dc_x + m->dc_a * m->dc_y;
        m->dc_x = y; m->dc_y = yd;
        float v = yd * amp[i / os] * tgain;
        float av = fabsf(v);
        if (av > 0.7f) v = copysignf(0.7f + 0.3f * ftanh((av - 0.7f) / 0.3f), v);
        os_buf[i] = v;

        for (int j = 0; j < 4; j++) m->G[j] += m->dG[j];
        m->k += m->dk;
    }

    /* back to the base rate */
    float *base = out;
    if (os == 1) memcpy(base, os_buf, MOONO_CTRL * sizeof(float));
    else if (os == 2) {
        for (int i = 0; i < MOONO_CTRL; i++) {
            hb_push(&m->hb[1], os_buf[2 * i]);
            hb_push(&m->hb[1], os_buf[2 * i + 1]);
            base[i] = hb_out(&m->hb[1]);
        }
    } else {
        for (int i = 0; i < MOONO_CTRL; i++) {
            float h[2];
            for (int k2 = 0; k2 < 2; k2++) {
                hb_push(&m->hb[0], os_buf[4 * i + 2 * k2]);
                hb_push(&m->hb[0], os_buf[4 * i + 2 * k2 + 1]);
                h[k2] = hb_out(&m->hb[0]);
            }
            hb_push(&m->hb[1], h[0]);
            hb_push(&m->hb[1], h[1]);
            base[i] = hb_out(&m->hb[1]);
        }
    }
    mod_undo(m);                                /* LFO> / MOD>'s pushes: this tick's only */
}

/* Last line of defence: if anything ever makes the output non-finite, clear the audio state
 * (filter, decimators, smoothers, envelopes) instead of staying silent until a reload. */
static void recover(moono_t *m) {
    memset(m->st, 0, sizeof m->st);
    memset(m->y_est, 0, sizeof m->y_est);
    m->ac_x = m->ac_y = m->sq_x = m->sq_y = 0.0f; memset(m->sq_e, 0, sizeof m->sq_e);
    for (int i = 0; i < 2; i++) { memset(m->hb[i].buf, 0, sizeof m->hb[i].buf); m->hb[i].pos = 0; }
    m->dc_x = m->dc_y = 0.0f; m->noise_lp = 0.0f; m->fm_nz = 0.0f;
    m->s_cut = m->p[MP_CUTOFF]; m->s_emph = m->p[MP_EMPHASIS]; m->s_contour = m->p[MP_CONTOUR];
    m->k_cut = m->p[MP_CUTOFF]; m->k_emph = m->p[MP_EMPHASIS]; m->k_contour = m->p[MP_CONTOUR]; m->k_drive = m->p[MP_DRIVE];
    m->s_drive = m->p[MP_DRIVE]; m->s_tune = m->p[MP_OSC2_TUNE]; m->s_pw = m->p[MP_PW]; m->s_pw2 = m->p[MP_PW2];
    m->s_bc = m->p[MP_BASS_COMP]; m->s_level = m->p[MP_LEVEL];
    m->s_l1 = m->p[MP_OSC1_LVL]; m->s_l2 = m->p[MP_OSC2_LVL];
    m->s_lsub = m->p[MP_SUB_LVL]; m->s_lnoise = m->p[MP_NOISE_LVL];
    for (int i = 0; i < 4; i++) { m->G[i] = 0.0f; m->dG[i] = 0.0f; }
    m->k = m->dk = 0.0f;
    moono_env_t *e[2] = { &m->fenv, &m->aenv };
    for (int i = 0; i < 2; i++) { e[i]->v = 0.0f; memset(e[i]->u, 0, sizeof e[i]->u); if (e[i]->stage == 4) e[i]->stage = 1; }
    if (!isfinite(m->pitch)) m->pitch = m->pitch_target = 48.0f;
    if (!isfinite(m->pitch2)) m->pitch2 = m->pitch2_target = m->pitch;
    if (!isfinite(m->g1)) m->g1 = 1.0f;
    if (!isfinite(m->g2)) m->g2 = 1.0f;
    if (!isfinite(m->ph1)) m->ph1 = 0.0f;
    if (!isfinite(m->ph2)) m->ph2 = 0.0f;
    update_derived(m);
}

const float *moono_fx_params(const moono_t *m, float *q) {
    memcpy(q, m->p, sizeof(float) * MP_COUNT);
    if (m->lout_id == MP_DLY_TIME || m->lout_id == MP_DLY_FDBK || m->lout_id == MP_DLY_SPACE)
        q[m->lout_id] = clampf(q[m->lout_id] + m->lout_d, 0.0f, 1.0f);
    return q;
}

void moono_render(moono_t *m, float *out, int frames) {
    int done = 0;
    while (done < frames) {
        if (m->outq_pos >= m->outq_n) {
            render_ctrl(m, m->outq);
            float sum = 0.0f;
            for (int i = 0; i < MOONO_CTRL; i++) sum += m->outq[i] * 0.0f;   /* NaN or inf anywhere -> NaN */
            if (sum != 0.0f || sum != sum) { recover(m); memset(m->outq, 0, sizeof m->outq); }
            m->outq_n = MOONO_CTRL;
            m->outq_pos = 0;
        }
        int take = m->outq_n - m->outq_pos;
        if (take > frames - done) take = frames - done;
        memcpy(out + done, m->outq + m->outq_pos, (size_t)take * sizeof(float));
        m->outq_pos += take;
        done += take;
    }
}
