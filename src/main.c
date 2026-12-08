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
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "gfx.h"
#include "viz.h"
#include "ui.h"
#include "cover.h"
#include "meta.h"
#include "eq.h"

PSP_MODULE_INFO("RetroPlayer", PSP_MODULE_USER, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);

#define MAX_TRACKS   2500
#define PATH_LEN     200
#define MP3_BUF      (32 * 1024)          /* compressed data the decoder keeps ready */
#define PCM_BUF      (16 * 1024)
#define RING_N       16384                /* newest samples, for the visualiser */
#define OUT_FRAMES   3456                 /* stereo frames handed to the speaker per call (~78 ms) */
#define NBLK         16                   /* decoded blocks waiting for the speaker (~0.4 s) */
#define PREBUF       6                    /* blocks to collect before (re)starting sound */
#define BLK_FRAMES   1152                 /* stereo frames per MP3 block */
#define RB_SIZE      (1024 * 1024)    /* song bytes kept in RAM ahead of the decoder (power of 2) */
#define RB_CHUNK     (64 * 1024)          /* size of one read from the card */
#define RB_KEEP      (64 * 1024)          /* bytes kept behind the decoder, for small rewinds */
#define RB_SLACK     (128 * 1024)         /* a request this far past the loaded data waits instead of jumping */
#define RB_TIMEOUT   (-3)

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
    volatile int dry, gap_max_ms, dec_max_ms, eq_max_ms;     /* statistics for the Up-button info line */
    SceUID th_dec, th_out, th_ldr;
    int start;
    char path[PATH_LEN];
} Player;
static Player g_pl = { .th_dec = -1, .th_out = -1, .th_ldr = -1 };

/* The loader thread reads the song from the card in big aligned chunks into this ring.
 * The byte at file offset f lives at g_rb[f & (RB_SIZE - 1)]; file bytes [lo, hi) are valid. */
static unsigned char g_rb[RB_SIZE] __attribute__((aligned(64)));
static struct {
    volatile uint32_t lo, hi, seek_to;
    volatile int seek_req, ready, eof, err, done, max_ms;
    uint32_t size, end;                           /* file size; end of the audio (ID3v1 tag excluded) */
} g_ld;

static unsigned char g_mp3buf[MP3_BUF + 2048] __attribute__((aligned(64)));
static short g_pcm[PCM_BUF / 2] __attribute__((aligned(64)));
static short g_blk[NBLK][BLK_FRAMES * 2] __attribute__((aligned(64)));   /* decoded audio ring */
static long long g_blk_pos[NBLK];
static volatile int g_wr, g_rd;                   /* ring write / read counters */
static short g_out[3][OUT_FRAMES * 2] __attribute__((aligned(64)));   /* what the speaker is fed from */
static int g_src_rate, g_src_n;                   /* audio channel we currently hold (0 = none) */
static Eq g_eq;                                   /* sound preset filter (output thread only) */
static volatile int g_viz_lag;                    /* how far the newest queued sound is ahead of what you hear */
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

/* Song name from a file path: no folders, no ".mp3", no leading track number ("03 - ", "03. ")
 * and underscores shown as spaces.  "Music/Album/03 - Some_Song.mp3" -> "Some Song". */
static void clean_name(const char *path, char *out, int outsz)
{
    char tmp[PATH_LEN];
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    snprintf(tmp, sizeof tmp, "%s", b);
    size_t l = strlen(tmp);
    if (l > 4 && has_mp3_ext(tmp)) tmp[l - 4] = 0;
    snprintf(out, outsz, "%s", tmp);                          /* fallback: the plain file name */

    /* leading track number: 1-3 digits, then a separator (- . ) _) and the real name */
    const char *q = tmp;
    int nd = 0;
    while (isdigit((unsigned char)*q) && nd < 4) { q++; nd++; }
    if (nd >= 1 && nd <= 3) {
        const char *r = q;
        int spaced = 0;
        while (*r == ' ') { r++; spaced = 1; }
        if (*r == '-' || *r == '.' || *r == ')' || *r == '_') {
            r++;
            while (*r == ' ' || *r == '-' || *r == '.' || *r == '_') { if (*r == ' ') spaced = 1; r++; }
            /* "1.5 Hours" and "1-800" keep their numbers; "07 - 7 Rings" and "03. Song" lose the prefix */
            if (*r && (spaced || !isdigit((unsigned char)*r))) q = r; else q = tmp;
        } else {
            q = tmp;
        }
    } else {
        q = tmp;
    }
    for (char *p = tmp; *p; p++) if (*p == '_') *p = ' ';        /* underscores read as spaces */
    char w[PATH_LEN];
    int n = 0, prev_space = 1;
    for (; *q && n < (int)sizeof w - 1; q++) {                 /* collapse repeated spaces */
        int sp = *q == ' ';
        if (sp && prev_space) continue;
        w[n++] = *q;
        prev_space = sp;
    }
    while (n > 0 && w[n - 1] == ' ') n--;
    w[n] = 0;
    if (n > 0) snprintf(out, outsz, "%s", w);
}

