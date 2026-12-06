#include <string.h>
#include "meta.h"
#include "cover.h"

#ifdef HOST_TEST
#include "host_io.h"
#else
#include <pspiofilemgr.h>
#endif

static unsigned char g_apic[2 * 1024 * 1024];     /* largest embedded picture we will read */

static int syncsafe(const unsigned char *b) { return (b[0] << 21) | (b[1] << 14) | (b[2] << 7) | b[3]; }

/* d[0] is the ID3 text-encoding byte. Output is plain ASCII ('?' for anything else). */
static void text_to_ascii(char *out, int outsz, const unsigned char *d, int n)
{
    int enc = d[0], o = 0, i = 1, le = 0;
    if (enc == 1 || enc == 2) {
        if (enc == 1 && n >= 3 && d[1] == 0xFF && d[2] == 0xFE) { le = 1; i = 3; }
        else if (enc == 1 && n >= 3 && d[1] == 0xFE && d[2] == 0xFF) { i = 3; }
        for (; i + 1 < n && o < outsz - 1; i += 2) {
            int lo = le ? d[i] : d[i + 1], hi = le ? d[i + 1] : d[i];
            if (!lo && !hi) break;
            out[o++] = (!hi && lo >= 32 && lo < 127) ? (char)lo : '?';
        }
    } else {
        for (; i < n && o < outsz - 1; i++) {
            unsigned c = d[i];
            if (!c) break;
            if (c >= 0xC0) out[o++] = '?';
            else if (c >= 32 && c < 127) out[o++] = (char)c;
        }
    }
    out[o] = 0;
}

void meta_read(const char *path, Meta *m)
{
    unsigned char h[10];
    memset(m, 0, sizeof *m);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return;
    if (sceIoRead(fd, h, 10) == 10 && !memcmp(h, "ID3", 3) && (h[3] == 3 || h[3] == 4)) {
        int ver = h[3], end = syncsafe(h + 6) + 10, pos = 10;
        m->audio_start = end + ((h[5] & 0x10) ? 10 : 0);
        if (h[5] & 0x40) {                                   /* extended header */
            unsigned char eh[4];
            if (sceIoRead(fd, eh, 4) == 4) {
                int esz = ver == 4 ? syncsafe(eh) : ((eh[0] << 24) | (eh[1] << 16) | (eh[2] << 8) | eh[3]) + 4;
                pos += esz;
            }
        }
        while (pos + 10 <= end) {
            unsigned char fh[10];
            sceIoLseek32(fd, pos, PSP_SEEK_SET);
            if (sceIoRead(fd, fh, 10) != 10 || fh[0] == 0) break;
            int fsz = ver == 4 ? syncsafe(fh + 4) : ((fh[4] << 24) | (fh[5] << 16) | (fh[6] << 8) | fh[7]);
            if (fsz <= 0 || pos + 10 + fsz > end) break;
            int is_title = !memcmp(fh, "TIT2", 4);
            if ((is_title && !m->title[0]) || (!memcmp(fh, "TPE1", 4) && !m->artist[0])) {
                unsigned char d[256];
                int n = fsz < 256 ? fsz : 256;
                if (sceIoRead(fd, d, n) == n) text_to_ascii(is_title ? m->title : m->artist, 96, d, n);
            } else if (!memcmp(fh, "APIC", 4) && m->cover_len == 0) {
                m->cover_off = pos + 10;
                m->cover_len = fsz;
                m->cover_unsync = (ver == 4 && (fh[9] & 0x02)) ? 1 : 0;
            }
            pos += 10 + fsz;
        }
    } else if (h[0] == 'I' && h[1] == 'D' && h[2] == '3') {
        m->audio_start = syncsafe(h + 6) + 10;               /* ID3v2.2 or odd header: just skip it */
    }
    sceIoClose(fd);
}

static int deunsync(unsigned char *b, int n)
{
    int o = 0;
    for (int i = 0; i < n; i++) {
        b[o++] = b[i];
        if (b[i] == 0xFF && i + 1 < n && b[i + 1] == 0) i++;
    }
    return o;
}

int meta_load_cover(const char *path, const Meta *m)
{
    cover_clear();
    if (m->cover_len < 32 || m->cover_len > (int)sizeof g_apic) return 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;
    sceIoLseek32(fd, m->cover_off, PSP_SEEK_SET);
    int n = sceIoRead(fd, g_apic, m->cover_len);
    sceIoClose(fd);
    if (n != m->cover_len) return 0;
    if (m->cover_unsync) n = deunsync(g_apic, n);
    int lim = n < 1024 ? n : 1024;                           /* skip MIME / description, find the JPEG start */
    for (int i = 0; i + 3 < lim; i++)
        if (g_apic[i] == 0xFF && g_apic[i + 1] == 0xD8 && g_apic[i + 2] == 0xFF)
            return cover_decode_jpeg(g_apic + i, n - i);
    return 0;                                                /* PNG or unknown picture format */
}
