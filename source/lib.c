#include "lib.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "jpg.h"
#include "stb_image.h"

/* ------------------------------------------------------------- strings */
void lib_latin1(const char *s, int len, char *out, int outsz)
{
    int o = 0, i = 0;
    while (i < len && o < outsz - 1) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp;
        int n = 0;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < len) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); n = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < len) { cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); n = 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < len) { cp = '?'; n = 4; }
        else { cp = '?'; n = 1; }
        i += n;
        if (cp < 32) cp = ' ';
        /* accented letters the font doesn't have -> the plain letter */
        if (cp >= 0x100 && cp < 0x180)
            cp = (unsigned char)"AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs"[cp - 0x100];
        else if (cp >= 0x1E00 && cp < 0x1EFF) /* Indian and Vietnamese romanisation: dots below and so on */
            cp = (unsigned char)"AaBbBbBbCcDdDdDdDdDdEeEeEeEeEeFfGgHhHhHhHhHhIiIiKkKkKkLlLlLlLlMmMmMmNnNnNnNnOoOoOoOoPpPpRrRrRrRrSsSsSsSsSsTtTtTtTtUuUuUuUuUuVvVvWwWwWwWwWwXxXxYyZzZzZzhtwyasssSsAaAaAaAaAaAaAaAaAaAaAaAaEeEeEeEeEeEeEeEeIiIiOoOoOoOoOoOoOoOoOoOoOoOoUuUuUuUuUuUuUuYyYyYyYy??????"[cp - 0x1E00];
        /* typographic punctuation -> ASCII */
        if (cp == 0x2018 || cp == 0x2019) cp = '\'';
        else if (cp == 0x201C || cp == 0x201D) cp = '"';
        else if (cp == 0x2013 || cp == 0x2014) cp = '-';
        else if (cp == 0x2026) cp = '.';
        if (cp > 255 || (cp >= 127 && cp <= 159)) cp = '?';
        out[o++] = (char)cp;
    }
    out[o] = 0;
}

static int ieq_n(const char *a, const char *b, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

static int icmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y) return x - y;
        if (!x) return 0;
    }
}

/* --------------------------------------------------------------- tags
 * Own reader instead of a full decoder open: it seeks past pictures and audio,
 * so a library scan only reads a few KB per file. */
static uint32_t be24(const unsigned char *b) { return ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | b[2]; }
static uint32_t be32(const unsigned char *b) { return ((uint32_t)b[0] << 24) | be24(b + 1); }
static uint32_t le32(const unsigned char *b) { return ((uint32_t)b[3] << 24) | ((uint32_t)b[2] << 16) | ((uint32_t)b[1] << 8) | b[0]; }

static int key_is(const char *k, int klen, const char *want)
{
    return klen == (int)strlen(want) && ieq_n(k, want, klen);
}

static int tag_int(const char *v, int len)
{
    char tmp[16];
    lib_latin1(v, len > 12 ? 12 : len, tmp, sizeof tmp);
    return atoi(tmp);
}

#define SET(field) lib_latin1(v, vlen, t->field, sizeof t->field)
static void on_comment(Track *t, const char *com, int len)
{
    const char *eq = memchr(com, '=', len), *v;
    int klen, vlen;
    if (!eq) return;
    klen = (int)(eq - com);
    v = eq + 1;
    vlen = len - klen - 1;
    if (key_is(com, klen, "TITLE")) SET(title);
    else if (key_is(com, klen, "ARTIST")) SET(artist);
    else if (key_is(com, klen, "ALBUM")) SET(album);
    else if (key_is(com, klen, "ALBUMARTIST") || key_is(com, klen, "ALBUM ARTIST") || key_is(com, klen, "ALBUM_ARTIST")) SET(albumartist);
    else if (key_is(com, klen, "GENRE")) SET(genre);
    else if (key_is(com, klen, "DATE") || (key_is(com, klen, "YEAR") && !t->date[0])) {
        SET(date);
        t->year = tag_int(v, vlen > 4 ? 4 : vlen);
    } else if (key_is(com, klen, "TRACKNUMBER")) t->track = tag_int(v, vlen);
    else if (key_is(com, klen, "DISCNUMBER")) t->disc = tag_int(v, vlen);
}
#undef SET

