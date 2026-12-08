/* Tiny software renderer. Draws into a RAM buffer (stride 512, 480x272);
 * main.c copies that buffer to PSP VRAM once per frame. Portable C. */
#ifndef GFX_H
#define GFX_H
#include <stdint.h>

#define SCR_W 480
#define SCR_H 272
#define BUF_STRIDE 512

/* PSP 8888 is ABGR in a little-endian word: red is the lowest byte. */
#define RGB(r,g,b) (0xFF000000u | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
#define COL_R(c) ((int)((c) & 0xFF))
#define COL_G(c) ((int)(((c) >> 8) & 0xFF))
#define COL_B(c) ((int)(((c) >> 16) & 0xFF))

extern uint32_t *gfx_fb;

void gfx_init(uint32_t *buf);
void gfx_clear(uint32_t c);
void gfx_px(int x, int y, uint32_t c);
void gfx_rect(int x, int y, int w, int h, uint32_t c);
void gfx_hline(int x0, int x1, int y, uint32_t c);
void gfx_line(int x0, int y0, int x1, int y1, uint32_t c);
void gfx_disc(int cx, int cy, int r, uint32_t c);
void gfx_text(int x, int y, const char *s, uint32_t c, int scale);
int  gfx_text_w(const char *s, int scale);
uint32_t gfx_mix(uint32_t a, uint32_t b, int t256);      /* 0 = a, 256 = b */
void gfx_fade(int mul256);                                /* multiply every pixel */
void gfx_blend_rect(int x, int y, int w, int h, uint32_t c, int alpha256);
void gfx_scanlines(int strength256);                      /* darken odd rows */

#endif
