/* FlacDeck - native PS3 FLAC player with an XMB-style library browser (PSL1GHT).
 *
 * All PS3-specific code is in this file. See README and BUILD_AND_DEBUG.
 */
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#include <audio/audio.h>
#include <io/pad.h>
#include <ppu-types.h>
#include <rsx/rsx.h>
#include <sys/process.h>
#include <sys/sem.h>
#include <sys/thread.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>

#include "gfx.h"
#include "lib.h"
#include "player.h"
#include "sock.h"
#include "ui.h"

#define CB_SIZE 0x100000
#define HOST_SIZE (32 * 1024 * 1024)
#define APP_DIR "/dev_hdd0/game/FLAC00001/USRDIR"
#define CONFIG_PATH APP_DIR "/config.txt"

/* Main thread: normal priority, 1 MB stack (tag reading and JPEG decoding run
 * here and need far more than a minimal default stack). */
SYS_PROCESS_PARAM(1001, 0x100000);

/* Boot log. Written to every location that accepts it, started fresh on each
 * launch, so at least one copy should be readable over FTP or on the USB stick. */
static const char *log_paths[] = {APP_DIR "/flacdeck.log", "/dev_hdd0/tmp/flacdeck.log", "/dev_usb000/flacdeck.log"};

static void dbg(const char *fmt, ...)
{
    static int started = 0;
    static volatile int busy = 0;
    char line[320];
    unsigned i;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    while (__sync_lock_test_and_set(&busy, 1)) usleep(500); /* two threads log */
    for (i = 0; i < sizeof log_paths / sizeof log_paths[0]; i++) {
        FILE *f = fopen(log_paths[i], started ? "a" : "w");
        if (!f) continue;
        fprintf(f, "%s\n", line);
        fclose(f);
    }
    started = 1;
    __sync_lock_release(&busy);
}


typedef struct {
    int width, height;
    uint32_t *ptr;
    uint32_t offset;
} Buffer;

static gcmContextData *ctx;
static videoResolution vres;
static Buffer bufs[2];
static Buffer frames[2];
static int use_rsx = 1, interlaced = 0, want_720 = 0, keep_1080 = 0, system_mode = 0;
static int cur = 0, first_flip = 1;
static volatile int running = 1;
static Player player;
static Library lib;
static App app;

/* ------------------------------------------------------------ system */
static void sysutil_cb(u64 status, u64 param, void *user)
{
    (void)param;
    (void)user;
    if (status == SYSUTIL_EXIT_GAME) running = 0;
    if (status == SYSUTIL_MENU_OPEN) app.hold = 1; /* the PS button menu loads from the same disk */
    if (status == SYSUTIL_MENU_CLOSE) app.hold = 0;
}

