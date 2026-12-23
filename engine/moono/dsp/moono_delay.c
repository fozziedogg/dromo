#include "moono_delay.h"
#include "params.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Time synced: 1/32, 1/16T, 1/16, 1/8T, 1/16D, 1/8, 1/4T, 1/8D, 1/4, 1/2T, 1/4D, 1/2, 1/1T, 1/2D, 1 bar */
const float MDLY_DIVS[MDLY_NDIVS] = { 0.125f, 1.0f / 6.0f, 0.25f, 1.0f / 3.0f, 0.375f, 0.5f, 2.0f / 3.0f,
                                      0.75f, 1.0f, 4.0f / 3.0f, 1.5f, 2.0f, 8.0f / 3.0f, 3.0f, 4.0f };
/* Space synced: the left line's time against the right's */
const float MDLY_RATIOS[MDLY_NRATIOS] = { 0.5f, 2.0f / 3.0f, 0.75f, 1.0f, 4.0f / 3.0f, 1.5f, 2.0f };

static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float onepole(float hz, float sr) { return 1.0f - expf(-2.0f * (float)M_PI * hz / sr); }
static inline uint32_t xs(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }
static inline float rnd(uint32_t *s) { return (float)(xs(s) >> 8) * (1.0f / 8388608.0f) - 1.0f; }   /* -1..1 */

/* a soft, bounded curve (a BBD's compander and its feedback running out of headroom): close to
 * linear under ~0.5, never past +-1.5, so full feedback rings and sings instead of exploding */
static inline float sat(float x) {
    x *= (1.0f / 1.5f);
    if (x > 3.0f) x = 3.0f; else if (x < -3.0f) x = -3.0f;
    return 1.5f * x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}

/* Space synced: in steps, the musical ratios only (the left echo 1/2 .. 2x the time; the time
 * glides to each, so a step never jumps). Free, it is smooth: 2^s. s -1..1 -> log2 */
float moono_delay_space_log2(float s) {
    const float step = 2.0f / (MDLY_NRATIOS - 1);
    int i = (int)lroundf((s + 1.0f) / step);
    if (i < 0) i = 0;
    if (i > MDLY_NRATIOS - 1) i = MDLY_NRATIOS - 1;
    return log2f(MDLY_RATIOS[i]);
}

void moono_delay_times(const float *p, float bpm, float *tl, float *tr) {
    float t;
    const int synced = p[MP_DLY_SYNC] >= 0.5f;
    if (synced) {
        int i = (int)(p[MP_DLY_TIME] * MDLY_NDIVS);
        i = i < 0 ? 0 : i >= MDLY_NDIVS ? MDLY_NDIVS - 1 : i;
        t = 60.0f / (bpm > 20.0f ? bpm : 20.0f) * MDLY_DIVS[i];
    } else t = MDLY_MIN_S * powf(MDLY_MAX_S / MDLY_MIN_S, clampf(p[MP_DLY_TIME], 0.0f, 1.0f));
    float s = clampf((p[MP_DLY_SPACE] - 0.5f) * 2.0f, -1.0f, 1.0f), ratio;
    if (synced) ratio = exp2f(moono_delay_space_log2(s));       /* in steps: the ratios */
    else ratio = exp2f(s);                                      /* 1/2 .. 2, smooth */
    *tl = t * ratio;
    *tr = t;
}

/* the diffusers' lengths (ms), each line its own: a smear, never a pitch */
static const float AP_MS[2][2] = { { 2.9f, 4.7f }, { 3.4f, 5.3f } };

/* warmth: a soft curve set a little off centre, so it bends one side of the wave more than the
 * other (a 2nd harmonic, some 3rd), even at a normal level. Compressive (never steeper than its
 * small-signal slope, which is set back to 1), so it never adds feedback: sat() bounds the rest. */
static inline float soft3(float x) { x = x > 3.0f ? 3.0f : x < -3.0f ? -3.0f : x; return x * (27.0f + x * x) / (27.0f + 9.0f * x * x); }
static inline float warm(float x, float b, float norm) { return (soft3(x + b) - soft3(b)) * norm; }

static inline float allpass(float *b, int *idx, int len, float g, float x) {
    float z = b[*idx];
    float v = x + g * z;
    b[*idx] = v;
    if (++*idx >= len) *idx = 0;
    return z - g * v;
}

