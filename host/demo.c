/* Records the README pictures: runs the real UI and player code on a PC over a
 * demo library and writes raw frames. See tools/make_media.sh. */
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../source/ui.h"

static Library lib;
static Player pl;
static App app;
static Canvas cv;
static int64_t T = 1000;
static FILE *rec;
static int owed;

static void frame(unsigned btn) /* 1/50 s; every second one is recorded */
{
    static float out[256 * 8];
    static int odd;
    while (ui_work(&app, T)) {}
    ui_update(&app, btn, T);
    for (owed += 960; owed >= 256; owed -= 256) {
        player_service(&pl);
        player_render(&pl, out, 256);
        player_publish(&pl, &pl.vis);
    }
    T += 20;
    if (rec && (odd ^= 1)) {
        ui_draw(&app, &cv, T);
        fwrite(cv.px, 4, (size_t)cv.w * cv.h, rec);
    }
}
static void wait_ms(int ms) { for (; ms > 0; ms -= 20) frame(0); }
static void press(unsigned b, int ms) { frame(b); wait_ms(ms); }
static void size(int w, int h)
{
    free(cv.px);
    cv.w = cv.stride = w;
    cv.h = h;
    cv.px = memalign(128, (size_t)w * h * 4);
    ui_draw(&app, &cv, T);
    wait_ms(60);
}
static void still(const char *dir, const char *name)
{
    char p[300];
    FILE *f;
    snprintf(p, sizeof p, "%s/%s.raw", dir, name);
    ui_draw(&app, &cv, T); /* asks for the covers */
    wait_ms(700);
    ui_draw(&app, &cv, T);
    f = fopen(p, "wb");
    fwrite(cv.px, 4, (size_t)cv.w * cv.h, f);
    fclose(f);
}
static void start(const char *dir, const char *name)
{
    char p[300];
    snprintf(p, sizeof p, "%s/%s.vid", dir, name);
    rec = fopen(p, "wb");
}
static void stop(void) { fclose(rec); rec = NULL; }
static void tab(int cat) { ui_go(&app, cat); wait_ms(1200); }
static int find(const char *t) { int i; for (i = 0; i < lib.nt; i++) if (!strcmp(lib.t[i].title, t)) return i; return 0; }
static void album_of(const char *t)
{
    int i = find(t), k;
    for (k = 0; k < lib.nal; k++)
        if (i >= lib.al[k].start && i < lib.al[k].start + lib.al[k].count) ui_play(&app, i, lib.al[k].start, lib.al[k].start + lib.al[k].count);
}
static void type(const char *s, int ms)
{
    static const char K[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (; *s; s++) {
        int k = (int)(strchr(K, *s) - K);
        while (app.ky != k / 6) press(app.ky < k / 6 ? B_DOWN : B_UP, ms);
        while (app.kx != k % 6) press(app.kx < k % 6 ? B_RIGHT : B_LEFT, ms);
        press(B_CROSS, ms * 3);
    }
}

static void demo_clock(struct tm *t)
{
    memset(t, 0, sizeof *t);
    t->tm_year = 126; t->tm_mon = 11; t->tm_mday = 30; t->tm_yday = 363; t->tm_hour = 21;
}

/* An invented year of listening. */
static void demo_year(void)
{
    static const struct { const char *t; int plays; } P[] = {{"Midnight Crossing", 143}, {"Slow Rivers", 118}, {"Harbour Glow", 97}, {"Paper Circuits", 88},
        {"Sunday Weather", 74}, {"Lantern Song", 61}, {"Blue Awning", 52}, {"Hello, Operator", 47}, {"Radio Static", 41}, {"Porch Swing", 33}, {"Last Table", 25}, {"Winter Orchard", 19}};
    static const int hr[24] = {30, 14, 6, 2, 1, 3, 12, 34, 42, 30, 26, 28, 33, 30, 29, 35, 44, 58, 66, 74, 92, 100, 84, 55};
    static const int mo[12] = {52, 48, 61, 58, 70, 66, 59, 73, 81, 100, 92, 77};
    Stats *s = &app.rc.now;
    unsigned i, k = 1;
    uint32_t total = 0;
    s->s = calloc(64, sizeof(StatSong));
    s->cap = 64;
    for (i = 0; i < sizeof P / sizeof P[0]; i++) {
        const Track *t = &lib.t[find(P[i].t)];
        StatSong *g = &s->s[s->n++];
        strcpy(g->title, t->title); strcpy(g->artist, t->artist); strcpy(g->album, t->album); strcpy(g->path, t->path);
        g->plays = P[i].plays;
        g->ms = P[i].plays * (uint32_t)t->dur_ms / 100 * 94;
        total += g->ms;
    }
    for (i = 0; i < 24; i++) s->hour[i] = total / 928 * hr[i];
    for (i = 0; i < 12; i++) s->month[i] = total / 837 * mo[i];
    for (i = 0; i < 364; i++) { k = k * 1103515245u + 12345; if ((k >> 16) % 5 || (i > 270 && i < 294)) s->day[i] = 600000 + (k >> 8) % 6000000; }
    s->day[283] = 5 * 3600000 + 1260000;
}

int main(int argc, char **argv)
{
    const char *out = argv[2];
    int i;
    if (argc < 3) return 1;
    lib_init(&lib);
    player_init(&pl);
    ui_init(&app, &lib, &pl);
    app.usb_prefix = "/nonexistent";
    ui_add_root(&app, argv[1]);
    strcpy(app.mode_text, "1080p");
    ui_rescan(&app);
    wait_ms(200);
    mkdir("recap", 0755);
    recap_init(&app, "recap", "", demo_clock);
    demo_year();
    for (i = 0; i < 6; i++) {
        static const char *R[6] = {"Midnight Crossing", "Harbour Glow", "Paper Circuits", "Slow Rivers", "Lantern Song", "Winter Orchard"};
        strcpy(app.rc.now.recent[i], lib.t[find(R[i])].path);
    }
    app.home_serial++;
    pl.mode_req = pl.mode_cur = 1;
    pl.out_ch = 6;

    size(1920, 1080);
    album_of("Midnight Crossing");
    player_request_seek(&pl, 71000);
    tab(CAT_NOW);
    wait_ms(4300);
    still(out, "now-playing");
    player_request_seek(&pl, 18000);
    press(B_R2, 4600);
    still(out, "lyrics");
    press(B_R2, 100);
    album_of("Slow Rivers");
    player_request_seek(&pl, 52000);
    wait_ms(4000);
    still(out, "now-playing-2");
    album_of("Harbour Glow");
    wait_ms(2500);
    tab(CAT_HOME);
    still(out, "home");
    press(B_LEFT, 600);
    still(out, "menu");
    press(B_UP, 100); press(B_CROSS, 100);
    still(out, "exit");
    press(B_CIRCLE, 200); press(B_LEFT, 300); tab(CAT_HOME); app.nav = 1;
    press(B_CIRCLE, 500);
    app.opt = 1;
    wait_ms(700);
    still(out, "options");
    press(B_CIRCLE, 500);
    tab(CAT_ARTISTS);
    press(B_RIGHT, 300);
    still(out, "artists");
    tab(CAT_ALBUMS);
    press(B_RIGHT, 300);
    still(out, "albums");
    press(B_CROSS, 900);
    still(out, "album");
    press(B_R3, 100); press(B_RIGHT, 100); press(B_R3, 100);
    press(B_CIRCLE, 100);
    tab(CAT_SONGS);
    app.st[0].sel = find("Lantern Song");
    press(B_R3, 100);
    tab(CAT_NOW);
    press(B_R3, 1500);
    still(out, "queue");
    press(B_CIRCLE, 300);
    app.nuq = 0;
    tab(CAT_SONGS);
    app.st[0].sel = 0;
    for (i = 0; i < 12; i++) press(B_DOWN, 20);
    still(out, "songs");
    tab(CAT_FOLDERS);
    press(B_DOWN, 100);
    still(out, "folders");
    tab(CAT_SEARCH);
    type("la", 20);
    still(out, "search");

    tab(CAT_RECAP);
    still(out, "recap");
    press(B_SQUARE, 900);
    press(B_CROSS, 200); press(B_DOWN, 100); press(B_SQUARE, 100); press(B_UP, 100); press(B_CROSS, 200);
    press(B_DOWN, 60); press(B_SQUARE, 60); press(B_DOWN, 60); press(B_DOWN, 60); press(B_SQUARE, 60);
    still(out, "history");
    press(B_CIRCLE, 200);
    still(out, "history-2");
    press(B_TRI, 300);
    still(out, "history-3");
    press(B_CIRCLE, 100); press(B_CIRCLE, 100); press(B_CIRCLE, 500);
    press(B_CROSS, 1500);
    {
        static const char *nm[9] = {"recap-0", "recap-1", "recap-2", "recap-3", "recap-4", "recap-5", "recap-6", "recap-7", "recap-8"};
        for (i = 0; i < 9; i++) { wait_ms(i ? 4200 : 300); still(out, nm[i]); if (i < 8) press(B_CROSS, 20); }
    }
    press(B_CIRCLE, 100);

    size(1280, 720);
    strcpy(app.mode_text, "1080p");
    tab(CAT_NOW);
    album_of("Midnight Crossing");
    player_request_seek(&pl, 71000);
    wait_ms(2500);
    start(out, "visualizer");
    wait_ms(5400);
    stop();

    player_request_seek(&pl, 9000);
    press(B_R2, 1500);
    start(out, "lyrics");
    wait_ms(9500);
    stop();
    press(B_R2, 100);

    tab(CAT_HOME);
    app.htop = app.hcol[1] = app.hcol[2] = 0;
    app.hrow = 1;
    wait_ms(200);
    start(out, "browse");
    wait_ms(600);
    press(B_RIGHT, 220); press(B_RIGHT, 220); press(B_DOWN, 300); press(B_LEFT, 500);
    app.hcol[1] = app.hcol[2] = 0;
    wait_ms(300);
    press(B_LEFT, 600);
    press(B_DOWN, 700);
    press(B_CROSS, 500);
    press(B_RIGHT, 200); press(B_RIGHT, 200); press(B_DOWN, 300); press(B_RIGHT, 450);
    press(B_CROSS, 700);
    press(B_DOWN, 300);
    press(B_CROSS, 700);
    press(B_TRI, 2400);
    stop();
    tab(CAT_RECAP);
    press(B_CROSS, 20);
    start(out, "recap");
    for (i = 0; i < 6; i++) { static const int keep[6] = {2000, 2800, 2600, 2600, 2600, 2400}; press(i ? B_CROSS : 0, keep[i]); }
    stop();
    press(B_CIRCLE, 100);
    tab(CAT_SEARCH);
    while (app.qlen) press(B_SQUARE, 20);
    app.kx = app.ky = 0;
    app.in_results = 0;
    start(out, "search");
    wait_ms(500);
    type("rain", 90);
    wait_ms(400);
    while (!app.in_results) press(B_RIGHT, 110);
    wait_ms(500);
    press(B_CROSS, 600);
    press(B_TRI, 2200);
    stop();
    return 0;
}
