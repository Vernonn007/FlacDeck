#include "gfx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ALTIVEC__
#include <altivec.h>
#endif

#include "font.h"

#define PI_F 3.14159265f

uint32_t gfx_hsv(float h, float s, float v)
{
    float r, g, b, f, p, q, t;
    int i;
    h = fmodf(h, 360.0f) / 60.0f;
    i = (int)h;
    f = h - i;
    p = v * (1 - s);
    q = v * (1 - s * f);
    t = v * (1 - s * (1 - f));
    switch (i % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    return ((uint32_t)(r * 255) << 16) | ((uint32_t)(g * 255) << 8) | (uint32_t)(b * 255);
}

/* ------------------------------------------------------------- pixels */
/* d + (s - d) * a / 256 on all four channels at once. With s = 0xFFrrggbb this
 * is plain blending on a frame and premultiplied "over" on a layer. */
static inline uint32_t lerp_px(uint32_t d, uint32_t s, uint32_t a256)
{
    uint32_t i = 256 - a256;
    uint32_t rb = ((s & 0xff00ff) * a256 + (d & 0xff00ff) * i) >> 8;
    uint32_t ag = ((s >> 8) & 0xff00ff) * a256 + ((d >> 8) & 0xff00ff) * i;
    return (rb & 0xff00ff) | (ag & 0xff00ff00);
}

/* 0..255 -> 0..256 */
static inline uint32_t a256(int a) { return (uint32_t)(a + (a >> 7)); }

static void mark(Canvas *c, int x0, int y0, int x1, int y1)
{
    int y;
    if (!c->cells || x1 <= x0 || y1 <= y0) return;
    x0 /= CELL_W;
    x1 = (x1 - 1) / CELL_W;
    y1 = (y1 - 1) / CELL_H;
    for (y = y0 / CELL_H; y <= y1; y++) memset(c->cells + y * CELLS_X + x0, 1, (size_t)(x1 - x0 + 1));
}

void gfx_rect(Canvas *c, int x, int y, int w, int h, uint32_t rgb, int a)
{
    int x1 = x + w, y1 = y + h, xx;
    uint32_t s = rgb | 0xff000000u, al, add_rb, add_ag, inv;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    if (x >= x1 || y >= y1 || a <= 0) return;
    if (a > 255) a = 255;
    mark(c, x, y, x1, y1);
    al = a256(a);
    inv = 256 - al;
    add_rb = (s & 0xff00ff) * al;
    add_ag = ((s >> 8) & 0xff00ff) * al;
    for (; y < y1; y++) {
        uint32_t *d = c->px + (size_t)y * c->stride;
        for (xx = x; xx < x1; xx++) {
            uint32_t p = d[xx];
            d[xx] = (((add_rb + (p & 0xff00ff) * inv) >> 8) & 0xff00ff) |
                    ((add_ag + ((p >> 8) & 0xff00ff) * inv) & 0xff00ff00);
        }
    }
}

/* Filled circle with anti-aliased left/right edges and soft top/bottom rows. */
void gfx_circle(Canvas *c, float cx, float cy, float r, uint32_t rgb, int a)
{
    int y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1), y;
    int mx0 = (int)(cx - r) - 2, mx1 = (int)(cx + r) + 3;
    uint32_t s = rgb | 0xff000000u, add_rb, add_ag, inv;
    if (y0 < 0) y0 = 0;
    if (y1 > c->h) y1 = c->h;
    if (mx0 < 0) mx0 = 0;
    if (mx1 > c->w) mx1 = c->w;
    if (a <= 0 || r <= 0) return;
    if (a > 255) a = 255;
    inv = 256 - a256(a);
    add_rb = (s & 0xff00ff) * a256(a);
    add_ag = ((s >> 8) & 0xff00ff) * a256(a);
    mark(c, mx0, y0, mx1, y1);
    for (y = y0; y < y1; y++) {
        float dy = (float)y + 0.5f - cy, o2 = (r + 0.5f) * (r + 0.5f) - dy * dy, i2 = (r - 0.5f) * (r - 0.5f) - dy * dy;
        uint32_t *d = c->px + (size_t)y * c->stride;
        float outer;
        int x, x0, x1, in0, in1;
        if (o2 <= 0) continue;
        outer = sqrtf(o2);
        x0 = (int)floorf(cx - outer);
        x1 = (int)ceilf(cx + outer);
        in0 = x1;
        in1 = x1;
        if (i2 > 0 && r > 1.0f) { /* fully covered span */
            float inner = sqrtf(i2);
            in0 = (int)ceilf(cx - inner);
            in1 = (int)floorf(cx + inner);
            if (in1 < in0) in0 = in1 = x1;
        }
        if (x0 < 0) x0 = 0;
        if (x1 > c->w) x1 = c->w;
        for (x = x0; x < x1; x++) {
            if (x >= in0 && x < in1) {
                uint32_t p = d[x];
                d[x] = (((add_rb + (p & 0xff00ff) * inv) >> 8) & 0xff00ff) |
                       ((add_ag + ((p >> 8) & 0xff00ff) * inv) & 0xff00ff00);
            } else {
                float dx = (float)x + 0.5f - cx, cov = r + 0.5f - sqrtf(dx * dx + dy * dy);
                if (cov > 1) cov = 1;
                if (cov > 0) d[x] = lerp_px(d[x], s, a256((int)(a * cov)));
            }
        }
    }
}

/* -------------------------------------------------------------- text */
static int g_base = 0; /* 0 = 720p faces, 5 = 1080p faces */

void gfx_set_scale(int s) { g_base = s > 1 ? 5 : 0; }

static const FontFace *face_of(int f) { return &font_faces[g_base + f]; }

int gfx_line_h(int f)
{
    const FontFace *F = face_of(f);
    return F->ascent + F->descent;
}

static int glyph_index(unsigned char ch)
{
    if (ch < FONT_FIRST || (ch > 126 && ch < 160)) ch = '?';
    return ch - FONT_FIRST;
}

static int width16(const FontFace *F, const char *s)
{
    int w = 0;
    for (; *s; s++) w += F->g[glyph_index((unsigned char)*s)].adv16;
    return w;
}

int gfx_text_w(int f, const char *s) { return (width16(face_of(f), s) + 8) >> 4; }