void moono_delay_init(moono_delay_t *d, float sr, uint32_t seed) {
    memset(d, 0, sizeof *d);
    d->sr = sr;
    d->s_tone = d->s_dub = -1.0f; d->since = MDLY_LEN;
    for (int i = 0; i < 2; i++) {
        d->ln[i].d = -1.0f; d->ln[i].gate = 1.0f;
        d->ln[i].rng = (seed ? seed : 1u) * 2654435761u + 977u * (uint32_t)(i + 1);
        d->ln[i].wc = i ? 0.0f : 1.0f; d->ln[i].ws = i ? 1.0f : 0.0f;   /* the sides' wow a quarter apart */
    }
}

/* 4-point Hermite between buffer samples: smooth enough that a moving read (the time gliding)
 * bends the pitch without the grit of linear interpolation */
static inline float hermite(const float *b, float pos) {
    int i = (int)floorf(pos);
    float f = pos - (float)i;
    const uint32_t m = MDLY_LEN - 1;
    float y0 = b[(uint32_t)(i - 1) & m], y1 = b[(uint32_t)i & m], y2 = b[(uint32_t)(i + 1) & m], y3 = b[(uint32_t)(i + 2) & m];
    float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}

void moono_delay_kill(moono_delay_t *d) { d->since = 0; }

static void process_chunk(moono_delay_t *d, const float *p, float bpm, const float *in, const float *snd, float *l, float *r, int n);

/* Tone moves filters, the diffusion and the warmth together: it glides (~25 ms), and what it
 * sets is worked out again every 16 samples, so a turned knob is smooth, never a zipper. */
#define MDLY_CHUNK 16
void moono_delay_process(moono_delay_t *d, const float *p, float bpm, const float *in, const float *send, float *l, float *r, int n) {
    float q[MP_COUNT];
    memcpy(q, p, sizeof q);
    const float target = q[MP_DLY_TONE];
    if (d->s_tone < 0.0f) d->s_tone = target;
    const float dub = p[MP_DLY_TYPE] >= 0.5f ? 1.0f : 0.0f;
    if (d->s_dub < 0.0f) d->s_dub = dub;
    const float a = 1.0f - expf(-(float)MDLY_CHUNK / (0.025f * d->sr));
    for (int done = 0; done < n; done += MDLY_CHUNK) {
        int k = n - done < MDLY_CHUNK ? n - done : MDLY_CHUNK;
        d->s_tone += (target - d->s_tone) * a;
        q[MP_DLY_TONE] = d->s_tone;
        d->s_dub = fabsf(dub - d->s_dub) < 1e-3f ? dub : d->s_dub + (dub - d->s_dub) * a;
        q[MP_DLY_TYPE] = d->s_dub;
        process_chunk(d, q, bpm, in + done, send ? send + done : NULL, l + done, r + done, k);
    }
}

/* Dub,
 *  all in the loop, so it builds: the mids overdriven, the lows round the drive (a bass note never breaks
 * up, and its fundamental outlasts the rest: "they don't relate at all" on Rumble), the highs lower, smeared by longer diffusers, the wow deep and quicker */
#define DUB_T 0.45f                                              /* where the drive bends (its ceiling) */
#define DUB_G 1.1f                                               /* ... and its gain (much over this the mids outlast the note: a ring at ~440 Hz) */
#define DUB_BIAS 0.25f                                           /* ... unevenly: a 2nd harmonic */
#define DUB_SPLIT 350.0f                                         /* the lows under this (Hz) go round it, */
#define DUB_LO 1.0f                                              /* ... at this level */
#define DUB_HP (-45.0f)                                             /* the loop's low cut, moved by (Hz): down to ~40, so a bass note's fundamental stays in every repeat */
#define DUB_LP 0.7f                                              /* Tone's corner, down by (of it) */
#define DUB_OUT 1.1f                                             /* the echoes' level, matched to Clean's */
#define DUB_WASH 0.6f                                            /* the longer diffusers */
#define DUB_WOW 4.0f                                             /* the wow's depth, x */
#define DUB_RATE 1.7f                                            /* ... and its speed, x */
/* Tone up, in Dub: not brighter but thinner: a low cut on what comes out and so what goes back,
 * heard at once on what's ringing, and once more each pass; the mids' gain up by what it takes from them */
