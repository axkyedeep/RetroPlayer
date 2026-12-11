#include <math.h>
#include <string.h>
#include "gfx.h"
#include "font_ui.h"

uint32_t *gfx_fb;

#define RB_MASK 0x00FF00FFu
#define G_MASK  0x0000FF00u

void gfx_init(uint32_t *buf) { gfx_fb = buf; }

void gfx_clear(uint32_t c)
{
    for (int i = 0; i < BUF_STRIDE * SCR_H; i++) gfx_fb[i] = c;
}

void gfx_px(int x, int y, uint32_t c)
{
    if ((unsigned)x < SCR_W && (unsigned)y < SCR_H) gfx_fb[y * BUF_STRIDE + x] = c;
}

/* blend colour c over *p; a = 0..256 */
static inline void blend(uint32_t *p, uint32_t c, int a)
{
    uint32_t d = *p;
    uint32_t ia = 256u - (uint32_t)a;
    *p = 0xFF000000u | ((((d & RB_MASK) * ia + (c & RB_MASK) * (uint32_t)a) >> 8) & RB_MASK) |
                       ((((d & G_MASK) * ia + (c & G_MASK) * (uint32_t)a) >> 8) & G_MASK);
}

void gfx_blend_px(int x, int y, uint32_t c, int a)
{
    if ((unsigned)x < SCR_W && (unsigned)y < SCR_H && a > 0) blend(&gfx_fb[y * BUF_STRIDE + x], c, a > 256 ? 256 : a);
}

void gfx_rect(int x, int y, int w, int h, uint32_t c)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    for (int j = y; j < y1; j++) {
        uint32_t *p = gfx_fb + j * BUF_STRIDE;
        for (int i = x; i < x1; i++) p[i] = c;
    }
}

void gfx_hline(int x0, int x1, int y, uint32_t c)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    gfx_rect(x0, y, x1 - x0 + 1, 1, c);
}

void gfx_line(int x0, int y0, int x1, int y1, uint32_t c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (int n = 0; n < 2000; n++) {
        gfx_px(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

uint32_t gfx_mix(uint32_t a, uint32_t b, int t)
{
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    int it = 256 - t;
    uint32_t rb = (((a & RB_MASK) * it + (b & RB_MASK) * t) >> 8) & RB_MASK;
    uint32_t g  = (((a & G_MASK) * it + (b & G_MASK) * t) >> 8) & G_MASK;
    return 0xFF000000u | rb | g;
}

void gfx_fade(int m)
{
    if (m > 256) m = 256;
    if (m < 0) m = 0;
    for (int y = 0; y < SCR_H; y++) {
        uint32_t *p = gfx_fb + y * BUF_STRIDE;
        for (int x = 0; x < SCR_W; x++) {
            uint32_t c = p[x];
            p[x] = 0xFF000000u | (((c & RB_MASK) * m >> 8) & RB_MASK) |
                   (((c & G_MASK) * m >> 8) & G_MASK);
        }
    }
}

void gfx_blend_rect(int x, int y, int w, int h, uint32_t c, int alpha)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    if (alpha <= 0) return;
    if (alpha > 256) alpha = 256;
    for (int j = y; j < y1; j++) {
        uint32_t *p = gfx_fb + j * BUF_STRIDE;
        for (int i = x; i < x1; i++) blend(&p[i], c, alpha);
    }
}

void gfx_vgrad(int x, int y, int w, int h, uint32_t top, uint32_t bottom)
{
    if (h <= 0) return;
    for (int j = 0; j < h; j++) gfx_rect(x, y + j, w, 1, gfx_mix(top, bottom, h > 1 ? j * 256 / (h - 1) : 0));
}

/* ---------------- anti-aliased shapes ---------------- */

/* coverage (0..255) of the pixels in one rounded corner of radius r, cached for the last radius used */
#define MAXR 24
static uint8_t corner_tab[MAXR * MAXR];
static int corner_r;

static void make_corner(int r)
{
    if (r == corner_r) return;
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            float dx = r - (i + 0.5f), dy = r - (j + 0.5f);
            float cov = (float)r - sqrtf(dx * dx + dy * dy) + 0.5f;
            corner_tab[j * r + i] = (uint8_t)(cov <= 0.0f ? 0 : (cov >= 1.0f ? 255 : (int)(cov * 255.0f)));
        }
    corner_r = r;
}

/* rounded rectangle, colour fades from `left` to `right` (equal = solid) */
void gfx_rrect(int x, int y, int w, int h, int r, uint32_t left, uint32_t right, int alpha)
{
    static uint32_t col[SCR_W];
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (alpha > 256) alpha = 256;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > MAXR) r = MAXR;
    if (r < 0) r = 0;
    int cw = w > SCR_W ? SCR_W : w;
    int solid = left == right;
    for (int i = 0; i < cw; i++) col[i] = solid ? left : gfx_mix(left, right, w > 1 ? i * 256 / (w - 1) : 0);
    if (r) make_corner(r);
    int i0 = x < 0 ? -x : 0, i1 = x + cw > SCR_W ? SCR_W - x : cw;       /* visible columns */
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if ((unsigned)yy >= SCR_H) continue;
        uint32_t *p = gfx_fb + yy * BUF_STRIDE + x;
        int jr = j < r ? j : (j >= h - r ? h - 1 - j : -1);       /* row inside a rounded zone? */
        int ml = i0, mr = i1;                                     /* middle part: constant alpha */
        if (jr >= 0) {
            ml = r > i0 ? r : i0;
            mr = (w - r) < i1 ? (w - r) : i1;
            for (int i = i0; i < ml && i < i1; i++) {
                int a = alpha * corner_tab[jr * r + i] / 255;
                if (a > 0) blend(&p[i], col[i], a);
            }
            for (int i = mr > ml ? mr : ml; i < i1; i++) {
                int a = alpha * corner_tab[jr * r + (w - 1 - i)] / 255;
                if (a > 0) blend(&p[i], col[i], a);
            }
        }
        if (alpha == 256) for (int i = ml; i < mr; i++) p[i] = 0xFF000000u | col[i];
        else for (int i = ml; i < mr; i++) blend(&p[i], col[i], alpha);
    }
}