static void draw_glyph(Canvas *c, const FontFace *F, int x, int base_y, unsigned char ch, uint32_t rgb, int a)
{
    const FontGlyph *g = &F->g[glyph_index(ch)];
    int gx = x + g->xoff, gy = base_y + g->yoff, c0 = 0, c1 = g->w, r0 = 0, r1 = g->h, row, col;
    uint32_t s = rgb | 0xff000000u, al = a256(a);
    if (gx < 0) c0 = -gx;
    if (gx + c1 > c->w) c1 = c->w - gx;
    if (gy < 0) r0 = -gy;
    if (gy + r1 > c->h) r1 = c->h - gy;
    if (c0 >= c1 || r0 >= r1) return;
    mark(c, gx + c0, gy + r0, gx + c1, gy + r1);
    for (row = r0; row < r1; row++) {
        const unsigned char *px = F->px + g->off + row * g->w;
        uint32_t *d = c->px + (size_t)(gy + row) * c->stride + gx;
        for (col = c0; col < c1; col++) {
            uint32_t v = px[col];
            if (v) d[col] = lerp_px(d[col], s, ((v + (v >> 7)) * al) >> 8);
        }
    }
}

int gfx_shadow = 1;

void gfx_text(Canvas *c, int x, int y, int f, uint32_t rgb, int a, const char *s, int maxw)
{
    const FontFace *F = face_of(f);
    char buf[200];
    int n = (int)strlen(s), i, pen, base = y + F->ascent, sh = 1;
    if (n > 199) n = 199;
    memcpy(buf, s, n);
    buf[n] = 0;
    if (maxw > 0 && ((width16(F, buf) + 8) >> 4) > maxw) {
        int dots = width16(F, "..");
        while (n > 1 && ((width16(F, buf) + dots + 8) >> 4) > maxw) buf[--n] = 0;
        strcat(buf, "..");
    }
    for (i = 0, pen = x * 16; gfx_shadow && buf[i]; i++) {
        draw_glyph(c, F, ((pen + 8) >> 4) + sh, base + sh, (unsigned char)buf[i], 0x000000, a * 6 / 10);
        pen += F->g[glyph_index((unsigned char)buf[i])].adv16;
    }
    for (i = 0, pen = x * 16; buf[i]; i++) {
        draw_glyph(c, F, (pen + 8) >> 4, base, (unsigned char)buf[i], rgb, a);
        pen += F->g[glyph_index((unsigned char)buf[i])].adv16;
    }
}

/* --------------------------------------------------- backdrop + compose */
void gfx_layer_clear(Canvas *c)
{
    int cy, cx, y;
    for (cy = 0; cy * CELL_H < c->h; cy++) {
        uint8_t *f = c->cells + cy * CELLS_X;
        int y1 = (cy + 1) * CELL_H;
        if (y1 > c->h) y1 = c->h;
        for (cx = 0; cx * CELL_W < c->w; cx++) {
            if (!f[cx]) continue;
            for (y = cy * CELL_H; y < y1; y++) memset(c->px + (size_t)y * c->stride + cx * CELL_W, 0, CELL_W * 4);
            f[cx] = 0;
        }
    }
}

void gfx_erase(Canvas *c, int x, int y, int w, int h)
{
    int yy;
    if (x < 0) w += x, x = 0;
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    for (yy = y; w > 0 && yy < y + h; yy++) memset(c->px + (size_t)yy * c->stride + x, 0, (size_t)w * 4);
}

static void put(Palette *p, int i, float h, float s, float v)
{
    uint32_t c;
    while (h < 0) h += 360.0f;
    while (h >= 360.0f) h -= 360.0f;
    c = gfx_hsv(h, s, v);
    p->rgb[i][0] = (float)((c >> 16) & 255);
    p->rgb[i][1] = (float)((c >> 8) & 255);
    p->rgb[i][2] = (float)(c & 255);
}

/* sat 0 gives a silver look for black and white covers. */
void gfx_palette(Palette *p, float hue, float hue2, float sat)
{
    int i, k;
    put(p, PAL_TOP, hue, 0.74f * sat, 0.40f);
    put(p, PAL_BOTTOM, hue, 0.80f * sat, 0.12f);
    for (i = 0; i < 5; i++) put(p, PAL_GLOW + i, (i % 2 ? hue2 : hue) + 5.0f * (i - 2), 0.66f * sat, 1.0f);
    put(p, PAL_LINE, hue, 0.36f * sat, 1.0f);
    put(p, PAL_LINE + 1, hue2, 0.42f * sat, 1.0f);
    /* yellow and green look far brighter than red or blue: even that out, so
     * white text stays readable on every colour */
    for (i = 0; i < PAL_LINE; i++) {
        float *c = p->rgb[i], lum = (0.30f * c[0] + 0.59f * c[1] + 0.11f * c[2]) / 255.0f;
        float most = i == PAL_TOP ? 0.22f : i == PAL_BOTTOM ? 0.08f : 0.62f;
        if (lum > most) for (k = 0; k < 3; k++) c[k] *= most / lum;
    }
}

/* The backdrop is all soft gradients, so it is computed at 1/8 size with 7
 * fraction bits and scaled up bilinearly, with ordered dither so the dark
 * gradients don't band. Scalar and VMX paths give identical pixels. */
#define BG_DIV 8
#define BG_W (1920 / BG_DIV + 2)
#define BG_H (1080 / BG_DIV + 2)
#define BG_MAX 32640 /* 255 << 7 */

static int16_t bg_lo[BG_H][BG_W * 4] __attribute__((aligned(16)));

