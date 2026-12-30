#include "recap.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define SYNC() __sync_synchronize()

/* ------------------------------------------------------------ year files */
#define MAGIC 0x46445259  /* "FDRY": builds 11 and 12, totals only */
#define MAGIC2 0x46445232 /* "FDR2" */

uint64_t stats_total(const Stats *s)
{
    uint64_t t = 0;
    int i;
    for (i = 0; i < 12; i++) t += s->month[i];
    return t;
}

static void stats_free(Stats *s)
{
    free(s->s);
    free(s->r);
    memset(s, 0, sizeof *s);
}

int month_of(int year, int yday, int *mday)
{
    static const int len[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int m, leap = (year % 4 == 0 && year % 100) || year % 400 == 0;
    for (m = 0; m < 11; m++) {
        int n = len[m] + (m == 1 && leap);
        if (yday < n) break;
        yday -= n;
    }
    if (mday) *mday = yday + 1;
    return m;
}

static int rec_add(Stats *s, int song, uint32_t ms, int day, int hour, uint32_t plays)
{
    StatRec *g;
    if (s->nr == s->rcap) {
        int cap = s->rcap ? s->rcap * 2 : 256;
        g = realloc(s->r, sizeof *g * (size_t)cap);
        if (!g) return -1;
        s->r = g;
        s->rcap = cap;
    }
    g = &s->r[s->nr];
    memset(g, 0, sizeof *g);
    g->song = song;
    g->ms = ms;
    g->day = (uint16_t)day;
    g->hour = (uint8_t)hour;
    g->plays = (uint16_t)(plays > 65535 ? 65535 : plays);
    return s->nr++;
}

/* Totals from before there were records: spreads the songs over the days and
 * hours that had music. Exact if that was a single day. */
static void stats_migrate(Stats *s)
{
    uint32_t day[366], hour[24], ms;
    int i, d = 0, h = 0;
    if (s->nr) return;
    memcpy(day, s->day, sizeof day);
    memcpy(hour, s->hour, sizeof hour);
    for (i = 0; i <= s->n; i++) { /* the last round is for time without a song */
        uint32_t left = i < s->n ? s->s[i].ms : 0xffffffffu, plays = i < s->n ? s->s[i].plays : 0;
        while (left) {
            while (d < 366 && !day[d]) d++;
            while (h < 24 && !hour[h]) h++;
            if (d == 366) break;
            ms = left < day[d] ? left : day[d];
            if (h < 24 && hour[h] < ms) ms = hour[h];
            if (rec_add(s, i < s->n ? i : -1, ms, d, h < 24 ? h : 12, plays) < 0) return;
            plays = 0;
            left -= ms;
            day[d] -= ms;
            if (h < 24) hour[h] -= ms;
        }
    }
}

/* Takes the marked days out and adds everything up again. */
void stats_remove(Stats *s, const uint8_t *days)
{
    int i, k = 0, *to;
    stats_migrate(s);
    to = malloc(sizeof(int) * (size_t)(s->n + 1));
    if (!to) return;
    for (i = 0; i < s->nr; i++) if (!days[s->r[i].day]) s->r[k++] = s->r[i];
    s->nr = k;
    memset(s->month, 0, sizeof s->month);
    memset(s->hour, 0, sizeof s->hour);
    memset(s->day, 0, sizeof s->day);
    for (i = 0; i < s->n; i++) s->s[i].ms = s->s[i].plays = 0;
    for (i = 0; i < s->nr; i++) {
        const StatRec *g = &s->r[i];
        s->day[g->day] += g->ms;
        s->hour[g->hour] += g->ms;
        s->month[month_of(s->year, g->day, NULL)] += g->ms;
        if (g->song >= 0) {
            s->s[g->song].ms += g->ms;
            s->s[g->song].plays += g->plays;
        }
    }
    for (i = 0; i < RECENTS; i++) { /* "Jump back in" forgets the songs that are gone */
        int j, gone = 0;
        for (j = 0; j < s->n; j++) if (!s->s[j].ms && !strcmp(s->s[j].path, s->recent[i])) gone = 1;
        if (gone) s->recent[i][0] = 0;
    }
    for (i = k = 0; i < RECENTS; i++) if (s->recent[i][0]) { if (k != i) memcpy(s->recent[k], s->recent[i], sizeof s->recent[0]); k++; }
    for (; k < RECENTS; k++) s->recent[k][0] = 0;
    for (i = k = 0; i < s->n; i++) {
        to[i] = s->s[i].ms ? k : -1;
        if (s->s[i].ms) { if (k != i) s->s[k] = s->s[i]; k++; }
    }
    memset(s->s + k, 0, sizeof(StatSong) * (size_t)(s->n - k)); /* gone for good, not just out of sight */
    s->n = k;
    for (i = 0; i < s->nr; i++) if (s->r[i].song >= 0) s->r[i].song = to[s->r[i].song];
    free(to);
    s->rev++;
}

static int stats_load_file(Stats *s, const char *path, int year)
{
    int head[4], more[2] = {0, 0}, i;
    FILE *f = fopen(path, "rb");
    memset(s, 0, sizeof *s);
    s->year = year;
    if (!f) return 0;
    if (fread(head, sizeof head, 1, f) != 1 || (head[0] != MAGIC && head[0] != MAGIC2) || head[1] != (int)sizeof(StatSong) || head[2] != year ||
        head[3] < 0 || head[3] > 50000 || (head[0] == MAGIC2 && fread(more, sizeof more, 1, f) != 1) || more[0] < 0 || more[0] > 2000000 ||
        fread(s->month, sizeof s->month, 1, f) != 1 || fread(s->hour, sizeof s->hour, 1, f) != 1 ||
        fread(s->day, sizeof s->day, 1, f) != 1 || fread(s->recent, sizeof s->recent, 1, f) != 1) goto bad;
    for (i = 0; i < RECENTS; i++) s->recent[i][sizeof s->recent[i] - 1] = 0;
    s->cap = head[3] + 64;
    s->s = calloc((size_t)s->cap, sizeof(StatSong));
    if (!s->s || fread(s->s, sizeof(StatSong), head[3], f) != (size_t)head[3]) goto bad;
    s->n = head[3];
    s->rev = more[1];
    if (more[0]) {
        s->r = malloc(sizeof(StatRec) * (size_t)(more[0] + 256));
        if (!s->r || fread(s->r, sizeof(StatRec), more[0], f) != (size_t)more[0]) goto bad;
        s->nr = more[0];
        s->rcap = more[0] + 256;
        for (i = 0; i < s->nr; i++) if (s->r[i].song < -1 || s->r[i].song >= s->n || s->r[i].day > 365 || s->r[i].hour > 23) goto bad;
    }
    fclose(f);
    if (head[0] == MAGIC) stats_migrate(s);
    for (i = 0; i < s->n; i++) {
        StatSong *g = &s->s[i];
        g->title[sizeof g->title - 1] = g->artist[sizeof g->artist - 1] = g->album[sizeof g->album - 1] = g->path[sizeof g->path - 1] = 0;
    }
    return 1;
bad:
    fclose(f);
    stats_free(s);
    s->year = year;
    return 0;
}

static void year_path(char *out, int sz, const char *dir, int year) { snprintf(out, sz, "%s/recap-%d.dat", dir, year); }

/* Takes the fuller of the two copies, so deleting the app doesn't lose the year. */
int stats_load(Stats *s, const Recap *r, int year)
{
    char p[128];
    Stats b;
    int ok;
    year_path(p, sizeof p, r->dir, year);
    ok = stats_load_file(s, p, year);
    if (r->mirror[0]) {
        year_path(p, sizeof p, r->mirror, year);
        if (stats_load_file(&b, p, year) && (!ok || b.rev > s->rev || (b.rev == s->rev && stats_total(&b) > stats_total(s)))) {
            stats_free(s);
            *s = b;
            ok = 1;
        } else {
            stats_free(&b);
        }
    }
    return ok;
}

static void stats_save_file(const Stats *s, const char *dir)
{
    char p[128], tmp[136];
    int head[6] = {MAGIC2, (int)sizeof(StatSong), s->year, s->n, s->nr, s->rev}, ok;
    FILE *f;
    year_path(p, sizeof p, dir, s->year);
    snprintf(tmp, sizeof tmp, "%s.new", p);
    f = fopen(tmp, "wb");
    if (!f) return;
    ok = fwrite(head, sizeof head, 1, f) == 1 && fwrite(s->month, sizeof s->month, 1, f) == 1 && fwrite(s->hour, sizeof s->hour, 1, f) == 1 &&
         fwrite(s->day, sizeof s->day, 1, f) == 1 && fwrite(s->recent, sizeof s->recent, 1, f) == 1 &&
         (!s->n || fwrite(s->s, sizeof(StatSong), s->n, f) == (size_t)s->n) && (!s->nr || fwrite(s->r, sizeof(StatRec), s->nr, f) == (size_t)s->nr);
    ok &= fclose(f) == 0;
    if (ok) {
        remove(p); /* the PS3's rename doesn't replace */
        rename(tmp, p);
    } else {
        remove(tmp);
    }
}

static void stats_save(const Stats *s, const Recap *r)
{
    if (!stats_total(s) && !s->rev) return;
    stats_save_file(s, r->dir);
    if (r->mirror[0]) stats_save_file(s, r->mirror);
}

static Stats *stats_copy(const Stats *s)
{
    Stats *c = malloc(sizeof *c);
    if (!c) return NULL;
    *c = *s;
    c->cap = s->n;
    c->rcap = s->nr;
    c->s = malloc(sizeof(StatSong) * (size_t)(s->n + 1));
    c->r = malloc(sizeof(StatRec) * (size_t)(s->nr + 1));
    if (!c->s || !c->r) {
        stats_free(c);
        free(c);
        return NULL;
    }
    if (s->n) memcpy(c->s, s->s, sizeof(StatSong) * (size_t)s->n);
    if (s->nr) memcpy(c->r, s->r, sizeof(StatRec) * (size_t)s->nr);
    return c;
}

/* The entry for a track. Matched by its tags, so moving files keeps the count. */
static int stats_song(Stats *s, const Track *t)
{
    StatSong *g;
    int i;
    for (i = 0; i < s->n; i++)
        if (!strcmp(s->s[i].title, t->title) && !strcmp(s->s[i].artist, t->artist) && !strcmp(s->s[i].album, t->album)) {
            snprintf(s->s[i].path, sizeof s->s[i].path, "%s", t->path);
            return i;
        }
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 128;
        g = realloc(s->s, sizeof(StatSong) * (size_t)cap);
        if (!g) return -1;
        s->s = g;
        s->cap = cap;
    }
    g = &s->s[s->n];
    memset(g, 0, sizeof *g);
    snprintf(g->title, sizeof g->title, "%s", t->title);
    snprintf(g->artist, sizeof g->artist, "%s", t->artist);
    snprintf(g->album, sizeof g->album, "%s", t->album);
    snprintf(g->path, sizeof g->path, "%s", t->path);
    return s->n++;
}