static void read_comments(Track *t, const unsigned char *b, uint32_t n)
{
    uint32_t pos, count, len;
    if (n < 8) return;
    len = le32(b);
    if (len > n - 8) return;
    pos = 4 + len;
    count = le32(b + pos);
    pos += 4;
    while (count-- && n - pos >= 4) {
        len = le32(b + pos);
        pos += 4;
        if (len > n - pos) return;
        on_comment(t, (const char *)b + pos, (int)len);
        pos += len;
    }
}

/* Notes where the picture data sits; a front cover (type 3) wins. */
static void read_picture(Track *t, FILE *f, long start, uint32_t n)
{
    unsigned char b[8];
    uint32_t type, len, pos;
    if (n < 32 || fread(b, 1, 8, f) != 8) return;
    type = be32(b);
    len = be32(b + 4); /* MIME type */
    if (len > n - 32) return;
    pos = 8 + len;
    if (fseek(f, start + (long)pos, SEEK_SET) || fread(b, 1, 4, f) != 4) return;
    len = be32(b); /* description */
    if (len > n - 32 || pos + 4 + len + 20 > n) return;
    pos += 4 + len + 16;
    if (fseek(f, start + (long)pos, SEEK_SET) || fread(b, 1, 4, f) != 4) return;
    len = be32(b);
    pos += 4;
    if (!len || len > n - pos) return;
    if (t->has_art && type != 3) return;
    t->has_art = 1;
    t->art_off = (int)(start + (long)pos);
    t->art_len = (int)len;
}

static int read_blocks(Track *t, FILE *f)
{
    unsigned char h[10], si[34];
    long pos = 0;
    int last = 0, ok = 0, guard = 0;
    if (fread(h, 1, 10, f) != 10) return 0;
    if (!memcmp(h, "ID3", 3)) /* some taggers put an ID3v2 block in front */
        pos = 10 + (((long)(h[6] & 127) << 21) | ((h[7] & 127) << 14) | ((h[8] & 127) << 7) | (h[9] & 127));
    if (fseek(f, pos, SEEK_SET) || fread(h, 1, 4, f) != 4 || memcmp(h, "fLaC", 4)) return 0;
    pos += 4;
    while (!last && guard++ < 128) {
        uint32_t n;
        int type;
        if (fseek(f, pos, SEEK_SET) || fread(h, 1, 4, f) != 4) break;
        last = h[0] >> 7;
        type = h[0] & 127;
        n = be24(h + 1);
        pos += 4;
        if (type == 0 && n >= 34) {
            uint64_t total;
            if (fread(si, 1, 34, f) != 34) break;
            t->rate = (int)(be24(si + 10) >> 4);
            t->channels = ((si[12] >> 1) & 7) + 1;
            t->bits = (((si[12] & 1) << 4) | (si[13] >> 4)) + 1;
            total = ((uint64_t)(si[13] & 15) << 32) | be32(si + 14);
            t->dur_ms = t->rate ? (int)(total * 1000 / (uint64_t)t->rate) : 0;
            ok = t->rate > 0;
        } else if (type == 4 && n <= 1024 * 1024) {
            unsigned char *b = malloc(n ? n : 1);
            if (b && fread(b, 1, n, f) == n) read_comments(t, b, n);
            free(b);
        } else if (type == 6) {
            read_picture(t, f, pos, n);
        }
        pos += (long)n;
    }
    return ok;
}

int lib_read_track(const char *path, Track *t)
{
    const char *base, *dot;
    FILE *f;
    int ok;
    memset(t, 0, sizeof *t);
    if (strlen(path) >= sizeof t->path) return 0;
    strcpy(t->path, path);
    f = fopen(path, "rb");
    if (!f) return 0;
    setvbuf(f, NULL, _IOFBF, 16384); /* format and tags usually come in with one read */
    ok = read_blocks(t, f);
    fclose(f);
    if (!ok) return 0;

    if (!t->title[0]) { /* fall back to file name */
        base = strrchr(path, '/');
        base = base ? base + 1 : path;
        dot = strrchr(base, '.');
        lib_latin1(base, dot ? (int)(dot - base) : (int)strlen(base), t->title, sizeof t->title);
    }
    if (!t->artist[0]) strcpy(t->artist, t->albumartist[0] ? t->albumartist : "Unknown Artist");
    if (!t->album[0]) strcpy(t->album, "Unknown Album");
    return 1;
}

