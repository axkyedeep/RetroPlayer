#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "eq.h"

static void marquee(char *out, int outsz, const char *s, int maxc, int frame)
{
    int len = (int)strlen(s);
    if (maxc >= outsz) maxc = outsz - 1;
    if (len <= maxc) { snprintf(out, outsz, "%s", s); return; }
    char dbl[512];
    snprintf(dbl, sizeof dbl, "%s   %s", s, s);
    int off = (frame / 5) % (len + 3);
    snprintf(out, maxc + 1, "%s", dbl + off);
}

static void fmt_time(char *out, int ms)
{
    if (ms < 0) ms = 0;
    snprintf(out, 16, "%02d:%02d", ms / 60000, (ms / 1000) % 60);
}

static void panel(const Theme *t, int x, int y, int w, int h, int alpha)
{
    gfx_blend_rect(x, y, w, h, t->bg, alpha);
}

static void draw_toast(const Theme *t, const char *msg)
{
    int w = gfx_text_w(msg, 2) + 20, x = (SCR_W - w) / 2, y = 170;
    gfx_rect(x - 1, y - 1, w + 2, 30, t->c2);
    gfx_rect(x, y, w, 28, t->bg);
    gfx_text(x + 10, y + 6, msg, t->text, 2);
}

void ui_draw_player(const UiInfo *u, const Settings *s)
{
    const Theme *t = &viz_themes[s->theme];
    char buf[160], a[16], b[16];

    if (u->hud) {
        panel(t, 0, 0, SCR_W, 18, 190);
        gfx_text(8, 5, "RETRO PLAYER", t->text, 1);
        snprintf(buf, sizeof buf, "%s / %s", viz_anim_names[s->anim], t->name);
        gfx_text(130, 5, buf, t->dim, 1);
        if (u->battery >= 0) {
            snprintf(buf, sizeof buf, "BAT %d%%", u->battery);
            gfx_text(SCR_W - 8 - gfx_text_w(buf, 1), 5, buf, t->text, 1);
        }

        panel(t, 0, 208, SCR_W, 64, 205);
        gfx_hline(0, SCR_W - 1, 208, t->c2);
        marquee(buf, sizeof buf, u->title ? u->title : "", 38, u->frame);
        gfx_text(10, 214, buf, t->c3, 2);
        marquee(buf, sizeof buf, u->artist ? u->artist : "", 56, u->frame);
        gfx_text(10, 233, buf, t->dim, 1);
        snprintf(buf, sizeof buf, "%d/%d", u->track_no, u->track_cnt);
        gfx_text(SCR_W - 10 - gfx_text_w(buf, 1), 233, buf, t->text, 1);

        /* segmented progress bar */
        const int nseg = 57;
        int lit = 0;
        if (u->total_ms > 0) {
            lit = (int)((long long)u->pos_ms * nseg / u->total_ms);
            if (lit > nseg) lit = nseg;
        } else {
            lit = (u->pos_ms / 1000) % nseg;       /* unknown length: crawl */
        }
        for (int i = 0; i < nseg; i++)
            gfx_rect(10 + i * 8, 245, 6, 6, i < lit ? gfx_mix(t->c1, t->c3, i * 256 / nseg) : gfx_mix(t->bg, t->dim, 120));

        fmt_time(a, u->pos_ms);
        if (u->total_ms > 0) { fmt_time(b, u->total_ms); snprintf(buf, sizeof buf, "%s / ~%s", a, b); }
        else snprintf(buf, sizeof buf, "%s", a);
        gfx_text(10, 257, buf, t->text, 1);

        const char *st = u->paused ? "PAUSE" : "PLAY";
        int sx = 175;
        if (u->paused) { gfx_rect(sx, 257, 3, 7, t->c3); gfx_rect(sx + 5, 257, 3, 7, t->c3); }
        else for (int i = 0; i < 4; i++) gfx_rect(sx + i * 2, 257 + i, 2, 7 - 2 * i, t->c3);
        gfx_text(sx + 14, 257, st, t->text, 1);

        if (s->shuffle) gfx_text(270, 257, "SHF", t->text, 1);
        const char *rp = s->repeat == 2 ? "REP1" : (s->repeat == 1 ? "REP" : "");
        gfx_text(306, 257, rp, t->text, 1);
        gfx_text(SCR_W - 10 - 6 * 3, 257, s->scanlines ? "CRT" : "", t->dim, 1);
        if (s->eq > 0 && s->eq < EQ_PRESETS) {                 /* active sound preset */
            snprintf(buf, sizeof buf, "EQ %s", eq_names[s->eq]);
            gfx_text(344, 257, buf, t->c3, 1);
        }

        if (u->show_help && !u->toast) {
            const char *h1 = "X PLAY/PAUSE  L/R TRACK  LEFT/RIGHT SEEK  VOLUME: PSP KEYS";
            const char *h2 = "DOWN SOUND  SQ ANIMATION  TRI THEME  UP STATS  O HIDE HUD";
            const char *h3 = "START LIBRARY  SELECT SETTINGS";
            panel(t, 0, 168, SCR_W, 38, 200);
            gfx_text((SCR_W - gfx_text_w(h1, 1)) / 2, 171, h1, t->dim, 1);
            gfx_text((SCR_W - gfx_text_w(h2, 1)) / 2, 182, h2, t->dim, 1);
            gfx_text((SCR_W - gfx_text_w(h3, 1)) / 2, 193, h3, t->dim, 1);
        }
    }
    if (u->toast && u->toast[0]) draw_toast(t, u->toast);
}