static void backdrop(int w, int h, const Wave *wv)
{
    float t = wv->t, push = 1.0f + 0.55f * wv->bass;
    static const float spd[5] = {0.55f, 0.43f, 0.70f, 0.35f, 0.62f};
    static const float frq[5] = {0.0042f, 0.0061f, 0.0035f, 0.0077f, 0.0050f};
    static const float phs[5] = {0.0f, 1.7f, 3.1f, 4.4f, 5.6f};
    static const float amp[5] = {0.10f, 0.07f, 0.13f, 0.05f, 0.09f};
    static const float yo[5] = {0.50f, 0.58f, 0.46f, 0.64f, 0.54f};
    int lw = w / BG_DIV + 1, lh = h / BG_DIV + 2, y, x, i, k;
    float wave = 1280.0f / (float)w; /* same wave shape at every resolution */
    const float *top = wv->pal.rgb[PAL_TOP], *bot = wv->pal.rgb[PAL_BOTTOM];

    for (y = 0; y < lh; y++) {
        int16_t *row = bg_lo[y];
        int px[3];
        for (k = 0; k < 3; k++) {
            int ca = (int)(top[k] * 128), cb = (int)(bot[k] * 128);
            px[k] = ca + (cb - ca) * y / lh;
        }
        for (x = 0; x < lw; x++) {
            row[x * 4] = 0;
            row[x * 4 + 1] = (int16_t)px[0];
            row[x * 4 + 2] = (int16_t)px[1];
            row[x * 4 + 3] = (int16_t)px[2];
        }
    }
    for (i = 0; i < 5; i++) {
        const float *rib = wv->pal.rgb[PAL_GLOW + i];
        int rr = (int)rib[0], rg = (int)rib[1], rb = (int)rib[2];
        int thick = (h / 9 + i * 4) * 256 / BG_DIV, gain = (int)((44.0f + 26.0f * wv->bass) * 65536.0f) / thick;
        for (x = 0; x < lw; x++) {
            float fx = (float)(x * BG_DIV) * wave;
            float s = sinf(fx * frq[i] + t * spd[i] + phs[i]) + 0.5f * sinf(fx * frq[i] * 2.3f - t * spd[i] * 0.7f);
            int yc = (int)((float)h / BG_DIV * 256.0f * (yo[i] + amp[i] * push * s));
            int y0 = (yc - thick) >> 8, y1 = (yc + thick) >> 8;
            if (y0 < 0) y0 = 0;
            if (y1 >= lh) y1 = lh - 1;
            for (y = y0; y <= y1; y++) {
                int d = y * 256 - yc, al;
                int16_t *p = &bg_lo[y][x * 4];
                int r, g, b;
                if (d < 0) d = -d;
                if (d >= thick) continue;
                al = ((thick - d) * gain) >> 8; /* 0..70, 8 fraction bits */
                r = p[1] + ((rr * al) >> 9);
                g = p[2] + ((rg * al) >> 9);
                b = p[3] + ((rb * al) >> 9);
                p[1] = (int16_t)(r > BG_MAX ? BG_MAX : r);
                p[2] = (int16_t)(g > BG_MAX ? BG_MAX : g);
                p[3] = (int16_t)(b > BG_MAX ? BG_MAX : b);
            }
        }
    }
    for (y = lh * 3 / 4; y < lh; y++) {
        int keep = 256 - (y - lh * 3 / 4) * 100 / (lh / 4 + 1);
        for (x = 0; x < lw * 4; x++) bg_lo[y][x] = (int16_t)((bg_lo[y][x] * keep) >> 8);
    }
}

static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

#ifdef __ALTIVEC__
typedef __vector signed short vs16;
typedef __vector unsigned char vu8;
typedef __vector unsigned short vu16;

static void compose_row(uint32_t *out, const uint32_t *layer, const uint8_t *cells, const int16_t *a, const int16_t *b,
                        int y, int w, int can_zero)
{
    int16_t line[BG_W * 4 + 8] __attribute__((aligned(16))); /* on the stack: two threads run this */
    static const int16_t wt[4][8] __attribute__((aligned(16))) = {
        {0, 0, 0, 0, 4096, 4096, 4096, 4096},
        {8192, 8192, 8192, 8192, 12288, 12288, 12288, 12288},
        {16384, 16384, 16384, 16384, 20480, 20480, 20480, 20480},
        {24576, 24576, 24576, 24576, 28672, 28672, 28672, 28672}};
    const vu8 dup_hi = {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7};
    const vu8 dup_lo = {8, 9, 10, 11, 12, 13, 14, 15, 8, 9, 10, 11, 12, 13, 14, 15};
    const vu8 alphas = {0, 0, 0, 0, 4, 4, 4, 4, 8, 8, 8, 8, 12, 12, 12, 12};
    const vu8 take_hi = {0, 16, 2, 18, 4, 20, 6, 22, 8, 24, 10, 26, 12, 28, 14, 30}; /* high bytes of even/odd products */
    const vs16 w0 = vec_ld(0, wt[0]), w1 = vec_ld(0, wt[1]), w2 = vec_ld(0, wt[2]), w3 = vec_ld(0, wt[3]);
    const vu16 seven = vec_splat_u16(7), c255 = {255, 255, 255, 255, 255, 255, 255, 255};
    union { int16_t s[8]; vs16 v; } u;
    vs16 dz0, dz1, vf, L, R;
    int n = w / BG_DIV + 1, x, i, fy = (y % BG_DIV) * 4096;

    for (i = 0; i < 8; i++) u.s[i] = (int16_t)fy;
    vf = u.v;
    for (i = 0; i < 8; i++) u.s[i] = (int16_t)(bayer[y & 3][i / 4] * 8);
    dz0 = u.v;
    for (i = 0; i < 8; i++) u.s[i] = (int16_t)(bayer[y & 3][2 + i / 4] * 8);
    dz1 = u.v;
    for (x = 0; x < n * 4; x += 8) {
        vs16 va = vec_ld(x * 2, a), vb = vec_ld(x * 2, b);
        vec_st(vec_mradds(vec_sub(vb, va), vf, va), x * 2, line);
    }

    L = vec_ld(0, line);
    R = vec_perm(L, L, (vu8)dup_lo);
    L = vec_perm(L, L, (vu8)dup_hi);
    for (x = 0; x < w; x += 16) { /* one cell: two backdrop nodes, 16 pixels */
        vs16 nx = vec_ld((x / 16 + 1) * 16, line), N = vec_perm(nx, nx, dup_hi), d1 = vec_sub(R, L), d2 = vec_sub(N, R);
        vu8 p[4];
#define PX(w_, d_, b_, z_) ((vu16)vec_sr((vu16)vec_adds(vec_mradds(d_, w_, b_), z_), seven))
        p[0] = vec_packsu(PX(w0, d1, L, dz0), PX(w1, d1, L, dz1));
        p[1] = vec_packsu(PX(w2, d1, L, dz0), PX(w3, d1, L, dz1));
        p[2] = vec_packsu(PX(w0, d2, R, dz0), PX(w1, d2, R, dz1));
        p[3] = vec_packsu(PX(w2, d2, R, dz0), PX(w3, d2, R, dz1));
#undef PX
        /* whole cache line is about to be overwritten: don't fetch it first */
        if (can_zero && !(x & 31)) __asm__ __volatile__("dcbz 0,%0" : : "r"(out + x) : "memory");
        if (cells[x / 16]) {
            __asm__ __volatile__("dcbt 0,%0" : : "r"(layer + x + 64)); /* fetch 256 bytes ahead */
            for (i = 0; i < 4; i++) {
                vu8 s = vec_ld(i * 16, (const unsigned char *)(layer + x));
                vu8 inv = vec_perm(s, s, alphas);
                vu16 e, o;
                inv = vec_nor(inv, inv);
                e = vec_add(vec_mule(p[i], inv), c255);
                o = vec_add(vec_mulo(p[i], inv), c255);
                p[i] = vec_adds(s, vec_perm((vu8)e, (vu8)o, take_hi));
            }
        }
        for (i = 0; i < 4; i++) vec_st(p[i], i * 16, (unsigned char *)(out + x));
        L = N;
        R = vec_perm(nx, nx, dup_lo);
    }
}
#else
static int mradds(int a, int b, int c) { return ((a * b + 0x4000) >> 15) + c; }