/* The lyrics in a file's tags as UTF-8 (free it), or NULL. Timed ones win. */
char *lib_lyrics(const char *path)
{
    static const char *keys[] = {"SYNCEDLYRICS", "LYRICS", "UNSYNCEDLYRICS", "UNSYNCED LYRICS"};
    unsigned char h[10], *b = NULL;
    char *out = NULL;
    uint32_t n = 0, pos, count, len;
    long at = 0;
    int guard, best = 99;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fread(h, 1, 10, f) == 10 && !memcmp(h, "ID3", 3))
        at = 10 + (((long)(h[6] & 127) << 21) | ((h[7] & 127) << 14) | ((h[8] & 127) << 7) | (h[9] & 127));
    if (!fseek(f, at, SEEK_SET) && fread(h, 1, 4, f) == 4 && !memcmp(h, "fLaC", 4))
        for (at += 4, guard = 0; guard < 128; guard++) {
            if (fseek(f, at, SEEK_SET) || fread(h, 1, 4, f) != 4) break;
            n = be24(h + 1);
            if ((h[0] & 127) == 4 && n >= 8 && n <= 1024 * 1024) {
                b = malloc(n);
                if (b && fread(b, 1, n, f) != n) {
                    free(b);
                    b = NULL;
                }
                break;
            }
            if (h[0] >> 7) break;
            at += 4 + (long)n;
        }
    fclose(f);
    if (!b) return NULL;
    len = le32(b);
    if (len <= n - 8) {
        pos = 4 + len;
        count = le32(b + pos);
        pos += 4;
        while (count-- && n - pos >= 4) {
            const char *c, *eq;
            int k;
            len = le32(b + pos);
            pos += 4;
            if (len > n - pos) break;
            c = (const char *)b + pos;
            eq = memchr(c, '=', len);
            for (k = 0; eq && k < 4 && k < best; k++)
                if (key_is(c, (int)(eq - c), keys[k]) && len - (uint32_t)(eq + 1 - c) > 8) {
                    size_t m = len - (size_t)(eq + 1 - c);
                    char *q = malloc(m + 1);
                    if (!q) break;
                    memcpy(q, eq + 1, m);
                    q[m] = 0;
                    free(out);
                    out = q;
                    best = k;
                }
            pos += len;
        }
    }
    free(b);
    return out;
}

/* ---------------------------------------------------------------- scan */
void lib_init(Library *l) { memset(l, 0, sizeof *l); }

void lib_free(Library *l)
{
    free(l->t);
    free(l->al);
    free(l->ar);
    free(l->fo);
    free(l->ao);
    free(l->aal);
    memset(l, 0, sizeof *l);
}

static int has_flac_ext(const char *n)
{
    int len = (int)strlen(n);
    return len > 5 && ieq_n(n + len - 5, ".flac", 5);
}

/* Big backup folders that never hold music; walking them wastes time. */
static int skip_dir(const char *n)
{
    static const char *skip[] = {"PS3ISO", "PSXISO", "PS2ISO", "PSPISO", "BDISO", "DVDISO", "GAMES", "GAMEZ",
                                 "PS3_GAME", "$RECYCLE.BIN", "System Volume Information"};
    unsigned i;
    for (i = 0; i < sizeof skip / sizeof skip[0]; i++)
        if (!icmp(n, skip[i])) return 1;
    return 0;
}

