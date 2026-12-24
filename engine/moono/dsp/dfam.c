#include "dfam.h"
#include "west_osc.h"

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
/* rtanh, anti-aliased (first-order: its antiderivative's change over the sample's; Bongo's output, 2026-12-22: the plain curve,
 * driven at 88.2 kHz, folded harmonics past 44 kHz back, -59 dB at Volume 0.4). F = x^2 / 18 + (4/3) ln(1 + x^2 / 3), straight past 3 */
static inline double rtanh_F(double x) {
    const double a = fabs(x); if (a > 3.0) return 2.3483924814931505 + (a - 3.0);
    const double t = x * x; return t / 18.0 + (4.0 / 3.0) * log1p(t / 3.0);
}
static inline float rtanh_aa(float u, float *u1) {
    const double a = u, b = *u1, dx = a - b; *u1 = u;
    return fabs(dx) < 1e-5 ? rtanh(0.5f * (u + (float)b)) : (float)((rtanh_F(a) - rtanh_F(b)) / dx);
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
#define W_MR_LO_A -1.7013f                /* West's mod osc, Range Low: 0.31 .. 98 Hz with the comp osc at its knob's pitch (`modosc` had its keys an octave up;
                                             * it follows the keys: Low Growl's sidebands 2026-12-21, half ours) */
#define W_MR_LO_B 8.3235f
#define W_MR_HI_A 7.2959f
#define W_MR_HI_B 5.5641f
/* ... High, by measurement (2026-12-21: `modoschi`, `modtrack2`, AM Ring's sidebands; user: AM Ring "ours plays slightly higher notes"):
 * the knob (CC 0..127) to log2 Hz with the comp osc at its knob's own pitch, log-linear between (the line above was 4-9 percent off at the bottom) */
#define W_HI_N 11
static const float W_HI_CC[W_HI_N] = { 0, 7, 13, 16, 32, 40, 64, 88, 96, 112, 127 };
static const float W_HI_L2[W_HI_N] = { 7.0334, 7.4806, 7.8170, 7.9796, 8.7515, 9.1022, 10.0876, 11.0827, 11.4435, 12.2473, 13.0008 };
static float west_mhi(float x) {
    const float c = x * 127.0f; int i = 0;                     /* (past 0 or 1: the end segments straight on; a CV can take it there) */
    while (i < W_HI_N - 2 && c > W_HI_CC[i + 1]) i++;
    return W_HI_L2[i] + (W_HI_L2[i + 1] - W_HI_L2[i]) * (c - W_HI_CC[i]) / (W_HI_CC[i + 1] - W_HI_CC[i]);
}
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
        [DF_WEST] = 0.0f, [DF_TIMBRE] = 0.0f, [DF_SYMMETRY] = 0.5f, [DF_FMAM] = 0.0f, [DF_LPG] = 1.0f, [DF_VACTROL] = 1.0f, [DF_DW_MEG] = 0.5f, [DF_DW_LCV] = 0.7f,
        [DF_WAVESHAPE] = 2.0f, [DF_WAVEMIX] = 0.0f, [DF_MODWAVE] = 0.0f,
        [DF_W_ATTACK] = 1.0f, [DF_W_SUSTAIN] = 1.0f, [DF_W_DECAY] = 1.0f, [DF_W_ENVMODE] = 1.0f,
        [DF_W_G2LVL] = 0.0f, [DF_W_G2CV] = 0.5f, [DF_W_G2MODE] = 1.0f, [DF_W_G2SRC] = 0.0f, [DF_W_G2VAC] = 1.0f, [DF_W_MRANGE] = 0.0f,
        [DF_W_PPER] = 0.5f, [DF_W_PTRIG] = 0.0f, [DF_W_PMODE] = 0.0f, [DF_W_PCV] = 0.0f, [DF_W_G1SRC] = 0.0f, [DF_W_G2CVSRC] = 0.0f, [DF_W_ETRIG] = 0.0f, [DF_W_Q1] = 1.0f, [DF_W_Q2] = 0.0f,
        [DF_W_GLIDE] = 0.0f, [DF_W_VG1] = 0.5f, [DF_W_VG2] = 0.5f, [DF_W_MFINE] = 0.5f, [DF_W_CFINE] = 0.5f, [DF_W_MPCV] = 0.5f, [DF_W_MMCV] = 0.5f, [DF_W_CPCV] = 0.5f, [DF_W_CTCV] = 0.5f,
        [DF_W_S2MP] = BS_OFF, [DF_W_S2MM] = BS_OFF, [DF_W_S2CP] = BS_OFF, [DF_W_S2CT] = BS_OFF, [DF_W_S2G1] = BS_OFF, [DF_W_S2G2] = BS_OFF, [DF_W_S2PP] = BS_OFF,
        [DF_W_A2MP] = 0.5f, [DF_W_A2MM] = 0.5f, [DF_W_A2CP] = 0.5f, [DF_W_A2CT] = 0.5f, [DF_W_A2G1] = 0.5f, [DF_W_A2G2] = 0.5f, [DF_W_A2PP] = 0.5f, [DF_W_MKBD] = 1.0f, [DF_W_CKBD] = 1.0f,
        [DF_W_ST1] = 0.0f, [DF_W_ST2] = 0.25f, [DF_W_ST3] = 0.5f, [DF_W_ST4] = 0.75f, [DF_W_ST5] = 1.0f,   /* (a staircase: heard as soon as it's patched) */
        [DF_W_SP1] = 1.0f, [DF_W_SP2] = 1.0f, [DF_W_SP3] = 1.0f, [DF_W_SP4] = 1.0f, [DF_W_SP5] = 1.0f, [DF_W_SADV] = 1.0f, [DF_W_SLEN] = 2.0f, [DF_W_ROOT] = 0.0f, [DF_W_SQNT] = 0.0f, [DF_W_SCALE] = 4095.0f, [DF_DW_ABSB] = 0.4f, [DF_W_SRST] = 0.0f, [DF_DWEST] = 0.0f,
    };
    memcpy(p, D, sizeof D);
}

#define WO_LV 16
#ifndef WO_PTS
#define WO_PTS 16                           /* (points to the top harmonic's cycle, at least: 4 let -45 dB of tones of its own through at 1760 Hz; 8 left the
                                               * cubic's images at -48 dB, Timbre 0.8 at 880 Hz, heard with Gate 1 open (2026-12-22): 16, -85 dB or under) */