static void compose_row(uint32_t *out, const uint32_t *layer, const uint8_t *cells, const int16_t *a, const int16_t *b,
                        int y, int w, int can_zero)
{
    int fy = (y % BG_DIV) * 4096, x, k;
    int l[3], r[3];
    (void)can_zero;
    for (k = 0; k < 3; k++) r[k] = mradds(b[k + 1] - a[k + 1], fy, a[k + 1]);
    for (x = 0; x < w; x++) {
        int j = x % BG_DIV, z = bayer[y & 3][x & 3] * 8, n = x / BG_DIV + 1;
        uint32_t px = 0, s = cells[x / CELL_W] ? layer[x] : 0, inv = 255 - (s >> 24);
        if (!j)
            for (k = 0; k < 3; k++) {
                l[k] = r[k];
                r[k] = mradds(b[n * 4 + k + 1] - a[n * 4 + k + 1], fy, a[n * 4 + k + 1]);
            }
        for (k = 0; k < 3; k++) {
            uint32_t v = (uint32_t)(mradds(r[k] - l[k], j * 4096, l[k]) + z) >> 7;
            int sh = 16 - 8 * k;
            v = ((s >> sh) & 255) + ((v * inv + 255) >> 8);
            px |= (v > 255 ? 255 : v) << sh;
        }
        out[x] = px;
    }
}
#endif

/* ---- silk ribbons: bundles of fine lines that fan out and twist, like the
 * XMB wave. Drawn at full resolution, and behind the layer: each pixel is
 * dimmed by whatever the layer puts on top of it. */
#define NODE 16 /* the curves are evaluated every NODE pixels, straight in between */
#define NODES (1920 / NODE + 2)
#define RIBBONS 2
#define STRANDS 11
int gfx_light = 0;
#define SPARKS 90

static int rib_c[RIBBONS][NODES], rib_s[RIBBONS][NODES], rib_a[RIBBONS][NODES]; /* centre, spread (24.8), light */

static void ribbons_setup(int w, int h, const Wave *v)
{
    int i, n;
    for (i = 0; i < RIBBONS; i++) {
        float dir = i ? -1.0f : 1.0f, t = v->t * (i ? 0.8f : 1.0f) + i * 9.0f;
        for (n = 0; n * NODE < w + NODE; n++) {
            float x = (float)(n * NODE) / (float)w;
            float c = 0.55f + 0.03f * i + (0.095f + 0.07f * v->bass) * sinf(x * 5.1f + dir * t * 0.55f) +
                      0.045f * sinf(x * 9.7f - dir * t * 0.38f + 1.3f) + 0.022f * v->mid * sinf(x * 23.0f + t * 2.6f);
            float s = (0.13f + 0.09f * v->bass) * sinf(x * 3.4f - dir * t * 0.31f + 0.6f + i) +
                      (0.03f + 0.04f * v->mid) * sinf(x * 11.0f + t * 0.9f);
            float a = 0.72f + 0.28f * sinf(x * 4.3f + dir * t * 0.7f + i * 2);
            rib_c[i][n] = (int)(c * h * 256.0f);
            rib_s[i][n] = (int)(s * h * 256.0f);
            rib_a[i][n] = (int)(a * (92.0f + 90.0f * v->bass + 30.0f * v->mid));
        }
    }
}

static inline void light(Canvas *o, const Canvas *l, int x, int y, uint32_t rgb, int a)
{
    size_t k = (size_t)y * o->stride + x;
    if (l->cells[(y / CELL_H) * CELLS_X + x / CELL_W]) a = (a * (int)(255 - (l->px[k] >> 24))) >> 8;
    if (a > 0) o->px[k] = lerp_px(o->px[k], rgb, (uint32_t)a);
}

/* Additive light, clamped per channel, without a single multiply: the PS3's CPU
 * is slow at those and this runs for over 100,000 pixels a frame. */
static inline uint32_t add_px(uint32_t d, uint32_t l)
{
    uint32_t t = (d & 0x7f7f7f) + (l & 0x7f7f7f), x = (d ^ l) & 0x808080, o = ((d & l) | (x & t)) & 0x808080;
    return (t ^ x) | o | (o - (o >> 7)); /* channels that overflowed become 255 */
}

#define LV 48 /* light levels */
#define FR 8  /* sub-pixel positions */
static uint32_t rib_tab[RIBBONS][LV][FR + 1];

static void ribbons_colours(const Palette *p)
{
    int i, l, f;
    for (i = 0; i < RIBBONS; i++) {
        const float *q = p->rgb[PAL_LINE + i];
        uint32_t rgb = ((uint32_t)q[0] << 16) | ((uint32_t)q[1] << 8) | (uint32_t)q[2];
        for (l = 0; l < LV; l++)
            for (f = 0; f <= FR; f++) {
                int a = l * 4 * f / FR;
                rib_tab[i][l][f] = ((((rgb >> 16) & 255) * a >> 8) << 16) | ((((rgb >> 8) & 255) * a >> 8) << 8) | ((rgb & 255) * a >> 8);
            }
    }
}

/* The layer is on top: full light where it is (nearly) empty, half under faint
 * parts, none under solid ones. */
