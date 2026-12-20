#include "moono_spring.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DOWN 5                      /* the low rate: a fifth */
typedef struct {
    int n;                          /* springs */
    float ms[MSPR_N];               /* there and back */
    float t60, lp, hp;              /* ring (s); the loop's low pass, the input's low cut (Hz) */
    float drive;
} tank_t;
static const tank_t TANK[MSPR_TANKS] = {
    { 4, { 61.0f, 73.0f, 67.0f, 82.0f }, 3.080f, 3600.0f, 130.0f, 1.2f },   /* (each way 30-41 ms; heard to ring 2.3 s) */
    { 3, { 34.0f, 47.0f, 40.0f, 43.0f }, 4.200f, 4200.0f, 150.0f, 1.4f },   /* (its echo times a guess from a Belton BMN3's size; 2.6 s) */
};
#define AP_A 0.62f                  /* the allpasses' coefficient (more: a longer chirp), */
#define AP_SPREAD 0.02f             /* ... and how the springs differ */
#define OUT 1.3f
/* The low pass down to the low rate and up again: elliptic, 6 poles, flat to 0.083 of the rate (3.65 kHz), 60 dB down from 0.11.
 * */
static const float LP[3][5] = {
    { 0.025722163f, 0.014315415f, 0.025722163f, -1.575987808f, 0.641747547f },
    { 0.208337686f, -0.239296741f, 0.208337686f, -1.606430132f, 0.783808763f },
    { 0.479593955f, -0.689289838f, 0.479593955f, -1.663383708f, 0.933281780f },
};

static inline uint32_t xs(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }
static inline float soft(float x) { x = x > 3.0f ? 3.0f : x < -3.0f ? -3.0f : x; return x * (27.0f + x * x) / (27.0f + 9.0f * x * x); }
static inline float lp6(float b[3][5], mspr_lp_t *f, float x) {
    for (int i = 0; i < 3; i++) {
        const float y = b[i][0] * x + f->z[i][0];
        f->z[i][0] = b[i][1] * x - b[i][3] * y + f->z[i][1];
        f->z[i][1] = b[i][2] * x - b[i][4] * y;
        x = y;
    }
    return x;
}

static void tank_init(mspring_t *s, int type, float sr) {
    const tank_t *t = &TANK[type];
    memset(s, 0, sizeof *s);
    s->type = type; s->rng = 2463534242u; s->fade = 1.0f;
    const float fs = s->fs = sr / (float)DOWN;
    memcpy(s->b, LP, sizeof LP);
    s->a_lp = 1.0f - expf(-2.0f * (float)M_PI * t->lp / fs); s->k_hp = expf(-2.0f * (float)M_PI * t->hp / fs);
    s->a_dc = 1.0f - expf(-2.0f * (float)M_PI * 40.0f / fs); s->a_mod = 1.0f - expf(-1.0f / (0.05f * fs));
    for (int i = 0; i < MSPR_N; i++) {
        s->a[i] = AP_A + AP_SPREAD * ((float)i / 1.5f - 1.0f);
        s->len[i] = t->ms[i] * 0.001f * fs;
        const float pass = t->ms[i] * 0.001f + (float)MSPR_AP * (1.0f - s->a[i]) / (1.0f + s->a[i]) / fs;   /* (the lows' way round) */
        s->g[i] = powf(10.0f, -3.0f * pass / t->t60);
    }
}

