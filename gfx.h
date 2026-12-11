/* Tiny software renderer. Draws into a RAM buffer (stride 512, 480x272);
 * main.c copies that buffer to PSP VRAM once per frame. Portable C.
 * Anti-aliased shapes, rounded rectangles and a smooth proportional font. */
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

/* text sizes: small caption, body, title, headline */
enum { FONT_S, FONT_M, FONT_L, FONT_XL };

extern uint32_t *gfx_fb;

void gfx_init(uint32_t *buf);
void gfx_clear(uint32_t c);
void gfx_px(int x, int y, uint32_t c);
void gfx_rect(int x, int y, int w, int h, uint32_t c);
void gfx_hline(int x0, int x1, int y, uint32_t c);
void gfx_line(int x0, int y0, int x1, int y1, uint32_t c);
uint32_t gfx_mix(uint32_t a, uint32_t b, int t256);      /* 0 = a, 256 = b */
void gfx_fade(int mul256);                                /* multiply every pixel */
void gfx_blend_rect(int x, int y, int w, int h, uint32_t c, int alpha256);
void gfx_blend_px(int x, int y, uint32_t c, int alpha256);
void gfx_vgrad(int x, int y, int w, int h, uint32_t top, uint32_t bottom);   /* opaque vertical gradient */

/* anti-aliased shapes; alpha 0..256 (256 = solid) */
void gfx_rrect(int x, int y, int w, int h, int r, uint32_t left, uint32_t right, int alpha256);
void gfx_circle(float cx, float cy, float r, uint32_t c, int alpha256);
void gfx_ring(float cx, float cy, float r, float thick, uint32_t c, int alpha256);
void gfx_poly(const float *xy, int n, uint32_t c, int alpha256);   /* convex polygon, xy = x0,y0,x1,y1... */
void gfx_line_aa(float x0, float y0, float x1, float y1, float width, uint32_t c, int alpha256);
void gfx_play_icon(int x, int y, int h, uint32_t c);      /* right-pointing triangle, h tall */

/* text: y is the top of the line box.  font = FONT_S .. FONT_XL */
void gfx_text(int x, int y, const char *s, uint32_t c, int font);
/* same, but only pixels with cx0 <= x < cx1 are drawn (soft edges); x may lie left of cx0 */
void gfx_text_clip(int x, int y, const char *s, uint32_t c, int font, int cx0, int cx1);
int  gfx_text_w(const char *s, int font);
int  gfx_font_h(int font);

#endif
