#include <math.h>
#include <string.h>
#include "viz.h"
#include "eq.h"
#include "cover.h"

#define SETTINGS_MAGIC 0x52504C35

const Theme viz_themes[NUM_THEMES] = {
    /* name        background        accent low         accent mid         accent high        text               secondary text */
    { "Midnight", RGB(9,10,22),    RGB(88,101,242),   RGB(155,92,246),   RGB(240,98,190),   RGB(240,242,255),  RGB(128,134,170) },
    { "Ocean",    RGB(5,14,26),    RGB(16,120,210),   RGB(36,190,238),   RGB(150,240,255),  RGB(232,246,255),  RGB(110,145,172) },
    { "Sunset",   RGB(22,9,14),    RGB(232,72,110),   RGB(251,127,78),   RGB(255,208,120),  RGB(255,240,232),  RGB(172,126,126) },
    { "Emerald",  RGB(5,18,15),    RGB(16,150,110),   RGB(45,212,170),   RGB(190,250,120),  RGB(232,255,246),  RGB(110,160,145) },
    { "Graphite", RGB(12,12,14),   RGB(110,118,130),  RGB(170,178,190),  RGB(255,255,255),  RGB(245,245,247),  RGB(125,128,138) },
};

const char *viz_anim_names[NUM_ANIMS] = { "Bars", "Prism", "Drift", "Aurora", "Radial" };

VizState viz;