static inline void shine(uint32_t *d, const uint32_t *l, uint32_t light)
{
    uint32_t a = *l >> 24;
    if (a < 64) *d = add_px(*d, light);
    else if (a < 168) *d = add_px(*d, (light >> 1) & 0x7f7f7f);
}

static void ribbons_columns(Canvas *o, const Canvas *l, int x0, int x1)
{
    int i, k, n, x, thick = o->h > 800, stride = o->stride, bottom = (o->h - 3) << 8;
    for (i = 0; i < RIBBONS; i++) {
        for (k = 0; k < STRANDS; k += gfx_light ? 2 : 1) {
            int f = (k * 2 - (STRANDS - 1)) * 256 / (STRANDS - 1); /* -256..256 across the ribbon */
            int edge = k == 0 || k == STRANDS - 1 ? 256 : 96 + 8 * (k % 3); /* bright rims, soft inside */
            for (n = x0 / NODE; n * NODE < x1; n++) { /* one cell wide */
                int ya = rib_c[i][n] + ((rib_s[i][n] * f) >> 8), yb = rib_c[i][n + 1] + ((rib_s[i][n + 1] * f) >> 8);
                int lv = (rib_a[i][n] * edge) >> 10, y = ya, dy = (yb - ya) / NODE, lo, hi, busy = 0, row = -1;
                const uint32_t *tab = rib_tab[i][lv >= LV ? LV - 1 : lv], full = tab[FR];
                uint32_t *d = NULL;
                const uint32_t *u = NULL;
                lo = ya < yb ? ya : yb;
                hi = ya < yb ? yb : ya;
                if (lo < 256 || hi >= bottom) continue;
                for (x = (lo >> 8) / CELL_H; x <= ((hi >> 8) + 3) / CELL_H; x++) busy |= l->cells[x * CELLS_X + n];
                for (x = n * NODE; x < (n + 1) * NODE; x++, y += dy) {
                    int yi = y >> 8, fr = (y & 255) >> 5; /* 0..7 */
                    if (yi != row) {
                        row = yi;
                        d = o->px + (size_t)yi * stride;
                        u = l->px + (size_t)yi * stride;
                    }
                    if (!busy) {
                        d[x] = add_px(d[x], tab[FR - fr]);
                        if (thick) {
                            d[x + stride] = add_px(d[x + stride], full);
                            d[x + 2 * stride] = add_px(d[x + 2 * stride], tab[fr]);
                        } else {
                            d[x + stride] = add_px(d[x + stride], tab[fr]);
                        }
                    } else {
                        shine(d + x, u + x, tab[FR - fr]);
                        if (thick) {
                            shine(d + x + stride, u + x + stride, full);
                            shine(d + x + 2 * stride, u + x + 2 * stride, tab[fr]);
                        } else {
                            shine(d + x + stride, u + x + stride, tab[fr]);
                        }
                    }
                }
            }
        }
    }
}

/* Glitter drifting along the ribbon; treble makes it flash. */
static void sparks(Canvas *o, const Canvas *l, const Wave *v)
{
    int i, s = o->h > 800 ? 2 : 1;
    for (i = 0; i < SPARKS; i++) {
        uint32_t r = (uint32_t)(i + 1) * 2654435761u;
        float a = (float)(r & 1023) / 1024.0f, b = (float)((r >> 10) & 1023) / 1024.0f, c = (float)((r >> 20) & 1023) / 1024.0f;
        float fx = a + v->t * (0.006f + 0.016f * b), tw;
        int x, y, n, br, k;
        fx -= floorf(fx);
        x = (int)(fx * (o->w - 8 * s)) + 4 * s;
        n = x / NODE;
        y = (rib_c[i & 1][n] + (int)((c * 2.6f - 1.3f) * 0.16f * o->h * 256.0f)) / 256 + (int)(sinf(v->t * 0.5f + b * 40.0f) * 9 * s);
        if (y < 4 * s || y >= o->h - 4 * s) continue;
        tw = 0.5f + 0.5f * sinf(v->t * (1.2f + 2.4f * c) + a * 50.0f);
        br = (int)(tw * tw * (140.0f + 115.0f * v->high));
        if (br > 255) br = 255;
        for (k = 0; k < s * s; k++) light(o, l, x + k % s, y + k / s, 0xffffffff, br);
        if (b > 0.6f) /* a few larger ones, with a soft cross */
            for (k = 1; k <= 2 * s; k++) {
                int q = br / (k + 1);
                light(o, l, x - k, y, 0xffffffff, q);
                light(o, l, x + s - 1 + k, y, 0xffffffff, q);
                light(o, l, x, y - k, 0xffffffff, q);
                light(o, l, x, y + s - 1 + k, 0xffffffff, q);
            }
    }
}

typedef struct {
    Canvas *out;
    const Canvas *layer;
    int can_zero;
    volatile int next; /* next piece nobody has taken yet */
} Job;

#define STRIP 24
#define COLUMNS 128

static void compose_strips(void *arg)
{
    Job *j = arg;
    Canvas *out = j->out;
    const Canvas *layer = j->layer;
    int y, y1;
    while ((y = __sync_fetch_and_add(&j->next, 1) * STRIP) < out->h) {
        y1 = y + STRIP < out->h ? y + STRIP : out->h;
        for (; y < y1; y++)
            compose_row(out->px + (size_t)y * out->stride, layer->px + (size_t)y * layer->stride,
                        layer->cells + (y / CELL_H) * CELLS_X, bg_lo[y / BG_DIV], bg_lo[y / BG_DIV + 1], y, out->w, j->can_zero);
    }
}

static void ribbon_strips(void *arg)
{
    Job *j = arg;
    int x;
    while ((x = __sync_fetch_and_add(&j->next, 1) * COLUMNS) < j->out->w)
        ribbons_columns(j->out, j->layer, x, x + COLUMNS < j->out->w ? x + COLUMNS : j->out->w);
}

void (*gfx_run2)(void (*fn)(void *), void *arg) = NULL;

static void both(void (*fn)(void *), Job *j)
{
    j->next = 0;
    if (gfx_run2) gfx_run2(fn, j);
    else fn(j);
}

int gfx_us[3];

/* Smoothed microseconds per step, read from the CPU's own clock. */
static void lap(int step)
{
#if defined(__powerpc64__) && !defined(__linux__)
    static uint64_t last;
    uint64_t t;
    __asm__ __volatile__("mftb %0" : "=r"(t));
    if (step >= 0) gfx_us[step] += ((int)((t - last) * 10 / 798) - gfx_us[step]) / 16; /* 79.8 MHz */
    last = t;
#else
    (void)step;
#endif
}

