#ifndef GFX_H
#define GFX_H
#include <stdint.h>

/* 32-bit pixels, 0xAARRGGBB. A canvas is either
 *  - an output frame (cells == NULL): alpha is ignored, or
 *  - a transparent layer (cells != NULL): premultiplied alpha, plus one flag per
 *    16x8-pixel cell so clearing and compositing skip everything empty. */
#define CELL_W 16
#define CELL_H 8
#define CELLS_X (1920 / CELL_W)
#define CELLS_Y (1080 / CELL_H + 1)

typedef struct {
    uint32_t *px;
    int w, h, stride;
    uint8_t *cells; /* CELLS_X * CELLS_Y, or NULL */
} Canvas;

/* Optional: runs fn(arg) on two threads at once and returns when both are done.
 * gfx_compose uses it if set. */
extern void (*gfx_run2)(void (*fn)(void *), void *arg);

extern int gfx_light; /* if frames take too long: 1 = fewer ribbon lines, 2 = none */
extern int gfx_us[3]; /* time spent on glow, compositing, ribbon lines (PS3 only) */
void gfx_layer_clear(Canvas *layer);
/* Animated XMB-style backdrop (glow, silk ribbons, glitter) with `layer` on top, written to `out`. Both must
 * be 16-byte aligned, same size, width a multiple of 16. */
/* Every colour of the backdrop, so a change can be blended smoothly. */
enum { PAL_TOP, PAL_BOTTOM, PAL_GLOW, PAL_LINE = PAL_GLOW + 5, PAL_COUNT = PAL_LINE + 2 };
typedef struct {
    float rgb[PAL_COUNT][3]; /* 0..255 */
} Palette;
void gfx_palette(Palette *p, float hue, float hue2, float sat);

typedef struct {
    Palette pal;
    float t;               /* wave time in seconds; may run faster or slower than real time */
    float bass, mid, high; /* 0..1, how hard the music pushes the waves */
} Wave;
void gfx_compose(Canvas *out, const Canvas *layer, const Wave *w);

uint32_t gfx_hsv(float h, float s, float v);
void gfx_rect(Canvas *c, int x, int y, int w, int h, uint32_t rgb, int a);
enum { ICON_DISC, ICON_PERSON, ICON_NOTE, ICON_FOLDER, ICON_SEARCH, ICON_STAR, ICON_PLAY, ICON_HOME, ICON_GEAR, ICON_POWER,
       ICON_B_CROSS, ICON_B_CIRCLE, ICON_B_SQUARE, ICON_B_TRIANGLE, ICON_COUNT };
/* Icon centred on cx,cy, 2r pixels across. */
void gfx_icon(Canvas *c, int id, int cx, int cy, int r, uint32_t rgb, int a);
void gfx_circle(Canvas *c, float cx, float cy, float r, uint32_t rgb, int a);
enum { FACE_SMALL = 0, FACE_BODY = 1, FACE_TITLE = 2, FACE_HUGE = 3 /* digits and commas only */, FACE_LYRIC = 4 };
/* 1 = 720p-class glyph set, 2 (or more) = 1080p-class set. */
void gfx_set_scale(int s);
int gfx_text_w(int face, const char *s);
int gfx_line_h(int face);
/* Anti-aliased proportional text with a soft shadow, truncated with ".." to
 * maxw (0 = unlimited). y is the top of the line box. */
void gfx_text(Canvas *c, int x, int y, int face, uint32_t rgb, int a, const char *s, int maxw);
void gfx_bar(Canvas *c, int x, int y, int w, int h, float frac, uint32_t col);
/* Record: the still part is costly and belongs in a layer; the mark is cheap. */
void gfx_disc(Canvas *c, int cx, int cy, int r, int hue);
void gfx_disc_mark(Canvas *c, int cx, int cy, int r, int64_t now_ms);
/* n bars side by side, v[i] = 0..1 high, standing on y + h. */
void gfx_spectrum(Canvas *c, int x, int y, int bar, int gap, int h, const float *v, int n, uint32_t col);
/* 0 = text without its shadow: half the work, for text in motion. */
extern int gfx_shadow;
/* Empties part of a layer again. */
void gfx_erase(Canvas *layer, int x, int y, int w, int h);
/* Rounded rectangle, filled or as an outline `line` pixels wide. */
void gfx_round(Canvas *c, int x, int y, int w, int h, int r, uint32_t rgb, int a);
void gfx_frame(Canvas *c, int x, int y, int w, int h, int r, int line, uint32_t rgb, int a);
/* Picture of ss x ss pixels shown at size x size (same or smaller), corners
 * rounded by r; r = size / 2 gives a circle. */
void gfx_pic(Canvas *c, int x, int y, int size, const uint32_t *img, int ss, int r);
/* A TINY picture (n x n, RGB565) blown up softly. */
void gfx_soft(Canvas *c, int x, int y, int size, const uint16_t *img, int n, int r);
/* Text with button symbols (c = NULL: only measures): \1 cross, \2 circle, \3 square, \4 triangle. */
int gfx_hint(Canvas *c, int x, int y, uint32_t rgb, int a, const char *s);
/* Draws a size x size XRGB image at x,y with a soft drop shadow. */
void gfx_image(Canvas *c, int x, int y, int size, const uint32_t *img);
void gfx_time(char *out, int ms);

#endif