/* name shown in the library */
static const char *track_name(int i)
{
    static char buf[PATH_LEN];
    clean_name(g_paths[i], buf, sizeof buf);
    return buf;
}

/* ---------------- decoder + output threads ----------------
 * dec_thread reads the file and runs the hardware MP3 decoder, filling a ring
 * of decoded blocks. out_thread plays those blocks. Because the ring holds
 * about 0.4 s, a slow read from the card no longer interrupts the sound. */

static unsigned now_us(void) { return (unsigned)sceKernelGetSystemTimeLow(); }

/* loader_thread: the only code that touches the card while a song plays. It reads 64 KB at a
 * time (sector aligned, straight into g_rb) and stays up to ~2 MB ahead of the decoder. */
static int loader_thread(SceSize args, void *argp)
{
    SceUID fd;
    int fails = 0, size;
    uint32_t first;
    (void)args; (void)argp;

    fd = sceIoOpen(g_pl.path, PSP_O_RDONLY, 0777);
    if (fd < 0) { g_ld.err = fd; goto out; }
    size = sceIoLseek32(fd, 0, PSP_SEEK_END);
    if (size <= 0) { g_ld.err = size < 0 ? size : -1; goto out; }
    g_ld.size = g_ld.end = (uint32_t)size;
    if (size > g_pl.start + 128) {                           /* ignore an ID3v1 tag at the end */
        unsigned char tag[3];
        if (sceIoLseek32(fd, size - 128, PSP_SEEK_SET) >= 0 && sceIoRead(fd, tag, 3) == 3 && !memcmp(tag, "TAG", 3))
            g_ld.end = (uint32_t)size - 128;
    }
    first = (uint32_t)g_pl.start & ~511u;
    if (sceIoLseek32(fd, (int)first, PSP_SEEK_SET) < 0) { g_ld.err = -2; goto out; }
    g_ld.lo = g_ld.hi = first;
    g_ld.ready = 1;

    while (!g_pl.stop) {
        if (g_ld.seek_req) {                                 /* decoder jumped somewhere else */
            uint32_t off = g_ld.seek_to & ~511u;
            if (sceIoLseek32(fd, (int)off, PSP_SEEK_SET) < 0) { g_ld.err = -2; g_ld.seek_req = 0; break; }
            g_ld.lo = g_ld.hi = off;
            g_ld.eof = 0;
            g_ld.seek_req = 0;
            continue;
        }
        uint32_t hi = g_ld.hi;
        if (g_ld.eof || hi >= g_ld.size) { g_ld.eof = 1; sceKernelDelayThread(8000); continue; }
        uint32_t n = RB_CHUNK - (hi & (RB_CHUNK - 1));       /* every read after the first ends on a 64 KB boundary */
        if (n > g_ld.size - hi) n = g_ld.size - hi;
        if (RB_SIZE - (hi - g_ld.lo) < n) { sceKernelDelayThread(8000); continue; }   /* ring is full */

        unsigned t0 = now_us();
        int r = sceIoRead(fd, g_rb + (hi & (RB_SIZE - 1)), (SceSize)n);
        int ms = (int)((now_us() - t0) / 1000);
        if (ms > g_ld.max_ms) g_ld.max_ms = ms;
        if (g_ld.seek_req) continue;                         /* the decoder moved while we read: drop this chunk */
        if (r > 0) {
            g_ld.hi = hi + (uint32_t)r;
            fails = 0;
        } else if (r == 0) {
            g_ld.eof = 1;                                    /* file is shorter than it claimed */
        } else {
            if (++fails >= 5) { g_ld.err = r; break; }
            sceKernelDelayThread(50000);
            sceIoLseek32(fd, (int)hi, PSP_SEEK_SET);         /* try the same chunk again */
        }
    }

out:
    if (fd >= 0) sceIoClose(fd);
    g_ld.done = 1;
    return 0;
}

