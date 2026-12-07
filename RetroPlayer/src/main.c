/* Retro Player - MP3 player with a retro visualiser for PSP (tested design target: PSP Go + custom firmware).
 * MP3 is decoded by the PSP's own hardware decoder (sceMp3). */
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspge.h>
#include <pspaudio.h>
#include <pspmp3.h>
#include <psputility.h>
#include <psppower.h>
#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "gfx.h"
#include "viz.h"
#include "ui.h"
#include "cover.h"
#include "meta.h"

PSP_MODULE_INFO("RetroPlayer", PSP_MODULE_USER, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);

#define MAX_TRACKS   2500
#define PATH_LEN     200
#define MP3_BUF      (32 * 1024)          /* compressed data the decoder keeps ready */
#define PCM_BUF      (16 * 1024)
#define RING_N       4096                 /* newest samples, for the visualiser */
#define NBLK         16                   /* decoded blocks waiting for the speaker (~0.4 s) */
#define PREBUF       6                    /* blocks to collect before (re)starting sound */
#define BLK_FRAMES   1152                 /* stereo frames per MP3 block */

/* ---------------- globals ---------------- */

static volatile int g_running = 1;
static Settings g_set;
static char g_dir[256];                       /* folder of EBOOT.PBP, for settings.cfg */

static char g_paths[MAX_TRACKS][PATH_LEN];
static int  g_ntracks;
static char g_source[48];
static int  g_cur = -1;

static Meta g_meta;

typedef struct {
    volatile int stop, paused, seek_s;
    volatile int dec_done, info_ready, fin_dec, fin_out;
    volatile int result, err_stage, err_code;     /* result: 0 stopped, 1 finished, 2 error */
    volatile int pos_ms, total_ms, rate, spf;
    SceUID th_dec, th_out;
    int start;
    char path[PATH_LEN];
} Player;
static Player g_pl = { .th_dec = -1, .th_out = -1 };

static unsigned char g_mp3buf[MP3_BUF + 2048] __attribute__((aligned(64)));
static short g_pcm[PCM_BUF / 2] __attribute__((aligned(64)));
static short g_blk[NBLK][BLK_FRAMES * 2] __attribute__((aligned(64)));   /* decoded audio ring */
static int g_blk_n[NBLK];
static long long g_blk_pos[NBLK];
static volatile int g_wr, g_rd;                   /* ring write / read counters */
static int g_src_rate, g_src_spf;                 /* audio channel we currently hold (0 = none) */
static short g_ring[RING_N];
static volatile int g_ring_pos;

static uint32_t g_fb[BUF_STRIDE * SCR_H] __attribute__((aligned(64)));
static void *g_disp[2];
static int g_back;

/* ---------------- exit callback ---------------- */

static int exit_callback(int a1, int a2, void *c) { (void)a1; (void)a2; (void)c; g_running = 0; return 0; }

static int callback_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int cb = sceKernelCreateCallback("exit_cb", exit_callback, NULL);
    sceKernelRegisterExitCallback(cb);
    sceKernelSleepThreadCB();
    return 0;
}