static int64_t now_us(void)
{
    static int64_t start = 0;
    struct timeval tv;
    int64_t t;
    gettimeofday(&tv, NULL);
    t = (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
    if (!start) start = t;
    return t - start;
}

/* milliseconds since launch */
static int64_t now_ms(void) { return now_us() / 1000; }

/* ------------------------------------------------------------- video
 * The CPU composes frames in main memory that the RSX can read; the RSX copies
 * (and, if needed, scales) them to the display buffer by itself. Two frame
 * buffers on each side, so nobody waits for anybody inside a frame. */
#define LABEL_INDEX 255

static void wait_flip(void)
{
    int guard = 0;
    while (gcmGetFlipStatus() != 0 && guard++ < 2500) usleep(200); /* give up after ~0.5 s */
    gcmResetFlipStatus();
}

static void flip(int id)
{
    if (gcmSetFlip(ctx, id) == 0) {
        rsxFlushBuffer(ctx);
        gcmSetWaitFlip(ctx);
        first_flip = 0;
    }
}

/* Waits until the RSX has executed everything queued so far. */
static int rsx_idle(void)
{
    static u32 val = 0x1000;
    int guard = 0;
    volatile u32 *label = (volatile u32 *)gcmGetLabelAddress(LABEL_INDEX);
    rsxSetWriteBackendLabel(ctx, LABEL_INDEX, ++val);
    rsxFlushBuffer(ctx);
    while (*label != val && guard++ < 5000) usleep(100);
    return *label == val;
}

static void rsx_blit(const Buffer *src, const Buffer *dst)
{
    gcmTransferScale sc;
    gcmTransferSurface sf;
    int same = src->width == dst->width && src->height == dst->height;
    memset(&sc, 0, sizeof sc);
    memset(&sf, 0, sizeof sf);
    sc.conversion = GCM_TRANSFER_CONVERSION_TRUNCATE;
    sc.format = GCM_TRANSFER_SCALE_FORMAT_A8R8G8B8;
    sc.operation = GCM_TRANSFER_OPERATION_SRCCOPY;
    sc.clipW = sc.outW = dst->width;
    sc.clipH = sc.outH = dst->height;
    sc.ratioX = (src->width << 20) / dst->width; /* 12.20 fixed point, source step per output pixel */
    sc.ratioY = (src->height << 20) / dst->height;
    sc.inW = src->width;
    sc.inH = src->height;
    sc.pitch = src->width * 4;
    sc.origin = GCM_TRANSFER_ORIGIN_CORNER;
    sc.interp = same ? GCM_TRANSFER_INTERPOLATOR_NEAREST : GCM_TRANSFER_INTERPOLATOR_LINEAR;
    sc.offset = src->offset;
    sf.format = GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8;
    sf.pitch = dst->width * 4;
    sf.offset = dst->offset;
    rsxSetTransferScaleMode(ctx, GCM_TRANSFER_MAIN_TO_LOCAL, GCM_TRANSFER_SURFACE);
    rsxSetTransferScaleSurface(ctx, &sc, &sf);
}

/* Fallback if the RSX copy doesn't work: plain aligned 64-bit writes. */
static void cpu_blit(const Buffer *src, const Buffer *dst)
{
    volatile u64 *d = (volatile u64 *)dst->ptr;
    const u64 *s = (const u64 *)src->ptr;
    size_t n = (size_t)src->width * src->height / 2, i;
    for (i = 0; i < n; i++) d[i] = s[i];
}

static void frame_size(int w, int h)
{
    int i;
    for (i = 0; i < 2; i++) {
        frames[i].width = w;
        frames[i].height = h;
    }
}

/* Sends frames[cur] to the screen and moves on to the other pair. */
static void present(void)
{
    if (!first_flip) wait_flip(); /* sleeps until the last frame is on screen */
    __asm__ __volatile__("sync");
    if (use_rsx) rsx_blit(&frames[cur], &bufs[cur]);
    else cpu_blit(&frames[cur], &bufs[cur]);
    flip(cur);
    cur ^= 1;
}

/* Copies a test pattern through the RSX and reads it back, so a copy that
 * doesn't work here shows up in the log instead of as a black screen. */
static int rsx_blit_works(void)
{
    static const int px[4][2] = {{0, 0}, {333, 77}, {640, 400}, {719, 479}};
    int w = frames[0].width, h = frames[0].height, x, y, i, ok = 1;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) frames[0].ptr[y * w + x] = 0xff000000u | (uint32_t)(y << 12) | (uint32_t)x;
    __asm__ __volatile__("sync");
    rsx_blit(&frames[0], &bufs[1]);
    if (!rsx_idle()) {
        dbg("rsx copy: timed out");
        return 0;
    }
    for (i = 0; i < 4; i++) {
        uint32_t want = (uint32_t)(px[i][1] << 12) | (uint32_t)px[i][0];
        uint32_t got = ((volatile uint32_t *)bufs[1].ptr)[px[i][1] * w + px[i][0]] & 0xffffff;
        if (got != want) {
            dbg("rsx copy: pixel %d,%d is %06x, wanted %06x", px[i][0], px[i][1], (unsigned)got, (unsigned)want);
            ok = 0;
        }
    }
    return ok;
}