/* Copy song bytes starting at file offset `off` into dst (waits until all `want` bytes are
 * loaded). Returns the count, 0 at the end of the audio, or a negative number on failure. */
static int rb_read(uint32_t off, unsigned char *dst, int want)
{
    int waited = 0;
    if (off >= g_ld.end) return 0;
    if ((uint32_t)want > g_ld.end - off) want = (int)(g_ld.end - off);

    if (off < g_ld.lo || off > g_ld.hi + RB_SLACK) {         /* not in the ring: make the loader jump */
        g_ld.seek_to = off;
        g_ld.seek_req = 1;
        while (g_ld.seek_req) {
            if (g_ld.err < 0) return g_ld.err;
            if (g_pl.stop || g_ld.done) return -1;
            sceKernelDelayThread(1000);
        }
    }
    {   /* let the loader reuse everything well behind us */
        uint32_t nl = off > RB_KEEP ? off - RB_KEEP : 0, hi = g_ld.hi;
        if (nl > hi) nl = hi;
        if (nl > g_ld.lo) g_ld.lo = nl;
    }
    for (uint32_t need = off + (uint32_t)want; g_ld.hi < need; ) {
        if (g_ld.err < 0) return g_ld.err;
        if (g_ld.eof) break;
        if (g_pl.stop) return -1;
        if (waited >= 20000) return RB_TIMEOUT;
        sceKernelDelayThread(1000);
        waited += 1;
    }
    uint32_t hi = g_ld.hi;
    if (hi <= off) return 0;
    uint32_t avail = hi - off;
    int n = (uint32_t)want < avail ? want : (int)avail;
    uint32_t idx = off & (RB_SIZE - 1);
    int first = (int)(RB_SIZE - idx);
    if (first > n) first = n;
    memcpy(dst, g_rb + idx, (size_t)first);
    if (n > first) memcpy(dst + first, g_rb, (size_t)(n - first));
    return n;
}

static int fill_stream(int h)
{
    unsigned char *dst;
    SceInt32 towrite, srcpos;
    int r = sceMp3GetInfoToAddStreamData(h, &dst, &towrite, &srcpos);
    if (r < 0) return r;
    if (towrite <= 0) return 0;
    int n = rb_read((uint32_t)srcpos, dst, (int)towrite);
    if (n <= 0) return n;                                    /* 0 = end of the audio */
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
    int h = -1, end, rate, ch, spf, kbps, r, tries;
    long long pos = 0;
    (void)args; (void)argp;

    while (!g_ld.ready && g_ld.err == 0 && !g_pl.stop) sceKernelDelayThread(1000);   /* loader opens the file */
    if (g_pl.stop) goto out;
    if (!g_ld.ready) { set_error(1, g_ld.err); goto out; }
    end = (int)g_ld.end;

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
    r = fill_stream(h);
    if (r < 0) { if (!g_pl.stop) set_error(3, g_ld.err < 0 ? g_ld.err : r); goto out; }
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
                fill_stream(h);
            }
        }
        if (g_wr - g_rd >= NBLK) { sceKernelDelayThread(4000); continue; }   /* ring is full */
        if (sceMp3CheckStreamDataNeeded(h) > 0) {
            r = fill_stream(h);
            if (r < 0 && !g_pl.stop && (g_ld.err < 0 || r == RB_TIMEOUT)) {   /* the card failed */
                set_error(3, g_ld.err < 0 ? g_ld.err : r);
                break;
            }
        }

        short *pcm = NULL;
        unsigned td = now_us();
        int bytes = sceMp3Decode(h, &pcm);
        td = (now_us() - td) / 1000;
        if ((int)td > g_pl.dec_max_ms) g_pl.dec_max_ms = (int)td;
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
        g_blk_pos[slot] = pos;
        pos += n;
        g_wr++;                                              /* publish the block */
    }

