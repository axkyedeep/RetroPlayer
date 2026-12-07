#include <math.h>
#include <string.h>
#include "cover.h"
#include "gfx.h"

uint32_t cover_px[COVER_W * COVER_H];
uint8_t  cover_lum[COVER_W * COVER_H];
int      cover_ok;

static const uint8_t zigzag[64] = {
     0, 1, 8,16, 9, 2, 3,10,17,24,32,25,18,11, 4, 5,
    12,19,26,33,40,48,41,34,27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };

typedef struct {
    uint8_t  val[256];
    int      mincode[17], maxcode[18], valptr[17];
    int      present;
} Huff;

typedef struct { int id, h, v, tq, td, ta, pred; } Comp;

static struct {
    const uint8_t *p, *end;
    uint32_t bits; int nbits; int marker_hit;
    uint16_t qt[4][64];
    Huff dc[4], ac[4];
    Comp c[3];
    int ncomp, w, h, restart;
} J;

/* ---- bit reader ---- */
static int getbit(void)
{
    if (J.nbits == 0) {
        int b = 0;
        if (!J.marker_hit && J.p < J.end) {
            b = *J.p++;
            if (b == 0xFF) {
                int b2 = J.p < J.end ? *J.p : 0xD9;
                if (b2 == 0) J.p++;                 /* stuffed 0xFF */
                else { J.marker_hit = 1; J.p--; b = 0; }   /* real marker: feed zeros */
            }
        }
        J.bits = (uint32_t)b; J.nbits = 8;
    }
    J.nbits--;
    return (J.bits >> J.nbits) & 1;
}

static int receive(int n)
{
    int v = 0;
    while (n--) v = (v << 1) | getbit();
    return v;
}

static int extend(int v, int t) { return t && v < (1 << (t - 1)) ? v - (1 << t) + 1 : v; }

static int huff_decode(const Huff *h)
{
    int code = 0;
    for (int l = 1; l <= 16; l++) {
        code = (code << 1) | getbit();
        if (h->maxcode[l] >= 0 && code <= h->maxcode[l] && code >= h->mincode[l])
            return h->val[h->valptr[l] + code - h->mincode[l]];
    }
    return -1;
}

static int build_huff(Huff *h, const uint8_t *bits, const uint8_t *vals, int nvals)
{
    int code = 0, k = 0;
    if (nvals > 256) return 0;
    memcpy(h->val, vals, nvals);
    for (int l = 1; l <= 16; l++) {
        h->valptr[l] = k;
        h->mincode[l] = code;
        code += bits[l - 1];
        k += bits[l - 1];
        h->maxcode[l] = bits[l - 1] ? code - 1 : -1;
        code <<= 1;
    }
    h->present = 1;
    return k == nvals;
}

/* ---- IDCT ---- */
static float ct[8][8];
static int ct_ready;

static void idct_init(void)
{
    for (int x = 0; x < 8; x++)
        for (int u = 0; u < 8; u++)
            ct[x][u] = (u ? 1.0f : 0.70710678f) * 0.5f * cosf((2 * x + 1) * u * 3.14159265f / 16.0f);
    ct_ready = 1;
}

static void idct8(const float *in, float *out)      /* in[v*8+u] -> out[y*8+x] */
{
    float tmp[64];
    for (int v = 0; v < 8; v++)
        for (int x = 0; x < 8; x++) {
            float s = 0;
            for (int u = 0; u < 8; u++) s += ct[x][u] * in[v * 8 + u];
            tmp[v * 8 + x] = s;
        }
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            float s = 0;
            for (int v = 0; v < 8; v++) s += ct[y][v] * tmp[v * 8 + x];
            out[y * 8 + x] = s;
        }
}

/* decode one block; returns 0 on a bad code. out[] is bs*bs samples (bs = 8 or 1) */
static int decode_block(Comp *c, float *out, int bs)
{
    float coef[64];
    const Huff *hd = &J.dc[c->td], *ha = &J.ac[c->ta];
    const uint16_t *q = J.qt[c->tq];
    memset(coef, 0, sizeof coef);
    int t = huff_decode(hd);
    if (t < 0 || t > 11) return 0;
    c->pred += extend(receive(t), t);
    coef[0] = (float)(c->pred * q[0]);
    for (int k = 1; k < 64; ) {
        int rs = huff_decode(ha);
        if (rs < 0) return 0;
        int r = rs >> 4, s = rs & 15;
        if (!s) { if (r == 15) { k += 16; continue; } break; }
        k += r;
        if (k > 63) return 0;
        coef[zigzag[k]] = (float)(extend(receive(s), s) * q[k]);
        k++;
    }
    if (bs == 1) out[0] = coef[0] / 8.0f + 128.0f;
    else { idct8(coef, out); for (int i = 0; i < 64; i++) out[i] += 128.0f; }
    return 1;
}

