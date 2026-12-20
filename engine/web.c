/* Dromo in a browser: the synth plugin as it runs on the Ableton Move, driven by the same key=value
 * messages. This file stands in for the sequencer around it: the tempo, the beat and the spring reverb. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "plugin_api_v1.h"
#include "moono_spring.h"

#define FRAMES 128

plugin_api_v2_t *move_plugin_init_v2(const host_api_v1_t *host);
static host_api_v1_t host;
static plugin_api_v2_t *api;
static void *inst;
static double beat = -1.0;
static float bpm = 120.0f;
static float host_bpm(void) { return bpm; }
static double host_beat(void) { return beat; }

static char key_buf[64], val_buf[8192], get_buf[256];
static int16_t pcm[2 * FRAMES];
static float out[2 * FRAMES];
static msprings_t springs;
static float spring_gain[MSPR_TANKS];

char *web_key(void) { return key_buf; }
char *web_val(void) { return val_buf; }
char *web_got(void) { return get_buf; }
float *web_out(void) { return out; }

int web_init(void) {
    msprings_init(&springs, 44100);
    host.get_bpm = host_bpm; host.get_beat_position = host_beat; host.sample_rate = 44100;
    api = move_plugin_init_v2(&host);
    inst = api ? api->create_instance(".", "") : 0;
    return inst != 0;
}
/* silence at once: the steps stopped, the echoes emptied. The note's last moment would slip into the emptied
 * delay and, at full feedback, grow back: so the output stays shut while it dies, then all is emptied again (sooner if something is played) */
#define KILL_BLOCKS 172                                  /* half a second: the engine's DC filter settles too */
static int killing;
static void empty(void) {
    api->set_param(inst, "df_kill", "1");
    msprings_init(&springs, 44100);
    for (int i = 0; i < MSPR_TANKS; i++) spring_gain[i] = 0.0f;
}
void web_kill(void) { empty(); killing = KILL_BLOCKS; }
static void reopen(void) { if (killing > 0) { killing = 0; empty(); } }
void web_set(void) {
    if (!strcmp(key_buf, "df_strike") || !strcmp(key_buf, "df_jump")) reopen();
    api->set_param(inst, key_buf, val_buf);
}
/* the beat, for following another clock */
double web_beat(void) { return beat; }
void web_seek(double b) { beat = b < 0.0 ? 0.0 : b; }
int web_get(void) {
    int n = api->get_param(inst, key_buf, get_buf, sizeof get_buf);
    if (n < 0) n = 0;
    if (n >= (int)sizeof get_buf) n = sizeof get_buf - 1;
    get_buf[n] = 0;
    return n;
}
static float param(const char *key) { char s[32] = "0"; api->get_param(inst, key, s, sizeof s); return (float)atof(s); }

/* one block (at most FRAMES); interleaved stereo in web_out */
void web_render(int frames, float tempo, int playing) {
    static int was_playing;
    if (playing && !was_playing) reopen();
    was_playing = playing;
    bpm = tempo;
    if (!playing) beat = -1.0; else if (beat < 0.0) beat = 0.0;
    api->render_block(inst, pcm, frames);
    float wet[2 * FRAMES] = { 0 }, a[FRAMES] = { 0 }, b[FRAMES] = { 0 };
    float *in[MSPR_TANKS] = { a, b }; const float *cin[MSPR_TANKS] = { a, b };
    for (int i = 0; i < 2 * frames; i++) out[i] = pcm[i] * (1.0f / 32768.0f);
    msprings_feed(&springs, (int)param("spr_type"), param("spr_mix") / 10.0f, spring_gain, out, in, frames);
    if (msprings_process(&springs, cin, wet, frames))
        for (int i = 0; i < 2 * frames; i++) {              /* rounded off near full, never clipped */
            const float y = out[i] + wet[i], m = fabsf(y);
            out[i] = m > 0.8f ? copysignf(0.8f + 0.19f * tanhf((m - 0.8f) / 0.19f), y) : y;
        }
    if (killing > 0) {
        const int first = killing == KILL_BLOCKS;           /* (the first block fades out, no click) */
        for (int i = 0; i < 2 * frames; i++) out[i] = first ? out[i] * (1.0f - (float)(i / 2 + 1) / frames) : 0.0f;
        if (--killing % (KILL_BLOCKS / 2) == 0) empty();    /* (halfway too: the delay's own smear rings on a little) */
    }
    if (playing) beat += frames * (double)bpm / 60.0 / 44100.0;
}