void gfx_compose(Canvas *out, const Canvas *layer, const Wave *w)
{
    static Job j;
    j.out = out;
    j.layer = layer;
    j.can_zero = (((uintptr_t)out->px & 127) == 0) && (out->stride % 32) == 0 && (out->w % 32) == 0;
    lap(-1);
    backdrop(out->w, out->h, w);
    ribbons_setup(out->w, out->h, w);
    ribbons_colours(&w->pal);
    lap(0);
    both(compose_strips, &j);
    lap(1);
    if (gfx_light < 2) both(ribbon_strips, &j);
    lap(2);
    sparks(out, layer, w);
}

/* --------------------------------------------------------------- icons
 * Defined as shapes in a -1..1 square and turned into anti-aliased masks once
 * per size, so they are smooth, exactly centred and cheap to draw. */
static int in_oval(float x, float y, float cx, float cy, float rx, float ry)
{
    x = (x - cx) / rx;
    y = (y - cy) / ry;
    return x * x + y * y < 1.0f;
}

static int in_round(float x, float y, float x0, float y0, float x1, float y1, float r)
{
    float dx = x < x0 + r ? x0 + r - x : x > x1 - r ? x - x1 + r : 0;
    float dy = y < y0 + r ? y0 + r - y : y > y1 - r ? y - y1 + r : 0;
    return dx * dx + dy * dy < r * r;
}

static int in_icon(int id, float x, float y)
{
    float r = sqrtf(x * x + y * y), t;
    switch (id) {
    case ICON_DISC: return (r < 0.97f && r > 0.38f) || r < 0.17f;
    case ICON_PERSON: return in_oval(x, y, 0, -0.47f, 0.43f, 0.45f) || (y < 0.90f && in_oval(x, y, 0, 0.95f, 0.84f, 0.80f));
    case ICON_NOTE: /* two notes joined by a slanted beam */
        if (in_oval(x + 0.35f * y, y, -0.32f, 0.62f, 0.34f, 0.25f) || in_oval(x + 0.35f * y, y, 0.78f, 0.42f, 0.34f, 0.25f)) return 1;
        t = -0.72f - (x + 0.36f) * 0.19f; /* top edge of the beam */
        if (x > -0.36f && x < 0.90f && y > t && y < t + 0.34f) return 1;
        return (x > -0.36f && x < -0.19f && y > t && y < 0.60f) || (x > 0.73f && x < 0.90f && y > t && y < 0.40f);
    case ICON_FOLDER: /* the gap makes the front flap */
        if (in_round(x, y, -0.95f, -0.32f, 0.95f, 0.78f, 0.15f)) return 1;
        return y < -0.43f && (in_round(x, y, -0.95f, -0.78f, -0.02f, 0.2f, 0.15f) || in_round(x, y, -0.95f, -0.60f, 0.95f, 0.2f, 0.12f));
    case ICON_SEARCH:
        t = (x + y) * 0.7071f; /* along the handle */
        if (in_oval(x, y, -0.22f, -0.22f, 0.70f, 0.70f)) return !in_oval(x, y, -0.22f, -0.22f, 0.49f, 0.49f);
        return t > 0.3f && t < 1.13f && fabsf(x - y) * 0.7071f < 0.135f;
    case ICON_STAR: /* a big and a small sparkle */
        t = sqrtf(fabsf(x + 0.18f)) + sqrtf(fabsf(y - 0.12f));
        return t < 0.90f || sqrtf(fabsf(x - 0.62f)) + sqrtf(fabsf(y + 0.62f)) < 0.58f;
    case ICON_HOME:
        if (y < -0.02f) return fabsf(x) < (y + 0.92f) * 1.10f; /* roof */
        return fabsf(x) < 0.70f && y < 0.82f && !(fabsf(x) < 0.20f && y > 0.26f);
    case ICON_GEAR:
        t = atan2f(y, x) * 8.0f / 6.2832f;
        t = fabsf(t - floorf(t + 0.5f)); /* 0 on a tooth, 0.5 between two */
        return r > 0.33f && r < (t < 0.25f ? 0.97f : 0.74f);
    case ICON_POWER:
        if (fabsf(x) < 0.13f && y < 0.05f && y > -0.95f) return 1;
        return r < 0.90f && r > 0.64f && !(y < 0 && fabsf(x) < 0.36f);
    case ICON_B_CROSS: return fabsf(fabsf(x) - fabsf(y)) < 0.17f && fabsf(x) < 0.78f && fabsf(y) < 0.78f;
    case ICON_B_CIRCLE: return r < 0.86f && r > 0.62f;
    case ICON_B_SQUARE: t = fmaxf(fabsf(x), fabsf(y)); return t < 0.76f && t > 0.53f;
    case ICON_B_TRIANGLE: { /* equal line width on all three sides */
        float d = fmaxf(y - 0.44f, fabsf(x) * 0.866f - (y + 0.92f) * 0.5f + 0.02f);
        return d < 0.12f && d > -0.12f;
    }
    default: /* ICON_PLAY: a disc with a triangle cut out, balanced on its centre of mass */
        if (r >= 0.98f) return 0;
        return !(x > -0.28f && fabsf(y) < (0.56f - x) * 0.595f);
    }
}

#define ICON_R 48
static uint8_t *icon_mask[ICON_COUNT][ICON_R + 1];

static const uint8_t *icon_get(int id, int r)
{
    int n = 2 * r, x, y, i, j;
    uint8_t *m = icon_mask[id][r];
    if (m) return m;
    m = malloc((size_t)n * n);
    if (!m) return NULL;
    for (y = 0; y < n; y++)
        for (x = 0; x < n; x++) {
            int hit = 0;
            for (j = 0; j < 4; j++)
                for (i = 0; i < 4; i++) hit += in_icon(id, (x + (i + 0.5f) / 4) / r - 1, (y + (j + 0.5f) / 4) / r - 1);
            m[y * n + x] = (uint8_t)(hit * 255 / 16);
        }
    return icon_mask[id][r] = m;
}

