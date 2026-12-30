#include "lyrics.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "https.h"
#include "lib.h"

static int digits(const char **s, int max)
{
    int v = 0, n = 0;
    while (**s >= '0' && **s <= '9' && n < max) v = v * 10 + *(*s)++ - '0', n++;
    return n ? v : -1;
}

/* "[01:23.45]" -> milliseconds, and moves past it; -1 if it isn't one. */
static int stamp(const char **s)
{
    const char *p = *s;
    char open = *p, close = open == '[' ? ']' : '>';
    int m, sec, f = 0, k;
    if (open != '[' && open != '<') return -1;
    p++;
    if ((m = digits(&p, 3)) < 0 || *p++ != ':' || (sec = digits(&p, 2)) < 0) return -1;
    if (*p == '.' || *p == ':') {
        const char *q = ++p;
        f = digits(&p, 3);
        if (f < 0) f = 0;
        for (k = (int)(p - q); k < 3; k++) f *= 10;
    }
    if (*p++ != close) return -1;
    *s = p;
    return (m * 60 + sec) * 1000 + f;
}

static void put(Lyrics *l, int ms, const char *s, int len)
{
    char buf[480];
    int n = 0, i;
    while (len && *s == ' ') s++, len--;
    for (i = 0; i < len && n < (int)sizeof buf - 1;) { /* drop word-by-word times */
        const char *q = s + i;
        if (*q == '<' && stamp(&q) >= 0 && q <= s + len) i = (int)(q - s);
        else if (s[i] == '\r') i++;
        else buf[n++] = s[i++];
    }
    while (n && buf[n - 1] == ' ') n--;
    if (l->n == LY_LINES) return;
    if (!n && l->n && !l->line[l->n - 1][0] && !l->timed) return; /* one empty line is enough */
    for (i = l->n; i > 0 && l->ms[i - 1] > ms; i--) { /* times may come in any order */
        l->ms[i] = l->ms[i - 1];
        memcpy(l->line[i], l->line[i - 1], sizeof l->line[i]);
    }
    l->ms[i] = ms;
    lib_latin1(buf, n, l->line[i], sizeof l->line[i]);
    l->n++;
}

/* Share of the text that is in some other script, in percent. */
static int foreign(const char *s)
{
    int all = 0, other = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c & 0xC0) == 0x80 || c <= ' ' || (c >= '0' && c <= '9') || strchr("[]:.<>", c)) continue;
        all++;
        if (c >= 0xCD && c != 0xE1 && c != 0xE2) other++; /* E1 is mostly romanisation, E2 punctuation */
    }
    return all ? other * 100 / all : 0;
}

void lyrics_parse(Lyrics *l, const char *s)
{
    int offset = 0, pass;
    memset(l, 0, sizeof *l);
    if (!strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
    if (foreign(s) > 30) {
        l->state = LY_SCRIPT;
        return;
    }
    for (pass = 0; pass < 2 && !l->n; pass++) { /* with times; failing that, as plain text */
        const char *p = s;
        l->timed = !pass;
        while (*p) {
            const char *e = strchr(p, '\n'), *q = p;
            int t[16], n = 0, i;
            if (!e) e = p + strlen(p);
            while (q < e && *q == ' ') q++;
            while (n < 16 && q < e && *q == '[' && (t[n] = stamp(&q)) >= 0) n++;
            if (!n && !strncmp(q, "[offset:", 8)) offset = atoi(q + 8);
            if (!pass)
                for (i = 0; i < n; i++) put(l, t[i], q, (int)(e - q));
            else if (*q != '[' || !memchr(q, ':', (size_t)(e - q))) put(l, 0, q, (int)(e - q)); /* not "[ar:...]" */
            p = *e ? e + 1 : e;
        }
    }
    for (pass = 0; l->timed && pass < l->n; pass++) l->ms[pass] -= offset; /* positive = sooner */
    while (l->n && !l->timed && !l->line[l->n - 1][0]) l->n--;
    l->state = l->n ? LY_OK : LY_NONE;
}

void lyrics_load(Lyrics *l, const char *path)
{
    char p[256], *text = NULL;
    const char *dot = strrchr(path, '.');
    FILE *f;
    int k;
    memset(l, 0, sizeof *l);
    for (k = 0; k < 2 && !text; k++) {
        if (!dot || snprintf(p, sizeof p, "%.*s%s", (int)(dot - path), path, k ? ".LRC" : ".lrc") >= (int)sizeof p) break;
        if ((f = fopen(p, "rb")) != NULL) {
            if ((text = malloc(65537)) != NULL) text[fread(text, 1, 65536, f)] = 0;
            fclose(f);
        }
    }
    if (!text) text = lib_lyrics(path);
    if (text) lyrics_parse(l, text);
    free(text);
}

int lyrics_at(const Lyrics *l, int ms, int dur)
{
    int i;
    if (!l->n) return -1;
    if (!l->timed) { /* no times: move along with the song */
        if (dur <= 0) return 0;
        i = (int)((long long)ms * l->n / dur);
        return i >= l->n ? l->n - 1 : i;
    }
    for (i = 0; i < l->n && l->ms[i] <= ms + 150; i++) {}
    return i - 1;
}

/* ----------------------------------------------------------- LRCLIB
 * https://lrclib.net: a free, open collection of lyrics. */
const char *lyrics_host = "lrclib.net";
int lyrics_port = 443;
#define ANSWER (384 * 1024)

/* Skips one JSON value; returns the character after it, or NULL if damaged. */
static const char *json_skip(const char *p)
{
    int depth = 0;
    for (; *p; p++) {
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
            if (!*p) return NULL;
            if (!depth) return p + 1;
        } else if (*p == '{' || *p == '[') {
            if (++depth > 32) return NULL;
        } else if (*p == '}' || *p == ']') {
            if (!depth) return p; /* end of what holds a plain number */
            if (!--depth) return p + 1;
        } else if (*p == ',' && !depth) return p;
    }
    return NULL;
}