static const Track *find_known(const Library *l, const char *path)
{
    int lo = 0, hi = l->nknown - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, r = strcmp(path, l->known[l->known_by[mid]].path);
        if (!r) return &l->known[l->known_by[mid]];
        if (r < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return NULL;
}

static int scan_dir(Library *l, const char *dir, int depth, ScanCb cb, void *user, int *added)
{
    DIR *d;
    struct dirent *e;
    char *full;
    if (depth > 8) return 0;
    d = opendir(dir);
    if (!d) return 0;
    full = malloc(256); /* heap, not stack: this function is recursive */
    while (full && !l->cancel && (e = readdir(d)) != NULL) {
        struct stat st;
        if (e->d_name[0] == '.') continue;
        if (snprintf(full, 256, "%s/%s", dir, e->d_name) >= 256) continue;
        if (has_flac_ext(e->d_name)) {
            if (l->nt >= MAX_TRACKS) break;
            if (!l->t) l->t = calloc(MAX_TRACKS, sizeof(Track));
            if (!l->t) break;
            {
                int64_t size = 0, mt = 0;
                Track *t = &l->t[l->nt];
                const Track *old;
                if (stat(full, &st) == 0) {
                    size = (int64_t)st.st_size;
                    mt = (int64_t)st.st_mtime;
                }
                old = size ? find_known(l, full) : NULL;
                if (old && old->fsize == size && old->mtime == mt) {
                    *t = *old;
                    l->reused++;
                } else if (!lib_read_track(full, t)) {
                    continue;
                }
                t->fsize = size;
                t->mtime = mt;
                l->nt++;
                (*added)++;
                if (cb) cb(l->nt, full, user);
            }
        } else if (!skip_dir(e->d_name) && stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            scan_dir(l, full, depth + 1, cb, user, added);
        }
    }
    free(full);
    closedir(d);
    return 1;
}

int lib_scan(Library *l, const char *root, ScanCb cb, void *user)
{
    int added = 0, first = l->nt, i;
    if (!scan_dir(l, root, 0, cb, user, &added)) return -1;
    for (i = first; i < l->nt; i++) l->t[i].root_len = (int)strlen(root);
    return added;
}

/* ------------------------------------------------------- sort + groups */
static const char *sort_artist(const Track *t) { return t->albumartist[0] ? t->albumartist : t->artist; }

/* Album titles many artists share: these only belong together per artist. */
static int generic_title(const char *s)
{
    static const char *g[] = {"Unknown Album", "Greatest Hits", "The Greatest Hits", "Best Of", "The Best Of", "The Very Best Of", "Hits",
                              "Singles", "Single", "The Singles", "Live", "Unplugged", "MTV Unplugged", "Demo", "Demos", "EP",
                              "Untitled", "B-Sides", "Remixes", "Essentials", "The Essential", "Anthology", "Collection", "The Collection"};
    unsigned i;
    for (i = 0; i < sizeof g / sizeof g[0]; i++)
        if (!icmp(s, g[i])) return 1;
    return 0;
}

/* 0 if both tracks are on the same album: same title, whoever performs. */
static int cmp_album(const Track *a, const Track *b)
{
    int r = icmp(a->album, b->album);
    return r || !generic_title(a->album) ? r : icmp(sort_artist(a), sort_artist(b));
}

static int cmp_in_album(const Track *a, const Track *b)
{
    int r;
    if (a->disc != b->disc) return a->disc - b->disc;
    if (a->track != b->track) return a->track - b->track;
    r = icmp(a->title, b->title);
    return r ? r : strcmp(a->path, b->path);
}

/* The sorts below work on track numbers; qsort has no way to pass these in. */
static const Track *sort_t;
static const int *sort_group;   /* track -> album number */
static const Album *sort_album;

static int cmp_by_album(const void *pa, const void *pb)
{
    const Track *a = &sort_t[*(const int *)pa], *b = &sort_t[*(const int *)pb];
    int r = cmp_album(a, b);
    return r ? r : cmp_in_album(a, b);
}

static int cmp_final(const void *pa, const void *pb)
{
    int x = *(const int *)pa, y = *(const int *)pb, gx = sort_group[x], gy = sort_group[y], r;
    if (gx == gy) return cmp_in_album(&sort_t[x], &sort_t[y]);
    r = icmp(sort_album[gx].artist, sort_album[gy].artist);
    if (!r) r = icmp(sort_album[gx].name, sort_album[gy].name);
    return r ? r : gx - gy;
}

static int cmp_by_artist(const void *pa, const void *pb)
{
    const Track *a = &sort_t[*(const int *)pa], *b = &sort_t[*(const int *)pb];
    int r = icmp(sort_artist(a), sort_artist(b));
    if (!r) r = icmp(a->album, b->album);
    return r ? r : cmp_in_album(a, b);
}

/* "Imagine Dragons; JID" -> length of "Imagine Dragons" */
static int first_artist(const char *s)
{
    int n = 0;
    while (s[n] && s[n] != ';' && s[n] != '/' && s[n] != ',') n++;
    while (n && s[n - 1] == ' ') n--;
    return n;
}

static void add_to_album(Album *a, const Track *t)
{
    if (!a->count) {
        strncpy(a->name, t->album, sizeof a->name - 1);
        strncpy(a->artist, sort_artist(t), sizeof a->artist - 1);
    } else if (icmp(a->artist, sort_artist(t))) {
        int n = first_artist(a->artist), m = first_artist(sort_artist(t));
        if (n && n == m && ieq_n(a->artist, sort_artist(t), n)) a->artist[n] = 0; /* same lead artist, different guests */
        else strcpy(a->artist, "Various Artists");
    }
    if (!a->year) a->year = t->year;
    a->count++;
    a->dur_ms += t->dur_ms;
}

/* "Track 2" before "Track 10", ignoring case. */
static int cmp_natural(const char *a, int na, const char *b, int nb)
{
    int i = 0, j = 0;
    while (i < na && j < nb) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[j];
        if (isdigit(x) && isdigit(y)) {
            int i0, j0, k;
            while (i < na && a[i] == '0') i++;
            while (j < nb && b[j] == '0') j++;
            for (i0 = i; i < na && isdigit((unsigned char)a[i]); i++) {}
            for (j0 = j; j < nb && isdigit((unsigned char)b[j]); j++) {}
            if (i - i0 != j - j0) return (i - i0) - (j - j0);
            for (k = 0; k < i - i0; k++)
                if (a[i0 + k] != b[j0 + k]) return a[i0 + k] - b[j0 + k];
        } else {
            if (tolower(x) != tolower(y)) return tolower(x) - tolower(y);
            i++;
            j++;
        }
    }
    if ((na - i) != (nb - j)) return (na - i) - (nb - j);
    return na != nb ? na - nb : strncmp(a, b, na);
}

