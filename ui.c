#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "eq.h"

/* ---------------- small helpers ---------------- */

/* shorten a text with "..." so that it fits in maxw pixels */
static void fit(char *out, int outsz, const char *s, int maxw, int font)
{
    snprintf(out, outsz, "%s", s);
    if (gfx_text_w(out, font) <= maxw) return;
    for (int n = (int)strlen(s); n > 0; n--) {
        snprintf(out, outsz, "%.*s...", n, s);
        if (gfx_text_w(out, font) <= maxw) return;
    }
}

/* text that is too long scrolls sideways (with a pause before each round); age = frames */
static void scroll_line(int x, int y, const char *s, uint32_t c, int font, int maxw, int age)
{
    int w = gfx_text_w(s, font);
    if (w <= maxw) { gfx_text(x, y, s, c, font); return; }
    const int gap = 56, pause = 45, period = w + gap;
    int ph = age % (period + pause), dx = ph < pause ? 0 : ph - pause;
    gfx_text_clip(x - dx, y, s, c, font, x - 10, x + maxw + 10);
    gfx_text_clip(x - dx + period, y, s, c, font, x - 10, x + maxw + 10);
}

static void fmt_time(char *out, int ms)
{
    if (ms < 0) ms = 0;
    snprintf(out, 16, "%d:%02d", ms / 60000, (ms / 1000) % 60);
}

static uint32_t body_col(const Theme *t) { return gfx_mix(t->dim, t->text, 170); }

/* small rounded label; returns the x where it ends */
static int pill(const Theme *t, int x, int y, const char *s, uint32_t fg, uint32_t fill_a, uint32_t fill_b, int alpha)
{
    int w = gfx_text_w(s, FONT_S) + 16;
    gfx_rrect(x, y, w, 17, 8, fill_a, fill_b, alpha);
    gfx_text(x + 8, y + 1, s, fg, FONT_S);
    (void)t;
    return x + w;
}

static void chevron(float x, float y, int dir, uint32_t c)
{
    float a = dir < 0 ? 4.0f : 0.0f, b = dir < 0 ? 0.0f : 4.0f;
    gfx_line_aa(x + a, y, x + b, y + 4.0f, 1.6f, c, 256);
    gfx_line_aa(x + b, y + 4.0f, x + a, y + 8.0f, 1.6f, c, 256);
}

/* PSP button symbol in a small disc: 0 cross, 1 circle, 2 triangle, 3 square */
static void button_icon(const Theme *t, float cx, float cy, int kind)
{
    uint32_t c = t->text;
    gfx_circle(cx, cy, 7.0f, c, 36);
    switch (kind) {
    case 0:
        gfx_line_aa(cx - 2.8f, cy - 2.8f, cx + 2.8f, cy + 2.8f, 1.5f, c, 240);
        gfx_line_aa(cx - 2.8f, cy + 2.8f, cx + 2.8f, cy - 2.8f, 1.5f, c, 240);
        break;
    case 1: gfx_ring(cx, cy, 3.2f, 1.5f, c, 240); break;
    case 2:
        gfx_line_aa(cx, cy - 3.4f, cx - 3.4f, cy + 2.6f, 1.4f, c, 240);
        gfx_line_aa(cx - 3.4f, cy + 2.6f, cx + 3.4f, cy + 2.6f, 1.4f, c, 240);
        gfx_line_aa(cx + 3.4f, cy + 2.6f, cx, cy - 3.4f, 1.4f, c, 240);
        break;
    default:
        gfx_line_aa(cx - 3.0f, cy - 3.0f, cx + 3.0f, cy - 3.0f, 1.4f, c, 240);
        gfx_line_aa(cx + 3.0f, cy - 3.0f, cx + 3.0f, cy + 3.0f, 1.4f, c, 240);
        gfx_line_aa(cx + 3.0f, cy + 3.0f, cx - 3.0f, cy + 3.0f, 1.4f, c, 240);
        gfx_line_aa(cx - 3.0f, cy + 3.0f, cx - 3.0f, cy - 3.0f, 1.4f, c, 240);
        break;
    }
}

