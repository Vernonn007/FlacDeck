/* FlacDeck UI. Each frame = animated backdrop + a cached layer holding everything
 * that is standing still + a few small moving parts drawn on top. The layer is
 * redrawn only when something in it changes (see layer_key). */
#include "ui.h"

#include <dirent.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SYNC() __sync_synchronize()

static const char *MODE_NAME[3] = {"Stereo", "5.1 surround", "7.1 surround"};

/* ------------------------------------------------------------- helpers */
static uint32_t hash_mem(uint32_t h, const void *p, size_t n)
{
    const unsigned char *b = p;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}

static uint32_t hash_str(const char *s) { return hash_mem(2166136261u, s, strlen(s)); }

static void toast(App *a, const char *m, int64_t now)
{
    snprintf(a->toast, sizeof a->toast, "%s", m);
    a->toast_until = now + 2400;
}

void ui_toast(App *a, const char *m, int64_t now) { toast(a, m, now); }

static int view_count(const View *v) { return v->hi - v->lo; }

static void set_base(App *a, int cat)
{
    View *v = &a->base[cat];
    memset(v, 0, sizeof *v);
    if (cat == CAT_ALBUMS) { v->kind = VK_ALBUMS; v->hi = a->lib->nal; }
    else if (cat == CAT_ARTISTS) { v->kind = VK_ARTISTS; v->hi = a->lib->nar; }
    else if (cat == CAT_SONGS) { v->kind = VK_TRACKS; v->hi = a->lib->nt; }
}

/* --------------------------------------------------------------- folders */
/* Lists the open folder. lib->fo keeps every folder's tracks together, with
 * subfolders before files, so one pass over its range is enough. */
static void folder_rows(App *a)
{
    const Library *l = a->lib;
    int p, len = a->fst[a->fdepth].len, hi = a->fst[a->fdepth].hi;
    a->nfe = a->nfd = 0;
    for (p = a->fst[a->fdepth].lo; p < hi;) {
        const Track *t = &l->t[l->fo[p]];
        const char *e = len < 0 ? t->path + t->root_len : strchr(t->path + len + 1, '/');
        int q = p + 1, n;
        if (e) {
            n = (int)(e - t->path) + 1; /* including the slash */
            while (q < hi && !strncmp(l->t[l->fo[q]].path, t->path, n) && (len >= 0 || l->t[l->fo[q]].root_len == t->root_len)) q++;
            a->nfd = a->nfe + 1;
        }
        a->fe_lo[a->nfe] = p;
        a->fe_hi[a->nfe++] = q;
        p = q;
    }
}

static void folders_reset(App *a)
{
    a->fdepth = 0;
    memset(a->fst, 0, sizeof a->fst);
    a->fst[0].hi = a->lib->nt;
    a->fst[0].len = -1; /* the list of drives */
    folder_rows(a);
    if (a->nfe == 1) { /* just one: start inside it */
        a->fst[0].len = a->lib->t[0].root_len;
        folder_rows(a);
    }
}

/* Display name of row `r`; for a folder its path length goes to *len. */
static void folder_name(const App *a, int r, char *out, int sz, int *len)
{
    const Track *t = &a->lib->t[a->lib->fo[a->fe_lo[r]]];
    int from = a->fst[a->fdepth].len + 1;
    const char *e;
    if (from == 0) { /* a drive */
        *len = t->root_len;
        if (!strncmp(t->path, "/dev_usb", 8)) snprintf(out, sz, "USB drive (%.*s)", t->root_len - 1, t->path + 1);
        else if (!strncmp(t->path, "/dev_hdd0/music", t->root_len)) snprintf(out, sz, "Internal storage (music)");
        else snprintf(out, sz, "%.*s", t->root_len, t->path);
        return;
    }
    e = strchr(t->path + from, '/');
    *len = e ? (int)(e - t->path) : (int)strlen(t->path);
    lib_latin1(t->path + from, *len - from, out, sz);
}

void ui_init(App *a, Library *lib, Player *pl)
{
    int i;
    memset(a, 0, sizeof *a);
    a->lib = lib;
    a->pl = pl;
    a->playing = -1;
    a->mood.hue = 215;
    a->mood.hue2 = 260;
    a->mood.sat = 1;
    gfx_palette(&a->pal, a->mood.hue, a->mood.hue2, a->mood.sat);
    a->wave.pal = a->pal;
    a->rng = 2463534242u;
    a->art_want = ART_SIZE;
    a->react = 2;
    a->bars_top = -60.0f;
    a->usb_prefix = "/dev_usb";
    for (i = 0; i < CAT_COUNT; i++) set_base(a, i);
    a->st[0] = a->base[a->cat];
    a->hrow = 1;
    a->home_seen = -1;
    folders_reset(a);
}

void ui_add_root(App *a, const char *path)
{
    /* USB drives are always scanned in full, so a folder on one adds nothing */
    if (a->nroots >= MAX_ROOTS || !strncmp(path, a->usb_prefix, strlen(a->usb_prefix))) return;
    snprintf(a->roots[a->nroots++], sizeof a->roots[0], "%s", path);
}

void ui_rescan(App *a)
{
    if (a->scan_busy) return;
    a->scan_found = 0;
    a->scan_busy = 1;
    SYNC();
    a->scan_req = 1;
}

/* -------------------------------------------------------------- settings */
static void settings_now(const App *a, int *v)
{
    v[0] = a->react;
    v[1] = a->pl->mode_req;
    v[2] = a->pl->upmix;
    v[3] = (int)(a->pl->volume * 100 + 0.5f);
    v[4] = a->shuffle;
    v[5] = a->repeat;
    v[6] = a->lyr_on;
}