static int make_buffer(Buffer *b, int w, int h, int id)
{
    s32 r;
    b->ptr = (uint32_t *)rsxMemalign(64, w * h * 4);
    if (!b->ptr) { dbg("rsxMemalign %d failed", id); return 0; }
    if ((r = rsxAddressToOffset(b->ptr, &b->offset)) != 0) { dbg("rsxAddressToOffset %08x", (unsigned)r); return 0; }
    if ((r = gcmSetDisplayBuffer(id, b->offset, w * 4, w, h)) != 0) { dbg("gcmSetDisplayBuffer %08x", (unsigned)r); return 0; }
    b->width = w;
    b->height = h;
    return 1;
}

/* Shown next to the track count, so softness can be told apart from scaling. */
static void show_mode(void)
{
    if (frames[0].height != vres.height)
        snprintf(app.mode_text, sizeof app.mode_text, "%dp scaled to %d%s", frames[0].height, vres.height, interlaced ? "i" : "p");
    else snprintf(app.mode_text, sizeof app.mode_text, "%d%s", vres.height, interlaced ? "i" : "p");
}

static int init_screen(void)
{
    u8 *host = memalign(1024 * 1024, HOST_SIZE);
    videoState st;
    videoConfiguration cfg;
    s32 r;
    int i, mode;

    if (!host) { dbg("host memory: out of memory"); return 0; }
    rsxInit(&ctx, CB_SIZE, HOST_SIZE, host);
    if (!ctx) { dbg("rsxInit failed"); return 0; }
    if ((r = videoGetState(0, 0, &st)) != 0) { dbg("videoGetState %08x", (unsigned)r); return 0; }
    if ((r = videoGetResolution(st.displayMode.resolution, &vres)) != 0) { dbg("videoGetResolution %08x", (unsigned)r); return 0; }
    dbg("display: state %d, mode %d, %dx%d", st.state, st.displayMode.resolution, vres.width, vres.height);
    mode = st.displayMode.resolution;
    /* The console may be set to 720p; ask for real 1080p if the screen takes it. */
    if (!system_mode && !want_720 && mode != VIDEO_RESOLUTION_1080 &&
        videoGetResolutionAvailability(0, VIDEO_RESOLUTION_1080, VIDEO_ASPECT_AUTO, 0) == 1)
        mode = VIDEO_RESOLUTION_1080;
    for (;;) {
        videoGetResolution(mode, &vres);
        memset(&cfg, 0, sizeof cfg);
        cfg.resolution = mode;
        cfg.format = VIDEO_BUFFER_FORMAT_XRGB;
        cfg.pitch = vres.width * sizeof(u32);
        cfg.aspect = mode == st.displayMode.resolution ? st.displayMode.aspect : VIDEO_ASPECT_AUTO;
        r = videoConfigure(0, &cfg, NULL, 0);
        if (!r) break;
        dbg("videoConfigure mode %d: %08x", mode, (unsigned)r);
        if (mode == st.displayMode.resolution) return 0;
        mode = st.displayMode.resolution; /* back to what the console was using */
    }
    if (mode != st.displayMode.resolution) dbg("switched output to %dx%d", vres.width, vres.height);
    for (i = 0; i < 300 && videoGetState(0, 0, &st) == 0 && st.state == VIDEO_STATE_BUSY; i++) usleep(10000);
    interlaced = videoGetState(0, 0, &st) == 0 && st.displayMode.scanMode == VIDEO_SCANMODE_INTERLACE;
    dbg("output: %dx%d%s", vres.width, vres.height, interlaced ? " interlaced" : "");
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    if (!make_buffer(&bufs[0], vres.width, vres.height, 0) || !make_buffer(&bufs[1], vres.width, vres.height, 1)) return 0;
    gcmResetFlipStatus();

    /* frames live in the block rsxInit mapped for the RSX, after its command buffer */
    for (i = 0; i < 2; i++) {
        frames[i].ptr = (uint32_t *)(host + (2 + 10 * i) * 1024 * 1024);
        if ((r = rsxAddressToOffset(frames[i].ptr, &frames[i].offset)) != 0) {
            dbg("frame offset %08x", (unsigned)r);
            use_rsx = 0;
        }
    }
    frame_size(vres.width, vres.height);
    if (use_rsx) use_rsx = rsx_blit_works();
    dbg("frames sent by: %s", use_rsx ? "RSX" : "CPU (slower)");
    return 1;
}

