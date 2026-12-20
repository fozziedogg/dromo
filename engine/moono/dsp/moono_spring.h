/* A spring reverb: two tanks, BIG (a guitar amp's 17-inch one) and SML (a 7-inch one, the Moog
 * Grandmother's kind), both picked by ear. They belong to whoever mixes the synths, not to one synth: every track
 * sends into the same two (seque's synth.c; tools/dfamweb/web.c), after its own delay, so the echoes fall in.
 * A sound's two controls: MP_SPR_MIX, how much goes in (0: off), and MP_SPR_TYPE, which.
 *
 * In a tank, springs side by side. In each, a long chain of first-order allpasses delays the highs more than the lows
 * (a spring's dispersion: each echo a little chirp, the "boing"), inside a loop as long as there and back, so every
 * echo is more smeared than the last. A spring carries little over 4 kHz, so it all runs at a fifth of the rate, where
 * the chain's slowest frequency is the spring's own top. What goes in is driven: a hard hit splashes.
 * Plain C11, no allocation, realtime safe. */
#ifndef MOONO_SPRING_H
#define MOONO_SPRING_H
#include <stdint.h>
#define MSPR_N 4                    /* springs, at most */
#define MSPR_AP 90                  /* allpasses in a chain */
#define MSPR_LEN 1024               /* a loop, at most (samples at the low rate) */
enum { MSPR_BIG, MSPR_SML, MSPR_TANKS };
typedef struct { float z[3][2]; } mspr_lp_t;      /* a 6-pole low pass */
typedef struct {
    int type, phase;
    float fs, b[3][5];              /* the low rate; the low pass down and up again */
    float a[MSPR_N], len[MSPR_N], g[MSPR_N], a_lp, k_hp, a_dc, a_mod;
    uint32_t w, rng;
    float hp_x, hp_y, dc[MSPR_N], lp[MSPR_N];
    float ap[MSPR_AP][MSPR_N];
    float buf[MSPR_LEN][MSPR_N];
    float mod[MSPR_N], mod_to[MSPR_N]; int mod_n;
    mspr_lp_t in, ol, or_;
    float hl, hr;                   /* the last low sample, held */
    int awake;                      /* samples still to run (0: silent, costs nothing) */
    float fade;                     /* 1; to 0 when killed */
    int killed;
} mspring_t;
typedef struct { float sr, g_c; mspring_t t[MSPR_TANKS]; } msprings_t;

void msprings_init(msprings_t *s, float sr);
/* One synth's output (stereo, interleaved) into the tanks' inputs (added): type and mix, its MP_SPR_*; g, its own two
 * levels as they glide (start at 0) */
void msprings_feed(const msprings_t *s, int type, float mix, float g[MSPR_TANKS], const float *lr, float *const in[MSPR_TANKS], int n);
/* The tanks' sound added to out (stereo, interleaved); a tank with nothing in it is skipped. 1 while one still sounds */
int  msprings_process(msprings_t *s, const float *const in[MSPR_TANKS], float *out, int n);
void msprings_kill(msprings_t *s);  /* silent in a few ms */
#endif