void gfx_circle(float cx, float cy, float r, uint32_t c, int alpha)
{
    int y0 = (int)floorf(cy - r - 1.0f), y1 = (int)ceilf(cy + r + 1.0f);
    float ro = r + 0.5f, ri = r - 0.5f;
    if (alpha > 256) alpha = 256;
    if (ri < 0.0f) ri = 0.0f;
    for (int y = y0; y <= y1; y++) {
        if ((unsigned)y >= SCR_H) continue;
        float dy = y + 0.5f - cy, o2 = ro * ro - dy * dy;
        if (o2 <= 0.0f) continue;
        float i2 = ri * ri - dy * dy;
        float hw_o = sqrtf(o2), hw_i = i2 > 0.0f ? sqrtf(i2) : 0.0f;
        int xo0 = (int)floorf(cx - hw_o), xo1 = (int)ceilf(cx + hw_o);          /* outer reach */
        int xi0 = (int)ceilf(cx - hw_i), xi1 = (int)floorf(cx + hw_i);          /* solid part */
        uint32_t *row = gfx_fb + y * BUF_STRIDE;
        for (int x = xo0; x < xo1; x++) {
            if ((unsigned)x >= SCR_W) continue;
            if (x >= xi0 && x < xi1) { blend(&row[x], c, alpha); continue; }
            float dx = x + 0.5f - cx, cov = r - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (cov <= 0.0f) continue;
            int a = cov >= 1.0f ? alpha : (int)(cov * alpha);
            if (a > 0) blend(&row[x], c, a);
        }
    }
}