/* ------------------------------------------------------------- input */
static unsigned read_buttons(void)
{
    static padData held[MAX_PADS]; /* the pad only reports data when something changes */
    padInfo info;
    unsigned b = 0;
    int i;
    memset(&info, 0, sizeof info);
    ioPadGetInfo(&info);
    for (i = 0; i < MAX_PADS; i++) {
        padData d;
        if (!info.status[i]) {
            memset(&held[i], 0, sizeof held[i]);
            continue;
        }
        memset(&d, 0, sizeof d);
        if (ioPadGetData(i, &d) == 0 && d.len > 0) held[i] = d;
        d = held[i];
        if (d.BTN_UP) b |= B_UP;
        if (d.BTN_DOWN) b |= B_DOWN;
        if (d.BTN_LEFT) b |= B_LEFT;
        if (d.BTN_RIGHT) b |= B_RIGHT;
        if (d.BTN_CROSS) b |= B_CROSS;
        if (d.BTN_CIRCLE) b |= B_CIRCLE;
        if (d.BTN_SQUARE) b |= B_SQUARE;
        if (d.BTN_TRIANGLE) b |= B_TRI;
        if (d.BTN_L1) b |= B_L1;
        if (d.BTN_R1) b |= B_R1;
        if (d.BTN_L2) b |= B_L2;
        if (d.BTN_R2) b |= B_R2;
        if (d.BTN_START) b |= B_START;
        if (d.BTN_SELECT) b |= B_SELECT;
        if (d.BTN_L3) b |= B_L3;
        if (d.BTN_R3) b |= B_R3;
    }
    return b;
}

/* ------------------------------------------------------------- audio
 * A dedicated thread keeps the audio port fed, so decoding never stalls when
 * the UI is busy. The port is 2-channel for stereo and 8-channel for 5.1/7.1
 * (in 5.1 mode the last two slots stay silent). The PS3's own Sound Settings
 * decide what leaves the console: HDMI LPCM 5.1/7.1, or Dolby Digital / DTS
 * 5.1 re-encoded by the system for optical. PARAM.SFO declares support for all.
 */
#define AUDIO_BLOCKS AUDIO_BLOCK_32 /* ~170 ms of buffering */

static sys_ppu_thread_t audio_tid;
static volatile int audio_run = 0;
static volatile int skip_us = 0, skip_n = 0; /* how long the last open/seek took, for the log */

static int mode_channels(int mode) { return mode == 0 ? 2 : (mode == 1 ? 6 : 8); }

