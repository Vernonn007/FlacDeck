#include "jpg.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint16_t fast[512]; /* next 9 bits -> length << 8 | symbol, 0 = longer code */
    int maxcode[18], delta[17];
    uint8_t sym[256];
    int ok;
} Huff;

typedef struct {
    int id, h, v, tq, td, ta;
    int bw, bh;   /* blocks across and down, padded to whole MCUs */
    int cw, ch;   /* blocks that hold picture (scans of one component) */
    int n;        /* output pixels per block side */
    int pred;
    uint8_t *px;  /* bw*n x bh*n */
    int16_t *co;  /* progressive: `keep` coefficients per block */
} Comp;

typedef struct {
    const uint8_t *p, *end;
    uint64_t bits;
    int nbits, marker;
    Huff dc[4], ac[4];
    uint16_t q[4][64];
    Comp c[3];
    int nc, w, h, hmax, vmax, restart, prog, n, keep;
    int ss, se, ah, al, eobrun;
    int m[9][8][8]; /* [n][x][u]: inverse DCT onto n points, times 4096 */
} J;

static const uint8_t ZZ[64 + 16] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
    63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63};

/* ------------------------------------------------------------------ bits */
static void fill(J *j)
{
    while (j->nbits <= 48) {
        unsigned b = 0;
        if (!j->marker && j->p < j->end) {
            b = *j->p++;
            if (b == 0xff) {
                while (j->p < j->end && *j->p == 0xff) j->p++;
                if (j->p >= j->end) { j->marker = 1; b = 0; }
                else if (*j->p) { j->marker = 1; j->p--; b = 0; } /* stays at the marker; zeros from here */
                else j->p++;
            }
        } else j->marker = 1;
        j->bits |= (uint64_t)b << (56 - j->nbits);
        j->nbits += 8;
    }
}

static inline int get(J *j, int n)
{
    int v;
    if (!n) return 0;
    if (j->nbits < n) fill(j);
    v = (int)(j->bits >> (64 - n));
    j->bits <<= n;
    j->nbits -= n;
    return v;
}

static inline int extend(int v, int n) { return n && v < (1 << (n - 1)) ? v - (1 << n) + 1 : v; }

static inline int symbol(J *j, const Huff *t)
{
    int f, len, code;
    if (j->nbits < 16) fill(j);
    f = t->fast[j->bits >> 55];
    if (f) {
        len = f >> 8;
        j->bits <<= len;
        j->nbits -= len;
        return f & 255;
    }
    code = (int)(j->bits >> 48);
    for (len = 10; len <= 16; len++)
        if ((code >> (16 - len)) < t->maxcode[len]) {
            int k = (code >> (16 - len)) + t->delta[len];
            j->bits <<= len;
            j->nbits -= len;
            return k >= 0 && k < 256 ? t->sym[k] : 0;
        }
    j->bits <<= 16; /* damaged data */
    j->nbits -= 16;
    return 0;
}

static int build(Huff *t, const uint8_t *cnt, const uint8_t *sym, int n)
{
    int len, i, k = 0, code = 0;
    memset(t, 0, sizeof *t);
    memcpy(t->sym, sym, n);
    for (len = 1; len <= 16; len++) {
        t->delta[len] = k - code;
        for (i = 0; i < cnt[len - 1]; i++, k++, code++)
            if (len <= 9) {
                int s = code << (9 - len), e = s + (1 << (9 - len));
                if (e > 512) return 0;
                for (; s < e; s++) t->fast[s] = (uint16_t)(len << 8 | sym[k]);
            }
        if (code > 1 << len) return 0;
        t->maxcode[len] = cnt[len - 1] ? code : -1;
        code <<= 1;
    }
    t->ok = 1;
    return 1;
}

/* ---------------------------------------------------------------- blocks */
/* Whole numbers throughout: moving values between the float and integer units is
 * slow on the PS3's CPU. rows: bit y set if coefficient row y has anything. */
