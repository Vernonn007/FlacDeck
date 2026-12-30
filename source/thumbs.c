#include "thumbs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SYNC() __sync_synchronize()

/* Songs of one album carry the same picture, so they share one entry. */
uint32_t thumb_key(const Track *t)
{
    uint32_t h = 2166136261u;
    const char *s;
    for (s = t->album; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return (h ^ (uint32_t)t->art_len) * 16777619u;
}

const uint32_t *thumb_get(Thumbs *h, const Track *t, int size)
{
    uint32_t key;
    int i, best = -1;
    if (!t || !t->has_art) return NULL;
    key = thumb_key(t);
    for (i = 0; i < TH_N; i++) {
        Thumb *s = &h->s[i];
        if (s->state != TH_FREE && s->key == key && s->size == size) {
            s->used = h->clock;
            return s->state == TH_READY ? s->px : NULL;
        }
        if (s->state != TH_BUSY && (best < 0 || (s->state == TH_FREE && h->s[best].state != TH_FREE) ||
                                    (h->s[best].state != TH_FREE && s->used < h->s[best].used))) best = i;
    }
    if (best < 0 || (h->s[best].state != TH_FREE && h->s[best].used == h->clock)) return NULL; /* all in use on this page */
    free(h->s[best].px);
    memset(&h->s[best], 0, sizeof h->s[best]);
    h->s[best].key = key;
    h->s[best].size = size;
    h->s[best].state = TH_WANTED;
    h->s[best].used = h->clock;
    h->s[best].seq = ++h->seq;
    h->s[best].t = *t;
    return NULL;
}

const uint16_t *thumb_tiny(const Thumbs *h, const Track *t)
{
    uint32_t key;
    int i, n = h->ntiny;
    if (!t || !t->has_art) return NULL;
    key = thumb_key(t);
    SYNC();
    for (i = 0; i < n; i++) if (h->tiny_key[i] == key) return h->tiny_px[i];
    return NULL;
}

static void post(Thumbs *h, const Track *t, uint32_t key, int size)
{
    h->job_t = *t;
    h->job_key = key;
    h->job_size = size;
    SYNC();
    h->req++;
}

void thumbs_pump(Thumbs *h, const Library *l)
{
    int i, pick = -1;
    if (h->req != h->done) return;
    SYNC();
    if (h->slot > 0) {
        Thumb *s = &h->s[h->slot - 1];
        s->px = h->job_px;
        s->state = h->job_ok ? TH_READY : TH_NONE;
        h->job_px = NULL;
        h->slot = 0;
        h->gen++;
    } else if (h->slot < 0) {
        if (!h->job_ok) h->bad[h->nbad++ % 64] = h->job_key;
        free(h->job_px);
        h->job_px = NULL;
        h->slot = 0;
    }
    for (i = 0; i < TH_N; i++) { /* the page on screen first, top to bottom */
        const Thumb *s = &h->s[i], *b = pick >= 0 ? &h->s[pick] : NULL;
        if (s->state == TH_WANTED && (!b || s->used > b->used || (s->used == b->used && s->seq < b->seq))) pick = i;
    }
    if (pick >= 0) {
        h->s[pick].state = TH_BUSY;
        h->slot = pick + 1;
        post(h, &h->s[pick].t, h->s[pick].key, h->s[pick].size);
        return;
    }
    if (!h->ahead_size || !h->dir[0] || !h->tiny_read) return;
    for (i = 0; i < 8 && h->cursor < l->nt; i++) { /* a few per frame */
        const Track *t = &l->t[h->cursor++];
        uint32_t key;
        int k;
        if (!t->has_art || thumb_tiny(h, t)) continue;
        key = thumb_key(t);
        for (k = 0; k < 64 && h->bad[k] != key; k++) {}
        if (k < 64) continue;
        h->slot = -1;
        post(h, t, key, h->ahead_size);
        return;
    }
}

/* ------------------------------------------------------------ on the disk
 * Brightness for every pixel, colour for every fourth: half the size of plain
 * RGB and just as good to look at. */
static int cl(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static void pack(const uint32_t *px, int n, unsigned char *out)
{
    int h = n / 2, x, y;
    unsigned char *u = out + n * n, *v = u + h * h;
    for (y = 0; y < n * n; y++) {
        int r = (int)(px[y] >> 16) & 255, g = (int)(px[y] >> 8) & 255, b = (int)px[y] & 255;
        out[y] = (unsigned char)((19595 * r + 38470 * g + 7471 * b + 32768) >> 16);
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < h; x++) {
            const uint32_t *p = px + 2 * y * n + 2 * x;
            int r = 0, g = 0, b = 0, i;
            for (i = 0; i < 4; i++) {
                uint32_t q = p[(i >> 1) * n + (i & 1)];
                r += (int)(q >> 16) & 255;
                g += (int)(q >> 8) & 255;
                b += (int)q & 255;
            }
            u[y * h + x] = (unsigned char)cl((-11059 * r - 21709 * g + 32768 * b + (128 << 18) + 131072) >> 18);
            v[y * h + x] = (unsigned char)cl((32768 * r - 27439 * g - 5329 * b + (128 << 18) + 131072) >> 18);
        }
}

static void unpack(const unsigned char *in, int n, uint32_t *px)
{
    int h = n / 2, x, y;
    const unsigned char *u = in + n * n, *v = u + h * h;
    for (y = 0; y < n; y++)
        for (x = 0; x < n; x++) {
            int k = (y / 2 < h ? y / 2 : h - 1) * h + (x / 2 < h ? x / 2 : h - 1), l = (in[y * n + x] << 16) + 32768, b = u[k] - 128, r = v[k] - 128;
            px[y * n + x] = (uint32_t)cl((l + 91881 * r) >> 16) << 16 | (uint32_t)cl((l - 22554 * b - 46802 * r) >> 16) << 8 | (uint32_t)cl((l + 116130 * b) >> 16);
        }
}

static void tiny_path(const Thumbs *h, char *out, int sz) { snprintf(out, sz, "%s/tiny.dat", h->dir); }

static int tiny_add(Thumbs *h, uint32_t key, const uint16_t *px)
{
    int n = h->ntiny;
    if (n >= MAX_TRACKS || !(h->tiny_px[n] = malloc(TINY * TINY * 2))) return 0;
    memcpy(h->tiny_px[n], px, TINY * TINY * 2);
    h->tiny_key[n] = key;
    SYNC();
    h->ntiny = n + 1;
    return 1;
}

static int tiny_has(const Thumbs *h, uint32_t key)
{
    int i;
    for (i = 0; i < h->ntiny; i++) if (h->tiny_key[i] == key) return 1;
    return 0;
}

static void tiny_load(Thumbs *h)
{
    char path[128];
    struct { uint32_t key; uint16_t px[TINY * TINY]; } r;
    FILE *f = NULL;
    tiny_path(h, path, sizeof path);
    if (h->dir[0]) f = fopen(path, "rb");
    if (f) {
        while (fread(&r, sizeof r, 1, f) == 1)
            if (!tiny_has(h, r.key) && !tiny_add(h, r.key, r.px)) break;
        fclose(f);
        if (h->dir[0] && (f = fopen(path, "rb")) != NULL) {
            long len = 0;
            if (!fseek(f, 0, SEEK_END)) len = ftell(f);
            fclose(f);
            if (len % (long)sizeof r && (f = fopen(path, "wb")) != NULL) { /* cut off while writing: put it right */
                int i;
                for (i = 0; i < h->ntiny; i++) {
                    r.key = h->tiny_key[i];
                    memcpy(r.px, h->tiny_px[i], sizeof r.px);
                    fwrite(&r, sizeof r, 1, f);
                }
                fclose(f);
            }
        }
    }
    SYNC();
    h->tiny_read = 1;
}

static void tiny_make(Thumbs *h, uint32_t key, const uint32_t *px, int n)
{
    struct { uint32_t key; uint16_t px[TINY * TINY]; } r;
    char path[128];
    FILE *f;
    int x, y, i, j;
    if (tiny_has(h, key) || n < TINY) return;
    r.key = key;
    for (y = 0; y < TINY; y++)
        for (x = 0; x < TINY; x++) {
            int x0 = x * n / TINY, x1 = (x + 1) * n / TINY, y0 = y * n / TINY, y1 = (y + 1) * n / TINY, R = 0, G = 0, B = 0, k = (x1 - x0) * (y1 - y0);
            for (j = y0; j < y1; j++)
                for (i = x0; i < x1; i++) {
                    uint32_t q = px[j * n + i];
                    R += (int)(q >> 16) & 255;
                    G += (int)(q >> 8) & 255;
                    B += (int)q & 255;
                }
            r.px[y * TINY + x] = (uint16_t)((R / k) >> 3 << 11 | (G / k) >> 2 << 5 | (B / k) >> 3);
        }
    if (!tiny_add(h, key, r.px) || !h->dir[0]) return;
    tiny_path(h, path, sizeof path);
    if ((f = fopen(path, "ab")) != NULL) {
        fwrite(&r, sizeof r, 1, f);
        fclose(f);
    }
}

int thumbs_work(Thumbs *h)
{
    char path[160], tmp[170];
    int n;
    size_t bytes;
    unsigned char *buf;
    FILE *f;
    if (!h->tiny_read) {
        tiny_load(h);
        return 1;
    }
    if (h->req == h->done) return 0;
    SYNC();
    n = h->job_size;
    bytes = (size_t)n * n + 2 * (size_t)(n / 2) * (n / 2);
    h->job_ok = 0;
    h->job_px = malloc((size_t)n * n * 4);
    buf = malloc(bytes);
    path[0] = 0;
    /* the big one on an album's page isn't kept */
    if (h->dir[0] && n <= 256) snprintf(path, sizeof path, "%s/%08x-%d.yuv", h->dir, (unsigned)h->job_key, n);
    if (h->job_px && buf) {
        if (path[0] && (f = fopen(path, "rb")) != NULL) {
            h->job_ok = fread(buf, 1, bytes, f) == bytes;
            fclose(f);
            if (h->job_ok) unpack(buf, n, h->job_px);
        }
        if (!h->job_ok && lib_load_art(&h->job_t, h->job_px, n)) {
            h->job_ok = 1;
            h->made++;
            if (path[0]) {
                pack(h->job_px, n, buf);
                snprintf(tmp, sizeof tmp, "%s/%08x-%d.rgb", h->dir, (unsigned)h->job_key, n);
                remove(tmp); /* from build 11 */
                snprintf(tmp, sizeof tmp, "%s.new", path);
                if ((f = fopen(tmp, "wb")) != NULL) {
                    int ok = fwrite(buf, 1, bytes, f) == bytes;
                    ok &= fclose(f) == 0;
                    remove(path);
                    if (!ok || rename(tmp, path)) remove(tmp);
                }
            }
        }
        if (h->job_ok && path[0]) tiny_make(h, h->job_key, h->job_px, n);
    }
    free(buf);
    if (!h->job_ok) {
        h->failed++;
        free(h->job_px);
        h->job_px = NULL;
    }
    SYNC();
    h->done = h->req;
    return 1;
}