static void audio_thread(void *arg)
{
    audioPortParam params;
    audioPortConfig config;
    static PlayerVis vis[AUDIO_BLOCKS]; /* one per audio block, shown when it plays */
    u32 port = 0, wr = 0, shown = 0;
    int port_open = 0, port_ch = 2, mode = -1;
    float *base = NULL;
    float tmp[8 * AUDIO_BLOCK_SAMPLES] __attribute__((aligned(16)));
    (void)arg;

    if (audioInit() != 0) sysThreadExit(1);

    while (audio_run) {
        int want = player.mode_req;
        if (want != mode) { /* (re)open the port for the requested layout */
            size_t n;
            if (port_open) {
                audioPortStop(port);
                audioPortClose(port);
                port_open = 0;
            }
            port_ch = want == 0 ? 2 : 8;
            params.numChannels = port_ch == 2 ? AUDIO_PORT_2CH : AUDIO_PORT_8CH;
            params.numBlocks = AUDIO_BLOCKS;
            params.attrib = 0;
            params.level = 1.0f;
            if (audioPortOpen(&params, &port) == 0 && audioGetPortConfig(port, &config) == 0) {
                base = (float *)(u64)config.audioDataStart;
                for (n = 0; n < (size_t)AUDIO_BLOCKS * port_ch * AUDIO_BLOCK_SAMPLES; n++) base[n] = 0.0f;
                audioPortStart(port);
                wr = shown = 0;
                memset(vis, 0, sizeof vis);
                port_open = 1;
                player.out_ch = mode_channels(want);
                player.mode_cur = want;
                mode = want;
            } else {
                player.mode_req = mode >= 0 ? mode : 0; /* fall back to what worked */
                if (mode < 0 && want == 0) sysThreadExit(2);
                if (mode < 0) mode = -1;
                usleep(50000);
            }
        }
        if (!port_open) {
            usleep(20000);
            continue;
        }
        {
            u32 rd = (u32)(*(volatile u64 *)(u64)config.readIndex);
            int did = 0, burst = 0;
            while (shown != rd) {
                shown = (shown + 1) % AUDIO_BLOCKS;
                player_publish(&player, &vis[shown]);
            }
            if (player_pending(&player)) { /* new song or seek: drop what is still queued, so it is heard at once */
                int64_t t = now_us();
                u32 b, k;
                for (k = 2; k < AUDIO_BLOCKS - 1; k++) {
                    b = (rd + k) % AUDIO_BLOCKS;
                    memset(&vis[b], 0, sizeof vis[b]);
                    memset(base + (size_t)b * port_ch * AUDIO_BLOCK_SAMPLES, 0, sizeof(float) * port_ch * AUDIO_BLOCK_SAMPLES);
                }
                player_service(&player);
                rd = (u32)(*(volatile u64 *)(u64)config.readIndex);
                wr = (rd + 2) % AUDIO_BLOCKS;
                skip_us = (int)(now_us() - t);
                skip_n++;
            }
            while (((wr + 1) % AUDIO_BLOCKS) != rd) {
                float *blk = base + (size_t)wr * port_ch * AUDIO_BLOCK_SAMPLES;
                int oc = player.out_ch, f, c;
                player_render(&player, tmp, AUDIO_BLOCK_SAMPLES);
                for (f = 0; f < AUDIO_BLOCK_SAMPLES; f++)
                    for (c = 0; c < port_ch; c++) blk[f * port_ch + c] = c < oc ? tmp[f * oc + c] : 0.0f;
                vis[wr] = player.vis;
                wr = (wr + 1) % AUDIO_BLOCKS;
                did = 1;
                if (player.req_open || player.mode_req != mode) break;
                if (++burst >= 4) break; /* never hog the CPU while catching up */
            }
            usleep(did ? 300 : 2000);
        }
    }
    if (port_open) {
        audioPortStop(port);
        audioPortClose(port);
    }
    audioQuit();
    sysThreadExit(0);
}

/* ------------------------------------------------------------ config */
static void read_config(void)
{
    FILE *f = fopen(CONFIG_PATH, "r");
    if (f) {
        char line[200];
        while (fgets(line, sizeof line, f)) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = 0;
            if (!strncmp(line, "music=", 6) && line[6]) {
                ui_add_root(&app, line + 6);
            } else if (!strncmp(line, "audio=", 6)) {
                if (!strcmp(line + 6, "5.1")) player.mode_req = 1;
                else if (!strcmp(line + 6, "7.1")) player.mode_req = 2;
                else player.mode_req = 0;
            } else if (!strncmp(line, "upmix=", 6)) {
                player.upmix = strcmp(line + 6, "off") != 0;
            } else if (!strcmp(line, "waves=half")) {
                app.react = 1;
            } else if (!strcmp(line, "waves=off")) {
                app.react = 0;
            } else if (!strcmp(line, "video=720")) {
                want_720 = 1;
            } else if (!strcmp(line, "video=1080")) {
                keep_1080 = 1;
            } else if (!strcmp(line, "video=system")) {
                system_mode = 1;
            } else if (!strcmp(line, "video=cpu")) {
                use_rsx = 0;
            }
        }
        fclose(f);
    }
    ui_settings(&app, APP_DIR "/settings.txt"); /* what was chosen in the app wins */
    snprintf(app.db_path, sizeof app.db_path, "%s", APP_DIR "/library.db");
    if (app.nroots == 0) ui_add_root(&app, "/dev_hdd0/music");
}