static inline uint8_t clip(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void idct(const J *j, const int *f, int n, uint8_t *out, int pitch, int rows)
{
    int64_t t[64];
    int x, y, u;
    if (n == 1 || !rows) {
        int b = clip((f[0] + 1028) >> 3);
        for (y = 0; y < n; y++) memset(out + y * pitch, b, n);
        return;
    }
    if (n == 2) { /* all four basis functions are +-1/8 */
        int64_t dc = (int64_t)f[0] * 8192 + 128 * 65536 + 32768, b = (int64_t)f[1] * 8192, c = (int64_t)f[8] * 8192, d = (int64_t)f[9] * 8192;
        out[0] = clip((int)((dc + b + c + d) >> 16));
        out[1] = clip((int)((dc - b + c - d) >> 16));
        out[pitch] = clip((int)((dc + b - c - d) >> 16));
        out[pitch + 1] = clip((int)((dc - b - c + d) >> 16));
        return;
    }
    rows |= 1;
    for (y = 0; y < n; y++) /* rows of coefficients -> across */
        if (rows >> y & 1)
            for (x = 0; x < n; x++) {
                const int *m = j->m[n][x];
                int64_t s = 0;
                for (u = 0; u < n; u++) s += (int64_t)f[y * 8 + u] * m[u];
                t[y * 8 + x] = s;
            }
    for (y = 0; y < n; y++) {
        const int *m = j->m[n][y];
        for (x = 0; x < n; x++) {
            int64_t s = (128LL << 24) + (1 << 23);
            for (u = 0; u < n; u++) if (rows >> u & 1) s += t[u * 8 + x] * m[u];
            out[y * pitch + x] = clip((int)(s >> 24));
        }
    }
}

static void block_base(J *j, Comp *c, uint8_t *out, int pitch)
{
    const Huff *ac = &j->ac[c->ta];
    const uint16_t *q = j->q[c->tq];
    int f[64];
    int k, s, n = c->n, rows = 0, y;
    s = symbol(j, &j->dc[c->td]) & 15;
    c->pred += extend(get(j, s), s);
    for (y = 0; y < n; y++) memset(f + y * 8, 0, sizeof(int) * n);
    f[0] = c->pred * q[0];
    for (k = 1; k < 64; k++) {
        int rs = symbol(j, ac), z;
        s = rs & 15;
        if (!s) {
            if (rs != 0xf0) break;
            k += 15;
            continue;
        }
        k += rs >> 4;
        z = ZZ[k]; /* at most 63 + 15 */
        s = extend(get(j, s), s);
        if ((z & 7) < n && (z >> 3) < n) {
            f[z] = s * q[k & 63];
            rows |= 1 << (z >> 3);
        }
    }
    idct(j, f, n, out, pitch, rows);
}

static void block_prog(J *j, Comp *c, int16_t *co)
{
    int k, s, r;
    if (j->ss == 0) {
        if (j->ah) {
            if (get(j, 1)) co[0] |= (int16_t)(1 << j->al);
            return;
        }
        s = symbol(j, &j->dc[c->td]) & 15;
        c->pred += extend(get(j, s), s);
        co[0] = (int16_t)(c->pred * (1 << j->al));
        return;
    }
    if (!j->ah) {
        if (j->eobrun) {
            j->eobrun--;
            return;
        }
        for (k = j->ss; k <= j->se; k++) {
            int rs = symbol(j, &j->ac[c->ta]);
            r = rs >> 4;
            s = rs & 15;
            if (!s) {
                if (r < 15) {
                    j->eobrun = (1 << r) - 1 + get(j, r);
                    break;
                }
                k += 15;
                continue;
            }
            k += r;
            s = extend(get(j, s), s) * (1 << j->al);
            if (k < 64) co[k] = (int16_t)s;
        }
        return;
    }
    { /* one more bit of precision for a band */
        int p1 = 1 << j->al;
        k = j->ss;
        if (!j->eobrun) {
            for (; k <= j->se; k++) {
                int rs = symbol(j, &j->ac[c->ta]), v = 0;
                r = rs >> 4;
                s = rs & 15;
                if (s) v = get(j, 1) ? p1 : -p1;
                else if (r < 15) {
                    j->eobrun = (1 << r) + get(j, r);
                    break;
                }
                for (; k <= j->se; k++) {
                    if (co[k]) {
                        if (get(j, 1) && !(co[k] & p1)) co[k] = (int16_t)(co[k] + (co[k] > 0 ? p1 : -p1));
                    } else if (r-- == 0) {
                        if (v) co[k] = (int16_t)v;
                        break;
                    }
                }
            }
        }
        if (j->eobrun) {
            for (; k <= j->se; k++)
                if (co[k] && get(j, 1) && !(co[k] & p1)) co[k] = (int16_t)(co[k] + (co[k] > 0 ? p1 : -p1));
            j->eobrun--;
        }
    }
}

/* ----------------------------------------------------------------- scans */
static void one_block(J *j, Comp *c, int bx, int by)
{
    if (j->prog) block_prog(j, c, c->co + ((size_t)by * c->bw + bx) * j->keep);
    else block_base(j, c, c->px + ((size_t)by * c->n * c->bw + bx) * c->n, c->bw * c->n);
}

static void new_interval(J *j)
{
    int i;
    j->bits = 0;
    j->nbits = j->marker = j->eobrun = 0;
    for (i = 0; i < j->nc; i++) j->c[i].pred = 0;
}

static void skip_to_marker(J *j)
{
    while (j->p + 1 < j->end && !(j->p[0] == 0xff && j->p[1] && j->p[1] != 0xff && (j->p[1] < 0xd0 || j->p[1] > 0xd7))) j->p++;
}

static int scan(J *j, const uint8_t *s, int len)
{
    Comp *cs[3];
    int n, i, k, mx, my, x, y, left;
    if (len < 6 || (n = s[0]) < 1 || n > j->nc || len < 4 + 2 * n) return 0;
    for (i = 0; i < n; i++) {
        for (k = 0; k < j->nc && j->c[k].id != s[1 + 2 * i]; k++) {}
        if (k == j->nc) return 0;
        cs[i] = &j->c[k];
        cs[i]->td = s[2 + 2 * i] >> 4 & 3;
        cs[i]->ta = s[2 + 2 * i] & 3;
    }
    j->ss = s[1 + 2 * n];
    j->se = s[2 + 2 * n];
    j->ah = s[3 + 2 * n] >> 4;
    j->al = s[3 + 2 * n] & 15;
    if (j->prog) {
        if (j->ss > j->se || j->se > 63 || j->al > 13 || (j->ss && n > 1) || (!j->ss && j->se)) return 0;
        if (j->ss && j->keep == 1) { /* detail that won't be shown */
            skip_to_marker(j);
            return 1;
        }
    }
    for (i = 0; i < n; i++) {
        if ((!j->prog || (!j->ss && !j->ah)) && !j->dc[cs[i]->td].ok) return 0;
        if ((!j->prog || j->ss) && !j->ac[cs[i]->ta].ok) return 0;
    }
    new_interval(j);
    if (n == 1) {
        mx = cs[0]->cw;
        my = cs[0]->ch;
    } else {
        mx = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
        my = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
    }
    left = j->restart;
    for (y = 0; y < my; y++)
        for (x = 0; x < mx; x++) {
            if (j->restart && left-- == 0) {
                if (!j->marker) /* the interval ends in padding, then RSTn */
                    while (j->p + 1 < j->end && !(j->p[0] == 0xff && j->p[1] >= 0xd0 && j->p[1] <= 0xd9)) j->p++;
                if (j->p + 1 < j->end && j->p[0] == 0xff && j->p[1] >= 0xd0 && j->p[1] <= 0xd7) j->p += 2;
                else return 1; /* cut short: show what there is */
                new_interval(j);
                left = j->restart - 1;
            }
            if (n == 1) one_block(j, cs[0], x, y);
            else
                for (i = 0; i < n; i++) {
                    int u, v;
                    for (v = 0; v < cs[i]->v; v++)
                        for (u = 0; u < cs[i]->h; u++) one_block(j, cs[i], x * cs[i]->h + u, y * cs[i]->v + v);
                }
            if (j->marker && j->nbits <= 0 && j->p >= j->end) return 1;
        }
    skip_to_marker(j);
    return 1;
}

static int frame(J *j, const uint8_t *s, int len, int want)
{
    int i, side, mcux, mcuy;
    if (j->nc || len < 6 || s[0] != 8) return 0;
    j->h = s[1] << 8 | s[2];
    j->w = s[3] << 8 | s[4];
    j->nc = s[5];
    if ((j->nc != 1 && j->nc != 3) || len < 6 + 3 * j->nc || !j->w || !j->h) return 0;
    for (i = 0; i < j->nc; i++) {
        Comp *c = &j->c[i];
        c->id = s[6 + 3 * i];
        c->h = s[7 + 3 * i] >> 4;
        c->v = s[7 + 3 * i] & 15;
        c->tq = s[8 + 3 * i] & 3;
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4) return 0;
        if (j->nc == 1) c->h = c->v = 1;
        if (c->h > j->hmax) j->hmax = c->h;
        if (c->v > j->vmax) j->vmax = c->v;
    }
    side = j->w < j->h ? j->w : j->h;
    for (j->n = 8, i = 4; i >= 1; i /= 2) if (side * i / 8 >= want) j->n = i;
    if (j->n == 8 || (int64_t)j->w * j->h > 60000000) return 0;
    if (j->prog && j->n > 1 && (int64_t)j->w * j->h > 12000000) return 0; /* would need too much memory */
    j->keep = j->n == 1 ? 1 : 64;
    mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
    mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
    for (i = 0; i < j->nc; i++) {
        Comp *c = &j->c[i];
        if (j->hmax % c->h || j->vmax % c->v) return 0;
        c->n = j->n; /* colour stored at half size is decoded at twice the scale: no blur */
        if (j->n > 1)
            while (c->n < 8 && c->n * 2 * c->h <= j->n * j->hmax && c->n * 2 * c->v <= j->n * j->vmax) c->n *= 2;
        c->bw = mcux * c->h;
        c->bh = mcuy * c->v;
        c->cw = ((j->w * c->h + j->hmax - 1) / j->hmax + 7) / 8;
        c->ch = ((j->h * c->v + j->vmax - 1) / j->vmax + 7) / 8;
        c->px = calloc((size_t)c->bw * c->bh, (size_t)c->n * c->n);
        if (j->prog) c->co = calloc((size_t)c->bw * c->bh, sizeof(int16_t) * j->keep);
        if (!c->px || (j->prog && !c->co)) return 0;
    }
    return 1;
}