/* one sample at the low rate: x in, the two sides out */
static void tank_step(mspring_t *s, float x, float *ol, float *or_) {
    const tank_t *t = &TANK[s->type];
    const uint32_t m = MSPR_LEN - 1;
    s->hp_y = s->k_hp * (s->hp_y + x - s->hp_x); s->hp_x = x;
    const float xd = soft(s->hp_y * t->drive) / t->drive;              /* the driver and the springs' own limit: a splash */
    if (--s->mod_n <= 0) {                                              /* each length never quite still: no metal ring */
        s->mod_n = (int)(0.07f * s->fs);
        for (int i = 0; i < MSPR_N; i++) s->mod_to[i] = (float)(xs(&s->rng) >> 8) * (1.0f / 8388608.0f) - 1.0f;
    }
    float v[MSPR_N], y[MSPR_N];
    for (int i = 0; i < MSPR_N; i++) {
        s->mod[i] += (s->mod_to[i] - s->mod[i]) * s->a_mod;
        const float d = s->len[i] + 2.5f * s->mod[i], d2 = 0.5f * s->len[i] + 1.2f * s->mod[i];
        const int di = (int)d, d2i = (int)d2; const float f = d - (float)di, f2 = d2 - (float)d2i;
        const float back = s->buf[(s->w - (uint32_t)di) & m][i] * (1.0f - f) + s->buf[(s->w - (uint32_t)di - 1u) & m][i] * f;
        y[i] = s->buf[(s->w - (uint32_t)d2i) & m][i] * (1.0f - f2) + s->buf[(s->w - (uint32_t)d2i - 1u) & m][i] * f2;   /* heard halfway: one way */
        s->lp[i] += (back - s->lp[i]) * s->a_lp;
        s->dc[i] += (s->lp[i] - s->dc[i]) * s->a_dc;
        v[i] = xd - s->g[i] * (s->lp[i] - s->dc[i]) + 1e-18f;         /* (turned over at each end) */
    }
    for (int j = 0; j < MSPR_AP; j++) for (int i = 0; i < MSPR_N; i++) {
        const float o = s->a[i] * v[i] + s->ap[j][i];
        s->ap[j][i] = v[i] - s->a[i] * o;
        v[i] = o;
    }
    for (int i = 0; i < MSPR_N; i++) s->buf[s->w & m][i] = v[i];
    s->w++;
    const float lift = OUT * 0.5f;
    if (t->n == 3) { *ol = lift * (y[0] - 0.7f * y[1] + 0.35f * y[2]); *or_ = lift * (y[2] + 0.7f * y[1] + 0.35f * y[0]); }
    else {
        *ol = lift * (y[0] - 0.7f * y[1] + 0.35f * (y[2] - y[3]));      /* two springs a side, the others' a little */
        *or_ = lift * (y[2] + 0.7f * y[3] + 0.35f * (y[0] + y[1]));
    }
}

void msprings_init(msprings_t *s, float sr) {
    s->sr = sr; s->g_c = 1.0f - expf(-1.0f / (0.002f * sr));
    for (int i = 0; i < MSPR_TANKS; i++) tank_init(&s->t[i], i, sr);
}

void msprings_feed(const msprings_t *s, int type, float mix, float g[MSPR_TANKS], const float *lr, float *const in[MSPR_TANKS], int n) {
    const float v = mix > 1.0f ? 1.0f : mix > 0.0005f ? mix : 0.0f;     /* (a NaN: off) */
    for (int i = 0; i < MSPR_TANKS; i++) {
        const float to = i == type ? 2.0f * v * v : 0.0f;   /* (the size changed: the old one rings out) */
        if (to == 0.0f && g[i] == 0.0f) continue;
        for (int k = 0; k < n; k++) {
            g[i] += (to - g[i]) * s->g_c;
            in[i][k] += g[i] * 0.5f * (lr[2 * k] + lr[2 * k + 1]);
        }
        if (to == 0.0f && g[i] < 1e-5f) g[i] = 0.0f;
    }
}

int msprings_process(msprings_t *s, const float *const in[MSPR_TANKS], float *out, int n) {
    int on = 0;
    for (int q = 0; q < MSPR_TANKS; q++) {
        mspring_t *t = &s->t[q];
        float loud = 0.0f;
        for (int k = 0; k < n; k++) loud = fmaxf(loud, fabsf(in[q][k]));
        if (loud > 1e-6f) t->awake = (int)(0.5f * s->sr);               /* (longer than a trip round) */
        if (t->awake <= 0) continue;
        on = 1;
        loud = 0.0f;
        for (int k = 0; k < n; k++) {
            const float x = lp6(t->b, &t->in, in[q][k] + 1e-18f);
            if (++t->phase >= DOWN) { t->phase = 0; tank_step(t, x, &t->hl, &t->hr); }
            if (t->killed) t->fade *= 0.98f;                            /* (~5 ms) */
            const float l = t->fade * lp6(t->b, &t->ol, t->hl), r = t->fade * lp6(t->b, &t->or_, t->hr);
            out[2 * k] += l; out[2 * k + 1] += r;
            loud = fmaxf(loud, fmaxf(fabsf(l), fabsf(r)));
        }
        if (t->killed && t->fade < 1e-4f) { tank_init(t, q, s->sr); continue; }
        if (loud > 1e-5f) { if (t->awake < (int)(0.5f * s->sr)) t->awake = (int)(0.5f * s->sr); }
        else if ((t->awake -= n) <= 0) tank_init(t, q, s->sr);          /* rung out: emptied, asleep */
    }
    return on;
}

void msprings_kill(msprings_t *s) { for (int i = 0; i < MSPR_TANKS; i++) if (s->t[i].awake > 0) s->t[i].killed = 1; }