void gfx_ring(float cx, float cy, float r, float thick, uint32_t c, int alpha)
{
    float ro = r + thick * 0.5f, ri = r - thick * 0.5f;
    if (ri < 0.0f) ri = 0.0f;
    float ro_hi = ro + 0.5f, ro_lo = ro > 0.5f ? ro - 0.5f : 0.0f, ri_hi = ri + 0.5f, ri_lo = ri > 0.5f ? ri - 0.5f : 0.0f;
    float ro_hi2 = ro_hi * ro_hi, ro_lo2 = ro_lo * ro_lo, ri_hi2 = ri_hi * ri_hi, ri_lo2 = ri_lo * ri_lo;
    int y0 = (int)floorf(cy - ro_hi), y1 = (int)ceilf(cy + ro_hi);
    if (alpha > 256) alpha = 256;
    for (int y = y0; y <= y1; y++) {
        if ((unsigned)y >= SCR_H) continue;
        float dy = y + 0.5f - cy, dy2 = dy * dy;
        if (dy2 >= ro_hi2) continue;
        int xs = (int)floorf(cx - sqrtf(ro_hi2 - dy2)), xe = (int)ceilf(cx + sqrtf(ro_hi2 - dy2));
        float hole = ri_lo2 - dy2;                                   /* pixels surely inside the hole */
        int hs = 1, he = 0;
        if (hole > 0.0f) { float hw = sqrtf(hole); hs = (int)ceilf(cx - hw); he = (int)floorf(cx + hw); }
        uint32_t *row = gfx_fb + y * BUF_STRIDE;
        for (int x = xs; x < xe; x++) {
            if (x >= hs && x < he) { x = he - 1; continue; }
            if ((unsigned)x >= SCR_W) continue;
            float dx = x + 0.5f - cx, d2 = dx * dx + dy2;
            if (d2 >= ri_hi2 && d2 <= ro_lo2) { blend(&row[x], c, alpha); continue; }       /* fully inside the band */
            float d = sqrtf(d2), cov = d - ri + 0.5f, c2 = ro - d + 0.5f;
            if (c2 < cov) cov = c2;
            if (cov <= 0.0f) continue;
            int a = cov >= 1.0f ? alpha : (int)(cov * alpha);
            if (a > 0) blend(&row[x], c, a);
        }
    }
}

/* filled convex polygon, anti-aliased (4 sub-scanlines per pixel row); xy = x0,y0,x1,y1,... */
void gfx_poly(const float *xy, int n, uint32_t c, int alpha)
{
    static int cov[SCR_W + 2];
    if (n < 3 || alpha <= 0) return;
    if (alpha > 256) alpha = 256;
    float ymin = xy[1], ymax = xy[1], xmin = xy[0], xmax = xy[0];
    for (int i = 1; i < n; i++) {
        float px = xy[2 * i], py = xy[2 * i + 1];
        if (px < xmin) xmin = px;
        if (px > xmax) xmax = px;
        if (py < ymin) ymin = py;
        if (py > ymax) ymax = py;
    }
    int y0 = (int)floorf(ymin), y1 = (int)ceilf(ymax), xa = (int)floorf(xmin), xb = (int)ceilf(xmax);
    if (y0 < 0) y0 = 0;
    if (y1 > SCR_H - 1) y1 = SCR_H - 1;
    if (xa < 0) xa = 0;
    if (xb > SCR_W - 1) xb = SCR_W - 1;
    if (xa > xb) return;
    for (int y = y0; y <= y1; y++) {
        memset(&cov[xa], 0, (size_t)(xb - xa + 1) * sizeof cov[0]);
        for (int sub = 0; sub < 4; sub++) {
            float sy = y + (sub + 0.5f) * 0.25f, xl = 1e9f, xr = -1e9f;
            for (int i = 0; i < n; i++) {
                int j = i + 1 < n ? i + 1 : 0;
                float x0 = xy[2 * i], y0e = xy[2 * i + 1], x1 = xy[2 * j], y1e = xy[2 * j + 1];
                if ((y0e <= sy && sy < y1e) || (y1e <= sy && sy < y0e)) {
                    float x = x0 + (sy - y0e) * (x1 - x0) / (y1e - y0e);
                    if (x < xl) xl = x;
                    if (x > xr) xr = x;
                }
            }
            if (xr <= xl) continue;
            int i0 = (int)floorf(xl), i1 = (int)floorf(xr);
            if (i0 < xa) i0 = xa;
            if (i1 > xb) i1 = xb;
            for (int ix = i0; ix <= i1; ix++) {
                float l = xl > ix ? xl : (float)ix, r = xr < ix + 1 ? xr : (float)(ix + 1);
                if (r > l) cov[ix] += (int)((r - l) * 64.0f);
            }
        }
        uint32_t *row = gfx_fb + y * BUF_STRIDE;
        for (int ix = xa; ix <= xb; ix++) {
            int a = alpha * cov[ix] >> 8;
            if (a > 0) blend(&row[ix], c, a > 256 ? 256 : a);
        }
    }
}

