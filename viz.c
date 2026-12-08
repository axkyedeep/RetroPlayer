#include <math.h>
#include <string.h>
#include "viz.h"
#include "eq.h"
#include "cover.h"

#define SETTINGS_MAGIC 0x52504C34

const Theme viz_themes[NUM_THEMES] = {
    { "AMBER CRT",   RGB(18,8,0),   RGB(170,70,0),   RGB(255,176,0),  RGB(255,236,150), RGB(255,190,40),  RGB(120,64,10) },
    { "GREEN PHOSPHOR", RGB(0,14,4), RGB(0,120,45),  RGB(40,255,90),  RGB(200,255,210), RGB(60,255,110),  RGB(20,105,48) },
    { "SYNTHWAVE",   RGB(14,4,30),  RGB(120,40,220), RGB(255,50,170), RGB(70,230,255),  RGB(255,130,215), RGB(105,55,150) },
    { "ICE",         RGB(2,8,20),   RGB(20,80,200),  RGB(60,190,255), RGB(235,250,255), RGB(150,220,255), RGB(45,95,145) },
    { "GAME BOY",    RGB(15,56,15), RGB(48,98,48),   RGB(139,172,15), RGB(190,218,90),  RGB(155,188,15),  RGB(48,98,48) },
};

const char *viz_anim_names[NUM_ANIMS] = { "SPECTRUM", "SCOPE", "STARFIELD", "PLASMA", "SYNTHWAVE" };

VizState viz;

void settings_defaults(Settings *s)
{
    s->magic = SETTINGS_MAGIC;
    s->anim = 0; s->theme = 0; s->sens = 5; s->speed = 5;
    s->bars32 = 1; s->scanlines = 1; s->autocycle = 0;
    s->shuffle = 0; s->repeat = 1; s->cpu333 = 1; s->keepawake = 1;
    s->volume = 100; s->cover = 1; s->eq = 0;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

void settings_clamp(Settings *s)
{
    s->anim = clampi(s->anim, 0, NUM_ANIMS - 1);
    s->theme = clampi(s->theme, 0, NUM_THEMES - 1);
    s->sens = clampi(s->sens, 1, 10);
    s->speed = clampi(s->speed, 1, 9);
    s->bars32 = !!s->bars32; s->scanlines = !!s->scanlines; s->autocycle = !!s->autocycle;
    s->shuffle = !!s->shuffle; s->repeat = clampi(s->repeat, 0, 2);
    s->cpu333 = !!s->cpu333; s->keepawake = !!s->keepawake;
    s->volume = clampi(s->volume, 0, 100);
    s->cover = clampi(s->cover, 0, 2);
    s->eq = clampi(s->eq, 0, EQ_PRESETS - 1);
}

/* ---------------- analysis ---------------- */

static float win[FFT_N], cs[FFT_N / 2], sn[FFT_N / 2];
static uint16_t rev[FFT_N];
static int edges16[17], edges32[33];
static uint32_t rng = 2463534242u;

static float frand(void)
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return (rng & 0xFFFFFF) / 16777216.0f;
}

static void make_edges(int n, int *e)
{
    int prev = 0;
    for (int i = 0; i <= n; i++) {
        int v = (int)(powf(230.0f, (float)i / n) + 0.5f);
        if (v <= prev) v = prev + 1;
        e[i] = prev = v;
    }
    e[n] = 256;
}

void viz_init(void)
{
    for (int i = 0; i < FFT_N; i++) {
        win[i] = 0.5f - 0.5f * cosf(6.2831853f * i / (FFT_N - 1));
        int r = 0;
        for (int b = 0, x = i; b < 9; b++, x >>= 1) r = (r << 1) | (x & 1);
        rev[i] = (uint16_t)r;
    }
    for (int k = 0; k < FFT_N / 2; k++) {
        cs[k] = cosf(6.2831853f * k / FFT_N);
        sn[k] = -sinf(6.2831853f * k / FFT_N);
    }
    make_edges(16, edges16);
    make_edges(32, edges32);
    memset(&viz, 0, sizeof viz);
}