typedef struct { int kind; const char *label; } Hint;      /* kind -1: text only */

/* a centred row of button hints */
static void hint_row(const Theme *t, int y, const Hint *h, int n)
{
    int total = 0;
    for (int i = 0; i < n; i++) total += (h[i].kind >= 0 ? 20 : 0) + gfx_text_w(h[i].label, FONT_S) + (i + 1 < n ? 16 : 0);
    int x = (SCR_W - total) / 2;
    for (int i = 0; i < n; i++) {
        if (h[i].kind >= 0) { button_icon(t, x + 7.0f, y + 7.5f, h[i].kind); x += 20; }
        gfx_text(x, y, h[i].label, t->dim, FONT_S);
        x += gfx_text_w(h[i].label, FONT_S) + 16;
    }
}

static void toast_pill(const Theme *t, const char *msg)
{
    int w = gfx_text_w(msg, FONT_M) + 44, x = (SCR_W - w) / 2, y = 140;
    gfx_rrect(x - 1, y - 1, w + 2, 36, 18, t->c1, t->c3, 220);
    gfx_rrect(x, y, w, 34, 17, t->bg, t->bg, 245);
    gfx_text(x + 22, y + 8, msg, t->text, FONT_M);
}

/* ---------------- player ---------------- */

void ui_draw_player(const UiInfo *u, const Settings *s)
{
    const Theme *t = &viz_themes[s->theme];
    char buf[160], a[16], b[16];

    if (u->hud) {
        for (int y = 0; y < 34; y++) gfx_blend_rect(0, y, SCR_W, 1, t->bg, 190 - y * 190 / 34);   /* soft top shade */
        int x = pill(t, 12, 7, viz_anim_names[s->anim], t->text, t->text, t->text, 30);
        pill(t, x + 6, 7, t->name, t->text, t->text, t->text, 30);
        if (u->battery >= 0) {
            int pct = u->battery > 100 ? 100 : u->battery;
            snprintf(buf, sizeof buf, "%d%%", pct);
            int bx = SCR_W - 14 - 26;
            uint32_t bc = pct <= 15 ? RGB(240, 90, 80) : t->text;
            gfx_rrect(bx, 10, 22, 11, 3, bc, bc, 70);
            gfx_rrect(bx + 2, 12, 18 * pct / 100 > 2 ? 18 * pct / 100 : 2, 7, 2, bc, bc, 256);
            gfx_rect(bx + 22, 13, 2, 5, gfx_mix(t->bg, bc, 150));
            gfx_text(bx - 6 - gfx_text_w(buf, FONT_S), 8, buf, t->text, FONT_S);
        }

        /* bottom card: title, artist, and one line with the progress bar */
        const int cx = 12, cy = 194, cw = 456, ch = 70, ix = 28, iw = 424;
        gfx_rrect(cx, cy, cw, ch, 14, t->bg, t->bg, 224);

        const int icx = ix + iw - 9;                                   /* play / pause mark at the right of the title */
        if (u->paused) { gfx_rrect(icx, cy + 12, 3, 10, 1, t->c3, t->c3, 256); gfx_rrect(icx + 6, cy + 12, 3, 10, 1, t->c3, t->c3, 256); }
        else gfx_play_icon(icx, cy + 12, 10, t->c3);
        scroll_line(ix, cy + 9, u->title ? u->title : "", t->text, FONT_M, iw - 26, u->frame);

        /* only what is switched on: shuffle, repeat, sound preset */
        buf[0] = 0;
        if (s->shuffle) strcat(buf, "Shuffle");
        if (s->repeat) { if (buf[0]) strcat(buf, ", "); strcat(buf, s->repeat == 2 ? "Repeat one" : "Repeat"); }
        if (s->eq > 0 && s->eq < EQ_PRESETS) { if (buf[0]) strcat(buf, ", "); strcat(buf, eq_names[s->eq]); }
        int mw = buf[0] ? gfx_text_w(buf, FONT_S) : 0;
        if (mw) gfx_text(ix + iw - mw, cy + 29, buf, t->dim, FONT_S);
        scroll_line(ix, cy + 28, u->artist ? u->artist : "", t->dim, FONT_S, iw - mw - (mw ? 16 : 0), u->frame);

        /* time, progress bar, time left */
        const int ry = cy + 46, bx0 = ix + 38, bw = iw - 38 - 50, by = ry + 5;
        fmt_time(a, u->pos_ms);
        gfx_text(ix, ry, a, t->text, FONT_S);
        if (u->total_ms > 0) { fmt_time(b, u->total_ms); snprintf(buf, sizeof buf, "~%s", b); }
        else snprintf(buf, sizeof buf, "--:--");
        gfx_text(ix + iw - gfx_text_w(buf, FONT_S), ry, buf, t->dim, FONT_S);
        gfx_rrect(bx0, by, bw, 3, 1, t->text, t->text, 40);
        int fw;
        if (u->total_ms > 0) {
            fw = (int)((long long)u->pos_ms * bw / u->total_ms);
            if (fw > bw) fw = bw;
        } else {
            fw = (u->pos_ms / 1000) % bw / 8;                          /* unknown length: a little crawl */
        }
        if (fw < 3) fw = 3;
        gfx_rrect(bx0, by, fw, 3, 1, t->c1, gfx_mix(t->c1, t->c3, fw * 256 / bw + 30), 256);
        float kx = (float)(bx0 + fw);
        if (kx < bx0 + 4) kx = bx0 + 4;
        gfx_circle(kx, by + 1.5f, 7.0f, t->c2, 46);
        gfx_circle(kx, by + 1.5f, 4.0f, t->text, 256);

        if (u->show_help && !u->toast) {
            static const char *const h[3] = {
                "X Play/Pause    L / R Track    Left / Right Seek    Volume: PSP keys",
                "Down Sound    Square Animation    Triangle Theme    Up Stats    O Hide HUD",
                "Start Library    Select Settings" };
            gfx_rrect(24, 120, 432, 56, 14, t->bg, t->bg, 222);
            for (int i = 0; i < 3; i++) gfx_text((SCR_W - gfx_text_w(h[i], FONT_S)) / 2, 126 + i * 16, h[i], i == 2 ? t->text : t->dim, FONT_S);
        }
    }
    if (u->toast && u->toast[0]) toast_pill(t, u->toast);
}