#endif
#define WO_SZ (WO_PTS * 1028 + 16 * 8)       /* (room for every size: 2 x 256, 2 x 128 .. harmonics x WO_PTS, rounded up) */
#ifndef W_OSC_TOP
#define W_OSC_TOP 20000.0f
#endif
static float wo_f[WO_T][WO_SZ], wo_p[3][WO_OCT][WO_SZ];
static int wo_n[WO_LV], wo_k[WO_LV], wo_off[WO_LV], wo_ok;
static void wo_ifft(float *xr, float *xi, int n) {                    /* (in place, inverse, unscaled) */
    for (int i = 1, j = 0; i < n; i++) {
        int b = n >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b;
        if (i < j) { float t = xr[i]; xr[i] = xr[j]; xr[j] = t; t = xi[i]; xi[i] = xi[j]; xi[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double a = 2.0 * M_PI / len;
        for (int i = 0; i < n; i += len) for (int k = 0; k < len / 2; k++) {
            const float c = (float)cos(a * k), sn = (float)sin(a * k), ur = xr[i + k + len / 2], ui = xi[i + k + len / 2];
            const float tr = ur * c - ui * sn, ti = ur * sn + ui * c;
            xr[i + k + len / 2] = xr[i + k] - tr; xi[i + k + len / 2] = xi[i + k] - ti; xr[i + k] += tr; xi[i + k] += ti;
        }
    }
}
/* one table, all sizes: harmonic k = C[k] cos + S[k] sin (k from 1; kmax of them) */
static void wo_make(float *t, const float *C, const float *S, int kmax) {
    static float xr[WO_PTS * WO_K], xi[WO_PTS * WO_K];
    for (int lv = 0; lv < WO_LV; lv++) {
        const int n = wo_n[lv], km = wo_k[lv] < kmax ? wo_k[lv] : kmax;
        memset(xr, 0, sizeof xr); memset(xi, 0, sizeof xi);
        for (int k = 1; k <= km && k < n / 2; k++) { xr[k] = C[k - 1]; xi[k] = -S[k - 1]; }   /* (Re((C - iS) e^{ikx}) = C cos + S sin) */
        wo_ifft(xr, xi, n);
        float *o = t + wo_off[lv];
        for (int i = 0; i < n; i++) o[i] = xr[i];
        o[n] = o[0];
    }
}

#define W_LOWCUT 15.7f
#define W_ALLPASS 925.0f
static void wo_unlowcut(float *C, float *S, float f0) {
    for (int k = 0; k < WO_K; k++) { const float x = (k + 1) * f0 / W_LOWCUT, c = C[k], sn = S[k]; C[k] = c - sn / x; S[k] = sn + c / x; }
}
static void wo_build(void) {
    if (wo_ok) return;
    for (int lv = 0, off = 0; lv < WO_LV; lv++) {
        const long k = lrint(WO_K * pow(2.0, -0.5 * lv)); int n = 16;
        wo_k[lv] = k < 1 ? 1 : (int)k; while (n < WO_PTS * wo_k[lv]) n <<= 1;
        wo_n[lv] = n; wo_off[lv] = off; off += n + 1;
    }
    static float C[WO_K], S[WO_K];
    for (int i = 0; i < WO_T; i++) {                                   /* (the Timbre rows: C2) */
        memcpy(C, WO_FC + i * WO_K, sizeof C); memcpy(S, WO_FS + i * WO_K, sizeof S); wo_unlowcut(C, S, WO_OCT_HZ[1]);
        wo_make(wo_f[i], C, S, WO_K);
    }
    for (int s = 0; s < 3; s++) for (int o = 0; o < WO_OCT; o++) {
        for (int k = 0; k < WO_K; k++) { const float m = WO_PM[(s * WO_OCT + o) * WO_K + k], ph = WO_PP[s * WO_K + k]; C[k] = m * cosf(ph); S[k] = -m * sinf(ph); }
        wo_unlowcut(C, S, WO_OCT_HZ[o]);                                /* (the shapes: each octave at its own pitch) */
        wo_make(wo_p[s][o], C, S, WO_K);
    }
    wo_ok = 1;
}
static inline int wo_level(float hz, float top) {
    int lv = 0; while (lv < WO_LV - 1 && (float)wo_k[lv] * hz > top) lv++; return lv;
}
/* a table read: cubic (Hermite, 4 points), as straight lines between short tables' points made tones of their own (-37 dB) */
static inline float wo_read(const float *t, int lv, float ph) {
    const int n = wo_n[lv], m = n - 1; const float x = ph * (float)n; const int i = (int)x; const float f = x - (float)i; t += wo_off[lv];
    const float y0 = t[(i - 1) & m], y1 = t[i & m], y2 = t[(i + 1) & m], y3 = t[(i + 2) & m];
    const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}
/* STAGES quantized: a pitch b (log2 Hz) and what STAGES adds to it (octaves): that in semitones (q 1), or to the
 * nearest note of the scale (q 2, mask: bit n = C + n in it; the nearest, a tie the lower) */
#define W_SQ_OCT 2.0f   /* (STAGES quantized: its range, octaves) */
static inline float west_sq(float b, float add, int q, int mask) {
    int o = (int)lroundf(add * 12.0f);
    if (q == 2 && (mask & 4095) && (mask & 4095) != 4095) {
        const int at = (int)lroundf(12.0f * (b - 7.031359905f)) + o;   /* (semitones from a C) */
        for (int k = 0; k < 12; k++) {
            if (mask & (1 << (((at - k) % 12 + 12) % 12))) { o -= k; break; }
            if (mask & (1 << (((at + k) % 12 + 12) % 12))) { o += k; break; }
        }
    }
    return b + (float)o / 12.0f;
}

static inline float wo_mix(float m) {
    static const float X[5] = { 0.0f, 0.252f, 0.504f, 0.756f, 1.0f }, Y[5] = { 0.0f, 0.124f, 0.44f, 0.755f, 1.0f };
    m = clampf(m, 0.0f, 1.0f); int i = 0; while (i < 3 && m > X[i + 1]) i++;
    return Y[i] + (Y[i + 1] - Y[i]) * (m - X[i]) / (X[i + 1] - X[i]);
}
/* the oscillator at phase ph (any), its pitch hz, Timbre t (0..1), the shape's share w (wo_mix), the shape */

static inline float west_mod(float ph, float dt, int wave) {
    if (wave == 0) return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
    if (wave == 1) return vco(ph, dt, 1);
    return 2.0f * ph - 1.0f - blep(ph, dt);
}

#define WM_N 2048
#define WM_LV 8
static float wm_tab[3][WM_LV][WM_N + 1];
static void wm_build(void) {
    static int built;
    if (built) return;
    for (int l = 0; l < WM_LV; l++) {
        const int K = 1 << l;
        for (int i = 0; i <= WM_N; i++) {
            const double t = 2.0 * M_PI * (double)(i % WM_N) / WM_N; double tri = 0, sq = 0, saw = 0;
            for (int k = 1; k <= K; k++) {
                const double g = pow((double)k, -0.3);
                if (k & 1) { tri -= g * 8.0 / (M_PI * M_PI * k * k) * cos(k * t); sq += g * 4.0 / (M_PI * k) * sin(k * t); }
                saw -= g * 2.0 / (M_PI * k) * sin(k * t);
            }
            wm_tab[0][l][i] = (float)tri; wm_tab[1][l][i] = (float)sq; wm_tab[2][l][i] = (float)saw;
        }
    }
    built = 1;
}
static inline float west_modc(float ph, float hz, int wave) {
    int l = WM_LV - 1;
    while (l > 0 && (float)(1 << l) * hz > 20000.0f) l--;
    const float x = ph * WM_N; const int i = (int)x; const float f = x - i, *t = wm_tab[wave][l];
    return t[i] + f * (t[i + 1] - t[i]);
}

#ifndef WE_T_INIT
#ifndef WE_A127
#define WE_A127 0.004f
#endif
static const float WE_T[3][5] = { { 11.5f, 1.138f, 0.2884f, 0.0608f, WE_A127 },   /* attack: 0 to full */
                                  { 8.85f, 0.899f, 0.1956f, 0.0335f, 0.001f },
                                  { 10.5f, 1.040f, 0.2171f, 0.0243f, 0.001f } };   /* decay: full to 0 (the 0 knots from a long take, 2026-12-21) */
#else
static const float WE_T[3][5] = WE_T_INIT;
#endif
static inline float west_env_t(int st, float s) {
    const float u = clampf(s, 0.0f, 1.0f) * 127.0f / 32.0f;                 /* (the knots at 0 32 64 96, then 127) */
    int i = (int)u; if (i > 3) i = 3; const float f = i < 3 ? u - (float)i : (u - 3.0f) * (32.0f / 31.0f);
    return WE_T[st][i] * powf(WE_T[st][i + 1] / WE_T[st][i], f);
}

#ifndef WE_DRIVE
#define WE_DRIVE 1.736f
#define WE_FLOOR 0.2252f
#define WE_POW 2.255f
#define WE_KNEE 0.509f
#endif

#define WP_RISE_S 0.0135f
#ifndef WP_SYNC_FALL
#define WP_SYNC_FALL 0.88f                 /* (Sync: the fall this share of the note value: `pulser`, the keyboard take, refit with the gate's threshold) */
#endif
#ifndef WP_DEAD_S
#define WP_DEAD_S 0.007f                   /* (Free: a rest, shut, before it starts again: s, at most 80 % of a cycle) */
#endif
#ifndef WP_SNAP_S
#define WP_SNAP_S 0.0004f
#endif
#ifndef WP_GATE_RISE_S
#define WP_GATE_RISE_S 0.00005f
#endif

#ifndef WE_SELF_K
#define WE_SELF_K 0.955f
#endif
#ifndef WE_SELF_A127
#define WE_SELF_A127 0.0007f
#endif
#ifndef WE_SELF_D127
#define WE_SELF_D127 0.0085f               /* (Self: the decay at the slider's top) */
#endif
#ifndef WE_SELF_RISE_S
#define WE_SELF_RISE_S 0.00003f
#endif
#ifndef WP_FAST_CYC
#define WP_FAST_CYC 0.02f
#endif
#ifndef WP_F_RISE_S
#define WP_F_RISE_S 0.00005f
#endif
#ifndef WP_F_DEAD_S
#define WP_F_DEAD_S 0.006f
#endif
#ifndef WP_F_GATE_S
#define WP_F_GATE_S 0.0001f
#endif
#ifndef WP_RISE_K
#define WP_RISE_K 0.033f                   /* (a fast cycle's rise: this share of it: `pulsefree`, its cycles' shapes at Period 64, 96, 127 within 1.8 dB) */
#endif
#define WP_CV_OCT 1.0f
#ifndef WP_POW
#define WP_POW 1.505f                       /* (into a gate: its level ~ (the ramp over a threshold) ^ this, no push past full as the envelope's: `pulser`, `pulsefree`) */
#endif
#ifndef WP_FLOOR
#define WP_FLOOR 0.054f
#endif
static inline float west_pulse_lit(float v) { return powf(clampf((v - WP_FLOOR) / (1.0f - WP_FLOOR), 0.0f, 1.0f), WP_POW); }
static const float WP_CYC[5] = { 7.35f, 1.499f, 0.492f, 0.100f, 0.0093f };   /* Free's cycle, s, at Period 0, 32, 64, 96, 127 */
static float west_pulse_cyc(float x) {
    const float k = clampf(x, 0.0f, 1.0f) * 127.0f; const int i = k >= 96.0f ? 3 : (int)(k / 32.0f);
    const float lo = 32.0f * i, w = i == 3 ? 31.0f : 32.0f;
    return WP_CYC[i] * powf(WP_CYC[i + 1] / WP_CYC[i], (k - lo) / w);
}
#define WP_NSYNC 14
static const float WP_SYNC_BEATS[WP_NSYNC] = { 12.0f, 8.0f, 6.0f, 4.0f, 3.0f, 2.0f, 1.5f, 1.0f, 2.0f / 3.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f };
#ifndef WE_RISE_S
#define WE_RISE_S 0.0005f
#endif
#ifndef WE_TAIL_MIX
#define WE_TAIL_MIX 0.1f
#define WE_TAIL_S 0.010f
#endif
#ifndef WE_FALL_S
#define WE_FALL_S 0.001f
#endif
static inline float west_gate(float c) {
    if (WE_KNEE > 0.0f && c > 1.0f - WE_KNEE) c = 1.0f - WE_KNEE + WE_KNEE * tanhf((c - 1.0f + WE_KNEE) / WE_KNEE);
    const float g = clampf((c - WE_FLOOR) / (1.0f - WE_FLOOR), 0.0f, 1.0f); return powf(g, WE_POW);
}
/* its FM: linear (Hz added), the bend a share of the complex osc's own pitch, so the same in every register,
 *  the
 * knob's first 11 % doing nothing: the triangle's fundamental bends 0.28 f ((m - 0.11) / 0.89)^0.75; its peak is pi^2 / 8
 * of its fundamental, so 0.345 f at full */
#define W_FM_RATIO 0.345f
#ifndef DW_FM_I
#define DW_FM_I 4.0f                       /* Dromo WEST: FM's index at full, on the mod osc's Hz */
#endif

#define W_CV_K 0.92f

#define W_CP_N 16
static const float W_CP_HZ[W_CP_N] = { 130.9f, 184.9f, 252.8f, 333.4f, 433.5f, 552.6f, 695.3f, 876.3f, 1098.4f, 1375.4f, 1742.0f, 2218.3f, 2861.9f, 3796.1f, 5173.2f, 7465.6f };
static float w_cp_l2[W_CP_N];
static float west_cp_l2(float k) {                    /* the knob (0..1, beyond: straight on) -> log2 Hz */
    const float c = k * 127.0f / 8.0f; int i = (int)floorf(c); if (i < 0) i = 0; if (i > W_CP_N - 2) i = W_CP_N - 2;
    return w_cp_l2[i] + (w_cp_l2[i + 1] - w_cp_l2[i]) * (c - (float)i);
}
static float west_cp_k(float l2) {
    int i = 0; while (i < W_CP_N - 2 && l2 > w_cp_l2[i + 1]) i++;
    return ((float)i + (l2 - w_cp_l2[i]) / (w_cp_l2[i + 1] - w_cp_l2[i])) * 8.0f / 127.0f;
}

#define W_G1_K 6.64f

#ifndef W_ENV_K
#define W_ENV_K 0.75f
#endif
static inline float west_fm_hz(float k, float f) { return k <= 0.11f ? 0.0f : W_FM_RATIO * f * powf((k - 0.11f) / 0.89f, 0.75f); }
static inline float west_osc(float ph, float hz, float t, float w, int shape, float top) {
    ph -= floorf(ph); const int lv = wo_level(hz, top);
    t = clampf(t, 0.0f, 1.0f);                                      /* (once, for the leak's too: a Timbre far under 0, the comp osc into its own
                                                                     * TIMBRE, grew it without end, 2026-12-22) */
    const float pos = t * (127.0f / 2.0f); int i = (int)pos; if (i > WO_T - 2) i = WO_T - 2;
    const float ft = fminf(pos - (float)i, 1.0f), a = wo_read(wo_f[i], lv, ph);
    float y = a + ft * (wo_read(wo_f[i + 1], lv, ph) - a);
    if (w > 0.0f) {
        const float op = clampf(log2f(fmaxf(hz, 1.0f) / WO_OCT_HZ[0]), 0.0f, (float)(WO_OCT - 1)); int o = (int)op; if (o > WO_OCT - 2) o = WO_OCT - 2;
        const float fo = op - (float)o, b = wo_read(wo_p[shape][o], lv, ph), sh = b + fo * (wo_read(wo_p[shape][o + 1], lv, ph) - b);
        /* (the folded sine a shape carries: WO_LEAK at Timbre 0, less once the folder works: a settled take 2026-12-21, Timbre 32..126
         * alike, Triangle 0.47, Square 0.49, Pulse 0.57 (Triangle and Pulse from 10 / 10 % off to 2-4); eased over Timbre 0..16,
         * unmeasured between, where the folder starts to act) */
        static const float LEAK_HI[3] = { 0.47f, 0.49f, 0.57f };
        const float lk = LEAK_HI[shape] + (WO_LEAK[shape] - LEAK_HI[shape]) * fmaxf(0.0f, 1.0f - t * (127.0f / 16.0f));

        y = (1.0f - w) * y + w * (lk * wo_read(wo_f[0], lv, ph) + sh);
    }
    return y;
}

#ifndef VAC_FAST_F
#define VAC_FAST_F 0.49f
#endif
#ifndef VAC_FAST_T
#define VAC_FAST_T 0.564f
#endif
#ifndef VAC_SLOW_F
#define VAC_SLOW_F 2.127f
#endif
#ifndef VAC_SLOW_T
#define VAC_SLOW_T 4.805f
#endif
#ifndef DW_MULT_G
#define DW_MULT_G 0.45f
#endif
#ifndef DW_BODY_FB
#define DW_BODY_FB 0.998f
#endif
#ifndef DW_BODY_G
#define DW_BODY_G 1.0f
#endif
#ifndef DW_NMOD_LVL
#define DW_NMOD_LVL 0.3f
#endif
#ifndef DW_TRIM
#define DW_TRIM 0.17f   /* (Dromo WEST's level, fit 2026-12-23: Init in WEST peaks -5 dBFS, as CLASSIC's) */
#endif
/* VAC 3, LONG: Slow's times VAC_LONG times over, a ring of seconds */
#ifndef VAC_LONG
#define VAC_LONG 4.0f
#endif
static inline float vac_scale(float v, float fast, float slow) {
    const int i = (int)clampf(v + 0.5f, 0.0f, 3.0f);
    return i == 0 ? fast : i == 2 ? slow : i == 3 ? VAC_LONG * slow : 1.0f;
}
#ifndef VAC_RISE
#define VAC_RISE 0.00115f
#endif
#ifndef VAC_FALL
#define VAC_FALL 0.0246f
#endif
#ifndef VAC_TAIL
#define VAC_TAIL 3.34f
#endif
/* The gate: two poles, the cutoff 2^(LPG_OCT v) over LPG_LO Hz (dark: under the bass; lit: open); its level v^LPG_POW */

#ifndef LPG_LO
#define LPG_LO 18.67f
#endif
#ifndef W_STRIKE
#define W_STRIKE 1.5f                    /* (the strike's reach into the vactrol: past 1, a short strike lights it fully) */
#endif
#ifndef LPG_LO_LP
#define LPG_LO_LP 0.870f
#endif
#ifndef LPG_OCT_LP
#define LPG_OCT_LP 14.49f
#endif
#ifndef LPG_Q_LP
#define LPG_Q_LP 1.121f
#endif
#ifndef LPG_OCT
#define LPG_OCT 10.5f
#endif
#ifndef LPG_POW
#define LPG_POW 1.538f
#endif

#ifndef G2_KTAB
#define G2_KTAB { {0.0000f, 0.4845f, 0.6472f, 0.7302f, 0.7862f, 0.8246f, 0.8804f, 0.9866f, 0.9970f, 0.9982f, 1.0000f}, \
                  {0.0000f, 0.4725f, 0.6568f, 0.7571f, 0.8058f, 0.8382f, 0.8862f, 0.9762f, 0.9767f, 0.9772f, 1.0000f}, \
                  {0.0000f, 0.0066f, 0.0455f, 0.1085f, 0.1793f, 0.2483f, 0.3733f, 0.4770f, 0.5848f, 0.7868f, 0.9706f} }
#endif
static const float g2_kl[11] = { 0.0f, 16.0f / 127.0f, 24.0f / 127.0f, 32.0f / 127.0f, 40.0f / 127.0f, 48.0f / 127.0f, 64.0f / 127.0f, 80.0f / 127.0f, 96.0f / 127.0f, 112.0f / 127.0f, 1.0f };
static const float g2_kt[3][11] = G2_KTAB;
static inline float g2_push(int mode, float c) {
    if (c <= 0.0f) return g2_kt[mode][0];
    if (c >= 1.0f) return g2_kt[mode][10];
    int i = 1; while (c > g2_kl[i]) i++;
    const float t = (c - g2_kl[i - 1]) / (g2_kl[i] - g2_kl[i - 1]); return g2_kt[mode][i - 1] + t * (g2_kt[mode][i] - g2_kt[mode][i - 1]);
}
#define G2_V_GAIN 1.884f                 /* (+5.5 dB) */
#ifndef G2_V_FC
#define G2_V_FC 5500.0f
#endif
#ifndef G2_T_FC
#define G2_T_FC 6000.0f                  /* (the path's tone: a 1-pole; fit on West's own renders, open COMBO and LP, 1.3 dB rms) */
#endif
#ifndef G2_GAIN
#define G2_GAIN 0.3770f
#endif

#define KNEE_AT 0.89f                     /* the output's safety knee: from here, to 0.99 at most */
#define GUARD_AT 0.97f                    /* ... and past the down-sampling, a last one (its ringing) */
#define DC_HZ 3.5f                        /* the DC block (East: 0.9995 a sample at 44.1 kHz) */
/* the decimator's prototype: scipy ellip(10, 0.1, 80, 1, analog) in sections, s^2 + z  over  s^2 + b s + c (each to 1 at DC) */
static const double DS_ELL[5][3] = {
    { 1.3754199692, 0.6950209490, 0.1752754609 }, { 1.5343214367, 0.5019926719, 0.4460404075 },
    { 2.0570247516, 0.2849267637, 0.7446151317 }, { 4.1362840365, 0.1334360829, 0.9368956755 },
    { 30.6814538972, 0.0380528248, 1.0217839386 } };
static void ell_lp(float *c, const double *q, float fc, float fs) {     /* (bilinear, the edge at fc) */
    const double k = 1.0 / tan(M_PI * fc / fs), k2 = k * k, z = q[0], b = q[1], c0 = q[2], g = c0 / z, a0 = k2 + b * k + c0;
    c[0] = (float)(g * (k2 + z) / a0); c[1] = (float)(g * 2.0 * (z - k2) / a0); c[2] = c[0];
    c[3] = (float)(2.0 * (c0 - k2) / a0); c[4] = (float)((k2 - b * k + c0) / a0);
}
static inline float section(float *s, const float *c, float x) {   /* transposed direct form II */
    const float y = c[0] * x + s[0];
    s[0] = c[1] * x - c[3] * y + s[1];
    s[1] = c[2] * x - c[4] * y;
    return y;
}

/* the anti-aliased curves' dulling undone (each averages two samples at twice the host's rate, cos (w / 2)): into the ceiling,
 * 1 + 2a (1 - cos w), a 0.125 a curve (to 0.3 dB at 15 kHz); there, where nothing near this rate's Nyquist is boosted into them */
static inline float pre_eq(float *x, float y, float a) {
    const float x1 = x[0], x2 = x[1]; x[1] = x1; x[0] = y; return (1.0f + 2.0f * a) * x1 - a * (y + x2);
}
static inline double knee_G(double y) {                               /* (the knee's antiderivative) */
    const double a = fabs(y) - KNEE_AT, r = 0.99 - KNEE_AT;
    return a <= 0.0 ? 0.5 * y * y : 0.5 * KNEE_AT * KNEE_AT + KNEE_AT * a + r * r * rtanh_F(a / r);
}
static inline float knee(float y) {
    if (fabsf(y) <= KNEE_AT) return y;
    const float a = fabsf(y) - KNEE_AT, r = 0.99f - KNEE_AT; return copysignf(KNEE_AT + r * rtanh(a / r), y);
}
static inline float decimate(dfam_t *d, float f, float dc_r, float ap_c, int west) {
    float y = f;
    { const float x = y; y = x - d->dc_x + dc_r * d->dc_y; d->dc_x = x; d->dc_y = y; }
    if (west) for (int k = 0; k < 2; k++) { const float o = ap_c * y + d->ap_x[k] - ap_c * d->ap_y[k]; d->ap_x[k] = y; d->ap_y[k] = o; y = o; }
    const double b = d->kn_x, dx = (double)y - b; d->kn_x = y;
    y = (fabsf(y) <= KNEE_AT && fabs(b) <= KNEE_AT) ? 0.5f * (y + (float)b)
      : fabs(dx) < 1e-5 ? knee(0.5f * (y + (float)b)) : (float)((knee_G(y) - knee_G(b)) / dx);
    for (int k = 0; k < 5; k++) y = section(d->lp[k], d->lpc[k], y);
    return y;
}

void dfam_init(dfam_t *d, float sr, uint32_t seed) {
    if (w_cp_l2[1] == 0.0f) for (int i = 0; i < W_CP_N; i++) w_cp_l2[i] = log2f(W_CP_HZ[i]);
    memset(d, 0, sizeof *d);
    wo_build(); wm_build();
    d->still = 1;                                                  /* (a patch that plays itself waits for the song, RUN or a pad) */
    d->eg_v[0] = d->eg_v[1] = d->eg_v[2] = 1.0f;
    d->quiet = 1;
    d->sr = sr; d->sr2 = 2.0f * sr;
    d->rng = seed ? seed : 0x9E3779B9u;
    d->stg = 4; d->stg_cyc = INT64_MIN;   /* (STAGES: its first advance to stage 1) */
    d->b_rng = 0x2545F491u ^ d->rng;   /* (RANDOM's own dice: the noise stays as it was) */
    dfam_defaults(d->p);
    for (int k = 0; k < 8; k++) { d->pitch[k] = 0.5f; d->vel[k] = 0.8f; }   /* (0.5: the VCO's own pitch) */
    for (int o = 0; o < DFO_COUNT; o++) d->dest[o] = -1;
    for (int i = 0; i < DFI_COUNT; i++) d->src[i] = -1;
    d->step = 7; d->run = 1; d->last_idx = INT64_MIN;
    d->feel_swing = 0.5f;                                          /* (straight until the host says) */
    /* the way down: 10-pole elliptic, flat (0.1 dB) to 18 kHz, -80 dB from the host's Nyquist (2026-12-22: the 4-pole
     * Butterworth let what the output's ceiling makes past 22 kHz fold back, Bongo at Volume 0.4: -45 dB at 19.5 kHz) */
    for (int k = 0; k < 5; k++) ell_lp(d->lpc[k], DS_ELL[k], 18000.0f, d->sr2);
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
#define SAT_C 0.85f                       /* ... and its height (the negative side ~1.1 x this) */
/* a hit: the envelopes, from where they are, at the step's (or key's) velocity, held for the VCA. Velocity 0
 * is a rest: no hit, the last one rings on (it was cut in a sample: a click); VELOCITY
 * patched elsewhere into the VCA's VEL in: always a hit (the cable is its level) */
static void hit(dfam_t *d) {
    if (d->hush) return;
    const float v = d->key_on ? d->key_vel : clampf(d->vel[d->step] + d->gvel, 0.0f, 1.0f);
    if (v <= 0.001f && d->src[DFI_VEL] < 0) return;
    if (d->quiet) { d->e_vco = d->e_vcf = d->e_vca = 0.0f; d->wenv = d->wgate = d->wgate2 = d->wg = 0.0f; d->g2_lit = d->g2_vac = d->g2_a = d->g2_b = d->g2_p[0] = d->g2_p[1] = d->g2_v = 0.0f; }          /* (silenced: nothing left to ring on) */
    d->quiet = 0;
    d->vel_hit = v;
    d->b_rng ^= d->b_rng << 13; d->b_rng ^= d->b_rng >> 17; d->b_rng ^= d->b_rng << 5; d->b_rnd = (float)(d->b_rng >> 8) * (1.0f / 16777216.0f);   /* (RANDOM: a new value each hit, 0..1) */
    for (int r = 0; r < 4; r++) { d->b_rng ^= d->b_rng << 13; d->b_rng ^= d->b_rng >> 17; d->b_rng ^= d->b_rng << 5; d->b_rnd4[r] = (float)(d->b_rng >> 8) * (1.0f / 16777216.0f); }
    if (d->p[DF_W_ETRIG] < 0.5f) { d->wenv_st = 1; d->wenv_t = 0.0f; }
    if (d->pu_go < 1) d->pu_go = 1;                                /* (the Pulser: a hit) */
    d->stg_key = 1;                                                /* (STAGES by Keys: a hit) */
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
    d->key_on = 0; d->key_held = 0;
    d->trig_n = (int)(TRIG_MS * 0.001f * d->sr);
    d->pu_go = 2;                                                 /* (the Pulser: a step) */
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
    const int lk = d->p[DF_WEST] < 0.5f && (int)(d->p[DF_CLOCK] + 0.5f) == 2, mask = lk ? (d->lmask ? d->lmask : 255) : in_seq(d);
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
void dfam_key_off(dfam_t *d) { d->key_held = 0; }
void dfam_pressure(dfam_t *d, float v) { d->press = clampf(v, 0.0f, 1.0f); }
void dfam_wheel(dfam_t *d, float v) { d->wheel = clampf(v, 0.0f, 1.0f); }
void dfam_key_to(dfam_t *d, float pitch) { d->key_pitch = pitch; }
void dfam_keys(dfam_t *d, int on) { on = on ? 1 : 0; if (on && !d->keys) { d->run = 0; d->standalone = 0; } d->keys = on; }
float dfam_keys_pitch(const dfam_t *d, int note) { (void)d; return (note - 48) / 12.0f; }
void dfam_key(dfam_t *d, float pitch, float vel) { if (!d->key_on || d->quiet) d->key_gl = pitch; d->still = 0; d->key_on = 1; d->key_held = 1; d->key_pitch = pitch; d->key_vel = clampf(vel, 0.0f, 1.0f); hit(d); }
void dfam_runstop(dfam_t *d, int playing) {
    d->run = !d->run;
    if (d->run) d->still = 0;
    if (d->run && !playing && d->p[DF_WEST] < 0.5f && (int)(d->p[DF_CLOCK] + 0.5f) == 1) d->standalone = 1;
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
    const int clock = p[DF_WEST] >= 0.5f ? 0 : (int)(p[DF_CLOCK] + 0.5f);
    const float div = DIVS[(int)clampf(p[DF_DIV], 0.0f, DFAM_NDIVS - 1)];
    const float loop = LOOPS[(int)clampf(p[DF_LOOP], 0.0f, DFAM_NLOOPS - 1)];
    const double bps = (bpm > 1.0f ? bpm : 120.0f) / 60.0 / d->sr;   /* beats a sample */
    const float range = 1.0f + 9.0f * p[DF_RANGE];                  /* the pitch knobs' spread, octaves (volts): 1 .. 10, centred on the VCO's pitch (as the DFAM's, -5 .. +5 V) */
    const float free_hz = 0.7f * exp2f(9.9658f * p[DF_TEMPO]);       /* 0.7 .. 700 steps a second, the DFAM's */
    const float swing = clampf(p[DF_SWING], 0.0f, 1.0f);
    double flen = clock == 1 ? free_len(d, swing, free_hz) : 1.0;    /* Free: how long this step is */
    const int8_t *src = d->src;

    /* the song starting: from step 1 (as every track), or the last pad tapped */
    const int song = playing;                                        /* (the song's transport, for the Pulser's Sync and the LFO) */
    if (d->keys) { playing = 0; d->run = 0; d->standalone = 0; }     /* (Bongo, MEL: seque's notes play it, its own steps never run) */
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
    const float gl = clampf(p[DF_W_GLIDE], 0.0f, 1.0f), gl_a = gl < 1e-4f ? 1.0f : 1.0f - expf(-1.0f / (2.0f * gl * gl * d->sr));   /* (Bongo's glide: to ~2 s; once a sample) */
    const float vh = d->vel_hit > 0.0f ? clampf(d->vel_hit, 0.0f, 1.0f) : 1.0f;   /* (no note yet: the gates as they rest) */
    const float vg1 = 1.0f - clampf(p[DF_W_VG1], 0.0f, 1.0f) * (1.0f - vh);   /* (velocity into Gate 1: a soft note opens it that much less: darker, quieter) */
    const float vg2 = 1.0f - clampf(p[DF_W_VG2], 0.0f, 1.0f) * (1.0f - vh);

    const int w_hi = p[DF_W_MRANGE] >= 0.5f;
    const float wfine = p[DF_WEST] >= 0.5f || p[DF_DWEST] >= 0.5f ? 1.0f / 6.0f : 0.0f;   /* (Plonko's Fine, and Dromo WEST's: +-1 semitone) */
    float oct1 = VCO_LO + VCO_SPAN * p[DF_VCO1_FREQ];                 /* log2 Hz */
    if (p[DF_WEST] >= 0.5f) {
        const int rm = (int)(p[DF_W_ROOT] + 0.5f);
        if (rm == 1) { const float a = 8.78136f; oct1 = a + roundf((oct1 - a) * 12.0f) / 12.0f; }
        else if (rm == 2) { const float c = 7.03136f; oct1 = c + roundf(oct1 - c); }
    }
    oct1 += wfine * (p[DF_W_CFINE] - 0.5f);                          /* (Fine on top) */
    /* Bongo's OSC CVs (the envelope in): pitch +-4 octaves at full, Modulation and Timbre +-the whole knob */
    const int wcv = p[DF_WEST] >= 0.5f;
    const float cv_mp = wcv ? bip(p[DF_W_MPCV]) : 0.0f, cv_cp = wcv ? bip(p[DF_W_CPCV]) : 0.0f;   /* (each 0..1: a cable's share of its knob, W_CV_K at full) */
    const float cp_k0 = wcv ? fmaxf(west_cp_k(oct1), 0.0f) : 0.0f, cp_l0 = wcv ? west_cp_l2(cp_k0) : 0.0f;
    const float cv_mm = wcv ? bip(p[DF_W_MMCV]) : 0.0f, cv_ct = wcv ? bip(p[DF_W_CTCV]) : 0.0f;
    const float oct2 = (p[DF_WEST] >= 0.5f ? (w_hi ? west_mhi(p[DF_VCO2_FREQ]) : W_MR_LO_A + W_MR_LO_B * p[DF_VCO2_FREQ])
                                           : VCO_LO + VCO_SPAN * p[DF_VCO2_FREQ]) + wfine * (p[DF_W_MFINE] - 0.5f);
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
    const int sqnt = (int)clampf(p[DF_W_SQNT] + 0.5f, 0.0f, 2.0f), smask = (int)clampf(p[DF_W_SCALE] + 0.5f, 0.0f, 4095.0f);
    /* Dromo WEST's BODY: its loop's feedback (longer the more), its low pass by ABSB (14 kHz bright .. 620 Hz dark: darker took a low note's ring away) */
    const float body = clampf(p[DF_DW_BODY], 0.0f, 1.0f), body_t60 = 0.04f * powf(50.0f, body);   /* (its ring 40 ms .. 2 s to -60 dB, at every pitch) */
    const float absb_a = 1.0f - expf(-2.0f * (float)M_PI * 14000.0f * exp2f(-4.5f * clampf(p[DF_DW_ABSB], 0.0f, 1.0f)) / sr2);
    const int west = p[DF_WEST] >= 0.5f, dwest = !west && p[DF_DWEST] >= 0.5f, am = p[DF_FMAM] >= 0.5f, lpg = (int)clampf(p[DF_LPG] + 0.5f, 0.0f, 2.0f);
    const float w_q = 0.5f + 2.5f * clampf(p[DF_RES], 0.0f, 1.0f) * clampf(p[DF_RES], 0.0f, 1.0f);
    const float vac_up = 1.0f - expf(-1.0f / (VAC_RISE * sr2));
    const float w_mix = wo_mix(p[DF_WAVEMIX]), w_top = W_OSC_TOP; const int w_shape = (int)clampf(p[DF_WAVESHAPE] + 0.5f, 0.0f, 2.0f);
    const int w_mw = (int)clampf(p[DF_MODWAVE] + 0.5f, 0.0f, 2.0f);
    const int we_mode = (int)clampf(p[DF_W_ENVMODE] + 0.5f, 0.0f, 2.0f), we_sus = we_mode == 1, we_self = we_mode == 2;
    const float we_k = we_self ? WE_SELF_K : 1.0f;
    const float a_x = clampf(p[DF_W_ATTACK], 0.0f, 1.0f) * 127.0f;
    const float we_a = we_k * (we_self && a_x > 96.0f ? WE_T[0][3] * powf(WE_SELF_A127 / WE_T[0][3], (a_x - 96.0f) / 31.0f) : west_env_t(0, p[DF_W_ATTACK])), we_h = west_env_t(1, p[DF_W_SUSTAIN]), we_d = we_k * (we_self && clampf(p[DF_W_DECAY], 0.0f, 1.0f) * 127.0f > 96.0f ? WE_T[2][3] * powf(WE_SELF_D127 / WE_T[2][3], (clampf(p[DF_W_DECAY], 0.0f, 1.0f) * 127.0f - 96.0f) / 31.0f) : west_env_t(2, p[DF_W_DECAY]));
    const float we_r = 1.0f - expf(-1.0f / (WE_RISE_S * sr2)), we_f = 1.0f - expf(-1.0f / (WE_FALL_S * sr2)), we_t = 1.0f - expf(-1.0f / (WE_TAIL_S * sr2));
    const float vac_f = VAC_FALL * vac_scale(p[DF_VACTROL], VAC_FAST_F, VAC_SLOW_F), vac_t = VAC_TAIL * vac_scale(p[DF_VACTROL], VAC_FAST_T, VAC_SLOW_T);
    const float vac2_f = VAC_FALL * vac_scale(p[DF_W_G2VAC], VAC_FAST_F, VAC_SLOW_F), vac2_t = VAC_TAIL * vac_scale(p[DF_W_G2VAC], VAC_FAST_T, VAC_SLOW_T);
    const int g2m = (int)clampf(p[DF_W_G2MODE] + 0.5f, 0.0f, 2.0f), g2nz = p[DF_W_G2SRC] >= 0.5f;
    /* the Pulser's settings */
    const int pu_trig = (int)clampf(p[DF_W_PTRIG] + 0.5f, 0.0f, 2.0f), pu_mode = (int)(p[DF_W_PMODE] + 0.5f) == 1;
    const float pu_cyc0 = west_pulse_cyc(p[DF_W_PPER]), pu_cva = clampf(p[DF_W_PCV], 0.0f, 1.0f);
    const double pu_beats = WP_SYNC_BEATS[(int)clampf(p[DF_W_PPER] * (WP_NSYNC - 1) + 0.5f, 0.0f, WP_NSYNC - 1)];
    /* Bongo's patch bay: each input's two cables, their sources (cable 1 ENV by default: as before) */
    const int bsrc = (int)BS_COUNT - 1;
    #define BSRC(x) ((int)clampf((x) + 0.5f, 0.0f, (float)bsrc))
    const int s1[7] = { BSRC(p[DF_W_S1MP]), BSRC(p[DF_W_S1MM]), BSRC(p[DF_W_S1CP]), BSRC(p[DF_W_S1CT]), BSRC(p[DF_W_G1SRC]), BSRC(p[DF_W_G2CVSRC]), BSRC(p[DF_W_S1PP]) };
    /* two cables an input again */
    const int s2[7] = { BSRC(p[DF_W_S2MP]), BSRC(p[DF_W_S2MM]), BSRC(p[DF_W_S2CP]), BSRC(p[DF_W_S2CT]), BSRC(p[DF_W_S2G1]), BSRC(p[DF_W_S2G2]), BSRC(p[DF_W_S2PP]) };
    const float a2[7] = { bip(p[DF_W_A2MP]), bip(p[DF_W_A2MM]), bip(p[DF_W_A2CP]), bip(p[DF_W_A2CT]), bip(p[DF_W_A2G1]), bip(p[DF_W_A2G2]), bip(p[DF_W_A2PP]) };
    #undef BSRC
    /* RANDOM's cables: each its own, the 1st..4th in order (a 5th: the 1st again) */
    int r1[7], r2[7], nr = 0;
    for (int j = 0; j < 7; j++) { r1[j] = s1[j] == BS_RAND ? (nr++) & 3 : 0; r2[j] = s2[j] == BS_RAND ? (nr++) & 3 : 0; }
    const int pu_g1 = s1[4] == BS_PULS, pu_g2 = s1[5] == BS_PULS, pu_env = (int)(p[DF_W_ETRIG] + 0.5f) == 1, st_env = (int)(p[DF_W_ETRIG] + 0.5f) == 2;
    const int st_adv = (int)clampf(p[DF_W_SADV] + 0.5f, 0.0f, 2.0f), st_len = 3 + (int)clampf(p[DF_W_SLEN] + 0.5f, 0.0f, 2.0f);
    const float a_stg = 1.0f - expf(-1.0f / (0.002f * d->sr));   /* (a stage's change: 2 ms, no click) */
    const float wp_r = 1.0f - expf(-1.0f / ((pu_mode == 0 && pu_trig == 2 && pu_cyc0 < WP_FAST_CYC ? WP_F_GATE_S : WP_GATE_RISE_S) * sr2)), g1_r = pu_g1 ? wp_r : we_self ? 1.0f - expf(-1.0f / (WE_SELF_RISE_S * sr2)) : we_r, g2_r = pu_g2 ? wp_r : we_r;

    const float dc_r = west ? expf(-2.0f * (float)M_PI * W_LOWCUT / d->sr2) : expf(-2.0f * (float)M_PI * DC_HZ / d->sr2);   /* (at twice the rate: decimate) */
    const float ap_t = tanf((float)M_PI * W_ALLPASS / d->sr2), ap_c = (ap_t - 1.0f) / (ap_t + 1.0f);
    /* (Gate 2 at work: its Level or Level CV up, or still ringing) */
    const int g2 = west && (p[DF_W_G2LVL] > 0.0f || fabsf(p[DF_W_G2CV] - 0.5f) > 0.001f || d->g2_lit > 1e-5f || d->g2_vac > 1e-5f || fabsf(d->g2_b) > 1e-6f || (s2[5] != BS_OFF && fabsf(a2[5]) > 0.001f));
    const float g2_tk = 1.0f - expf(-2.0f * (float)M_PI * G2_T_FC / sr2), g2_vk = 1.0f - expf(-2.0f * (float)M_PI * G2_V_FC / sr2);

    for (int i = 0; i < n; i++) {
        const double b = beat + i * bps;
        /* Bongo's sources now (0..1; KEY the pitch played, a quarter a unit: full amount into a pitch, 1 oct / oct) */
        float bs[BS_COUNT] = { 0 };
        if (west) {
            d->press_s += (d->press - d->press_s) * a_cv; d->wheel_s += (d->wheel - d->wheel_s) * a_cv;
            bs[BS_ENV] = d->wenv; bs[BS_PULS] = d->pu; bs[BS_RAND] = d->b_rnd; bs[BS_PRESS] = d->press_s; bs[BS_VEL] = d->vel_hit; bs[BS_STAGES] = d->stg_v;
            bs[BS_KEY] = 0.25f * (d->key_on ? d->key_gl : (d->pitch[d->step] - 0.5f) * range); bs[BS_WHEEL] = d->wheel_s;
        }
        /* an input's cables: cable 1 (its own amount, k1) from its source (ENV: e, the envelope as the caller has it), cable 2's */
        #define SV1(j) (s1[j] == BS_RAND ? d->b_rnd4[r1[j]] : bs[s1[j]])
        #define SV2(j) (s2[j] == BS_RAND ? d->b_rnd4[r2[j]] : bs[s2[j]])
        #define CABLES(j, k1, e) ((k1) * (s1[j] == BS_ENV ? (e) : SV1(j)) + a2[j] * SV2(j))
        /* (into a gate: the envelope's part, as fitted, and the rest's, by the rule) */

        #define CAB_NS(j, k1, e) ((s1[j] == BS_STAGES ? 0.0f : (k1) * (s1[j] == BS_ENV ? (e) : SV1(j))) + (s2[j] == BS_STAGES ? 0.0f : a2[j] * SV2(j)))
        #define CAB_NE(j, k1) ((s1[j] == BS_ENV ? 0.0f : (k1) * SV1(j)) + (s2[j] == BS_ENV ? 0.0f : a2[j] * SV2(j)))
        #define CAB_E(j, k1, e) ((s1[j] == BS_ENV ? (k1) * (e) : 0.0f) + (s2[j] == BS_ENV ? a2[j] * SV2(j) : 0.0f))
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
            if (lfo_sync && song) {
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

        /* ---- Bongo: STAGES: 5 stages (3..5 used), advanced by the tempo (a
         * division), the Pulser or the keys; a stage with its Pulse on: a pulse (the envelope, if it's Stages'; the Pulser, if its Trigger is) */
        if (west) {
            int adv = 0;
            int stay = 0;                                               /* (a pulse, the stage kept) */
            if (st_adv == 2) {
                if (song) {
                    const int64_t c = (int64_t)floor(b / div);
                    if (c != d->stg_cyc) {
                        const int first = d->stg_cyc == INT64_MIN; d->stg_cyc = c; adv = 1;
                        if (p[DF_W_SRST] < 0.5f) d->stg = (int)(((c % st_len) + st_len) % st_len) - 1;   /* (RSET: the song's place; its start stage 1) */
                        else if (first) stay = 1;                                                     /* (CONT: on from the stage it stopped on) */
                    }
                } else d->stg_cyc = INT64_MIN;
            }
            else adv = st_adv == 1 ? d->pu_fired : d->stg_key;
            d->stg_key = 0; d->pu_fired = 0;
            if (adv) {
                if (!stay) d->stg = d->stg >= st_len - 1 ? 0 : d->stg + 1;
                if (d->stg < 0 || d->stg >= st_len) d->stg = 0;
                if (p[DF_W_SP1 + d->stg] >= 0.5f) {
                    if (st_env) { d->wenv_st = 1; d->wenv_t = 0.0f; }
                    if (pu_trig == 1) d->pu_go = 2;                         /* (only a Pulser set to Stages: no loop) */
                }
            }
            if (d->stg >= st_len) d->stg = 0;
            d->stg_v += (clampf(p[DF_W_ST1 + d->stg], 0.0f, 1.0f) - d->stg_v) * a_stg;
        }

        /* ---- West: the Pulser (block 9). What starts it: by Trigger Select (Self: by Mode) */
        if (west) {
            int go = 0;
            const float pcv = CABLES(6, pu_cva, d->wenv);                 /* (its CV: cable 1 (the envelope, 0..10 V, as before) and 2) */
            const float cyc = pu_cva > 0.0f || s2[6] != BS_OFF ? west_pulse_cyc(p[DF_W_PPER] + W_CV_K * pcv) : pu_cyc0;
            float rise_s = fminf(pu_trig == 2 ? WP_SNAP_S : WP_RISE_S, WP_RISE_K * cyc), dead_s = fminf(WP_DEAD_S, 0.8f * cyc);
            if (pu_mode == 0 && pu_trig == 2 && cyc < WP_FAST_CYC) { rise_s = fminf(rise_s, WP_F_RISE_S); dead_s = fminf(WP_F_DEAD_S, 0.8f * cyc); }
            float fall_s = cyc - rise_s - dead_s;
            if (pu_trig == 0) go = d->pu_go >= 1;
            else if (pu_trig == 1) go = d->pu_go == 2;
            else if (pu_mode == 1) {                                    /* Sync: a note value at the tempo, the transport's */
                if (song) { const int64_t c = (int64_t)floor(b / pu_beats); if (c != d->pu_cyc) { d->pu_cyc = c; go = 1; } }
                else d->pu_cyc = INT64_MIN;
            }
            else if (pu_mode == 2) go = d->pu_go == 2;                  /* Clock: the steps */
            else go = d->pu_st == 0 && d->pu_t >= dead_s;               /* Free: again once its fall has ended (and it has rested) */
            if (pu_mode == 1 || pu_trig != 2) dead_s = 0.0f;
            if (pu_mode == 1) {                                         /* (Sync: the note value sets it, the CV on top) */
                const float val = (float)(pu_beats / (bps * d->sr)) * exp2f(-WP_CV_OCT * 10.0f * pcv);
                rise_s = fminf(WP_RISE_S, 0.5f * val); fall_s = WP_SYNC_FALL * val;
            }
            d->pu_go = 0;
            if (go) {                                                   /* a start: up from where it is, its trigger out */
                d->pu_st = 1; d->pu_t = 0.0f; d->pu_fired = 1;              /* (STAGES by the Pulser: the next sample) */
                if (pu_env) { d->wenv_st = 1; d->wenv_t = 0.0f; }
            }
            const float dt = 1.0f / d->sr;
            if (d->pu_st == 1) { d->pu += dt / rise_s; if (d->pu >= 1.0f) { d->pu = 1.0f; d->pu_st = 2; } }
            if (d->pu_st == 2) { if (!(pu_trig == 0 && d->key_held)) { d->pu_st = 3; d->pu_t = 0.0f; d->pu_top = d->pu; } }
            else if (d->pu_st == 3) {                                   /* (the fall: its progress pu_t, the level by its curve) */
                d->pu_t += dt / fmaxf(fall_s, 1e-4f);
                if (d->pu_t >= 1.0f) { d->pu = 0.0f; d->pu_st = 0; d->pu_t = 0.0f; }
                else d->pu = d->pu_top * (1.0f - d->pu_t);
            }
            else if (d->pu_st == 0) d->pu_t += dt;                      /* (resting: how long) */
        }

        /* ---- the voice, twice */
        d->key_gl += (d->key_pitch - d->key_gl) * gl_a;
        const float sp = d->key_on ? d->key_gl : (d->pitch[d->step] - 0.5f) * range;
        const int kc = west ? p[DF_W_CKBD] > 0.5f : pm == 1, km = west ? p[DF_W_MKBD] > 0.5f : pm >= 1;
        const float u_cp = west ? CABLES(2, cv_cp, d->wenv) : 0.0f, u_mp = west ? CABLES(0, cv_mp, d->wenv) : 0.0f;
        #define CP_OF(u) ((u) != 0.0f ? west_cp_l2(cp_k0 + W_CV_K * (u)) - cp_l0 : 0.0f)
        #define MP_OF(u) ((u) != 0.0f ? (w_hi ? west_mhi(p[DF_VCO2_FREQ] + W_CV_K * (u)) - west_mhi(p[DF_VCO2_FREQ]) : W_MR_LO_B * W_CV_K * (u)) : 0.0f)
        float p1 = oct1 + (kc ? sp : 0.0f) + in[DFI_VCO1_CV] + CP_OF(u_cp);
        float p2 = oct2 + (km ? sp : 0.0f) + in[DFI_VCO2_CV] + MP_OF(u_mp);
        if (west && sqnt) {                                            /* (STAGES into a pitch: what it adds, quantized; the rest as it is) */

            #define STG_AMT(j, k1) ((s1[j] == BS_STAGES ? (k1) : 0.0f) + (s2[j] == BS_STAGES ? a2[j] : 0.0f))
            if (s1[2] == BS_STAGES || s2[2] == BS_STAGES) { const float b0 = p1 - CP_OF(u_cp) + CP_OF(CAB_NS(2, cv_cp, d->wenv)); p1 = west_sq(b0, W_SQ_OCT * STG_AMT(2, cv_cp) * d->stg_v, sqnt, smask); }
            if (s1[0] == BS_STAGES || s2[0] == BS_STAGES) { const float b0 = p2 - MP_OF(u_mp) + MP_OF(CAB_NS(0, cv_mp, d->wenv)); p2 = west_sq(b0, W_SQ_OCT * STG_AMT(0, cv_mp) * d->stg_v, sqnt, smask); }
            #undef STG_AMT
        }
        const float fmd = clampf(p[DF_FM] + IN_8V * in[DFI_FM] + (west ? W_CV_K * CABLES(1, cv_mm, d->wenv) : 0.0f), 0.0f, 1.0f), fm = 5.0f * fmd * fmd;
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
            if (west) {
                /* the modulation oscillator (VCO 2: sine or square); the complex one (VCO 1) a sine, phase-modulated by it
                 * (linear FM, as through zero) or AM'd, restarted by it (SYNC), then folded */
                const float f2w = clampf(exp2f(p2 + eg2 * vo), 1.0f, fmax), d1 = f1 / sr2, d2 = f2w / sr2;
                d->ph2 += d2; int wrapped = 0;
                if (d->ph2 >= 1.0f) { d->ph2 -= 1.0f; wrapped = 1; }
                const float m = west_mod(d->ph2, d2, w_mw), mc = west_modc(d->ph2, f2w, w_mw);   /* (heard; modulating) */
                const float fhz = am ? 0.0f : west_fm_hz(fmd, f1) * mc;         /* (FM: Hz added, through zero) */
                d->ph1 += d1 + fhz / sr2; if (sync && wrapped) d->ph1 = d->ph2 * (d1 / d2);
                while (d->ph1 >= 1.0f) d->ph1 -= 1.0f;
                while (d->ph1 < 0.0f) d->ph1 += 1.0f;
                const float tcv = src[DFI_TIMBRE] >= 0 ? 0.2f * in[DFI_TIMBRE] : 0.0f;
                float o1 = west_osc(d->ph1, fabsf(f1 + fhz), p[DF_TIMBRE] + tcv + W_CV_K * CABLES(3, cv_ct, d->wenv), w_mix, w_shape, w_top);

                if (am) o1 *= 1.0f - 0.62f * fmd + 1.287f * fmd * sqrtf(fmd) * mc;
                d->out1 = o1; d->out2 = m;
                const float nz = white(d);
                d->nz[0] += nz_lo * (nz - d->nz[0]); d->nz[1] += nz_mid * (nz - d->nz[1]);
                d->nz[2] += nz_top * (nz + NZ_LOWS * (d->nz[1] + 2.0f * d->nz[0]) - d->nz[2]);
                d->nz[3] += nz_top2 * (d->nz[2] - d->nz[3]);
                float mix = l1 * o1 + l2 * m + lnz * (fbk ? FB_GAIN * d->fb_y : ext ? 0.2f * in[DFI_EXT] : NZ_G * d->nz[3]);

                if (d->wenv_st == 1) { d->wenv += 1.0f / (we_a * sr2); if (d->wenv >= 1.0f) { d->wenv = 1.0f; d->wenv_st = 2; d->wenv_t = 0.0f; } }
                else if (d->wenv_st == 2) { if (!(we_sus && d->key_held)) d->wenv_t += 1.0f / sr2; if (d->wenv_t >= we_h) d->wenv_st = 3; }
                else if (d->wenv_st == 3) { d->wenv -= 1.0f / (we_d * sr2); if (d->wenv <= 0.0f) { d->wenv = 0.0f; d->wenv_st = we_self ? 1 : 0; d->wenv_t = 0.0f; } }
                else if (we_self && !d->quiet) { d->wenv_st = 1; d->wenv_t = 0.0f; }
                /* ... into the gate: CUTOFF (Gate 1 Level) its rest, the envelope through Level CV (VCF EG), VCF MOD on top */
                const float k1g = pu_g1 ? 0.0f : bip(p[DF_VCF_EG]);   /* (the Pulser into Gate 1: its own path, below; cable 2 still counts) */
                const float gc = W_G1_K * (p[DF_CUTOFF] + W_CV_K * CAB_NE(4, k1g) + W_ENV_K * CAB_E(4, k1g, d->wenv)) + (vmod ? modc * 0.04f * in[DFI_VCF_MOD] : modf * 0.15f * nz);
                { float g = west_gate(gc); if (pu_g1) g += (1.0f - g) * west_pulse_lit(bip(p[DF_VCF_EG]) * d->pu); g *= vg1; d->wgate += (g - d->wgate) * (g > d->wgate ? g1_r : we_f); d->wgate2 += (g - d->wgate2) * (g > d->wgate2 ? g1_r : we_t);
                  d->wg = (1.0f - WE_TAIL_MIX) * d->wgate + WE_TAIL_MIX * d->wgate2; }
                const float lit = d->wg;                              /* (how open the push asks: the vactrol follows) */
                if (lit > d->vac) d->vac += (lit - d->vac) * vac_up;
                else { const float dark = 1.0f - d->vac; d->vac += (lit - d->vac) * (1.0f / ((vac_f + vac_t * dark * dark * dark * dark * dark * dark) * sr2)); }
                const float v = d->vac;
                /* the gate: LP the poles alone, VCA the level alone, COMBO both */
                float y = 0.5f * mix;
                if (lpg != 2) {
                    const float fc = clampf(lpg == 0 ? LPG_LO_LP * exp2f(LPG_OCT_LP * powf(v, LPG_Q_LP)) : LPG_LO * exp2f(LPG_OCT * v), 1.0f, fmax), G = tanf((float)M_PI * fc / sr2), R = 1.0f / (2.0f * w_q);
                    const float hp = (y - (2.0f * R + G) * d->g1 - d->g2) / (1.0f + 2.0f * R * G + G * G), bp = G * hp + d->g1, lp = G * bp + d->g2;
                    d->g1 = G * hp + bp; d->g2 = G * bp + lp;
                    y = lp;
                }
                if (lpg == 1) y *= powf(v, LPG_POW);
                else if (lpg == 2) y *= d->wg;
                /* Gate 2: the mod osc (or the noise) through its own gate, Level its push, the envelope in by Level CV */
                float g2o = 0.0f;
                d->g2_on += ((d->quiet ? 0.0f : 1.0f) - d->g2_on) * a_kill;
                if (g2) {
                    const float k2g = pu_g2 ? 0.0f : bip(p[DF_W_G2CV]);
                    const float c2 = p[DF_W_G2LVL] + W_CV_K * CAB_NE(5, k2g) + WE_DRIVE * CAB_E(5, k2g, d->wenv);
                    float l2t = g2_push(g2m, c2);
                    if (pu_g2) l2t += (1.0f - l2t) * west_pulse_lit(bip(p[DF_W_G2CV]) * d->pu);   /* (the Pulser: its own path, as into Gate 1) */
                    l2t *= vg2;                                            /* (velocity: the last note's) */
                    d->g2_lit += (l2t - d->g2_lit) * (l2t > d->g2_lit ? g2_r : we_f);
                    float s2 = g2nz ? NZ_G * d->nz[3] : m;
                    d->g2_p[0] += (s2 - d->g2_p[0]) * g2_tk; s2 = d->g2_p[0];
                    if (g2m == 2) { d->g2_v += (s2 - d->g2_v) * g2_vk; g2o = G2_V_GAIN * d->g2_lit * d->g2_v; }
                    else {
                        const float lit2 = d->g2_lit;
                        if (lit2 > d->g2_vac) d->g2_vac += (lit2 - d->g2_vac) * vac_up;
                        else { const float dark = 1.0f - d->g2_vac; d->g2_vac += (lit2 - d->g2_vac) * (1.0f / ((vac2_f + vac2_t * dark * dark * dark * dark * dark * dark) * sr2)); }
                        const float v2 = d->g2_vac;
                        const float fc = clampf(g2m == 0 ? LPG_LO_LP * exp2f(LPG_OCT_LP * powf(v2, LPG_Q_LP)) : LPG_LO * exp2f(LPG_OCT * v2), 1.0f, fmax), G = tanf((float)M_PI * fc / sr2);
                        const float hp = (s2 - (2.0f + G) * d->g2_a - d->g2_b) / (1.0f + 2.0f * G + G * G), bp = G * hp + d->g2_a, lp = G * bp + d->g2_b;
                        d->g2_a = G * hp + bp; d->g2_b = G * bp + lp;
                        g2o = g2m == 1 ? lp * powf(v2, LPG_POW) : lp;
                    }
                    g2o *= G2_GAIN;
                }
                float f = y;                                              /* (as loud as the ladder's, into the same ceiling) */
                if (d->quiet) d->amp_s -= d->amp_s * a_kill;
                else d->amp_s += (clampf(d->eg_v[2] + (d->eg_v[2] > 0.0f ? (1.0f - d->eg_v[2]) * 0.5f * clampf(p[DF_W_VG1], 0.0f, 1.0f) : 0.0f) + vca_cv, 0.0f, 1.5f) - d->amp_s) * a_amp;
                const float amp = d->amp_s;
                if (fbk) { const float fv = amp * SAT_C * sat_n * (rtanh(drv * VOL_FULL * f / SAT_C + SAT_BIAS) - sat_tb); d->fb = os ? 0.5f * (d->fb + fv) : fv; }
                f = amp * SAT_C * sat_n * (rtanh_aa(drv * vol * pre_eq(d->eq_x, f, 0.25f) / SAT_C + SAT_BIAS, &d->aa_w1) - sat_tb);
                if (g2) f += d->g2_on * SAT_C * sat_n * (rtanh_aa(drv * vol * pre_eq(d->eq_x2, g2o, 0.25f) / SAT_C + SAT_BIAS, &d->aa_w2) - sat_tb);
                f = decimate(d, f, dc_r, ap_c, 1);
                if (os == 1) acc = f;
                continue;
            }
            if (dwest) {
                /* Dromo's WEST voice: VCO 1 the complex osc (Plonko's: folded by cTMB, its pitch by cEG), VCO 2 only its
                 * modulator (FM / AM, no EG of its own); the step's three EGs each a job: VCO EG the pitch drop, VCF EG (tDEC) the Timbre by
                 * tEG (VCO 2 EG's knob), VCA EG the strike into the gate by STRK (VCF EG's); the gate CUTOFF at rest (cLPG), VCF MOD on it,
                 * the vactrol (cVAC) its fall: the bonk */
                const float f2w = clampf(exp2f(p2), 1.0f, fmax), d1 = f1 / sr2, d2 = f2w / sr2;
                d->ph2 += d2; if (d->ph2 >= 1.0f) d->ph2 -= 1.0f;
                const float mc = west_modc(d->ph2, f2w, w_mw);

                /* mEG: the fold's EG (wDEC's, wEG's) into the FM amount too, by its own amount, bipolar */
                const float megk = src[DFI_MEG] >= 0 ? clampf(p[DF_DW_MEG] + 0.2f * in[DFI_MEG], 0.0f, 1.0f) : p[DF_DW_MEG];   /* (its cable: 5 V the whole knob) */
                const float fmw = clampf(fmd + bip(megk) * d->eg_v[1] * d->e_vcf, 0.0f, 1.0f);
                const float fhz = am ? 0.0f : fmaxf(west_fm_hz(fmw, f1), west_fm_hz(fmw, DW_FM_I / W_FM_RATIO * f2w)) * mc;
                d->ph1 += d1 + fhz / sr2;
                while (d->ph1 >= 1.0f) d->ph1 -= 1.0f;
                while (d->ph1 < 0.0f) d->ph1 += 1.0f;
                const float tcv = src[DFI_TIMBRE] >= 0 ? 0.2f * in[DFI_TIMBRE] : 0.0f;
                const float wfld = p[DF_TIMBRE] + tcv + bip(p[DF_VCO2_EG]) * d->eg_v[1] * d->e_vcf;   /* (wFLD with wEG: both folds) */

                float o1 = west_osc(d->ph1, fabsf(f1 + fhz), wfld, 0.0f, w_shape, w_top);
                {   /* wFLD's top half: the 0-Coast's Multiply, a second fold, triangle, coming in
                     * from 50 %, full at 100 %; wEG sweeps it with the rest (a hard hit flashes into it, settles back) */
                    const float mlt = clampf(2.0f * (wfld - 0.5f), 0.0f, 1.5f);
                    if (mlt > 0.0f) { const float t = o1 * (1.0f + 4.0f * mlt), u = (t + 1.0f) * 0.25f; o1 = (1.0f + DW_MULT_G * mlt) * (1.0f - 4.0f * fabsf(u - floorf(u) - 0.5f)); }   /* (as loud: its highs the gate takes) */
                }

                if (am) o1 *= 1.0f - 0.62f * fmw + 1.287f * fmw * sqrtf(fmw) * mc;
                d->out1 = o1; d->out2 = mc;
                const float nz = white(d);
                d->nz[0] += nz_lo * (nz - d->nz[0]); d->nz[1] += nz_mid * (nz - d->nz[1]);
                d->nz[2] += nz_top * (nz + NZ_LOWS * (d->nz[1] + 2.0f * d->nz[0]) - d->nz[2]);
                d->nz[3] += nz_top2 * (d->nz[2] - d->nz[3]);
                const float mix = l1 * o1 + lnz * (fbk ? FB_GAIN * d->fb_y : ext ? 0.2f * in[DFI_EXT] : NZ_G * d->nz[3]);
                const float strike = d->e_vca * d->eg_v[2];
                const float gc = W_G1_K * (p[DF_CUTOFF] + (src[DFI_LPG] >= 0 ? bip(p[DF_DW_LCV]) * 0.2f * in[DFI_LPG] : 0.0f) + W_ENV_K * strike);   /* (LPG's cable: the gate at rest moved) */
                /* nMDf: after the vactrol, on the gate's poles in
                 * octaves as CLASSIC's on the ladder (noise, or VCF MOD's cable); VCA (no poles): on its level */
                const float nmod = vmod ? modc * 0.2f * in[DFI_VCF_MOD] : modf * nz;
                const float lit = west_gate(gc);
                d->wg = lit;
                if (lit > d->vac) d->vac += (lit - d->vac) * vac_up;
                else { const float dark = 1.0f - d->vac; d->vac += (lit - d->vac) * (1.0f / ((vac_f + vac_t * dark * dark * dark * dark * dark * dark) * sr2)); }
                const float v = d->vac;
                float y = 0.5f * mix;
                if (lpg != 2) {
                    const float fc = clampf((lpg == 0 ? LPG_LO_LP * exp2f(LPG_OCT_LP * powf(v, LPG_Q_LP)) : LPG_LO * exp2f(LPG_OCT * v)) * exp2f(nmod), 1.0f, fmax), G = tanf((float)M_PI * fc / sr2), R = 1.0f / (2.0f * w_q);
                    const float hp = (y - (2.0f * R + G) * d->g1 - d->g2) / (1.0f + 2.0f * R * G + G * G), bp = G * hp + d->g1, lp = G * bp + d->g2;
                    d->g1 = G * hp + bp; d->g2 = G * bp + lp;
                    y = lp;
                }
                if (lpg == 1) y *= powf(v, LPG_POW);
                else if (lpg == 2) y *= lit;                      /* (VCA: the strike itself, no vactrol) */
                y *= clampf(1.0f + DW_NMOD_LVL * nmod, 0.0f, 2.0f);   /* (nMDf: the gate's level flutters too, every mode: heard on a near-sine, where the poles alone weren't) */
                /* BODY's cable: 5 V the whole knob, its ring time with it */
                const float bdy = src[DFI_BODY] >= 0 ? clampf(body + 0.2f * in[DFI_BODY], 0.0f, 1.0f) : body, bt60 = src[DFI_BODY] >= 0 ? 0.04f * exp2f(5.6439f * bdy) : body_t60;
                if (bdy > 0.0f) {   /* BODY (Strega's Time / Absorb): the hit into a delay a cycle of the note long, fed back through ABSB's low pass: it rings as a body */
                    float rp = (float)d->body_w - clampf(sr2 / fmaxf(f1, 1.0f), 2.0f, 4090.0f);
                    if (rp < 0.0f) rp += 4096.0f;
                    const int i0 = (int)rp, i1 = (i0 + 1) & 4095;
                    const float z = d->body[i0] + (rp - (float)i0) * (d->body[i1] - d->body[i0]);
                    d->body_lp += absb_a * (z - d->body_lp);
                    const float fb = fminf(DW_BODY_FB, exp2f(-9.966f / (fmaxf(f1, 1.0f) * bt60)));
                    d->body[d->body_w] = y + fb * d->body_lp;
                    d->body_w = (d->body_w + 1) & 4095;
                    /* its level: the note's own cycles build in it, tamed by how long it rings there (the loop's feedback with ABSB's loss at the note) */
                    const float wn = 2.0f * (float)M_PI * fmaxf(f1, 1.0f) / sr2, ka = 1.0f - absb_a;
                    const float fe = fb * absb_a / sqrtf(fmaxf(1e-9f, 1.0f - 2.0f * ka * cosf(wn) + ka * ka));
                    y = y * (1.0f - 0.25f * bdy) + DW_BODY_G * sqrtf(bdy * (1.0f - fminf(0.999f, fe * fe))) * d->body_lp;
                }
                y *= DW_TRIM;                                     /* (as loud as CLASSIC at the same Volume) */
                if (d->quiet) d->amp_s -= d->amp_s * a_kill;
                else d->amp_s += (clampf(1.0f + vca_cv, 0.0f, 1.5f) - d->amp_s) * a_amp;
                const float amp = d->amp_s;
                float f = y;
                if (fbk) { const float fv = amp * SAT_C * sat_n * (rtanh(drv * VOL_FULL * f / SAT_C + SAT_BIAS) - sat_tb); d->fb = os ? 0.5f * (d->fb + fv) : fv; }
                f = amp * SAT_C * sat_n * (rtanh_aa(drv * vol * pre_eq(d->eq_x, f, 0.25f) / SAT_C + SAT_BIAS, &d->aa_w1) - sat_tb);
                f = decimate(d, f, dc_r, ap_c, 1);
                if (os == 1) acc = f;
                continue;
            }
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
            f = amp * SAT_C * sat_n * (rtanh(drv * vol * pre_eq(d->eq_x, f, 0.125f) / SAT_C + SAT_BIAS) - sat_tb);   /* DRIVE's ceiling, then the VCA (the knee's dulling undone) */
            f = decimate(d, f, dc_r, ap_c, 0);   /* down to the host's rate */
            if (os == 1) acc = f;
        }
        float y = acc;                                              /* (DC block, all-pass, knee: in decimate) */
        if (fabsf(y) > GUARD_AT) {                                  /* (the down-sampling's ringing past the knee: rare, rounded off) */
            const float a = fabsf(y) - GUARD_AT, r = 0.999f - GUARD_AT;
            y = copysignf(GUARD_AT + r * rtanh(a / r), y);
        }
        d->out_vca = clampf(y, -1.0f, 1.0f);
        if (fbk) { d->fb_y = d->fb - d->fb_x + 0.9995f * d->fb_y; d->fb_x = d->fb; } else d->fb = d->fb_x = d->fb_y = 0.0f;
        out[i] = y;
        if (d->snd) d->snd[i] = y * d->snd_s;
    }
}