static void fft(float *re, float *im)
{
    for (int i = 0; i < FFT_N; i++) {
        int j = rev[i];
        if (j > i) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= FFT_N; len <<= 1) {
        int half = len >> 1, step = FFT_N / len;
        for (int i = 0; i < FFT_N; i += len) {
            for (int k = 0; k < half; k++) {
                float wr = cs[k * step], wi = sn[k * step];
                int a = i + k, b = a + half;
                float tr = re[b] * wr - im[b] * wi;
                float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr;        im[a] += ti;
            }
        }
    }
}

static float db01(float mag, float floor_db, float range_db)
{
    return clampf((20.0f * log10f(mag + 1e-6f) - floor_db) / range_db, 0.0f, 1.0f);
}

void viz_analyze(const int16_t *mono, const Settings *s)
{
    static float re[FFT_N], im[FFT_N], mag[FFT_N / 2];
    static int hold[MAX_BANDS], cooldown;
    static float bass_avg;
    int nb = s->bars32 ? 32 : 16;
    const int *e = s->bars32 ? edges32 : edges16;
    float sensf = 0.55f + s->sens * 0.15f;

    if (!mono) {
        for (int i = 0; i < MAX_BANDS; i++) {
            viz.bands[i] *= 0.85f; viz.peaks[i] *= 0.9f;
        }
        viz.level *= 0.9f; viz.bass *= 0.9f; viz.beat *= 0.8f;
        memset(viz.wave, 0, sizeof viz.wave);
        return;
    }

    float sum = 0.0f;
    for (int i = 0; i < FFT_N; i++) {
        float x = mono[i] / 32768.0f;
        sum += x * x;
        re[i] = x * win[i];
        im[i] = 0.0f;
    }
    fft(re, im);
    for (int k = 1; k < FFT_N / 2; k++)
        mag[k] = sqrtf(re[k] * re[k] + im[k] * im[k]) * (4.0f / FFT_N);

    for (int b = 0; b < nb; b++) {
        float m = 0.0f;
        for (int k = e[b]; k < e[b + 1] && k < FFT_N / 2; k++)
            if (mag[k] > m) m = mag[k];
        float tilt = 14.0f * b / (nb - 1);               /* lift the treble */
        float v = clampf((20.0f * log10f(m + 1e-6f) + 74.0f + tilt) / 58.0f, 0.0f, 1.0f);
        v = clampf(v * sensf, 0.0f, 1.0f);
        if (v >= viz.bands[b]) viz.bands[b] = v;
        else viz.bands[b] = viz.bands[b] > 0.045f ? viz.bands[b] - 0.045f : 0.0f;
        if (viz.bands[b] >= viz.peaks[b]) { viz.peaks[b] = viz.bands[b]; hold[b] = 10; }
        else if (hold[b] > 0) hold[b]--;
        else viz.peaks[b] = viz.peaks[b] > 0.025f ? viz.peaks[b] - 0.025f : 0.0f;
    }

    float lv = clampf(db01(sqrtf(sum / FFT_N), -52.0f, 44.0f) * sensf, 0.0f, 1.0f);
    viz.level = lv > viz.level ? lv : viz.level * 0.88f + lv * 0.12f;

    float bm = 0.0f;
    for (int k = 1; k <= 4; k++) if (mag[k] > bm) bm = mag[k];
    float bv = clampf(db01(bm, -62.0f, 46.0f) * sensf, 0.0f, 1.0f);
    viz.bass = bv > viz.bass ? bv : viz.bass * 0.85f + bv * 0.15f;

    viz.beat *= 0.84f;
    if (cooldown > 0) cooldown--;
    if (bv > bass_avg * 1.35f + 0.05f && bv > 0.35f && cooldown == 0) { viz.beat = 1.0f; cooldown = 7; }
    bass_avg = bass_avg * 0.93f + bv * 0.07f;

    int t = 0;
    for (int i = 0; i < 128; i++) if (mono[i] < 0 && mono[i + 1] >= 0) { t = i; break; }
    for (int j = 0; j < 128; j++) viz.wave[j] = mono[t + j * 3];
}

/* ---------------- animations ---------------- */

