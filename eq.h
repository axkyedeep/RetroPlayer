/* "Sound changer": a 5-band equaliser with presets (bass boost, jazz, rock, ...).
 * Portable C, integer maths in the audio path (no floating point, no denormals). */
#ifndef EQ_H
#define EQ_H
#include <stdint.h>

#define EQ_BANDS    5
#define EQ_PRESETS  11
#define EQ_MAX_FRAMES 4112                /* longest buffer eq_process() handles in one go */

extern const char *const eq_names[EQ_PRESETS];

typedef struct { int32_t b0, b1, b2, a1, a2; } EqCoef;          /* Q28 */
typedef struct { int32_t x1, x2, y1, y2; } EqState;             /* Q12 samples */

typedef struct {
    int active;                           /* 0 = flat, the audio passes untouched */
    int nsec;                             /* filter sections in use */
    int need_prime;                       /* start the filters from the signal, not from silence */
    EqCoef c[EQ_BANDS];
    EqState st[EQ_BANDS][2];              /* per section, per channel */
} EqChain;

typedef struct {
    int rate, preset;
    int fade_left, fade_total;            /* frames left of the cross-fade to a new preset */
    EqChain cur, old;
    short tmp[EQ_MAX_FRAMES * 2];
} Eq;

/* Start (or restart) for a sample rate and preset. */
void eq_init(Eq *e, int rate, int preset);
/* Switch preset: cross-fades over about 90 ms so there is no click. */
void eq_select(Eq *e, int preset);
/* Filter interleaved stereo 16-bit audio in place. */
void eq_process(Eq *e, short *buf, int frames);

#endif