void gfx_icon(Canvas *c, int id, int cx, int cy, int r, uint32_t rgb, int a)
{
    const uint8_t *m;
    int n = 2 * r, x, y, x0 = cx - r, y0 = cy - r, c0, c1;
    uint32_t s = rgb | 0xff000000u, al = a256(a);
    if (r < 1 || r > ICON_R || !(m = icon_get(id, r))) return;
    c0 = x0 < 0 ? -x0 : 0;
    c1 = x0 + n > c->w ? c->w - x0 : n;
    if (c0 >= c1 || y0 < 0 || y0 + n > c->h) return;
    mark(c, x0 + c0, y0, x0 + c1, y0 + n);
    for (y = 0; y < n; y++) {
        uint32_t *d = c->px + (size_t)(y0 + y) * c->stride + x0;
        for (x = c0; x < c1; x++) {
            uint32_t v = m[y * n + x];
            if (v) d[x] = lerp_px(d[x], s, ((v + (v >> 7)) * al) >> 8);
        }
    }
}

/* ------------------------------------------------------------- widgets */
void gfx_bar(Canvas *c, int x, int y, int w, int h, float frac, uint32_t col)
{
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    gfx_rect(c, x, y, w, h, 0xffffff, 40);
    gfx_rect(c, x, y, (int)(w * frac), h, col, 230);
    gfx_circle(c, x + w * frac, y + h / 2.0f, (float)h, 0xffffff, 255);
}

void gfx_time(char *out, int ms)
{
    int s = ms / 1000;
    sprintf(out, "%d:%02d", s / 60, s % 60);
}

void gfx_disc(Canvas *c, int cx, int cy, int r, int hue_i)
{
    float hue = (float)hue_i;
    int i;
    for (i = 7; i > 0; i--) gfx_circle(c, cx, cy, r + i * 3, gfx_hsv(hue, 0.5f, 1.0f), 8);
    gfx_circle(c, cx, cy, r, 0x14141c, 255);
    for (i = r - 4; i > r / 3; i -= 3) { /* grooves */
        gfx_circle(c, cx, cy, i, gfx_hsv(hue, 0.35f, 0.24f), 255);
        gfx_circle(c, cx, cy, i - 1.5f, 0x14141c, 255);
    }
    gfx_circle(c, cx, cy, r / 3.0f, gfx_hsv(hue, 0.65f, 0.80f), 255);
    gfx_circle(c, cx, cy, r / 4.0f, gfx_hsv(hue + 12, 0.55f, 0.90f), 255);
    gfx_circle(c, cx, cy, r / 14.0f, 0x101018, 255);
}

void gfx_disc_mark(Canvas *c, int cx, int cy, int r, int64_t now)
{
    float ang = (float)(now % 1800) / 1800.0f * 2 * PI_F;
    int i;
    for (i = 0; i < 2; i++, ang += PI_F)
        gfx_circle(c, cx + cosf(ang) * r * 0.21f, cy + sinf(ang) * r * 0.21f, r * 0.045f, 0xffffff, 200);
}

void gfx_spectrum(Canvas *c, int x, int y, int bar, int gap, int h, const float *v, int n, uint32_t col)
{
    int i;
    for (i = 0; i < n; i++) {
        int bh = (int)(h * v[i] + 0.5f), low = bar < 4 ? 2 : 3;
        if (bh < low) bh = low;
        if (bh > h) bh = h;
        gfx_rect(c, x + i * (bar + gap), y + h - bh, bar, bh, col, 235);
    }
}

/* How much of pixel (dx, dy) of a rounded corner is inside: 0..256. */
static inline int corner(int dx, int dy, int r)
{
    float x = r - dx - 0.5f, y = r - dy - 0.5f, d;
    if (x <= 0 || y <= 0) return 256;
    d = r + 0.5f - sqrtf(x * x + y * y);
    return d >= 1 ? 256 : d <= 0 ? 0 : (int)(d * 256);
}

void gfx_round(Canvas *c, int x, int y, int w, int h, int r, uint32_t rgb, int a)
{
    uint32_t s = rgb | 0xff000000u, al = a256(a);
    int row, k;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (a <= 0 || w <= 0 || h <= 0) return;
    gfx_rect(c, x, y + r, w, h - 2 * r, rgb, a);
    for (row = 0; row < r; row++) {
        int in = 0, e;
        for (k = 0; k < r; k++) { /* walk in from the edge until fully covered */
            int cv = corner(k, row, r), t, side;
            if (cv == 256) break;
            in = k + 1;
            if (!cv) continue;
            for (side = 0; side < 4; side++) {
                int px = side & 1 ? x + w - 1 - k : x + k;
                t = side & 2 ? y + h - 1 - row : y + row;
                if (px < 0 || px >= c->w || t < 0 || t >= c->h) continue;
                mark(c, px, t, px + 1, t + 1);
                c->px[(size_t)t * c->stride + px] = lerp_px(c->px[(size_t)t * c->stride + px], s, (al * (uint32_t)cv) >> 8);
            }
        }
        for (e = 0; e < 2; e++) gfx_rect(c, x + in, e ? y + h - 1 - row : y + row, w - 2 * in, 1, rgb, a);
    }
}

void gfx_frame(Canvas *c, int x, int y, int w, int h, int r, int line, uint32_t rgb, int a)
{
    uint32_t s = rgb | 0xff000000u, al = a256(a);
    int row, k, side, ri = r - line > 0 ? r - line : 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (ri > r) ri = r;
    if (a <= 0) return;
    gfx_rect(c, x + r, y, w - 2 * r, line, rgb, a);
    gfx_rect(c, x + r, y + h - line, w - 2 * r, line, rgb, a);
    gfx_rect(c, x, y + r, line, h - 2 * r, rgb, a);
    gfx_rect(c, x + w - line, y + r, line, h - 2 * r, rgb, a);
    for (row = 0; row < r; row++)
        for (k = 0; k < r; k++) {
            int cv = corner(k, row, r);
            if (k >= line && row >= line) cv -= corner(k - line, row - line, ri);
            if (cv <= 0) continue;
            for (side = 0; side < 4; side++) {
                int px = side & 1 ? x + w - 1 - k : x + k, t = side & 2 ? y + h - 1 - row : y + row;
                if (px < 0 || px >= c->w || t < 0 || t >= c->h) continue;
                mark(c, px, t, px + 1, t + 1);
                c->px[(size_t)t * c->stride + px] = lerp_px(c->px[(size_t)t * c->stride + px], s, (al * (uint32_t)cv) >> 8);
            }
        }
}