#define DUB_THIN_LO 60.0f                                        /* its corner (Hz), from just over the centre */
#define DUB_THIN_HI 450.0f                                       /* ... to full up */
#define DUB_THIN_G 0.55f                                         /* the drive's gain, up by */
static const float WASH_MS[2][2] = { { 9.1f, 15.7f }, { 10.9f, 17.9f } };
static void process_chunk(moono_delay_t *d, const float *p, float bpm, const float *in, const float *snd, float *l, float *r, int n) {
    const float dub = p[MP_DLY_TYPE];                            /* 0 .. 1, gliding */
    const float sr = d->sr;
    float t[2];
    moono_delay_times(p, bpm, &t[0], &t[1]);
    const int ping = p[MP_DLY_PING] >= 0.5f, send = p[MP_DLY_MODE] >= 0.5f;

    /* the bucket brigade's own filters follow its clock: a longer time is a slower clock, so a
     * darker line (as on any BBD: 35 ms bright, a second and more muffled, never mud). Gentle:
     * Tone, in the loop, is what darkens each repeat most */
    /* Tone, centred (0.5): the centre a light touch (open, a little warm); down, darker, softer,
     * blurred and warmer; up, brighter and crisp. tone_c -1 .. 1 */
    const float tone_k = clampf(p[MP_DLY_TONE] * 2.0f - 1.0f, -1.0f, 1.0f);
    const float thin = dub * fmaxf(0.0f, tone_k);                /* Dub: up is thinner, */
    const float tone_c = tone_k > 0.0f ? tone_k * (1.0f - dub) : tone_k;   /* ... never brighter */
    const float thin_k = fminf(1.0f, 5.0f * thin);               /* (eased in over the knob's first fifth) */
    const float a_thin = onepole(DUB_THIN_LO * powf(DUB_THIN_HI / DUB_THIN_LO, thin), d->sr);
    const float tone_d = fmaxf(0.0f, -tone_c);                   /* how far darker */
    float a_bbd[2], dt[2];
    const float wow_d = (0.0004f + 0.0008f * 0.5f * (t[0] + t[1])) * sr * (1.0f + (DUB_WOW - 1.0f) * dub);   /* samples */
    const int first = d->ln[0].d < 0.0f;
    for (int i = 0; i < 2; i++) {
        /* bright Tone opens them too (x1 at the centre and darker, ~x3 full bright): a bright
         * repeat keeps its edge */
        float tb = fmaxf(0.0f, tone_c);
        /* (seque 0.4.2: open at the centre, ~12 kHz at 330 ms, so the repeats keep their air;
         * darker Tone closes them too, to ~0.4x) */
        a_bbd[i] = onepole(fminf(clampf(4200.0f / t[i], 4000.0f, 15000.0f)
                                 * (tone_c < 0.0f ? exp2f(-1.3f * tone_d) : exp2f(1.2f * tb * tb)), 0.42f * sr), sr);
        /* dimension: the sides never quite together (left a little late, right a little early,
         * 0.6 %, at most 5 ms): the first echo near the middle, each pass further apart, so
         * the repeats open out wider and further back around a centred dry note */
        float off = fminf(0.006f * t[i], 0.005f);
        /* (less the short diffusers' own delay: they always run, so every pass lands on time) */
        const float ap_d = (float)((int)(AP_MS[i][0] * 0.001f * sr) + (int)(AP_MS[i][1] * 0.001f * sr));
        /* (Dub's longer ones: most of their delay off too, so the smear sits on the beat; and room for its wow) */
        const float wash_d = 0.8f * dub * (WASH_MS[i][0] + WASH_MS[i][1]) * 0.001f * sr, room = dub * (wow_d + 8.0f);
        dt[i] = clampf((t[i] + (i ? -off : off)) * sr - ap_d - wash_d, 4.0f + room, (float)(MDLY_LEN - 8) - room);
        if (d->ln[i].d < 0.0f) d->ln[i].d = dt[i];               /* (the first block: there at once) */
    }
    /* warmth (as a BBD colours each pass): full dark, none bright; with it, a lower low cut */
    const float warmth = tone_c < 0.0f ? 0.2f + 0.8f * tone_d : 0.2f * (1.0f - tone_c);   /* 0.2 at the centre */
    const float a_hp = onepole(90.0f - 30.0f * warmth + DUB_HP * dub, sr);      /* repeats keep out of the bass: 90 .. 60 Hz */
    const float a_dc = onepole(8.0f, sr);
    const float a_body = onepole(320.0f, sr);                    /* the low mids, +~2 dB warm (on the way out) */
    const float lift = 0.28f * warmth;
    const float w_bias = 0.2f * warmth;                          /* the curve's offset: how warm */
    const float w_norm = 1.0f / ((soft3(w_bias + 1e-3f) - soft3(w_bias - 1e-3f)) / 2e-3f);   /* its slope there, back to 1 */
    /* Tone's low pass, at the line's input: every echo through it once more than the last, the
     * first one too (so Tone shapes them all) */
    const float dub_norm = 1.0f / ((soft3(DUB_BIAS + 1e-3f) - soft3(DUB_BIAS - 1e-3f)) / 2e-3f);
    const float dub_g = DUB_G + DUB_THIN_G * thin;
    const float a_tone = onepole((1.0f - DUB_LP * dub) * fminf(tone_c < 0.0f ? 10000.0f * powf(450.0f / 10000.0f, tone_d)   /* 10 kHz at the centre, */
                                                     : 10000.0f * powf(2.0f, tone_c), 0.45f * sr), sr);   /* 450 Hz .. 20 kHz */
    const float fb = 1.2f * clampf(p[MP_DLY_FDBK], 0.0f, 1.0f);   /* past ~0.83 it holds, then sings */
    /* Each repeat comes back rounder than it went in (a BBD's compander, a tape's softness): the
     * compander's lag dips an attack's first few ms, two short allpasses smear it. Tone sets how
     * much: dark, soft and blurred; bright, the edge kept. Never a boost, so never unstable. */
    const float kd = clampf(tone_d / 0.8f, 0.0f, 1.0f), dark = kd * sqrtf(kd);   /* none at the centre and up, all at -4 */
    const float soft = 0.46f * fmaxf(dark, 0.8f * dub);                             /* the lag's depth */
    const float g_ap = 0.315f * dark + (0.55f - 0.315f * dark) * dub;                            /* the diffusion */
    const float a_ea = onepole(1.0f / (2.0f * (float)M_PI * 0.0003f), sr);   /* level: 0.3 ms up, */
    const float a_er = onepole(1.0f / (2.0f * (float)M_PI * 0.06f), sr);     /* 60 ms down, */
    const float a_es = onepole(1.0f / (2.0f * (float)M_PI * 0.002f), sr);    /* the lag: 2 ms */
    int ap_len[2][2], wash_len[2][2];
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) {
        int L = (int)(AP_MS[i][j] * 0.001f * sr);
        ap_len[i][j] = L < 1 ? 1 : L > MDLY_AP ? MDLY_AP : L;
        L = (int)(WASH_MS[i][j] * 0.001f * sr);
        wash_len[i][j] = L < 1 ? 1 : L > MDLY_WASH ? MDLY_WASH : L;
    }
    const float mix = clampf(p[MP_DLY_MIX], 0.0f, 1.0f);
    const float dry = send ? 1.0f : cosf(mix * (float)M_PI * 0.5f);
    const float wet = send ? 1.0f : sinf(mix * (float)M_PI * 0.5f);
    const float into = send ? mix : 1.0f;                        /* Send: Mix at the way in, what rings rings on */
    const float a_in = 1.0f - expf(-1.0f / (0.002f * sr));        /* (quick: a step's own Mix catches its attack) */
    const float a_s = 1.0f - expf(-1.0f / (0.02f * sr));          /* gains: 20 ms */
    const float a_kill = 1.0f - expf(-1.0f / (0.001f * sr));
    const float a_d = 1.0f - expf(-1.0f / (0.25f * sr));          /* the time: glides (bends) over ~0.25 s, */
    const float a_v = 1.0f - expf(-1.0f / (0.03f * sr));          /* the bend easing in and out (~30 ms) */
    const float a_w = 1.0f - expf(-1.0f / (0.7f * sr));           /* the wander's own smoothing */
    const float wow_r = 1.0f + (DUB_RATE - 1.0f) * dub;
    const float wow_w[2] = { 2.0f * (float)M_PI * 0.41f / sr * wow_r, 2.0f * (float)M_PI * 0.53f / sr * wow_r };
    const float a_lo = onepole(DUB_SPLIT, sr);
    const uint32_t cut = (uint32_t)(0.008f * sr);                /* after a kill: nothing goes round this long, then the filters emptied (what was left sang up again past 0.83 Feedback) */
    if (first) { d->s_fb = fb; d->s_dry = dry; d->s_wet = wet; d->s_in = into; }  /* (no fade in at load) */

    for (int k = 0; k < n; k++) {
        d->s_fb += (fb - d->s_fb) * a_s;
        d->s_dry += (dry - d->s_dry) * a_s;
        d->s_wet += (wet - d->s_wet) * a_s;
        d->s_in += (into - d->s_in) * a_in;
        float y[2];
        for (int i = 0; i < 2; i++) {
            mdly_line_t *ln = &d->ln[i];
            float want = clampf((dt[i] - ln->d) * a_d, -0.5f, 0.5f);   /* at most half a sample a sample: */
            ln->dv += (want - ln->dv) * a_v;                     /* a big jump bends, at most a fifth-ish, */
            ln->d += ln->dv;                                     /* and the bend itself eases in (no corner) */
            if (--ln->drift_n <= 0) { ln->drift_to = rnd(&ln->rng); ln->drift_n = (int)(sr * (0.6f + 0.5f * (rnd(&ln->rng) + 1.0f))); }
            ln->drift += (ln->drift_to - ln->drift) * a_w;
            /* wow: each side its own slow sine (0.41, 0.53 Hz), 0.4 ms + 0.08 % deep: the sides
             * gently chorus against each other, a few cents at most */
            float rot = wow_w[i], c0 = ln->wc;
            ln->wc = c0 - rot * ln->ws; ln->ws = ln->ws + rot * ln->wc;    /* (stable: the 'magic circle') */
            float dd = ln->d * (1.0f + 0.0015f * ln->drift) + wow_d * ln->ws;   /* +-0.15 % wander, and the wow */
            float v = hermite(d->buf[i], (float)d->w - dd);
            if (d->since < MDLY_LEN) {                           /* after a kill: only what was written since */
                const int open = dd + 4.0f < (float)d->since;
                ln->gate += ((open ? 1.0f : 0.0f) - ln->gate) * a_kill;
                if (!open && ln->gate < 1e-3f) ln->gate = 0.0f;  /* (shut, after 7 ms: a trace let by would grow again) */
                v *= ln->gate;
            } else ln->gate = 1.0f;
            ln->rec += (v - ln->rec) * a_bbd[i];                 /* the output's reconstruction filter */
            ln->body += (ln->rec - ln->body) * a_body;
            y[i] = ln->rec + lift * ln->body;
            ln->thin += (y[i] - ln->thin) * a_thin;
            if (thin > 0.0f) y[i] -= thin_k * ln->thin;
        }
        const float x = in[k], xs = snd ? snd[k] : x * d->s_in;
        if (d->since < MDLY_LEN) d->since++;
        for (int i = 0; i < 2; i++) {
            mdly_line_t *ln = &d->ln[i];
            float src = ping ? y[1 - i] : y[i];                  /* Ping Pong: each line feeds the other */
            float h = src - ln->hp_x + (1.0f - a_hp) * ln->hp_y; /* one-pole high pass */
            ln->hp_x = src; ln->hp_y = h;
            float v = (ping && i == 1 ? 0.0f : xs) + d->s_fb * h + 1e-20f;   /* Ping Pong: in on the left */
            ln->tone += (v - ln->tone) * a_tone;                 /* Tone: the new note and the repeats */
            v = ln->tone;
            /* the compander's lag: the level jumps at an attack, its slowed copy follows */
            float a = fabsf(v);
            ln->env += (a - ln->env) * (a > ln->env ? a_ea : a_er);
            ln->env_s += (ln->env - ln->env_s) * a_es;
            float g = (ln->env_s + 1e-6f) / (ln->env + 1e-6f);
            v *= 1.0f - soft * (1.0f - (g < 1.0f ? g : 1.0f));
            /* (always run: at no diffusion still a few ms' delay, so switching them would jump) */
            v = allpass(ln->ap[0], &ln->ap_i[0], ap_len[i][0], g_ap, v);
            v = allpass(ln->ap[1], &ln->ap_i[1], ap_len[i][1], g_ap, v);
            if (dub > 0.0f) {
                ln->lo += (v - ln->lo) * a_lo;
                float u = DUB_LO * ln->lo + DUB_T * warm((v - ln->lo) * (dub_g / DUB_T), DUB_BIAS, dub_norm);
                u = allpass(ln->wash[0], &ln->wash_i[0], wash_len[i][0], DUB_WASH, u);
                u = allpass(ln->wash[1], &ln->wash_i[1], wash_len[i][1], DUB_WASH, u);
                v += dub * (u - v);
            }
            if (warmth > 0.001f) v += warmth * (warm(v, w_bias, w_norm) - v);   /* each pass a little warmer */
            float hdc = v - ln->dc_x + (1.0f - a_dc) * ln->dc_y; /* (and no DC from it) */
            ln->dc_x = v; ln->dc_y = hdc; v = hdc;
            v = sat(v);
            ln->aa1 += (v - ln->aa1) * a_bbd[i];                 /* the anti-alias filter: two poles */
            ln->aa2 += (ln->aa1 - ln->aa2) * a_bbd[i];
            d->buf[i][d->w] = d->since <= cut ? 0.0f : ln->aa2;
            if (d->since == cut) {
                ln->aa1 = ln->aa2 = ln->rec = ln->hp_x = ln->hp_y = ln->tone = ln->env = ln->env_s = ln->dc_x = ln->dc_y = ln->body = ln->lo = ln->thin = 0.0f;
                memset(ln->ap, 0, sizeof ln->ap); memset(ln->wash, 0, sizeof ln->wash);
            }
        }
        d->w = (d->w + 1) & (MDLY_LEN - 1);                      /* (wrapped: a float position stays exact) */
        /* the echoes' own ceiling: clear at a normal level, singing at full Feedback stays under
         * full scale (an open line keeps its peaks) */
        const float wet_k = dub > 0.0f ? d->s_wet * (1.0f + (DUB_OUT - 1.0f) * dub) : d->s_wet;
        const float yl = 0.95f * soft3(y[0] * (1.0f / 0.95f)), yr = 0.95f * soft3(y[1] * (1.0f / 0.95f));
        l[k] = x * d->s_dry + yl * wet_k;
        r[k] = x * d->s_dry + yr * wet_k;
    }
}