static int cmp_folder(const void *pa, const void *pb)
{
    const Track *x = &sort_t[*(const int *)pa], *y = &sort_t[*(const int *)pb];
    const char *a = x->path + x->root_len + 1, *b = y->path + y->root_len + 1;
    int r;
    if (x->root_len != y->root_len || strncmp(x->path, y->path, x->root_len)) return strcmp(x->path, y->path);
    for (;;) {
        const char *ea = strchr(a, '/'), *eb = strchr(b, '/');
        if (!ea != !eb) return ea ? -1 : 1; /* folders first */
        r = cmp_natural(a, ea ? (int)(ea - a) : (int)strlen(a), b, eb ? (int)(eb - b) : (int)strlen(b));
        if (r || !ea) return r;
        a = ea + 1;
        b = eb + 1;
    }
}

void lib_finish(Library *l)
{
    int i, n = l->nt, *ix, *group;
    Track *sorted;
    Album *tmp;
    if (n == 0) return;
    ix = malloc(sizeof(int) * (size_t)n);
    group = malloc(sizeof(int) * (size_t)n);
    tmp = calloc(n, sizeof(Album));
    sorted = malloc(sizeof(Track) * (size_t)n);
    l->al = calloc(n, sizeof(Album));
    l->ar = calloc(n, sizeof(Artist));
    l->aal = calloc(n, sizeof(Album));
    l->fo = malloc(sizeof(int) * (size_t)n);
    l->ao = malloc(sizeof(int) * (size_t)n);
    l->nal = l->nar = l->naal = 0;
    if (!ix || !group || !tmp || !sorted || !l->al || !l->ar || !l->aal || !l->fo || !l->ao) {
        l->nt = 0; /* out of memory: an empty library rather than a crash */
        free(ix); free(group); free(tmp); free(sorted);
        return;
    }
    /* 1. find the albums by title, and who each one is by */
    for (i = 0; i < n; i++) ix[i] = i;
    sort_t = l->t;
    qsort(ix, n, sizeof(int), cmp_by_album);
    for (i = 0; i < n; i++) {
        const Track *t = &l->t[ix[i]];
        if (!i || cmp_album(&l->t[ix[i - 1]], t)) l->nal++;
        group[ix[i]] = l->nal - 1;
        add_to_album(&tmp[l->nal - 1], t);
    }
    /* 2. put the tracks in that order: album artist, album, disc, number */
    sort_group = group;
    sort_album = tmp;
    qsort(ix, n, sizeof(int), cmp_final);
    l->nal = 0;
    for (i = 0; i < n; i++) {
        sorted[i] = l->t[ix[i]];
        if (!i || group[ix[i]] != group[ix[i - 1]]) {
            l->al[l->nal] = tmp[group[ix[i]]];
            l->al[l->nal++].start = i;
        }
    }
    free(l->t);
    l->t = sorted;
    free(group);
    free(tmp);
    free(ix);
    /* 3. artists have an order of their own, since an album can hold several */
    sort_t = l->t;
    for (i = 0; i < n; i++) l->fo[i] = l->ao[i] = i;
    qsort(l->fo, n, sizeof(int), cmp_folder);
    qsort(l->ao, n, sizeof(int), cmp_by_artist);
    for (i = 0; i < n; i++) {
        const Track *t = &l->t[l->ao[i]], *prev = i ? &l->t[l->ao[i - 1]] : NULL;
        int fresh = !prev || icmp(sort_artist(prev), sort_artist(t));
        if (fresh) {
            Artist *a = &l->ar[l->nar++];
            strncpy(a->name, sort_artist(t), sizeof a->name - 1);
            a->start = i;
            a->album_start = l->naal;
        }
        if (fresh || icmp(prev->album, t->album)) {
            l->aal[l->naal++].start = i;
            l->ar[l->nar - 1].album_count++;
        }
        l->ar[l->nar - 1].count++;
        add_to_album(&l->aal[l->naal - 1], t);
    }
}

