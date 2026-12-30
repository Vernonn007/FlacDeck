#ifndef UI_H
#define UI_H
#include <stdint.h>

#include "gfx.h"
#include "lyrics.h"
#include "lib.h"
#include "player.h"
#include "recap.h"
#include "thumbs.h"

#define ART_SIZE 368 /* cover size at 720p */
#define ART_MAX 552  /* cover size at 1080p */
#define MAX_ROOTS 6
#define MAX_RESULTS 400
#define QUERY_MAX 24
#define UQ_MAX 300
#define MAX_FDEPTH 12

enum { CAT_HOME = 0, CAT_ALBUMS, CAT_ARTISTS, CAT_SONGS, CAT_FOLDERS, CAT_SEARCH, CAT_RECAP, CAT_NOW, CAT_COUNT };
enum { VK_ALBUMS = 0, VK_ARTISTS, VK_TRACKS };
enum { HOME_RECENT = 0, HOME_MOST, HOME_NEW, HOME_LISTS };
#define HOME_MAX 12
#define GRID_COLS 6
enum { OPT_OUTPUT, OPT_UPMIX, OPT_WAVES, OPT_LYRICS, OPT_SHUFFLE, OPT_REPEAT, OPT_VOLUME, OPT_RESCAN, OPT_HISTORY, OPT_COUNT };

enum {
    B_UP = 1 << 0, B_DOWN = 1 << 1, B_LEFT = 1 << 2, B_RIGHT = 1 << 3,
    B_CROSS = 1 << 4, B_CIRCLE = 1 << 5, B_SQUARE = 1 << 6, B_TRI = 1 << 7,
    B_L1 = 1 << 8, B_R1 = 1 << 9, B_L2 = 1 << 10, B_R2 = 1 << 11, B_START = 1 << 12, B_SELECT = 1 << 13,
    B_L3 = 1 << 14, B_R3 = 1 << 15
};

typedef struct {
    int kind, lo, hi; /* index range in the kind's array */
    int by_artist;    /* albums: lib->aal; tracks: lib->ao order */
    int sel, scroll;
} View;