/* smooth line of a given width: walks the long axis one pixel at a time and covers the short axis fractionally */
void gfx_line_aa(float x0, float y0, float x1, float y1, float width, uint32_t c, int alpha)
{
    float dx = x1 - x0, dy = y1 - y0;
    int steep = fabsf(dy) > fabsf(dx);
    if (alpha > 256) alpha = 256;
    if (steep) { float t = x0; x0 = y0; y0 = t; t = x1; x1 = y1; y1 = t; }
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    dx = x1 - x0; dy = y1 - y0;
    float grad = dx < 0.0001f ? 0.0f : dy / dx;
    float half = 0.5f * width * sqrtf(1.0f + grad * grad);
    int xs = (int)floorf(x0), xe = (int)floorf(x1);
    for (int xi = xs; xi <= xe; xi++) {
        float xc = xi + 0.5f;
        if (xc < x0 - 0.5f || xc > x1 + 0.5f) continue;
        float yc = y0 + grad * (xc - x0);
        float t0 = yc - half, t1 = yc + half;
        for (int yi = (int)floorf(t0); yi <= (int)floorf(t1); yi++) {
            float lo = t0 > yi ? t0 : (float)yi, hi = t1 < yi + 1 ? t1 : (float)(yi + 1);
            float cov = hi - lo;
            if (cov <= 0.0f) continue;
            int a = (int)(cov * alpha);
            if (steep) gfx_blend_px(yi, xi, c, a); else gfx_blend_px(xi, yi, c, a);
        }
    }
}

void gfx_play_icon(int x, int y, int h, uint32_t c)
{
    float half = h * 0.5f, w = h * 0.86f;
    for (int j = 0; j < h; j++) {
        float d = (j + 0.5f) - half;
        float len = w * (1.0f - (d < 0 ? -d : d) / half);
        int full = (int)len;
        gfx_rect(x, y + j, full, 1, c);
        gfx_blend_px(x + full, y + j, c, (int)((len - full) * 256.0f));
    }
}

/* ---------------- text ---------------- */

static const UiGlyph *glyph(const UiFont *f, int ch)
{
    if (ch < 32 || ch > 126) ch = '?';
    return &f->g[ch - 32];
}

int gfx_font_h(int font) { return ui_fonts[font].line; }

int gfx_text_w(const char *s, int font)
{
    const UiFont *f = &ui_fonts[font];
    int a = 0;
    for (; *s; s++) a += glyph(f, (unsigned char)*s)->adv16;
    return (a + 8) >> 4;
}

static void text_run(int x, int y, const char *s, uint32_t c, int font, int cx0, int cx1, int soft)
{
    const UiFont *f = &ui_fonts[font];
    int pen = x * 16, by = y + f->ascent;
    if (cx0 < 0) cx0 = 0;
    if (cx1 > SCR_W) cx1 = SCR_W;
    for (; *s; s++) {
        const UiGlyph *g = glyph(f, (unsigned char)*s);
        int gx = ((pen + 8) >> 4) + g->xo, gy = by + g->yo;
        pen += g->adv16;
        if (!g->w || gx >= cx1 || gx + g->w <= cx0) continue;
        const uint8_t *src = f->bits + g->off;
        for (int j = 0; j < g->h; j++) {
            int yy = gy + j;
            if ((unsigned)yy >= SCR_H) continue;
            uint32_t *row = gfx_fb + yy * BUF_STRIDE;
            for (int i = 0; i < g->w; i++) {
                int xx = gx + i, v = src[j * g->w + i];
                if (!v || xx < cx0 || xx >= cx1) continue;
                int a = v + (v >> 7);                                   /* 0..256 */
                if (soft) {                                              /* fade out near the clip edges */
                    int e0 = (xx - cx0 + 1) * 256 / soft, e1 = (cx1 - xx) * 256 / soft;
                    int e = e0 < e1 ? e0 : e1;
                    if (e < 256) a = a * (e < 0 ? 0 : e) >> 8;
                }
                if (a > 0) blend(&row[xx], c, a);
            }
        }
    }
}

void gfx_text(int x, int y, const char *s, uint32_t c, int font) { text_run(x, y, s, c, font, 0, SCR_W, 0); }

void gfx_text_clip(int x, int y, const char *s, uint32_t c, int font, int cx0, int cx1)
{
    text_run(x, y, s, c, font, cx0, cx1, 10);
}