static void finish_prog(J *j)
{
    int i, x, y, k;
    for (i = 0; i < j->nc; i++) {
        Comp *c = &j->c[i];
        const uint16_t *q = j->q[c->tq];
        for (y = 0; y < c->bh; y++)
            for (x = 0; x < c->bw; x++) {
                const int16_t *co = c->co + ((size_t)y * c->bw + x) * j->keep;
                int f[64];
                int rows = 0;
                f[0] = co[0] * q[0];
                if (c->n > 1)
                    for (k = 1; k < 64; k++) {
                        f[ZZ[k]] = co[k] * q[k];
                        if (co[k] && ZZ[k] >> 3 < c->n && (ZZ[k] & 7) < c->n) rows |= 1 << (ZZ[k] >> 3);
                    }
                idct(j, f, c->n, c->px + ((size_t)y * c->n * c->bw + x) * c->n, c->bw * c->n, rows);
            }
    }
}

static unsigned char *to_rgb(const J *j, int adobe_rgb, int *w, int *h)
{
    int ow = j->w * j->n / 8, oh = j->h * j->n / 8, x, y, i;
    unsigned char *out;
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    out = malloc((size_t)ow * oh * 3);
    if (!out) return NULL;
    for (y = 0; y < oh; y++) {
        const uint8_t *r[3] = {NULL, NULL, NULL};
        int dx[3] = {0, 0, 0};
        uint8_t *o = out + (size_t)y * ow * 3;
        for (i = 0; i < j->nc; i++) {
            const Comp *c = &j->c[i];
            r[i] = c->px + (size_t)(y * c->n * c->v / (j->n * j->vmax)) * c->bw * c->n;
            dx[i] = 256 * c->n * c->h / (j->n * j->hmax);
        }
        for (x = 0; x < ow; x++, o += 3) {
            int a = r[0][x * dx[0] >> 8], b, d, v;
            if (j->nc == 1) {
                o[0] = o[1] = o[2] = (uint8_t)a;
                continue;
            }
            b = r[1][x * dx[1] >> 8];
            d = r[2][x * dx[2] >> 8];
            if (adobe_rgb) {
                o[0] = (uint8_t)a; o[1] = (uint8_t)b; o[2] = (uint8_t)d;
                continue;
            }
            a = (a << 16) + 32768;
            b -= 128;
            d -= 128;
#define PUT(k, e) v = (e) >> 16; o[k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v)
            PUT(0, a + 91881 * d);
            PUT(1, a - 22554 * b - 46802 * d);
            PUT(2, a + 116130 * b);
#undef PUT
        }
    }
    *w = ow;
    *h = oh;
    return out;
}