/* ------------------------------------------------------------- recording */
static void add_year(Recap *r, int year)
{
    int i;
    for (i = 0; i < r->nyears; i++) if (r->years[i] == year) return;
    if (r->nyears == RECAP_YEARS) r->nyears--;
    for (i = r->nyears; i > 0 && r->years[i - 1] < year; i--) r->years[i] = r->years[i - 1];
    r->years[i] = year;
    r->nyears++;
}

static void drop_year(Recap *r, int year)
{
    int i, k = 0;
    for (i = 0; i < r->nyears; i++) if (r->years[i] != year) r->years[k++] = r->years[i];
    r->nyears = k;
    if (r->sel >= k) r->sel = k ? k - 1 : 0;
}

/* Puts the track's album at the front of the recent list. */
static void remember(App *a, const Track *t)
{
    Stats *s = &a->rc.now;
    int i, k;
    for (i = 0; i < RECENTS - 1 && s->recent[i][0]; i++) { /* already there? */
        for (k = 0; k < a->lib->nt && strcmp(a->lib->t[k].path, s->recent[i]); k++) {}
        if (k == a->lib->nt || !strcmp(a->lib->t[k].album, t->album)) break;
    }
    memmove(s->recent[1], s->recent[0], sizeof s->recent[0] * (size_t)i);
    snprintf(s->recent[0], sizeof s->recent[0], "%s", t->path);
    a->home_serial++;
}

void recap_init(App *a, const char *dir, const char *mirror, void (*clock)(struct tm *))
{
    Recap *r = &a->rc;
    int y;
    snprintf(r->dir, sizeof r->dir, "%s", dir);
    snprintf(r->mirror, sizeof r->mirror, "%s", mirror);
    r->clock = clock;
    r->song = r->rec = -1;
    r->clock(&r->tm);
    for (y = r->tm.tm_year + 1900 - RECAP_YEARS; y < r->tm.tm_year + 1900; y++) {
        Stats old;
        int any = stats_load(&old, r, y) && stats_total(&old);
        stats_free(&old);
        if (!any) continue;
        add_year(r, y);
    }
    stats_load(&r->now, r, r->tm.tm_year + 1900);
    add_year(r, r->now.year);
}