/* ---------------- library ---------------- */

void ui_draw_list(const Settings *s, int count, int sel, int top, int playing,
                  const char *(*name_of)(int idx), int frame, int sel_age)
{
    const Theme *t = &viz_themes[s->theme];
    char buf[200], row[200];
    const int y0 = 48, rh = 24, textx = 54, maxw = SCR_W - textx - 26;

    gfx_blend_rect(0, 0, SCR_W, SCR_H, t->bg, 238);

    gfx_text(20, 5, "Library", t->text, FONT_XL);
    gfx_rrect(22, 39, 34, 3, 1, t->c1, t->c3, 256);
    snprintf(buf, sizeof buf, "%d / %d", count ? sel + 1 : 0, count);
    gfx_text(SCR_W - 22 - gfx_text_w(buf, FONT_M), 16, buf, t->dim, FONT_M);

    for (int r = 0; r < UI_LIST_ROWS; r++) {
        int i = top + r;
        if (i >= count) break;
        int y = y0 + r * rh, isel = i == sel, iplay = i == playing;
        if (isel) {
            gfx_rrect(10, y, SCR_W - 34, rh - 2, 9, t->c1, t->c2, 84);
            gfx_rrect(15, y + 5, 3, rh - 12, 1, t->c3, t->c3, 256);
        }
        if (iplay) {                                             /* three bars bobbing at different speeds */
            for (int k = 0; k < 3; k++) {
                int per = 10 + k * 4, ph = (frame + k * 7) % per, tri = ph < per / 2 ? ph : per - ph;
                int hh = 3 + tri * 9 / (per / 2);
                gfx_rrect(26 + k * 5, y + 17 - hh, 3, hh, 1, t->c3, t->c3, 256);
            }
        }
        uint32_t fg = isel ? t->text : (iplay ? t->c3 : body_col(t));
        snprintf(buf, sizeof buf, "%s", name_of(i));
        if (isel) scroll_line(textx, y + 2, buf, fg, FONT_M, maxw, sel_age);
        else { fit(row, sizeof row, buf, maxw, FONT_M); gfx_text(textx, y + 2, row, fg, FONT_M); }
    }

    if (count > UI_LIST_ROWS) {                                  /* scroll bar */
        int ty = y0, th = UI_LIST_ROWS * rh - 2;
        int bh = th * UI_LIST_ROWS / count;
        if (bh < 16) bh = 16;
        int by = ty + (th - bh) * top / (count - UI_LIST_ROWS);
        gfx_rrect(SCR_W - 16, ty, 4, th, 2, t->text, t->text, 30);
        gfx_rrect(SCR_W - 16, by, 4, bh, 2, t->c2, t->c3, 256);
    }

    static const Hint hints[] = { { 0, "Play" }, { 2, "Now playing" }, { -1, "Left / Right  Page" }, { 1, "Back" } };
    hint_row(t, 250, hints, 4);
}