static void setup_callbacks(void)
{
    int t = sceKernelCreateThread("cb_thread", callback_thread, 0x11, 0xFA0, PSP_THREAD_ATTR_USER, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

/* ---------------- settings file ---------------- */

static void settings_load(void)
{
    char p[300];
    Settings t;
    settings_defaults(&g_set);
    if (!g_dir[0]) return;
    snprintf(p, sizeof p, "%ssettings.cfg", g_dir);
    SceUID fd = sceIoOpen(p, PSP_O_RDONLY, 0777);
    if (fd < 0) return;
    if (sceIoRead(fd, &t, sizeof t) == (int)sizeof t && t.magic == g_set.magic) {
        g_set = t;
        settings_clamp(&g_set);
    }
    sceIoClose(fd);
}

static void settings_save(void)
{
    char p[300];
    if (!g_dir[0]) return;
    snprintf(p, sizeof p, "%ssettings.cfg", g_dir);
    SceUID fd = sceIoOpen(p, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) return;
    sceIoWrite(fd, &g_set, sizeof g_set);
    sceIoClose(fd);
}

static void apply_settings(void)
{
    if (g_set.cpu333) scePowerSetClockFrequency(333, 333, 166);
    else              scePowerSetClockFrequency(222, 222, 111);
}

/* ---------------- finding music ---------------- */

static const char *const k_roots[] = {
    "ms0:/MUSIC", "ms0:/PSP/MUSIC", "ms0:/", "ef0:/MUSIC", "ef0:/PSP/MUSIC", NULL
};

static int has_mp3_ext(const char *n)
{
    size_t l = strlen(n);
    return l > 4 && strcasecmp(n + l - 4, ".mp3") == 0;
}

static int skip_root_dir(const char *n)
{
    static const char *const skip[] = { "PSP", "SEPLUGINS", "ISO", "VIDEO", "PHOTO", "GAME", "TM",
                                        "System Volume Information", NULL };
    for (int i = 0; skip[i]; i++) if (strcasecmp(n, skip[i]) == 0) return 1;
    return 0;
}

static void scan_dir(const char *path, int depth, int is_root)
{
    SceIoDirent e;
    if (g_ntracks >= MAX_TRACKS || depth > 6) return;
    SceUID d = sceIoDopen(path);
    if (d < 0) return;
    size_t plen = strlen(path);
    for (;;) {
        memset(&e, 0, sizeof e);
        if (sceIoDread(d, &e) <= 0) break;
        if (e.d_name[0] == '.') continue;
        char full[PATH_LEN + 64];
        int n = snprintf(full, sizeof full, "%s%s%s", path, (plen && path[plen - 1] == '/') ? "" : "/", e.d_name);
        if (n >= PATH_LEN) continue;
        if (FIO_S_ISDIR(e.d_stat.st_mode)) {
            if (is_root && skip_root_dir(e.d_name)) continue;
            scan_dir(full, depth + 1, 0);
        } else if (has_mp3_ext(e.d_name) && g_ntracks < MAX_TRACKS) {
            strcpy(g_paths[g_ntracks++], full);
        }
    }
    sceIoDclose(d);
}

static int path_cmp(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

static void scan_music(void)
{
    g_ntracks = 0;
    g_source[0] = 0;
    for (int i = 0; k_roots[i]; i++) {
        size_t l = strlen(k_roots[i]);
        scan_dir(k_roots[i], 0, k_roots[i][l - 1] == '/');
        if (g_ntracks > 0) { snprintf(g_source, sizeof g_source, "%s", k_roots[i]); break; }
    }
    if (g_ntracks > 1) qsort(g_paths, g_ntracks, PATH_LEN, path_cmp);
}

/* name shown in the list: path below the music root, without ".mp3" */
static const char *track_name(int i)
{
    static char buf[PATH_LEN];
    const char *p = g_paths[i] + strlen(g_source);
    while (*p == '/') p++;
    snprintf(buf, sizeof buf, "%s", p);
    size_t l = strlen(buf);
    if (l > 4) buf[l - 4] = 0;
    return buf;
}

/* ---------------- decoder + output threads ----------------
 * dec_thread reads the file and runs the hardware MP3 decoder, filling a ring
 * of decoded blocks. out_thread plays those blocks. Because the ring holds
 * about 0.4 s, a slow read from the card no longer interrupts the sound. */

static int fill_stream(int fd, int h)
{
    unsigned char *dst;
    SceInt32 towrite, srcpos;
    int r = sceMp3GetInfoToAddStreamData(h, &dst, &towrite, &srcpos);
    if (r < 0) return r;
    if (towrite <= 0) return 0;
    if (sceIoLseek32(fd, srcpos, PSP_SEEK_SET) < 0) return -1;
    int n = sceIoRead(fd, dst, towrite);
    if (n <= 0) return n;                                    /* 0 = end of file */
    r = sceMp3NotifyAddStreamData(h, n);
    return r < 0 ? -1 : n;
}

static void set_error(int stage, int code)
{
    g_pl.err_stage = stage;
    g_pl.err_code = code;
    g_pl.result = 2;
}

static int dec_thread(SceSize args, void *argp)
{
    SceMp3InitArg arg;
    int fd, h = -1, end, rate, ch, spf, kbps, r, tries;
    long long pos = 0;
    (void)args; (void)argp;

    fd = sceIoOpen(g_pl.path, PSP_O_RDONLY, 0777);
    if (fd < 0) { set_error(1, fd); goto out; }
    end = sceIoLseek32(fd, 0, PSP_SEEK_END);
    if (end > g_pl.start + 128) {                            /* ignore an ID3v1 tag at the end */
        unsigned char tag[3];
        sceIoLseek32(fd, end - 128, PSP_SEEK_SET);
        if (sceIoRead(fd, tag, 3) == 3 && !memcmp(tag, "TAG", 3)) end -= 128;
    }

    memset(&arg, 0, sizeof arg);
    arg.mp3StreamStart = g_pl.start;
    arg.mp3StreamEnd = end;
    arg.mp3Buf = g_mp3buf;
    arg.mp3BufSize = MP3_BUF;
    arg.pcmBuf = (SceUChar8 *)g_pcm;
    arg.pcmBufSize = sizeof g_pcm;
    for (tries = 0; tries < 4 && !g_pl.stop; tries++) {
        h = sceMp3ReserveMp3Handle(&arg);
        if (h >= 0) break;
        sceKernelDelayThread(60000);
    }
    if (h < 0) { if (!g_pl.stop) set_error(2, h); goto out; }
    r = fill_stream(fd, h);
    if (r < 0) { set_error(3, r); goto out; }
    r = sceMp3Init(h);
    if (r < 0) { set_error(4, r); goto out; }

    rate = sceMp3GetSamplingRate(h);
    ch = sceMp3GetMp3ChannelNum(h);
    spf = sceMp3GetMaxOutputSample(h);
    kbps = sceMp3GetBitRate(h);
    if (rate <= 0 || ch <= 0 || spf <= 0 || spf > BLK_FRAMES) {
        set_error(5, rate <= 0 ? rate : (ch <= 0 ? ch : spf));
        goto out;
    }
    g_pl.total_ms = kbps > 0 ? (int)((long long)(end - g_pl.start) * 8 / kbps) : 0;
    g_pl.rate = rate;
    g_pl.spf = spf;
    g_pl.info_ready = 1;

    while (!g_pl.stop) {
        int sk = g_pl.seek_s;
        if (sk) {
            g_pl.seek_s = 0;
            long long cur = pos - (long long)(g_wr - g_rd) * spf;     /* what is audible now */
            long long tgt = cur + (long long)sk * rate;
            if (tgt < 0) tgt = 0;
            long long fr = tgt / spf;
            r = sceMp3ResetPlayPositionByFrame(h, (SceUInt32)fr);
            if (r >= 0) {
                pos = fr * spf;
                fill_stream(fd, h);
            }
        }
        if (g_wr - g_rd >= NBLK) { sceKernelDelayThread(4000); continue; }   /* ring is full */
        if (sceMp3CheckStreamDataNeeded(h) > 0) fill_stream(fd, h);

        short *pcm = NULL;
        int bytes = sceMp3Decode(h, &pcm);
        if (bytes <= 0 || !pcm) {                            /* 0 = finished; < 0 = error */
            if (bytes < 0 && pos < 5LL * rate) set_error(7, bytes);
            else g_pl.result = 1;
            break;
        }

        int slot = g_wr % NBLK, stereo = (ch == 2) || (bytes > spf * 2);   /* mono: handle either layout */
        int n = stereo ? bytes / 4 : bytes / 2;
        short *o = g_blk[slot];
        if (n > spf) n = spf;
        for (int i = 0; i < n; i++) {
            o[2 * i] = stereo ? pcm[2 * i] : pcm[i];
            o[2 * i + 1] = stereo ? pcm[2 * i + 1] : pcm[i];
        }
        for (int i = n; i < spf; i++) o[2 * i] = o[2 * i + 1] = 0;
        g_blk_n[slot] = n;
        g_blk_pos[slot] = pos;
        pos += n;
        g_wr++;                                              /* publish the block */
    }

out:
    if (h >= 0) sceMp3ReleaseMp3Handle(h);
    if (fd >= 0) sceIoClose(fd);
    g_pl.dec_done = 1;
    g_pl.fin_dec = 1;
    return 0;
}

static int out_thread(SceSize args, void *argp)
{
    int started = 0, tries, r = -1, rate, spf;
    (void)args; (void)argp;

    while (!g_pl.stop && !g_pl.info_ready && !g_pl.dec_done) sceKernelDelayThread(2000);
    if (g_pl.stop || !g_pl.info_ready) goto out;
    rate = g_pl.rate;
    spf = g_pl.spf;

    /* keep the audio channel between tracks; only change it if the format differs */
    if (g_src_spf != spf || g_src_rate != rate) {
        if (g_src_spf) sceAudioSRCChRelease();
        g_src_spf = g_src_rate = 0;
        for (tries = 0; tries < 12 && !g_pl.stop; tries++) {
            r = sceAudioSRCChReserve(spf, rate, 2);
            if (r >= 0) break;
            sceKernelDelayThread(60000);
        }
        if (r < 0) {
            if (!g_pl.stop) { set_error(6, r); g_pl.stop = 1; }
            goto out;
        }
        g_src_spf = spf;
        g_src_rate = rate;
    }

    while (!g_pl.stop) {
        if (g_pl.paused) { sceKernelDelayThread(20000); continue; }
        int avail = g_wr - g_rd;
        if (avail <= 0) {
            if (g_pl.dec_done) break;                        /* everything has been played */
            started = 0;                                     /* ran dry: refill before going on */
            sceKernelDelayThread(2000);
            continue;
        }
        if (!started) {
            if (avail < PREBUF && !g_pl.dec_done) { sceKernelDelayThread(2000); continue; }
            started = 1;
        }
        int i = g_rd % NBLK, n = g_blk_n[i];
        for (int k = 0; k < n; k++) {                        /* mono copy for the visualiser */
            g_ring[g_ring_pos & (RING_N - 1)] = (short)(((int)g_blk[i][2 * k] + g_blk[i][2 * k + 1]) / 2);
            g_ring_pos++;
        }
        g_pl.pos_ms = (int)(g_blk_pos[i] * 1000 / rate);
        sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, g_blk[i]);   /* loudness: the PSP volume keys */
        g_rd++;
    }

out:
    g_pl.fin_out = 1;
    return 0;
}

/* ---------------- player control ---------------- */

static int g_hist[64], g_hist_n;

static void player_stop(void)
{
    if (g_pl.th_dec < 0 && g_pl.th_out < 0) return;
    g_pl.stop = 1;
    if (g_pl.th_dec >= 0) { sceKernelWaitThreadEnd(g_pl.th_dec, NULL); sceKernelDeleteThread(g_pl.th_dec); }
    if (g_pl.th_out >= 0) { sceKernelWaitThreadEnd(g_pl.th_out, NULL); sceKernelDeleteThread(g_pl.th_out); }
    g_pl.th_dec = g_pl.th_out = -1;
}

static int player_active(void)   { return g_pl.th_dec >= 0; }
static int player_finished(void) { return g_pl.th_dec >= 0 && g_pl.fin_dec && g_pl.fin_out; }

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static int player_start(int idx, int push_history)
{
    player_stop();
    if (push_history && g_cur >= 0) {
        if (g_hist_n == 64) { memmove(g_hist, g_hist + 1, 63 * sizeof(int)); g_hist_n = 63; }
        g_hist[g_hist_n++] = g_cur;
    }
    g_cur = idx;
    meta_read(g_paths[idx], &g_meta);
    if (!g_meta.title[0]) {
        snprintf(g_meta.title, sizeof g_meta.title, "%s", base_name(g_paths[idx]));
        size_t l = strlen(g_meta.title);
        if (l > 4) g_meta.title[l - 4] = 0;
    }
    if (!g_meta.artist[0]) {                                 /* fall back to the folder name */
        char tmp[PATH_LEN];
        snprintf(tmp, sizeof tmp, "%s", g_paths[idx]);
        char *s = strrchr(tmp, '/');
        if (s) { *s = 0; snprintf(g_meta.artist, sizeof g_meta.artist, "%s", base_name(tmp)); }
    }
    snprintf(g_pl.path, sizeof g_pl.path, "%s", g_paths[idx]);
    g_pl.start = g_meta.audio_start;
    g_pl.stop = 0; g_pl.paused = 0; g_pl.seek_s = 0;
    g_pl.dec_done = 0; g_pl.info_ready = 0; g_pl.fin_dec = 0; g_pl.fin_out = 0;
    g_pl.result = 0; g_pl.err_stage = 0; g_pl.err_code = 0;
    g_pl.pos_ms = 0; g_pl.total_ms = 0;
    g_wr = g_rd = 0;

    g_pl.th_out = sceKernelCreateThread("mp3_out", out_thread, 0x12, 0x4000, PSP_THREAD_ATTR_USER, NULL);
    g_pl.th_dec = sceKernelCreateThread("mp3_dec", dec_thread, 0x14, 0x10000, PSP_THREAD_ATTR_USER, NULL);
    if (g_pl.th_out < 0 || g_pl.th_dec < 0) {
        if (g_pl.th_out >= 0) sceKernelDeleteThread(g_pl.th_out);
        if (g_pl.th_dec >= 0) sceKernelDeleteThread(g_pl.th_dec);
        g_pl.th_dec = g_pl.th_out = -1;
        return -1;
    }
    sceKernelStartThread(g_pl.th_dec, 0, NULL);
    sceKernelStartThread(g_pl.th_out, 0, NULL);

    if (g_set.cover) meta_load_cover(g_paths[idx], &g_meta);   /* sound is already playing */
    else cover_clear();
    return 0;
}

static int pick_next(int auto_advance)
{
    if (g_ntracks == 0) return -1;
    if (auto_advance && g_set.repeat == 2 && g_cur >= 0) return g_cur;
    if (g_set.shuffle) {
        if (g_ntracks == 1) return 0;
        int n;
        do n = rand() % g_ntracks; while (n == g_cur);
        return n;
    }
    int n = g_cur + 1;
    if (n >= g_ntracks) { if (g_set.repeat == 0 && auto_advance) return -1; n = 0; }
    return n;
}

static int pick_prev(void)
{
    if (g_ntracks == 0) return -1;
    if (g_hist_n > 0) return g_hist[--g_hist_n];
    if (g_set.shuffle) return rand() % g_ntracks;
    return g_cur <= 0 ? g_ntracks - 1 : g_cur - 1;
}

/* ---------------- display ---------------- */

static void display_init(void)
{
    unsigned char *vram = (unsigned char *)sceGeEdramGetAddr();
    g_disp[0] = vram;
    g_disp[1] = vram + BUF_STRIDE * SCR_H * 4;
    sceDisplaySetMode(0, SCR_W, SCR_H);
    sceDisplaySetFrameBuf((void *)((uintptr_t)g_disp[0] | 0x40000000), BUF_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, 1);
    g_back = 1;
}

static void present(int vblanks)
{
    void *dst = (void *)((uintptr_t)g_disp[g_back] | 0x40000000);   /* uncached view of VRAM */
    memcpy(dst, g_fb, sizeof g_fb);
    sceDisplaySetFrameBuf(dst, BUF_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, 1);
    g_back ^= 1;
    for (int i = 0; i < vblanks; i++) sceDisplayWaitVblankStart();
}

/* ---------------- input ---------------- */

static unsigned g_prev_btn;
static int g_hold[4];
static int g_hud = 1;
static int g_battery = -1;
static const unsigned k_dirs[4] = { PSP_CTRL_UP, PSP_CTRL_DOWN, PSP_CTRL_LEFT, PSP_CTRL_RIGHT };

/* edge-triggered buttons, plus auto-repeat for the d-pad (returned in the same mask) */
static unsigned read_input(void)
{
    SceCtrlData pad;
    sceCtrlPeekBufferPositive(&pad, 1);
    unsigned pressed = pad.Buttons & ~g_prev_btn;
    g_prev_btn = pad.Buttons;
    for (int i = 0; i < 4; i++) {
        if (pad.Buttons & k_dirs[i]) {
            g_hold[i]++;
            if (g_hold[i] > 14 && (g_hold[i] - 14) % 3 == 0) pressed |= k_dirs[i];
        } else {
            g_hold[i] = 0;
        }
    }
    return pressed;
}

/* ---------------- app ---------------- */

enum { MODE_PLAYER, MODE_LIST, MODE_SETTINGS };

static char g_toast[48];
static int  g_toast_t;

static void toast(const char *a, const char *b)
{
    snprintf(g_toast, sizeof g_toast, "%s%s%s", a, b ? " " : "", b ? b : "");
    g_toast_t = 45;
}

static void draw_notice_frame(const char *heading, const char **lines, int n)
{
    gfx_clear(viz_themes[g_set.theme].bg);
    ui_draw_notice(&g_set, heading, lines, n);
    present(1);
}

static void rescan_with_notice(void)
{
    const char *l[] = { "READING THE M2 CARD" };
    draw_notice_frame("SCANNING...", l, 1);
    scan_music();
    g_cur = -1;
    g_hist_n = 0;
}

static void play_index(int idx, int push)
{
    if (idx < 0 || idx >= g_ntracks) return;
    if (player_start(idx, push) < 0) toast("CANNOT START PLAYBACK", NULL);
}

int main(int argc, char **argv)
{
    int mode = MODE_PLAYER, frame = 0, sel = 0, top = 0, set_sel = 0;
    int autocycle_t = 0, load_err = 0;

    setup_callbacks();
    if (argc > 0 && argv && argv[0]) {
        snprintf(g_dir, sizeof g_dir, "%s", argv[0]);
        char *s = strrchr(g_dir, '/');
        if (s) s[1] = 0; else g_dir[0] = 0;
    }
    settings_load();
    apply_settings();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
    gfx_init(g_fb);
    viz_init();
    display_init();

    load_err = sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC);
    if (load_err >= 0) load_err = sceUtilityLoadModule(PSP_MODULE_AV_MP3);
    if (load_err >= 0) load_err = sceMp3InitResource();
    if (load_err >= 0) rescan_with_notice();

    while (g_running) {
        unsigned pressed = read_input();
        int playing = player_active() && !player_finished();

        /* ---- input ---- */
        if (load_err < 0) {
            /* nothing to do: the notice below explains, HOME exits */
        } else if (g_ntracks == 0) {
            if (pressed & PSP_CTRL_CROSS) rescan_with_notice();
        } else if (mode == MODE_PLAYER) {
            if (pressed & PSP_CTRL_CROSS) {
                if (playing) { g_pl.paused = !g_pl.paused; toast(g_pl.paused ? "PAUSED" : "PLAY", NULL); }
                else play_index(g_cur >= 0 ? g_cur : 0, 0);
            }
            if (pressed & PSP_CTRL_RTRIGGER) { int n = pick_next(0); play_index(n, 1); }
            if (pressed & PSP_CTRL_LTRIGGER) {
                if (playing && g_pl.pos_ms > 3000) play_index(g_cur, 0);        /* restart */
                else play_index(pick_prev(), 0);
            }
            if (playing && (pressed & PSP_CTRL_LEFT))  g_pl.seek_s += -10;
            if (playing && (pressed & PSP_CTRL_RIGHT)) g_pl.seek_s += 10;
            if (pressed & PSP_CTRL_SQUARE) { ui_settings_change(&g_set, 0, 1); toast(viz_anim_names[g_set.anim], NULL); autocycle_t = 0; }
            if (pressed & PSP_CTRL_TRIANGLE) { ui_settings_change(&g_set, 1, 1); toast(viz_themes[g_set.theme].name, NULL); }
            if (pressed & PSP_CTRL_CIRCLE) { g_hud = !g_hud; g_toast_t = 0; }
            if (pressed & PSP_CTRL_START) {
                mode = MODE_LIST;
                sel = g_cur >= 0 ? g_cur : 0;
                top = sel - UI_LIST_ROWS / 2; if (top < 0) top = 0;
            }
            if (pressed & PSP_CTRL_SELECT) mode = MODE_SETTINGS;
        } else if (mode == MODE_LIST) {
            if (pressed & PSP_CTRL_UP)    sel = sel > 0 ? sel - 1 : g_ntracks - 1;
            if (pressed & PSP_CTRL_DOWN)  sel = sel < g_ntracks - 1 ? sel + 1 : 0;
            if (pressed & PSP_CTRL_LEFT)  sel = sel > UI_LIST_ROWS ? sel - UI_LIST_ROWS : 0;
            if (pressed & PSP_CTRL_RIGHT) sel = sel + UI_LIST_ROWS < g_ntracks ? sel + UI_LIST_ROWS : g_ntracks - 1;
            if (sel < top) top = sel;
            if (sel >= top + UI_LIST_ROWS) top = sel - UI_LIST_ROWS + 1;
            if (pressed & PSP_CTRL_CROSS) { play_index(sel, 1); mode = MODE_PLAYER; }
            if (pressed & (PSP_CTRL_START | PSP_CTRL_CIRCLE)) mode = MODE_PLAYER;
        } else {
            int changed = 0;
            if (pressed & PSP_CTRL_UP)    set_sel = set_sel > 0 ? set_sel - 1 : UI_SETTING_COUNT - 1;
            if (pressed & PSP_CTRL_DOWN)  set_sel = set_sel < UI_SETTING_COUNT - 1 ? set_sel + 1 : 0;
            if (pressed & PSP_CTRL_LEFT)  changed |= ui_settings_change(&g_set, set_sel, -1);
            if (pressed & (PSP_CTRL_RIGHT | PSP_CTRL_CROSS)) changed |= ui_settings_change(&g_set, set_sel, 1);
            if (changed && set_sel == UI_SETTING_CPU) apply_settings();
            if (changed && set_sel == 2 && g_set.cover && !cover_ok && g_cur >= 0)
                meta_load_cover(g_paths[g_cur], &g_meta);        /* cover switched on mid-track */
            if (pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_SELECT | PSP_CTRL_START)) { settings_save(); mode = MODE_PLAYER; }
        }

        /* ---- track finished by itself, or failed? ---- */
        if (player_active() && player_finished()) {
            int res = g_pl.result, stage = g_pl.err_stage, code = g_pl.err_code;
            player_stop();
            if (res == 2) {                                      /* show why, and do not skip ahead */
                snprintf(g_toast, sizeof g_toast, "PLAY ERROR %d: %08X", stage, (unsigned)code);
                g_toast_t = 120;
            } else if (res == 1) {
                int n = pick_next(1);
                if (n >= 0) play_index(n, 1);
            }
        }

        if (g_set.keepawake && frame % 60 == 0) scePowerTick(0);
        if (frame % 60 == 0) g_battery = scePowerGetBatteryLifePercent();

        /* ---- analysis + animation ---- */
        int active = player_active() && !player_finished() && !g_pl.paused;
        if (active) {
            int16_t w[FFT_N];
            int p = g_ring_pos - FFT_N;
            for (int i = 0; i < FFT_N; i++) w[i] = g_ring[(p + i) & (RING_N - 1)];
            viz_analyze(w, &g_set);
            if (g_set.autocycle && ++autocycle_t >= 600) {
                autocycle_t = 0;
                g_set.anim = (g_set.anim + 1) % NUM_ANIMS;
            }
        } else {
            viz_analyze(NULL, &g_set);
        }
        viz_draw(&g_set);
        if (g_set.scanlines) gfx_scanlines(80);

        /* ---- interface ---- */
        if (g_toast_t > 0) g_toast_t--;
        if (load_err < 0) {
            char code[48];
            snprintf(code, sizeof code, "ERROR CODE 0x%08X", (unsigned)load_err);
            const char *l[] = { "THE PSP MP3 DECODER COULD NOT BE LOADED.", code,
                                "PRESS HOME TO EXIT." };
            ui_draw_notice(&g_set, "DECODER ERROR", l, 3);
        } else if (g_ntracks == 0) {
            const char *l[] = { "NO .MP3 FILES FOUND. LOOKED IN:",
                                "ms0:/MUSIC   ms0:/PSP/MUSIC   ms0:/   ef0:/MUSIC",
                                "PUT MP3 FILES IN A MUSIC FOLDER ON THE M2 CARD,",
                                "AND START THIS APP FROM THE M2 CARD (ms0:/PSP/GAME).",
                                "", "PRESS X TO SCAN AGAIN" };
            ui_draw_notice(&g_set, "NO MUSIC", l, 6);
        } else if (mode == MODE_LIST) {
            ui_draw_list(&g_set, g_ntracks, sel, top, g_cur, track_name, g_source);
        } else if (mode == MODE_SETTINGS) {
            ui_draw_settings(&g_set, set_sel);
        } else {
            char sub[96];
            UiInfo u;
            memset(&u, 0, sizeof u);
            if (g_cur >= 0) {
                u.title = g_meta.title;
                u.artist = g_meta.artist;
            } else {
                snprintf(sub, sizeof sub, "%d TRACKS FROM %s", g_ntracks, g_source);
                u.title = "PRESS X TO PLAY";
                u.artist = sub;
            }
            u.paused = !(player_active() && !player_finished()) || g_pl.paused;
            u.pos_ms = g_pl.pos_ms;
            u.total_ms = g_pl.total_ms;
            u.track_no = g_cur + 1;
            u.track_cnt = g_ntracks;
            u.battery = g_battery;
            u.frame = frame;
            u.hud = g_hud;
            u.show_help = frame < 240;
            u.toast = g_toast_t > 0 ? g_toast : NULL;
            ui_draw_player(&u, &g_set);
        }

        present(2);                                  /* two vblanks = 30 fps */
        frame++;
    }

    player_stop();
    if (g_src_spf) sceAudioSRCChRelease();
    settings_save();
    if (load_err >= 0) sceMp3TermResource();
    sceKernelExitGame();
    return 0;
}