/* ---------------------------------------------------------------- worker
 * Low-priority thread for everything slow: scanning drives, reading tags,
 * decoding covers, writing the log. The UI thread never touches a file. */
static volatile int worker_run = 0;
static volatile int perf_n = 0;
static char perf_line[224];

static void log_line(const char *m) { dbg("%s", m); }

static void worker_thread(void *arg)
{
    int seen = 0, skips = 0;
    (void)arg;
    while (worker_run) {
        if (perf_n != seen) {
            seen = perf_n;
            __sync_synchronize();
            dbg("%s", perf_line);
        }
        if (skip_n != skips && skips < 60) {
            skips = skip_n;
            dbg("song start or seek took %d ms", skip_us / 1000);
        }
        if (!ui_work(&app, now_ms())) usleep(20000);
    }
    sysThreadExit(0);
}

/* Covers, lyrics and the recap: apart from the scan, which can take a while. */
static void pics_thread(void *arg)
{
    int64_t from = 0;
    int n = 0;
    (void)arg;
    while (worker_run) {
        int made = app.th.made;
        if (app.hold) {
            usleep(50000);
            continue;
        }
        if (ui_pics(&app)) {
            if (app.th.made != made) {
                usleep(15000); /* leave the disk to others in between */
                if (!n) from = now_ms();
                if (++n % 50 == 0) dbg("%d covers made, %d ms each", n, (int)((now_ms() - from) / n));
            }
        } else usleep(10000);
    }
    sysThreadExit(0);
}

/* Lyrics: may wait for the internet for a few seconds. */
static volatile int net_running = 0;
static void net_thread(void *arg)
{
    (void)arg;
    while (worker_run) if (!ui_net(&app)) usleep(50000);
    net_running = 0;
    sysThreadExit(0);
}

/* ------------------------------------------------------------ drawing pair
 * The PS3's CPU runs two threads at once; frames are composed on both. */
static sys_sem_t pair_go, pair_done;
static void (*pair_fn)(void *);
static void *pair_arg;
static volatile int pair_run = 0;

static void pair_thread(void *arg)
{
    (void)arg;
    for (;;) {
        sysSemWait(pair_go, 0);
        if (!pair_run) break;
        pair_fn(pair_arg);
        __sync_synchronize();
        sysSemPost(pair_done, 1);
    }
    sysThreadExit(0);
}

static void run_pair(void (*fn)(void *), void *arg)
{
    pair_fn = fn;
    pair_arg = arg;
    __sync_synchronize();
    sysSemPost(pair_go, 1);
    fn(arg);
    sysSemWait(pair_done, 0);
}

static int start_pair(sys_ppu_thread_t *tid)
{
    sys_sem_attr_t at;
    s32 r;
    memset(&at, 0, sizeof at);
    at.attr_protocol = SYS_SEM_ATTR_PROTOCOL;
    at.attr_pshared = SYS_SEM_ATTR_PSHARED;
    if ((r = sysSemCreate(&pair_go, &at, 0, 1)) != 0 || (r = sysSemCreate(&pair_done, &at, 0, 1)) != 0) {
        dbg("semaphore: %08x", (unsigned)r);
        return 0;
    }
    pair_run = 1;
    if ((r = sysThreadCreate(tid, pair_thread, NULL, 1001, 64 * 1024, THREAD_JOINABLE, "flacdeck_draw")) != 0) {
        dbg("drawing thread: %08x", (unsigned)r);
        pair_run = 0;
        return 0;
    }
    gfx_run2 = run_pair;
    return 1;
}