static int clamp8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (int)(v + 0.5f)); }

/* ---- scan ---- */
static int decode_scan(void)
{
    static uint32_t acc[COVER_W * COVER_H][3];
    static uint16_t cnt[COVER_W * COVER_H];
    int hmax = 1, vmax = 1;
    for (int i = 0; i < J.ncomp; i++) {
        if (J.c[i].h > hmax) hmax = J.c[i].h;
        if (J.c[i].v > vmax) vmax = J.c[i].v;
    }
    int side = J.w < J.h ? J.w : J.h;
    int bs = side >= 800 ? 1 : 8;                 /* big covers: one sample per block */
    int sc = 8 / bs;                              /* original pixels per sample */
    int mcux = (J.w + 8 * hmax - 1) / (8 * hmax), mcuy = (J.h + 8 * vmax - 1) / (8 * vmax);
    int ox = (J.w - side) / 2, oy = (J.h - side) / 2;
    int mw = bs * hmax, mh = bs * vmax;           /* samples per MCU */
    float blk[3][2][2][64];
    int rst = 0;

    memset(acc, 0, sizeof acc);
    memset(cnt, 0, sizeof cnt);
    J.nbits = 0; J.marker_hit = 0;
    for (int i = 0; i < J.ncomp; i++) J.c[i].pred = 0;

    for (int my = 0; my < mcuy; my++) {
        for (int mx = 0; mx < mcux; mx++) {
            if (J.restart && rst == J.restart) {  /* restart marker: resync */
                rst = 0;
                J.nbits = 0; J.marker_hit = 0;
                while (J.p + 1 < J.end && !(J.p[0] == 0xFF && J.p[1] >= 0xD0 && J.p[1] <= 0xD7)) J.p++;
                if (J.p + 1 < J.end) J.p += 2;
                for (int i = 0; i < J.ncomp; i++) J.c[i].pred = 0;
            }
            rst++;
            for (int i = 0; i < J.ncomp; i++)
                for (int v = 0; v < J.c[i].v; v++)
                    for (int h = 0; h < J.c[i].h; h++)
                        if (!decode_block(&J.c[i], blk[i][v][h], bs)) goto done;
            for (int sy = 0; sy < mh; sy++) {
                for (int sx = 0; sx < mw; sx++) {
                    int px = (mx * mw + sx) * sc + sc / 2, py = (my * mh + sy) * sc + sc / 2;
                    int tx = px - ox, ty = py - oy;
                    if (tx < 0 || ty < 0 || tx >= side || ty >= side) continue;
                    float comp[3];
                    for (int i = 0; i < J.ncomp; i++) {
                        int cx = sx * J.c[i].h / hmax, cy = sy * J.c[i].v / vmax;
                        comp[i] = blk[i][cy / bs][cx / bs][(cy % bs) * bs + (cx % bs)];
                    }
                    int r, g, b;
                    if (J.ncomp == 1) r = g = b = clamp8(comp[0]);
                    else {
                        float Y = comp[0], cb = comp[1] - 128.0f, cr = comp[2] - 128.0f;
                        r = clamp8(Y + 1.402f * cr);
                        g = clamp8(Y - 0.344136f * cb - 0.714136f * cr);
                        b = clamp8(Y + 1.772f * cb);
                    }
                    int cell = (ty * COVER_H / side) * COVER_W + (tx * COVER_W / side);
                    acc[cell][0] += r; acc[cell][1] += g; acc[cell][2] += b; cnt[cell]++;
                }
            }
        }
    }
done:;
    int got = 0;
    for (int i = 0; i < COVER_W * COVER_H; i++) got += cnt[i] ? 1 : 0;
    if (got < COVER_W * COVER_H / 2) return 0;    /* too little decoded to be a useful cover */
    for (int i = 0; i < COVER_W * COVER_H; i++) {
        int n = cnt[i], r, g, b;
        if (n) { r = acc[i][0] / n; g = acc[i][1] / n; b = acc[i][2] / n; }
        else { uint32_t p = cover_px[i > 0 ? i - 1 : 0]; r = COL_R(p); g = COL_G(p); b = COL_B(p); }
        cover_px[i] = RGB(r, g, b);
        cover_lum[i] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
    }
    return 1;
}