void settings_defaults(Settings *s)
{
    s->magic = SETTINGS_MAGIC;
    s->anim = 0; s->theme = 0; s->sens = 5; s->speed = 5;
    s->bars32 = 1; s->glow = 1; s->autocycle = 0;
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
    s->bars32 = !!s->bars32; s->glow = !!s->glow; s->autocycle = !!s->autocycle;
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

static uint32_t canvas[BUF_STRIDE * SCR_H];   /* the animation is drawn here, then copied to the screen */
static float tm;                               /* animation clock */
static unsigned frames;                        /* counts drawn frames (lets an animation notice it was away) */

static uint32_t grad(const Theme *t, float x)
{
    x = clampf(x, 0.0f, 1.0f);
    if (x < 0.5f) return gfx_mix(t->c1, t->c2, (int)(x * 512.0f));
    return gfx_mix(t->c2, t->c3, (int)((x - 0.5f) * 512.0f));
}

/* smooth dark gradient with a breath of accent colour at the bottom that follows the bass */
static void backdrop(const Theme *t)
{
    gfx_vgrad(0, 0, SCR_W, SCR_H, t->bg, gfx_mix(t->bg, t->c1, 34 + (int)(viz.bass * 34.0f)));
}

/* ---- Bars: rounded gradient bars with soft glow, mirrored reflection and floating peak caps ---- */

/* one bar rising from `base`: h rows tall, rounded top, colour follows the height */
static void draw_bar(const Theme *t, int x, int base, int w, int h, int maxh)
{
    float rf = w * 0.5f;
    for (int k = 0; k < h; k++) {
        int y = base - 1 - k, top = h - 1 - k;
        uint32_t c = grad(t, (float)k / (float)maxh);
        if (top < rf) {                                          /* inside the rounded cap */
            float dy = rf - (top + 0.5f), hw = sqrtf(rf * rf - dy * dy), left = rf - hw;
            int li = (int)left, a = (int)((1.0f - (left - li)) * 256.0f);
            gfx_blend_px(x + li, y, c, a);
            gfx_blend_px(x + w - 1 - li, y, c, a);
            if (w - 2 * (li + 1) > 0) gfx_rect(x + li + 1, y, w - 2 * (li + 1), 1, c);
        } else {
            gfx_rect(x, y, w, 1, c);
        }
    }
}

static void anim_bars(const Theme *t, const Settings *s)
{
    const int base = 178, maxh = 134;
    int nb = s->bars32 ? 32 : 16;
    int x0 = s->cover ? 172 : 24, total = s->cover ? 284 : 432;
    int slot = total / nb, bw = slot * 2 / 3;
    x0 += (total - slot * nb) / 2 + (slot - bw) / 2;
    backdrop(t);
    for (int i = 0; i < nb; i++) {
        int x = x0 + i * slot;
        int h = 3 + (int)(viz.bands[i] * (maxh - 3));
        if (s->glow) {
            uint32_t g = grad(t, viz.bands[i]);
            gfx_rrect(x - 5, base - h - 5, bw + 10, h + 10, 8, g, g, 16 + (int)(viz.beat * 10.0f));
            int rh = h / 3 < 44 ? h / 3 : 44;                      /* reflection, fading out downwards */
            for (int k = 0; k < rh; k++)
                gfx_blend_rect(x, base + 1 + k, bw, 1, grad(t, (float)(h - 1 - k * 3 > 0 ? h - 1 - k * 3 : 0) / maxh),
                               70 * (rh - k) * (rh - k) / (rh * rh));
        }
        draw_bar(t, x, base, bw, h, maxh);
        int ph = 3 + (int)(viz.peaks[i] * (maxh - 3));
        if (ph > h + 5) gfx_rrect(x, base - ph - 4, bw, 3, 1, t->text, t->text, 215);
    }
}

/* ---- Prism: a white beam enters a glass prism and fans out into a rainbow that spreads wider on every beat ---- */

static uint32_t rainbow[64];                  /* red ... violet */
static int rainbow_ready;
#define NSPARK 32
static float sp_d[NSPARK], sp_f[NSPARK], sp_v[NSPARK];
static unsigned char sp_on[NSPARK];

static void rainbow_init(void)
{
    static const uint32_t stops[7] = { RGB(255, 56, 56), RGB(255, 150, 40), RGB(255, 228, 70), RGB(70, 230, 110),
                                       RGB(40, 200, 255), RGB(70, 110, 255), RGB(165, 90, 255) };
    for (int i = 0; i < 64; i++) {
        float u = i * 6.0f / 63.0f;
        int k = (int)u;
        if (k > 5) k = 5;
        rainbow[i] = gfx_mix(stops[k], stops[k + 1], (int)((u - k) * 256.0f));
    }
    rainbow_ready = 1;
}

static float band_at(float f, int nb)                      /* spectrum value for a colour: red = bass ... violet = treble */
{
    float x = clampf(f, 0.0f, 1.0f) * (nb - 1);
    int i = (int)x;
    int j = i + 1 < nb ? i + 1 : i;
    float fr = x - i;
    return viz.bands[i] * (1.0f - fr) + viz.bands[j] * fr;
}

static void anim_prism(const Theme *t, const Settings *s)
{
    static float flare, prev_beat;
    const int nb = s->bars32 ? 32 : 16;
    const float cx = s->cover ? 276.0f : 206.0f, cy = 104.0f, R = 52.0f;
    const uint32_t white = t->text;
    if (!rainbow_ready) rainbow_init();
    if (viz.beat > flare) flare = viz.beat; else flare *= 0.92f;           /* the flash lingers a little */
    float lev = viz.level, strength = clampf(0.55f + 0.25f * lev + 0.45f * flare, 0.0f, 1.0f);
    backdrop(t);

    /* corners of the prism, and where the beam goes in and comes out */
    const float ax = cx, ay = cy - R, bx = cx - 0.866f * R, by = cy + 0.5f * R, ccx = cx + 0.866f * R;
    const float ey = cy - 2.0f, tl = (ey - ay) / (by - ay);
    const float p1x = ax + tl * (bx - ax), p1y = ey, m = 0.12f;
    float u = (ay - p1y - m * (ax - p1x)) / (m * (ccx - ax) - (by - ay));
    const float p2x = ax + u * (ccx - ax), p2y = ay + u * (by - ay);

    if (s->glow) {                                                          /* soft halo around the glass */
        gfx_circle(cx, cy, R + 26.0f, t->c2, 9 + (int)(flare * 20.0f));
    }

    /* the white beam coming in from the left, brighter the closer it gets */
    for (int k = 0; k < 6; k++) {
        float f0 = k / 6.0f, f1 = (k + 1) / 6.0f, sx = f0 * p1x, sy = (ey + 18.0f) + (p1y - (ey + 18.0f)) * f0;
        float ex = f1 * p1x, ey2 = (ey + 18.0f) + (p1y - (ey + 18.0f)) * f1, a = (0.2f + 0.8f * f1) * strength;
        if (s->glow) {
            gfx_line_aa(sx, sy, ex, ey2, 9.0f, white, (int)(24.0f * a));
            gfx_line_aa(sx, sy, ex, ey2, 5.0f, white, (int)(60.0f * a));
        }
        gfx_line_aa(sx, sy, ex, ey2, 2.4f, white, (int)(240.0f * a));
    }

    /* the glass */
    int ga = 16 + (int)(flare * 26.0f);
    for (int y = (int)ay; y <= (int)by; y++) {
        float v = (y + 0.5f - ay) / (by - ay);
        int xl = (int)(ax + v * (bx - ax)), xr = (int)(ax + v * (ccx - ax));
        gfx_blend_rect(xl, y, xr - xl, 1, gfx_mix(white, t->c2, (int)(v * 160.0f)), ga);
    }
    gfx_line_aa(p1x, p1y, p2x, p2y, 2.0f, white, (int)(200.0f * strength));            /* light inside the glass */

    /* the rainbow: a fan whose width, length and brightness follow the music */
    const float mid = 0.255f, half = 0.16f + 0.17f * flare + 0.04f * viz.bass;          /* slopes (tan of the angle) */
    const float rlo = mid - half, rhi = mid + half, inv_range = 1.0f / (rhi - rlo);
    const float gain = clampf(0.64f + 0.28f * lev + 0.45f * flare, 0.0f, 1.2f);
    for (int x = (int)p2x; x < SCR_W; x++) {
        float dx = x + 0.5f - p2x;
        if (dx < 1.0f) continue;
        float inv = 1.0f / dx, ylo = p2y + dx * rlo, yhi = p2y + dx * rhi, ramp = dx < 14.0f ? dx * (1.0f / 14.0f) : 1.0f;
        for (int y = (int)floorf(ylo); y <= (int)ceilf(yhi); y++) {
            float cov = (y + 1.0f < yhi ? y + 1.0f : yhi) - (y > ylo ? (float)y : ylo);
            if (cov <= 0.0f) continue;
            float f = clampf(((y + 0.5f - p2y) * inv - rlo) * inv_range, 0.0f, 1.0f);
            float b = band_at(f, nb), len = 90.0f + 170.0f * b + 60.0f * flare, fall = 1.0f - dx / len;
            if (fall <= 0.0f) continue;
            int a = (int)(256.0f * cov * (0.30f + 0.70f * b) * fall * ramp * gain);
            if (a > 0) gfx_blend_px(x, y, rainbow[(int)(f * 63.0f)], a > 256 ? 256 : a);
        }
    }

    /* on the beat: each colour shows as a crisp ray, and sparks fly out along the fan */
    if (flare > 0.15f) {
        for (int i = 0; i < 7; i++) {
            float f = i / 6.0f, r = rlo + (rhi - rlo) * f, d = 70.0f + 170.0f * band_at(f, nb) + 50.0f * flare, n = 1.0f / sqrtf(1.0f + r * r);
            gfx_line_aa(p2x, p2y, p2x + d * n, p2y + d * r * n, 1.3f, rainbow[(int)(f * 63.0f)], (int)(flare * 230.0f));
        }
    }
    if (viz.beat > 0.95f && prev_beat <= 0.95f) {
        int made = 0;
        for (int i = 0; i < NSPARK && made < 9; i++)
            if (!sp_on[i]) { sp_on[i] = 1; sp_d[i] = 0.0f; sp_f[i] = frand(); sp_v[i] = 2.5f + frand() * 3.5f; made++; }
    }
    prev_beat = viz.beat;
    for (int i = 0; i < NSPARK; i++) {
        if (!sp_on[i]) continue;
        sp_d[i] += sp_v[i];
        float r = rlo + (rhi - rlo) * sp_f[i], x = p2x + sp_d[i], y = p2y + sp_d[i] * r, life = 1.0f - sp_d[i] / 230.0f;
        if (life <= 0.0f || x >= SCR_W) { sp_on[i] = 0; continue; }
        uint32_t c = rainbow[(int)(sp_f[i] * 63.0f)];
        if (s->glow) gfx_circle(x, y, 4.5f, c, (int)(40.0f * life));
        gfx_circle(x, y, 1.7f, c, (int)(255.0f * life));
    }

    /* glass edges and the bright spot where the light leaves */
    int ea = 170 + (int)(flare * 85.0f);
    gfx_line_aa(ax, ay, bx, by, 1.7f, white, ea);
    gfx_line_aa(bx, by, ccx, by, 1.7f, white, ea);
    gfx_line_aa(ccx, by, ax, ay, 1.7f, white, ea);
    gfx_circle(p2x, p2y, 2.5f + flare * 6.0f, white, 70 + (int)(flare * 170.0f));
}

/* ---- Drift: a sports car sliding down a night road (side view), tyres smoking, lights pulsing with the music ---- */

#define NSMOKE 64
#define NMARK 48
#define NBLD 14
static float sm_x[NSMOKE], sm_y[NSMOKE], sm_vx[NSMOKE], sm_vy[NSMOKE], sm_r[NSMOKE], sm_g[NSMOKE];
static int sm_age[NSMOKE], sm_life[NSMOKE];
static unsigned char sm_on[NSMOKE];
static float mk_y[NMARK], mk_w[NMARK], mk_a[NMARK];   /* where the rear tyre touched the road: height, distance travelled, how dark */
static int mk_n, mk_head;
static float bd_x[NBLD], bd_w[NBLD], bd_h[NBLD];      /* skyline behind the road */
static unsigned char bd_b[NBLD];

static void smoke_emit(float x, float y, float vx, float vy, int big)
{
    for (int i = 0; i < NSMOKE; i++) {
        if (sm_on[i]) continue;
        sm_on[i] = 1;
        sm_x[i] = x + (frand() - 0.5f) * 3.0f;  sm_y[i] = y + (frand() - 0.5f) * 3.0f;
        sm_vx[i] = vx + (frand() - 0.5f) * 0.8f; sm_vy[i] = vy + (frand() - 0.5f) * 0.5f;
        sm_r[i] = 4.5f + frand() * 2.0f + (big ? 3.0f : 0.0f);
        sm_g[i] = 0.42f + frand() * 0.26f;
        sm_age[i] = 0;
        sm_life[i] = 22 + (int)(frand() * 9.0f) + (big ? 6 : 0);
        return;
    }
}

static void bld_new(int i, float x)
{
    bd_x[i] = x; bd_w[i] = 16.0f + frand() * 20.0f; bd_h[i] = 18.0f + frand() * 48.0f;
    bd_b[i] = (unsigned char)(frand() * 31.0f);
}

/* the car is drawn in its own measures (x forward, y up, wheels touching y = 0) and placed on the screen with this */
typedef struct { float x, y, k, c, s; } CarXf;

static void car_pt(const CarXf *m, float lx, float ly, float *X, float *Y)
{
    *X = m->x + m->k * (lx * m->c + ly * m->s);
    *Y = m->y + m->k * (lx * m->s - ly * m->c);
}

static void car_part(const CarXf *m, const float *p, int n, uint32_t col, int a)
{
    float xy[32];
    if (n > 16) n = 16;
    for (int i = 0; i < n; i++) car_pt(m, p[2 * i], p[2 * i + 1], &xy[2 * i], &xy[2 * i + 1]);
    gfx_poly(xy, n, col, a);
}

static void anim_drift(const Theme *t, const Settings *s)
{
    static float flare, prev_beat, wx, spin;
    static unsigned seen;
    static int last_cover = -1;
    const float carx = s->cover ? 360.0f : 300.0f, K = 1.35f, RY = 146.0f;      /* RY: where the road starts */
    const int nb = s->bars32 ? 32 : 16;
    const uint32_t black = RGB(0, 0, 0), white = RGB(255, 255, 255), warm = RGB(255, 244, 214), red = RGB(255, 48, 60);

    if (frames - seen > 1 || last_cover != s->cover) {                       /* just switched here: start clean */
        mk_n = 0; memset(sm_on, 0, sizeof sm_on); prev_beat = 1.0f;
        for (int i = 0; i < NBLD; i++) bld_new(i, i * (SCR_W + 40.0f) / NBLD + frand() * 10.0f);
    }
    seen = frames; last_cover = s->cover;

    if (viz.beat > flare) flare = viz.beat; else flare *= 0.90f;
    float lev = viz.level, bass = viz.bass;
    float sp = 0.4f + 0.12f * s->speed;                                       /* the Speed setting: 1 slow .. 9 fast */
    float sv = (2.2f + 3.0f * lev + 2.4f * flare) * sp;                       /* how fast the road runs past, px per frame */
    wx += sv;
    spin += fminf(0.5f, (0.18f + 0.20f * lev + 0.12f * flare) * sp);
    float sway = sinf(tm * 0.045f);                                           /* the car slides a little across the lane */
    float gy = 165.0f + 4.0f * sway;
    float phi = -(0.020f + 0.045f * flare);                                   /* nose lifts on the beat */
    CarXf m = { carx, gy - flare * 1.6f, K, cosf(phi), sinf(phi) };

    mk_head = (mk_head + 1) % NMARK;
    mk_y[mk_head] = gy; mk_w[mk_head] = wx; mk_a[mk_head] = 0.25f + 0.75f * clampf(lev * 1.6f + flare, 0.0f, 1.0f);
    if (mk_n < NMARK) mk_n++;

    float rwx, rwy;
    car_pt(&m, -32.0f, 6.8f, &rwx, &rwy);                                     /* rear wheel */

    /* --- smoke: puffs from the rear tyre, left behind as the road runs past --- */
    if (lev > 0.06f) {
        smoke_emit(rwx - 4.0f, gy - 3.0f, -1.2f, -0.80f, 0);
        if (flare > 0.5f) smoke_emit(rwx - 2.0f, gy - 3.0f, -1.8f, -1.0f, 0);
    }
    if (viz.beat > 0.95f && prev_beat <= 0.95f)
        for (int k = 0; k < 3; k++) smoke_emit(rwx - 4.0f, gy - 3.0f, -2.0f, -0.8f, 1);
    prev_beat = viz.beat;
    for (int i = 0; i < NSMOKE; i++) {
        if (!sm_on[i]) continue;
        sm_x[i] += -sv + sm_vx[i]; sm_vx[i] *= 0.93f;
        sm_y[i] += sm_vy[i];       sm_vy[i] *= 0.975f;
        if (++sm_age[i] >= sm_life[i]) sm_on[i] = 0;
    }
    for (int i = 0; i < NBLD; i++) {
        bd_x[i] -= sv * 0.22f;
        if (bd_x[i] + bd_w[i] < 0.0f) bld_new(i, SCR_W + frand() * 30.0f);
    }

    backdrop(t);

    /* --- sky and skyline --- */
    if (s->glow) {
        float sr = 40.0f + bass * 6.0f;
        gfx_circle(carx - 24.0f, 96.0f, sr, t->c3, 8 + (int)(flare * 14.0f));
        gfx_circle(carx - 24.0f, 96.0f, sr * 0.68f, t->c3, 10 + (int)(flare * 16.0f));
        gfx_circle(carx - 24.0f, 96.0f, sr * 0.36f, t->c2, 14 + (int)(flare * 20.0f));
    }
    uint32_t bcol = gfx_mix(t->bg, t->c1, 46), bedge = gfx_mix(bcol, t->c2, 90);
    for (int i = 0; i < NBLD; i++) {
        float h = bd_h[i] * (0.65f + 0.55f * viz.bands[bd_b[i]]);              /* the buildings dance with the music */
        int x = (int)bd_x[i], y = (int)(RY - h);
        gfx_rect(x, y, (int)bd_w[i], (int)(RY - y), bcol);
        gfx_rect(x, y, (int)bd_w[i], 1, bedge);
    }

    /* --- road: neon edge that follows the spectrum, lane marks running past, tyre marks --- */
    uint32_t asph = gfx_mix(t->bg, t->text, 26);
    gfx_rect(0, (int)RY, SCR_W, 46, asph);
    gfx_rect(0, 190, SCR_W, 2, gfx_mix(asph, t->text, 60));
    for (int i = 0; i < nb; i++) {
        float v = viz.bands[i * 32 / nb], x0 = i * (float)SCR_W / nb + 2.0f, x1 = (i + 1) * (float)SCR_W / nb - 2.0f;
        gfx_line_aa(x0, RY + 0.5f, x1, RY + 0.5f, 2.4f + 2.2f * v, grad(t, 0.2f + 0.8f * v), 60 + (int)(v * 195.0f));
    }
    float ofs = fmodf(wx, 46.0f);
    for (float x = -ofs; x < SCR_W; x += 46.0f) gfx_blend_rect((int)x, 154, 22, 2, t->text, 70);
    for (int j = 0; j + 1 < mk_n; j++) {
        int a = (mk_head - j + NMARK) % NMARK, b = (a - 1 + NMARK) % NMARK;
        float xa = rwx - (wx - mk_w[a]), xb = rwx - (wx - mk_w[b]);
        gfx_line_aa(xa, mk_y[a] + 1.0f, xb, mk_y[b] + 1.0f, 2.2f, black, (int)(150.0f * mk_a[a] * (1.0f - (float)j / NMARK)));
    }

    /* --- smoke --- */
    uint32_t smoke = gfx_mix(gfx_mix(t->text, t->bg, 70), t->c2, 28);
    for (int i = 0; i < NSMOKE; i++) {
        if (!sm_on[i]) continue;
        float u = (float)sm_age[i] / sm_life[i], r = sm_r[i] + sm_age[i] * sm_g[i], fade = (1.0f - u) * (1.0f - u);
        float ramp = sm_age[i] < 3 ? sm_age[i] / 3.0f : 1.0f;
        int a = (int)(112.0f * fade * ramp);
        gfx_circle(sm_x[i], sm_y[i], r, smoke, a / 2);                        /* soft edge ... */
        gfx_circle(sm_x[i], sm_y[i], r * 0.62f, smoke, a);                    /* ... denser middle */
    }

    /* --- the car --- */
    static const float body[]  = { -49,4, 49,4, 50,8, 46,12.5f, 28,16.5f, -30,17.5f, -48,15, -50,8 };
    static const float sill[]  = { -47,4, 47,4, 48,6.4f, -48,6.4f };
    static const float stripe[] = { -46,9.2f, 45,9.2f, 45,10.8f, -46,10.8f };
    static const float cabin[] = { -31,16.8f, -21,24, -3,24.8f, 14,16 };
    static const float glr[]   = { -27.5f,17.6f, -21,23.2f, -12.5f,23.8f, -12.5f,17.6f };
    static const float glf[]   = { -9.5f,17.6f, -9.5f,23.8f, -3.5f,24.0f, 10,17.6f };
    static const float door[]  = { -10.9f,6.5f, -10.1f,6.5f, -10.1f,17.5f, -10.9f,17.5f };
    static const float wing[]  = { -53,19.2f, -39,19.2f, -39,20.8f, -53,20.8f };
    static const float strut1[] = { -48.5f,15.2f, -46.5f,15.2f, -46.5f,19.4f, -48.5f,19.4f };
    static const float strut2[] = { -43,16.5f, -41,16.5f, -41,19.4f, -43,19.4f };
    static const float mirr[]  = { 8,19.5f, 12,19.5f, 12,21.8f, 9,21.8f };
    static const float lamp[]  = { 46.5f,9.2f, 50,8.2f, 50.2f,11.2f, 47,12.3f };
    static const float tail[]  = { -50.1f,8.6f, -48.7f,8.6f, -47.9f,14.4f, -49.3f,14.4f };
    uint32_t paint = gfx_mix(t->c2, black, 40);

    gfx_rrect((int)(carx - 52.0f * K), (int)(gy - 2.0f), (int)(104.0f * K), 5, 2, black, black, 100);       /* shadow on the road */
    if (s->glow) gfx_rrect((int)(carx - 46.0f * K), (int)(gy - 3.0f), (int)(92.0f * K), 5, 2, t->c2, t->c3, 30 + (int)(flare * 70.0f));   /* neon underglow */

    int beam = 24 + (int)(flare * 36.0f);                                     /* headlights, brighter on the beat */
    for (int k = 0; k < 3; k++) {                                             /* three layers fade the light out with distance */
        float len = 30.0f + 22.0f * k;
        float cone[] = { 48.5f,12, 48.5f + len,14, 48.5f + len,0, 48.5f,8 };
        car_part(&m, cone, 4, warm, beam / 3);
    }
    if (flare > 0.3f) {                                                       /* exhaust flames pop on the beat */
        float len = 6.0f + 16.0f * flare;
        float f1[] = { -50,4.8f, -50 - len,6.2f, -50,7.6f }, f2[] = { -50,5.5f, -50 - len * 0.6f,6.2f, -50,6.9f };
        car_part(&m, f1, 3, RGB(255, 140, 40), 200);
        car_part(&m, f2, 3, RGB(255, 226, 120), 230);
    }
    car_part(&m, body, 8, paint, 255);
    car_part(&m, sill, 4, black, 110);
    car_part(&m, stripe, 4, white, 190);
    car_part(&m, cabin, 4, paint, 255);
    car_part(&m, glr, 4, RGB(14, 18, 32), 240);
    car_part(&m, glf, 4, RGB(14, 18, 32), 240);
    car_part(&m, door, 4, black, 90);
    car_part(&m, strut1, 4, gfx_mix(paint, black, 110), 255);
    car_part(&m, strut2, 4, gfx_mix(paint, black, 110), 255);
    car_part(&m, wing, 4, paint, 255);
    car_part(&m, mirr, 4, paint, 255);
    car_part(&m, lamp, 4, warm, 255);
    car_part(&m, tail, 4, red, 255);

    uint32_t rim = gfx_mix(t->text, t->bg, 40);
    for (int w = 0; w < 2; w++) {                                             /* front and rear wheel */
        float wxp, wyp, a0 = spin * (w ? 0.75f : 1.0f);
        car_pt(&m, w ? 31.0f : -32.0f, 6.8f, &wxp, &wyp);
        gfx_circle(wxp, wyp, 7.4f * K, RGB(8, 8, 12), 256);                   /* wheel arch */
        gfx_circle(wxp, wyp, 6.8f * K, RGB(24, 24, 30), 256);                 /* tyre */
        gfx_circle(wxp, wyp, 4.4f * K, rim, 256);                             /* rim */
        gfx_circle(wxp, wyp, 2.3f * K, RGB(40, 42, 52), 256);
        for (int i = 0; i < 5; i++) {                                         /* spokes */
            float an = a0 + i * 1.2566371f;
            gfx_line_aa(wxp, wyp, wxp + cosf(an) * 4.2f * K, wyp + sinf(an) * 4.2f * K, 1.2f, RGB(36, 38, 48), 230);
        }
    }
    if (s->glow) {                                                            /* lights bloom on the beat */
        float bx, by;
        car_pt(&m, -51.0f, 11.5f, &bx, &by);
        gfx_circle(bx, by, 6.0f * K, red, 40 + (int)(flare * 110.0f));
        car_pt(&m, 51.0f, 10.0f, &bx, &by);
        gfx_circle(bx, by, 5.0f * K, warm, 30 + (int)(flare * 90.0f));
    }
}

/* ---- Aurora: layered, softly fading waves ---- */

static void anim_aurora(const Theme *t, const Settings *s)
{
    enum { THICK = 48, LAYERS = 3 };
    static int fall[THICK], ytop[SCR_W];
    (void)s;
    if (!fall[0]) for (int k = 0; k < THICK; k++) { int d = THICK - k; fall[k] = 256 * d * d / (THICK * THICK); }
    backdrop(t);
    float amp0 = 8.0f + viz.level * 22.0f + viz.bass * 16.0f + viz.beat * 6.0f;
    for (int L = 0; L < LAYERS; L++) {
        float ph = tm * 0.030f * (1.0f + 0.35f * L) + L * 1.7f;
        float base = 84.0f + L * 24.0f;
        uint32_t col = grad(t, 0.12f + L * 0.38f);
        int a0 = 64 + L * 20, lo = SCR_H, hi = 0;
        for (int x = 0; x < SCR_W; x++) {
            float u = x * (1.0f / SCR_W);
            float y = base + amp0 * sinf(u * (5.0f + L * 1.6f) + ph) + amp0 * 0.5f * sinf(u * (11.0f + L * 2.3f) - ph * 1.4f);
            ytop[x] = (int)y;
            if (ytop[x] < lo) lo = ytop[x];
            if (ytop[x] > hi) hi = ytop[x];
        }
        if (lo < 0) lo = 0;
        for (int y = lo; y < hi + THICK && y < SCR_H; y++) {      /* row by row: friendly to the memory cache */
            for (int x = 0; x < SCR_W; x++) {
                int k = y - ytop[x];
                if ((unsigned)k < THICK) gfx_blend_px(x, y, col, a0 * fall[k] >> 8);
            }
        }
    }
}

/* ---- Radial: a ring of bars around a pulsing centre ---- */

static void anim_radial(const Theme *t, const Settings *s)
{
    int nb = s->bars32 ? 32 : 16;
    float cx = s->cover ? 326.0f : 240.0f, cy = 100.0f;
    float r0 = 30.0f + viz.bass * 6.0f + viz.beat * 4.0f, spin = tm * 0.004f;
    backdrop(t);
    if (s->glow) {
        gfx_circle(cx, cy, r0 + 40.0f, t->c1, 9 + (int)(viz.beat * 14.0f));
        gfx_circle(cx, cy, r0 + 18.0f, t->c1, 11 + (int)(viz.beat * 14.0f));
    }
    gfx_circle(cx, cy, r0 - 8.0f, t->c2, 34 + (int)(viz.beat * 90.0f));
    gfx_ring(cx, cy, r0 - 8.0f, 1.6f, t->c3, 190);
    for (int i = 0; i < 2 * nb; i++) {
        int b = i < nb ? i : 2 * nb - 1 - i;
        float v = viz.bands[b], len = 3.0f + v * 50.0f;
        float an = -1.5707963f + spin + (i + 0.5f) * 6.2831853f / (2 * nb), ca = cosf(an), sa = sinf(an);
        uint32_t c = grad(t, 0.5f * b / (nb - 1) + 0.5f * v);
        gfx_line_aa(cx + ca * r0, cy + sa * r0, cx + ca * (r0 + len), cy + sa * (r0 + len), nb == 32 ? 2.3f : 3.6f, c, 256);
        float pk = 3.0f + viz.peaks[b] * 50.0f;
        if (pk > len + 3.0f) gfx_circle(cx + ca * (r0 + pk + 3.0f), cy + sa * (r0 + pk + 3.0f), 1.3f, t->text, 210);
    }
}

/* ---------------- album cover tile ---------------- */

static uint32_t cover_pal[256];
static int cover_pal_theme = -1;

/* bg -> c1 -> c2 -> c3 ramp, u = 0..255 (themed cover mode) */
static uint32_t ramp(const Theme *t, int u)
{
    if (u < 85)  return gfx_mix(t->bg, t->c1, u * 3);
    if (u < 170) return gfx_mix(t->c1, t->c2, (u - 85) * 3);
    return gfx_mix(t->c2, t->c3, (u - 170) * 3);
}

/* no cover in the file: a gradient tile with a music note */
static void draw_placeholder(const Theme *t, int x, int y, int size)
{
    for (int j = 0; j < size; j++) {
        uint32_t *row = gfx_fb + (y + j) * BUF_STRIDE + x;
        for (int i = 0; i < size; i++) row[i] = gfx_mix(t->c1, t->c3, (i + (size - j)) * 256 / (2 * size));
    }
    float cx = x + size * 0.5f, cy = y + size * 0.5f;
    uint32_t w = RGB(255, 255, 255);
    gfx_line_aa(cx - 11.5f, cy + 20.0f, cx - 11.5f, cy - 24.0f, 4.0f, w, 235);
    gfx_line_aa(cx + 24.5f, cy + 12.0f, cx + 24.5f, cy - 32.0f, 4.0f, w, 235);
    gfx_line_aa(cx - 13.5f, cy - 24.0f, cx + 26.5f, cy - 32.0f, 8.0f, w, 235);
    gfx_circle(cx - 20.0f, cy + 24.0f, 9.5f, w, 240);
    gfx_circle(cx + 16.0f, cy + 16.0f, 9.5f, w, 240);
}

static void draw_cover_tile(const Theme *t, const Settings *s)
{
    enum { R = 12 };
    const int x = 20, y = 38, size = 128;
    static uint32_t saved[4][R * R];
    const uint32_t black = RGB(0, 0, 0);
    gfx_rrect(x - 5, y + 3, size + 10, size + 10, 16, black, black, 70);          /* soft shadow */
    if (viz.beat > 0.05f) gfx_rrect(x - 4, y - 4, size + 8, size + 8, R + 4, t->c2, t->c3, (int)(viz.beat * 120.0f));
    const int cxs[4] = { x, x + size - R, x, x + size - R }, cys[4] = { y, y, y + size - R, y + size - R };
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < R; j++) memcpy(&saved[k][j * R], gfx_fb + (cys[k] + j) * BUF_STRIDE + cxs[k], R * sizeof(uint32_t));

    if (!cover_ok) {
        draw_placeholder(t, x, y, size);
    } else {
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
    for (int k = 0; k < 4; k++)                                   /* round the corners */
        for (int j = 0; j < R; j++)
            for (int i = 0; i < R; i++) {
                int ci = (k & 1) ? R - 1 - i : i, cj = (k & 2) ? R - 1 - j : j;     /* distance from the tile corner */
                float dx = R - (ci + 0.5f), dy = R - (cj + 0.5f);
                float cov = (float)R - sqrtf(dx * dx + dy * dy) + 0.5f;
                if (cov >= 1.0f) continue;
                uint32_t *p = gfx_fb + (cys[k] + j) * BUF_STRIDE + cxs[k] + i;
                *p = gfx_mix(saved[k][j * R + i], *p, cov <= 0.0f ? 0 : (int)(cov * 256.0f));
            }
}

void viz_draw(const Settings *s)
{
    const Theme *t = &viz_themes[s->theme];
    uint32_t *real = gfx_fb;

    tm += s->speed * 0.2f * (0.6f + viz.level * 1.6f);
    frames++;
    gfx_fb = canvas;
    switch (s->anim) {
    case 0: anim_bars(t, s);    break;
    case 1: anim_prism(t, s);   break;
    case 2: anim_drift(t, s);   break;
    case 3: anim_aurora(t, s);  break;
    default: anim_radial(t, s); break;
    }
    gfx_fb = real;
    memcpy(real, canvas, sizeof canvas);
    if (s->cover) draw_cover_tile(t, s);
}