/* The value of `name` in the object at p ("{..."), or NULL. */
static const char *json_field(const char *p, const char *name)
{
    size_t n = strlen(name);
    if (*p++ != '{') return NULL;
    while (p && *p) {
        const char *key;
        int hit;
        while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r' || *p == '\t') p++;
        if (*p != '"') return NULL;
        key = p + 1;
        if (!(p = json_skip(p))) return NULL;
        hit = (size_t)(p - 1 - key) == n && !strncmp(key, name, n);
        while (*p == ' ' || *p == ':') p++;
        if (hit) return p;
        p = json_skip(p);
    }
    return NULL;
}

static int hex4(const char *p)
{
    int v = 0, i;
    for (i = 0; i < 4; i++) {
        char c = p[i];
        v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
        if (!c) return 0;
    }
    return v;
}

/* Copies a JSON string as UTF-8 (free it); NULL for null or an empty one. */
static char *json_text(const char *p)
{
    const char *end;
    char *out, *o;
    if (!p || *p != '"' || !(end = json_skip(p)) || end - p <= 2) return NULL;
    if (!(out = o = malloc((size_t)(end - p) + 1))) return NULL; /* escapes only ever get shorter */
    for (p++, end--; p < end; p++) {
        unsigned c;
        if (*p != '\\') {
            *o++ = *p;
            continue;
        }
        p++;
        if (*p == 'n') *o++ = '\n';
        else if (*p == 't') *o++ = ' ';
        else if (*p == 'r' || *p == 'b' || *p == 'f') {}
        else if (*p == 'u' && end - p > 4) {
            c = (unsigned)hex4(p + 1);
            p += 4;
            if (c >= 0xD800 && c < 0xE000) c = '?'; /* half of an emoji or the like */
            if (c < 0x80) { if (c) *o++ = (char)c; }
            else if (c < 0x800) { *o++ = (char)(0xC0 | c >> 6); *o++ = (char)(0x80 | (c & 63)); }
            else { *o++ = (char)(0xE0 | c >> 12); *o++ = (char)(0x80 | (c >> 6 & 63)); *o++ = (char)(0x80 | (c & 63)); }
        } else *o++ = *p;
    }
    *o = 0;
    return out;
}

/* Appends "&name=value", value given in Latin-1. */
static void param(char *url, size_t cap, const char *name, const char *v, int len)
{
    size_t n = strlen(url);
    int i, k;
    n += (size_t)snprintf(url + n, cap - n, "%c%s=", strchr(url, '?') ? '&' : '?', name);
    for (i = 0; i < len && v[i] && n + 8 < cap; i++) {
        unsigned char c = (unsigned char)v[i], b[2] = {0, 0};
        k = 1;
        b[0] = c;
        if (c >= 0x80) {
            b[0] = (unsigned char)(0xC0 | c >> 6);
            b[1] = (unsigned char)(0x80 | (c & 63));
            k = 2;
        }
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) url[n++] = (char)c, url[n] = 0;
        else n += (size_t)snprintf(url + n, cap - n, k == 2 ? "%%%02X%%%02X" : "%%%02X", b[0], b[1]);
    }
}

static int starts(const char *s, const char *w)
{
    for (; *w; s++, w++) if ((*s >= 'A' && *s <= 'Z' ? *s + 32 : *s) != *w) return 0;
    return 1;
}

/* Length of the title without "(feat. ...)", "[Remastered]", "- From ..." */
static int plain_title(const char *t)
{
    int i;
    for (i = 1; t[i]; i++) {
        const char *q = t + i;
        if (*q != ' ') continue;
        q++;
        if (*q == '(' || *q == '[') {
            q++;
            if (starts(q, "feat") || starts(q, "ft") || starts(q, "with ") || starts(q, "from ") || starts(q, "remaster") || starts(q, "20") ||
                starts(q, "original") || starts(q, "official") || starts(q, "bonus") || starts(q, "explicit")) return i;
        } else if (starts(q, "feat.") || starts(q, "ft.") || starts(q, "- from ") || starts(q, "- remaster") || starts(q, "- 20")) return i;
    }
    return i;
}