/* D-pad repeats while held (L1/R1 too, to scrub through a song or page through
 * lists); everything else fires once per press. */
static unsigned key_repeat(unsigned held, unsigned prev, int64_t t)
{
    static int64_t next = 0;
    const unsigned REP = B_UP | B_DOWN | B_LEFT | B_RIGHT | B_L1 | B_R1;
    unsigned dir = held & REP, out = held & ~prev;
    if (dir && dir == (prev & REP)) {
        if (t >= next) {
            next = t + (dir & (B_L1 | B_R1) ? 150 : 70);
            return out | (ui_sideways(&app) ? dir : dir & ~(B_LEFT | B_RIGHT)); /* would race through tracks */
        }
    } else {
        next = t + 380;
    }
    return out;
}

/* The console's date and time in its own time zone. */
static void local_clock(struct tm *out)
{
    static s32 zone = 0, summer = 0, asked = 0;
    struct timeval tv;
    time_t t;
    struct tm *g;
    if (!asked) { /* both in minutes */
        asked = 1;
        if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_TIMEZONE, &zone)) zone = 0;
        if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_SUMMERTIME, &summer)) summer = 0;
    }
    gettimeofday(&tv, NULL);
    t = (time_t)tv.tv_sec + zone * 60 + (summer == 1 ? 3600 : summer * 60);
    g = gmtime(&t);
    if (g) *out = *g;
}

/* Whatever a part of the shutdown may be waiting for, the XMB comes back. */
extern void sysProcessExit(int status);
static void watchdog(void *arg)
{
    (void)arg;
    usleep(6000000);
    dbg("shutdown took too long");
    sysProcessExit(0);
}