/* ---------------- settings ---------------- */

static const char *const setting_labels[UI_SETTING_COUNT] = {
    "Animation", "Colour theme", "Sound", "Cover art", "Sensitivity", "Speed", "Bars", "Glow",
    "Auto-cycle", "Shuffle", "Repeat", "CPU speed", "Keep awake"
};

/* what kind of control an item is: 0 text, 1 on/off switch, 2 slider */
static int setting_kind(int i)
{
    if (i == UI_SET_SENS || i == UI_SET_SPEED) return 2;
    if (i == UI_SET_GLOW || i == UI_SET_AUTO || i == UI_SET_SHUF || i == UI_SET_AWAKE) return 1;
    return 0;
}

/* current value as text (switches and sliders return their number / state) */
static int setting_value(const Settings *s, int i, char *out, int n)
{
    switch (i) {
    case UI_SET_ANIM:  snprintf(out, n, "%s", viz_anim_names[s->anim]); return 0;
    case UI_SET_THEME: snprintf(out, n, "%s", viz_themes[s->theme].name); return 0;
    case UI_SET_SOUND: snprintf(out, n, "%s", eq_names[s->eq]); return 0;
    case UI_SET_COVER: snprintf(out, n, "%s", s->cover == 2 ? "Themed" : (s->cover ? "Colour" : "Off")); return 0;
    case UI_SET_SENS:  snprintf(out, n, "%d", s->sens); return s->sens;
    case UI_SET_SPEED: snprintf(out, n, "%d", s->speed); return s->speed;
    case UI_SET_BARS:  snprintf(out, n, "%d", s->bars32 ? 32 : 16); return 0;
    case UI_SET_GLOW:  snprintf(out, n, "%s", s->glow ? "On" : "Off"); return s->glow;
    case UI_SET_AUTO:  snprintf(out, n, "%s", s->autocycle ? "On" : "Off"); return s->autocycle;
    case UI_SET_SHUF:  snprintf(out, n, "%s", s->shuffle ? "On" : "Off"); return s->shuffle;
    case UI_SET_REP:   snprintf(out, n, "%s", s->repeat == 2 ? "One song" : (s->repeat ? "All" : "Off")); return 0;
    case UI_SET_CPU:   snprintf(out, n, "%d MHz", s->cpu333 ? 333 : 222); return 0;
    default:           snprintf(out, n, "%s", s->keepawake ? "On" : "Off"); return s->keepawake;
    }
}