static uint32_t canvas[BUF_STRIDE * SCR_H];   /* persistent, so trails can fade */
static float tm;                               /* animation clock */

static uint32_t grad(const Theme *t, float x)
{
    x = clampf(x, 0.0f, 1.0f);
    if (x < 0.5f) return gfx_mix(t->c1, t->c2, (int)(x * 512.0f));
    return gfx_mix(t->c2, t->c3, (int)((x - 0.5f) * 512.0f));
}

static void anim_spectrum(const Theme *t, const Settings *s)
{
    const int nseg = 22, base = 206;
    int nb = s->bars32 ? 32 : 16;
    int x0 = s->cover ? 168 : 16, total = s->cover ? 296 : 448;
    int slot = total / nb, bw = slot - (nb == 32 ? 3 : 5);
    gfx_clear(t->bg);
    gfx_hline(x0 - 4, 468, base + 1, t->dim);
    for (int i = 0; i < nb; i++) {
        int x = x0 + i * slot;
        int lit = (int)(viz.bands[i] * nseg + 0.5f);
        for (int k = 0; k < lit; k++) {
            uint32_t c = grad(t, (float)k / (nseg - 1));
            gfx_rect(x, base - (k + 1) * 8 + 2, bw, 6, c);
            gfx_rect(x, base + 5 + k * 4, bw, 3, gfx_mix(t->bg, c, 55));   /* reflection */
        }
        int pk = (int)(viz.peaks[i] * nseg + 0.5f);
        if (pk > lit && pk > 0) gfx_rect(x, base - pk * 8 + 2, bw, 3, t->text);
    }
}

static void anim_scope(const Theme *t, const Settings *s)
{
    float amp = 60.0f * (0.55f + s->sens * 0.15f);
    gfx_fade(150);
    uint32_t gc = gfx_mix(t->bg, t->dim, 70);
    for (int x = 0; x <= SCR_W; x += 40) gfx_rect(x < SCR_W ? x : SCR_W - 1, 0, 1, SCR_H, gc);
    for (int y = 16; y < SCR_H; y += 40) gfx_hline(0, SCR_W - 1, y, gc);
    gfx_hline(0, SCR_W - 1, 136, gfx_mix(t->bg, t->dim, 130));
    int px = 0, py = 136;
    for (int i = 0; i < 128; i++) {
        int x = i * (SCR_W - 1) / 127;
        int y = 136 - (int)(viz.wave[i] / 32768.0f * amp * 2.0f);
        y = y < 4 ? 4 : (y > SCR_H - 5 ? SCR_H - 5 : y);
        if (i) {
            gfx_line(px, py - 1, x, y - 1, t->c1);
            gfx_line(px, py + 1, x, y + 1, t->c1);
            gfx_line(px, py, x, y, gfx_mix(t->c2, t->c3, (int)(viz.level * 256)));
        }
        px = x; py = y;
    }
}

#define NSTARS 220
static float sx[NSTARS], sy[NSTARS], sz[NSTARS];
static int stars_ready;

static void star_respawn(int i, int far_only)
{
    sx[i] = frand() * 2.0f - 1.0f;
    sy[i] = frand() * 2.0f - 1.0f;
    sz[i] = far_only ? 1.0f : 0.05f + frand() * 0.95f;
}

static void anim_stars(const Theme *t, const Settings *s)
{
    float spd = s->speed * 0.22f;
    if (!stars_ready) { for (int i = 0; i < NSTARS; i++) star_respawn(i, 0); stars_ready = 1; }
    gfx_fade(175);
    float v = (0.004f + 0.030f * viz.level + 0.045f * viz.beat) * spd;
    for (int i = 0; i < NSTARS; i++) {
        float oz = sz[i];
        sz[i] -= v * (0.4f + oz);
        if (sz[i] < 0.03f) { star_respawn(i, 1); continue; }
        int ox = 240 + (int)(sx[i] / oz * 150.0f),    oy = 136 + (int)(sy[i] / oz * 150.0f);
        int nx = 240 + (int)(sx[i] / sz[i] * 150.0f), ny = 136 + (int)(sy[i] / sz[i] * 150.0f);
        if (nx < 0 || nx >= SCR_W || ny < 0 || ny >= SCR_H) { star_respawn(i, 1); continue; }
        uint32_t c = grad(t, 1.0f - sz[i]);
        if (oz > 0.995f) { gfx_px(nx, ny, c); continue; }    /* just spawned: no streak */
        gfx_line(ox, oy, nx, ny, c);
        if (sz[i] < 0.35f) gfx_rect(nx, ny, 2, 2, t->c3);
    }
}