/* ----------------------------------------------------------------- art */
Mood lib_mood(const uint32_t *px, int size)
{
    float bin[36] = {0}, sm[36], total = 0, best = 0, second = 0;
    int i, k, n = size * size, b1 = 0, b2 = -1, count = 0;
    Mood m = {210, 230, 0};
    for (i = 0; i < n; i += 5) {
        int r = (int)(px[i] >> 16) & 255, g = (int)(px[i] >> 8) & 255, b = (int)px[i] & 255;
        int hi = r > g ? (r > b ? r : b) : (g > b ? g : b), lo = r < g ? (r < b ? r : b) : (g < b ? g : b), d = hi - lo;
        float h, w = d / 255.0f;
        count++;
        total += w;
        if (d < 24) continue; /* greys have no hue to speak of */
        h = hi == r ? (float)(g - b) / d : hi == g ? 2.0f + (float)(b - r) / d : 4.0f + (float)(r - g) / d;
        if (h < 0) h += 6.0f;
        k = (int)(h * 6.0f + 0.5f) % 36;
        bin[k] += w; /* area times strength: a big calm area beats a small bright spot */
    }
    for (i = 0; i < 36; i++) sm[i] = bin[i] + 0.7f * (bin[(i + 1) % 36] + bin[(i + 35) % 36]) + 0.3f * (bin[(i + 2) % 36] + bin[(i + 34) % 36]);
    for (i = 0; i < 36; i++) if (sm[i] > best) best = sm[b1 = i];
    if (!count || best <= 0) return m;
    for (i = 0; i < 36; i++) {
        int d = abs(i - b1);
        if (d > 18) d = 36 - d;
        if (d >= 4 && sm[i] > second) second = sm[b2 = i];
    }
    m.hue = b1 * 10.0f;
    m.hue2 = b2 >= 0 && second > best * 0.12f ? b2 * 10.0f : m.hue + 18.0f; /* one-colour cover: a close neighbour */
    m.sat = total / count / 0.13f;
    if (m.sat > 1) m.sat = 1;
    return m;
}

