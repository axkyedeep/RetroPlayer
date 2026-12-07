/* Album-cover support: a small baseline-JPEG decoder that shrinks any cover
 * to a 64x64 tile. Portable C. Progressive JPEG and PNG are not supported
 * (a vinyl-record placeholder is shown instead). */
#ifndef COVER_MODULE_H
#define COVER_MODULE_H
#include <stdint.h>

#define COVER_W 64
#define COVER_H 64

extern uint32_t cover_px[COVER_W * COVER_H];    /* RGB (gfx.h pixel format) */
extern uint8_t  cover_lum[COVER_W * COVER_H];   /* brightness 0..255 for themed mode */
extern int      cover_ok;                       /* 1 when cover_px holds a real cover */

void cover_clear(void);
/* Decode JPEG data. Returns 1 on success (cover_ok is set), 0 if unsupported/broken. */
int  cover_decode_jpeg(const uint8_t *data, int len);

#endif