out:
    if (h >= 0) sceMp3ReleaseMp3Handle(h);
    g_pl.dec_done = 1;
    g_pl.fin_dec = 1;
    return 0;
}

static int out_thread(SceSize args, void *argp)
{
    int started = 0, late = 0, tries, r = -1, rate, spf, G, outn, ob = 0;
    unsigned t_prev = 0;                                     /* when the previous block was handed over */
    (void)args; (void)argp;

    while (!g_pl.stop && !g_pl.info_ready && !g_pl.dec_done) sceKernelDelayThread(2000);
    if (g_pl.stop || !g_pl.info_ready) goto out;
    rate = g_pl.rate;
    spf = g_pl.spf;

    /* One speaker call carries several MP3 blocks (about 78 ms), so a short hiccup in the
     * system cannot run the speaker dry. */
    G = OUT_FRAMES / spf;
    if (G < 1) G = 1;
    outn = G * spf;

    /* keep the audio channel between tracks; only change it if the format differs */
    if (g_src_n != outn || g_src_rate != rate) {
        if (g_src_n) sceAudioSRCChRelease();
        g_src_n = g_src_rate = 0;
        for (tries = 0; tries < 12 && !g_pl.stop; tries++) {
            r = sceAudioSRCChReserve(outn, rate, 2);
            if (r >= 0) break;
            sceKernelDelayThread(60000);
        }
        if (r < 0) {
            if (!g_pl.stop) { set_error(6, r); g_pl.stop = 1; }
            goto out;
        }
        g_src_n = outn;
        g_src_rate = rate;
    }
    g_viz_lag = outn * 3 / 2;
    eq_init(&g_eq, rate, g_set.eq);

    while (!g_pl.stop) {
        if (g_pl.paused) { t_prev = 0; sceKernelDelayThread(20000); continue; }
        int avail = g_wr - g_rd;
        if (avail < G && !(g_pl.dec_done && avail > 0)) {
            if (avail <= 0 && g_pl.dec_done) break;          /* everything has been played */
            if (started && !late) { g_pl.dry++; late = 1; }  /* decoder fell behind the speaker */
            if (avail <= 0) { started = 0; t_prev = 0; }     /* completely empty: refill before going on */
            sceKernelDelayThread(2000);
            continue;
        }
        late = 0;
        if (!started) {
            if (avail < PREBUF && !g_pl.dec_done) { sceKernelDelayThread(2000); continue; }
            started = 1;
        }
        int take = avail < G ? avail : G;                    /* a short last group is padded with silence */
        short *o = g_out[ob];
        ob = (ob + 1) % 3;
        g_pl.pos_ms = (int)(g_blk_pos[g_rd % NBLK] * 1000 / rate);
        for (int b = 0; b < G; b++) {
            short *d = o + (size_t)b * spf * 2;
            if (b < take) memcpy(d, g_blk[(g_rd + b) % NBLK], (size_t)spf * 4);
            else memset(d, 0, (size_t)spf * 4);
        }
        g_rd += take;                                        /* the decoder may reuse those slots now */

        {   /* sound preset (bass boost, jazz, ...) */
            int want = g_set.eq;
            if (want != g_eq.preset) eq_select(&g_eq, want);
            unsigned te = now_us();
            eq_process(&g_eq, o, outn);
            int tms = (int)((now_us() - te) / 1000);
            if (tms > g_pl.eq_max_ms) g_pl.eq_max_ms = tms;
        }
        int ring_pos = g_ring_pos;
        for (int k = 0; k < take * spf; k++)                 /* mono copy for the visualiser */
            g_ring[(ring_pos + k) & (RING_N - 1)] = (short)(((int)o[2 * k] + o[2 * k + 1]) / 2);
        ring_pos += take * spf;
        g_ring_pos = ring_pos;

        unsigned tn = now_us();
        if (t_prev && (int)((tn - t_prev) / 1000) > g_pl.gap_max_ms) g_pl.gap_max_ms = (int)((tn - t_prev) / 1000);
        t_prev = tn;
        sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, o);  /* loudness: the PSP volume keys */
    }

