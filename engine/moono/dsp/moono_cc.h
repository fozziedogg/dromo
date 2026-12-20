/*
 * Moono's MIDI CC map: every control on a fixed CC, for sequencers. Shared by the Schwung slot
 * plugin (src/plugin.c) and seque, which builds the engine in.
 *
 * Page by page: Play 14-20, Osc 21-26, Env 27-31 79-81, Mod 82-88, Misc 89-90 102-106, the Shift
 * layers 107-116 (macros, the slot plugin's: 41-48). Kept clear of the reserved ones (mod wheel 1,
 * volume 7, pan 10, sustain 64-69, modes 120-127) and of 71-78, Move's own knobs. 0..127 covers the
 * control's range; a centred one (Osc 2 Tune, LFO Fade) has its centre at 64.
 * tools/seque_device.mjs reads this table for seque's MOONO device.
 */
#ifndef MOONO_CC_H
#define MOONO_CC_H

#include "moono_dsp.h"

enum { MOONO_CC_DIAL, MOONO_CC_BIPOLAR, MOONO_CC_SEMIS, MOONO_CC_ENUM, MOONO_CC_QUALITY, MOONO_CC_FILTER, MOONO_CC_WAVE };
typedef struct { int cc; const char *key; int id; int kind; } moono_cc_t;

extern const moono_cc_t MOONO_CCS[];
extern const int MOONO_NCCS;

/* the entry for a CC, or NULL */
const moono_cc_t *moono_cc_find(int cc);
/* a CC's value (0..127) as the engine's value for that control (0..1, an enum's index, ...) */
float moono_cc_value(const moono_cc_t *c, int v);
/* set the control a CC is on; 0 if the CC is not one of Moono's */
int moono_cc(moono_t *m, int cc, int v);

#endif
