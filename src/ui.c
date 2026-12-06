#include <stdio.h>
#include <string.h>
#include "ui.h"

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

        gfx_text(262, 257, "VOL", t->dim, 1);
        for (int i = 0; i < 10; i++)
            gfx_rect(286 + i * 7, 257, 5, 7, i * 10 < s->volume ? gfx_mix(t->c1, t->c3, i * 28) : gfx_mix(t->bg, t->dim, 120));
        if (s->shuffle) gfx_text(366, 257, "SHF", t->text, 1);
        const char *rp = s->repeat == 2 ? "REP1" : (s->repeat == 1 ? "REP" : "");
        gfx_text(396, 257, rp, t->text, 1);
        gfx_text(SCR_W - 10 - 6 * 3, 257, s->scanlines ? "CRT" : "", t->dim, 1);

        if (u->show_help && !u->toast) {
            const char *h1 = "X PLAY/PAUSE  L/R TRACK  LEFT/RIGHT SEEK  UP/DOWN VOLUME";
            const char *h2 = "SQ ANIMATION  TRI THEME  SEL SETTINGS  START LIST  O HIDE HUD";
            panel(t, 0, 180, SCR_W, 26, 200);
            gfx_text((SCR_W - gfx_text_w(h1, 1)) / 2, 183, h1, t->dim, 1);
            gfx_text((SCR_W - gfx_text_w(h2, 1)) / 2, 194, h2, t->dim, 1);
        }
    }
    if (u->toast && u->toast[0]) draw_toast(t, u->toast);
}

void ui_draw_list(const Settings *s, int count, int sel, int top, int playing,
                  const char *(*name_of)(int idx), const char *source)
{
    const Theme *t = &viz_themes[s->theme];
    char buf[200];
    panel(t, 0, 0, SCR_W, SCR_H, 215);
    gfx_rect(0, 0, SCR_W, 16, t->bg);
    snprintf(buf, sizeof buf, "TRACKS  %d/%d   %s", count ? sel + 1 : 0, count, source ? source : "");
    gfx_text(8, 4, buf, t->text, 1);
    gfx_hline(0, SCR_W - 1, 16, t->c2);
    for (int r = 0; r < UI_LIST_ROWS; r++) {
        int i = top + r;
        if (i >= count) break;
        int y = 20 + r * 10;
        uint32_t fg = t->c2;
        if (i == sel) { gfx_rect(4, y - 1, SCR_W - 8, 10, t->c2); fg = t->bg; }
        if (i == playing) gfx_text(8, y, ">", i == sel ? t->bg : t->c3, 1);
        snprintf(buf, sizeof buf, "%s", name_of(i));
        buf[72] = 0;
        gfx_text(20, y, buf, fg, 1);
    }
    gfx_hline(0, SCR_W - 1, 256, t->dim);
    const char *h = "X PLAY   UP/DOWN MOVE   LEFT/RIGHT PAGE   START/O BACK";
    gfx_text((SCR_W - gfx_text_w(h, 1)) / 2, 261, h, t->dim, 1);
}

static const char *const setting_labels[UI_SETTING_COUNT] = {
    "ANIMATION", "COLOUR THEME", "SENSITIVITY", "SPEED", "BARS", "SCANLINES",
    "AUTO-CYCLE", "SHUFFLE", "REPEAT", "CPU SPEED", "KEEP AWAKE"
};

static void setting_value(const Settings *s, int i, char *out, int n)
{
    switch (i) {
    case 0: snprintf(out, n, "%s", viz_anim_names[s->anim]); break;
    case 1: snprintf(out, n, "%s", viz_themes[s->theme].name); break;
    case 2: case 3: {
        int v = i == 2 ? s->sens : s->speed, max = i == 2 ? 10 : 9, k;
        for (k = 0; k < max; k++) out[k] = k < v ? '#' : '.';
        out[k] = 0;
        break; }
    case 4: snprintf(out, n, "%d", s->bars32 ? 32 : 16); break;
    case 5: snprintf(out, n, "%s", s->scanlines ? "ON" : "OFF"); break;
    case 6: snprintf(out, n, "%s", s->autocycle ? "ON" : "OFF"); break;
    case 7: snprintf(out, n, "%s", s->shuffle ? "ON" : "OFF"); break;
    case 8: snprintf(out, n, "%s", s->repeat == 2 ? "ONE" : (s->repeat ? "ALL" : "OFF")); break;
    case 9: snprintf(out, n, "%d MHZ", s->cpu333 ? 333 : 222); break;
    default: snprintf(out, n, "%s", s->keepawake ? "ON" : "OFF"); break;
    }
}

int ui_settings_change(Settings *s, int item, int dir)
{
    Settings old = *s;
    switch (item) {
    case 0: s->anim = (s->anim + dir + NUM_ANIMS) % NUM_ANIMS; break;
    case 1: s->theme = (s->theme + dir + NUM_THEMES) % NUM_THEMES; break;
    case 2: s->sens += dir; break;
    case 3: s->speed += dir; break;
    case 4: s->bars32 = !s->bars32; break;
    case 5: s->scanlines = !s->scanlines; break;
    case 6: s->autocycle = !s->autocycle; break;
    case 7: s->shuffle = !s->shuffle; break;
    case 8: s->repeat = (s->repeat + dir + 3) % 3; break;
    case 9: s->cpu333 = !s->cpu333; break;
    default: s->keepawake = !s->keepawake; break;
    }
    settings_clamp(s);
    return memcmp(&old, s, sizeof old) != 0;
}

void ui_draw_settings(const Settings *s, int sel)
{
    const Theme *t = &viz_themes[s->theme];
    char val[40], line[64];
    panel(t, 0, 0, SCR_W, SCR_H, 165);
    gfx_rect(0, 0, SCR_W, 22, t->bg);
    gfx_text(10, 4, "SETTINGS", t->c3, 2);
    gfx_hline(0, SCR_W - 1, 22, t->c2);
    for (int i = 0; i < UI_SETTING_COUNT; i++) {
        int y = 32 + i * 19;
        if (i == sel) gfx_rect(6, y - 3, SCR_W - 12, 18, t->bg);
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