/* long song names: crop with ".." */
static void crop(char *out, int outsz, const char *s, int maxc)
{
    int len = (int)strlen(s);
    if (maxc >= outsz) maxc = outsz - 1;
    if (len <= maxc) { snprintf(out, outsz, "%s", s); return; }
    memcpy(out, s, (size_t)maxc - 2);
    out[maxc - 2] = '.'; out[maxc - 1] = '.'; out[maxc] = 0;
}

/* the selected song scrolls sideways if it does not fit (after a short pause) */
static void scroll_text(char *out, int outsz, const char *s, int maxc, int age)
{
    int len = (int)strlen(s);
    if (maxc >= outsz) maxc = outsz - 1;
    if (len <= maxc) { snprintf(out, outsz, "%s", s); return; }
    char dbl[400];
    snprintf(dbl, sizeof dbl, "%s    %s", s, s);
    int off = age > 24 ? ((age - 24) / 4) % (len + 4) : 0;
    snprintf(out, maxc + 1, "%s", dbl + off);
}

void ui_draw_list(const Settings *s, int count, int sel, int top, int playing,
                  const char *(*name_of)(int idx), int frame, int sel_age)
{
    const Theme *t = &viz_themes[s->theme];
    char buf[200], row[64];
    const int y0 = 38, rh = 26, textx = 66, maxc = 31;

    panel(t, 0, 0, SCR_W, SCR_H, 232);

    /* header */
    gfx_rect(0, 0, SCR_W, 31, t->bg);
    gfx_text(12, 9, "LIBRARY", t->c3, 2);
    snprintf(buf, sizeof buf, "%d / %d", count ? sel + 1 : 0, count);
    gfx_text(SCR_W - 14 - gfx_text_w(buf, 2), 9, buf, t->text, 2);
    gfx_hline(0, SCR_W - 1, 31, t->c2);
    gfx_hline(0, SCR_W - 1, 32, gfx_mix(t->bg, t->c1, 200));

    /* songs: only the name */
    for (int r = 0; r < UI_LIST_ROWS; r++) {
        int i = top + r;
        if (i >= count) break;
        int y = y0 + r * rh, isel = i == sel, iplay = i == playing;
        uint32_t fg = isel ? t->bg : (iplay ? t->c3 : t->text);
        if (isel) {
            gfx_rect(8, y, SCR_W - 28, rh - 2, t->c2);
            gfx_rect(8, y, 4, rh - 2, t->c3);
        } else {
            gfx_hline(16, SCR_W - 22, y + rh - 2, gfx_mix(t->bg, t->dim, 80));
        }
        snprintf(buf, sizeof buf, "%d", i + 1);                  /* song number */
        gfx_text(44 - gfx_text_w(buf, 1), y + 8, buf, isel ? t->bg : t->dim, 1);
        if (iplay) {                                             /* little level meter on the playing song */
            for (int k = 0; k < 3; k++) {
                int per = 10 + k * 4, ph = (frame + k * 7) % per, tri = ph < per / 2 ? ph : per - ph;
                int hh = 3 + tri * 11 / (per / 2);                /* three bars bobbing at different speeds */
                gfx_rect(50 + k * 4, y + 19 - hh, 3, hh, isel ? t->bg : t->c3);
            }
        }
        snprintf(buf, sizeof buf, "%s", name_of(i));
        if (isel) scroll_text(row, sizeof row, buf, maxc, sel_age);
        else crop(row, sizeof row, buf, maxc);
        gfx_text(textx, y + 5, row, fg, 2);
    }

    /* scroll bar */
    if (count > UI_LIST_ROWS) {
        int ty = y0, th = UI_LIST_ROWS * rh - 2;
        int bh = th * UI_LIST_ROWS / count;
        if (bh < 14) bh = 14;
        int by = ty + (th - bh) * top / (count - UI_LIST_ROWS);
        gfx_rect(SCR_W - 14, ty, 4, th, gfx_mix(t->bg, t->dim, 110));
        gfx_rect(SCR_W - 14, by, 4, bh, t->c3);
    }

    /* footer */
    gfx_hline(0, SCR_W - 1, 252, t->c1);
    const char *h = "X PLAY   TRI JUMP TO PLAYING   LEFT/RIGHT PAGE   O BACK";
    gfx_text((SCR_W - gfx_text_w(h, 1)) / 2, 259, h, t->dim, 1);
}