/* ---- the FX page's glue and iron (moono_delay.h) ---------------------------------------------- */

static float co_ms(float ms, float sr) { return 1.0f - expf(-1000.0f / (ms * sr)); }

void mglue_init(mglue_t *g, float sr) {
    memset(g, 0, sizeof *g);
    g->sr = sr;
    g->sm = co_ms(20.0f, sr);
    g->rms_a = co_ms(10.0f, sr);
    g->hp_a = expf(-2.0f * (float)M_PI * 90.0f / sr);
    g->af_c = co_ms(80.0f, sr); g->as_c = co_ms(400.0f, sr); g->rs_c = co_ms(1500.0f, sr);
    g->g_c = co_ms(1.0f, sr);
    g->tfa = co_ms(0.5f, sr); g->tfr = co_ms(200.0f, sr); g->tsa = co_ms(6.0f, sr);   /* a pluck's front outruns 6 ms; a lead's 13 ms rise hardly */
    g->shu = co_ms(5.0f, sr); g->shd = co_ms(2000.0f, sr);
    g->lo_c = onepole(220.0f, sr); g->ph_c = onepole(30.0f, sr); g->fz_c = onepole(9000.0f, sr);
    g->en_c = co_ms(300.0f, sr);
    g->pk_r = expf(-1000.0f / (30.0f * sr));
    g->mk_c = co_ms(300.0f, sr);
    g->tr_c = co_ms(500.0f, sr);
    g->pkr_c = co_ms(300.0f, sr); g->enr_c = co_ms(5.0f, sr);
    g->la = -9.0f;                     /* (a typical Moono, -12 dB rms, till it has heard this one) */
}

