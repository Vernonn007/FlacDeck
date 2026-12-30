#ifndef RECAP_H
#define RECAP_H
/* Yearly listening recap: what was played, kept per calendar year on the
 * console, and the animated story made from it. */
#include <stdint.h>
#include <time.h>

#include "gfx.h"
#include "lib.h"

#define RECAP_COVER 432
#define RECAP_MIN_MS (10 * 60 * 1000) /* music needed before there is a story */
#define RECAP_YEARS 12
#define RECAP_QUEUE 25
#define RECENTS 12

typedef struct {
    char title[96], artist[80], album[80], path[224];
    uint32_t ms, plays;
} StatSong;

/* One stretch of listening: a song within one hour of one day. The totals below
 * can be worked out from these, so any day can be taken out again. */
typedef struct {
    int32_t song; /* -1: skipped before it counted as a song */
    uint32_t ms;
    uint16_t day, plays;
    uint8_t hour, pad[3];
} StatRec;

typedef struct {
    int year, n, cap;
    uint32_t month[12], hour[24], day[366]; /* milliseconds listened */
    char recent[RECENTS][224];              /* songs of the last albums played, newest first */
    StatSong *s;
    StatRec *r;
    int nr, rcap;
    int rev; /* +1 for every deletion, so an older copy can't bring it back */
} Stats;

/* A year in the "Delete history" panel. */
typedef struct {
    int year;
    uint32_t day[366];
    uint8_t sel[366];
} HistYear;

typedef struct {
    char name[96], sub[96], path[224];
    uint32_t ms, plays;
} Top;

typedef struct {
    int year, plays, songs, artists;
    uint64_t ms;
    Top song[RECAP_QUEUE], artist[5], album[6];
    int nsong, nartist, nalbum;
    uint32_t month[12], hour[24];
    int best_day, streak, days; /* best_day: day of the year, 0-based */
    uint32_t best_ms;
} Summary;

typedef struct {
    /* recording */
    char dir[96], mirror[96]; /* where the year files go; empty = off */
    void (*clock)(struct tm *local);
    struct tm tm;
    int64_t tm_at, tick_at, save_at;
    Stats now;
    int serial, song, counted; /* song: index in now.s, -1 = not entered yet */
    uint32_t song_ms;
    int dirty, rec; /* rec: index in now.r, -1 = none yet */
    Stats *volatile save_job;
    int years[RECAP_YEARS], nyears, sel; /* years with data, newest first */
    /* deleting */
    HistYear hist[RECAP_YEARS];
    int nhist, hist_del;                 /* hist_del: the job is deleting, not reading */
    volatile int hist_req, hist_done;
    int hist_seen, job_now_year;
    int hlev, hy, hm, hsel[3], hconfirm; /* 0 years, 1 months, 2 days; the open year and month; rows */
    /* story */
    int open, slide, last_auto;
    int64_t slide_at;
    Summary sum, work;
    uint32_t cover[3][RECAP_COVER * RECAP_COVER]; /* top song, artist, album */
    volatile int cover_ok[3];
    int cover_size;
    Mood mood[3];
    volatile int sum_ready; /* the numbers are in `work`; covers follow one by one */
    int want_next;   /* Next was pressed before that */
    int job_year, job_size;
    volatile int req, done;
} Recap;

struct App;
/* Loads this year's numbers. mirror is a second place to keep them. */
void recap_init(struct App *a, const char *dir, const char *mirror, void (*clock)(struct tm *));
void recap_tick(struct App *a, int64_t now);   /* UI thread, every frame */
int recap_work(struct App *a);                 /* background thread */
void recap_flush(struct App *a);               /* at exit, when no other thread runs */
void recap_close(struct App *a);
void recap_input(struct App *a, unsigned pressed, int64_t now); /* while the story is open */
int recap_start(struct App *a, int64_t now);   /* 0 = not enough music yet */
void recap_draw(struct App *a, Canvas *c, int64_t now);
void hist_open(struct App *a);
void hist_input(struct App *a, unsigned pressed, int64_t now);
void hist_tick(struct App *a, int64_t now);
int hist_rows(const Recap *r, int lev, int *item, int max); /* years, months or days with something in them */
void hist_sum(const Recap *r, int lev, int item, uint64_t *ms, int *days, int *picked); /* of one row */
void hist_picked(const Recap *r, uint64_t *ms, int *days);
int month_of(int year, int yday, int *mday); /* 0-based month, 1-based day */
int stats_load(Stats *s, const Recap *r, int year);
void stats_remove(Stats *s, const uint8_t *days);
uint64_t stats_total(const Stats *s);
void recap_build(const Stats *s, Summary *out);
#endif