out:
    g_pl.fin_out = 1;
    return 0;
}

/* ---------------- player control ---------------- */

static int g_hist[64], g_hist_n;
static int g_cover_pending;                       /* load the cover once the sound is flowing */

static void player_stop(void)
{
    SceUID *t[3] = { &g_pl.th_dec, &g_pl.th_out, &g_pl.th_ldr };
    g_cover_pending = 0;
    if (g_pl.th_dec < 0 && g_pl.th_out < 0 && g_pl.th_ldr < 0) return;
    g_pl.stop = 1;
    for (int i = 0; i < 3; i++) {
        if (*t[i] < 0) continue;
        sceKernelWaitThreadEnd(*t[i], NULL);
        sceKernelDeleteThread(*t[i]);
        *t[i] = -1;
    }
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
    if (!g_meta.title[0]) clean_name(g_paths[idx], g_meta.title, sizeof g_meta.title);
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
    g_pl.dry = 0; g_pl.gap_max_ms = 0; g_pl.dec_max_ms = 0; g_pl.eq_max_ms = 0;
    g_wr = g_rd = 0;
    g_ld.lo = g_ld.hi = g_ld.seek_to = 0;
    g_ld.seek_req = g_ld.ready = g_ld.eof = g_ld.err = g_ld.done = g_ld.max_ms = 0;
    g_ld.size = g_ld.end = 0;

    g_pl.th_out = sceKernelCreateThread("mp3_out", out_thread, 0x12, 0x4000, PSP_THREAD_ATTR_USER, NULL);
    g_pl.th_dec = sceKernelCreateThread("mp3_dec", dec_thread, 0x14, 0x10000, PSP_THREAD_ATTR_USER, NULL);
    g_pl.th_ldr = sceKernelCreateThread("mp3_load", loader_thread, 0x16, 0x4000, PSP_THREAD_ATTR_USER, NULL);
    if (g_pl.th_out < 0 || g_pl.th_dec < 0 || g_pl.th_ldr < 0) {
        if (g_pl.th_out >= 0) sceKernelDeleteThread(g_pl.th_out);
        if (g_pl.th_dec >= 0) sceKernelDeleteThread(g_pl.th_dec);
        if (g_pl.th_ldr >= 0) sceKernelDeleteThread(g_pl.th_ldr);
        g_pl.th_dec = g_pl.th_out = g_pl.th_ldr = -1;
        return -1;
    }
    sceKernelStartThread(g_pl.th_ldr, 0, NULL);
    sceKernelStartThread(g_pl.th_dec, 0, NULL);
    sceKernelStartThread(g_pl.th_out, 0, NULL);

    /* the cover is read later (see cover_due) so it never competes with the first song data */
    cover_clear();                                           /* vinyl until the new cover is ready */
    g_cover_pending = g_set.cover;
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
static int g_info;                                /* Up button: playback statistics line */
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
    int mode = MODE_PLAYER, frame = 0, sel = 0, top = 0, set_sel = 0, sel_age = 0;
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
            if (pressed & PSP_CTRL_UP) g_info = !g_info;                  /* show / hide the stats line */
            if (pressed & PSP_CTRL_DOWN) {                                /* next sound preset */
                ui_settings_change(&g_set, UI_SET_SOUND, 1);
                toast("SOUND:", eq_names[g_set.eq]);
            }
            if (pressed & PSP_CTRL_SQUARE) { ui_settings_change(&g_set, UI_SET_ANIM, 1); toast(viz_anim_names[g_set.anim], NULL); autocycle_t = 0; }
            if (pressed & PSP_CTRL_TRIANGLE) { ui_settings_change(&g_set, UI_SET_THEME, 1); toast(viz_themes[g_set.theme].name, NULL); }
            if (pressed & PSP_CTRL_CIRCLE) { g_hud = !g_hud; g_toast_t = 0; }
            if (pressed & PSP_CTRL_START) {
                mode = MODE_LIST;
                sel = g_cur >= 0 ? g_cur : 0;
                top = sel - UI_LIST_ROWS / 2; if (top < 0) top = 0;
                sel_age = 0;
            }
            if (pressed & PSP_CTRL_SELECT) mode = MODE_SETTINGS;
        } else if (mode == MODE_LIST) {
            int prev_sel = sel;
            if (pressed & PSP_CTRL_TRIANGLE) {                          /* jump to the song that is playing */
                if (g_cur >= 0) sel = g_cur;
                top = sel - UI_LIST_ROWS / 2;
            }
            if (pressed & PSP_CTRL_UP)    sel = sel > 0 ? sel - 1 : g_ntracks - 1;
            if (pressed & PSP_CTRL_DOWN)  sel = sel < g_ntracks - 1 ? sel + 1 : 0;
            if (pressed & PSP_CTRL_LEFT)  sel = sel > UI_LIST_ROWS ? sel - UI_LIST_ROWS : 0;
            if (pressed & PSP_CTRL_RIGHT) sel = sel + UI_LIST_ROWS < g_ntracks ? sel + UI_LIST_ROWS : g_ntracks - 1;
            if (top > g_ntracks - UI_LIST_ROWS) top = g_ntracks - UI_LIST_ROWS;
            if (top < 0) top = 0;
            if (sel < top) top = sel;
            if (sel >= top + UI_LIST_ROWS) top = sel - UI_LIST_ROWS + 1;
            sel_age = sel != prev_sel ? 0 : sel_age + 1;
            if (pressed & PSP_CTRL_CROSS) { play_index(sel, 1); mode = MODE_PLAYER; }
            if (pressed & (PSP_CTRL_START | PSP_CTRL_CIRCLE)) mode = MODE_PLAYER;
        } else {
            int changed = 0;
            if (pressed & PSP_CTRL_UP)    set_sel = set_sel > 0 ? set_sel - 1 : UI_SETTING_COUNT - 1;
            if (pressed & PSP_CTRL_DOWN)  set_sel = set_sel < UI_SETTING_COUNT - 1 ? set_sel + 1 : 0;
            if (pressed & PSP_CTRL_LEFT)  changed |= ui_settings_change(&g_set, set_sel, -1);
            if (pressed & (PSP_CTRL_RIGHT | PSP_CTRL_CROSS)) changed |= ui_settings_change(&g_set, set_sel, 1);
            if (changed && set_sel == UI_SETTING_CPU) apply_settings();
            if (changed && set_sel == UI_SET_COVER && g_set.cover && !cover_ok && g_cur >= 0)
                meta_load_cover(g_paths[g_cur], &g_meta);        /* cover switched on mid-track */
            if (pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_SELECT | PSP_CTRL_START)) { settings_save(); mode = MODE_PLAYER; }
        }

        /* ---- cover art: read once the sound is flowing and the first seconds are loaded ---- */
        if (g_cover_pending && player_active() && g_pl.info_ready && g_wr >= PREBUF &&
            (g_ld.hi - g_ld.lo >= 256 * 1024 || g_ld.eof) && g_cur >= 0) {
            g_cover_pending = 0;
            meta_load_cover(g_paths[g_cur], &g_meta);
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
            int p = g_ring_pos - g_viz_lag - FFT_N;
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
            ui_draw_list(&g_set, g_ntracks, sel, top, g_cur, track_name, frame, sel_age);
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
            if (g_info) {                                /* what the audio pipeline is doing right now */
                char st[96];
                const Theme *t = &viz_themes[g_set.theme];
                snprintf(st, sizeof st, "AHEAD %dK  CARD<=%dMS  DEC<=%dMS  EQ<=%dMS  GAP<=%dMS  DRY %d  BLK %d",
                         (int)((g_ld.hi - g_ld.lo) / 1024), g_ld.max_ms, g_pl.dec_max_ms,
                         g_pl.eq_max_ms, g_pl.gap_max_ms, g_pl.dry, g_wr - g_rd);
                gfx_rect(0, 17, SCR_W, 11, t->bg);
                gfx_text(6, 19, st, t->text, 1);
            }
        }

        present(2);                                  /* two vblanks = 30 fps */
        frame++;
    }

    player_stop();
    if (g_src_n) sceAudioSRCChRelease();
    settings_save();
    if (load_err >= 0) sceMp3TermResource();
    sceKernelExitGame();
    return 0;
}