void gfx_pic(Canvas *c, int x, int y, int size, const uint32_t *img, int ss, int r)
{
    int yy, xx;
    if (r > size / 2) r = size / 2;
    if (x < 0 || x + size > c->w || y < 0 || y >= c->h) return;
    mark(c, x, y, x + size, y + size > c->h ? c->h : y + size);
    for (yy = 0; yy < size && y + yy < c->h; yy++) {
        uint32_t *d = c->px + (size_t)(y + yy) * c->stride + x;
        int ry = yy < r ? yy : yy >= size - r ? size - 1 - yy : -1;
        int sy0 = yy * ss / size, sy1 = (yy + 1) * ss / size;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (xx = 0; xx < size; xx++) {
            uint32_t p;
            int cv = 256;
            if (ry >= 0 && (xx < r || xx >= size - r)) cv = corner(xx < r ? xx : size - 1 - xx, ry, r);
            if (!cv) continue;
            if (ss == size) p = img[yy * size + xx];
            else { /* average of the pixels underneath */
                int sx0 = xx * ss / size, sx1 = (xx + 1) * ss / size, i, j, R = 0, G = 0, B = 0, n;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                for (j = sy0; j < sy1; j++)
                    for (i = sx0; i < sx1; i++) {
                        uint32_t q = img[j * ss + i];
                        R += (q >> 16) & 255; G += (q >> 8) & 255; B += q & 255;
                    }
                n = (sy1 - sy0) * (sx1 - sx0);
                p = ((uint32_t)(R / n) << 16) | ((uint32_t)(G / n) << 8) | (uint32_t)(B / n);
            }
            d[xx] = cv == 256 ? p | 0xff000000u : lerp_px(d[xx], p | 0xff000000u, (uint32_t)cv);
        }
    }
}

void gfx_soft(Canvas *c, int x, int y, int size, const uint16_t *img, int n, int r)
{
    int yy, xx, step = (n << 8) / size;
    if (r > size / 2) r = size / 2;
    if (x < 0 || x + size > c->w || y < 0 || y >= c->h || n > 32) return;
    mark(c, x, y, x + size, y + size > c->h ? c->h : y + size);
    for (yy = 0; yy < size && y + yy < c->h; yy++) {
        uint32_t *d = c->px + (size_t)(y + yy) * c->stride + x;
        int ry = yy < r ? yy : yy >= size - r ? size - 1 - yy : -1, fy = yy * step + step / 2 - 128, y0, y1;
        int row[32][3], i, k;
        if (fy < 0) fy = 0;
        y0 = fy >> 8;
        y1 = y0 + 1 < n ? y0 + 1 : y0;
        fy &= 255;
        for (i = 0; i < n; i++) { /* blend the two rows, 5-6-5 bits to 8.8 */
            int p = img[y0 * n + i], q = img[y1 * n + i];
            row[i][0] = ((p >> 11) * (256 - fy) + (q >> 11) * fy) * 8;
            row[i][1] = ((p >> 5 & 63) * (256 - fy) + (q >> 5 & 63) * fy) * 4;
            row[i][2] = ((p & 31) * (256 - fy) + (q & 31) * fy) * 8;
        }
        for (xx = 0; xx < size; xx++) {
            int fx = xx * step + step / 2 - 128, x0, x1, cv = 256;
            uint32_t p = 0xff;
            if (ry >= 0 && (xx < r || xx >= size - r)) cv = corner(xx < r ? xx : size - 1 - xx, ry, r);
            if (!cv) continue;
            if (fx < 0) fx = 0;
            x0 = fx >> 8;
            x1 = x0 + 1 < n ? x0 + 1 : x0;
            fx &= 255;
            for (k = 0; k < 3; k++) p = p << 8 | (uint32_t)((row[x0][k] * (256 - fx) + row[x1][k] * fx) >> 16);
            d[xx] = cv == 256 ? p : lerp_px(d[xx], p, (uint32_t)cv);
        }
    }
}

int gfx_hint(Canvas *c, int x, int y, uint32_t rgb, int a, const char *s)
{
    int lh = gfx_line_h(FACE_SMALL), r = lh * 40 / 100, x0 = x;
    char part[96];
    while (*s) {
        int n = 0;
        if (*s >= 1 && *s <= 4) {
            if (c) gfx_icon(c, ICON_B_CROSS + *s - 1, x + r, y + lh / 2, r, rgb, a > 200 ? 255 : a + 55);
            x += 2 * r;
            s++;
            continue;
        }
        while (*s && (*s < 1 || *s > 4) && n < 95) part[n++] = *s++;
        part[n] = 0;
        if (c) gfx_text(c, x, y, FACE_SMALL, rgb, a, part, 0);
        x += gfx_text_w(FACE_SMALL, part);
    }
    return x - x0;
}

void gfx_image(Canvas *c, int x, int y, int size, const uint32_t *img)
{
    int i, xx, yy, x0 = x < 0 ? 0 : x, x1 = x + size > c->w ? c->w : x + size;
    for (i = 1; i <= 12; i++) { /* shadow: rings around the picture, 6 px lower */
        int a = (13 - i) * 7, s = size + 2 * i;
        gfx_rect(c, x - i, y + 6 - i, s, 1, 0, a);
        gfx_rect(c, x - i, y + 6 + size + i - 1, s, 1, 0, a);
        gfx_rect(c, x - i, y + 7 - i, 1, s - 2, 0, a);
        gfx_rect(c, x + size + i - 1, y + 7 - i, 1, s - 2, 0, a);
    }
    gfx_rect(c, x, y + size, size, 6, 0, 90);
    for (yy = 0; yy < size; yy++) {
        uint32_t *d = c->px + (size_t)(y + yy) * c->stride;
        if (y + yy < 0 || y + yy >= c->h) continue;
        for (xx = x0; xx < x1; xx++) d[xx] = img[yy * size + xx - x] | 0xff000000u;
    }
    mark(c, x0, y < 0 ? 0 : y, x1, y + size > c->h ? c->h : y + size);
    gfx_rect(c, x, y, size, 1, 0xffffff, 60);
    gfx_rect(c, x, y + size - 1, size, 1, 0xffffff, 30);
    gfx_rect(c, x, y, 1, size, 0xffffff, 60);
    gfx_rect(c, x + size - 1, y, 1, size, 0xffffff, 30);
}
