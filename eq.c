#include <math.h>
#include <string.h>
#include "eq.h"

/* Five bands: low shelf, three peaking filters, high shelf. Gains are in dB.
 * To keep loud passages from clipping, each preset also lowers the overall level a little
 * (45% of its biggest boost) and the result goes through a soft limiter. */
#define BAND_FREQ { 120.0, 250.0, 1000.0, 3500.0, 9000.0 }

#define EQ_LIST(X) \
    X("Normal",      0,  0,  0,  0,  0) \
    X("Bass Boost",  8,  3,  0,  0,  0) \
    X("Bass Max",   12,  5,  0, -1,  0) \
    X("Hip Hop",     7,  3, -1,  2,  3) \
    X("Dance",       7,  1, -2,  2,  5) \
    X("Rock",        5,  2, -2,  3,  4) \
    X("Pop",        -1,  2,  3,  3,  0) \
    X("Jazz",        4,  2, -1,  2,  3) \
    X("Classical",   2,  0,  0,  1,  3) \
    X("Vocal",      -3, -1,  3,  4,  1) \
    X("Treble",      0,  0,  0,  4,  8)

#define X_NAME(n, a, b, c, d, e) n,
#define X_GAIN(n, a, b, c, d, e) { a, b, c, d, e },
const char *const eq_names[EQ_PRESETS] = { EQ_LIST(X_NAME) };
static const double k_gain[EQ_PRESETS][EQ_BANDS] = { EQ_LIST(X_GAIN) };
static const double k_freq[EQ_BANDS] = BAND_FREQ;

enum { LOWSHELF, PEAK, HIGHSHELF };
static const int k_kind[EQ_BANDS] = { LOWSHELF, PEAK, PEAK, PEAK, HIGHSHELF };

#define QBITS 28
#define QONE  ((double)(1 << QBITS))

static int32_t quant(double v)
{
    double q = v * QONE;
    if (q > 2147483000.0) q = 2147483000.0;
    if (q < -2147483000.0) q = -2147483000.0;
    return (int32_t)(q >= 0 ? q + 0.5 : q - 0.5);
}

/* RBJ audio-EQ-cookbook biquads. `pre` scales the numerator (overall level). */
static void design(EqCoef *o, int kind, double f, double db, double rate, double pre)
{
    double A = pow(10.0, db / 40.0);
    if (f > 0.42 * rate) f = 0.42 * rate;                    /* stay clear of the Nyquist frequency */
    double w0 = 2.0 * 3.14159265358979323846 * f / rate, cw = cos(w0), sw = sin(w0);
    double b0, b1, b2, a0, a1, a2;
    if (kind == PEAK) {
        double al = sw / (2.0 * 1.0);                        /* Q = 1 */
        b0 = 1 + al * A; b1 = -2 * cw; b2 = 1 - al * A;
        a0 = 1 + al / A; a1 = -2 * cw; a2 = 1 - al / A;
    } else {
        double beta = 2.0 * sqrt(A) * (sw / 2.0) * 1.41421356237;   /* shelf slope S = 1 */
        if (kind == LOWSHELF) {
            b0 = A * ((A + 1) - (A - 1) * cw + beta);
            b1 = 2 * A * ((A - 1) - (A + 1) * cw);
            b2 = A * ((A + 1) - (A - 1) * cw - beta);
            a0 = (A + 1) + (A - 1) * cw + beta;
            a1 = -2 * ((A - 1) + (A + 1) * cw);
            a2 = (A + 1) + (A - 1) * cw - beta;
        } else {
            b0 = A * ((A + 1) + (A - 1) * cw + beta);
            b1 = -2 * A * ((A - 1) + (A + 1) * cw);
            b2 = A * ((A + 1) + (A - 1) * cw - beta);
            a0 = (A + 1) - (A - 1) * cw + beta;
            a1 = 2 * ((A - 1) - (A + 1) * cw);
            a2 = (A + 1) - (A - 1) * cw - beta;
        }
    }
    o->b0 = quant(pre * b0 / a0); o->b1 = quant(pre * b1 / a0); o->b2 = quant(pre * b2 / a0);
    o->a1 = quant(a1 / a0);       o->a2 = quant(a2 / a0);
}

