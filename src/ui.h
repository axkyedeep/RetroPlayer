/* Player HUD, track list and settings screens. Portable C. */
#ifndef UI_H
#define UI_H
#include "gfx.h"
#include "viz.h"

#define UI_LIST_ROWS 22
#define UI_SETTING_COUNT 12
#define UI_SETTING_CPU 10          /* index of the CPU speed item */

typedef struct {
    const char *title;
    const char *artist;
    int paused;
    int pos_ms, total_ms;          /* total_ms <= 0 means unknown */
    int track_no, track_cnt;
    int battery;                   /* percent, -1 unknown */
    int frame;                     /* free-running frame counter */
    int hud;                       /* 0 = visuals only */
    int show_help;                 /* controls hint line */
    const char *toast;             /* short message or NULL */
} UiInfo;

void ui_draw_player(const UiInfo *u, const Settings *s);
void ui_draw_list(const Settings *s, int count, int sel, int top, int playing,
                  const char *(*name_of)(int idx), const char *source);
void ui_draw_settings(const Settings *s, int sel);
/* dir = -1 / +1. Returns 1 if the value changed. */
int  ui_settings_change(Settings *s, int item, int dir);
void ui_draw_notice(const Settings *s, const char *heading, const char **lines, int n);

#endif
