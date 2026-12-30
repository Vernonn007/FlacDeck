#ifndef LIB_H
#define LIB_H
/* FLAC library: recursive scan, tag + stream-info reading, sorting, grouping. */
#include <stdint.h>

#define MAX_TRACKS 6000

typedef struct {
    char path[224];
    char title[96], artist[80], album[80], albumartist[80], genre[40], date[16];
    int year, track, disc;
    int rate, bits, channels;
    int dur_ms;
    int has_art;
    int64_t fsize, mtime; /* to notice when a remembered file has changed */
    int root_len;         /* length of the scanned folder at the start of path */
    int art_off, art_len; /* embedded picture: byte range in the file */
} Track;

typedef struct {
    char name[80], artist[80];
    int year, start, count, dur_ms;
} Album;

typedef struct {
    char name[80];
    int start, count;           /* tracks */
    int album_start, album_count; /* range in Library.aal */
} Artist;

typedef struct {
    Track *t;
    int nt;
    Album *al;
    int nal;
    Artist *ar;
    int nar;
    int *ao;    /* track numbers by artist, then album */
    Album *aal; /* per artist: the albums they are on, as ranges of ao */
    int naal;
    int *fo; /* track numbers in folder order: by scanned folder, then
              * subfolders before files, names in natural order */
    const Track *known;  /* optional: tracks from an earlier scan, */
    const int *known_by; /* their numbers sorted by path, */
    int nknown;          /* and how many; unchanged files are not read again */
    int reused;
    volatile int cancel; /* set to stop a running scan */
} Library;

typedef void (*ScanCb)(int found, const char *path, void *user);

void lib_init(Library *l);
void lib_free(Library *l);
/* Recursively adds every .flac under root. Returns number added, -1 if root
 * can't be opened. */
int lib_scan(Library *l, const char *root, ScanCb cb, void *user);
/* Sorts and builds album/artist groups. Call once after all scans. */
void lib_finish(Library *l);
/* Reads one file's tags/stream info. Returns 1 on success. */
int lib_read_track(const char *path, Track *t);
/* The look of a cover: its main hue, a second one, and how colourful it is (0 =
 * black and white). */
typedef struct {
    float hue, hue2, sat;
} Mood;
Mood lib_mood(const uint32_t *xrgb, int size);
/* Decodes embedded cover art, box-scaled to size x size, XRGB. Returns 1 on success. */
char *lib_lyrics(const char *path);
int lib_load_art(const Track *t, uint32_t *xrgb, int size);
/* UTF-8 -> Latin-1 (what the bitmap font can draw). */
void lib_latin1(const char *utf8, int len, char *out, int outsz);

/* The library remembered on disk. lib_load returns 1 if it was usable; call
 * lib_finish afterwards. lib_index gives the sorted numbers for known_by. */
int lib_save(const Library *l, const char *path);
int lib_load(Library *l, const char *path);
int *lib_index(const Library *l);

#endif