static Mood slide_mood(const Recap *r);

void recap_tick(App *a, int64_t now)
{
    Recap *r = &a->rc;
    int64_t dt = now - r->tick_at;
    if (r->open) { /* every slide has its own colours */
        Mood m = slide_mood(r);
        gfx_palette(&a->pal, m.hue, m.hue2, m.sat);
    }
    r->tick_at = now;
    if (!r->dir[0]) return;
    if (now - r->tm_at >= 1000 || !r->tm_at) {
        r->tm_at = now;
        r->clock(&r->tm);
        if (r->tm.tm_year + 1900 != r->now.year && !r->save_job) { /* happy new year: put the old one away, start fresh */
            static char keep[RECENTS][224];
            stats_save(&r->now, r);
            if (!stats_total(&r->now)) drop_year(r, r->now.year);
            memcpy(keep, r->now.recent, sizeof keep); /* "jump back in" carries over */
            stats_free(&r->now);
            stats_load(&r->now, r, r->tm.tm_year + 1900);
            if (!r->now.recent[0][0]) memcpy(r->now.recent, keep, sizeof keep);
            add_year(r, r->now.year);
            r->song = r->rec = -1;
            r->song_ms = 0;
            r->sel = 0;
            r->dirty = 0;
        }
    }
    if (a->play_serial != r->serial) {
        r->serial = a->play_serial;
        r->song = r->rec = -1;
        r->song_ms = 0;
        r->counted = 0;
    }
    if (dt < 0) dt = 0;
    if (dt > 200) dt = 200;
    if (a->playing >= 0 && a->pl->loaded && !a->pl->paused && dt && r->tm.tm_year + 1900 == r->now.year) {
        const Track *t = &a->lib->t[a->playing];
        uint32_t need = t->dur_ms > 0 && t->dur_ms < 60000 ? (uint32_t)t->dur_ms / 2 : 30000;
        r->song_ms += (uint32_t)dt;
        r->now.month[r->tm.tm_mon] += (uint32_t)dt;
        r->now.hour[r->tm.tm_hour] += (uint32_t)dt;
        r->now.day[r->tm.tm_yday] += (uint32_t)dt;
        r->dirty = 1;
        if (r->rec < 0 || r->now.r[r->rec].day != r->tm.tm_yday || r->now.r[r->rec].hour != r->tm.tm_hour)
            r->rec = rec_add(&r->now, r->song, 0, r->tm.tm_yday, r->tm.tm_hour, 0);
        if (r->rec >= 0) r->now.r[r->rec].ms += (uint32_t)dt;
        if (r->song >= 0) r->now.s[r->song].ms += (uint32_t)dt;
        else if (r->song_ms >= 5000 && (r->song = stats_song(&r->now, t)) >= 0) { /* not for quick skips */
            r->now.s[r->song].ms += r->song_ms;
            if (r->rec >= 0) r->now.r[r->rec].song = r->song;
            remember(a, t);
        }
        if (!r->counted && r->song >= 0 && r->song_ms >= need) {
            r->now.s[r->song].plays++;
            if (r->rec >= 0) r->now.r[r->rec].plays++;
            r->counted = 1;
        }
    }
    if (r->dirty && now >= r->save_at && !r->save_job) {
        Stats *c = stats_copy(&r->now);
        r->save_at = now + 60000;
        if (c) {
            r->dirty = 0;
            SYNC();
            r->save_job = c;
        }
    }
}

void recap_flush(App *a)
{
    if (a->rc.dir[0]) stats_save(&a->rc.now, &a->rc);
}

