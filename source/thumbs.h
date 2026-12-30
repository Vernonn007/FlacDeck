#ifndef THUMBS_H
#define THUMBS_H
/* Small covers for the grids and lists. Each one is made once, on a background
 * thread, and kept on disk. A tiny version of every cover stays in memory, so a
 * page has something to show at once while the sharp picture is read. */
#include <stdint.h>

#include "lib.h"

#define TH_N 80
#define TINY 20 /* pixels per side of the tiny version */
enum { TH_FREE, TH_WANTED, TH_BUSY, TH_READY, TH_NONE };

typedef struct {
    uint32_t key, used, seq;
    int size, state;
    uint32_t *px;
    Track t;
} Thumb;

typedef struct {
    Thumb s[TH_N];
    uint32_t clock, seq; /* clock: +1 for every page drawn */
    char dir[96];        /* empty = memory only */
    int gen;             /* +1 whenever a picture arrives */
    volatile int req, done;
    int slot;            /* 1-based; 0 = no job, -1 = making one ahead of time */
    Track job_t;
    uint32_t job_key, *job_px;
    int job_size, job_ok;

    /* tiny versions; only ever added to, by the background thread */
    uint32_t tiny_key[MAX_TRACKS];
    uint16_t *tiny_px[MAX_TRACKS];
    volatile int ntiny, tiny_read;

    /* covers nobody has looked at yet are made while there is nothing else to do */
    int ahead_size;      /* 0 = don't */
    int cursor;          /* next track to look at */
    volatile int made, failed;
    uint32_t bad[64];    /* covers that can't be read: not tried over and over */
    int nbad;
} Thumbs;

/* The cover of `t` at size x size, or NULL while it isn't there (yet). */
const uint32_t *thumb_get(Thumbs *h, const Track *t, int size);
/* The tiny version (TINY x TINY, RGB565), or NULL. */
const uint16_t *thumb_tiny(const Thumbs *h, const Track *t);
uint32_t thumb_key(const Track *t);
void thumbs_pump(Thumbs *h, const Library *l); /* UI thread, once per frame */
int thumbs_work(Thumbs *h);                    /* background thread */
#endif