unsigned char *jpg_small(const unsigned char *d, size_t n, int want, int *w, int *h)
{
    J *j;
    unsigned char *out = NULL;
    int i, x, u, scans = 0, bad = 0, rgb = 0;
    if (n < 4 || d[0] != 0xff || d[1] != 0xd8 || !(j = calloc(1, sizeof *j))) return NULL;
    j->p = d + 2;
    j->end = d + n;
    for (i = 2; i <= 8; i *= 2)
        for (x = 0; x < i; x++)
            for (u = 0; u < i; u++) /* a picture 8/i times smaller has coefficients i/8 as large */
                j->m[i][x][u] = (int)floor(0.5 + 4096 * sqrt((u ? 2.0 : 1.0) / i) * cos((2 * x + 1) * u * 3.14159265358979 / (2 * i)) * sqrt(i / 8.0));
    while (!bad) {
        const uint8_t *s;
        int m, len;
        while (j->p + 1 < j->end && !(j->p[0] == 0xff && j->p[1] != 0xff && j->p[1])) j->p++;
        if (j->p + 1 >= j->end) break;
        m = j->p[1];
        j->p += 2;
        if (m == 0xd9) break;
        if ((m >= 0xd0 && m <= 0xd8) || m == 1) continue;
        if (j->end - j->p < 2) break;
        len = j->p[0] << 8 | j->p[1];
        if (len < 2 || len > j->end - j->p) break;
        s = j->p + 2;
        j->p += len;
        len -= 2;
        if (m == 0xdb) {
            while (len > 0) {
                int p16 = s[0] >> 4, t = s[0] & 3, sz = p16 ? 129 : 65;
                if (len < sz) break;
                for (i = 0; i < 64; i++) j->q[t][i] = (uint16_t)(p16 ? s[1 + 2 * i] << 8 | s[2 + 2 * i] : s[1 + i]);
                s += sz;
                len -= sz;
            }
        } else if (m == 0xc4) {
            while (len >= 17) {
                int cnt = 0;
                Huff *t = s[0] >> 4 ? &j->ac[s[0] & 3] : &j->dc[s[0] & 3];
                for (i = 0; i < 16; i++) cnt += s[1 + i];
                if (cnt > 256 || len < 17 + cnt || !build(t, s + 1, s + 17, cnt)) { bad = 1; break; }
                s += 17 + cnt;
                len -= 17 + cnt;
            }
        } else if (m == 0xdd && len >= 2) {
            j->restart = s[0] << 8 | s[1];
        } else if (m == 0xee && len >= 12 && !memcmp(s, "Adobe", 5)) {
            rgb = s[11] == 0;
        } else if (m == 0xc0 || m == 0xc1 || m == 0xc2) {
            j->prog = m == 0xc2;
            bad = !frame(j, s, len, want);
        } else if (m >= 0xc3 && m <= 0xcf) {
            bad = 1; /* lossless, arithmetic coding, ... */
        } else if (m == 0xda) {
            if (!j->nc || scans++ > 200) bad = 1;
            else bad = !scan(j, s, len);
            if (j->marker) j->marker = 0;
        }
    }
    if (!bad && j->nc && scans) {
        if (j->prog) finish_prog(j);
        out = to_rgb(j, rgb, w, h);
    }
    for (i = 0; i < 3; i++) {
        free(j->c[i].px);
        free(j->c[i].co);
    }
    free(j);
    return out;
}