static uint8_t sin_t[256];
static uint32_t pal[256];
static int pal_theme = -1;

/* bg -> c1 -> c2 -> c3 ramp, u = 0..255 */
static uint32_t ramp(const Theme *t, int u)
{
    if (u < 85)  return gfx_mix(t->bg, t->c1, u * 3);
    if (u < 170) return gfx_mix(t->c1, t->c2, (u - 85) * 3);
    return gfx_mix(t->c2, t->c3, (u - 170) * 3);
}

static void plasma_prepare(const Theme *t, int theme)
{
    if (sin_t[64] == 0)
        for (int i = 0; i < 256; i++) sin_t[i] = (uint8_t)(42.5f + 42.5f * sinf(i * 6.2831853f / 256.0f));
    if (pal_theme == theme) return;
    for (int i = 0; i < 256; i++) {
        int u = i < 128 ? i * 2 : (255 - i) * 2;          /* triangle 0..255 */
        pal[i] = ramp(t, u);
    }
    pal_theme = theme;
}

static void anim_plasma(const Theme *t, const Settings *s)
{
    plasma_prepare(t, s->theme);
    int ph = (int)(tm * 14.0f);
    int shift = (int)(viz.level * 50.0f + viz.beat * 45.0f);
    for (int cy = 0; cy < 68; cy++) {
        for (int cx = 0; cx < 120; cx++) {
            int dx = cx - 60, dy = cy - 34;
            int sum = sin_t[(cx * 6 + ph) & 255] + sin_t[(cy * 8 - ph) & 255]
                    + sin_t[((cx + cy) * 4 + ph * 2) & 255]
                    + sin_t[(((dx * dx + dy * dy) >> 4) + ph) & 255];
            uint32_t c = pal[((sum * 3) / 2 + shift + (ph >> 1)) & 255];
            uint32_t *p = canvas + cy * 4 * BUF_STRIDE + cx * 4;
            for (int r = 0; r < 4; r++, p += BUF_STRIDE) { p[0] = c; p[1] = c; p[2] = c; p[3] = c; }
        }
    }
}

static void anim_synthwave(const Theme *t, const Settings *s)
{
    const int hz = 118;
    int nb = s->bars32 ? 32 : 16;
    gfx_clear(t->bg);
    for (int y = 0; y < hz; y++) gfx_rect(0, y, SCR_W, 1, gfx_mix(t->bg, t->c1, y * 190 / hz));

    int R = 46 + (int)(viz.bass * 18.0f + viz.beat * 6.0f), cy = hz - 14;     /* sun */
    for (int y = cy - R; y < hz; y++) {
        int dy = y - cy, w2 = R * R - dy * dy;
        if (w2 <= 0) continue;
        int w = (int)sqrtf((float)w2);
        if (dy > -R / 4) {                                       /* slits grow downwards */
            int k = dy + R / 4, gap = k / 14 + 1;
            if (((y + (int)tm) % 10) < gap) continue;
        }
        gfx_hline(240 - w, 240 + w, y, gfx_mix(t->c3, t->c2, (y - (cy - R)) * 256 / (2 * R)));
    }

    int slot = SCR_W / nb;                                        /* spectrum skyline */
    uint32_t sky = gfx_mix(t->bg, t->c1, 70);
    for (int i = 0; i < nb; i++) {
        int h = (int)(viz.bands[i] * 36.0f) + 2;
        gfx_rect(i * slot, hz - h, slot - 1, h, sky);
        gfx_rect(i * slot, hz - h, slot - 1, 2, t->c3);
    }
    gfx_hline(0, SCR_W - 1, hz, t->c3);

    float frac = tm * 0.12f; frac -= floorf(frac);
    int bflash = (int)(viz.beat * 130.0f);
    for (int i = 0; i < 12; i++) {                                /* floor: horizontals */
        float tt = (i + frac) / 12.0f;
        int y = hz + 2 + (int)((SCR_H - hz) * tt * tt);
        gfx_hline(0, SCR_W - 1, y, gfx_mix(gfx_mix(t->bg, t->c2, 70 + (int)(tt * 180)), t->c3, bflash));
    }
    for (int j = -12; j <= 12; j++)                               /* floor: verticals */
        gfx_line(240 + j * 5, hz + 1, 240 + j * 62, SCR_H - 1, gfx_mix(gfx_mix(t->bg, t->c1, 200), t->c3, bflash));
}