typedef struct App {
    Library *lib;
    Player *pl;
    int cat;
    int back_cat;            /* page to go back to from Now Playing */
    int nav, nav_sel;        /* side menu: open?, row (then Options and Exit) */
    int exit_arm;            /* Exit was pressed once */
    volatile int want_exit, hold; /* leave; the PS button menu is open, so keep off the disk */
    int opt, opt_sel;        /* options panel */
    float nav_anim, opt_anim; /* 0 closed .. 1 open */

    /* home page */
    int home[HOME_LISTS][HOME_MAX], nhome[HOME_LISTS]; /* album numbers */
    int hrow, hcol[HOME_LISTS + 1], htop; /* row 0 = the buttons, then the lists that aren't empty */
    int home_serial, lib_gen, home_seen, home_used;
    Thumbs th;

    /* the highlight that glides between items */
    float fx, fy, fw, fh;
    uint32_t foc_page;
    Mood mood;       /* of the current cover */
    Palette pal;     /* what the backdrop is blending towards */
    View base[CAT_COUNT], st[4];
    int depth;
    int playing;        /* track index or -1 */
    int q_lo, q_hi;     /* queue range */
    int q_pos;          /* place of the playing track in it */
    int q_folder;       /* range of: 0 lib->t, 1 lib->fo (folders), 2 lib->ao (artists), 3 tq */
    int tq[RECAP_QUEUE], ntq; /* top songs from the recap */
    int uq[UQ_MAX], nuq; /* songs added by hand: they come before the rest */
    int uq_now;         /* playing one of those; q_pos stays where it was */
    char q_path[224];   /* the song at q_pos, to find the place again after a scan */
    int panel, qsel;    /* right-hand panel: 0 options, 1 queue, 2 delete history; row in the queue */
    int play_serial;    /* +1 for every track started */
    Recap rc;
    char q_dir[224];    /* folder being played, and */
    int q_deep;         /* whether its subfolders are included */
    int shuffle, repeat;
    char toast[96];
    int64_t toast_until;
    uint32_t rng;

    /* cover art on screen */
    uint32_t art[ART_MAX * ART_MAX];
    int art_ok, art_have, art_want; /* loaded?, its size, size wanted */
    int gen;                        /* bumped when the library or cover changes */

    /* folders tab: a stack of open folders, and the rows of the top one */
    struct { int lo, hi, len, sel, scroll; } fst[MAX_FDEPTH]; /* lib->fo range, path length */
    int fdepth;
    int fe_lo[MAX_TRACKS], fe_hi[MAX_TRACKS], nfe, nfd; /* rows; the first nfd are folders */

    /* music-reactive backdrop */
    Wave wave;
    float agc[3];
    float bars[SPEC_BANDS], bars4[4]; /* spectrum as drawn: 0..1, low to high */
    float bars_top;                   /* recent loudest band, dB */
    int64_t wave_at;
    int react; /* 0 off, 1 half, 2 full */
    /* lyrics of the playing song */
    int lyr_on, lyr_serial, lyr_seen;   /* serial: which start of a song they were asked for */
    Lyrics lyr, lyr_buf;
    char lyr_path[224];
    volatile int lyr_req, lyr_done;
    Track lyr_track;
    char lyr_dir[96];                   /* where lyrics from the internet are kept */
    int lyr_net;                        /* 1 = may look online */
    volatile int lyr_ask;               /* asking the site right now */
    int lyr_cur;                        /* line being sung */
    int lyr_still;                      /* line for which the text is in the cached layer; -2 = isn't */
    int lyr_fmt;                        /* what lyr_brk was worked out for */
    short lyr_brk[LY_LINES];            /* where each line is split in two; its length = not at all */
    float lyr_shift;                    /* pixels still to scroll */

    int split;       /* ui_pics() has a thread of its own */
    char mode_text[24]; /* what the screen is getting, e.g. "1080p" */

    /* search tab */
    char query[QUERY_MAX + 1];
    int qlen, kx, ky, in_results;
    int res[MAX_RESULTS], nres, rsel, rscroll;

    /* background jobs: the UI thread posts, ui_work() runs them on another
     * thread, and ui_update() picks the results up. No file access in the UI. */
    char roots[MAX_ROOTS][160];
    int nroots;
    const char *usb_prefix; /* "/dev_usb": every <prefix>NNN is scanned in full */
    void (*log)(const char *msg);
    char save_path[96];         /* remembers the settings below; empty = don't */
    int saved[7];
    int64_t save_at;
    char save_text[128];
    volatile int save_req;
    volatile int quit;
    char db_path[96];   /* remembered library; empty = don't */
    Library cache;      /* last scan, owned by the background thread */
    int *cache_ix;
    volatile int scan_more, scan_same; /* check still to come; nothing changed */
    int scan_manual;
    Library scan_lib;
    volatile int scan_req, scan_busy, scan_ready, scan_found, usb_found;
    unsigned usb_mask;
    int64_t usb_check;
    Track art_track;
    int art_job_size, art_repost;
    uint32_t art_buf[ART_MAX * ART_MAX];
    Mood art_mood;
    volatile int art_req, art_done, art_result;
    int art_seen;

    /* cached still part of the screen */
    Canvas layer;
    uint8_t cells[CELLS_X * CELLS_Y];
    uint32_t layer_key;
    int settled;     /* menus have stopped sliding */
    int layer_draws; /* how often it had to be redrawn */
} App;

void ui_init(App *a, Library *lib, Player *pl);
void ui_add_root(App *a, const char *path);
void ui_rescan(App *a);
/* Loads settings saved by an earlier run and keeps them saved from now on. */
void ui_settings(App *a, const char *path);
void ui_toast(App *a, const char *msg, int64_t now);
/* Runs one pending background job; returns 1 if it did something. */
int ui_work(App *a, int64_t now);
/* Pictures, lyrics and the recap. Runs from ui_work, or with a->split set on a
 * thread of its own, so a long scan doesn't hold them up. */
int ui_pics(App *a);
/* Lyrics: may wait for the internet, so with a->split it needs its own thread. */
int ui_net(App *a);
void ui_update(App *a, unsigned pressed, int64_t now);
/* Draws a full frame. c->px must be 16-byte aligned, width a multiple of 16. */
void ui_draw(App *a, Canvas *c, int64_t now);
void ui_play(App *a, int idx, int qlo, int qhi);
/* 1 where holding left or right should keep moving. */
int ui_sideways(const App *a);
void ui_go(App *a, int cat);

#endif