/* What one answer is worth: timed in the right length beats plain text. */
static int rate(const char *obj, int secs)
{
    const char *d = json_field(obj, "duration"), *s = json_field(obj, "syncedLyrics"), *p = json_field(obj, "plainLyrics"), *in = json_field(obj, "instrumental");
    int off = d && secs ? abs((int)(atof(d) + 0.5) - secs) : 99, score = 0;
    char *t;
    if (off > 12) return 0;
    if (s && *s == '"') score = off <= 3 ? 100 : 20; /* timed for another version: wrong all the way */
    else if (p && *p == '"') score = 40;
    else if (in && *in == 't') return off <= 3 ? 10 : 0;
    else return 0;
    t = json_text(score == 40 || !s ? p : s);
    if (!t || foreign(t) > 30) score /= 10;
    free(t);
    return score - off;
}

static void take(Lyrics *l, const char *obj, int secs, char **keep)
{
    const char *d = json_field(obj, "duration"), *in = json_field(obj, "instrumental");
    int off = d && secs ? abs((int)(atof(d) + 0.5) - secs) : 99;
    char *t = off <= 3 ? json_text(json_field(obj, "syncedLyrics")) : NULL;
    if (!t) t = json_text(json_field(obj, "plainLyrics"));
    if (t) lyrics_parse(l, t);
    else if (in && *in == 't') l->state = LY_INSTR;
    *keep = t;
}

static uint32_t hash(uint32_t h, const char *s)
{
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return (h ^ 255u) * 16777619u;
}

void lyrics_online(Lyrics *l, const char *title, const char *artist, int dur, const char *dir,
                   volatile int *quit, void (*log)(const char *))
{
    static uint32_t missed[64]; /* not asked for again until the next start */
    static int nmissed;
    char url[900], path[160], msg[160], *b, *text = NULL;
    int secs = (dur + 500) / 1000, i, status = 0, err = 0, detail = 0, n, alen = 0, tlen = plain_title(title), marks = 0;
    uint32_t key = hash(hash(2166136261u, title), artist) ^ (uint32_t)secs;
    FILE *f;
    memset(l, 0, sizeof *l);
    snprintf(path, sizeof path, "%s/%08x.lrc", dir, (unsigned)key);
    if (dir[0] && (f = fopen(path, "rb")) != NULL) {
        if ((text = malloc(65537)) != NULL) {
            text[fread(text, 1, 65536, f)] = 0;
            lyrics_parse(l, text);
            free(text);
            text = NULL;
        }
        fclose(f);
        l->online = 1;
        if (l->state != LY_NONE) return;
    }
    for (i = 0; i < 64; i++) if (missed[i] == key) return;
    for (i = 0; title[i]; i++) marks += title[i] == '?';
    if (marks > 3 || !strcmp(artist, "Unknown Artist")) return; /* a title in letters we don't have, or no tags */
    while (artist[alen] && artist[alen] != ';' && artist[alen] != '/') alen++; /* the first of several */
    if (!(b = malloc(ANSWER))) return;
    /* The search answers with every version of a song, so one question is
     * nearly always enough. */
    for (i = 0; i < 2 && !*quit && l->state == LY_NONE; i++) {
        const char *best = NULL, *p;
        int top = 0;
        strcpy(url, "/api/search");
        if (i) { /* loosely, anywhere in title or artist */
            char q[200];
            snprintf(q, sizeof q, "%.*s %.*s", tlen, title, alen, artist);
            param(url, sizeof url, "q", q, (int)strlen(q));
        } else {
            param(url, sizeof url, "track_name", title, tlen);
            param(url, sizeof url, "artist_name", artist, alen);
        }
        n = https_get(lyrics_host, lyrics_port, url, b, ANSWER, &status, &err, &detail, quit);
        if (n < 0 || status == 429 || status >= 500) {
            l->state = err == NET_DATE ? LY_DATE : LY_OFFLINE;
            break;
        }
        if (status != 200) continue; /* 404: not in the collection */
        p = b;
        while (*p == ' ' || *p == '[' || *p == '\n') p++;
        while (*p == '{') {
            const char *next = json_skip(p);
            int r = next ? rate(p, secs) : 0;
            if (r > top) {
                top = r;
                best = p;
            }
            if (!next) break;
            for (p = next; *p == ',' || *p == ' ' || *p == '\n';) p++;
        }
        if (best) take(l, best, secs, &text);
    }
    l->online = 1;
    if (l->state == LY_OK && text && dir[0] && (f = fopen(path, "wb")) != NULL) {
        fputs(text, f);
        fclose(f);
    }
    if (l->state == LY_NONE || l->state == LY_INSTR || l->state == LY_SCRIPT) missed[nmissed++ % 64] = key;
    if (log) {
        snprintf(msg, sizeof msg, "lyrics for %.60s: state %d, %d lines (http %d, net %d, tls %d)", title, l->state, l->n, status, err, detail);
        log(msg);
    }
    free(text);
    free(b);
}