static const char *const setting_labels[UI_SETTING_COUNT] = {
    "ANIMATION", "COLOUR THEME", "SOUND", "COVER ART", "SENSITIVITY", "SPEED", "BARS", "SCANLINES",
    "AUTO-CYCLE", "SHUFFLE", "REPEAT", "CPU SPEED", "KEEP AWAKE"
};

static void setting_value(const Settings *s, int i, char *out, int n)
{
    switch (i) {
    case UI_SET_ANIM:  snprintf(out, n, "%s", viz_anim_names[s->anim]); break;
    case UI_SET_THEME: snprintf(out, n, "%s", viz_themes[s->theme].name); break;
    case UI_SET_SOUND: snprintf(out, n, "%s", eq_names[s->eq]); break;
    case UI_SET_COVER: snprintf(out, n, "%s", s->cover == 2 ? "THEMED" : (s->cover ? "COLOUR" : "OFF")); break;
    case UI_SET_SENS: case UI_SET_SPEED: {
        int v = i == UI_SET_SENS ? s->sens : s->speed, max = i == UI_SET_SENS ? 10 : 9, k;
        for (k = 0; k < max; k++) out[k] = k < v ? '#' : '.';
        out[k] = 0;
        break; }
    case UI_SET_BARS: snprintf(out, n, "%d", s->bars32 ? 32 : 16); break;
    case UI_SET_SCAN: snprintf(out, n, "%s", s->scanlines ? "ON" : "OFF"); break;
    case UI_SET_AUTO: snprintf(out, n, "%s", s->autocycle ? "ON" : "OFF"); break;
    case UI_SET_SHUF: snprintf(out, n, "%s", s->shuffle ? "ON" : "OFF"); break;
    case UI_SET_REP:  snprintf(out, n, "%s", s->repeat == 2 ? "ONE" : (s->repeat ? "ALL" : "OFF")); break;
    case UI_SET_CPU:  snprintf(out, n, "%d MHZ", s->cpu333 ? 333 : 222); break;
    default:          snprintf(out, n, "%s", s->keepawake ? "ON" : "OFF"); break;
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
    case UI_SET_SCAN:  s->scanlines = !s->scanlines; break;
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
    char val[40], line[64];
    panel(t, 0, 0, SCR_W, SCR_H, 195);
    gfx_rect(0, 0, SCR_W, 22, t->bg);
    gfx_text(10, 4, "SETTINGS", t->c3, 2);
    gfx_hline(0, SCR_W - 1, 22, t->c2);
    for (int i = 0; i < UI_SETTING_COUNT; i++) {
        int y = 27 + i * 17;
        if (i == sel) gfx_rect(6, y - 2, SCR_W - 12, 17, t->bg);
        gfx_text(14, y, setting_labels[i], i == sel ? t->c3 : t->c2, 2);
        setting_value(s, i, val, sizeof val);
        snprintf(line, sizeof line, i == sel ? "< %s >" : "  %s  ", val);
        gfx_text(252, y, line, i == sel ? t->text : t->dim, 2);
    }
    const char *h = "UP/DOWN SELECT   LEFT/RIGHT CHANGE   X/O/SELECT BACK";
    gfx_text((SCR_W - gfx_text_w(h, 1)) / 2, 260, h, t->text, 1);
}

void ui_draw_notice(const Settings *s, const char *heading, const char **lines, int n)
{
    const Theme *t = &viz_themes[s->theme];
    int h = 40 + n * 12, y = (SCR_H - h) / 2;
    panel(t, 0, 0, SCR_W, SCR_H, 150);
    gfx_rect(30, y - 1, SCR_W - 60, h + 2, t->c2);
    gfx_rect(31, y, SCR_W - 62, h, t->bg);
    gfx_text((SCR_W - gfx_text_w(heading, 2)) / 2, y + 8, heading, t->c3, 2);
    for (int i = 0; i < n; i++)
        gfx_text((SCR_W - gfx_text_w(lines[i], 1)) / 2, y + 32 + i * 12, lines[i], t->text, 1);
}