/* --------------------------------------------------------------- summary */
static int icmp(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return x - y;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

typedef struct {
    char name[80];
    const StatSong *g;
} Pair;

static int by_name(const void *a, const void *b)
{
    int r = icmp(((const Pair *)a)->name, ((const Pair *)b)->name);
    return r ? r : (((const Pair *)a)->g > ((const Pair *)b)->g) - (((const Pair *)a)->g < ((const Pair *)b)->g);
}

static void put_top(Top *list, int *n, int max, const Top *t, int by_plays)
{
    int i = *n;
#define BEATS(x, y) (by_plays && (x)->plays != (y)->plays ? (x)->plays > (y)->plays : (x)->ms > (y)->ms)
    while (i > 0 && BEATS(t, &list[i - 1])) i--;
    if (i >= max) return;
    if (*n < max) ++*n;
    memmove(&list[i + 1], &list[i], sizeof(Top) * (size_t)(*n - 1 - i));
    list[i] = *t;
#undef BEATS
}

/* Adds up runs of equal names; every total goes through put_top. */
static int group(Pair *p, int n, Top *list, int *nl, int max, int album)
{
    int i, groups = 0;
    qsort(p, n, sizeof(Pair), by_name);
    for (i = 0; i < n;) {
        Top t;
        const StatSong *best = p[i].g;
        int j;
        memset(&t, 0, sizeof t);
        snprintf(t.name, sizeof t.name, "%s", p[i].name);
        snprintf(t.sub, sizeof t.sub, "%s", album ? p[i].g->artist : "");
        for (j = i; j < n && !icmp(p[j].name, p[i].name); j++) {
            t.ms += p[j].g->ms;
            t.plays += p[j].g->plays;
            if (p[j].g->ms > best->ms) best = p[j].g;
            if (album && icmp(t.sub, p[j].g->artist)) strcpy(t.sub, "Various Artists");
        }
        snprintf(t.path, sizeof t.path, "%s", best->path);
        put_top(list, nl, max, &t, 0);
        groups++;
        i = j;
    }
    return groups;
}

void recap_build(const Stats *s, Summary *o)
{
    Pair *p = malloc(sizeof(Pair) * (size_t)(s->n * 6 + 1));
    int i, n = 0, run = 0;
    memset(o, 0, sizeof *o);
    o->year = s->year;
    o->ms = stats_total(s);
    memcpy(o->month, s->month, sizeof o->month);
    memcpy(o->hour, s->hour, sizeof o->hour);
    for (i = 0; i < 366; i++) {
        if (s->day[i] > o->best_ms) {
            o->best_ms = s->day[i];
            o->best_day = i;
        }
        run = s->day[i] >= 60000 ? run + 1 : 0; /* a day counts from one minute */
        if (run) o->days++;
        if (run > o->streak) o->streak = run;
    }
    for (i = 0; i < s->n; i++) {
        const StatSong *g = &s->s[i];
        const char *c = g->artist;
        Top t;
        int k;
        memset(&t, 0, sizeof t);
        snprintf(t.name, sizeof t.name, "%s", g->title);
        snprintf(t.sub, sizeof t.sub, "%s", g->artist);
        snprintf(t.path, sizeof t.path, "%s", g->path);
        t.ms = g->ms;
        t.plays = g->plays;
        put_top(o->song, &o->nsong, RECAP_QUEUE, &t, 1);
        o->plays += (int)g->plays;
        o->songs++;
        for (k = 0; p && k < 6 && *c; k++) { /* "A; B" counts for both */
            int len = 0;
            while (c[len] && c[len] != ';') len++;
            while (*c == ' ' && len) c++, len--;
            if (len) {
                snprintf(p[n].name, sizeof p[n].name, "%.*s", len, c);
                p[n++].g = g;
            }
            c += len;
            if (*c == ';') c++;
        }
    }
    if (!p) return;
    o->artists = group(p, n, o->artist, &o->nartist, 5, 0);
    for (i = n = 0; i < s->n; i++) {
        if (!icmp(s->s[i].album, "Unknown Album")) continue;
        snprintf(p[n].name, sizeof p[n].name, "%s", s->s[i].album);
        p[n++].g = &s->s[i];
    }
    group(p, n, o->album, &o->nalbum, 6, 1);
    free(p);
}

/* --------------------------------------------------------------- deleting */
void hist_open(App *a)
{
    Recap *r = &a->rc;
    int i;
    if (r->hist_req != r->hist_done) return;
    memset(r->hist, 0, sizeof r->hist);
    r->nhist = r->nyears;
    for (i = 0; i < r->nyears; i++) {
        r->hist[i].year = r->years[i];
        if (r->years[i] == r->now.year) memcpy(r->hist[i].day, r->now.day, sizeof r->now.day);
    }
    r->hlev = r->hy = r->hm = r->hconfirm = 0;
    memset(r->hsel, 0, sizeof r->hsel);
    r->hist_del = 0;
    r->job_now_year = r->now.year;
    SYNC();
    r->hist_req++;
}

static void hist_work(Recap *r) /* earlier years live in files */
{
    int i, d;
    for (i = 0; i < r->nhist; i++) {
        HistYear *h = &r->hist[i];
        Stats s;
        char p[128];
        int any = 0;
        if (h->year == r->job_now_year) continue;
        for (d = 0; d < 366; d++) any |= h->sel[d];
        if (r->hist_del && !any) continue;
        stats_load(&s, r, h->year);
        if (r->hist_del) {
            stats_remove(&s, h->sel);
            stats_save(&s, r); /* first without the days, then, if nothing is left, no file at all */
            if (!stats_total(&s)) {
                year_path(p, sizeof p, r->dir, h->year);
                remove(p);
                if (r->mirror[0]) {
                    year_path(p, sizeof p, r->mirror, h->year);
                    remove(p);
                }
            }
        }
        memcpy(h->day, s.day, sizeof h->day);
        stats_free(&s);
    }
}

int hist_rows(const Recap *r, int lev, int *item, int max)
{
    const HistYear *h = &r->hist[r->hy];
    int n = 0, i, k, last = -1;
    if (r->hist_req != r->hist_done) return 0;
    if (!lev) {
        for (i = 0; i < r->nhist && n < max; i++) {
            for (k = 0; k < 366 && !r->hist[i].day[k]; k++) {}
            if (k < 366) item[n++] = i;
        }
        return n;
    }
    for (i = 365; i >= 0 && n < max; i--) { /* newest first */
        int m;
        if (!h->day[i]) continue;
        m = month_of(h->year, i, NULL);
        if (lev == 1 && m != last) item[n++] = last = m;
        if (lev == 2 && m == r->hm) item[n++] = i;
    }
    return n;
}

void hist_sum(const Recap *r, int lev, int item, uint64_t *ms, int *days, int *picked)
{
    const HistYear *h = &r->hist[lev ? r->hy : item];
    int i;
    *ms = 0;
    *days = *picked = 0;
    for (i = 0; i < 366; i++) {
        if (!h->day[i] || (lev == 1 && month_of(h->year, i, NULL) != item) || (lev == 2 && i != item)) continue;
        *ms += h->day[i];
        ++*days;
        *picked += h->sel[i];
    }
}

void hist_picked(const Recap *r, uint64_t *ms, int *days)
{
    int i, k;
    *ms = 0;
    *days = 0;
    for (k = 0; k < r->nhist; k++)
        for (i = 0; i < 366; i++)
            if (r->hist[k].sel[i] && r->hist[k].day[i]) {
                *ms += r->hist[k].day[i];
                ++*days;
            }
}

static void hist_mark(Recap *r, int lev, int item) /* all of it, or none if it all was */
{
    HistYear *h = &r->hist[lev ? r->hy : item];
    uint64_t ms;
    int days, picked, i;
    hist_sum(r, lev, item, &ms, &days, &picked);
    for (i = 0; i < 366; i++)
        if (h->day[i] && (lev != 1 || month_of(h->year, i, NULL) == item) && (lev != 2 || i == item)) h->sel[i] = picked < days;
}

static void hist_delete(App *a)
{
    Recap *r = &a->rc;
    int i, d;
    for (i = 0; i < r->nhist; i++) {
        int any = 0;
        if (r->hist[i].year != r->now.year) continue;
        for (d = 0; d < 366; d++) any |= r->hist[i].sel[d];
        if (!any) continue;
        stats_remove(&r->now, r->hist[i].sel);
        memcpy(r->hist[i].day, r->now.day, sizeof r->now.day);
        r->song = r->rec = -1; /* the song that is on starts counting from here */
        r->song_ms = 0;
        r->counted = 0;
        r->dirty = 1;
        r->save_at = 0; /* on the disk right away */
    }
    a->home_serial++;
    a->gen++;
    r->last_auto = 0;
    r->hist_del = 1;
    r->job_now_year = r->now.year;
    SYNC();
    r->hist_req++;
}

/* Picks up a finished job. */
void hist_tick(App *a, int64_t now)
{
    Recap *r = &a->rc;
    int i, d;
    if (r->hist_seen == r->hist_done) return;
    SYNC();
    r->hist_seen = r->hist_done;
    a->gen++;
    if (!r->hist_del) return;
    for (i = 0; i < r->nhist; i++) {
        for (d = 0; d < 366 && !r->hist[i].day[d]; d++) {}
        if (d == 366 && r->hist[i].year != r->now.year) drop_year(r, r->hist[i].year);
        memset(r->hist[i].sel, 0, sizeof r->hist[i].sel);
    }
    r->hist_del = 0;
    while (r->hlev && !hist_rows(r, r->hlev, &d, 1)) r->hlev--; /* that month or year is empty now */
    ui_toast(a, "Deleted from your history", now);
}

void hist_input(App *a, unsigned p, int64_t now)
{
    Recap *r = &a->rc;
    int item[32], n = hist_rows(r, r->hlev, item, 32), *sel = &r->hsel[r->hlev], days;
    uint64_t ms;
    if (r->hist_req != r->hist_done) return; /* busy for a moment */
    hist_picked(r, &ms, &days);
    if (r->hconfirm) {
        if (p & (B_CIRCLE | B_CROSS)) r->hconfirm = 0;
        if ((p & B_CROSS) && days) hist_delete(a);
        return;
    }
    if (p & (B_CIRCLE | B_LEFT)) {
        if (r->hlev) r->hlev--;
        else a->opt = 0;
        return;
    }
    if (*sel >= n) *sel = n ? n - 1 : 0;
    if (!n) return;
    if ((p & B_DOWN) && *sel < n - 1) ++*sel;
    if ((p & B_UP) && *sel > 0) --*sel;
    if ((p & B_SQUARE) || (r->hlev == 2 && (p & B_CROSS))) hist_mark(r, r->hlev, item[*sel]);
    else if (p & (B_CROSS | B_RIGHT)) {
        if (r->hlev == 2) return;
        if (!r->hlev) r->hy = item[*sel];
        else r->hm = item[*sel];
        r->hsel[++r->hlev] = 0;
    }
    if (p & B_TRI) {
        if (days) r->hconfirm = 1;
        else ui_toast(a, "Select something first, with Square", now);
    }
}

int recap_work(App *a)
{
    Recap *r = &a->rc;
    if (r->hist_req != r->hist_done && !r->save_job) {
        SYNC();
        hist_work(r);
        SYNC();
        r->hist_done = r->hist_req;
        return 1;
    }
    if (r->save_job) {
        Stats *s = r->save_job;
        SYNC();
        stats_save(s, r);
        stats_free(s);
        free(s);
        SYNC();
        r->save_job = NULL;
        return 1;
    }
    if (r->req != r->done) {
        int i, req = r->req;
        SYNC();
        if (!r->sum_ready) { /* an earlier year, from its file */
            Stats old;
            stats_load(&old, r, r->job_year);
            recap_build(&old, &r->work);
            stats_free(&old);
            SYNC();
            r->sum_ready = 1;
        }
        for (i = 0; i < 3; i++) { /* the story runs on meanwhile */
            const char *path = i == 0 ? (r->work.nsong ? r->work.song[0].path : "") : i == 1 ? (r->work.nartist ? r->work.artist[0].path : "")
                             : r->work.nalbum ? r->work.album[0].path : "";
            Track t;
            if (!path[0] || !lib_read_track(path, &t) || !lib_load_art(&t, r->cover[i], r->job_size)) continue;
            r->mood[i] = lib_mood(r->cover[i], r->job_size);
            SYNC();
            r->cover_ok[i] = 1;
        }
        SYNC();
        r->done = req;
        return 1;
    }
    return 0;
}

/* ----------------------------------------------------------------- story */
enum { S_INTRO, S_TIME, S_ARTIST, S_SONG, S_SONGS, S_ALBUM, S_CLOCK, S_MONTHS, S_END, S_COUNT };
#define SLIDE_MS 7500

static const char *MONTH[12] = {"January", "February", "March", "April", "May", "June",
                                "July", "August", "September", "October", "November", "December"};

int recap_start(App *a, int64_t now)
{
    Recap *r = &a->rc;
    int year = r->years[r->sel];
    int i, busy = r->req != r->done;
    if (!r->dir[0]) return 0;
    if (year == r->now.year && (stats_total(&r->now) < RECAP_MIN_MS || !r->now.n)) return 0;
    if (busy && year != r->job_year) return 0; /* still loading another year's covers */
    if (!busy) {
        for (i = 0; i < 3; i++) {
            r->cover_ok[i] = 0;
            r->mood[i].hue = 265 + i * 55;
            r->mood[i].hue2 = r->mood[i].hue + 40;
            r->mood[i].sat = 1;
        }
        r->sum_ready = year == r->now.year;
        if (r->sum_ready) recap_build(&r->now, &r->work); /* quick: no files involved */
        r->job_year = year;
        r->cover_size = r->job_size = a->art_want < RECAP_COVER ? a->art_want : RECAP_COVER;
        SYNC();
        r->req++;
    }
    r->open = 1;
    r->slide = 0;
    r->slide_at = now;
    r->want_next = 0;
    r->last_auto = 0;
    return 1;
}

void recap_close(App *a)
{
    if (!a->rc.open) return;
    a->rc.open = 0;
    gfx_palette(&a->pal, a->mood.hue, a->mood.hue2, a->mood.sat);
}

static int ready(const Recap *r) { return r->sum_ready; }

static void go(Recap *r, int slide, int64_t now)
{
    if (slide < 0) slide = 0;
    if (slide >= S_COUNT) slide = S_COUNT - 1;
    if (slide > S_INTRO && !ready(r)) { /* still adding up: go as soon as that is done */
        r->want_next = 1;
        return;
    }
    r->want_next = 0;
    if (slide == r->slide && slide == S_COUNT - 1) return;
    r->slide = slide;
    r->slide_at = now;
}

void recap_input(App *a, unsigned pressed, int64_t now)
{
    Recap *r = &a->rc;
    if (pressed & B_CIRCLE) {
        recap_close(a);
        return;
    }
    if (pressed & (B_RIGHT | B_CROSS | B_R1)) go(r, r->slide + 1, now);
    else if (pressed & (B_LEFT | B_L1)) go(r, now - r->slide_at > 2500 ? r->slide : r->slide - 1, now); /* first back = replay */
    else if (r->slide < S_COUNT - 1 && (now - r->slide_at > SLIDE_MS || (r->want_next && ready(r)))) go(r, r->slide + 1, now);
}

static Mood slide_mood(const Recap *r)
{
    static const Mood fixed[S_COUNT] = {{282, 325, 1}, {205, 255, 1}, {0, 0, 0}, {0, 0, 0}, {330, 280, 1}, {0, 0, 0}, {232, 28, 1}, {160, 200, 1}, {292, 38, 1}};
    if (r->slide == S_ARTIST) return r->mood[1];
    if (r->slide == S_SONG) return r->mood[0];
    if (r->slide == S_ALBUM) return r->mood[2];
    return fixed[r->slide];
}

/* 0..1, starting `at` ms into the slide and taking `len` ms: quick start, soft landing. */
static float ease(int t, int at, int len)
{
    float x = (float)(t - at) / len;
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    x = 1 - x;
    return 1 - x * x * x;
}

typedef struct {
    Canvas *c;
    int S, w, h, mx, t; /* t: ms into the slide */
    float out;          /* 1, falling to 0 as the slide leaves */
    uint32_t acc;
} Pen;

/* Text that rises and fades in. align 0 = left, 1 = centred on x. */
static void say(const Pen *p, int x, int y, int face, uint32_t rgb, int a, const char *s, int maxw, int align, int at)
{
    float e = ease(p->t, at, 650);
    int al = (int)(a * e * p->out);
    if (al <= 2) return;
    if (align) {
        int w = gfx_text_w(face, s);
        x -= (maxw && w > maxw ? maxw : w) / 2;
    }
    gfx_text(p->c, x, y + (int)((1 - e) * 26 * p->S), face, rgb, al, s, maxw);
}

static void commas(char *out, uint32_t v)
{
    char d[16];
    int n, i, k = 0;
    snprintf(d, sizeof d, "%u", (unsigned)v);
    n = (int)strlen(d);
    for (i = 0; i < n; i++) {
        if (i && (n - i) % 3 == 0) out[k++] = ',';
        out[k++] = d[i];
    }
    out[k] = 0;
}

static void span(char *out, uint32_t ms) /* "3 h 20 min" */
{
    int m = (int)(ms / 60000);
    if (m >= 60) sprintf(out, "%d h %d min", m / 60, m % 60);
    else sprintf(out, "%d min", m);
}

/* Glitter thrown out from a point. */
static void burst(const Pen *p, int cx, int cy, int at, int n, float reach)
{
    int i, t = p->t - at;
    float e = ease(p->t, at, 2600), fade = 1.0f - (float)t / 3000.0f;
    if (t <= 0 || fade <= 0) return;
    for (i = 0; i < n; i++) {
        uint32_t k = (uint32_t)(i + 3) * 2654435761u;
        float ang = (k & 1023) / 1023.0f * 6.2832f, d = (0.25f + 0.75f * ((k >> 10) & 1023) / 1023.0f) * reach * e;
        float x = cx + cosf(ang) * d, y = cy + sinf(ang) * d * 0.75f + 60.0f * p->S * e * e * 0.6f;
        gfx_circle(p->c, x, y, (1.2f + ((k >> 20) & 3)) * p->S, i % 3 ? p->acc : 0xffffff, (int)(230 * fade * p->out));
    }
}

/* Slow confetti across the whole screen. */
static void confetti(const Pen *p, int n)
{
    static const uint32_t col[5] = {0xffffff, 0xffd166, 0xff6fa8, 0x6fd3ff, 0xb18cff};
    int i, in = (int)(200 * ease(p->t, 300, 900) * p->out);
    if (in <= 0) return;
    for (i = 0; i < n; i++) {
        uint32_t k = (uint32_t)(i + 11) * 2654435761u;
        float a = (k & 1023) / 1023.0f, b = ((k >> 10) & 1023) / 1023.0f, sp = 0.05f + 0.07f * b, y = a + p->t * 0.001f * sp;
        int s = p->S * (3 + (int)((k >> 20) & 3)), flip;
        y -= floorf(y);
        flip = 1 + (int)(fabsf(sinf(p->t * 0.004f * (0.6f + b) + a * 20)) * (s - 1)); /* tumbling */
        gfx_rect(p->c, (int)(b * p->w + sinf(p->t * 0.0011f + a * 30) * 22 * p->S), (int)(y * (p->h + 40) - 20), s, flip, col[i % 5], in);
    }
}

static void cover(const Pen *p, const Recap *r, int which, int x, int y, int at)
{
    float e = ease(p->t, at, 800);
    int s = r->cover_size;
    if (e <= 0 || p->out < 0.35f) return; /* pictures leave with a cut, text fades around them */
    x -= (int)((1 - e) * (x + s + 30));
    if (r->cover_ok[which]) gfx_image(p->c, x, y, s, r->cover[which]);
    else gfx_disc(p->c, x + s / 2, y + s / 2, s / 2 - 12 * p->S, (int)r->mood[which].hue);
}

/* Bars growing up one after the other; `hot` is picked out. */
static void columns(const Pen *p, const uint32_t *v, int n, int hot, int x, int y, int w, int h, int at)
{
    uint32_t max = 1;
    int i, step = w / n, bw = step * 7 / 10;
    for (i = 0; i < n; i++) if (v[i] > max) max = v[i];
    for (i = 0; i < n; i++) {
        float e = ease(p->t, at + i * 900 / n, 900);
        int bh = (int)((float)v[i] / max * h * e), low = 2 * p->S;
        if (bh < low) bh = low;
        gfx_rect(p->c, x + i * step + (step - bw) / 2, y + h - bh, bw, bh, i == hot ? 0xffffff : p->acc, (int)((i == hot ? 250 : 150) * p->out));
    }
}

/* Numbered row with a bar behind it, as used for all top fives. */
static void top_row(const Pen *p, int i, const Top *t, float share, int x, int y, int w, int at, const char *right)
{
    float e = ease(p->t, at, 700), b = ease(p->t, at + 250, 1100);
    int S = p->S, bh = gfx_line_h(FACE_BODY), dx = (int)((1 - e) * 60 * S), al = (int)(255 * e * p->out), rw = gfx_text_w(FACE_BODY, right);
    char num[8];
    if (al <= 2) return;
    gfx_rect(p->c, x + dx, y - 6 * S, (int)(w * share * b), bh + 12 * S, p->acc, al * 70 / 255);
    sprintf(num, "%d", i + 1);
    gfx_text(p->c, x + dx + 14 * S, y, FACE_BODY, p->acc, al, num, 0);
    gfx_text(p->c, x + dx + 44 * S, y, FACE_BODY, 0xffffff, al, t->name, w - rw - 74 * S);
    gfx_text(p->c, x + dx + w - rw - 12 * S, y, FACE_BODY, 0xffffff, al * 200 / 255, right, 0);
}

static int peak(const uint32_t *v, int n)
{
    int i, b = 0;
    for (i = 1; i < n; i++) if (v[i] > v[b]) b = i;
    return b;
}

void recap_draw(App *a, Canvas *c, int64_t now)
{
    Recap *r = &a->rc;
    const Summary *s = &r->sum;
    Mood m = slide_mood(r);
    Pen p;
    int S = (c->h * 2 + 720) / 1440, i, t = (int)(now - r->slide_at), cx = c->w / 2, sh, bh, th, hh, y, tx, tw;
    char buf[200], n1[32], n2[32];

    if (S < 1) S = 1;
    if (ready(r) && !r->last_auto) {
        SYNC();
        r->sum = r->work;
        r->last_auto = 1;
    }
    gfx_set_scale(S);
    sh = gfx_line_h(FACE_SMALL);
    bh = gfx_line_h(FACE_BODY);
    th = gfx_line_h(FACE_TITLE);
    hh = gfx_line_h(FACE_HUGE);
    p.c = c;
    p.S = S;
    p.w = c->w;
    p.h = c->h;
    p.mx = c->w * 7 / 100;
    p.t = t;
    p.out = r->slide < S_COUNT - 1 && t > SLIDE_MS - 350 && ready(r) ? (SLIDE_MS - t) / 350.0f : 1.0f;
    if (p.out < 0) p.out = 0;
    p.acc = gfx_hsv(m.hue, 0.30f * m.sat, 1.0f);

    /* progress, one segment per slide */
    {
        int gap = 6 * S, w = (c->w - 2 * p.mx - gap * (S_COUNT - 1)) / S_COUNT;
        for (i = 0; i < S_COUNT; i++) {
            float f = i < r->slide ? 1.0f : i > r->slide ? 0.0f : r->slide == S_COUNT - 1 ? 1.0f : fminf(1.0f, (float)t / SLIDE_MS);
            gfx_rect(c, p.mx + i * (w + gap), c->h * 6 / 100, w, 3 * S, 0xffffff, 60);
            gfx_rect(c, p.mx + i * (w + gap), c->h * 6 / 100, (int)(w * f), 3 * S, 0xffffff, 230);
        }
    }

    tx = p.mx + r->cover_size + 60 * S; /* column beside a cover */
    tw = c->w - p.mx - tx;
    y = c->h * 30 / 100;
    switch (r->slide) {
    case S_INTRO:
        i = r->years[r->sel];
        sprintf(n1, "%d", i);
        burst(&p, cx, c->h * 42 / 100, 350, 90, 560.0f * S);
        say(&p, cx, c->h * 24 / 100, FACE_BODY, p.acc, 255, "Here it is", 0, 1, 100);
        say(&p, cx, c->h * 30 / 100, FACE_HUGE, 0xffffff, 255, n1, 0, 1, 350);
        say(&p, cx, c->h * 30 / 100 + hh + 6 * S, FACE_TITLE, 0xffffff, 255, i == r->now.year ? "Your year in music so far" : "Your year in music", 0, 1, 900);
        if (!ready(r) && t > 1500) say(&p, cx, c->h * 72 / 100, FACE_SMALL, p.acc, 220, "Adding it all up...", 0, 1, 1500);
        break;
    case S_TIME: {
        uint32_t mins = (uint32_t)(s->ms / 60000);
        float e = ease(t, 500, 2600);
        commas(n1, (uint32_t)(mins * e + 0.5f)); /* counts up */
        say(&p, cx, c->h * 20 / 100, FACE_BODY, p.acc, 255, "You listened for", 0, 1, 100);
        say(&p, cx, c->h * 26 / 100, FACE_HUGE, 0xffffff, 255, n1, 0, 1, 350);
        say(&p, cx, c->h * 26 / 100 + hh, FACE_TITLE, 0xffffff, 255, mins == 1 ? "minute" : "minutes", 0, 1, 500);
        if (mins >= 2880) sprintf(buf, "That's %.1f days without a break", mins / 1440.0f);
        else if (mins >= 120) sprintf(buf, "That's %.1f hours of music", mins / 60.0f);
        else strcpy(buf, "And that's only the beginning");
        say(&p, cx, c->h * 64 / 100, FACE_BODY, p.acc, 255, buf, 0, 1, 3000);
        commas(n1, (uint32_t)s->songs);
        commas(n2, (uint32_t)s->artists);
        sprintf(buf, "%s different song%s by %s artist%s", n1, s->songs == 1 ? "" : "s", n2, s->artists == 1 ? "" : "s");
        say(&p, cx, c->h * 64 / 100 + bh + 8 * S, FACE_BODY, 0xffffff, 230, buf, 0, 1, 3500);
        break;
    }
    case S_ARTIST:
        cover(&p, r, 1, p.mx, (c->h - r->cover_size) / 2, 150);
        y = (c->h - r->cover_size) / 2 - 10 * S;
        say(&p, tx, y, FACE_BODY, p.acc, 255, "Your top artist", tw, 0, 350);
        say(&p, tx, y + bh + 4 * S, FACE_TITLE, 0xffffff, 255, s->artist[0].name, tw, 0, 800);
        span(n1, s->artist[0].ms);
        sprintf(buf, "%s together", n1);
        say(&p, tx, y + bh + th + 6 * S, FACE_BODY, 0xffffff, 220, buf, tw, 0, 1300);
        y += 2 * bh + th + 40 * S;
        for (i = 1; i < s->nartist; i++) {
            span(n1, s->artist[i].ms);
            top_row(&p, i, &s->artist[i], (float)s->artist[i].ms / (s->artist[0].ms + 1), tx, y + (i - 1) * (bh + 16 * S), tw, 1900 + i * 220, n1);
        }
        break;
    case S_SONG:
        confetti(&p, 70);
        cover(&p, r, 0, p.mx, (c->h - r->cover_size) / 2, 150);
        y = c->h / 2 - th - bh;
        burst(&p, p.mx + r->cover_size / 2, c->h / 2, 850, 60, 520.0f * S);
        say(&p, tx, y - bh - 6 * S, FACE_BODY, p.acc, 255, "Your song of the year", tw, 0, 700);
        say(&p, tx, y, FACE_TITLE, 0xffffff, 255, s->song[0].name, tw, 0, 1400);
        say(&p, tx, y + th + 2 * S, FACE_BODY, p.acc, 255, s->song[0].sub, tw, 0, 1700);
        commas(n1, s->song[0].plays);
        span(n2, s->song[0].ms);
        sprintf(buf, "Played %s time%s  |  %s", n1, s->song[0].plays == 1 ? "" : "s", n2);
        say(&p, tx, y + th + bh + 22 * S, FACE_BODY, 0xffffff, 230, buf, tw, 0, 2300);
        break;
    case S_SONGS:
        say(&p, p.mx, c->h * 14 / 100, FACE_TITLE, 0xffffff, 255, "On repeat", 0, 0, 100);
        say(&p, p.mx, c->h * 14 / 100 + th, FACE_BODY, p.acc, 255, "The songs you kept coming back to", 0, 0, 400);
        for (i = 0; i < s->nsong && i < 5; i++) {
            Top line = s->song[i];
            snprintf(line.name, sizeof line.name, "%.55s  -  %.32s", s->song[i].name, s->song[i].sub);
            sprintf(n1, "%u play%s", (unsigned)s->song[i].plays, s->song[i].plays == 1 ? "" : "s");
            top_row(&p, i, &line, (float)(s->song[i].plays + 1) / (s->song[0].plays + 1), p.mx, c->h * 37 / 100 + i * (bh + 26 * S), c->w - 2 * p.mx, 800 + i * 280, n1);
        }
        break;
    case S_ALBUM:
        cover(&p, r, 2, p.mx, (c->h - r->cover_size) / 2, 150);
        y = c->h / 2 - th - bh;
        say(&p, tx, y - bh - 6 * S, FACE_BODY, p.acc, 255, "Your album of the year", tw, 0, 500);
        say(&p, tx, y, FACE_TITLE, 0xffffff, 255, s->nalbum ? s->album[0].name : "No album tags yet", tw, 0, 1000);
        if (!s->nalbum) break;
        say(&p, tx, y + th + 2 * S, FACE_BODY, p.acc, 255, s->album[0].sub, tw, 0, 1300);
        span(n1, s->album[0].ms);
        sprintf(buf, "%s of listening", n1);
        say(&p, tx, y + th + bh + 22 * S, FACE_BODY, 0xffffff, 230, buf, tw, 0, 1900);
        break;
    case S_CLOCK: {
        int k = peak(s->hour, 24), x = p.mx + 20 * S, w = c->w - 2 * x, by = c->h * 40 / 100, ch = c->h * 34 / 100;
        const char *who = k >= 5 && k < 12 ? "You're a morning listener" : k >= 12 && k < 17 ? "Afternoons are your time" : k >= 17 && k < 22 ? "Evenings are for music" : "You're a night owl";
        say(&p, cx, c->h * 14 / 100, FACE_TITLE, 0xffffff, 255, who, 0, 1, 150);
        sprintf(buf, "Your favourite hour starts at %d %s", k % 12 ? k % 12 : 12, k < 12 ? "am" : "pm");
        say(&p, cx, c->h * 14 / 100 + th + 2 * S, FACE_BODY, p.acc, 255, buf, 0, 1, 700);
        columns(&p, s->hour, 24, k, x, by, w, ch, 900);
        for (i = 0; i < 24; i += 6) {
            static const char *lab[4] = {"12 am", "6 am", "12 pm", "6 pm"};
            say(&p, x + i * (w / 24) + w / 48, by + ch + 10 * S, FACE_SMALL, 0xffffff, 200, lab[i / 6], 0, 1, 1200 + i * 30);
        }
        break;
    }
    case S_MONTHS: {
        int k = peak(s->month, 12), x = p.mx + 20 * S, w = c->w - 2 * x, by = c->h * 38 / 100, ch = c->h * 28 / 100;
        struct tm d;
        sprintf(buf, "%s was your biggest month", MONTH[k]);
        say(&p, cx, c->h * 14 / 100, FACE_TITLE, 0xffffff, 255, buf, 0, 1, 150);
        columns(&p, s->month, 12, k, x, by, w, ch, 700);
        for (i = 0; i < 12; i++) {
            sprintf(n1, "%.3s", MONTH[i]);
            say(&p, x + i * (w / 12) + w / 24, by + ch + 8 * S, FACE_SMALL, 0xffffff, i == k ? 255 : 180, n1, 0, 1, 900 + i * 60);
        }
        memset(&d, 0, sizeof d);
        d.tm_year = s->year - 1900;
        d.tm_mday = s->best_day + 1; /* mktime turns "the 73rd of January" into a date */
        d.tm_hour = 12;
        d.tm_isdst = -1;
        mktime(&d);
        span(n1, s->best_ms);
        sprintf(buf, "Biggest day: %d %s, %s", d.tm_mday, MONTH[d.tm_mon], n1);
        say(&p, cx, by + ch + sh + 26 * S, FACE_BODY, p.acc, 255, buf, 0, 1, 2200);
        if (s->streak > 1) sprintf(buf, "Longest streak: %d days in a row  |  %d days with music", s->streak, s->days);
        else sprintf(buf, "%d day%s with music", s->days, s->days == 1 ? "" : "s");
        say(&p, cx, by + ch + sh + bh + 32 * S, FACE_BODY, 0xffffff, 230, buf, 0, 1, 2700);
        break;
    }
    default: {
        int col = (c->w - 2 * p.mx - 60 * S) / 2, x2 = p.mx + col + 60 * S;
        confetti(&p, 45);
        sprintf(buf, "Your %d Recap", s->year);
        say(&p, cx, c->h * 12 / 100, FACE_TITLE, 0xffffff, 255, buf, 0, 1, 100);
        commas(n1, (uint32_t)(s->ms / 60000));
        commas(n2, (uint32_t)s->plays);
        sprintf(buf, "%s minutes  |  %s plays  |  %d songs  |  %d artists", n1, n2, s->songs, s->artists);
        say(&p, cx, c->h * 12 / 100 + th + 2 * S, FACE_BODY, p.acc, 255, buf, 0, 1, 500);
        y = c->h * 36 / 100;
        say(&p, p.mx, y, FACE_SMALL, 0xffffff, 200, "TOP ARTISTS", 0, 0, 800);
        say(&p, x2, y, FACE_SMALL, 0xffffff, 200, "TOP SONGS", 0, 0, 800);
        y += sh + 14 * S;
        for (i = 0; i < 5; i++) {
            if (i < s->nartist) top_row(&p, i, &s->artist[i], 0, p.mx, y + i * (bh + 12 * S), col, 1000 + i * 130, "");
            if (i < s->nsong) top_row(&p, i, &s->song[i], 0, x2, y + i * (bh + 12 * S), col, 1100 + i * 130, "");
        }
        if (s->year == r->now.year) sprintf(buf, "Still counting until 31 December. A new recap starts on 1 January.");
        else sprintf(buf, "Thanks for listening.");
        say(&p, cx, c->h * 80 / 100, FACE_BODY, p.acc, 230, buf, 0, 1, 2200);
        break;
    }
    }
    gfx_hint(c, p.mx, c->h - c->h * 6 / 100 - 8 * S - sh, 0xffffff, 150, "\1 Next    \3 Play your top songs    \2 Close");
}
