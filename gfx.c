#include <string.h>
#include "gfx.h"
#include "font5x7.h"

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

void gfx_disc(int cx, int cy, int r, uint32_t c)
{
    for (int y = -r; y <= r; y++) {
        int w = 0;
        while ((w + 1) * (w + 1) + y * y <= r * r) w++;
        gfx_rect(cx - w, cy + y, 2 * w + 1, 1, c);
    }
}

int gfx_text_w(const char *s, int scale) { return (int)strlen(s) * 6 * scale; }

void gfx_text(int x, int y, const char *s, uint32_t c, int scale)
{
    for (; *s; s++, x += 6 * scale) {
        int ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = '?';
        const unsigned char *g = font5x7[ch - 32];
        for (int col = 0; col < 5; col++)
            for (int row = 0; row < 8; row++)
                if (g[col] & (1 << row))
                    gfx_rect(x + col * scale, y + row * scale, scale, scale, c);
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
    int ia = 256 - alpha;
    uint32_t crb = (c & RB_MASK) * alpha, cg = (c & G_MASK) * alpha;
    for (int j = y; j < y1; j++) {
        uint32_t *p = gfx_fb + j * BUF_STRIDE;
        for (int i = x; i < x1; i++) {
            uint32_t d = p[i];
            p[i] = 0xFF000000u | (((d & RB_MASK) * ia + crb) >> 8 & RB_MASK) |
                   (((d & G_MASK) * ia + cg) >> 8 & G_MASK);
        }
    }
}

void gfx_scanlines(int strength)
{
    int m = 256 - strength;
    for (int y = 1; y < SCR_H; y += 2) {
        uint32_t *p = gfx_fb + y * BUF_STRIDE;
        for (int x = 0; x < SCR_W; x++) {
            uint32_t c = p[x];
            p[x] = 0xFF000000u | (((c & RB_MASK) * m >> 8) & RB_MASK) |
                   (((c & G_MASK) * m >> 8) & G_MASK);
        }
    }
}