void cover_clear(void) { cover_ok = 0; }

int cover_decode_jpeg(const uint8_t *d, int len)
{
    cover_ok = 0;
    if (len < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    if (!ct_ready) idct_init();
    memset(&J, 0, sizeof J);
    J.p = d + 2; J.end = d + len;
    for (int i = 0; i < 3; i++) J.c[i].h = J.c[i].v = 1;

    while (J.p + 4 <= J.end) {
        if (J.p[0] != 0xFF) { J.p++; continue; }
        int m = J.p[1];
        if (m == 0xFF || m == 0x00 || (m >= 0xD0 && m <= 0xD8) || m == 0x01) { J.p += (m == 0xFF) ? 1 : 2; continue; }
        if (m == 0xD9) break;
        int seglen = (J.p[2] << 8) | J.p[3];
        const uint8_t *s = J.p + 4, *se = J.p + 2 + seglen;
        if (seglen < 2 || se > J.end) return 0;
        J.p = se;
        switch (m) {
        case 0xDB:                                   /* quantisation tables */
            while (s < se) {
                int pq = s[0] >> 4, tq = s[0] & 15;
                s++;
                if (tq > 3 || s + (pq ? 128 : 64) > se) return 0;
                for (int i = 0; i < 64; i++) { J.qt[tq][i] = pq ? (uint16_t)((s[0] << 8) | s[1]) : s[0]; s += pq ? 2 : 1; }
            }
            break;
        case 0xC4:                                   /* Huffman tables */
            while (s + 17 <= se) {
                int tc = s[0] >> 4, th = s[0] & 15, n = 0;
                if (th > 3) return 0;
                for (int i = 1; i <= 16; i++) n += s[i];
                if (s + 17 + n > se) return 0;
                if (!build_huff(tc ? &J.ac[th] : &J.dc[th], s + 1, s + 17, n)) return 0;
                s += 17 + n;
            }
            break;
        case 0xC0: case 0xC1:                        /* baseline / extended sequential */
            if (s[0] != 8) return 0;
            J.h = (s[1] << 8) | s[2]; J.w = (s[3] << 8) | s[4]; J.ncomp = s[5];
            if (J.ncomp != 1 && J.ncomp != 3) return 0;
            if (se - s < 6 + 3 * J.ncomp) return 0;
            if (J.w < 8 || J.h < 8 || J.w > 8192 || J.h > 8192) return 0;
            for (int i = 0; i < J.ncomp; i++) {
                J.c[i].id = s[6 + i * 3]; J.c[i].h = s[7 + i * 3] >> 4; J.c[i].v = s[7 + i * 3] & 15;
                J.c[i].tq = s[8 + i * 3] & 3;
                if (J.c[i].h < 1 || J.c[i].h > 2 || J.c[i].v < 1 || J.c[i].v > 2) return 0;
            }
            if (J.ncomp == 1) J.c[0].h = J.c[0].v = 1;      /* single-component scan: 1 block per MCU */
            break;
        case 0xC2: case 0xC3: case 0xC5: case 0xC6: case 0xC7:
        case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
            return 0;                                /* progressive / lossless / arithmetic */
        case 0xDD: J.restart = (s[0] << 8) | s[1]; break;
        case 0xDA: {                                 /* start of scan */
            int ns = s[0];
            if (!J.w || ns != J.ncomp) return 0;
            for (int i = 0; i < ns; i++) {
                int id = s[1 + i * 2], tt = s[2 + i * 2], k;
                for (k = 0; k < J.ncomp && J.c[k].id != id; k++) ;
                if (k == J.ncomp) return 0;
                J.c[k].td = (tt >> 4) & 3; J.c[k].ta = tt & 3;
                if (!J.dc[J.c[k].td].present || !J.ac[J.c[k].ta].present) return 0;
            }
            cover_ok = decode_scan();
            return cover_ok;
        }
        default: break;
        }
    }
    return 0;
}