static void build(EqChain *c, int preset, int rate)
{
    double maxg = 0, pre;
    memset(c, 0, sizeof *c);
    if (preset < 0 || preset >= EQ_PRESETS || rate < 4000) return;
    for (int b = 0; b < EQ_BANDS; b++) if (k_gain[preset][b] > maxg) maxg = k_gain[preset][b];
    pre = pow(10.0, -0.45 * maxg / 20.0);
    for (int b = 0; b < EQ_BANDS; b++) {
        double g = k_gain[preset][b];
        if (g > -0.25 && g < 0.25) continue;                 /* band left flat: skip it */
        design(&c->c[c->nsec], k_kind[b], k_freq[b], g, rate, c->nsec == 0 ? pre : 1.0);
        c->nsec++;
    }
    c->active = c->nsec > 0;
}

static inline short limit(int32_t v)
{
    if (v > 28000) { int32_t o = v - 28000; if (o > 400000) o = 400000; v = 28000 + (4767 * o) / (o + 8000); }
    else if (v < -28000) { int32_t o = -28000 - v; if (o > 400000) o = 400000; v = -28000 - (4767 * o) / (o + 8000); }
    return (short)v;
}

/* Start every filter as if the signal had been steady at the first sample, so switching
 * presets does not make the filters ring up from silence (that would thump). */
static void prime(EqChain *c, int l, int r)
{
    for (int ch = 0; ch < 2; ch++) {
        int64_t x = (int64_t)(ch ? r : l) * 4096;
        for (int s = 0; s < c->nsec; s++) {
            const EqCoef *k = &c->c[s];
            int64_t num = (int64_t)k->b0 + k->b1 + k->b2;
            int64_t den = ((int64_t)1 << QBITS) + k->a1 + k->a2;
            int64_t y = den != 0 ? x * num / den : x;
            EqState *st = &c->st[s][ch];
            st->x1 = st->x2 = (int32_t)x;
            st->y1 = st->y2 = (int32_t)y;
            x = y;
        }
    }
    c->need_prime = 0;
}

static void run(EqChain *c, short *buf, int frames)
{
    if (!c->active || frames <= 0) return;
    if (c->need_prime) prime(c, buf[0], buf[1]);
    for (int i = 0; i < frames; i++) {
        for (int ch = 0; ch < 2; ch++) {
            int32_t x = (int32_t)buf[2 * i + ch] * 4096;     /* Q12 */
            for (int s = 0; s < c->nsec; s++) {
                const EqCoef *k = &c->c[s];
                EqState *st = &c->st[s][ch];
                int64_t acc = (int64_t)k->b0 * x + (int64_t)k->b1 * st->x1 + (int64_t)k->b2 * st->x2
                            - (int64_t)k->a1 * st->y1 - (int64_t)k->a2 * st->y2;
                int32_t y = (int32_t)((acc + ((int64_t)1 << (QBITS - 1))) >> QBITS);   /* rounded, so no DC drift */
                st->x2 = st->x1; st->x1 = x;
                st->y2 = st->y1; st->y1 = y;
                x = y;
            }
            buf[2 * i + ch] = limit((x + 2048) >> 12);
        }
    }
}

void eq_init(Eq *e, int rate, int preset)
{
    memset(e, 0, sizeof *e);
    e->rate = rate;
    e->preset = preset;
    build(&e->cur, preset, rate);
    e->cur.need_prime = 1;
}

void eq_select(Eq *e, int preset)
{
    if (preset == e->preset) return;
    e->old = e->cur;
    e->old.need_prime = 0;
    build(&e->cur, preset, e->rate);
    e->cur.need_prime = 1;
    e->preset = preset;
    e->fade_total = e->fade_left = 4096;
}

static void slice(Eq *e, short *buf, int frames)
{
    if (e->fade_left > 0) {
        int n = frames < e->fade_left ? frames : e->fade_left;
        memcpy(e->tmp, buf, (size_t)n * 4);
        run(&e->old, e->tmp, n);                             /* the sound we are leaving ... */
        run(&e->cur, buf, frames);                           /* ... and the one we are going to */
        for (int i = 0; i < n; i++) {
            int w = (e->fade_total - e->fade_left + i) * 256 / e->fade_total;   /* 0..256 */
            for (int ch = 0; ch < 2; ch++)
                buf[2 * i + ch] = (short)(((int)e->tmp[2 * i + ch] * (256 - w) + (int)buf[2 * i + ch] * w) >> 8);
        }
        e->fade_left -= n;
    } else {
        run(&e->cur, buf, frames);
    }
}

void eq_process(Eq *e, short *buf, int frames)
{
    while (frames > 0) {
        int n = frames < EQ_MAX_FRAMES ? frames : EQ_MAX_FRAMES;
        slice(e, buf, n);
        buf += 2 * n;
        frames -= n;
    }
}