/* ------------------------------------------------------------------ main */
int main(void)
{
    sys_ppu_thread_t worker_tid, pair_tid, pics_tid, net_tid;
    unsigned prev = 0;
    int n = 0, reports = 0, worst = 0, slow = 0, r;
    int64_t sum = 0, period = 0;

    dbg("FlacDeck start (build 14)");
    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutil_cb, NULL);
    ioPadInit(7);
    player_init(&player);
    lib_init(&lib);
    ui_init(&app, &lib, &player);
    app.log = log_line;
    read_config();
    snprintf(app.th.dir, sizeof app.th.dir, "%s", APP_DIR "/covers");
    mkdir(app.th.dir, 0777);
    snprintf(app.lyr_dir, sizeof app.lyr_dir, "%s", APP_DIR "/lyrics");
    mkdir(app.lyr_dir, 0777);
    app.lyr_net = 1;
    recap_init(&app, APP_DIR, "/dev_hdd0/tmp", local_clock);
    dbg("recap %d: %d songs, %d minutes", app.rc.now.year, app.rc.now.n, (int)(stats_total(&app.rc.now) / 60000));
    if (!init_screen()) {
        dbg("init_screen FAILED");
        return 1;
    }
    if (want_720 && use_rsx && vres.height > 720) frame_size(1280, 720);
    show_mode();

    dbg("drawing threads: %d", start_pair(&pair_tid) ? 2 : 1);
    ui_rescan(&app);
    worker_run = app.split = 1; /* pictures get their own thread, below */
    r = sysThreadCreate(&worker_tid, worker_thread, NULL, 2000, 512 * 1024, THREAD_JOINABLE, "flacdeck_worker");
    if (r) { dbg("worker thread: %08x", (unsigned)r); worker_run = 0; }
    if (worker_run) {
        r = sysThreadCreate(&pics_tid, pics_thread, NULL, 2001, 512 * 1024, THREAD_JOINABLE, "flacdeck_pics");
        if (r) { dbg("pictures thread: %08x", (unsigned)r); app.split = 0; }
        net_running = 1;
        r = sysThreadCreate(&net_tid, net_thread, NULL, 3000, 256 * 1024, 0, "flacdeck_net");
        if (r) { dbg("lyrics thread: %08x", (unsigned)r); net_running = 0; }
    }
    audio_run = 1;
    r = sysThreadCreate(&audio_tid, audio_thread, NULL, 800, 256 * 1024, THREAD_JOINABLE, "flacdeck_audio");
    if (r) { dbg("audio thread: %08x", (unsigned)r); audio_run = 0; }

    while (running) {
        unsigned held, pressed;
        Canvas cv;
        int64_t t0 = now_us();
        int us;

        sysUtilCheckCallback();
        held = read_buttons();
        pressed = key_repeat(held, prev, t0 / 1000);
        prev = held;
        ui_update(&app, pressed, t0 / 1000);

        cv.px = frames[cur].ptr;
        cv.w = cv.stride = frames[cur].width;
        cv.h = frames[cur].height;
        cv.cells = NULL;
        ui_draw(&app, &cv, t0 / 1000);
        us = (int)(now_us() - t0);
        present();
        if (app.hold) usleep(20000); /* leave the CPU to the PS button menu */
        if (app.want_exit) running = 0;

        /* measure the CPU work per frame; report it a few times */
        sum += us;
        if (us > worst) worst = us;
        if (++n == 120) {
            int avg = (int)(sum / n), fps10 = (int)(1200000000LL / (t0 - period + 1));
            int shrink;
            /* only a lasting problem counts: 10 seconds in a row */
            if (app.scan_busy || app.hold || app.lyr_ask || app.art_req != app.art_done || app.th.req != app.th.done) slow = 0; /* the CPU is shared with loading: says nothing */
            else slow = avg > 16000 ? slow + 1 : 0;
            shrink = use_rsx && !keep_1080 && frames[0].height > 720 && slow >= 5;
            if (period && (reports < 30 || (reports < 120 && fps10 < 560 && !app.hold) || shrink)) {
                reports++;
                snprintf(perf_line, sizeof perf_line, "page %d%s, %dx%d: %d.%d fps, frame work avg %d us, worst %d us (glow %d, compose %d, lines %d)%s", app.cat, app.lyr_on ? " with lyrics" : "", cv.w, cv.h,
                         fps10 / 10, fps10 % 10, avg, worst, gfx_us[0], gfx_us[1], gfx_us[2],
                         !shrink ? "" : gfx_light == 0 ? " -> fewer wave lines" : gfx_light == 1 ? " -> no wave lines" : " -> drawing at 720p, RSX scales");
                __sync_synchronize();
                perf_n++;
            }
            if (shrink) { /* not fast enough: simplify the waves first, resolution last */
                if (gfx_light < 2) gfx_light++;
                else {
                    frame_size(1280, 720);
                    show_mode();
                    ui_toast(&app, "Drawing at 720p to stay smooth", t0 / 1000);
                }
                slow = 0;
            }
            n = worst = 0;
            sum = 0;
            period = t0;
        }
    }

    dbg("leaving (%s)", app.want_exit ? "menu" : "system");
    app.quit = 1;
    {
        u64 ret;
        int i;
        sys_ppu_thread_t dog;
        sysThreadCreate(&dog, watchdog, NULL, 700, 64 * 1024, 0, "flacdeck_exit");
        if (audio_run) {
            audio_run = 0;
            sysThreadJoin(audio_tid, &ret);
        }
        if (pair_run) {
            gfx_run2 = NULL;
            pair_run = 0;
            sysSemPost(pair_go, 1);
            sysThreadJoin(pair_tid, &ret);
        }
        if (worker_run) {
            worker_run = 0;
            sysThreadJoin(worker_tid, &ret);
            if (app.split) sysThreadJoin(pics_tid, &ret);
        }
        recap_flush(&app);
        dbg("saved");
        for (i = 0; net_running && i < 100; i++) usleep(10000);
        if (!net_running) sock_shutdown();
        else { /* still looking up a name: nothing left to save, so just go */
            dbg("exit without waiting for the network");
            sysProcessExit(0);
        }
    }
    dbg("exit");
    if (!first_flip) wait_flip();
    rsx_idle();
    rsxFinish(ctx, 1);
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
    ioPadEnd();
    return 0;
}