int ui_settings_change(Settings *s, int item, int dir)
{
    Settings old = *s;
    switch (item) {
    case UI_SET_ANIM:  s->anim = (s->anim + dir + NUM_ANIMS) % NUM_ANIMS; break;
    case UI_SET_THEME: s->theme = (s->theme + dir + NUM_THEMES) % NUM_THEMES; break;
    case UI_SET_SOUND: s->eq = (s->eq + dir + EQ_PRESETS) % EQ_PRESETS; break;
    case UI_SET_COVER: s->cover = (s->cover + dir + 3) % 3; break;
    case UI_SET_SENS:  s->sens += dir; break;
    case UI_SET_SPEED: s->speed += dir; break;
    case UI_SET_BARS:  s->bars32 = !s->bars32; break;
    case UI_SET_GLOW:  s->glow = !s->glow; break;
    case UI_SET_AUTO:  s->autocycle = !s->autocycle; break;
    case UI_SET_SHUF:  s->shuffle = !s->shuffle; break;
    case UI_SET_REP:   s->repeat = (s->repeat + dir + 3) % 3; break;
    case UI_SET_CPU:   s->cpu333 = !s->cpu333; break;
    default:           s->keepawake = !s->keepawake; break;
    }
    settings_clamp(s);
    return memcmp(&old, s, sizeof old) != 0;
}

void ui_draw_settings(const Settings *s, int sel)
{
    const Theme *t = &viz_themes[s->theme];
    char val[40];
    const int y0 = 42, rh = 16, vx = 268;

    gfx_blend_rect(0, 0, SCR_W, SCR_H, t->bg, 238);
    gfx_text(20, 2, "Settings", t->text, FONT_XL);
    gfx_rrect(22, 36, 34, 3, 1, t->c1, t->c3, 256);

    for (int i = 0; i < UI_SETTING_COUNT; i++) {
        int y = y0 + i * rh, isel = i == sel;
        if (isel) gfx_rrect(10, y, SCR_W - 20, rh - 1, 7, t->c1, t->c2, 84);
        gfx_text(24, y - 2, setting_labels[i], isel ? t->text : body_col(t), FONT_M);
        int v = setting_value(s, i, val, sizeof val), kind = setting_kind(i);
        uint32_t vc = isel ? t->c3 : t->dim;
        if (kind == 1) {                                         /* on / off switch */
            gfx_rrect(vx, y + 2, 28, 11, 5, v ? t->c1 : t->text, v ? t->c3 : t->text, v ? 256 : 50);
            gfx_circle(vx + (v ? 22.0f : 6.0f), y + 7.5f, 4.0f, v ? t->text : t->dim, 256);
        } else if (kind == 2) {                                  /* slider */
            int max = i == UI_SET_SENS ? 10 : 9, fw = 100 * v / max;
            gfx_rrect(vx, y + 6, 100, 4, 2, t->text, t->text, 44);
            gfx_rrect(vx, y + 6, fw, 4, 2, t->c1, t->c3, 256);
            gfx_circle(vx + (float)fw, y + 8.0f, 4.0f, t->text, 256);
            gfx_text(vx + 112, y - 2, val, vc, FONT_M);
        } else {
            gfx_text(vx, y - 2, val, vc, FONT_M);
            if (isel) {
                chevron((float)(vx - 14), y + 4.0f, -1, t->c3);
                chevron((float)(vx + gfx_text_w(val, FONT_M) + 10), y + 4.0f, 1, t->c3);
            }
        }
    }
    static const Hint hints[] = { { -1, "Up / Down  Select" }, { -1, "Left / Right  Change" }, { 1, "Back" } };
    hint_row(t, 254, hints, 3);
}

/* ---------------- message card ---------------- */

void ui_draw_notice(const Settings *s, const char *heading, const char **lines, int n)
{
    const Theme *t = &viz_themes[s->theme];
    int h = 52 + n * 19, y = (SCR_H - h) / 2, x = 30, w = SCR_W - 60;
    gfx_blend_rect(0, 0, SCR_W, SCR_H, t->bg, 150);
    gfx_rrect(x - 1, y - 1, w + 2, h + 2, 19, t->c1, t->c3, 200);
    gfx_rrect(x, y, w, h, 18, t->bg, t->bg, 252);
    gfx_text((SCR_W - gfx_text_w(heading, FONT_L)) / 2, y + 14, heading, t->text, FONT_L);
    for (int i = 0; i < n; i++)
        gfx_text((SCR_W - gfx_text_w(lines[i], FONT_M)) / 2, y + 46 + i * 19, lines[i], t->dim, FONT_M);
}