/* ---------------- album cover tile ---------------- */

static uint32_t cover_pal[256];
static int cover_pal_theme = -1;

static void draw_vinyl(const Theme *t, int cx, int cy)
{
    uint32_t a = gfx_mix(t->bg, t->c1, 40), b = gfx_mix(t->bg, t->c1, 85);
    gfx_disc(cx, cy, 62, a);
    for (int r = 58; r > 24; r -= 6) { gfx_disc(cx, cy, r, b); gfx_disc(cx, cy, r - 3, a); }
    float an = tm * 0.35f;
    gfx_line(cx + (int)(cosf(an) * 26), cy + (int)(sinf(an) * 26), cx + (int)(cosf(an) * 58), cy + (int)(sinf(an) * 58), gfx_mix(t->c2, t->c3, 128));
    gfx_disc(cx, cy, 22, t->c2);
    gfx_disc(cx, cy, 15, gfx_mix(t->c2, t->c3, 100));
    gfx_disc(cx, cy, 4, t->bg);
}

static void draw_cover_tile(const Theme *t, const Settings *s)
{
    const int x = 16, size = 128;
    int y = 44 - (int)(viz.beat * 4.0f);                      /* hops on the beat */
    uint32_t fc = gfx_mix(t->c2, t->c3, (int)(viz.beat * 256.0f));
    gfx_rect(x - 4, y - 4, size + 8, size + 8, fc);
    gfx_rect(x - 2, y - 2, size + 4, size + 4, t->bg);
    if (!cover_ok) { draw_vinyl(t, x + size / 2, y + size / 2); return; }
    if (s->cover == 2 && cover_pal_theme != s->theme) {
        for (int i = 0; i < 256; i++) cover_pal[i] = ramp(t, i);
        cover_pal_theme = s->theme;
    }
    for (int cy = 0; cy < COVER_H; cy++) {
        uint32_t *d0 = gfx_fb + (y + cy * 2) * BUF_STRIDE + x, *d1 = d0 + BUF_STRIDE;
        for (int cx = 0; cx < COVER_W; cx++) {
            uint32_t c = s->cover == 2 ? cover_pal[cover_lum[cy * COVER_W + cx]] : cover_px[cy * COVER_W + cx];
            d0[cx * 2] = d0[cx * 2 + 1] = d1[cx * 2] = d1[cx * 2 + 1] = c;
        }
    }
}

void viz_draw(const Settings *s)
{
    static int last_anim = -1, last_theme = -1;
    const Theme *t = &viz_themes[s->theme];
    uint32_t *real = gfx_fb;

    tm += s->speed * 0.2f * (0.6f + viz.level * 1.6f);
    gfx_fb = canvas;
    if (s->anim != last_anim || s->theme != last_theme) {
        gfx_clear(t->bg);
        last_anim = s->anim; last_theme = s->theme;
    }
    switch (s->anim) {
    case 0: anim_spectrum(t, s);  break;
    case 1: anim_scope(t, s);     break;
    case 2: anim_stars(t, s);     break;
    case 3: anim_plasma(t, s);    break;
    default: anim_synthwave(t, s); break;
    }
    gfx_fb = real;
    memcpy(real, canvas, sizeof canvas);
    if (s->cover) draw_cover_tile(t, s);
}