static float lanczos(float x)
{
    const float pi = 3.14159265f;
    if (x < 0) x = -x;
    if (x < 1e-4f) return 1.0f;
    if (x >= 3.0f) return 0.0f;
    return 3.0f * sinf(pi * x) * sinf(pi * x / 3.0f) / (pi * pi * x * x);
}

/* Scales a side x side RGB picture to size x size with a Lanczos filter (keeps
 * fine lettering crisp, both ways) and a light sharpening. Very large covers are
 * first averaged down by a whole factor to save time. */
static int scale_cover(const unsigned char *src, int side, int pitch, uint32_t *out, int size)
{
    int k = side / (size * 2), n, taps, x, y, c, i, *first = NULL;
    float *a = NULL, *b = NULL, *wt = NULL, ratio, sc;
    if (k < 1) k = 1;
    n = side / k;
    ratio = (float)n / size;
    sc = ratio > 1.0f ? ratio : 1.0f;
    taps = (int)(6.0f * sc) + 2;
    a = malloc(sizeof(float) * 3 * (size_t)n * size); /* n rows, already `size` wide */
    b = malloc(sizeof(float) * 3 * (size_t)size * size);
    wt = malloc(sizeof(float) * (size_t)taps * size);
    first = malloc(sizeof(int) * (size_t)size);
    if (a && b && wt && first) {
        float *row = malloc(sizeof(float) * 3 * (size_t)n), inv = 1.0f / (k * k);
        for (x = 0; x < size; x++) {
            float mid = (x + 0.5f) * ratio - 0.5f, sum = 0;
            first[x] = (int)floorf(mid - 3.0f * sc) + 1;
            for (i = 0; i < taps; i++) sum += wt[x * taps + i] = lanczos((first[x] + i - mid) / sc);
            for (i = 0; i < taps; i++) wt[x * taps + i] /= sum;
        }
        for (y = 0; row && y < n; y++) {
            for (x = 0; x < n; x++)
                for (c = 0; c < 3; c++) {
                    int s = 0, u, v;
                    for (v = 0; v < k; v++)
                        for (u = 0; u < k; u++) s += src[(size_t)(y * k + v) * pitch + (x * k + u) * 3 + c];
                    row[x * 3 + c] = s * inv;
                }
            for (x = 0; x < size; x++) {
                float r = 0, g = 0, l = 0;
                for (i = 0; i < taps; i++) {
                    int q = first[x] + i;
                    float w = wt[x * taps + i];
                    q = q < 0 ? 0 : q >= n ? n - 1 : q;
                    r += w * row[q * 3]; g += w * row[q * 3 + 1]; l += w * row[q * 3 + 2];
                }
                a[((size_t)y * size + x) * 3] = r;
                a[((size_t)y * size + x) * 3 + 1] = g;
                a[((size_t)y * size + x) * 3 + 2] = l;
            }
        }
        if (row) {
            for (y = 0; y < size; y++) {
                float *d = b + (size_t)y * size * 3;
                memset(d, 0, sizeof(float) * 3 * (size_t)size);
                for (i = 0; i < taps; i++) {
                    int q = first[y] + i;
                    float w = wt[y * taps + i];
                    const float *s = a + (size_t)(q < 0 ? 0 : q >= n ? n - 1 : q) * size * 3;
                    for (x = 0; x < size * 3; x++) d[x] += w * s[x];
                }
            }
            for (y = 0; y < size; y++)
                for (x = 0; x < size; x++) {
                    int up = y ? -size * 3 : 0, dn = y < size - 1 ? size * 3 : 0, lt = x ? -3 : 0, rt = x < size - 1 ? 3 : 0;
                    uint32_t px = 0;
                    for (c = 0; c < 3; c++) {
                        const float *p = b + ((size_t)y * size + x) * 3 + c;
                        float v = p[0] + 0.14f * (4.0f * p[0] - p[up] - p[dn] - p[lt] - p[rt]);
                        px = (px << 8) | (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : (int)(v + 0.5f));
                    }
                    out[y * size + x] = px;
                }
        }
        y = row != NULL;
        free(row);
    } else {
        y = 0;
    }
    free(a);
    free(b);
    free(wt);
    free(first);
    return y;
}