/* COMP's curve at c: reduction (dB, <= 0) for a level (dB, a sine's peak), soft knee 12 dB; c 0: none */
static float glue_curve(float c, float lvl) {
    const float thr = -6.0f - 30.0f * c, k = 1.0f / (1.0f + 4.0f * c) - 1.0f, knee = 12.0f;   /* to 5:1 */
    const float over = lvl - thr;
    if (2.0f * over < -knee) return 0.0f;
    if (2.0f * over > knee) return k * over;
    const float u = over + 0.5f * knee;
    return k * u * u / (2.0f * knee);
}

/* the web build's listening test (tools/dfamweb, -DMGLUE_EXP; the Move's build has none of it): COMP as
 * a punch compressor (user: "more robust, but weaker overall"): the hit's front through (15 ms attack),
 * made up in full by the reduction's own average plus up to 4 dB, into a soft ceiling under full scale */
#ifdef MGLUE_EXP
int mglue_exp;
#else
#define mglue_exp 0
#endif

void mglue_process(mglue_t *g, float comp, float colr, float rel, float *x, int n) {
    comp = clampf(comp, 0.0f, 1.0f); colr = clampf(colr, 0.0f, 1.0f);
    const int autor = rel <= 0.005f;                                     /* REL 0: AUTO */
    const float rel_c = autor ? g->af_c : co_ms(40.0f * powf(30.0f, clampf(rel, 0.0f, 1.0f)), g->sr);
    if (comp <= 0.0f && colr <= 0.0f && g->c_s <= 0.0f && g->col_s <= 0.0f) return;   /* off: untouched */
    const float att_p = mglue_exp ? co_ms(15.0f, g->sr) : 0.0f, mk_p = mglue_exp ? co_ms(400.0f, g->sr) : 0.0f;
    for (int i = 0; i < n; i++) {
        g->c_s += (comp - g->c_s) * g->sm;   if (fabsf(comp - g->c_s) < 1e-4f) g->c_s = comp;
        g->col_s += (colr - g->col_s) * g->sm; if (fabsf(colr - g->col_s) < 1e-4f) g->col_s = colr;
        const float in = x[i];
        float y = in;
        /* the sound's fronts: a fast and a slow envelope; where the fast runs ahead, a note starts */
        const float a = fabsf(in);
        g->tf += (a - g->tf) * (a > g->tf ? g->tfa : g->tfr);
        g->ts += (a - g->ts) * (a > g->ts ? g->tsa : g->tfr);
        float front = 0.0f;
        if (g->tf > g->ts && g->ts > 1e-5f) { front = 20.0f * log10f(g->tf / g->ts); if (front > 15.0f) front = 15.0f; }
        g->sharp += (front - g->sharp) * (front > g->sharp ? g->shu : g->shd);   /* the recent notes' fronts */
        const float sharp = clampf(g->sharp / 6.0f, 0.0f, 1.0f);              /* 0 soft (a pad, a lead) .. 1 a pluck */
        if (g->c_s > 0.0f) {
            g->hp1 = g->hp_a * (g->hp1 + in - g->hpx1); g->hpx1 = in;          /* the detector: no deep lows */
            g->hp2 = g->hp_a * (g->hp2 + g->hp1 - g->hpx2); g->hpx2 = g->hp1;
            g->ms += (g->hp2 * g->hp2 - g->ms) * g->rms_a;
            const float ah = fabsf(g->hp2);
            g->pk = ah > g->pk ? ah : g->pk * g->pk_r;
            const float lr_ = 10.0f * log10f(g->ms + 1e-12f) + 3.0f, lp_ = 20.0f * log10f(g->pk + 1e-9f);
            const float lvl = lr_ > lp_ ? lr_ : lp_;                             /* (a sine: both its peak) */
            if (lvl > -50.0f) g->la += (lvl - g->la) * g->mk_c;              /* the sound's own level (not in silence) */
            const float t = glue_curve(g->c_s, lvl);
            if (mglue_exp) {                                                    /* (the test: the punch compressor) */
                g->gr += (t - g->gr) * (t < g->gr ? att_p : rel_c);
                g->slow += (g->gr - g->slow) * mk_p;                            /* the reduction, on average */
                const float gdb = g->gr - g->slow + 4.0f * g->c_s;               /* made up in full, then more */
                g->g_s += (gdb - g->g_s) * g->g_c;
                y *= exp2f(g->g_s * (1.0f / 6.0206f));
                const float ay = fabsf(y);                                      /* the soft ceiling: 0.8 .. 0.98 */
                if (ay > 0.8f) y = copysignf(0.8f + 0.18f * tanhf((ay - 0.8f) / 0.18f), y);
            } else {
            const float att_ms = 1.0f + 29.0f * sharp;                          /* a pluck: its front through */
            const float att = 1000.0f / (att_ms * g->sr + 1000.0f);         /* (co_ms, without an expf a sample) */
            if (t < g->gr) g->gr += (t - g->gr) * att;
            else g->gr += (t - g->gr) * rel_c;
            g->slow += (t - g->slow) * (t < g->slow ? g->as_c : g->rs_c);
            const float r = autor && g->slow < g->gr ? g->slow : g->gr;   /* a set release: that alone */
            /* make-up: the curve's guess at the sound's own level (follows the knob at once), trimmed by
             * what's measured, in against out, till they match plus 0.5 dB, within 6 dB (user: "needs
             * better makeup gain": the guess alone came out up to 3 dB down) */
            const float mk = -glue_curve(g->c_s, g->la);
            g->mk += (mk - g->mk) * (mk > g->mk ? att : rel_c);                 /* moving as the reduction does */
            float gdb = r + g->mk + g->trim;
            /* the peak guard (user: the make-up "clips easily"): where the sound is at its recent peak,
             * no more than 1 dB over it; quieter between (the body), the make-up's room grows */
            const float ain = fabsf(in);
            g->pk_in = ain > g->pk_in ? ain : g->pk_in + (ain - g->pk_in) * g->pkr_c;
            g->env_in = ain > g->env_in ? ain : g->env_in + (ain - g->env_in) * g->enr_c;
            float cap = 4.5f + 3.0f * sharp;
            const float room = 20.0f * log10f((g->pk_in + 1e-6f) / (g->env_in + 1e-6f)) + 1.0f;
            if (room < cap) cap = room;                               /* never past the dry sound by more than this: */
            if (gdb > cap) gdb = cap;                                            /* a pluck's front a touch proud (its punch), no burst */
            if (lvl > -50.0f) {
                const float out = in * exp2f(g->g_s * (1.0f / 6.0206f));
                g->e_in += (in * in - g->e_in) * g->mk_c;
                g->e_out += (out * out - g->e_out) * g->mk_c;
                if (g->e_out > 1e-9f && g->e_in > 1e-9f) {
                    /* matched, plus a little more the harder it works (user: "still not enough makeup"): +0.5 .. +3 dB */
                    const float err = clampf(10.0f * log10f(g->e_in / g->e_out) + 0.5f + 2.5f * g->c_s, -3.0f, 3.0f);
                    g->trim = clampf(g->trim + err * g->tr_c, -6.0f, 6.0f);
                }
            }
            g->g_s += (gdb - g->g_s) * g->g_c;
            y *= exp2f(g->g_s * (1.0f / 6.0206f));
            /* and at the very front of a note (the gain still easing down from the quiet before it), a soft
             * ceiling 1 dB over the dry sound's recent peak: rounded off, never clipped */
            const float c = fminf(1.122f * g->pk_in, 0.95f) + 1e-6f, ay = fabsf(y);    /* (and under full scale) */
            if (ay > 0.8f * c) y = copysignf(0.8f * c + 0.2f * c * tanhf((ay - 0.8f * c) / (0.2f * c)), y);
            }
        } else { g->gr = g->slow = g->g_s = g->mk = g->e_in = g->e_out = g->trim = 0.0f; }
        /* COLR: the lows (and how much of the sound they are) */
        g->lo += (y - g->lo) * g->lo_c;
        g->ph += (y - g->ph) * g->ph_c;
        if (g->col_s > 0.0f) {
            g->e_lo += (g->lo * g->lo - g->e_lo) * g->en_c;
            g->e_all += (y * y - g->e_all) * g->en_c;
            /* how much is low end (this one-pole's share: Glide Lead .11, Duo Lead .16, Long Pluck .26 | Para Keys
             * .45, Slow Pad .46, Round Bass .92): 0 mid-heavy .. 1 bass-heavy */
            const float low = clampf((g->e_lo / (g->e_all + 1e-9f) - 0.28f) / 0.15f, 0.0f, 1.0f);
            const float k = 6.24f * g->col_s;                                   /* the lows' drive at the top: a little past the "2" picked by ear */
            float z = y + (k > 1e-3f ? tanhf(k * g->lo) / k - g->lo : 0.0f);
            /* the flux (the 30 Hz integral, scaled to unity at 250 Hz): lows swing far, highs hardly; what
             * saturating loses, differentiated back to the signal's scale */
            const float p = g->ph * (250.0f / 30.0f);
            const float e = tanhf(2.0f * p) * 0.5f - p;
            const float de = (e - g->ep) * (g->sr / (2.0f * (float)M_PI * 250.0f)); g->ep = e;
            g->fz += (de - g->fz) * g->fz_c;
            z += 0.8f * g->col_s * (1.0f - low) * g->fz;                        /* mid-heavy: the core into the mids */
            y = z;
        } else { g->ep = g->fz = 0.0f; }
        x[i] = y;
    }
}