void ui_settings(App *a, const char *path)
{
    FILE *f = fopen(path, "r");
    int v[7], n;
    if (f) {
        v[6] = 0; /* new in build 12 */
        n = fscanf(f, "FD1 %d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
        if (n >= 6 && v[0] >= 0 && v[0] <= 2 &&
            v[1] >= 0 && v[1] <= 2 && v[3] >= 0 && v[3] <= 100) {
            a->react = v[0];
            a->pl->mode_req = v[1];
            a->pl->upmix = v[2] != 0;
            a->pl->volume = v[3] / 100.0f;
            a->shuffle = v[4] != 0;
            a->repeat = v[5] != 0;
            a->lyr_on = v[6] == 1;
        }
        fclose(f);
    }
    settings_now(a, a->saved);
    snprintf(a->save_path, sizeof a->save_path, "%s", path);
}

/* Writes changes two seconds after the last one, on the background thread. */
static void settings_watch(App *a, int64_t now)
{
    int v[7];
    if (!a->save_path[0] || a->save_req) return;
    settings_now(a, v);
    if (memcmp(v, a->saved, sizeof v)) {
        memcpy(a->saved, v, sizeof v);
        a->save_at = now + 2000;
    } else if (a->save_at && now >= a->save_at) {
        a->save_at = 0;
        snprintf(a->save_text, sizeof a->save_text, "FD1 %d %d %d %d %d %d %d\n", v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
        SYNC();
        a->save_req = 1;
    }
}

/* ----------------------------------------------------- background thread */
static void say(App *a, const char *fmt, const char *s, int n)
{
    char m[256];
    if (!a->log) return;
    snprintf(m, sizeof m, fmt, s, n);
    a->log(m);
}

static int serve_art(App *a)
{
    if (a->art_req != a->art_done) {
        int req = a->art_req;
        SYNC();
        a->art_result = lib_load_art(&a->art_track, a->art_buf, a->art_job_size);
        if (a->art_result) a->art_mood = lib_mood(a->art_buf, a->art_job_size);
        say(a, "cover for %s: %d", a->art_track.title, a->art_result);
        SYNC();
        a->art_done = req;
        return 1;
    }
    return 0;
}

int ui_net(App *a)
{
    int serial = a->lyr_serial, i;
    if (a->lyr_req == a->lyr_done) return 0;
    SYNC();
    lyrics_load(&a->lyr_buf, a->lyr_path);
    if (a->lyr_buf.state != LY_OK && a->lyr_net) {
        /* not for songs that are only passed on the way to another one */
        for (i = 0; a->split && i < 20 && a->play_serial == serial && a->lyr_on && !a->quit; i++) usleep(100000);
        if (a->play_serial == serial && a->lyr_on && !a->quit) {
            a->lyr_ask = 1;
            lyrics_online(&a->lyr_buf, a->lyr_track.title, a->lyr_track.artist, a->lyr_track.dur_ms, a->lyr_dir, &a->quit, a->log);
            a->lyr_ask = 0;
        }
    }
    SYNC();
    a->lyr_done = a->lyr_req;
    return 1;
}

int ui_pics(App *a) { return serve_art(a) || recap_work(a) || thumbs_work(&a->th); }

static void scan_cb(int found, const char *path, void *user)
{
    App *a = user;
    (void)path;
    a->scan_found = found;
    while (a->hold && !a->quit) usleep(50000);
    if (a->quit) a->scan_lib.cancel = 1;
}

static unsigned usb_mounted(App *a)
{
    unsigned m = 0;
    int i;
    char p[96];
    for (i = 0; i < 16; i++) {
        DIR *d;
        snprintf(p, sizeof p, "%s%03d", a->usb_prefix, i);
        if ((d = opendir(p)) != NULL) {
            m |= 1u << i;
            closedir(d);
        }
    }
    return m;
}

int ui_work(App *a, int64_t now)
{
    if (!a->split && recap_work(a)) return 1;
    if (a->save_req) {
        FILE *f = fopen(a->save_path, "w");
        if (f) {
            fputs(a->save_text, f);
            fclose(f);
        }
        SYNC();
        a->save_req = 0;
        return 1;
    }
    if (a->scan_more && a->scan_ready) return 0; /* the UI is just taking over the remembered library */
    if (a->scan_req && !a->cache.nt && a->db_path[0] && lib_load(&a->cache, a->db_path)) {
        /* show what was there last time at once, then check the drives */
        lib_init(&a->scan_lib);
        a->scan_lib.t = malloc(sizeof(Track) * (size_t)a->cache.nt);
        if (a->scan_lib.t) {
            memcpy(a->scan_lib.t, a->cache.t, sizeof(Track) * (size_t)a->cache.nt);
            a->scan_lib.nt = a->cache.nt;
            lib_finish(&a->scan_lib);
            say(a, "remembered library%s: %d tracks", "", a->cache.nt);
            a->cache_ix = lib_index(&a->cache);
            a->scan_more = 1;
            SYNC();
            a->scan_ready = 1;
            return 1;
        }
    }
    if (a->scan_req) {
        int i, n, usb = 0;
        char p[96];
        a->scan_req = 0;
        a->scan_more = 0;
        lib_init(&a->scan_lib);
        if (a->cache_ix) {
            a->scan_lib.known = a->cache.t;
            a->scan_lib.known_by = a->cache_ix;
            a->scan_lib.nknown = a->cache.nt;
        }
        a->usb_mask = usb_mounted(a);
        for (i = 0; i < a->nroots; i++) {
            n = lib_scan(&a->scan_lib, a->roots[i], scan_cb, a);
            say(a, "scan %s: %d tracks (-1 = no such folder)", a->roots[i], n);
        }
        for (i = 0; i < 128 && !a->quit; i++) {
            snprintf(p, sizeof p, "%s%03d", a->usb_prefix, i);
            n = lib_scan(&a->scan_lib, p, scan_cb, a);
            if (n < 0) continue;
            usb++;
            say(a, "scan %s: %d tracks", p, n);
        }
        say(a, "scan done%s: %d tracks", usb ? "" : ", no USB drive found", a->scan_lib.nt);
        say(a, "%s%d files had to be read", "", a->scan_lib.nt - a->scan_lib.reused);
        a->usb_found = usb;
        a->scan_lib.known = NULL;
        a->scan_lib.known_by = NULL;
        a->scan_lib.nknown = 0;
        if (a->quit) return 1; /* cut short: don't remember half a library */
        if (a->cache_ix && a->scan_lib.nt == a->cache.nt && a->scan_lib.reused == a->cache.nt) {
            lib_free(&a->scan_lib);
            lib_init(&a->scan_lib);
            SYNC();
            a->scan_same = 1;
            return 1;
        }
        lib_finish(&a->scan_lib);
        lib_free(&a->cache);
        free(a->cache_ix);
        a->cache_ix = NULL;
        lib_init(&a->cache);
        a->cache.t = malloc(sizeof(Track) * (size_t)(a->scan_lib.nt + 1));
        if (a->cache.t) {
            if (a->scan_lib.nt) memcpy(a->cache.t, a->scan_lib.t, sizeof(Track) * (size_t)a->scan_lib.nt);
            a->cache.nt = a->scan_lib.nt;
            a->cache_ix = lib_index(&a->cache);
        }
        SYNC();
        a->scan_ready = 1;
        if (a->db_path[0] && a->cache.nt) say(a, "library saved%s: %d", "", lib_save(&a->cache, a->db_path));
        return 1;
    }
    if (!a->split && (ui_net(a) || ui_pics(a))) return 1;
    /* a USB drive was plugged in or removed: refresh the library */
    if (now - a->usb_check > 3000) {
        a->usb_check = now;
        if (!a->scan_busy && usb_mounted(a) != a->usb_mask) ui_rescan(a);
    }
    return 0;
}

/* ------------------------------------------------ results, on UI thread */
static void post_art(App *a)
{
    a->art_repost = 0;
    if (a->playing < 0 || !a->lib->t[a->playing].has_art) return;
    if (a->art_req != a->art_done || a->art_seen != a->art_done) { /* job running: try again later */
        a->art_repost = 1;
        return;
    }
    a->art_track = a->lib->t[a->playing];
    a->art_job_size = a->art_want;
    SYNC();
    a->art_req++;
}

static void set_mood(App *a, Mood m);
static void plain_mood(App *a, const Track *t);

static void adopt_art(App *a)
{
    if (a->art_seen != a->art_done) {
        SYNC();
        a->art_seen = a->art_done;
        if (a->playing >= 0 && !strcmp(a->art_track.path, a->lib->t[a->playing].path) && a->art_job_size == a->art_want) {
            a->art_ok = a->art_result;
            a->art_have = a->art_job_size;
            if (a->art_ok) memcpy(a->art, a->art_buf, (size_t)a->art_have * a->art_have * 4);
            if (a->art_ok) set_mood(a, a->art_mood);
            else plain_mood(a, &a->art_track);
            a->gen++;
        }
    }
    if (a->art_repost) post_art(a);
}

static void search_run(App *a);

static void adopt_scan(App *a, int64_t now)
{
    static Library old;
    char path[224] = "", msg[96];
    int at, k, n = 0;
    int i, first = a->lib->nt == 0, whole = a->q_lo == 0 && a->q_hi == a->lib->nt;
    if (a->scan_same) {
        a->scan_same = 0;
        a->scan_busy = 0;
        if (a->scan_manual) toast(a, "Library is up to date", now);
        a->scan_manual = 0;
    }
    if (!a->scan_ready) return;
    SYNC();
    if (a->playing >= 0) strcpy(path, a->lib->t[a->playing].path);
    old = *a->lib;
    *a->lib = a->scan_lib;
    lib_init(&a->scan_lib);
    SYNC();
    a->scan_ready = 0; /* the background thread may use scan_lib again */
    for (i = 0; i < a->nuq; i++) { /* the songs added by hand */
        for (k = 0; k < a->lib->nt && strcmp(a->lib->t[k].path, old.t[a->uq[i]].path); k++) {}
        if (k < a->lib->nt) a->uq[n++] = k;
    }
    a->nuq = n;
    a->qsel = 0;
    lib_free(&old);
    a->playing = -1;
    for (i = 0; path[0] && i < a->lib->nt; i++)
        if (!strcmp(path, a->lib->t[i].path)) a->playing = i;
    at = a->playing; /* where the list was, if a song from the queue is on now */
    for (i = 0; a->uq_now && i < a->lib->nt; i++)
        if (!strcmp(a->q_path, a->lib->t[i].path)) at = i;
    a->q_pos = at;
    if (a->q_folder == 3) a->q_folder = whole = 0;
    if (a->q_folder == 2) { /* playing through an artist's album: find it again */
        whole = 0;
        a->q_folder = 0;
        for (i = 0; i < a->lib->naal; i++) {
            const Album *al = &a->lib->aal[i];
            int k;
            for (k = al->start; k < al->start + al->count; k++)
                if (a->lib->ao[k] == at) {
                    a->q_folder = 2;
                    a->q_lo = al->start;
                    a->q_hi = al->start + al->count;
                    a->q_pos = k;
                }
        }
    }
    if (a->q_folder == 1) { /* find the folder again */
        size_t n = strlen(a->q_dir);
        whole = 0;
        a->q_lo = a->q_hi = -1;
        for (i = 0; i < a->lib->nt; i++) {
            const char *p = a->lib->t[a->lib->fo[i]].path;
            if (strncmp(p, a->q_dir, n) || (n && p[n] != '/') || (!a->q_deep && strchr(p + n + 1, '/'))) continue;
            if (a->q_lo < 0) a->q_lo = i;
            a->q_hi = i + 1;
            if (a->lib->fo[i] == at) a->q_pos = i;
        }
        if (a->q_lo < 0) a->q_folder = 0;
    }
    if (!a->q_folder) {
        a->q_lo = 0;
        a->q_hi = a->lib->nt;
        a->q_pos = at;
    }
    for (i = 0; !whole && !a->q_folder && at >= 0 && i < a->lib->nal; i++) {
        const Album *al = &a->lib->al[i];
        if (at >= al->start && at < al->start + al->count) {
            a->q_lo = al->start;
            a->q_hi = al->start + al->count;
        }
    }
    if (path[0] && a->playing < 0) { /* the drive with the current track is gone */
        a->pl->paused = 1;
        a->art_ok = 0;
    }
    for (i = 0; i < CAT_COUNT; i++) set_base(a, i);
    a->depth = 0;
    a->st[0] = a->base[a->cat];
    folders_reset(a);
    search_run(a);
    for (i = 0; i < TH_N; i++) if (a->th.s[i].state == TH_NONE) a->th.s[i].state = TH_FREE; /* try those again */
    a->th.cursor = 0;
    memset(a->th.bad, 0, sizeof a->th.bad);
    a->lib_gen++;
    a->gen++;
    if (!a->scan_more) a->scan_busy = a->scan_manual = 0;
    if (!first) {
        snprintf(msg, sizeof msg, "Library updated: %d tracks", a->lib->nt);
        toast(a, msg, now);
    }
}

/* -------------------------------------------------------------- playback */
static void switch_cat(App *a, int cat)
{
    if (cat == a->cat) return;
    recap_close(a);
    a->base[a->cat] = a->st[0];
    if (a->cat != CAT_NOW) a->back_cat = a->cat;
    a->cat = cat;
    a->depth = 0;
    a->st[0] = a->base[cat];
}

void ui_go(App *a, int cat) { switch_cat(a, cat); }

static void nav_open(App *a)
{
    a->nav = 1;
    a->nav_sel = a->cat;
    a->exit_arm = 0;
}

static unsigned rnd(App *a)
{
    a->rng ^= a->rng << 13;
    a->rng ^= a->rng >> 17;
    a->rng ^= a->rng << 5;
    return a->rng;
}

static int q_track(const App *a, int pos) { return a->q_folder == 1 ? a->lib->fo[pos] : a->q_folder == 2 ? a->lib->ao[pos] : a->q_folder == 3 ? a->tq[pos] : pos; }

static void set_mood(App *a, Mood m)
{
    a->mood = m;
    gfx_palette(&a->pal, m.hue, m.hue2, m.sat);
}

/* No cover to take colours from: every album still gets its own. */
static void plain_mood(App *a, const Track *t)
{
    Mood m;
    m.hue = (float)(hash_str(t->album) % 360);
    m.hue2 = m.hue + 30;
    m.sat = 1;
    set_mood(a, m);
}

static void play_track(App *a, int idx)
{
    const Track *t;
    int same_album;
    if (idx < 0 || idx >= a->lib->nt) return;
    t = &a->lib->t[idx];
    same_album = a->playing >= 0 && a->art_ok && t->has_art && t->art_len == a->lib->t[a->playing].art_len &&
                 !strcmp(t->album, a->lib->t[a->playing].album);
    a->playing = idx;
    a->uq_now = 0;
    snprintf(a->q_path, sizeof a->q_path, "%s", t->path);
    a->play_serial++;
    a->pl->paused = 0;
    player_request_open(a->pl, t->path);
    if (!t->has_art) plain_mood(a, t); /* otherwise the colours arrive with the cover */
    if (!same_album) { /* otherwise the cover already on screen is the right one */
        a->art_ok = 0;
        post_art(a);
    }
}

void ui_play(App *a, int idx, int qlo, int qhi)
{
    a->q_folder = 0;
    a->q_lo = qlo;
    a->q_hi = qhi;
    a->q_pos = idx;
    play_track(a, idx);
}

/* Plays tracks lo..hi of lib->t, or of lib->ao, from `pos`. */
static void play_range(App *a, int pos, int lo, int hi, int by_artist)
{
    if (hi <= lo) return;
    if (!by_artist) {
        ui_play(a, pos, lo, hi);
        return;
    }
    a->q_folder = 2;
    a->q_lo = lo;
    a->q_hi = hi;
    a->q_pos = pos;
    play_track(a, a->lib->ao[pos]);
}

static void shuffle_range(App *a, int lo, int hi, int by_artist, int64_t now)
{
    if (hi <= lo) return;
    a->shuffle = 1;
    play_range(a, lo + (int)(rnd(a) % (unsigned)(hi - lo)), lo, hi, by_artist);
    toast(a, "Shuffling", now);
}

/* Queues lib->fo[lo..hi) and starts at `pos`. */
static void play_folder(App *a, int pos, int lo, int hi, const char *path, int len, int deep)
{
    if (hi <= lo) return;
    a->q_folder = 1;
    a->q_lo = lo;
    a->q_hi = hi;
    a->q_pos = pos;
    a->q_deep = deep;
    snprintf(a->q_dir, sizeof a->q_dir, "%.*s", len, path);
    play_track(a, a->lib->fo[pos]);
}

/* Plays entry i of the songs added by hand and takes it off that list. */
static void play_queued(App *a, int i)
{
    char keep[224];
    int idx = a->uq[i];
    strcpy(keep, a->q_path);
    memmove(&a->uq[i], &a->uq[i + 1], sizeof a->uq[0] * (size_t)(--a->nuq - i));
    play_track(a, idx);
    a->uq_now = a->q_hi > a->q_lo;
    if (a->uq_now) strcpy(a->q_path, keep);
}

/* Adds positions lo..hi of lib->t (order 0), lib->fo (1) or lib->ao (2). */
static void queue_add(App *a, int lo, int hi, int order, int64_t now)
{
    char msg[96];
    int i, n = 0, first = lo;
    for (i = lo; i < hi && a->nuq < UQ_MAX; i++, n++) a->uq[a->nuq++] = order == 1 ? a->lib->fo[i] : order == 2 ? a->lib->ao[i] : i;
    if (!n) {
        if (hi > lo) toast(a, "The queue is full", now);
        return;
    }
    if (order == 1) first = a->lib->fo[lo];
    else if (order == 2) first = a->lib->ao[lo];
    if (n == 1) snprintf(msg, sizeof msg, "Added to queue: %.60s", a->lib->t[first].title);
    else snprintf(msg, sizeof msg, "Added %d songs to the queue", n);
    toast(a, msg, now);
    if (a->playing < 0) { /* silence: start with it */
        a->q_lo = a->q_hi = a->q_pos = 0;
        play_queued(a, 0);
    }
}

static void step_track(App *a, int dir, int64_t now)
{
    int n = a->q_hi - a->q_lo, idx;
    if (dir > 0 && a->nuq) {
        play_queued(a, 0);
        return;
    }
    if (a->playing >= 0 && n <= 0 && dir > 0) { /* only had songs from the queue */
        a->pl->paused = 1;
        player_request_seek(a->pl, 0);
        toast(a, "End of queue", now);
        return;
    }
    if (a->playing < 0 || n <= 0) return;
    if (dir < 0 && a->pl->pos_ms > 3000) {
        player_request_seek(a->pl, 0);
        return;
    }
    if (dir < 0 && a->uq_now) { /* back to where the list was */
        play_track(a, q_track(a, a->q_pos));
        return;
    }
    if (a->shuffle && n > 1) {
        do idx = a->q_lo + (int)(rnd(a) % (unsigned)n); while (idx == a->q_pos);
    } else {
        idx = a->q_pos + dir;
        if (idx >= a->q_hi) {
            if (!a->repeat) {
                a->pl->paused = 1;
                player_request_seek(a->pl, 0);
                toast(a, "End of queue", now);
                return;
            }
            idx = a->q_lo;
        }
        if (idx < a->q_lo) idx = a->repeat ? a->q_hi - 1 : a->q_lo;
    }
    a->q_pos = idx;
    play_track(a, q_track(a, idx));
}

/* ---------------------------------------------------------------- search */
static const char KEYS[] = "abcdefghijklmnopqrstuvwxyz0123456789";
#define KEY_COLS 6
#define KEY_ROWS 6 /* plus a row with Space, Delete, Clear */

/* Lower case without accents, so "beyonce" finds Beyonc\xe9. */
static char *fold(char *d, const char *end, const char *s)
{
    static const char map[] = "aaaaaaaceeeeiiiidnooooo*ouuuuypsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
    for (; *s && d < end; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\'') continue; /* "dont" finds "Don't" */
        if (c >= 'A' && c <= 'Z') c += 32;
        else if (c >= 0xC0) c = (unsigned char)map[c - 0xC0];
        *d++ = (char)c;
    }
    *d = 0;
    return d;
}

static void search_run(App *a)
{
    char words[QUERY_MAX + 1], hay[300], *w[QUERY_MAX], *p;
    int nw = 0, i, k;
    a->nres = a->rsel = a->rscroll = 0;
    strcpy(words, a->query);
    for (p = strtok(words, " "); p; p = strtok(NULL, " ")) w[nw++] = p;
    for (i = 0; nw && i < a->lib->nt && a->nres < MAX_RESULTS; i++) {
        const Track *t = &a->lib->t[i];
        const char *end = hay + sizeof hay - 2;
        p = fold(hay, end, t->title);
        *p++ = '\n';
        p = fold(p, end, t->artist);
        if (p < end) *p++ = '\n';
        fold(p, end, t->album);
        for (k = 0; k < nw && strstr(hay, w[k]); k++) {}
        if (k == nw) a->res[a->nres++] = i;
    }
    if (!a->nres) a->in_results = 0;
}

static void search_type(App *a, int ch)
{
    if (ch == '\b') {
        if (a->qlen > 0) a->query[--a->qlen] = 0;
    } else if (ch == 0) {
        a->qlen = 0;
        a->query[0] = 0;
    } else if (a->qlen < QUERY_MAX && !(ch == ' ' && (a->qlen == 0 || a->query[a->qlen - 1] == ' '))) {
        a->query[a->qlen++] = (char)ch;
        a->query[a->qlen] = 0;
    }
    search_run(a);
}

static void search_input(App *a, unsigned pressed, int64_t now)
{
    if (a->in_results) {
        if ((pressed & B_R3) && a->nres) queue_add(a, a->res[a->rsel], a->res[a->rsel] + 1, 0, now);
        if ((pressed & B_DOWN) && a->rsel < a->nres - 1) a->rsel++;
        if ((pressed & B_UP) && a->rsel > 0) a->rsel--;
        if (pressed & B_R1) a->rsel = a->rsel + 10 < a->nres ? a->rsel + 10 : a->nres - 1;
        if (pressed & B_L1) a->rsel = a->rsel > 10 ? a->rsel - 10 : 0;
        if (pressed & (B_LEFT | B_CIRCLE)) a->in_results = 0;
        if (pressed & B_CROSS) {
            int idx = a->res[a->rsel], i;
            for (i = 0; i < a->lib->nal; i++) { /* carry on with the rest of its album */
                const Album *al = &a->lib->al[i];
                if (idx >= al->start && idx < al->start + al->count) {
                    ui_play(a, idx, al->start, al->start + al->count);
                    break;
                }
            }
        }
        return;
    }
    if (pressed & B_UP) a->ky = (a->ky + KEY_ROWS) % (KEY_ROWS + 1);
    if (pressed & B_DOWN) a->ky = (a->ky + 1) % (KEY_ROWS + 1);
    {
        int step = a->ky == KEY_ROWS ? 2 : 1;
        if (a->ky == KEY_ROWS) a->kx &= ~1;
        if (pressed & B_LEFT) {
            if (a->kx >= step) a->kx -= step;
            else nav_open(a);
        }
        if (pressed & B_RIGHT) {
            if (a->kx + step < KEY_COLS) a->kx += step;
            else if (a->nres) a->in_results = 1;
        }
    }
    if (pressed & B_CROSS) {
        if (a->ky < KEY_ROWS) search_type(a, KEYS[a->ky * KEY_COLS + a->kx]);
        else search_type(a, a->kx < 2 ? ' ' : a->kx < 4 ? '\b' : 0);
    }
    if (pressed & B_CIRCLE) nav_open(a);
    if (pressed & B_SQUARE) search_type(a, '\b');
}

static void folder_input(App *a, unsigned pressed, int64_t now)
{
    int n = a->nfe, *sel = &a->fst[a->fdepth].sel, len, d = a->fdepth;
    char name[128];
    if ((pressed & B_DOWN) && *sel < n - 1) ++*sel;
    if ((pressed & B_UP) && *sel > 0) --*sel;
    if (pressed & B_R1) *sel = *sel + 10 < n ? *sel + 10 : (n > 0 ? n - 1 : 0);
    if (pressed & B_L1) *sel = *sel > 10 ? *sel - 10 : 0;
    if (pressed & B_CIRCLE) {
        if (d > 0) {
            a->fdepth--;
            folder_rows(a);
        } else nav_open(a);
        return;
    }
    if (n > 0 && (pressed & B_R3)) queue_add(a, a->fe_lo[*sel], a->fe_hi[*sel], 1, now);
    if (n > 0 && (pressed & (B_CROSS | B_SQUARE))) {
        int r = *sel, lo = a->fe_lo[r], hi = a->fe_hi[r];
        const char *path = a->lib->t[a->lib->fo[lo]].path;
        folder_name(a, r, name, sizeof name, &len);
        if (r >= a->nfd) { /* a song: go on with the other songs in this folder */
            play_folder(a, lo, a->fe_lo[a->nfd], a->fe_hi[n - 1], path, a->fst[d].len, 0);
        } else if (pressed & B_SQUARE) { /* a folder: play all of it */
            play_folder(a, a->shuffle ? lo + (int)(rnd(a) % (unsigned)(hi - lo)) : lo, lo, hi, path, len, 1);
        } else if (d + 1 < MAX_FDEPTH) {
            a->fdepth = ++d;
            memset(&a->fst[d], 0, sizeof a->fst[d]);
            a->fst[d].lo = lo;
            a->fst[d].hi = hi;
            a->fst[d].len = len;
            folder_rows(a);
        }
        return;
    }
    if (pressed & B_LEFT) nav_open(a);
}

/* Queues the recap's top songs, as far as they are still in the library. */
static void play_top(App *a, int64_t now)
{
    const Summary *s = &a->rc.sum;
    int i, k;
    if (!a->rc.last_auto) return; /* still adding up */
    a->ntq = 0;
    for (i = 0; i < s->nsong; i++) {
        for (k = 0; k < a->lib->nt && strcmp(a->lib->t[k].path, s->song[i].path); k++) {}
        for (; k == a->lib->nt;) { /* moved? go by the tags */
            for (k = 0; k < a->lib->nt && (strcmp(a->lib->t[k].title, s->song[i].name) || strcmp(a->lib->t[k].artist, s->song[i].sub)); k++) {}
            break;
        }
        if (k < a->lib->nt) a->tq[a->ntq++] = k;
    }
    if (!a->ntq) {
        toast(a, "Those songs aren't in your library any more", now);
        return;
    }
    a->q_folder = 3;
    a->q_lo = 0;
    a->q_hi = a->ntq;
    a->q_pos = 0;
    play_track(a, a->tq[0]);
    toast(a, "Playing your top songs", now);
}

static void recap_page_input(App *a, unsigned pressed, int64_t now)
{
    Recap *r = &a->rc;
    if (r->open) {
        if (pressed & B_SQUARE) play_top(a, now);
        recap_input(a, pressed, now);
        return;
    }
    if (pressed & B_SQUARE) {
        hist_open(a);
        a->opt = 1;
        a->panel = 2;
        return;
    }
    if ((pressed & B_CROSS) && !recap_start(a, now)) toast(a, "Your recap needs 10 minutes of music first", now);
    if ((pressed & B_DOWN) && r->sel < r->nyears - 1) r->sel++;
    if ((pressed & B_UP) && r->sel > 0) r->sel--;
    if (pressed & (B_LEFT | B_CIRCLE)) nav_open(a);
}

/* Turns loudness into wave motion. Every song is measured against its own
 * recent maximum, so quiet ones move the waves too. */
static void wave_update(App *a, int64_t now)
{
    float push = a->react * 0.5f, dt = (float)(now - a->wave_at) / 1000.0f, *out[3] = {&a->wave.bass, &a->wave.mid, &a->wave.high};
    int i;
    a->wave_at = now;
    if (dt < 0 || dt > 0.1f) dt = 0.1f;
    for (i = 0; i < 3; i++) {
        float v = a->pl->band[i], x;
        a->agc[i] -= a->agc[i] * dt * 0.08f;
        if (v > a->agc[i]) a->agc[i] = v;
        if (a->agc[i] < 0.004f) a->agc[i] = 0.004f;
        x = v / a->agc[i];
        x *= x * push; /* squared: makes beats stand out */
        *out[i] += (x - *out[i]) * fminf(1.0f, dt * (x > *out[i] ? 22.0f : 4.5f));
    }
    { /* spectrum: jumps up at once, falls smoothly; scaled to how loud the song is */
        float top = SPEC_SILENT;
        for (i = 0; i < SPEC_BANDS; i++) if (a->pl->spec[i] > top) top = a->pl->spec[i];
        if (top > a->bars_top) a->bars_top = top;
        else a->bars_top -= dt * 2.5f;
        if (a->bars_top < -60.0f) a->bars_top = -60.0f;
        for (i = 0; i < 4; i++) a->bars4[i] = 0;
        for (i = 0; i < SPEC_BANDS; i++) {
            float x = a->pl->paused ? 0 : 1.0f + (a->pl->spec[i] - a->bars_top) / 36.0f; /* 36 dB from bottom to top */
            if (x < 0) x = 0;
            if (x > a->bars[i]) a->bars[i] += (x - a->bars[i]) * fminf(1.0f, dt * 40.0f);
            else a->bars[i] = fmaxf(x, a->bars[i] - dt * 2.2f);
            if (a->bars[i] > a->bars4[i * 4 / SPEC_BANDS]) a->bars4[i * 4 / SPEC_BANDS] = a->bars[i];
        }
    }
    a->wave.t += dt * (0.8f + 1.1f * a->wave.mid + 0.9f * a->wave.bass);
    if (a->wave.t > 40000.0f) a->wave.t = 0; /* keep float precision over long sessions */
    for (i = 0; i < PAL_COUNT * 3; i++) /* new colours fade in over about a second */
        a->wave.pal.rgb[i / 3][i % 3] += (a->pal.rgb[i / 3][i % 3] - a->wave.pal.rgb[i / 3][i % 3]) * fminf(1.0f, dt * 3.5f);
}

/* ------------------------------------------------------------------ home */
static int home_rows(const App *a) /* the buttons plus every list with something in it */
{
    int i, n = 1;
    for (i = 0; i < HOME_LISTS; i++) n += a->nhome[i] > 0;
    return n;
}

static int home_list(const App *a, int row) /* row 1.. -> list number */
{
    int i;
    for (i = 0; i < HOME_LISTS; i++)
        if (a->nhome[i] > 0 && --row == 0) return i;
    return HOME_NEW;
}

/* Adds album i to a list kept in descending order of `v`. */
static void home_add(int *list, int64_t *val, int *n, int i, int64_t v)
{
    int k;
    if (*n == HOME_MAX && v <= val[HOME_MAX - 1]) return;
    for (k = *n < HOME_MAX ? (*n)++ : HOME_MAX - 1; k > 0 && val[k - 1] < v; k--) {
        val[k] = val[k - 1];
        list[k] = list[k - 1];
    }
    val[k] = v;
    list[k] = i;
}

static void home_build(App *a)
{
    const Library *l = a->lib;
    const Stats *s = &a->rc.now;
    int64_t val[HOME_MAX];
    uint32_t *h;
    int i, k, now = a->lib_gen * 65536 + (a->home_serial & 65535), last;
    if (now == a->home_seen) return;
    a->home_seen = now;
    last = a->home_used && home_rows(a) > a->hrow && a->hrow > 0 ? home_list(a, a->hrow) : -1;

    a->nhome[HOME_RECENT] = 0;
    for (i = 0; i < RECENTS && s->recent[i][0]; i++) {
        int al = -1, j;
        for (k = 0; k < l->nt && strcmp(l->t[k].path, s->recent[i]); k++) {}
        for (j = 0; k < l->nt && j < l->nal; j++) if (k >= l->al[j].start && k < l->al[j].start + l->al[j].count) al = j;
        for (j = 0; j < a->nhome[HOME_RECENT]; j++) if (a->home[HOME_RECENT][j] == al) al = -1;
        if (al >= 0 && a->nhome[HOME_RECENT] < HOME_MAX) a->home[HOME_RECENT][a->nhome[HOME_RECENT]++] = al;
    }

    a->nhome[HOME_MOST] = 0;
    if (s->n && (h = malloc(sizeof *h * (size_t)s->n)) != NULL) {
        for (k = 0; k < s->n; k++) h[k] = hash_str(s->s[k].album);
        for (i = 0; i < l->nal; i++) {
            uint32_t want = hash_str(l->t[l->al[i].start].album);
            int64_t ms = 0;
            for (k = 0; k < s->n; k++) if (h[k] == want && s->s[k].plays) ms += s->s[k].ms;
            if (ms) home_add(a->home[HOME_MOST], val, &a->nhome[HOME_MOST], i, ms);
        }
        free(h);
    }
    if (a->nhome[HOME_MOST] < 3) a->nhome[HOME_MOST] = 0; /* too little to be a ranking */

    a->nhome[HOME_NEW] = 0;
    for (i = 0; i < l->nal; i++) {
        int64_t t = 0;
        for (k = l->al[i].start; k < l->al[i].start + l->al[i].count; k++) if (l->t[k].mtime > t) t = l->t[k].mtime;
        home_add(a->home[HOME_NEW], val, &a->nhome[HOME_NEW], i, t);
    }
    /* a new list above must not move the highlight to another one */
    for (i = 1; last >= 0 && i < home_rows(a); i++) if (home_list(a, i) == last) a->hrow = i;
    if (a->hrow >= home_rows(a)) a->hrow = home_rows(a) - 1;
    for (i = 0; i < HOME_LISTS; i++) if (a->hcol[i + 1] >= a->nhome[i]) a->hcol[i + 1] = 0;
    a->gen++;
}

/* ----------------------------------------------------------------- input */
static void slide(float *v, int to)
{
    *v += ((float)to - *v) * 0.34f;
    if (fabsf((float)to - *v) < 0.02f) *v = (float)to;
}

static int is_grid(const View *v) { return v->kind != VK_TRACKS; }

/* Moves through a grid; 1 = wants out at the left side. */
static int grid_move(int *sel, int n, unsigned p)
{
    int s = *sel, last = (n - 1) / GRID_COLS;
    if (p & B_LEFT) {
        if (s % GRID_COLS == 0) return 1;
        s--;
    }
    if ((p & B_RIGHT) && s % GRID_COLS < GRID_COLS - 1 && s < n - 1) s++;
    if ((p & B_UP) && s >= GRID_COLS) s -= GRID_COLS;
    if ((p & B_DOWN) && s / GRID_COLS < last) s += GRID_COLS;
    if (p & B_L1) s = s >= 2 * GRID_COLS ? s - 2 * GRID_COLS : s % GRID_COLS;
    if (p & B_R1) s = s / GRID_COLS + 2 <= last ? s + 2 * GRID_COLS : last * GRID_COLS + s % GRID_COLS;
    *sel = s < n ? s : n - 1;
    return 0;
}

/* Opens artist or album number i of the view. */
static void open_item(App *a, const View *v, int i)
{
    View nv;
    memset(&nv, 0, sizeof nv);
    if (a->depth >= 3) return;
    if (v->kind == VK_ARTISTS) {
        const Artist *ar = &a->lib->ar[i];
        nv.kind = VK_ALBUMS;
        nv.by_artist = 1;
        nv.lo = ar->album_start;
        nv.hi = ar->album_start + ar->album_count;
    } else {
        const Album *al = v->by_artist ? &a->lib->aal[i] : &a->lib->al[i];
        nv.by_artist = v->by_artist;
        nv.kind = VK_TRACKS;
        nv.lo = al->start;
        nv.hi = al->start + al->count;
    }
    a->st[++a->depth] = nv;
}

static void home_input(App *a, unsigned p, int64_t now)
{
    int rows = home_rows(a), n, *col;
    if (p & B_CIRCLE) nav_open(a);
    if ((p & B_UP) && a->hrow > 0) a->hrow--;
    if ((p & B_DOWN) && a->hrow < rows - 1) a->hrow++;
    if (p) a->home_used = 1;
    if (a->hrow == 0) {
        col = &a->hcol[0];
        n = 2;
    } else {
        int l = home_list(a, a->hrow);
        col = &a->hcol[l + 1];
        n = a->nhome[l];
    }
    if (p & B_LEFT) {
        if (*col > 0) --*col;
        else nav_open(a);
    }
    if ((p & B_RIGHT) && *col < n - 1) ++*col;
    if (!a->lib->nt || !(p & (B_CROSS | B_SQUARE | B_R3))) return;
    if (a->hrow == 0) {
        if (p & B_R3) return;
        if (*col == 0) shuffle_range(a, 0, a->lib->nt, 0, now);
        else switch_cat(a, CAT_RECAP);
    } else if (n > 0) {
        View v = {VK_ALBUMS, 0, 0, 0, 0, 0};
        int i = a->home[home_list(a, a->hrow)][*col];
        const Album *al = &a->lib->al[i];
        if (p & B_CROSS) open_item(a, &v, i);
        else if (p & B_R3) queue_add(a, al->start, al->start + al->count, 0, now);
        else play_range(a, al->start, al->start, al->start + al->count, 0);
    }
}

static void nav_input(App *a, unsigned p)
{
    int s = a->nav_sel;
    if (p & B_DOWN) s = (s + 1) % (CAT_COUNT + 2);
    if (p & B_UP) s = (s + CAT_COUNT + 1) % (CAT_COUNT + 2);
    if (s != a->nav_sel) {
        a->nav_sel = s;
        a->exit_arm = 0;
        if (s < CAT_COUNT) switch_cat(a, s); /* the page shows behind the menu right away */
    }
    if (s == CAT_COUNT + 1 && (p & B_CROSS)) { /* Exit asks once */
        if (a->exit_arm) a->want_exit = 1;
        a->exit_arm = 1;
        return;
    }
    if (p & (B_CROSS | B_RIGHT | B_CIRCLE | B_TRI)) {
        a->nav = a->exit_arm = 0;
        if (s == CAT_COUNT && (p & (B_CROSS | B_RIGHT))) {
            a->opt = 1;
            a->panel = 0;
        }
        if ((p & B_TRI) && a->playing >= 0) switch_cat(a, CAT_NOW);
    }
}

/* Rows of the queue panel: the songs added by hand, then what follows in the list. */
static int queue_len(const App *a)
{
    int rest = a->shuffle || a->playing < 0 ? 0 : a->q_hi - a->q_pos - 1;
    return a->nuq + (rest > 0 ? rest : 0);
}

static void queue_input(App *a, unsigned p)
{
    int n = queue_len(a);
    if (p & (B_CIRCLE | B_R3 | B_LEFT)) {
        a->opt = 0;
        return;
    }
    if ((p & B_DOWN) && a->qsel < n - 1) a->qsel++;
    if ((p & B_UP) && a->qsel > 0) a->qsel--;
    if (p & B_R1) a->qsel += 8;
    if (p & B_L1) a->qsel -= 8;
    if (a->qsel >= n) a->qsel = n - 1;
    if (a->qsel < 0) a->qsel = 0;
    if (!n) return;
    if (p & B_CROSS) {
        if (a->qsel < a->nuq) play_queued(a, a->qsel);
        else {
            a->q_pos += a->qsel - a->nuq + 1;
            play_track(a, q_track(a, a->q_pos));
        }
        a->qsel = 0;
    } else if ((p & B_SQUARE) && a->qsel < a->nuq) {
        memmove(&a->uq[a->qsel], &a->uq[a->qsel + 1], sizeof a->uq[0] * (size_t)(--a->nuq - a->qsel));
        if (a->qsel && a->qsel >= queue_len(a)) a->qsel--;
    }
}

static void next_output(App *a, int dir, int64_t now);
static void lyrics_switch(App *a, int64_t now);
static void options_input(App *a, unsigned p, int64_t now)
{
    int dir = p & B_LEFT ? -1 : p & (B_RIGHT | B_CROSS) ? 1 : 0;
    if (p & B_DOWN) a->opt_sel = (a->opt_sel + 1) % OPT_COUNT;
    if (p & B_UP) a->opt_sel = (a->opt_sel + OPT_COUNT - 1) % OPT_COUNT;
    if (p & B_CIRCLE) a->opt = 0;
    if (!dir) return;
    switch (a->opt_sel) {
    case OPT_OUTPUT:
        next_output(a, dir, -1);
        break;
    case OPT_LYRICS: lyrics_switch(a, -1); break;
    case OPT_UPMIX: a->pl->upmix = !a->pl->upmix; break;
    case OPT_WAVES: a->react = (a->react + dir + 3) % 3; break;
    case OPT_SHUFFLE: a->shuffle = !a->shuffle; break;
    case OPT_REPEAT: a->repeat = !a->repeat; break;
    case OPT_VOLUME: a->pl->volume = fminf(1.0f, fmaxf(0.0f, a->pl->volume + 0.05f * dir)); break;
    case OPT_HISTORY:
        if (p & B_LEFT) break;
        hist_open(a);
        a->panel = 2;
        break;
    default:
        if (p & B_LEFT) break;
        ui_rescan(a);
        a->scan_manual = 1;
        a->opt = 0;
        toast(a, "Checking for new songs...", now);
    }
}

int ui_sideways(const App *a)
{
    if (a->nav || a->rc.open || a->cat == CAT_NOW) return 0;
    if (a->opt) return !a->panel && a->opt_sel == OPT_VOLUME;
    if (a->cat == CAT_SEARCH) return !a->in_results;
    return a->cat <= CAT_ARTISTS && (is_grid(&a->st[a->depth]) || (a->cat == CAT_HOME && !a->depth));
}

/* One press for the things that get changed most; `dir` is -1 or 1. */
static void next_output(App *a, int dir, int64_t now)
{
    static const char *say3[3] = {"Sound output: stereo", "Sound output: 5.1 surround", "Sound output: 7.1 surround"};
    a->pl->mode_req = (a->pl->mode_req + dir + 3) % 3;
    if (a->pl->mode_req) a->pl->upmix = 1; /* nearly all music is stereo: fill the other speakers */
    if (now >= 0) toast(a, say3[a->pl->mode_req], now);
}

static void lyrics_switch(App *a, int64_t now)
{
    a->lyr_on = !a->lyr_on;
    a->lyr_serial = -1;
    if (now >= 0) toast(a, a->lyr_on ? "Lyrics on" : "Lyrics off", now);
}

/* Asks for the playing song's lyrics and takes them over when they arrive. */
static void lyrics_tick(App *a)
{
    if (a->lyr_seen != a->lyr_done) {
        SYNC();
        a->lyr_seen = a->lyr_done;
        if (a->lyr_on && a->playing >= 0 && !strcmp(a->lyr_path, a->lib->t[a->playing].path)) {
            a->lyr = a->lyr_buf;
            a->lyr_cur = a->lyr_still = -2;
            a->lyr_fmt = 0;
            a->lyr_shift = 0;
            a->gen++;
        }
    }
    if (!a->lyr_on) {
        a->lyr.state = LY_NONE;
        return;
    }
    if (a->lyr_serial == a->play_serial || a->lyr_req != a->lyr_done || a->playing < 0) return;
    a->lyr_serial = a->play_serial;
    a->lyr.state = LY_NONE;
    a->lyr.n = 0;
    a->lyr_track = a->lib->t[a->playing];
    snprintf(a->lyr_path, sizeof a->lyr_path, "%s", a->lyr_track.path);
    SYNC();
    a->lyr_req++;
}

void ui_update(App *a, unsigned pressed, int64_t now)
{
    View *v;

    adopt_scan(a, now);
    adopt_art(a);

    slide(&a->nav_anim, a->nav);
    slide(&a->opt_anim, a->opt);
    thumbs_pump(&a->th, a->lib);
    lyrics_tick(a);
    home_build(a);

    wave_update(a, now);
    recap_tick(a, now);
    hist_tick(a, now);
    settings_watch(a, now);

    if (a->pl->ended) {
        a->pl->ended = 0;
        if (a->pl->open_failed) toast(a, "Can't open file - skipping", now);
        step_track(a, +1, now);
    }

    if (a->cat == CAT_NOW && !a->nav && !a->opt) { /* the buttons shown on the screen */
        if (pressed & B_R2) lyrics_switch(a, now);
        if (pressed & B_R3) {
            a->opt = a->panel = 1;
            a->qsel = 0;
            return;
        }
        if (pressed & B_L2) {
            a->react = (a->react + 2) % 3;
            toast(a, a->react == 2 ? "Background: full" : a->react ? "Background: half" : "Background: off", now);
        }
    } else {
        if (pressed & B_R2) switch_cat(a, (a->cat + 1) % CAT_COUNT);
        if (pressed & B_L2) switch_cat(a, (a->cat + CAT_COUNT - 1) % CAT_COUNT);
    }
    if (pressed & B_START) a->pl->paused = !a->pl->paused;
    if (pressed & B_SELECT) {
        next_output(a, 1, now);
    }
    if (pressed & B_L3) {
        a->pl->upmix = !a->pl->upmix;
        if (!a->pl->mode_req) toast(a, "This needs 5.1 or 7.1 output (SELECT)", now);
        else toast(a, a->pl->upmix ? "Upmix on: stereo songs use all speakers" : "Upmix off: stereo songs use the front two only", now);
    }

    if (a->opt) {
        if (a->panel == 2) hist_input(a, pressed, now);
        else if (a->panel) queue_input(a, pressed);
        else options_input(a, pressed, now);
        return;
    }
    if (a->nav) {
        nav_input(a, pressed);
        return;
    }
    if (a->cat == CAT_NOW) {
        if (pressed & B_CROSS) a->pl->paused = !a->pl->paused;
        if (pressed & B_RIGHT) step_track(a, +1, now);
        if (pressed & B_LEFT) step_track(a, -1, now);
        if (pressed & B_R1) player_request_seek(a->pl, player_target_ms(a->pl) + 10000);
        if (pressed & B_L1) player_request_seek(a->pl, player_target_ms(a->pl) - 10000);
        if (pressed & B_UP) a->pl->volume = fminf(1.0f, a->pl->volume + 0.05f);
        if (pressed & B_DOWN) a->pl->volume = fmaxf(0.0f, a->pl->volume - 0.05f);
        if (pressed & B_SQUARE) { a->shuffle = !a->shuffle; toast(a, a->shuffle ? "Shuffle on" : "Shuffle off", now); }
        if (pressed & B_CIRCLE) switch_cat(a, a->back_cat);
        if (pressed & B_TRI) { a->repeat = !a->repeat; toast(a, a->repeat ? "Repeat on" : "Repeat off", now); }
        return;
    }
    if ((pressed & B_TRI) && a->playing >= 0) {
        switch_cat(a, CAT_NOW);
        return;
    }
    if (a->cat == CAT_SEARCH) {
        search_input(a, pressed, now);
        return;
    }

    if (a->cat == CAT_RECAP) {
        recap_page_input(a, pressed, now);
        return;
    }

    if (a->cat == CAT_FOLDERS) {
        folder_input(a, pressed, now);
        return;
    }

    if (a->cat == CAT_HOME && a->depth == 0) {
        home_input(a, pressed, now);
        return;
    }
    v = &a->st[a->depth];
    if (is_grid(v)) {
        int i = v->lo + v->sel;
        if (pressed & B_CIRCLE) {
            if (a->depth > 0) a->depth--;
            else nav_open(a);
            return;
        }
        if (!view_count(v)) {
            if (pressed & B_LEFT) nav_open(a);
            return;
        }
        if (grid_move(&v->sel, view_count(v), pressed)) nav_open(a);
        if ((pressed & B_SQUARE) && v->kind == VK_ARTISTS) {
            const Artist *ar = &a->lib->ar[i];
            int lo = a->lib->aal[ar->album_start].start;
            play_range(a, lo, lo, lo + ar->count, 1);
        } else if (pressed & B_SQUARE) {
            const Album *al = v->by_artist ? &a->lib->aal[i] : &a->lib->al[i];
            play_range(a, al->start, al->start, al->start + al->count, v->by_artist);
        }
        if (pressed & B_R3) {
            const Album *al = v->kind == VK_ALBUMS && !v->by_artist ? &a->lib->al[i] : &a->lib->aal[v->kind == VK_ARTISTS ? a->lib->ar[i].album_start : i];
            queue_add(a, al->start, al->start + (v->kind == VK_ARTISTS ? a->lib->ar[i].count : al->count), v->kind == VK_ARTISTS || v->by_artist ? 2 : 0, now);
        }
        if (pressed & B_CROSS) open_item(a, v, i);
        return;
    }
    {
        int n = view_count(v);
        if ((pressed & B_DOWN) && v->sel < n - 1) v->sel++;
        if ((pressed & B_UP) && v->sel > 0) v->sel--;
        if (pressed & B_R1) v->sel = v->sel + 10 < n ? v->sel + 10 : (n > 0 ? n - 1 : 0);
        if (pressed & B_L1) v->sel = v->sel > 10 ? v->sel - 10 : 0;
        if (pressed & B_CIRCLE) {
            if (a->depth > 0) a->depth--;
            else nav_open(a);
            return;
        }
        if ((pressed & B_R3) && n > 0) queue_add(a, v->lo + v->sel, v->lo + v->sel + 1, v->by_artist ? 2 : 0, now);
        if ((pressed & B_SQUARE) && n > 0) shuffle_range(a, v->lo, v->hi, v->by_artist, now);
        if ((pressed & B_CROSS) && n > 0) play_range(a, v->lo + v->sel, v->lo, v->hi, v->by_artist);
        if (pressed & B_LEFT) nav_open(a);
    }
}

/* ------------------------------------------------------------------ draw */
/* Positions are in 1/720ths of the screen height, so 720p and 1080p look alike. */
typedef struct {
    int S, w, h;               /* S: 1 = 720p letters, 2 = 1080p letters */
    int bh, sh, th;            /* line heights */
    int cl, cr, top, bot;      /* content area */
    uint32_t acc;
    int ax, ay, as;            /* cover on Now Playing */
    int tx, tw, ty, map_w;     /* text column */
    int map_y, map_h;          /* speaker map */
    int by;                    /* progress bar */
    int lyr, cs;               /* lyrics showing?, size the cover is shown at */
} Geo;
#define U(n) ((n) * g->h / 720)

/* A list of rows on screen. */
typedef struct {
    int x, y, w, rowh, rows;
} ListG;

static int full_screen(const App *a) { return a->rc.open || a->cat == CAT_NOW; }

static Geo geometry(App *a, int w, int h)
{
    Geo q, *g = &q;
    memset(g, 0, sizeof *g);
    g->w = w;
    g->h = h;
    g->S = (h * 2 + 720) / 1440;
    if (g->S < 1) g->S = 1;
    gfx_set_scale(g->S);
    g->bh = gfx_line_h(FACE_BODY);
    g->sh = gfx_line_h(FACE_SMALL);
    g->th = gfx_line_h(FACE_TITLE);
    g->cl = U(140);
    g->cr = w - U(72);
    g->top = U(106);
    g->bot = a->playing >= 0 ? U(584) : U(646);
    g->acc = gfx_hsv(a->mood.hue, 0.26f * a->mood.sat, 1.0f);
    g->lyr = a->cat == CAT_NOW && a->lyr_on && a->lyr.state == LY_OK && a->playing >= 0;
    g->as = g->S > 1 ? ART_MAX : ART_SIZE;
    if (g->as > U(ART_SIZE)) g->as = U(ART_SIZE);
    g->ax = U(90);
    g->ay = (h - g->as) / 2 - U(24);
    g->tx = g->ax + g->as + U(64);
    g->tw = w - g->tx - U(90);
    g->ty = g->ay + U(4);
    g->map_w = U(150);
    g->by = g->ay + g->as - U(76);
    {
        int text = g->ty + 2 * g->sh + g->th + 2 * g->bh + U(32);
        if (g->by < text + U(36)) g->by = text + U(36);
    }
    /* between the title and the progress bar, with room for the dots' glow */
    g->map_y = g->ty + g->sh + g->th + U(34);
    g->map_h = g->by - U(30) - g->map_y;
    g->cs = g->as;
    if (g->lyr) { /* cover, title and progress on the left, lyrics on the right */
        g->cs = U(290);
        g->ay = U(70);
        g->tx = g->ax;
        g->tw = g->cs;
        g->ty = g->ay + g->cs + U(14);
        g->by = g->ty + 2 * g->bh + g->sh + U(16);
    }
    return q;
}

static ListG list_geo(const App *a, const Geo *g)
{
    ListG l;
    l.x = g->cl;
    l.y = g->top;
    l.w = U(706);
    l.rowh = U(58);
    if (a->cat == CAT_SEARCH) {
        l.x = g->cl + U(336);
        l.y = g->top + U(56);
        l.w = g->cr - l.x;
    } else if (a->cat == CAT_FOLDERS) l.rowh = U(46);
    else if (a->depth > 0) { /* album page */
        l.x = g->cl + U(350);
        l.y = U(52);
        l.w = g->cr - l.x;
        l.rowh = U(46);
    }
    l.rows = (g->bot - l.y) / l.rowh;
    if (l.rows < 1) l.rows = 1;
    return l;
}

#define COVER (U(156) & ~1)
#define PITCH ((g->cr - g->cl - COVER) / (GRID_COLS - 1))
#define GRID_H U(226)
#define HOME_H U(236)
static int grid_rows(const Geo *g) { int r = (g->bot + U(16) - g->top) / GRID_H; return r < 1 ? 1 : r; }
#define HOME_SHOWN 2

static void keep_visible(int *scroll, int sel, int rows)
{
    if (sel < *scroll) *scroll = sel;
    if (sel >= *scroll + rows) *scroll = sel - rows + 1;
}

/* Scrolls the current page to its selection. */
static void scroll_page(App *a, const Geo *g)
{
    View *v = &a->st[a->depth];
    ListG l = list_geo(a, g);
    if (a->cat == CAT_FOLDERS) keep_visible(&a->fst[a->fdepth].scroll, a->fst[a->fdepth].sel, l.rows);
    else if (a->cat == CAT_SEARCH) keep_visible(&a->rscroll, a->rsel, l.rows);
    else if (a->cat == CAT_HOME && !a->depth) {
        int last = home_rows(a) - 1 - HOME_SHOWN; /* the buttons stay at the top */
        if (a->hrow > 0) keep_visible(&a->htop, a->hrow - 1, HOME_SHOWN);
        else a->htop = 0;
        if (a->htop > last) a->htop = last > 0 ? last : 0;
    } else if (a->cat <= CAT_SONGS) {
        if (is_grid(v)) keep_visible(&v->scroll, v->sel / GRID_COLS, grid_rows(g));
        else keep_visible(&v->scroll, v->sel, l.rows);
    }
}

static void search_geo(const Geo *g, int *x, int *y, int *kw, int *kh)
{
    *x = g->cl;
    *y = g->top + U(56);
    *kw = U(49);
    *kh = (g->bot - *y) / (KEY_ROWS + 1);
    if (*kh > U(52)) *kh = U(52);
}

#define PILL_H U(44)
static int pill_w(const Geo *g, const char *s) { return gfx_text_w(FACE_BODY, s) + U(66); }
static const char *home_button(const App *a, int i, char *buf)
{
    if (i == 0) return "Shuffle all";
    sprintf(buf, "Your %d recap", a->rc.now.year ? a->rc.now.year : 2026);
    return a->rc.now.year ? buf : "Your recap";
}

/* Where the highlight belongs; 0 = nowhere. *kind: 0 row, 1 cover, 2 button, 3 round */
static int focus(App *a, const Geo *g, float *r, int *kind)
{
    const View *v = &a->st[a->depth];
    ListG l = list_geo(a, g);
    char buf[40];
    int row = -1;
    if (a->nav || a->opt || full_screen(a) || !a->lib->nt) return 0;
    *kind = 0;
    if (a->cat == CAT_HOME && !a->depth) {
        if (a->hrow == 0) {
            int x1 = g->cr - pill_w(g, home_button(a, 1, buf)), x0 = x1 - U(14) - pill_w(g, home_button(a, 0, buf));
            r[0] = a->hcol[0] ? x1 : x0;
            r[1] = U(44);
            r[2] = a->hcol[0] ? g->cr - x1 : x1 - U(14) - x0;
            r[3] = PILL_H;
            *kind = 2;
        } else {
            int col = a->hcol[home_list(a, a->hrow) + 1];
            r[0] = g->cl + (col < GRID_COLS ? col : GRID_COLS - 1) * PITCH;
            r[1] = g->top + (a->hrow - 1 - a->htop) * HOME_H + U(34);
            r[2] = r[3] = COVER;
            *kind = 1;
        }
        return 1;
    }
    if (a->cat == CAT_RECAP) return 0;
    if (a->cat == CAT_SEARCH && !a->in_results) {
        int x, y, kw, kh, last = a->ky == KEY_ROWS;
        search_geo(g, &x, &y, &kw, &kh);
        r[0] = x + (last ? a->kx / 2 * 2 : a->kx) * kw + U(3);
        r[1] = y + a->ky * kh + U(3);
        r[2] = (last ? 2 : 1) * kw - U(6);
        r[3] = kh - U(6);
        *kind = 2;
        return 1;
    }
    if (a->cat == CAT_SEARCH) row = a->rsel - a->rscroll;
    else if (a->cat == CAT_FOLDERS) row = a->nfe ? a->fst[a->fdepth].sel - a->fst[a->fdepth].scroll : -1;
    else if (!view_count(v)) return 0;
    else if (is_grid(v)) {
        r[0] = g->cl + v->sel % GRID_COLS * PITCH;
        r[1] = g->top + (v->sel / GRID_COLS - v->scroll) * GRID_H;
        r[2] = r[3] = COVER;
        *kind = v->kind == VK_ARTISTS ? 3 : 1;
        return 1;
    } else row = v->sel - v->scroll;
    if (row < 0) return 0;
    r[0] = l.x - U(8);
    r[1] = l.y + row * l.rowh;
    r[2] = l.w + U(8);
    r[3] = l.rowh;
    return 1;
}

static void fmt_format(const Track *t, char *out)
{
    sprintf(out, "FLAC  %d-bit / %.1f kHz / %s", t->bits, t->rate / 1000.0,
            t->channels == 1 ? "mono" : t->channels == 2 ? "stereo" : t->channels == 6 ? "5.1" : t->channels == 8 ? "7.1" : "multichannel");
}

static int is_hires(const Track *t) { return t->rate > 48000 || t->bits > 16; }

/* Top-down speaker layout with live per-channel levels. */
static void draw_speakers(App *a, Canvas *c, int x, int y, int w, int h, int S, uint32_t acc)
{
    static const float P8[8][2] = {{0.14f, 0.12f}, {0.86f, 0.12f}, {0.50f, 0.06f}, {0.50f, 0.52f},
                                   {0.18f, 0.92f}, {0.82f, 0.92f}, {0.04f, 0.52f}, {0.96f, 0.52f}};
    static const float P6[6][2] = {{0.14f, 0.12f}, {0.86f, 0.12f}, {0.50f, 0.06f}, {0.50f, 0.52f},
                                   {0.12f, 0.80f}, {0.88f, 0.80f}};
    int mode = a->pl->mode_cur, n = mode == 0 ? 2 : (mode == 1 ? 6 : 8), i;
    
    for (i = 0; i < n; i++) {
        float px = mode == 0 ? (i == 0 ? 0.14f : 0.86f) : (mode == 1 ? P6[i][0] : P8[i][0]);
        float py = mode == 0 ? 0.12f : (mode == 1 ? P6[i][1] : P8[i][1]);
        float lv = a->pl->level[i] * 4.0f, r;
        int al;
        if (lv > 1.0f) lv = 1.0f;
        r = (5.0f + 5.5f * lv) * S;
        al = 60 + (int)(195 * lv);
        gfx_circle(c, x + px * w, y + py * h, r + 4 * S * lv, acc, al / 4);
        gfx_circle(c, x + px * w, y + py * h, r, i == 3 ? 0xffd070 : 0xffffff, al);
    }
}


/* Text centred between x and x + w, shortened to fit. */
static void text_mid(Canvas *c, int x, int y, int w, int face, uint32_t rgb, int al, const char *s)
{
    int tw = gfx_text_w(face, s);
    gfx_text(c, tw < w ? x + (w - tw) / 2 : x, y, face, rgb, al, s, w);
}

/* A rounded label; returns its width. */
static int tag_w(const Geo *g, const char *s) { return gfx_hint(NULL, 0, 0, 0, 0, s) + U(24); }
static int tag(Canvas *c, const Geo *g, int x, int y, const char *s, int on)
{
    int w = tag_w(g, s), h = g->sh + U(8);
    gfx_round(c, x, y, w, h, h / 2, on ? g->acc : 0xffffff, on ? 90 : 26);
    gfx_hint(c, x + U(12), y + U(4), 0xffffff, on ? 255 : 170, s);
    return w;
}

static void cover(App *a, Canvas *c, const Geo *g, const Track *t, int x, int y, int size, int r)
{
    int want = size > COVER ? U(300) & ~1 : COVER;
    const uint32_t *px = thumb_get(&a->th, t, want);
    const uint16_t *tiny;
    if (!px && want != COVER && (px = thumb_get(&a->th, t, COVER)) != NULL) want = COVER;
    if (px) gfx_pic(c, x, y, size, px, want, r);
    else if ((tiny = thumb_tiny(&a->th, t)) != NULL) gfx_soft(c, x, y, size, tiny, TINY, r); /* until the sharp one is in */
    else {
        gfx_round(c, x, y, size, size, r, gfx_hsv((float)(hash_str(t->album) % 360), 0.35f, 0.75f), 60);
        gfx_icon(c, r >= size / 2 ? ICON_PERSON : ICON_NOTE, x + size / 2, y + size / 2, size / 5 < 48 ? size / 5 : 48, 0xffffff, 110);
    }
}

static const Track *album_track(const App *a, const Album *al, int by_artist)
{
    return &a->lib->t[by_artist ? a->lib->ao[al->start] : al->start];
}

static void length_text(char *out, int ms)
{
    int m = (ms + 30000) / 60000;
    if (m >= 60) sprintf(out, "%d h %d min", m / 60, m % 60);
    else sprintf(out, "%d min", m);
}

static void page_title(Canvas *c, const Geo *g, const char *title, const char *sub)
{
    int w = sub[0] ? gfx_text_w(FACE_SMALL, sub) : 0, x = g->cl, room = g->cr - g->cl - w - U(230), tw = gfx_text_w(FACE_TITLE, title);
    gfx_text(c, x, U(34), FACE_TITLE, 0xffffff, 255, title, room);
    if (tw > room) tw = room;
    gfx_text(c, x + tw + U(18), U(34) + g->th - g->sh - U(10), FACE_SMALL, 0xffffff, 160, sub, 0);
}

static void scrollbar(Canvas *c, const Geo *g, int x, int y, int h, int rows, int n, int scroll)
{
    int len;
    if (n <= rows) return;
    len = h * rows / n;
    if (len < U(24)) len = U(24);
    gfx_round(c, x, y, U(4), h, U(2), 0xffffff, 26);
    gfx_round(c, x, y + (h - len) * scroll / (n - rows), U(4), len, U(2), g->acc, 200);
}

static void still_grid(App *a, Canvas *c, const Geo *g)
{
    View *v = &a->st[a->depth];
    int rows = grid_rows(g), n = view_count(v), i;
    char buf[64];
    if (a->depth > 0) {
        const Artist *ar = &a->lib->ar[a->st[a->depth - 1].lo + a->st[a->depth - 1].sel];
        sprintf(buf, "%d album%s, %d song%s", ar->album_count, ar->album_count == 1 ? "" : "s", ar->count, ar->count == 1 ? "" : "s");
        page_title(c, g, ar->name, buf);
    } else {
        sprintf(buf, "%d", n);
        page_title(c, g, v->kind == VK_ARTISTS ? "Artists" : "Albums", buf);
    }
    for (i = v->scroll * GRID_COLS; i < n && i < (v->scroll + rows) * GRID_COLS; i++) {
        int x = g->cl + i % GRID_COLS * PITCH, y = g->top + (i / GRID_COLS - v->scroll) * GRID_H, tw = PITCH - U(12), tx = x - (tw - COVER) / 2;
        if (v->kind == VK_ARTISTS) {
            const Artist *ar = &a->lib->ar[v->lo + i];
            cover(a, c, g, &a->lib->t[a->lib->ao[ar->start]], x, y, COVER, COVER / 2);
            sprintf(buf, "%d song%s", ar->count, ar->count == 1 ? "" : "s");
            text_mid(c, tx, y + COVER + U(9), tw, FACE_SMALL, 0xffffff, 255, ar->name);
            text_mid(c, tx, y + COVER + U(9) + g->sh, tw, FACE_SMALL, 0xffffff, 150, buf);
        } else {
            const Album *al = v->by_artist ? &a->lib->aal[v->lo + i] : &a->lib->al[v->lo + i];
            cover(a, c, g, album_track(a, al, v->by_artist), x, y, COVER, U(8));
            if (a->depth && al->year) sprintf(buf, "%d", al->year);
            else if (a->depth) sprintf(buf, "%d song%s", al->count, al->count == 1 ? "" : "s");
            gfx_text(c, x, y + COVER + U(9), FACE_SMALL, 0xffffff, 255, al->name, COVER);
            gfx_text(c, x, y + COVER + U(9) + g->sh, FACE_SMALL, 0xffffff, 150, a->depth ? buf : al->artist, COVER);
        }
    }
    scrollbar(c, g, g->cr + U(18), g->top, rows * GRID_H - U(20), rows, (n + GRID_COLS - 1) / GRID_COLS, v->scroll);
}

static void still_home(App *a, Canvas *c, const Geo *g)
{
    static const char *names[HOME_LISTS] = {"Jump back in", "Most played this year", "Newly added"};
    int i, r, x, hour = a->rc.clock ? a->rc.tm.tm_hour : -1;
    char buf[40];
    page_title(c, g, hour < 0 ? "Home" : hour < 5 ? "Good night" : hour < 12 ? "Good morning" : hour < 18 ? "Good afternoon" : "Good evening", "");
    for (i = 1, x = g->cr; i >= 0; i--) { /* buttons, right to left */
        const char *s = home_button(a, i, buf);
        int w = pill_w(g, s);
        x -= w;
        gfx_round(c, x, U(44), w, PILL_H, PILL_H / 2, 0xffffff, 30);
        gfx_icon(c, i ? ICON_STAR : ICON_PLAY, x + U(27), U(44) + PILL_H / 2, U(11), g->acc, 255);
        gfx_text(c, x + U(46), U(44) + (PILL_H - g->bh) / 2, FACE_BODY, 0xffffff, 240, s, 0);
        x -= U(14);
    }
    for (r = 0; r < HOME_SHOWN && a->htop + r + 1 < home_rows(a); r++) {
        int l = home_list(a, a->htop + r + 1), col = a->hcol[l + 1], first = col < GRID_COLS ? 0 : col - GRID_COLS + 1, y = g->top + r * HOME_H;
        gfx_text(c, g->cl, y - U(2), FACE_BODY, 0xffffff, 230, names[l], 0);
        for (i = 0; i < GRID_COLS && first + i < a->nhome[l]; i++) {
            const Album *al = &a->lib->al[a->home[l][first + i]];
            x = g->cl + i * PITCH;
            cover(a, c, g, album_track(a, al, 0), x, y + U(34), COVER, U(8));
            gfx_text(c, x, y + U(34) + COVER + U(8), FACE_SMALL, 0xffffff, 220, al->name, COVER);
        }
    }
}

/* One line of a list; the highlight itself is drawn by draw_moving. */
static void row_text(Canvas *c, const Geo *g, const ListG *l, int i, int x, const char *title, const char *sub, int ms)
{
    int y = l->y + i * l->rowh, rw;
    char tm[16];
    gfx_time(tm, ms);
    rw = ms >= 0 ? gfx_text_w(FACE_SMALL, tm) : 0;
    if (sub) {
        gfx_text(c, x, y + (l->rowh - g->bh - g->sh) / 2, FACE_BODY, 0xffffff, 245, title, l->x + l->w - x - rw - U(30));
        gfx_text(c, x, y + (l->rowh - g->bh - g->sh) / 2 + g->bh - U(1), FACE_SMALL, 0xffffff, 155, sub, l->x + l->w - x - rw - U(30));
    } else gfx_text(c, x, y + (l->rowh - g->bh) / 2, FACE_BODY, 0xffffff, 245, title, l->x + l->w - x - rw - U(30));
    if (ms >= 0) gfx_text(c, l->x + l->w - rw - U(12), y + (l->rowh - g->sh) / 2, FACE_SMALL, 0xffffff, 160, tm, 0);
}

static void song_row(App *a, Canvas *c, const Geo *g, const ListG *l, int i, const Track *t)
{
    int s = l->rowh - U(12);
    char buf[180];
    cover(a, c, g, t, l->x, l->y + i * l->rowh + U(6), s, U(5));
    snprintf(buf, sizeof buf, "%s  \xb7  %s", t->artist, t->album);
    row_text(c, g, l, i, l->x + s + U(16), t->title, buf, t->dur_ms);
}

/* Details of the selected song at the right side. */
static void song_card(App *a, Canvas *c, const Geo *g, const Track *t)
{
    int x = g->cl + U(746), w = g->cr - x, y = g->top, in = x + U(18), tw = w - U(36), s = U(156), end = g->bot;
    const char *base = strrchr(t->path, '/');
    char buf[160];
    gfx_round(c, x, y, w, end - y, U(14), 0x000000, 80);
    cover(a, c, g, t, in, y + U(18), s, U(8));
    if (is_hires(t)) tag(c, g, in + s + U(14), y + U(18), "Hi-Res", 1);
    y += s + U(28);
    gfx_text(c, in, y, FACE_BODY, 0xffffff, 255, t->title, tw);
    gfx_text(c, in, y += g->bh, FACE_BODY, g->acc, 255, t->artist, tw);
    y += g->bh;
#define LINE(...) do { snprintf(buf, sizeof buf, __VA_ARGS__); if (buf[0] && y + g->sh + U(10) <= end) { gfx_text(c, in, y, FACE_SMALL, 0xffffff, 200, buf, tw); y += g->sh + U(2); } } while (0)
    LINE("%s", t->album);
    if (t->year && t->genre[0]) LINE("%d  \xb7  %s", t->year, t->genre);
    else if (t->year) LINE("%d", t->year);
    else LINE("%s", t->genre);
    y += U(6);
    {
        char f[80];
        fmt_format(t, f);
        LINE("%s", f + 6);
    }
    if (t->albumartist[0] && strcmp(t->albumartist, t->artist)) LINE("Album by %s", t->albumartist);
    if (t->track && t->disc) LINE("Track %d, disc %d", t->track, t->disc);
    else if (t->track) LINE("Track %d", t->track);
    {
        char f[160];
        if (!base) base = t->path - 1;
        lib_latin1(base + 1, (int)strlen(base + 1), f, sizeof f);
        LINE("%s", f);
    }
}

static void still_songs(App *a, Canvas *c, const Geo *g)
{
    View *v = &a->st[0];
    ListG l = list_geo(a, g);
    int i, n = view_count(v);
    char buf[64], len[32];
    int64_t ms = 0;
    for (i = 0; i < a->lib->nal; i++) ms += a->lib->al[i].dur_ms;
    sprintf(len, "%d hours", (int)(ms / 3600000));
    if (ms < 7200000) length_text(len, (int)ms);
    sprintf(buf, "%d  \xb7  %s", n, len);
    page_title(c, g, "Songs", buf);
    for (i = 0; i < l.rows && v->scroll + i < n; i++) song_row(a, c, g, &l, i, &a->lib->t[v->lo + v->scroll + i]);
    scrollbar(c, g, l.x + l.w + U(14), l.y, l.rows * l.rowh, l.rows, n, v->scroll);
    if (n) song_card(a, c, g, &a->lib->t[v->lo + v->sel]);
}

static void still_album(App *a, Canvas *c, const Geo *g)
{
    View *v = &a->st[a->depth];
    ListG l = list_geo(a, g);
    const Track *t0 = &a->lib->t[v->by_artist ? a->lib->ao[v->lo] : v->lo];
    int i, n = view_count(v), y = U(52), s = U(300), ms = 0, mixed = 0, hires = 0, x = g->cl;
    char buf[160], len[32];
    for (i = v->lo; i < v->hi; i++) {
        const Track *t = &a->lib->t[v->by_artist ? a->lib->ao[i] : i];
        ms += t->dur_ms;
        mixed |= strcmp(t->artist, t0->artist) != 0;
        hires |= is_hires(t);
    }
    cover(a, c, g, t0, x, y, s, U(12));
    y += s + U(14);
    gfx_text(c, x, y, FACE_BODY, 0xffffff, 255, t0->album, s);
    y += g->bh;
    gfx_text(c, x, y, FACE_BODY, g->acc, 255, mixed && t0->albumartist[0] ? t0->albumartist : mixed ? "Various artists" : t0->artist, s);
    y += g->bh + U(6);
    length_text(len, ms);
    if (t0->year) snprintf(buf, sizeof buf, "%d  \xb7  %d song%s  \xb7  %s", t0->year, n, n == 1 ? "" : "s", len);
    else snprintf(buf, sizeof buf, "%d song%s  \xb7  %s", n, n == 1 ? "" : "s", len);
    gfx_text(c, x, y, FACE_SMALL, 0xffffff, 190, buf, s);
    y += g->sh + U(4);
    fmt_format(t0, buf);
    if (!hires) gfx_text(c, x, y, FACE_SMALL, 0xffffff, 190, buf + 6, s);
    else gfx_text(c, x + tag(c, g, x, y, "Hi-Res", 1) + U(10), y + U(4), FACE_SMALL, 0xffffff, 190, buf + 6, s - U(90));
    for (i = 0; i < l.rows && v->scroll + i < n; i++) {
        int p = v->lo + v->scroll + i, k = v->by_artist ? a->lib->ao[p] : p;
        const Track *t = &a->lib->t[k];
        if (mixed) snprintf(buf, sizeof buf, "%s  \xb7  %s", t->title, t->artist);
        else snprintf(buf, sizeof buf, "%s", t->title);
        row_text(c, g, &l, i, l.x + U(52), buf, NULL, t->dur_ms);
        sprintf(len, "%d", t->track ? t->track : p - v->lo + 1);
        if (k != a->playing) gfx_text(c, l.x + U(30) - gfx_text_w(FACE_SMALL, len), l.y + i * l.rowh + (l.rowh - g->sh) / 2, FACE_SMALL, 0xffffff, 150, len, 0);
    }
    scrollbar(c, g, g->cr + U(14), l.y, l.rows * l.rowh, l.rows, n, v->scroll);
}

static void still_folders(App *a, Canvas *c, const Geo *g)
{
    ListG l = list_geo(a, g);
    int d = a->fdepth, i, len, sel = a->fst[d].sel, scroll = a->fst[d].scroll;
    char name[240], buf[80];
    if (a->fst[d].len < 0) strcpy(name, "Folders");
    else {
        const Track *t = &a->lib->t[a->lib->fo[a->fst[d].lo]];
        char *p;
        lib_latin1(t->path, a->fst[d].len, name, sizeof name);
        if (d == 0) strcpy(name, "Folders");
        else if ((p = strrchr(name, '/')) != NULL) memmove(name, p + 1, strlen(p));
    }
    len = a->fst[d].hi - a->fst[d].lo;
    sprintf(buf, "%d song%s", len, len == 1 ? "" : "s");
    page_title(c, g, name, buf);
    for (i = 0; i < l.rows && scroll + i < a->nfe; i++) {
        int r = scroll + i, k = a->lib->fo[a->fe_lo[r]], y = l.y + i * l.rowh;
        const Track *t = &a->lib->t[k];
        if (r < a->nfd) {
            int n = a->fe_hi[r] - a->fe_lo[r], w;
            folder_name(a, r, name, sizeof name, &len);
            row_text(c, g, &l, i, l.x + U(52), name, NULL, -1);
            sprintf(buf, "%d song%s", n, n == 1 ? "" : "s");
            w = gfx_text_w(FACE_SMALL, buf);
            gfx_text(c, l.x + l.w - w - U(12), y + (l.rowh - g->sh) / 2, FACE_SMALL, 0xffffff, 160, buf, 0);
            gfx_icon(c, ICON_FOLDER, l.x + U(24), y + l.rowh / 2, U(11), g->acc, 235);
        } else {
            row_text(c, g, &l, i, l.x + U(52), t->title, NULL, t->dur_ms);
            if (k != a->playing) gfx_icon(c, ICON_NOTE, l.x + U(24), y + l.rowh / 2, U(10), 0xffffff, 130);
        }
    }
    scrollbar(c, g, l.x + l.w + U(14), l.y, l.rows * l.rowh, l.rows, a->nfe, scroll);
    if (sel >= a->nfe) return;
    if (sel >= a->nfd) song_card(a, c, g, &a->lib->t[a->lib->fo[a->fe_lo[sel]]]);
    else { /* a folder: up to four of the covers in it */
        int x = g->cl + U(746), w = g->cr - x, in = x + U(18), tw = w - U(36), y = g->top, n = 0, k, ms = 0;
        const Track *pic[4];
        gfx_round(c, x, y, w, g->bot - y, U(14), 0x000000, 80);
        for (k = a->fe_lo[sel]; k < a->fe_hi[sel]; k++) {
            const Track *t = &a->lib->t[a->lib->fo[k]];
            ms += t->dur_ms / 1000;
            for (i = 0; i < n && thumb_key(pic[i]) != thumb_key(t); i++) {}
            if (i == n && n < 4 && t->has_art) pic[n++] = t;
        }
        if (n < 4 && n > 1) n = 1;
        if (n == 0) pic[n++] = &a->lib->t[a->lib->fo[a->fe_lo[sel]]];
        for (i = 0; i < n; i++)
            if (n == 1) cover(a, c, g, pic[0], in, y + U(18), U(156), U(8));
            else cover(a, c, g, pic[i], in + i % 2 * U(80), y + U(18) + i / 2 * U(80), U(76), U(6));
        y += U(156 + 30);
        folder_name(a, sel, name, sizeof name, &len);
        gfx_text(c, in, y, FACE_BODY, 0xffffff, 255, name, tw);
        y += g->bh + U(4);
        n = a->fe_hi[sel] - a->fe_lo[sel];
        length_text(name, ms < 2000000 ? ms * 1000 : 0);
        if (ms >= 2000000) sprintf(name, "%d hours", ms / 3600);
        sprintf(buf, "%d song%s  \xb7  %s", n, n == 1 ? "" : "s", name);
        gfx_text(c, in, y, FACE_SMALL, 0xffffff, 190, buf, tw);
        y += g->sh + U(14);
        gfx_hint(c, in, y, 0xffffff, 220, "\1 Open");
        gfx_hint(c, in, y + g->sh + U(6), 0xffffff, 220, "\3 Play everything in it");
    }
}

static void still_search(App *a, Canvas *c, const Geo *g)
{
    static const char *wide[3] = {"Space", "Delete", "Clear"};
    int x, y, kw, kh, i;
    char buf[80];
    ListG l = list_geo(a, g);
    page_title(c, g, "Search", "");
    search_geo(g, &x, &y, &kw, &kh);
    gfx_round(c, x + U(3), g->top, 6 * kw - U(6), U(44), U(10), 0x000000, 110);
    gfx_icon(c, ICON_SEARCH, x + U(24), g->top + U(22), U(10), 0xffffff, 170);
    snprintf(buf, sizeof buf, "%s_", a->query);
    gfx_text(c, x + U(44), g->top + (U(44) - g->bh) / 2, FACE_BODY, 0xffffff, 255, buf, 0);
    for (i = 0; i < KEY_COLS * KEY_ROWS + 3; i++) {
        int last = i >= KEY_COLS * KEY_ROWS, col = last ? (i - KEY_COLS * KEY_ROWS) * 2 : i % KEY_COLS;
        int row = last ? KEY_ROWS : i / KEY_COLS, w = last ? 2 * kw : kw, f = last ? FACE_SMALL : FACE_BODY;
        char k[2] = {0, 0};
        const char *s = k;
        if (last) s = wide[col / 2];
        else k[0] = (char)(KEYS[i] >= 'a' ? KEYS[i] - 32 : KEYS[i]);
        gfx_round(c, x + col * kw + U(3), y + row * kh + U(3), w - U(6), kh - U(6), U(8), 0xffffff, 24);
        gfx_text(c, x + col * kw + (w - gfx_text_w(f, s)) / 2, y + row * kh + (kh - gfx_line_h(f)) / 2, f, 0xffffff, 235, s, 0);
    }
    if (!a->qlen) strcpy(buf, "Type part of a title, artist or album");
    else if (!a->nres) strcpy(buf, "Nothing found");
    else snprintf(buf, sizeof buf, "%d%s result%s", a->nres, a->nres == MAX_RESULTS ? "+" : "", a->nres == 1 ? "" : "s");
    gfx_text(c, l.x, g->top + (U(44) - g->bh) / 2, FACE_BODY, g->acc, 255, buf, l.w);
    for (i = 0; i < l.rows && a->rscroll + i < a->nres; i++) song_row(a, c, g, &l, i, &a->lib->t[a->res[a->rscroll + i]]);
    scrollbar(c, g, g->cr + U(14), l.y, l.rows * l.rowh, l.rows, a->nres, a->rscroll);
}

static void still_recap(App *a, Canvas *c, const Geo *g)
{
    const Recap *r = &a->rc;
    int x = g->cl, y = U(96), year = r->nyears ? r->years[r->sel] : 0, i;
    int mins = (int)(stats_total(&r->now) / 60000), live = year == r->now.year;
    char buf[160];
    if (!r->nyears) return;
    snprintf(buf, sizeof buf, "%d", year);
    gfx_text(c, x, y, FACE_HUGE, 0xffffff, 255, buf, 0);
    y += gfx_line_h(FACE_HUGE);
    gfx_text(c, x, y, FACE_TITLE, 0xffffff, 255, live ? "Your year in music so far" : "Your year in music", 0);
    y += g->th + U(8);
    if (live && mins < RECAP_MIN_MS / 60000) snprintf(buf, sizeof buf, "Opens after 10 minutes of music. So far: %d", mins);
    else if (live && mins >= 1000) snprintf(buf, sizeof buf, "%d,%03d minutes and counting", mins / 1000, mins % 1000);
    else if (live) snprintf(buf, sizeof buf, "%d minute%s and counting", mins, mins == 1 ? "" : "s");
    else snprintf(buf, sizeof buf, "Finished and kept for you");
    gfx_text(c, x, y, FACE_BODY, g->acc, 255, buf, 0);
    if (!live || mins >= RECAP_MIN_MS / 60000) {
        y += g->bh + U(24);
        i = pill_w(g, "Play your recap");
        gfx_round(c, x, y, i, PILL_H, PILL_H / 2, g->acc, 90);
        gfx_icon(c, ICON_B_CROSS, x + U(27), y + PILL_H / 2, U(12), 0xffffff, 255);
        gfx_text(c, x + U(46), y + (PILL_H - g->bh) / 2, FACE_BODY, 0xffffff, 255, "Play your recap", 0);
    }
    for (i = 0; r->nyears > 1 && i < r->nyears && i < 8; i++) { /* year picker */
        int py = U(110) + i * (g->bh + U(16)), w;
        snprintf(buf, sizeof buf, "%d", r->years[i]);
        w = gfx_text_w(FACE_BODY, buf);
        if (i == r->sel) gfx_round(c, g->cr - w - U(36), py - U(5), w + U(36), g->bh + U(10), (g->bh + U(10)) / 2, g->acc, 90);
        gfx_text(c, g->cr - w - U(18), py, FACE_BODY, 0xffffff, i == r->sel ? 255 : 140, buf, 0);
    }
}

static int art_coming(const App *a) { return a->art_repost || a->art_req != a->art_done || a->art_seen != a->art_done; }

/* What is on, each with the button that changes it. Wraps to a second row
 * instead of running into anything. */
static void controls(App *a, Canvas *c, const Geo *g, const Track *t, int x0, int y, int w)
{
    char s[8][64];
    int on[8], n = 0, i, x = x0, gap = U(8);
    snprintf(s[n], 64, "\3 Shuffle"); on[n++] = a->shuffle;
    snprintf(s[n], 64, "\4 Repeat"); on[n++] = a->repeat;
    if (a->lyr_on && a->lyr.state != LY_OK) {
        static const char *why[] = {"No lyrics found", "", "Lyrics in another alphabet", "Instrumental", "Lyrics: no connection", "Lyrics: check the PS3's date"};
        snprintf(s[n], 64, "R2 %s", a->lyr_req != a->lyr_done || a->lyr_seen != a->lyr_done || a->lyr_serial != a->play_serial ? "Looking for lyrics..." : why[a->lyr.state]);
    }
    else snprintf(s[n], 64, "R2 Lyrics");
    on[n++] = a->lyr_on && a->lyr.state == LY_OK;
    if (a->nuq) snprintf(s[n], 64, "R3 Queue: %d added", a->nuq);
    else snprintf(s[n], 64, "R3 Queue");
    on[n++] = a->nuq > 0;
    snprintf(s[n], 64, "L2 Waves %s", a->react == 2 ? "full" : a->react ? "half" : "off"); on[n++] = a->react > 0;
    snprintf(s[n], 64, "SELECT %s%s", MODE_NAME[a->pl->mode_cur], a->pl->mode_cur != a->pl->mode_req ? " (switching)" : ""); on[n++] = a->pl->mode_cur > 0;
    if (a->pl->mode_cur && t->channels <= 2) { snprintf(s[n], 64, "L3 %s", a->pl->upmix ? "All speakers" : "Front two only"); on[n++] = a->pl->upmix; }
    snprintf(s[n], 64, "Up/Down Volume %d%%", (int)(a->pl->volume * 100 + 0.5f)); on[n++] = 0;
    for (i = 0; i < n; i++) {
        int tw = tag_w(g, s[i]);
        if (x > x0 && x + tw > x0 + w) {
            x = x0;
            y += g->sh + U(16);
        }
        x += tag(c, g, x, y, s[i], on[i]) + gap;
    }
}

static void still_now(App *a, Canvas *c, const Geo *g)
{
    const Track *t = a->playing >= 0 ? &a->lib->t[a->playing] : NULL;
    int tx = g->tx, y, x, narrow = g->tw - g->map_w - U(24), qw;
    char buf[200];
    if (t && a->art_ok && a->art_have == g->cs) gfx_image(c, g->ax, g->ay, a->art_have, a->art);
    else if (t && a->art_ok) gfx_pic(c, g->ax, g->ay, g->cs, a->art, a->art_have, U(10));
    else if (t && t->has_art && art_coming(a)) cover(a, c, g, t, g->ax, g->ay, g->cs, 0); /* small preview first */
    else gfx_disc(c, g->ax + g->cs / 2, g->ay + g->cs / 2, g->cs / 2, (int)a->mood.hue);
    if (!t) {
        gfx_text(c, tx, g->ty + U(90), FACE_TITLE, 0xffffff, 255, "Nothing playing", g->tw);
        gfx_text(c, tx, g->ty + U(100) + g->th, FACE_BODY, g->acc, 255, "Pick something from Home or Albums.", g->tw);
        return;
    }
    if (g->lyr) {
        gfx_text(c, tx, g->ty, FACE_BODY, 0xffffff, 255, t->title, g->tw);
        gfx_text(c, tx, g->ty + g->bh, FACE_BODY, g->acc, 255, t->artist, g->tw);
        gfx_text(c, tx, g->ty + 2 * g->bh + U(2), FACE_SMALL, 0xffffff, 180, t->album, g->tw);
        if (!a->lyr.timed) gfx_text(c, g->ax + g->cs + U(70), U(36), FACE_SMALL, 0xffffff, 130, "These lyrics have no times, so they follow along roughly.", 0);
        if (a->lyr.online) gfx_text(c, g->w - g->ax - gfx_text_w(FACE_SMALL, "Lyrics from LRCLIB"), U(36), FACE_SMALL, 0xffffff, 110, "Lyrics from LRCLIB", 0);
        controls(a, c, g, t, g->ax, U(576), g->w - 2 * g->ax);
        return;
    }
    if (a->uq_now || a->q_hi <= a->q_lo) strcpy(buf, "From your queue");
    else snprintf(buf, sizeof buf, "%d of %d", a->q_pos - a->q_lo + 1, a->q_hi - a->q_lo);
    qw = gfx_text_w(FACE_SMALL, buf);
    gfx_text(c, tx + g->tw - qw, g->ty + U(2), FACE_SMALL, 0xffffff, 170, buf, 0);
    x = tx + (SPEC_BANDS * 6 + 10) * g->S;
    gfx_text(c, x, g->ty + U(2), FACE_SMALL, g->acc, 255, a->pl->paused ? "PAUSED" : "PLAYING", 0);
    if (is_hires(t)) tag(c, g, x + gfx_text_w(FACE_SMALL, "PLAYING") + U(14), g->ty - U(2), "Hi-Res", 1);
    y = g->ty + g->sh + U(10);
    gfx_text(c, tx, y, FACE_TITLE, 0xffffff, 255, t->title, g->tw);
    y += g->th + U(4);
    gfx_text(c, tx, y, FACE_BODY, g->acc, 255, t->artist, narrow);
    y += g->bh + U(2);
    if (t->year) snprintf(buf, sizeof buf, "%s  (%d)", t->album, t->year);
    else snprintf(buf, sizeof buf, "%s", t->album);
    gfx_text(c, tx, y, FACE_BODY, 0xffffff, 215, buf, narrow);
    y += g->bh + U(8);
    fmt_format(t, buf);
    if (t->genre[0]) { strcat(buf, "  \xb7  "); strncat(buf, t->genre, 30); }
    gfx_text(c, tx, y, FACE_SMALL, 0xffffff, 200, buf, narrow);
    controls(a, c, g, t, tx, g->by + U(26) + g->sh, g->tw);
}

/* Splits a line that is too wide at the best space; returns the first part's
 * length, or the whole length if it fits. */
static int split_line(const char *s, int w)
{
    char t[128];
    int n = (int)strlen(s), i, best = 0, total = gfx_text_w(FACE_LYRIC, s);
    if (total <= w) return n;
    for (i = 1; i < n && i < 127; i++) {
        if (s[i] != ' ') continue;
        memcpy(t, s, i);
        t[i] = 0;
        if (gfx_text_w(FACE_LYRIC, t) > w) break;
        best = i;
        if (gfx_text_w(FACE_LYRIC, t) * 2 >= total) break; /* halves of about the same length read best */
    }
    return best ? best : n;
}

/* The lyrics page. The text sits in the cached layer like everything else that
 * stands still; only while it scrolls to the next line is it drawn every frame,
 * then without shadows and on both of the CPU's threads. */
#define LYR_X (g->ax + g->cs + U(70))
#define LYR_W (g->w - LYR_X - U(80))
#define LYR_TOP U(84)
#define LYR_BOT U(556)

typedef struct {
    Canvas *c;
    uint32_t acc;
    int n, x, w, row;
    volatile int next;
    struct { const char *s; int brk, y, al; } l[24];
} LyrJob;

static void lyrics_draw(void *arg)
{
    LyrJob *j = arg;
    int i;
    while ((i = __sync_fetch_and_add(&j->next, 1)) < j->n) {
        const char *s = j->l[i].s;
        char t[128];
        int brk = j->l[i].brk;
        if (!s[0]) { /* music only */
            gfx_text(j->c, j->x, j->l[i].y, FACE_LYRIC, j->acc, j->l[i].al * 3 / 4, "\xb7  \xb7  \xb7", 0);
            continue;
        }
        memcpy(t, s, brk);
        t[brk] = 0;
        gfx_text(j->c, j->x, j->l[i].y, FACE_LYRIC, 0xffffff, j->l[i].al, t, j->w);
        if (s[brk]) gfx_text(j->c, j->x, j->l[i].y + j->row, FACE_LYRIC, 0xffffff, j->l[i].al, s + brk + 1, j->w);
    }
}

static int lyr_height(const App *a, const Geo *g, int i)
{
    int row = gfx_line_h(FACE_LYRIC) + U(3);
    return (a->lyr.line[i][a->lyr_brk[i]] ? 2 * row : row) + U(17);
}

static void lyrics_lines(App *a, const Geo *g, Canvas *c, LyrJob *j)
{
    const Lyrics *l = &a->lyr;
    int i = a->lyr_cur < 0 ? 0 : a->lyr_cur, top = LYR_TOP, bot = LYR_BOT, y = top + (bot - top) * 34 / 100 + (int)a->lyr_shift;
    j->c = c;
    j->acc = g->acc;
    j->x = LYR_X;
    j->w = LYR_W;
    j->row = gfx_line_h(FACE_LYRIC) + U(3);
    j->n = j->next = 0;
    while (i > 0 && y > top) {
        i--;
        y -= lyr_height(a, g, i);
    }
    for (; i < l->n && y < bot && j->n < 24; i++) {
        int h = lyr_height(a, g, i), al = !l->timed ? 215 : i == a->lyr_cur ? 255 : i < a->lyr_cur ? 80 : 125, edge = y - top < bot - y - h ? y - top : bot - y - h;
        if (edge > 0) {
            if (edge < U(40)) al = al * edge / U(40);
            if (al > 4) {
                j->l[j->n].s = l->line[i];
                j->l[j->n].brk = a->lyr_brk[i];
                j->l[j->n].y = y;
                j->l[j->n++].al = al;
            }
        }
        y += h;
    }
}

/* Before the frame is put together: moves on, and updates the layer. */
static void lyrics_step(App *a, const Geo *g)
{
    const Lyrics *l = &a->lyr;
    int cur = lyrics_at(l, a->pl->pos_ms, a->pl->dur_ms), fmt = a->lyr_seen * 4 + g->S, i;
    if (fmt != a->lyr_fmt) {
        a->lyr_fmt = fmt;
        for (i = 0; i < l->n; i++) a->lyr_brk[i] = (short)split_line(l->line[i], LYR_W);
    }
    if (cur != a->lyr_cur) {
        a->lyr_shift = cur == a->lyr_cur + 1 && cur > 0 ? a->lyr_shift + lyr_height(a, g, cur - 1) : 0; /* a seek jumps */
        a->lyr_cur = cur;
    }
    a->lyr_shift *= 0.78f;
    if (a->lyr_shift < 1.0f) a->lyr_shift = 0;
    if (a->opt || a->opt_anim > 0) return; /* the panel is in the layer now, over this */
    if (a->lyr_still != -2 && (a->lyr_still != cur || a->lyr_shift > 0)) {
        gfx_erase(&a->layer, LYR_X, LYR_TOP, LYR_W + 4 * g->S, LYR_BOT - LYR_TOP);
        a->lyr_still = -2;
    }
    if (a->lyr_still == -2 && a->lyr_shift == 0) {
        static LyrJob j;
        lyrics_lines(a, g, &a->layer, &j);
        lyrics_draw(&j);
        a->lyr_still = cur;
    }
}

static void lyrics_scroll(App *a, Canvas *c, const Geo *g)
{
    static LyrJob j;
    if (a->lyr_still != -2) return;
    lyrics_lines(a, g, c, &j);
    gfx_shadow = 0;
    if (gfx_run2) gfx_run2(lyrics_draw, &j);
    else lyrics_draw(&j);
    gfx_shadow = 1;
}

static int show_scan(const App *a) { return a->lib->nt == 0 && a->scan_busy; }

/* ----------------------------------------------------------------- menus */
#define NAV_ROW U(51)
#define NAV_TOP (g->h / 2 - (CAT_COUNT + 2) * NAV_ROW / 2)
/* How far the one-time pass over all covers is, in percent; 0 = not running. */
static int covers_left(const App *a)
{
    return a->th.ahead_size && a->th.cursor < a->lib->nt && a->th.cursor > 0 ? 1 + 99 * a->th.cursor / a->lib->nt : 0;
}

static void draw_nav(App *a, Canvas *c, const Geo *g, float k)
{
    static const char *names[CAT_COUNT + 2] = {"Home", "Albums", "Artists", "Songs", "Folders", "Search", "Recap", "Now Playing", "Options", "Exit to XMB"};
    static const int id[CAT_COUNT + 2] = {ICON_HOME, ICON_DISC, ICON_PERSON, ICON_NOTE, ICON_FOLDER, ICON_SEARCH, ICON_STAR, ICON_PLAY, ICON_GEAR, ICON_POWER};
    int i, w = U(112) + (int)(U(188) * k), al = (int)(255 * k);
    char buf[64];
    if (k > 0) {
        gfx_rect(c, 0, 0, w, g->h, 0x06060c, (int)(248 * k));
        gfx_rect(c, w, 0, g->S, g->h, 0xffffff, (int)(40 * k));
    }
    for (i = 0; i <= CAT_COUNT + 1; i++) {
        int y = NAV_TOP + i * NAV_ROW, cur = a->nav ? i == a->nav_sel : i == a->cat, x = U(80);
        if (cur) gfx_round(c, x - U(24), y + U(3), k > 0 ? w - x + U(24) - U(16) : U(48), NAV_ROW - U(6), U(12), g->acc, 70);
        gfx_icon(c, id[i], x, y + NAV_ROW / 2, U(12), cur ? 0xffffff : 0xe8e8f0, cur ? 255 : 150);
        if (al > 40) gfx_text(c, x + U(36), y + (NAV_ROW - g->bh) / 2, FACE_BODY, 0xffffff, al * (cur ? 255 : 190) / 255, i > CAT_COUNT && a->exit_arm ? "Exit: X again" : names[i], w - x - U(40));
    }
    if (k >= 1) {
        gfx_text(c, U(60), U(36), FACE_BODY, g->acc, 255, "FlacDeck", 0);
        if (covers_left(a)) snprintf(buf, sizeof buf, "Preparing covers: %d%%", covers_left(a));
        else snprintf(buf, sizeof buf, "%d songs%s%s", a->lib->nt, a->mode_text[0] ? "  \xb7  " : "", a->mode_text);
        gfx_text(c, U(60), g->h - U(58), FACE_SMALL, 0xffffff, 150, buf, w - U(70));
    }
}

/* Tick box: 0 empty, 1 some of what is in it, 2 all. */
static void tick(Canvas *c, const Geo *g, int x, int y, int state)
{
    int s = U(20), i;
    if (state) gfx_round(c, x, y, s, s, U(5), g->acc, 220);
    else gfx_frame(c, x, y, s, s, U(5), 2 * g->S, 0xffffff, 150);
    if (state == 1) gfx_rect(c, x + U(5), y + s / 2 - g->S, s - U(10), 2 * g->S, 0x10101c, 255);
    if (state == 2)
        for (i = 0; i < U(11); i++) { /* down a little, then up */
            int k = i < U(4) ? i : 2 * U(4) - i;
            gfx_rect(c, x + U(5) + i, y + U(9) + k, 2 * g->S, 2 * g->S, 0x10101c, 255);
        }
}

static void hours_text(char *out, uint64_t ms)
{
    if (ms < 60000) strcpy(out, "under 1 min");
    else length_text(out, (int)(ms > 2000000000ULL ? 2000000000ULL : ms));
}

static void draw_history(App *a, Canvas *c, const Geo *g, int x)
{
    static const char *MON[12] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    const Recap *r = &a->rc;
    int item[32], n = hist_rows(r, r->hlev, item, 32), sel = r->hsel[r->hlev], rowh = U(50), y0 = U(116), rows = (g->h - U(136) - y0) / rowh, first, i, days, w = g->w - x - U(56), md, busy = r->hist_req != r->hist_done;
    uint64_t ms;
    char buf[96], len[40];
    if (sel >= n) sel = n ? n - 1 : 0;
    first = sel - rows / 2;
    if (first > n - rows) first = n - rows;
    if (first < 0) first = 0;
    if (!r->hlev || r->hconfirm) strcpy(buf, "Delete history");
    else if (r->hlev == 1) snprintf(buf, sizeof buf, "%d", r->hist[r->hy].year);
    else snprintf(buf, sizeof buf, "%s %d", MON[r->hm], r->hist[r->hy].year);
    gfx_text(c, x + U(36), U(36), FACE_TITLE, 0xffffff, 255, buf, w);
    hist_picked(r, &ms, &days);
    if (busy || !n) {
        gfx_text(c, x + U(36), y0, FACE_BODY, 0xffffff, 220, busy ? r->hist_del ? "Deleting..." : "Reading..." : "There is no history yet.", w);
        if (!busy) gfx_hint(c, x + U(36), g->h - U(58), 0xffffff, 170, "\2 Back");
        return;
    }
    if (r->hconfirm) {
        hours_text(len, ms);
        snprintf(buf, sizeof buf, "Delete %d day%s?", days, days == 1 ? "" : "s");
        gfx_text(c, x + U(36), y0 + U(20), FACE_BODY, 0xffffff, 255, buf, w);
        snprintf(buf, sizeof buf, "%s of listening will be gone,", len);
        gfx_text(c, x + U(36), y0 + U(20) + g->bh + U(10), FACE_SMALL, 0xffffff, 200, buf, w);
        gfx_text(c, x + U(36), y0 + U(20) + g->bh + g->sh + U(10), FACE_SMALL, 0xffffff, 200, "from the recap and from Home. Your music", w);
        gfx_text(c, x + U(36), y0 + U(20) + g->bh + 2 * g->sh + U(10), FACE_SMALL, 0xffffff, 200, "files stay. This can't be undone.", w);
        gfx_hint(c, x + U(36), y0 + U(20) + g->bh + 3 * g->sh + U(40), 0xffffff, 255, "\1 Delete      \2 Keep");
        return;
    }
    for (i = first; i < n && i < first + rows; i++) {
        int y = y0 + (i - first) * rowh, picked, all, lw;
        hist_sum(r, r->hlev, item[i], &ms, &all, &picked);
        if (i == sel) gfx_round(c, x + U(20), y, w, rowh, U(12), g->acc, 60);
        tick(c, g, x + U(34), y + (rowh - U(20)) / 2, !picked ? 0 : picked < all ? 1 : 2);
        if (!r->hlev) snprintf(buf, sizeof buf, "%d", r->hist[item[i]].year);
        else if (r->hlev == 1) strcpy(buf, MON[item[i]]);
        else {
            month_of(r->hist[r->hy].year, item[i], &md);
            snprintf(buf, sizeof buf, "%d %s", md, MON[r->hm]);
        }
        hours_text(len, ms);
        lw = gfx_text_w(FACE_SMALL, len);
        gfx_text(c, x + U(68), y + (rowh - g->bh) / 2, FACE_BODY, 0xffffff, 240, buf, 0);
        gfx_text(c, x + U(20) + w - U(14) - lw, y + (rowh - g->sh) / 2, FACE_SMALL, 0xffffff, 170, len, 0);
    }
    hist_picked(r, &ms, &days);
    if (days) snprintf(buf, sizeof buf, "%d day%s selected", days, days == 1 ? "" : "s");
    else strcpy(buf, "Nothing selected");
    gfx_text(c, x + U(36), g->h - U(100), FACE_SMALL, days ? g->acc : 0xffffff, days ? 255 : 150, buf, w);
    gfx_hint(c, x + U(36), g->h - U(58), 0xffffff, 170, r->hlev == 2 ? "\3 Select   \4 Delete   \2 Back" : "\3 Select   \1 Open   \4 Delete   \2 Back");
}

static void draw_queue(App *a, Canvas *c, const Geo *g, int x)
{
    int n = queue_len(a), rowh = U(58), y0 = U(116), rows = (g->h - U(84) - y0) / rowh, first = a->qsel - rows / 2, i, w = g->w - x - U(56), tw;
    char buf[80];
    if (first > n - rows) first = n - rows;
    if (first < 0) first = 0;
    gfx_text(c, x + U(36), U(36), FACE_TITLE, 0xffffff, 255, "Queue", 0);
    tw = gfx_text_w(FACE_TITLE, "Queue");
    if (a->shuffle) snprintf(buf, sizeof buf, "%d added, then shuffled", a->nuq);
    else snprintf(buf, sizeof buf, "%d added, then %d more", a->nuq, n - a->nuq);
    gfx_text(c, x + U(36) + tw + U(16), U(36) + g->th - g->sh - U(10), FACE_SMALL, 0xffffff, 160, buf, 0);
    if (!n) {
        gfx_text(c, x + U(36), y0, FACE_BODY, 0xffffff, 230, "Nothing queued yet", 0);
        gfx_text(c, x + U(36), y0 + g->bh + U(6), FACE_SMALL, 0xffffff, 170, "Press R3 on any song, album or folder.", w);
    }
    for (i = first; i < n && i < first + rows; i++) {
        int mine = i < a->nuq, y = y0 + (i - first) * rowh, by = y + (rowh - g->bh - g->sh) / 2;
        const Track *t = &a->lib->t[mine ? a->uq[i] : q_track(a, a->q_pos + 1 + i - a->nuq)];
        if (i == a->qsel) gfx_round(c, x + U(20), y, w, rowh, U(12), g->acc, 70);
        cover(a, c, g, t, x + U(32), y + U(6), rowh - U(12), U(5));
        gfx_text(c, x + rowh + U(34), by, FACE_BODY, mine ? g->acc : 0xffffff, mine ? 255 : 210, t->title, w - rowh - U(30));
        gfx_text(c, x + rowh + U(34), by + g->bh - U(1), FACE_SMALL, 0xffffff, 150, t->artist, w - rowh - U(30));
    }
    gfx_hint(c, x + U(36), g->h - U(58), 0xffffff, 170, a->qsel < a->nuq ? "\1 Play now   \3 Remove   \2 Close" : n ? "\1 Play now   \2 Close" : "\2 Close");
}

static void draw_options(App *a, Canvas *c, const Geo *g, float k)
{
    static const char *names[OPT_COUNT] = {"Sound output", "Use all speakers", "Background reacts", "Lyrics", "Shuffle", "Repeat", "Volume", "Check for new songs", "Delete listening history"};
    const char *help[OPT_COUNT] = {"What your TV or receiver can play.", "Spreads stereo songs over a 5.1 or 7.1 system.",
        "How strongly the waves move with the music.", a->lyr_net ? "Sends song names to lrclib.net to find them." : "From .lrc files or tags, on Now Playing.", "Plays the queue in a random order.", "Starts the queue again when it ends.",
        "Only for FlacDeck.", "Looks through all drives again.", "Pick days, months or whole years."};
    int w = U(470), x = g->w - (int)(w * k), i, y = U(112);
    char vol[16];
    const char *val[OPT_COUNT];
    gfx_rect(c, x, 0, g->w - x, g->h, 0x06060c, 248);
    gfx_rect(c, x - g->S, 0, g->S, g->h, 0xffffff, 40);
    if (k < 0.6f || (a->panel && k < 1)) return;
    if (a->panel == 2) {
        draw_history(a, c, g, x);
        return;
    }
    if (a->panel) {
        draw_queue(a, c, g, x);
        return;
    }
    sprintf(vol, "%d%%", (int)(a->pl->volume * 100 + 0.5f));
    val[OPT_OUTPUT] = MODE_NAME[a->pl->mode_req];
    val[OPT_UPMIX] = !a->pl->mode_req ? "Stereo only" : a->pl->upmix ? "On" : "Off";
    val[OPT_WAVES] = a->react == 2 ? "Full" : a->react ? "Half" : "Off";
    val[OPT_LYRICS] = a->lyr_on ? "On" : "Off";
    val[OPT_SHUFFLE] = a->shuffle ? "On" : "Off";
    val[OPT_REPEAT] = a->repeat ? "On" : "Off";
    val[OPT_VOLUME] = vol;
    val[OPT_RESCAN] = val[OPT_HISTORY] = "";
    gfx_text(c, x + U(36), U(36), FACE_TITLE, 0xffffff, 255, "Options", 0);
    for (i = 0; i < OPT_COUNT; i++, y += U(53)) {
        int on = i == a->opt_sel, vw = gfx_text_w(FACE_BODY, val[i]), vx = g->w - U(72) - vw;
        if (on) gfx_round(c, x + U(20), y, g->w - x - U(56), U(52), U(12), g->acc, 70);
        gfx_text(c, x + U(36), y + (U(52) - g->bh) / 2, FACE_BODY, 0xffffff, on ? 255 : 200, names[i], 0);
        gfx_text(c, vx, y + (U(52) - g->bh) / 2, FACE_BODY, on ? 0xffffff : g->acc, 255, val[i], 0);
        if (on && val[i][0]) { /* arrows: left and right change it */
            int n, cy = y + U(26);
            for (n = 0; n < U(6); n++) {
                gfx_rect(c, vx - U(16) + n, cy - n, 1, 2 * n + 1, 0xffffff, 200);
                gfx_rect(c, g->w - U(72) + U(16) - n, cy - n, 1, 2 * n + 1, 0xffffff, 200);
            }
        }
    }
    gfx_text(c, x + U(36), y + U(16), FACE_SMALL, 0xffffff, 170, help[a->opt_sel], g->w - x - U(70));
    gfx_hint(c, x + U(36), g->h - U(58), 0xffffff, 170, a->opt_sel == OPT_HISTORY ? "\1 Open    \2 Close" : a->opt_sel == OPT_RESCAN ? "\1 Start    \2 Close" : "\1 Change    \2 Close");
}

static const char *hint_text(const App *a)
{
    int d = a->depth, k = a->st[d].kind;
    if (a->nav && a->nav_sel > CAT_COUNT) return a->exit_arm ? "\1 Yes, exit    \2 Stay" : "\1 Exit    \2 Close menu";
    if (a->nav) return "\1 Open    \2 Close menu";
    if (a->cat == CAT_NOW) return "\1 Pause    Left/Right Previous, next    L1/R1 Back or forward 10 s    \2 Back to the list";
    if (a->cat == CAT_RECAP) return a->rc.nyears > 1 ? "\1 Play   Up/Down Year   \3 Delete history   \2 Menu   L2/R2 Pages   \4 Now Playing" : "\1 Play   \3 Delete history   \2 Menu   L2/R2 Pages   \4 Now Playing";
    if (a->cat == CAT_SEARCH) return a->in_results ? "\1 Play   R3 Add to queue   \2 Back to typing   L2/R2 Pages   \4 Now Playing" : "\1 Type   \3 Delete   \2 Menu   L2/R2 Pages   \4 Now Playing";
#define MORE "   L2/R2 Pages   \4 Now Playing   SELECT Sound"
    if (a->cat == CAT_FOLDERS) return a->fdepth ? "\1 Open   \3 Play folder   R3 Add to queue   \2 Back" MORE : "\1 Open   \3 Play folder   R3 Add to queue   \2 Menu" MORE;
    if (a->cat == CAT_HOME && !d) return a->hrow ? "\1 Open   \3 Play   R3 Add to queue   \2 Menu" MORE : "\1 Select   \2 Menu" MORE;
    if (k == VK_TRACKS) return d ? "\1 Play   \3 Shuffle   R3 Add to queue   \2 Back" MORE : "\1 Play   \3 Shuffle all   R3 Add to queue   \2 Menu" MORE;
    return d ? "\1 Open   \3 Play   R3 Add to queue   \2 Back" MORE : "\1 Open   \3 Play   R3 Add to queue   \2 Menu" MORE;
#undef MORE
}

#define MINI_Y U(592)
#define MINI_H U(62)
static void still_page(App *a, Canvas *c, const Geo *g)
{
    const View *v = &a->st[a->depth];
    int i;
    if (a->lib->nt == 0) {
        int y = U(200);
        gfx_text(c, g->cl, y, FACE_TITLE, 0xffffff, 255, "No FLAC files found", 0);
        y += g->th + U(18);
        gfx_text(c, g->cl, y, FACE_BODY, g->acc, 255, a->usb_found ? "Looked through every folder on the USB drive, and in:"
                 : "No USB drive detected (it must be FAT32). Also looked in:", 0);
        for (i = 0; i < a->nroots; i++) gfx_text(c, g->cl, y += g->bh, FACE_BODY, 0xffffff, 200, a->roots[i], 0);
        gfx_text(c, g->cl, y + g->bh + U(18), FACE_SMALL, 0xffffff, 170, "Plug in a drive with .flac files and it is found by itself.", 0);
        return;
    }
    if (a->cat == CAT_HOME && !a->depth) still_home(a, c, g);
    else if (a->cat == CAT_RECAP) still_recap(a, c, g);
    else if (a->cat == CAT_NOW) still_now(a, c, g);
    else if (a->cat == CAT_SEARCH) still_search(a, c, g);
    else if (a->cat == CAT_FOLDERS) still_folders(a, c, g);
    else if (is_grid(v)) still_grid(a, c, g);
    else if (a->depth) still_album(a, c, g);
    else still_songs(a, c, g);

    if (a->cat != CAT_NOW && a->playing >= 0) { /* mini player */
        const Track *t = &a->lib->t[a->playing];
        int y = MINI_Y, s = U(46), room = g->cr - g->cl - U(260);
        gfx_round(c, g->cl - U(8), y, g->cr - g->cl + U(16), MINI_H, U(12), 0x000000, 95);
        cover(a, c, g, t, g->cl, y + U(7), s, U(6));
        gfx_text(c, g->cl + s + U(14), y + (MINI_H - g->bh - g->sh) / 2 - U(1), FACE_BODY, 0xffffff, 245, t->title, room);
        gfx_text(c, g->cl + s + U(14), y + (MINI_H - g->bh - g->sh) / 2 + g->bh - U(2), FACE_SMALL, 0xffffff, 165, t->artist, room);
    }
    gfx_hint(c, a->nav ? U(326) : a->cat == CAT_NOW ? g->ax : g->cl, U(664), 0xffffff, 160, hint_text(a));
}

static void draw_still(App *a, Canvas *c, const Geo *g, int toast_on)
{
    if (!a->rc.open) { /* the story draws itself */
        if (show_scan(a)) gfx_disc(c, g->w / 2, g->h / 2 - U(20), g->h / 8, 210);
        else still_page(a, c, g);
        if (a->nav_anim == (float)a->nav && !show_scan(a) && (a->nav || !full_screen(a))) draw_nav(a, c, g, a->nav_anim);
        if (a->opt_anim >= 1) draw_options(a, c, g, 1);
    }
    if (toast_on) {
        int tw = gfx_text_w(FACE_BODY, a->toast) + U(48), h = g->bh + U(18);
        gfx_round(c, (g->w - tw) / 2, U(30), tw, h, h / 2, 0x000000, 215);
        gfx_text(c, (g->w - tw) / 2 + U(24), U(39), FACE_BODY, 0xffffff, 255, a->toast, 0);
    }
}

/* Bars on the row of the song that is playing. */
static void playing_mark(App *a, Canvas *c, const Geo *g)
{
    ListG l = list_geo(a, g);
    const View *v = &a->st[a->depth];
    int i, big = a->cat == CAT_SEARCH || (a->cat == CAT_SONGS && !a->depth), s = l.rowh - U(12), h = U(18), bar = U(4);
    if (a->cat == CAT_RECAP || (a->cat <= CAT_SONGS && is_grid(v))) return;
    for (i = 0; i < l.rows; i++) {
        int k = -1, x = l.x + U(16), y = l.y + i * l.rowh + (l.rowh - h) / 2;
        if (a->cat == CAT_SEARCH) k = a->rscroll + i < a->nres ? a->res[a->rscroll + i] : -1;
        else if (a->cat == CAT_FOLDERS) {
            int r = a->fst[a->fdepth].scroll + i;
            if (r >= a->nfd && r < a->nfe) k = a->lib->fo[a->fe_lo[r]];
        } else if (v->lo + v->scroll + i < v->hi) k = v->by_artist ? a->lib->ao[v->lo + v->scroll + i] : v->lo + v->scroll + i;
        if (k != a->playing) continue;
        if (big) {
            gfx_round(c, l.x, l.y + i * l.rowh + U(6), s, s, U(5), 0x000000, 150);
            x = l.x + (s - 4 * bar - 3 * g->S) / 2;
        }
        gfx_spectrum(c, x, y, bar, g->S, h, a->bars4, 4, g->acc);
    }
}

static void draw_focus(App *a, Canvas *c, const Geo *g)
{
    float r[4] = {0, 0, 0, 0}, k = 0.42f;
    int kind = 0, x, y, w, h, rad, line = U(3);
    uint32_t page;
    if (!focus(a, g, r, &kind)) {
        a->foc_page = 0;
        return;
    }
    page = ((uint32_t)(a->cat * 8 + a->depth) << 8 | (uint32_t)kind << 4 | (uint32_t)a->fdepth << 16 | (uint32_t)a->in_results << 24) | 1;
    if (page != a->foc_page) k = 1; /* somewhere else: no gliding across */
    a->foc_page = page;
    a->fx += (r[0] - a->fx) * k;
    a->fy += (r[1] - a->fy) * k;
    a->fw += (r[2] - a->fw) * k;
    a->fh += (r[3] - a->fh) * k;
    x = (int)(a->fx + 0.5f); y = (int)(a->fy + 0.5f); w = (int)(a->fw + 0.5f); h = (int)(a->fh + 0.5f);
    if (kind == 1 || kind == 3) { /* ring around the cover */
        int o = U(6);
        rad = kind == 3 ? w / 2 + o : U(13);
        gfx_frame(c, x - o - 2 * g->S, y - o - 2 * g->S, w + 2 * o + 4 * g->S, h + 2 * o + 4 * g->S, rad + 2 * g->S, 2 * g->S, g->acc, 70);
        gfx_frame(c, x - o, y - o, w + 2 * o, h + 2 * o, rad, line, 0xffffff, 245);
    } else {
        rad = kind == 2 ? (a->cat == CAT_HOME ? h / 2 : U(8)) : U(10);
        gfx_round(c, x, y, w, h, rad, g->acc, kind == 2 ? 80 : 46);
        gfx_frame(c, x, y, w, h, rad, 2 * g->S, 0xffffff, kind == 2 ? 230 : 120);
    }
}

static void draw_moving(App *a, Canvas *c, const Geo *g, int64_t now)
{
    int playing = !a->pl->paused;
    float frac = a->pl->dur_ms > 0 ? (float)a->pl->pos_ms / a->pl->dur_ms : 0;
    char buf[64], t1[16], t2[16];

    if (show_scan(a)) {
        int cy = g->h / 2 - U(20);
        gfx_disc_mark(c, g->w / 2, cy, g->h / 8, now);
        snprintf(buf, sizeof buf, "Finding your music...  %d songs", a->scan_found);
        gfx_text(c, (g->w - gfx_text_w(FACE_TITLE, buf)) / 2, cy + g->h / 8 + U(40), FACE_TITLE, 0xffffff, 255, buf, 0);
        return;
    }
    if (a->rc.open) {
        recap_draw(a, c, now);
        return;
    }
    if (frac > 1) frac = 1;
    if (a->scan_busy && !a->opt && a->cat != CAT_NOW) {
        snprintf(buf, sizeof buf, "Checking for new songs... %d", a->scan_found);
        gfx_text(c, g->cr - gfx_text_w(FACE_SMALL, buf), U(12), FACE_SMALL, g->acc, 230, buf, 0);
    }
    gfx_time(t1, a->pl->pos_ms);
    gfx_time(t2, a->pl->dur_ms);

    /* while a menu is open only what it doesn't cover may move */
    if (a->cat == CAT_NOW && a->playing >= 0) {
        if (!a->nav && !a->art_ok && !(a->lib->t[a->playing].has_art && art_coming(a))) gfx_disc_mark(c, g->ax + g->cs / 2, g->ay + g->cs / 2, g->cs / 2, playing ? now : 0);
        if (!a->opt && !a->opt_anim) {
            if (g->lyr) {
                gfx_spectrum(c, g->tx + (g->tw - (SPEC_BANDS * 6 - 2) * g->S) / 2, g->by + U(10), 4 * g->S, 2 * g->S, g->sh + U(4), a->bars, SPEC_BANDS, g->acc);
                lyrics_scroll(a, c, g);
            } else gfx_spectrum(c, g->tx, g->ty - U(8), 4 * g->S, 2 * g->S, g->sh + U(10), a->bars, SPEC_BANDS, g->acc);
            if (!g->lyr) draw_speakers(a, c, g->tx + g->tw - g->map_w, g->map_y, g->map_w, g->map_h, g->S, g->acc);
            gfx_round(c, g->tx, g->by, g->tw, U(6), U(3), 0xffffff, 60);
            gfx_round(c, g->tx, g->by, (int)(g->tw * frac), U(6), U(3), g->acc, 255);
            gfx_circle(c, g->tx + g->tw * frac, g->by + U(3), U(7), 0xffffff, 255);
            gfx_text(c, g->tx, g->by + U(13), FACE_SMALL, 0xffffff, 210, t1, 0);
            gfx_text(c, g->tx + g->tw - gfx_text_w(FACE_SMALL, t2), g->by + U(13), FACE_SMALL, 0xffffff, 210, t2, 0);
        }
    } else if (a->playing >= 0 && !a->opt && !a->opt_anim && !a->nav && !a->nav_anim) {
        int y = MINI_Y, w = g->cr - g->cl;
        gfx_rect(c, g->cl, y + MINI_H - U(4), w, U(2), 0xffffff, 40);
        gfx_rect(c, g->cl, y + MINI_H - U(4), (int)(w * frac), U(2), g->acc, 255);
        snprintf(buf, sizeof buf, "%s / %s", t1, t2);
        gfx_text(c, g->cr - gfx_text_w(FACE_SMALL, buf), y + (MINI_H - g->sh) / 2, FACE_SMALL, 0xffffff, 190, buf, 0);
        gfx_spectrum(c, g->cr - U(160), y + (MINI_H - U(22)) / 2, U(5), g->S, U(22), a->bars4, 4, g->acc);
        playing_mark(a, c, g);
    }
    draw_focus(a, c, g);
    if (a->nav_anim != (float)a->nav) draw_nav(a, c, g, a->nav_anim);
    if (a->opt_anim > 0 && a->opt_anim < 1) draw_options(a, c, g, a->opt_anim);
}

static int hist_state(const App *a) /* anything the panel shows */
{
    const Recap *r = &a->rc;
    uint64_t ms;
    int days, v[9];
    hist_picked(r, &ms, &days);
    v[0] = days; v[1] = (int)(ms >> 10); v[2] = r->hlev; v[3] = r->hsel[r->hlev]; v[4] = r->hconfirm;
    v[5] = r->hist_req; v[6] = r->hist_done; v[7] = r->hy; v[8] = r->hm;
    return (int)hash_mem(2166136261u, v, sizeof v);
}

/* Tiny covers arrive in the hundreds; redraw for them a few times a second only
 * while the page still has gaps. */
static int tiny_step(const App *a, int64_t now)
{
    int i;
    for (i = 0; i < TH_N; i++) if (a->th.s[i].state == TH_WANTED && a->th.s[i].used == a->th.clock) return (int)(now / 400);
    return 0;
}

void ui_draw(App *a, Canvas *c, int64_t now)
{
    Geo g = geometry(a, c->w, c->h);
    int toast_on = a->toast[0] && now < a->toast_until;
    uint32_t key;

    a->settled = a->nav_anim == (float)a->nav && a->opt_anim == (float)a->opt;
    scroll_page(a, &g);
    { const Geo *q = &g; a->th.ahead_size = (156 * q->h / 720) & ~1; }
    if (a->art_want != g.as) { /* output size changed: get the cover in the right size */
        a->art_want = g.as;
        a->art_ok = 0;
        post_art(a);
    }
    if (a->layer.w != c->w || a->layer.h != c->h) {
        free(a->layer.px);
        a->layer.px = memalign(128, (size_t)c->w * c->h * 4);
        a->layer.w = a->layer.stride = c->w;
        a->layer.h = c->h;
        a->layer.cells = a->cells;
        memset(a->cells, 1, sizeof a->cells);
        a->layer_key = 0;
        if (!a->layer.px) {
            a->layer.w = 0;
            return;
        }
    }
    {
        const View *v = &a->st[a->depth];
        int home = a->cat == CAT_HOME && !a->depth, l;
        int st[] = {a->cat, a->depth, a->gen, a->th.gen, a->playing, a->art_ok, a->pl->paused, (int)(a->pl->volume * 100 + 0.5f), a->shuffle,
                    a->repeat, a->pl->mode_req, a->pl->mode_cur, a->pl->upmix, a->q_lo, a->q_hi, a->q_pos, toast_on, show_scan(a), a->lib->nt,
                    a->in_results, a->rscroll, a->nres, a->usb_found, a->react, (int)a->mood.hue, (int)(a->mood.sat * 100),
                    a->lyr_on, a->lyr.state, a->lyr_seen, a->lyr_req, a->lyr_done, a->lyr_serial, art_coming(a), a->nav ? covers_left(a) : 0, a->th.ntiny && a->cat != CAT_NOW ? tiny_step(a, now) : 0,
                    a->nav, a->nav ? a->nav_sel : 0, a->exit_arm, a->opt, a->opt ? a->opt_sel : 0, a->panel, a->opt ? a->qsel : 0, a->opt && a->panel == 2 ? hist_state(a) : 0, a->nuq, a->uq_now, a->nav_anim == (float)a->nav, a->opt_anim >= 1,
                    a->cat == CAT_FOLDERS ? a->fst[a->fdepth].sel : 0, a->fst[a->fdepth].scroll, a->fst[a->fdepth].lo, a->fdepth, a->nfe,
                    v->kind, v->lo, v->hi, v->scroll, a->cat == CAT_SONGS && !a->depth ? v->sel : 0, /* its details are shown */
                    (int)hash_str(a->mode_text), a->rc.open, home ? a->htop * 2 + !a->hrow : 0, home ? a->rc.tm.tm_hour : 0,
                    a->cat == CAT_RECAP ? a->rc.sel + a->rc.nyears * 64 : 0,
                    a->cat == CAT_RECAP ? (int)(stats_total(&a->rc.now) / 60000) : 0};
        key = hash_mem(2166136261u, st, sizeof st);
        for (l = 1; home && l <= HOME_LISTS; l++) { /* rows that scroll sideways */
            int first = a->hcol[l] < GRID_COLS ? 0 : a->hcol[l] - GRID_COLS + 1;
            key = hash_mem(key, &first, sizeof first);
        }
        key = hash_mem(key, a->query, (size_t)a->qlen);
        if (toast_on) key ^= hash_str(a->toast);
        key |= 1;
    }
    if (key != a->layer_key) {
        gfx_layer_clear(&a->layer);
        a->th.clock++;
        draw_still(a, &a->layer, &g, toast_on);
        a->layer_key = key;
        a->layer_draws++;
        a->lyr_still = -2; /* it isn't in there any more */
    }
    if (g.lyr && !show_scan(a)) lyrics_step(a, &g);
    gfx_compose(c, &a->layer, &a->wave);
    draw_moving(a, c, &g, now);
}
