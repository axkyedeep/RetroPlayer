/* ID3v2 title / artist / embedded cover reading. */
#ifndef META_H
#define META_H

typedef struct {
    char title[96];
    char artist[96];
    int  audio_start;                 /* offset of the first MP3 frame */
    int  cover_off, cover_len;        /* APIC frame data inside the file, 0 if none */
    int  cover_unsync;
} Meta;

void meta_read(const char *path, Meta *m);
/* Reads the embedded picture and decodes it into the cover module. 1 = got a cover. */
int  meta_load_cover(const char *path, const Meta *m);

#endif