int lib_load_art(const Track *t, uint32_t *out, int size)
{
    struct { unsigned char *data; size_t size; } p;
    FILE *f;
    int w, h, comp, ok;
    unsigned char *img;

    if (!t->has_art || t->art_len <= 0 || t->art_len > 16 * 1024 * 1024) return 0;
    p.size = (size_t)t->art_len;
    p.data = malloc(p.size);
    if (!p.data) return 0;
    f = fopen(t->path, "rb");
    if (!f || fseek(f, t->art_off, SEEK_SET) || fread(p.data, 1, p.size, f) != p.size) {
        if (f) fclose(f);
        free(p.data);
        return 0;
    }
    fclose(f);
    img = jpg_small(p.data, p.size, size > 256 ? size * 5 / 4 : size, &w, &h);
    if (img) {
        free(p.data);
    } else {
    if (!stbi_info_from_memory(p.data, (int)p.size, &w, &h, &comp) || (long)w * h > 10000000L) {
        free(p.data);
        return 0;
    }
    img = stbi_load_from_memory(p.data, (int)p.size, &w, &h, &comp, 3);
    free(p.data);
    if (!img) return 0;
    }
    { /* centre-crop to a square */
        int side = w < h ? w : h;
        ok = scale_cover(img + ((size_t)((h - side) / 2) * w + (w - side) / 2) * 3, side, w * 3, out, size);
    }
    stbi_image_free(img);
    return ok;
}

/* ----------------------------------------------------------- library file */
static const Track *index_t;
static int cmp_index(const void *a, const void *b) { return strcmp(index_t[*(const int *)a].path, index_t[*(const int *)b].path); }

int *lib_index(const Library *l)
{
    int *ix = malloc(sizeof(int) * (size_t)(l->nt ? l->nt : 1)), i;
    if (!ix) return NULL;
    for (i = 0; i < l->nt; i++) ix[i] = i;
    index_t = l->t;
    qsort(ix, l->nt, sizeof(int), cmp_index);
    return ix;
}

#define DB_MAGIC 0x46444C32 /* "FDL2" */

int lib_save(const Library *l, const char *path)
{
    char tmp[256];
    int head[4] = {DB_MAGIC, (int)sizeof(Track), l->nt, 0}, ok;
    FILE *f;
    head[3] = head[0] ^ head[1] ^ head[2];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    f = fopen(tmp, "wb");
    if (!f) return 0;
    ok = fwrite(head, sizeof head, 1, f) == 1 && (!l->nt || fwrite(l->t, sizeof(Track), l->nt, f) == (size_t)l->nt);
    ok &= fclose(f) == 0;
    remove(path); /* swap in only a complete file */
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        return 0;
    }
    return 1;
}

int lib_load(Library *l, const char *path)
{
    int head[4], i, ok;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    ok = fread(head, sizeof head, 1, f) == 1 && head[0] == DB_MAGIC && head[1] == (int)sizeof(Track) && head[2] > 0 &&
         head[2] <= MAX_TRACKS && head[3] == (head[0] ^ head[1] ^ head[2]);
    if (ok) {
        l->t = calloc((size_t)head[2], sizeof(Track));
        ok = l->t && fread(l->t, sizeof(Track), head[2], f) == (size_t)head[2];
    }
    fclose(f);
    for (i = 0; ok && i < head[2]; i++) { /* never trust a file blindly */
        Track *t = &l->t[i];
        t->path[sizeof t->path - 1] = t->title[sizeof t->title - 1] = t->artist[sizeof t->artist - 1] = 0;
        t->album[sizeof t->album - 1] = t->albumartist[sizeof t->albumartist - 1] = 0;
        t->genre[sizeof t->genre - 1] = t->date[sizeof t->date - 1] = 0;
        if (t->root_len < 1 || t->root_len >= (int)strlen(t->path) || t->path[t->root_len] != '/') ok = 0;
    }
    if (!ok) {
        free(l->t);
        l->t = NULL;
        return 0;
    }
    l->nt = head[2];
    return 1;
}
