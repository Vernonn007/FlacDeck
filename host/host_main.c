#include <dirent.h>
/* Host test harness: runs the real lib/player/ui code on real FLAC files,
 * simulating the audio thread, and writes PPM screenshots. */
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/lib.h"
#include "../source/player.h"
#include "../source/ui.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

static void shot(App *a, const char *path, int64_t now, int w, int h)
{
    Canvas c;
    FILE *f;
    int i;
    c.w = w; c.h = h; c.stride = w;
    c.cells = NULL;
    c.px = memalign(128, (size_t)w * h * 4);
    ui_draw(a, &c, now); /* first draw at a new size may ask for a cover in that size */
    while (ui_work(a, 0)) ui_update(a, 0, now);
    ui_draw(a, &c, now);
    f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (i = 0; i < w * h; i++) {
        unsigned char rgb[3] = {(c.px[i] >> 16) & 255, (c.px[i] >> 8) & 255, c.px[i] & 255};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    free(c.px);
}

static int64_t T = 5000000;
/* Simulates the platform audio thread for `ms` of wall time at 48 kHz. */
static float last_block[8 * 512];
static void pump(Player *p, int ms)
{
    int frames = ms * OUT_RATE / 1000;
    while (frames > 0) {
        int n = frames > 512 ? 512 : frames;
        player_service(p);
        player_render(p, last_block, n);
        player_publish(p, &p->vis);
        frames -= n;
    }
}

static void run(App *a, unsigned btn, int frames)
{
    int i;
    for (i = 0; i < frames; i++) {
        pump(a->pl, 33);
        while (ui_work(a, 0)) {}
        ui_update(a, i == 0 ? btn : 0, T);
        T += 33;
    }
}

static int find_title(Library *l, const char *s)
{
    int i;
    for (i = 0; i < l->nt; i++)
        if (strstr(l->t[i].title, s)) return i;
    return -1;
}


/* a clock the tests can set */
static struct tm fake;
static void fake_clock(struct tm *t) { *t = fake; }
static void set_day(int y, int m, int d, int h)
{
    memset(&fake, 0, sizeof fake);
    fake.tm_year = y - 1900; fake.tm_mon = m - 1; fake.tm_mday = d; fake.tm_hour = h; fake.tm_isdst = 0;
    timegm(&fake);
}
/* Pretends track `idx` plays for `sec` seconds without decoding it. */
static void listen_to(App *a, int idx, int sec)
{
    int i;
    a->playing = idx;
    a->play_serial++;
    a->pl->loaded = 1;
    a->pl->paused = 0;
    for (i = 0; i < sec * 5; i++) { T += 200; recap_tick(a, T); recap_work(a); }
}

/* ------------------------------------------------------------ DSP tests */
static float big[8 * 48000 * 3];
/* Renders up to `frames` output frames of `title` with the given output channels. */
static int render_title(Library *l, Player *p, const char *title, int out_ch, int upmix, int frames)
{
    int k = find_title(l, title), got = 0, guard = 0;
    if (k < 0) { printf("      (missing test file '%s')\n", title); return 0; }
    p->out_ch = out_ch;
    p->upmix = upmix;
    p->volume = 1.0f;
    p->paused = 0;
    player_request_open(p, l->t[k].path);
    while (got < frames && guard++ < 100000) {
        int n = frames - got > 512 ? 512 : frames - got;
        player_service(p);
        player_render(p, big + (size_t)got * out_ch, n);
        if (p->ended && !p->loaded) break;
        got += n;
    }
    return got;
}

/* Amplitude of a pure tone at `freq` in channel `ch` (Goertzel), skipping the first 0.25 s. */
static double tone_amp(int out_ch, int ch, int frames, double freq)
{
    int skip = 12000, n = frames - skip, i;
    double w = 2.0 * M_PI * freq / OUT_RATE, c = 2.0 * cos(w), s1 = 0, s2 = 0, re, im;
    for (i = 0; i < n; i++) {
        double x = big[(size_t)(skip + i) * out_ch + ch], s0 = x + c * s1 - s2;
        s2 = s1; s1 = s0;
    }
    re = s1 - s2 * cos(w);
    im = s2 * sin(w);
    return 2.0 * sqrt(re * re + im * im) / n;
}

static double db(double a, double ref) { return 20.0 * log10((a + 1e-12) / ref); }

static void dsp_tests(Library *l)
{
    Player *p = calloc(1, sizeof *p);
    int n, ch, bad;
    double a1, a2;
    player_init(p);

    n = render_title(l, p, "Alias 30k", 2, 1, 72000);
    a1 = tone_amp(2, 0, n, 1000);
    a2 = tone_amp(2, 0, n, 18000); /* where an unfiltered 30 kHz tone would fold to */
    printf("      96k->48k: 1 kHz = %.4f, 30 kHz alias @18 kHz = %.1f dB below\n", a1, -db(a2, a1));
    CHECK(fabs(a1 - 0.25) < 0.005, "96k->48k: 1 kHz tone level preserved");
    CHECK(db(a2, a1) < -80, "96k->48k: 30 kHz tone does not alias (> 80 dB down)");

    n = render_title(l, p, "Pass 20k", 2, 1, 72000);
    a1 = tone_amp(2, 0, n, 20000);
    printf("      96k->48k: 20 kHz passband gain %.2f dB\n", db(a1, 0.4));
    CHECK(db(a1, 0.4) > -1.5, "96k->48k: 20 kHz stays within 1.5 dB");

    n = render_title(l, p, "Alias 40k at 192", 2, 1, 72000);
    a1 = tone_amp(2, 0, n, 1000);
    a2 = tone_amp(2, 0, n, 8000);
    printf("      192k->48k: 1 kHz = %.4f, 40 kHz alias @8 kHz = %.1f dB below\n", a1, -db(a2, a1));
    CHECK(fabs(a1 - 0.25) < 0.005 && db(a2, a1) < -80, "192k->48k: level kept, 40 kHz rejected");

    n = render_title(l, p, "Tone 1k at 44.1", 2, 1, 72000);
    a1 = tone_amp(2, 0, n, 1000);
    CHECK(fabs(a1 - 0.4 * 1.0) < 0.004, "44.1k->48k: 1 kHz tone flat within 0.1 dB");
    n = render_title(l, p, "Pass 18k at 44.1", 2, 1, 72000);
    a1 = tone_amp(2, 0, n, 18000);
    printf("      44.1k->48k: 18 kHz gain %.2f dB\n", db(a1, 0.4));
    CHECK(db(a1, 0.4) > -0.5, "44.1k->48k: 18 kHz within 0.5 dB");

    /* ---- surround: 5.1 at 48 kHz (bypass path), output 6ch */
    n = render_title(l, p, "Surround 5.1 48k", 6, 1, 72000);
    bad = 0;
    for (ch = 0; ch < 6; ch++) {
        double own = tone_amp(6, ch, n, 200 + 100 * ch), other = 0;
        int f;
        for (f = 0; f < 6; f++) if (f != ch) { double a = tone_amp(6, ch, n, 200 + 100 * f); if (a > other) other = a; }
        if (fabs(own - 0.125) > 0.003 || db(other, own) > -50) bad++;
    }
    CHECK(bad == 0, "5.1 -> 6ch: every channel carries exactly its own tone");

    /* ---- 7.1 at 96 kHz (resampler, 8 channels), output 8ch */
    n = render_title(l, p, "Surround 7.1 96k", 8, 1, 72000);
    bad = 0;
    for (ch = 0; ch < 8; ch++) {
        double own = tone_amp(8, ch, n, 200 + 100 * ch), other = 0;
        int f;
        for (f = 0; f < 8; f++) if (f != ch) { double a = tone_amp(8, ch, n, 200 + 100 * f); if (a > other) other = a; }
        if (fabs(own - 0.125) > 0.004 || db(other, own) > -50) bad++;
    }
    CHECK(bad == 0, "7.1 @96k -> 8ch: resampled per channel, no crosstalk");

    /* ---- 5.1 -> stereo downmix, and 7.1 -> 6ch fold */
    n = render_title(l, p, "Surround 5.1 48k", 2, 1, 72000);
    a1 = tone_amp(2, 0, n, 200);   /* FL */
    a2 = tone_amp(2, 0, n, 300);   /* FR must NOT be in the left channel */
    CHECK(fabs(a1 - 0.125 * 0.55) < 0.004 && db(a2, a1) < -50, "5.1 -> stereo downmix: FL kept, FR separate");
    a1 = tone_amp(2, 0, n, 400);   /* centre into left */
    CHECK(fabs(a1 - 0.125 * 0.55 * 0.7071) < 0.004, "5.1 -> stereo downmix: centre at -3 dB");
    n = render_title(l, p, "Surround 7.1 96k", 6, 1, 72000);
    a1 = tone_amp(6, 4, n, 600) ; a2 = tone_amp(6, 4, n, 800);
    CHECK(a1 > 0.06 && a2 > 0.06, "7.1 -> 5.1: back + side folded into the surround channel");

    /* ---- stereo upmix to surround */
    n = render_title(l, p, "Stereo 440 660", 6, 1, 72000);
    a1 = tone_amp(6, 0, n, 440); a2 = tone_amp(6, 0, n, 660);
    CHECK(fabs(a1 - 0.125 * 0.85) < 0.004 && db(a2, a1) < -50, "upmix: front-left keeps only the left signal");
    a1 = tone_amp(6, 2, n, 440); a2 = tone_amp(6, 2, n, 660);
    CHECK(fabs(a1 - 0.125 * 0.5 * 0.55) < 0.004 && fabs(a2 - a1) < 0.004, "upmix: centre = sum of both channels");
    a1 = tone_amp(6, 4, n, 440);
    CHECK(a1 > 0.02, "upmix: surround channel carries the L-R difference");
    {
        double sum = 0, mx = 0; int i;
        for (i = 20000; i < n; i++) {
            double a = big[(size_t)i * 6 + 4], b = big[(size_t)i * 6 + 5];
            sum += fabs(a + b); if (fabs(a) > mx) mx = fabs(a);
        }
        CHECK(sum / (n - 20000) < 0.02 * mx, "upmix: rear-left and rear-right are anti-phase");
    }
    a1 = tone_amp(6, 3, n, 440);
    CHECK(a1 < 0.01, "upmix: LFE is low-passed (440 Hz mostly removed)");
    n = render_title(l, p, "Stereo 60Hz", 6, 1, 72000);
    a1 = tone_amp(6, 3, n, 60);
    CHECK(a1 > 0.05, "upmix: 60 Hz bass reaches the LFE channel");

    n = render_title(l, p, "Stereo 440 660", 6, 0, 48000);
    {
        double e = 0; int i, c;
        for (i = 12000; i < n; i++) for (c = 2; c < 6; c++) e += fabs(big[(size_t)i * 6 + c]);
        CHECK(e == 0.0, "upmix off: stereo plays on the front pair only");
    }
    n = render_title(l, p, "Stereo 440 660", 8, 1, 72000);
    a1 = tone_amp(8, 6, n, 440);
    CHECK(a1 > 0.01, "upmix on an 8ch port also feeds the side pair");

    player_close(p);
    free(p);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    Library lib;
    Player pl;
    App *a;
    const char *root = argc > 1 ? argv[1] : "/tmp/music";
    const char *out = argc > 2 ? argv[2] : ".";
    char p[300];
    int i, k;

    lib_init(&lib);
    CHECK(lib_scan(&lib, root, NULL, NULL) == 14, "scan finds 14 flac files recursively");
    lib_finish(&lib);

    /* --- real file: Like a Tattoo --- */
    k = find_title(&lib, "Like a Tattoo");
    CHECK(k >= 0, "found Like a Tattoo");
    if (k >= 0) {
        Track *t = &lib.t[k];
        CHECK(!strcmp(t->artist, "Sade") && !strcmp(t->album, "Love Deluxe"), "artist/album tags");
        CHECK(t->year == 1992 && t->track == 4 && t->disc == 1, "year/track/disc tags");
        CHECK(t->rate == 44100 && t->bits == 16 && t->channels == 2, "stream info 44.1k/16/2");
        CHECK(abs(t->dur_ms - 218006) < 20, "duration from STREAMINFO");
        CHECK(t->has_art, "detects embedded art");
        {
            uint32_t *art = malloc(ART_SIZE * ART_SIZE * 4);
            int ok = lib_load_art(t, art, ART_SIZE), nz = 0;
            for (i = 0; i < ART_SIZE * ART_SIZE; i++) nz |= (art[i] != art[0]);
            CHECK(ok && nz, "decodes embedded JPEG cover art");
            free(art);
        }
    }
    k = find_title(&lib, "Old Town Road");
    CHECK(k >= 0 && lib.t[k].year == 2019 && !strcmp(lib.t[k].albumartist, "Lil Nas X"), "Old Town Road tags + album artist");

    /* --- UTF-8 and untagged --- */
    k = find_title(&lib, "Mono");
    CHECK(k >= 0 && (unsigned char)lib.t[k].artist[6] == 0xE9 && lib.t[k].channels == 1, "UTF-8 -> Latin-1 (Beyonce e-acute), mono");
    CHECK(find_title(&lib, "untagged_file") >= 0, "untagged file falls back to filename");
    k = find_title(&lib, "Sine");
    CHECK(k >= 0 && lib.t[k].rate == 96000 && lib.t[k].bits == 24, "24-bit/96k stream info");

    CHECK(lib.nar >= 3, "artists grouped");
    CHECK(lib.nal >= 3, "albums grouped");

    /* --- decode + resample --- */
    player_init(&pl);
    pl.volume = 1.0f;
    k = find_title(&lib, "Sine");
    player_request_open(&pl, lib.t[k].path);
    {
        long total = 0, cross = 0;
        float peak = 0, prev = 0;
        int safety = 0;
        while (!pl.ended && safety++ < 2000) {
            int n;
            player_service(&pl);
            player_render(&pl, last_block, 512);
            if (!pl.loaded && !pl.ended) continue;
            for (n = 0; n < 512; n++) {
                float s = last_block[n * 2];
                if (pl.loaded) {
                    if (fabsf(s) > peak) peak = fabsf(s);
                    if (prev < 0 && s >= 0) cross++;
                    prev = s;
                    total++;
                }
            }
        }
        printf("      96k->48k sine: %ld out frames, peak %.3f, %ld rising crossings\n", total, peak, cross);
        CHECK(labs(total - 4 * 48000) < 1200, "96k file yields ~4 s of 48k output");
        CHECK(peak > 0.120f && peak < 0.130f, "peak level preserved (source amplitude is 0.125)");
        CHECK(labs(cross - 4000) < 40, "1 kHz tone stays 1 kHz after resampling");
        CHECK(pl.ended, "end of track reported");
    }

    /* 44.1k real file: seek + position */
    k = find_title(&lib, "Like a Tattoo");
    player_request_open(&pl, lib.t[k].path);
    pump(&pl, 200);
    player_request_seek(&pl, 120000);
    pump(&pl, 200);
    CHECK(abs(pl.pos_ms - 120200) < 150, "seek to 2:00 lands within 150 ms");
    {
        double e = 0;
        pump(&pl, 100);
        for (i = 0; i < 512; i++) e += last_block[i] * last_block[i];
        CHECK(e > 1e-4, "real music produces audible output after seek");
    }
    { /* holding the seek button: steps add up even before the player catches up */
        int t0 = player_target_ms(&pl), j;
        for (j = 0; j < 3; j++) player_request_seek(&pl, player_target_ms(&pl) + 10000);
        CHECK(player_target_ms(&pl) == t0 + 30000, "repeated seeks add up");
        pump(&pl, 50);
        CHECK(abs(pl.pos_ms - t0 - 30050) < 100, "...and land there");
    }
    player_request_open(&pl, "/nonexistent.flac");
    pump(&pl, 50);
    CHECK(pl.open_failed && pl.ended, "bad path reported, no crash");

    dsp_tests(&lib);

    /* --- UI flow --- */
    a = calloc(1, sizeof *a);
    player_init(&pl);
    ui_init(a, &lib, &pl);
    a->usb_prefix = "/tmp/usbtest/dev_usb";
    run(a, 0, 40);
    /* home, side menu, options */
    {
        int m0 = pl.mode_req, first, q;
        CHECK(a->cat == CAT_HOME && a->nhome[HOME_NEW] > 0 && a->hrow == 1, "starts on Home with new albums");
        snprintf(p, sizeof p, "%s/home.ppm", out);
        shot(a, p, T, 1280, 720);
        first = a->home[HOME_NEW][0];
        run(a, B_CROSS, 2);
        CHECK(a->depth == 1 && a->st[1].lo == lib.al[first].start, "Cross opens an album from Home");
        run(a, B_CIRCLE, 2);
        CHECK(a->depth == 0 && a->cat == CAT_HOME && !a->nav, "Circle goes back to Home");
        run(a, B_LEFT, 20);
        CHECK(a->nav && a->nav_anim == 1.0f, "Left at the edge opens the menu");
        run(a, B_DOWN, 2);
        CHECK(a->nav && a->cat == CAT_ALBUMS, "the page follows in the menu");
        run(a, B_RIGHT, 20);
        CHECK(!a->nav && a->nav_anim == 0.0f && a->cat == CAT_ALBUMS, "Right goes into the page");
        run(a, B_CIRCLE, 2);
        CHECK(a->nav, "Circle at the top opens the menu");
        run(a, B_CIRCLE, 2);
        CHECK(!a->nav && a->cat == CAT_ALBUMS, "and closes it");
        run(a, B_RIGHT, 1);
        CHECK(a->st[0].sel == 1, "Right moves in the grid");
        run(a, B_LEFT, 1);
        CHECK(a->st[0].sel == 0 && !a->nav, "Left moves back");
        run(a, B_SELECT, 2);
        CHECK(!a->opt && pl.mode_req == (m0 + 1) % 3, "Select changes the output at once");
        run(a, B_SELECT, 2); run(a, B_SELECT, 2);
        run(a, B_CIRCLE, 2); run(a, B_UP, 2); run(a, B_UP, 2);
        run(a, B_CROSS, 2);
        CHECK(a->nav && a->exit_arm && !a->want_exit, "Exit asks first");
        run(a, B_CIRCLE, 2); run(a, B_CIRCLE, 2); run(a, B_UP, 2);
        CHECK(!a->exit_arm, "and forgets when you leave");
        run(a, B_CROSS, 2); run(a, B_CROSS, 2);
        CHECK(a->want_exit, "Exit to XMB");
        a->want_exit = 0;
        run(a, B_UP, 2); run(a, B_CROSS, 2);
        CHECK(a->opt && !a->nav, "the menu opens the options");
        ui_go(a, CAT_ALBUMS);
        a->opt_sel = OPT_OUTPUT;
        for (q = 0; q < 3; q++) { run(a, B_CROSS, 2); CHECK(pl.mode_req == (m0 + q + 1) % 3, "output mode changes"); }
        pl.upmix = 1;
        run(a, B_CIRCLE, 2);
        CHECK(!a->opt, "Circle closes the options");
        run(a, B_SQUARE, 3);
        CHECK(a->playing >= lib.al[0].start && a->playing < lib.al[0].start + lib.al[0].count && a->depth == 0, "Square plays an album from the grid");
        run(a, B_TRI, 2);
        CHECK(a->cat == CAT_NOW, "Triangle: Now Playing");
        run(a, B_CIRCLE, 2);
        CHECK(a->cat == CAT_ALBUMS, "Circle: back to where you were");
    }
    snprintf(p, sizeof p, "%s/albums.ppm", out);
    shot(a, p, T, 1280, 720);

    run(a, B_CROSS, 3);      /* open first album */
    CHECK(a->depth == 1 && a->st[1].kind == VK_TRACKS, "Cross on album opens its tracks");
    run(a, B_CROSS, 3);      /* play first track */
    run(a, 0, 60);
    CHECK(a->playing >= 0 && pl.loaded && pl.pos_ms > 500, "Cross on a track starts playback");
    snprintf(p, sizeof p, "%s/tracks.ppm", out);
    shot(a, p, T, 1280, 720);

    run(a, B_CIRCLE, 3);
    CHECK(a->depth == 0, "Circle goes back");
    run(a, B_R2, 40);
    snprintf(p, sizeof p, "%s/artists.ppm", out);
    shot(a, p, T, 1280, 720);
    run(a, B_R2, 3);
    run(a, 0, 20);
    snprintf(p, sizeof p, "%s/songs.ppm", out);
    shot(a, p, T, 1280, 720);

    k = find_title(&lib, "Like a Tattoo");
    ui_play(a, k, 0, lib.nt);
    run(a, B_L2, 2);
    run(a, B_R2, 2);
    run(a, B_R2, 2);
    CHECK(a->cat == CAT_FOLDERS, "Folders tab");
    {
        static const char *want[] = {"LilNasX", "quality", "Sade", "surround", "synth"};
        char name[100];
        int len, ok = a->nfe == 5 && a->nfd == 5, sd, r;
        const char *base = "x";
        (void)base;
        for (r = 0; r < 5 && ok; r++) {
            const char *q = lib.t[lib.fo[a->fe_lo[r]]].path + a->fst[0].len + 1;
            len = (int)(strchr(q, '/') - q);
            snprintf(name, sizeof name, "%.*s", len, q);
            ok = !strcmp(name, want[r]);
        }
        CHECK(ok, "single drive opens directly; folders listed in name order");
        snprintf(p, sizeof p, "%s/folders.ppm", out);
        run(a, 0, 30);
        shot(a, p, T, 1280, 720);
        a->fst[0].sel = 3;
        run(a, B_CROSS, 1);
        CHECK(a->fdepth == 1 && a->nfe == 4 && a->nfd == 0, "Cross opens a folder");
        run(a, B_DOWN, 1);
        run(a, B_CROSS, 2);
        sd = a->playing;
        CHECK(a->q_hi - a->q_lo == 4 && strstr(lib.t[sd].path, "/surround/"), "a song queues its folder");
        run(a, B_TRI, 1);
        for (r = 0, ok = 1; r < 2; r++) { run(a, B_RIGHT, 1); ok &= strstr(lib.t[a->playing].path, "/surround/") != NULL; }
        CHECK(ok && a->playing != sd, "Next stays inside the folder");
        ui_rescan(a);
        a->nroots = 0; ui_add_root(a, root);
        run(a, 0, 3);
        CHECK(a->q_folder && a->q_hi - a->q_lo == 4 && lib.fo[a->q_pos] == a->playing, "folder queue survives a rescan");
        a->nroots = 0;
        {
            int w0 = a->react;
            run(a, B_L2, 1);
            CHECK(a->cat == CAT_NOW && a->react == (w0 + 2) % 3, "L2 on Now Playing: background");
            run(a, B_L2, 1); run(a, B_L2, 1);
            run(a, B_R2, 1);
            CHECK(a->cat == CAT_NOW && a->lyr_on, "R2 on Now Playing: lyrics");
            run(a, B_R2, 1);
        }
        run(a, B_CIRCLE, 1);
        run(a, B_CIRCLE, 1);
        CHECK(a->fdepth == 0, "Circle goes up");
        a->nav = 0; a->fst[0].sel = 1; /* the rescan had already gone to the top */
        run(a, B_SQUARE, 2);
        CHECK(a->q_hi - a->q_lo == 5 && strstr(lib.t[a->playing].path, "/quality/"), "Square plays a whole folder");
        k = find_title(&lib, "Like a Tattoo");
        ui_play(a, k, 0, lib.nt);
    }
    run(a, B_R2, 2);
    CHECK(a->cat == CAT_SEARCH, "Search tab");
    {
        const char *q = "tatto";
        for (; *q; q++) {
            int key = *q - 'a';
            a->kx = key % 6; a->ky = key / 6;
            run(a, B_CROSS, 1);
        }
        CHECK(a->nres == 1 && !strcmp(lib.t[a->res[0]].title, "Like a Tattoo"), "search finds a title by part of a word");
        run(a, 0, 20);
        snprintf(p, sizeof p, "%s/search.ppm", out);
        shot(a, p, T, 1280, 720);
        for (i = 0; i < 5; i++) run(a, B_SQUARE, 1);
        CHECK(a->qlen == 0 && a->nres == 0, "Square deletes");
        strcpy(a->query, "beyonc"); a->qlen = 6; a->kx = 4; a->ky = 0;
        run(a, B_CROSS, 1);
        CHECK(a->nres >= 1, "search ignores accents (beyonce)");
        a->kx = 5;
        run(a, B_RIGHT, 1);
        CHECK(a->in_results, "Right moves to the results");
        run(a, B_CROSS, 2);
        CHECK(a->playing == a->res[a->rsel], "Cross plays a result");
        run(a, B_LEFT, 1);
        ui_play(a, k, 0, lib.nt);
    }
    run(a, B_R2, 2);
    CHECK(a->cat == CAT_RECAP, "Recap tab");
    run(a, B_R2, 60);
    CHECK(a->cat == CAT_NOW && a->art_ok, "Now Playing shows with album art");
    run(a, 0, 60);
    snprintf(p, sizeof p, "%s/now_playing.ppm", out);
    shot(a, p, T, 1280, 720);
    shot(a, "/tmp/flacdeck_1080.ppm", T, 1920, 1080);
    shot(a, "/tmp/flacdeck_480p.ppm", T, 720, 480);
    shot(a, "/tmp/flacdeck_576p.ppm", T, 720, 576);

    /* --- surround controls --- */
    {
        int k51 = find_title(&lib, "Surround 5.1 48k");
        int m0 = pl.mode_req, u0 = pl.upmix;
        (void)m0;
        run(a, B_L3, 2);
        CHECK(pl.upmix != u0, "L3 toggles upmix");
        run(a, B_L3, 2);
        if (k51 >= 0) {
            int i, any = 0;
            pl.mode_req = 1; pl.mode_cur = 1; pl.out_ch = 6;
            ui_play(a, k51, 0, lib.nt);
            run(a, 0, 40);
            for (i = 0; i < 6; i++) if (pl.level[i] > 0.01f) any++;
            CHECK(any == 6, "5.1 file lights all six channel meters");
            snprintf(p, sizeof p, "%s/surround.ppm", out);
            shot(a, p, T, 1280, 720);
            {
                int k7 = find_title(&lib, "Like a Tattoo");
                float lo = 9, hi = 0;
                pl.mode_req = pl.mode_cur = 2; pl.out_ch = 8; pl.upmix = 1;
                ui_play(a, k7, 0, lib.nt);
                player_request_seek(&pl, 60000);
                for (i = 0; i < 150; i++) { run(a, 0, 1); if (i > 30) { if (a->wave.bass < lo) lo = a->wave.bass; if (a->wave.bass > hi) hi = a->wave.bass; } }
                printf("      wave push from bass: %.2f .. %.2f\n", lo, hi);
                CHECK(hi > 0.4f && hi - lo > 0.3f, "background follows the beat");
                {
                    float top[3];
                    int j;
                    for (j = 0; j < 3; j++) {
                        int c0 = a->cat;
                        a->opt = 1; a->opt_sel = OPT_WAVES;
                        run(a, B_LEFT, 1);
                        a->opt = 0; a->cat = c0;
                        player_request_seek(&pl, 60000);
                        run(a, 0, 40);
                        for (top[j] = 0, i = 0; i < 120; i++) { run(a, 0, 1); if (a->wave.bass > top[j]) top[j] = a->wave.bass; }
                    }
                    printf("      peak push: half %.2f, off %.2f, full %.2f\n", top[0], top[1], top[2]);
                    CHECK(a->react == 2 && fabsf(top[0] - top[2] / 2) < 0.08f && top[1] < 0.02f, "half is half, off is off");
                }
                {
                    App *b = calloc(1, sizeof *b);
                    Player p2;
                    remove("/tmp/fd_settings.txt");
                    ui_settings(a, "/tmp/fd_settings.txt");
                    a->react = 1; pl.volume = 0.35f;
                    run(a, 0, 80);
                    player_init(&p2);
                    ui_init(b, &lib, &p2);
                    ui_settings(b, "/tmp/fd_settings.txt");
                    CHECK(b->react == 1 && fabsf(p2.volume - 0.35f) < 0.001f && p2.mode_req == 2, "settings are remembered");
                    a->react = 2; pl.volume = 0.8f; a->save_path[0] = 0;
                    free(b);
                }
                strcpy(a->mode_text, "1080p");
                shot(a, "/tmp/flacdeck_1080s.ppm", T, 1920, 1080);
            }
        } else printf("note: 5.1 test title not found\n");
        pl.mode_req = pl.mode_cur = 0; pl.out_ch = 2;
    }

    {
        int before = pl.paused;
        run(a, B_CROSS, 3);
        CHECK(pl.paused != before, "Cross toggles pause");
        run(a, B_CROSS, 3);
    }
    {
        float v0 = pl.volume;
        run(a, B_DOWN, 3);
        CHECK(pl.volume < v0, "Down lowers volume");
    }
    {
        int before = a->playing;
        run(a, B_RIGHT, 3);
        run(a, 0, 10);
        CHECK(a->playing != before, "Right skips to next in queue");
    }
    {
        /* let a short track end and verify auto-advance */
        int s = find_title(&lib, "Mono");
        ui_play(a, s, s, s + 1);
        a->repeat = 0;
        run(a, 0, 120);
        run(a, 0, 20);
        CHECK(pl.paused, "end of queue stops (no repeat)");
    }

    /* --- albums by title, whoever performs --- */
    {
        static const struct { const char *title, *artist, *album, *aa; int track; } S[] = {
            {"Enemy", "Imagine Dragons; JID", "Arcane", "", 1}, {"Goodbye", "Ramsey", "arcane", "", 3}, {"Dynasties", "MIYAVI", "Arcane", "", 2},
            {"You", "Don Toliver; Travis Scott", "Life of a DON", "", 14}, {"5X", "Don Toliver", "Life of a DON", "", 5},
            {"A", "Queen", "Greatest Hits", "", 1}, {"B", "ABBA", "Greatest Hits", "", 1}, {"Solo", "Ramsey", "See You Bleed", "", 1}};
        static Library L;
        static Player p3;
        App *b = calloc(1, sizeof *b);
        int i, k, n = sizeof S / sizeof S[0], ok = 1, sum = 0;
        lib_init(&L);
        L.t = calloc(n, sizeof(Track));
        L.nt = n;
        for (i = 0; i < n; i++) {
            Track *t = &L.t[i];
            sprintf(t->path, "/m/%d.flac", i);
            t->root_len = 2; t->rate = 44100; t->bits = 16; t->channels = 2; t->dur_ms = 200000; t->track = S[i].track;
            strcpy(t->title, S[i].title); strcpy(t->artist, S[i].artist); strcpy(t->album, S[i].album); strcpy(t->albumartist, S[i].aa);
        }
        lib_finish(&L);
        for (i = 0; i < L.nal; i++) {
            Album *al = &L.al[i];
            printf("      %-14s %-16s %d\n", al->name, al->artist, al->count);
            sum += al->count;
            if (!strcasecmp(al->name, "arcane")) {
                ok &= al->count == 3 && !strcmp(al->artist, "Various Artists");
                for (k = 0; k < 3; k++) ok &= L.t[al->start + k].track == k + 1;
            }
            if (!strcmp(al->name, "Life of a DON")) ok &= al->count == 2 && !strcmp(al->artist, "Don Toliver");
        }
        CHECK(ok && L.nal == 5 && sum == n, "one Arcane, in track order; two different Greatest Hits");
        for (i = 0, ok = 0; i < L.nar; i++) if (!strcmp(L.ar[i].name, "Ramsey")) ok = L.ar[i].count == 2 && L.ar[i].album_count == 2;
        CHECK(ok, "an artist still lists every album they are on");
        player_init(&p3);
        ui_init(b, &L, &p3);
        ui_go(b, CAT_ARTISTS);
        for (i = 0; strcmp(L.ar[i].name, "Ramsey"); i++) {}
        b->st[0].sel = i;
        ui_update(b, B_CROSS, 0);
        ui_update(b, B_CROSS, 0);
        ui_update(b, B_CROSS, 0);
        CHECK(b->playing >= 0 && !strcmp(L.t[b->playing].title, "Goodbye") && b->q_hi - b->q_lo == 1, "artist > album plays their song on it");
        free(b);
        lib_free(&L);
    }
    /* --- lyrics --- */
    {
        static Lyrics l;
        lyrics_parse(&l, "\xEF\xBB\xBF[ar:Somebody]\n[00:10.50]First line\r\n[00:20.00][00:40.00]Chorus\n[00:30.5]  <00:30.50>Word <00:31.00>by word\n[00:35.00]\n");
        CHECK(l.state == LY_OK && l.timed && l.n == 5 && l.ms[0] == 10500 && l.ms[4] == 40000 && !strcmp(l.line[4], "Chorus") &&
              !strcmp(l.line[2], "Word by word") && !l.line[3][0], "timed lyrics, repeated lines, word times");
        CHECK(lyrics_at(&l, 0, 60000) == -1 && lyrics_at(&l, 10500, 60000) == 0 && lyrics_at(&l, 39000, 60000) == 3 && lyrics_at(&l, 99999, 60000) == 4, "the right line at the right time");
        lyrics_parse(&l, "One\nTwo\n\n\nThree\n");
        CHECK(l.state == LY_OK && !l.timed && l.n == 4 && lyrics_at(&l, 30000, 60000) == 2, "plain lyrics follow along");
        lyrics_parse(&l, "\xE0\xB4\x8E\xE0\xB4\xA8\xE0\xB5\x8D \xE0\xB4\xA8\xE0\xB5\x86\n");
        CHECK(l.state == LY_SCRIPT, "Malayalam script is recognised, not shown as question marks");
        lyrics_parse(&l, "Kala\xE1\xB9\x87\xC4\x81 r\xC4\x81ga\n");
        CHECK(l.state == LY_OK && !strcmp(l.line[0], "Kalana raga"), "romanised letters keep their base letter");
        lyrics_parse(&l, "");
        CHECK(l.state == LY_NONE, "no lyrics");
        { /* damaged files */
            unsigned k = 3;
            char junk[600];
            for (i = 0; i < 20000; i++) {
                int q, m = i % 599;
                for (q = 0; q < m; q++) { k = k * 1103515245u + 12345; junk[q] = "[]:.<>019\n ab\xE1\xFF"[(k >> 16) % 15]; }
                junk[m] = 0;
                lyrics_parse(&l, junk);
            }
            CHECK(l.n <= LY_LINES, "20000 garbled lyrics files");
        }
        {
            FILE *f;
            system("mkdir -p /tmp/lyr && cp /tmp/music/Sade/*.flac /tmp/lyr/song.flac");
            remove("/tmp/lyr/song.lrc");
            f = fopen("/tmp/lyr/song.lrc", "w"); fputs("[00:01.00]Hello from the file\n", f); fclose(f);
            lyrics_load(&l, "/tmp/lyr/song.flac");
            CHECK(l.state == LY_OK && !strcmp(l.line[0], "Hello from the file"), "finds the .lrc next to the song");
        }
    }
    /* --- covers made ahead of time --- */
    {
        static Library L;
        static Player p3;
        App *b = calloc(1, sizeof *b);
        const uint32_t *px;
        int n, made;
        system("mkdir -p /tmp/covers");
        { DIR *d = opendir("/tmp/covers"); struct dirent *e; char q[300]; while ((e = readdir(d))) { snprintf(q, sizeof q, "/tmp/covers/%s", e->d_name); if (e->d_name[0] != '.') remove(q); } closedir(d); }
        for (n = 0; n < 2; n++) {
            lib_init(&L);
            lib_scan(&L, "/tmp/music", NULL, NULL);
            lib_finish(&L);
            player_init(&p3);
            ui_init(b, &L, &p3);
            b->usb_prefix = "/nonexistent";
            strcpy(b->th.dir, "/tmp/covers");
            b->th.ahead_size = 156;
            for (i = 0; i < 400; i++) { ui_update(b, 0, i * 16); ui_work(b, i * 16); }
            made = b->th.made;
            i = find_title(&L, "Like a Tattoo");
            if (!n) CHECK(made == 2 && b->th.ntiny == 2 && b->th.cursor == L.nt, "every cover is made once in the background");
            else CHECK(made == 0 && b->th.ntiny == 2 && thumb_tiny(&b->th, &L.t[i]), "next time they are all there");
            thumb_get(&b->th, &L.t[i], 156);
            for (made = 0; made < 4; made++) { ui_update(b, 0, 9000); ui_work(b, 9000); }
            px = thumb_get(&b->th, &L.t[i], 156);
            if (n) {
                static uint32_t want[156 * 156];
                double e = 0;
                CHECK(px && !b->th.made, "read back from the disk");
                lib_load_art(&L.t[i], want, 156);
                for (made = 0; px && made < 156 * 156; made++) { int dd = (int)(px[made] >> 8 & 255) - (int)(want[made] >> 8 & 255); e += dd * dd; }
                e = sqrt(e / (156 * 156));
                printf("      difference after storing: %.2f of 255\n", e);
                CHECK(e < 6, "and looks the same");
            }
            lib_free(&L);
            memset(b, 0, sizeof *b);
        }
        free(b);
    }
    /* --- deleting history by day, month and year --- */
    {
        static Library L;
        static Player p3;
        App *b = calloc(1, sizeof *b);
        int tattoo, road, k, item[32], days;
        uint64_t ms, t0;
        Stats y;
        system("mkdir -p /tmp/hd1 /tmp/hd2");
        for (k = 2024; k < 2029; k++) { char q[80]; sprintf(q, "/tmp/hd1/recap-%d.dat", k); remove(q); sprintf(q, "/tmp/hd2/recap-%d.dat", k); remove(q); }
        lib_init(&L); lib_scan(&L, "/tmp/music", NULL, NULL); lib_finish(&L);
        tattoo = find_title(&L, "Like a Tattoo"); road = find_title(&L, "Old Town Road");
#define HEAR(...) do { p3.paused = 0; listen_to(__VA_ARGS__); p3.paused = 1; } while (0)
#define START() do { memset(b, 0, sizeof *b); player_init(&p3); ui_init(b, &L, &p3); b->usb_prefix = "/nonexistent"; recap_init(b, "/tmp/hd1", "/tmp/hd2", fake_clock); b->cat = CAT_RECAP; } while (0)
#define PRESS(x) do { T += 20; ui_update(b, x, T); ui_work(b, 0); T += 20; ui_update(b, 0, T); ui_work(b, 0); } while (0)
        set_day(2027, 11, 3, 10); START();
        HEAR(b, tattoo, 600);
        set_day(2027, 12, 24, 20); HEAR(b, road, 900);
        set_day(2028, 1, 2, 9); HEAR(b, tattoo, 700); HEAR(b, road, 100);
        set_day(2028, 1, 5, 23); HEAR(b, road, 200);
        set_day(2028, 3, 1, 7); HEAR(b, tattoo, 300);
        for (k = 0; k < 20; k++) PRESS(0);
        t0 = stats_total(&b->rc.now);
        CHECK(b->rc.nyears == 2 && month_of(2028, 60, &days) == 2 && days == 1, "two years; leap year dates");
        PRESS(B_SQUARE);
        CHECK(b->opt && b->panel == 2 && hist_rows(&b->rc, 0, item, 32) == 2, "Square on Recap opens it, both years listed");
        PRESS(B_CROSS);
        CHECK(b->rc.hlev == 1 && hist_rows(&b->rc, 1, item, 32) == 2 && item[0] == 2 && item[1] == 0, "months with music, newest first");
        PRESS(B_DOWN); PRESS(B_CROSS);
        CHECK(b->rc.hlev == 2 && hist_rows(&b->rc, 2, item, 32) == 2 && item[0] == 4 && item[1] == 1, "days of January");
        PRESS(B_DOWN); PRESS(B_SQUARE); /* 2 January */
        hist_picked(&b->rc, &ms, &days);
        CHECK(days == 1 && ms == 800000, "one day selected");
        PRESS(B_TRI);
        CHECK(b->rc.hconfirm && stats_total(&b->rc.now) == t0, "asks first");
        PRESS(B_CIRCLE);
        CHECK(!b->rc.hconfirm && stats_total(&b->rc.now) == t0, "Circle keeps everything");
        PRESS(B_TRI); PRESS(B_CROSS);
        for (k = 0; k < 5; k++) PRESS(0);
        CHECK(stats_total(&b->rc.now) == 500000 && b->rc.now.day[1] == 0 && b->rc.now.day[4] == 200000 && b->rc.now.hour[9] == 0 && b->rc.now.month[0] == 200000, "that day is gone from every total");
        for (k = 0; k < b->rc.now.n; k++) CHECK(b->rc.now.s[k].ms == (strncmp(b->rc.now.s[k].title, "Old", 3) ? 300000u : 200000u) && b->rc.now.s[k].plays == 1, "and from its songs");
        /* a month of an earlier year and a day of this one, in one go */
        while (b->rc.hlev) PRESS(B_CIRCLE);
        PRESS(B_UP); PRESS(B_DOWN); PRESS(B_CROSS);
        CHECK(b->rc.hlev == 1 && b->rc.hist[b->rc.hy].year == 2027, "the earlier year opens");
        PRESS(B_DOWN); PRESS(B_SQUARE); /* November */
        PRESS(B_CIRCLE); PRESS(B_UP); PRESS(B_CROSS); PRESS(B_CROSS); PRESS(B_CROSS); /* 1 March, with Cross */
        hist_picked(&b->rc, &ms, &days);
        CHECK(days == 2 && ms == 900000, "selections in two years at once");
        PRESS(B_TRI);
        { Canvas c = {0}; c.w = c.stride = 1280; c.h = 720; c.px = memalign(128, 1280 * 720 * 4); for (k = 0; k < 20; k++) PRESS(0); ui_draw(b, &c, T); free(c.px); }
        PRESS(B_CROSS);
        for (k = 0; k < 5; k++) PRESS(0);
        CHECK(b->rc.now.n == 1 && stats_total(&b->rc.now) == 200000 && !strncmp(b->rc.now.s[0].title, "Old", 3), "the song that has no plays left is gone too");
        stats_load(&y, &b->rc, 2027);
        CHECK(stats_total(&y) == 900000 && y.n == 1 && y.month[10] == 0 && y.month[11] == 900000 && y.rev == 1, "earlier year changed on the disk");
        /* an old backup copy must not bring it back */
        system("cp /tmp/hd1/recap-2028.dat /tmp/hd_keep.dat");
        HEAR(b, tattoo, 60);
        CHECK(b->rc.now.n == 2, "listening goes on normally afterwards");
        PRESS(B_CIRCLE); PRESS(B_CIRCLE); PRESS(B_CIRCLE);
        b->nav = b->opt = 0; b->cat = CAT_RECAP;
        PRESS(B_SQUARE); PRESS(B_DOWN); PRESS(B_SQUARE); PRESS(B_TRI); PRESS(B_CROSS); /* all of 2027 */
        for (k = 0; k < 5; k++) PRESS(0);
        CHECK(b->rc.nyears == 1 && !fopen("/tmp/hd1/recap-2027.dat", "rb") && !fopen("/tmp/hd2/recap-2027.dat", "rb"), "a whole year: files and entry gone");
        PRESS(B_SQUARE); PRESS(B_TRI); PRESS(B_CROSS); /* and all of this one */
        for (k = 0; k < 5; k++) PRESS(0);
        CHECK(!stats_total(&b->rc.now) && !b->rc.now.n && !b->rc.now.recent[0][0] && b->rc.nyears == 1, "everything can go");
        recap_flush(b);
        system("cp /tmp/hd_keep.dat /tmp/hd2/recap-2028.dat");
        START();
        CHECK(!stats_total(&b->rc.now), "an older copy doesn't bring deleted days back");
        /* totals from builds 11 and 12, which had no days per song */
        {
            StatSong g[2];
            uint32_t mo[12] = {0}, hr[24] = {0}, dy[366] = {0};
            static char rec[RECENTS][224];
            int head[4] = {0x46445259, (int)sizeof(StatSong), 2028, 2};
            FILE *f;
            memset(g, 0, sizeof g);
            strcpy(g[0].title, "A"); g[0].ms = 500000; g[0].plays = 3; strcpy(g[1].title, "B"); g[1].ms = 200000; g[1].plays = 1;
            mo[2] = dy[60] = 710000; hr[7] = 400000; hr[8] = 310000;
            remove("/tmp/hd2/recap-2028.dat");
            f = fopen("/tmp/hd1/recap-2028.dat", "wb");
            fwrite(head, sizeof head, 1, f); fwrite(mo, sizeof mo, 1, f); fwrite(hr, sizeof hr, 1, f); fwrite(dy, sizeof dy, 1, f); fwrite(rec, sizeof rec, 1, f); fwrite(g, sizeof g, 1, f);
            fclose(f);
            START();
            CHECK(stats_total(&b->rc.now) == 710000 && b->rc.now.nr >= 3, "numbers from the last build are taken over");
            HEAR(b, road, 100);
            { uint8_t d[366] = {0}; d[59] = 1; stats_remove(&b->rc.now, d); }
            CHECK(stats_total(&b->rc.now) == 810000 && b->rc.now.n == 3 && b->rc.now.s[0].ms == 500000 && b->rc.now.s[0].plays == 3 && b->rc.now.hour[8] == 310000, "and stay exact when something else is deleted");
        }
        for (k = 2024; k < 2029; k++) { char q[80]; sprintf(q, "/tmp/hd1/recap-%d.dat", k); remove(q); sprintf(q, "/tmp/hd2/recap-%d.dat", k); remove(q); }
        lib_free(&L);
        free(b);
    }
    /* --- random buttons on every kind of library, drawn at both sizes --- */
    {
        static Library L;
        static Player p3;
        int n, i, seen = 0;
        unsigned k = 7;
        for (n = 0; n < 4; n++) {
            App *b = calloc(1, sizeof *b);
            Canvas c = {0};
            c.w = c.stride = n & 1 ? 1920 : 1280;
            c.h = n & 1 ? 1080 : 720;
            c.px = memalign(128, (size_t)c.w * c.h * 4);
            lib_init(&L);
            if (n == 1) lib_scan(&L, "/tmp/music/Sade", NULL, NULL);
            if (n > 1) {
                lib_scan(&L, "/tmp/music", NULL, NULL);
                L.t = realloc(L.t, sizeof(Track) * 400);
                for (i = L.nt; i < 400; i++) { /* many albums and folders */
                    L.t[i] = L.t[i % 7];
                    sprintf(L.t[i].album, "Album %d", i / (n == 2 ? 3 : 40));
                    sprintf(L.t[i].artist, "Artist with quite a long name %d", i / 9);
                    sprintf(L.t[i].path, "/tmp/music/x%d/song %d.flac", i / 5, i);
                    L.t[i].albumartist[0] = 0;
                }
                L.nt = 400;
            }
            lib_finish(&L);
            player_init(&p3);
            ui_init(b, &L, &p3);
            b->usb_prefix = "/nonexistent";
            for (i = 0; i < 3000; i++) {
                k = k * 1103515245u + 12345;
                ui_update(b, 1u << ((k >> 16) % 16), i * 16);
                seen |= 1 << b->cat;
                p3.ended = i % 97 == 0;
                if (i % (n & 1 ? 23 : 11) == 0) { ui_work(b, 0); ui_draw(b, &c, i * 16); }
            }
            free(c.px); free(b->layer.px); free(b);
            lib_free(&L);
        }
        CHECK(seen == (1 << CAT_COUNT) - 1, "3000 random buttons on 4 libraries: every page reached, nothing breaks");
    }
    /* --- yearly recap --- */
    {
        static Library L;
        static Player p3;
        App *b = calloc(1, sizeof *b), *b2;
        int tattoo, road, i, ok;
        system("rm -rf /tmp/rc1 /tmp/rc2; mkdir -p /tmp/rc1 /tmp/rc2");
        lib_init(&L); lib_scan(&L, "/tmp/music", NULL, NULL); lib_finish(&L);
        player_init(&p3);
        ui_init(b, &L, &p3);
        b->usb_prefix = "/tmp/usbtest/dev_usb";
        set_day(2026, 12, 29, 21);
        recap_init(b, "/tmp/rc1", "/tmp/rc2", fake_clock);
        tattoo = find_title(&L, "Like a Tattoo"); road = find_title(&L, "Old Town Road");
        listen_to(b, tattoo, 3);
        CHECK(b->rc.now.n == 0, "a 3 second skip isn't a song you listened to");
        listen_to(b, tattoo, 20);
        CHECK(b->rc.now.n == 1 && b->rc.now.s[0].plays == 0, "20 seconds: time counts, play doesn't");
        CHECK(!recap_start(b, T), "no story before 10 minutes");
        for (i = 0; i < 4; i++) listen_to(b, tattoo, 180);
        set_day(2026, 12, 30, 8); listen_to(b, road, 150);
        set_day(2026, 12, 31, 22); listen_to(b, road, 150);
        p3.paused = 1; { uint64_t t0 = stats_total(&b->rc.now); for (i = 0; i < 50; i++) { T += 200; recap_tick(b, T); } CHECK(stats_total(&b->rc.now) == t0, "paused time doesn't count"); }
        b->cat = CAT_RECAP;
        CHECK(recap_start(b, T), "story opens");
        ui_update(b, B_CROSS, T);
        CHECK(b->rc.slide == 1, "the first slide can be skipped at once, with every cover still to load");
        b->rc.slide = 0;
        while (ui_work(b, 0)) {}
        { Canvas c = {0}; c.w = c.stride = 1280; c.h = 720; c.px = memalign(128, 1280 * 720 * 4); ui_draw(b, &c, T); free(c.px); }
        {
            Summary *u = &b->rc.sum;
            for (i = 0; i < u->nartist; i++) printf("      %s: %d min\n", u->artist[i].name, u->artist[i].ms / 60000);
            ok = 0;
            for (i = 0; i < u->nartist; i++) ok += !strcmp(u->artist[i].name, "Lil Nas X") || !strcmp(u->artist[i].name, "Billy Ray Cyrus");
            CHECK(u->plays == 6 && u->songs == 2 && !strncmp(u->song[0].name, "Like a Tattoo", 13) && u->song[0].plays == 4, "plays, songs and favourite");
            CHECK(u->streak == 3 && u->days == 3 && u->best_day == 362 && u->hour[8] == 150000, "days, streak and hours");
            CHECK(!strcmp(u->album[0].name, "Love Deluxe") && b->rc.cover_ok[0], "album and cover");
        }
        { /* walk through every slide, by hand and by itself */
            Canvas c = {0};
            c.w = c.stride = 1920; c.h = 1080; c.px = memalign(128, 1920 * 1080 * 4);
            for (i = 0; i < 9; i++) {
                int k;
                ok = b->rc.slide;
                for (k = 0; k < 9; k++) { T += 900; ui_update(b, 0, T); ui_draw(b, &c, T); }
                CHECK(ok == 8 ? b->rc.slide == 8 : b->rc.slide == ok + 1, "slide plays and moves on");
                b->rc.slide_at = T;
            }
            ui_update(b, B_LEFT, T);
            CHECK(b->rc.slide == 7, "back");
            ui_update(b, B_SQUARE, T);
            CHECK(b->q_folder == 3 && b->ntq == 2 && b->playing == tattoo && b->q_hi == 2, "plays the top songs");
            ui_update(b, B_CIRCLE, T);
            CHECK(!b->rc.open && b->cat == CAT_RECAP, "Circle closes");
            free(c.px);
        }
        listen_to(b, tattoo, 40);
        set_day(2027, 1, 1, 0);
        while (ui_work(b, 0)) {}
        listen_to(b, road, 60);
        printf("      year %d, %d songs, %d s\n", b->rc.now.year, b->rc.now.n, (int)(stats_total(&b->rc.now) / 1000));
        CHECK(b->rc.now.year == 2027 && b->rc.now.n == 1 && stats_total(&b->rc.now) <= 61000, "1 January starts from zero");
        CHECK(b->rc.nyears == 2 && b->rc.years[1] == 2026, "last year is kept");
        recap_flush(b);
        system("rm -rf /tmp/rc1/*"); /* app deleted and reinstalled */
        b2 = calloc(1, sizeof *b2);
        ui_init(b2, &L, &p3);
        recap_init(b2, "/tmp/rc1", "/tmp/rc2", fake_clock);
        CHECK(b2->rc.now.n == 1 && b2->rc.nyears == 2, "survives reinstalling the app");
        b2->rc.sel = 1;
        recap_start(b2, T);
        while (ui_work(b2, 0)) {}
        CHECK(b2->rc.work.year == 2026 && b2->rc.work.plays == 7, "last year's story still plays");
        { FILE *f = fopen("/tmp/rc2/recap-2027.dat", "r+b"); fputc(9, f); fclose(f); }
        memset(b2, 0, sizeof *b2);
        ui_init(b2, &L, &p3);
        recap_init(b2, "/tmp/rc1", "/tmp/rc2", fake_clock);
        CHECK(b2->rc.now.n == 0 && b2->rc.now.year == 2027, "damaged file is ignored");
        free(b2); free(b); lib_free(&L);
    }
    /* --- colours from covers --- */
    {
        static uint32_t im[ART_SIZE * ART_SIZE];
        Mood m;
        int i, n = ART_SIZE * ART_SIZE;
        for (i = 0; i < n; i++) im[i] = i % ART_SIZE < 150 ? 0x080606 : 0xd01810;
        m = lib_mood(im, ART_SIZE);
        CHECK((m.hue < 20 || m.hue > 340) && m.sat > 0.9f, "red and black cover: red");
        for (i = 0; i < n; i++) im[i] = i % ART_SIZE < 200 ? 0x1038b0 : 0xf0c020;
        m = lib_mood(im, ART_SIZE);
        CHECK(m.hue > 30 && m.hue < 240 && fabsf(m.hue - m.hue2) > 100, "blue and yellow cover: both");
        for (i = 0; i < n; i++) im[i] = (uint32_t)(i % 256) * 0x010101;
        m = lib_mood(im, ART_SIZE);
        CHECK(m.sat < 0.05f, "black and white cover: no invented colour");
    }
    { /* fullest possible info panel, at both sizes */
        static Library L;
        static Player p3;
        App *b = calloc(1, sizeof *b);
        Track *t;
        lib_init(&L);
        t = L.t = calloc(1, sizeof(Track));
        L.nt = 1;
        strcpy(t->path, "/m/You.flac"); t->root_len = 2; t->rate = 176400; t->bits = 24; t->channels = 2; t->dur_ms = 213000;
        strcpy(t->title, "You (feat. Travis Scott)"); strcpy(t->artist, "Don Toliver; Travis Scott"); strcpy(t->album, "Life of a DON");
        strcpy(t->albumartist, "Don Toliver"); strcpy(t->genre, "Hip-Hop"); strcpy(t->date, "2021"); t->year = 2021; t->track = 14; t->disc = 1;
        lib_finish(&L);
        player_init(&p3);
        ui_init(b, &L, &p3);
        b->cat = CAT_SONGS; b->st[0] = b->base[CAT_SONGS];
        b->playing = 0; b->q_hi = 1; p3.dur_ms = 213000; p3.pos_ms = 30000;
        shot(b, "/tmp/panel1080.ppm", 1000, 1920, 1080);
        shot(b, "/tmp/panel720.ppm", 1000, 1280, 720);
        free(b);
        lib_free(&L);
    }
    /* --- remembered library --- */
    {
        App *b = calloc(1, sizeof *b);
        static Library l2;
        static Player p2;
        int n;
        system("rm -rf /tmp/fd_db /tmp/fd_m2; cp -rp /tmp/music /tmp/fd_m2");
        for (n = 0; n < 4; n++) {
            int i, first = -1;
            memset(b, 0, sizeof *b);
            player_init(&p2);
            lib_init(&l2);
            ui_init(b, &l2, &p2);
            b->usb_prefix = "/tmp/usbtest/dev_usb";
            strcpy(b->db_path, "/tmp/fd_db");
            ui_add_root(b, "/tmp/fd_m2");
            if (n == 2) system("cp -p /tmp/fd_m2/Sade/*.flac /tmp/fd_m2/copy.flac; rm -rf /tmp/fd_m2/LilNasX");
            if (n == 3) { FILE *f = fopen("/tmp/fd_db", "r+b"); fseek(f, 5, SEEK_SET); fputc(77, f); fclose(f); }
            ui_rescan(b);
            for (i = 0; i < 6; i++) {
                int did = ui_work(b, 0);
                ui_update(b, 0, i);
                if (first < 0 && did) first = l2.nt;
            }
            CHECK(!b->scan_busy && l2.nt == 14, n == 0 ? "first launch reads everything" : n == 1 ? "second launch: same library" :
                  n == 2 ? "one song added, one removed: noticed" : "damaged library file is ignored");
            if (n == 1) CHECK(first == 14 && b->lib_gen == 1, "remembered library shows at once, unchanged check doesn't disturb");
            if (n == 2) CHECK(b->lib_gen == 2 && find_title(&l2, "Old Town Road (feat. Billy Ray Cyrus) [Remix]") < 0, "removed song is gone");
            lib_free(&l2);
        }
        free(b);
    }
    /* --- spectrum: each tone lights the right bar --- */
    {
        static const struct { const char *title; float hz; } tone[] = {{"Stereo 60Hz", 60}, {"Pass 18k at 44.1", 18000}, {"Tone 1k", 1000}};
        int j, b, seen = 0;
        for (j = 0; j < lib.nt; j++) {
            const char *f = strrchr(lib.t[j].path, '/') + 1;
            float hz = !strcmp(f, "st_60.flac") ? 60 : !strcmp(f, "t44_1k.flac") ? 1000 : 0;
            int want, best = 0;
            if (!hz) continue;
            want = (int)(logf(hz / 40.0f) / logf(400.0f) * SPEC_BANDS);
            ui_play(a, j, j, j + 1);
            run(a, 0, 25);
            for (b = 0; b < SPEC_BANDS; b++) if (a->bars[b] > a->bars[best]) best = b;
            printf("      %.0f Hz -> bar %d (expected %d), height %.2f\n", hz, best, want, a->bars[best]);
            CHECK(abs(best - want) <= 1 && a->bars[best] > 0.7f, "tone lights the matching bar");
            CHECK(a->bars[(best + 10) % SPEC_BANDS] < 0.2f, "...and not the others");
            seen++;
        }
        CHECK(seen == 2, "both tones tested");
        pl.paused = 1;
        run(a, 0, 40);
        for (b = 0, j = 0; b < SPEC_BANDS; b++) j += a->bars[b] > 0.01f;
        CHECK(j == 0, "bars settle when paused");
        pl.paused = 0;
        (void)tone;
    }
    /* --- background scan, USB drive appearing, playback kept --- */
    {
        int n0, d0;
        system("rm -rf /tmp/usbtest; mkdir -p /tmp/usbtest");
        ui_add_root(a, root);
        ui_add_root(a, "/tmp/usbtest/dev_usb000/Music");
        CHECK(a->nroots == 1, "USB folders in config are ignored (whole drive is scanned)");
        ui_rescan(a);
        run(a, 0, 2);
        CHECK(lib.nt == 14 && !a->scan_busy, "background rescan");
        ui_play(a, find_title(&lib, "Like a Tattoo"), 0, lib.nt);
        run(a, 0, 5);
        n0 = lib.nt;
        system("mkdir -p '/tmp/usbtest/dev_usb006/My Stuff/x' && cp /tmp/music/LilNasX/*.flac '/tmp/usbtest/dev_usb006/My Stuff/x/A.FLAC'");
        ui_work(a, 10000000);
        run(a, 0, 3);
        CHECK(lib.nt == n0 + 1 && a->usb_found == 1, "drive plugged in at any port, any folder: found by itself");
        CHECK(a->playing >= 0 && !strcmp(lib.t[a->playing].title, "Like a Tattoo") && pl.loaded, "playback survives the rescan");
        system("rm -rf /tmp/usbtest/dev_usb006");
        ui_work(a, 20000000);
        run(a, 0, 3);
        CHECK(lib.nt == n0, "removed drive disappears from the library");
        /* a playing track must not cause redraws of the still layer */
        {
            Canvas c = {0};
            c.w = c.stride = 1280; c.h = 720;
            c.px = memalign(128, 1280 * 720 * 4);
            run(a, 0, 100);
            ui_draw(a, &c, T); /* asks for the cover in this size */
            run(a, 0, 3);
            ui_draw(a, &c, T);
            d0 = a->layer_draws;
            for (i = 0; i < 30; i++) { run(a, 0, 1); ui_draw(a, &c, T); }
            CHECK(a->layer_draws == d0, "still layer is reused while music plays");
            free(c.px);
        }
    }
    /* --- queue --- */
    {
        int alb = 0, s0, s1;
        a->usb_prefix = "/nonexistent";
#define FULL_SCAN() do { a->nroots = 0; ui_add_root(a, root); a->cache_ix = NULL; a->cache.nt = 0; a->scan_busy = 0; ui_rescan(a); for (i = 0; i < 200; i++) run(a, 0, 1); } while (0)
        FULL_SCAN();
        for (i = 0; i < lib.nal; i++) if (lib.al[i].count >= 3) alb = i;
        s0 = lib.al[alb].start;
        s1 = find_title(&lib, "Like a Tattoo");
        a->nav = a->opt = 0; a->shuffle = a->repeat = 0; a->nuq = 0;
        ui_go(a, CAT_SONGS);
        ui_play(a, s0, s0, s0 + lib.al[alb].count);
        a->depth = 0; a->st[0].sel = s1;
        run(a, B_R3, 2);
        CHECK(a->nuq == 1 && a->playing == s0, "R3 adds a song without interrupting");
        run(a, B_TRI, 1); run(a, B_RIGHT, 2);
        CHECK(a->playing == s1 && !a->nuq && a->uq_now, "it plays next");
        FULL_SCAN();
        CHECK(a->playing == s1 && a->q_pos == s0, "a rescan keeps the place in the list");
        run(a, B_RIGHT, 2);
        CHECK(a->playing == s0 + 1 && !a->uq_now, "then the album goes on where it was");
        run(a, B_CIRCLE, 1);
        ui_go(a, CAT_ALBUMS);
        a->st[0].sel = alb;
        run(a, B_R3, 1);
        CHECK(a->nuq == lib.al[alb].count, "R3 on a cover adds the album");
        run(a, B_TRI, 1); run(a, B_R3, 20);
        CHECK(a->opt && a->panel, "R3 on Now Playing opens the queue");
        shot(a, "/tmp/queue.ppm", T, 1920, 1080);
        run(a, B_SQUARE, 1);
        CHECK(a->nuq == lib.al[alb].count - 1, "Square removes");
        run(a, B_DOWN, 1);
        i = a->uq[1];
        run(a, B_CROSS, 1);
        CHECK(a->playing == i && a->nuq == lib.al[alb].count - 2, "Cross plays it now");
        run(a, B_CIRCLE, 20);
        a->nuq = 0;
        run(a, B_LEFT, 1); pl.pos_ms = 0;
        if (a->uq_now) run(a, B_LEFT, 1);
        CHECK(a->playing == s0 + 1, "Previous returns to the list");
    }
    lib_free(&lib);
    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
