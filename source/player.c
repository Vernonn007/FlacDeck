#include "player.h"

#include <malloc.h>
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <stdlib.h>
#include <string.h>

#include "dr_flac.h"
#ifdef __ALTIVEC__
#include <altivec.h>
#endif

#define RS_PHASES 256
#define KAISER_BETA 9.0 /* ~90 dB stopband */
#define MAX_TAPS 512
#define SQRT_HALF 0.70710678f

/* ----------------------------------------------------------- filter table */
static double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0, q = x * x / 4.0;
    int k;
    for (k = 1; k < 60; k++) {
        term *= q / ((double)k * k);
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

static double sinc(double x)
{
    if (fabs(x) < 1e-9) return 1.0;
    return sin(M_PI * x) / (M_PI * x);
}

/* Polyphase kernel table for src_rate -> OUT_RATE. Cutoff sits at the lower
 * rate's Nyquist; with the Kaiser transition band that keeps everything below
 * ~19.5 kHz flat and rejects what could alias into the audible band. */
static int build_table(Player *p)
{
    double r = p->ratio;
    double g = r > 1.0 ? 1.0 / r : 1.0;
    int zeros = r <= 1.0 ? 32 : (r <= 4.0 ? 16 : 12);
    double H = zeros / g;
    int half = (int)ceil(H), taps, ph, k;
    double i0b = bessel_i0(KAISER_BETA);

    if (p->table && p->table_rate == p->src_rate) return 1; /* same rate as the last song */
    p->table_rate = 0;
    if (half < 2) half = 2;
    half = (half + 1) & ~1; /* taps is a multiple of 4: whole vectors */
    taps = 2 * half;
    if (taps > MAX_TAPS) return 0;
    free(p->table);
    p->table = (float *)memalign(16, sizeof(float) * (size_t)taps * (RS_PHASES + 1));
    if (!p->table) return 0;
    p->taps = taps;
    p->half = half;

    for (ph = 0; ph <= RS_PHASES; ph++) {
        double frac = (double)ph / RS_PHASES, sum = 0.0;
        float *row = p->table + (size_t)ph * taps;
        for (k = 0; k < taps; k++) {
            double d = (double)(k - half + 1) - frac;
            double x = d / H, w = 0.0;
            if (fabs(x) < 1.0) w = bessel_i0(KAISER_BETA * sqrt(1.0 - x * x)) / i0b;
            row[k] = (float)(g * sinc(g * d) * w);
            sum += row[k];
        }
        for (k = 0; k < taps; k++) row[k] = (float)(row[k] / sum);
    }
    p->table_rate = p->src_rate;
    return 1;
}

/* ------------------------------------------------------------- lifecycle */
static void spectrum_setup(void);

void player_init(Player *p)
{
    memset(p, 0, sizeof *p);
    {
        int b;
        for (b = 0; b < SPEC_BANDS; b++) p->spec[b] = p->an_spec[b] = SPEC_SILENT;
    }
    spectrum_setup();
    p->volume = 0.8f;
    p->req_seek_ms = -1;
    p->src_end = -1;
    p->out_ch = 2;
    p->upmix = 1;
}

void player_close(Player *p)
{
    if (p->flac) drflac_close((drflac *)p->flac);
    p->flac = NULL;
    p->loaded = 0;
}

void player_request_open(Player *p, const char *path)
{
    strncpy(p->req_path, path, sizeof p->req_path - 1);
    p->req_path[sizeof p->req_path - 1] = 0;
    p->ended = 0;
    p->req_seek_ms = -1; /* a seek meant for the previous song */
    p->open_failed = 0;
    __sync_synchronize(); /* the path must be visible before the request */
    p->req_open = 1;
}

void player_request_seek(Player *p, int ms)
{
    if (ms < 0) ms = 0;
    if (p->dur_ms > 1000 && ms > p->dur_ms - 1000) ms = p->dur_ms - 1000;
    p->req_seek_ms = ms;
    p->pos_ms = ms; /* the progress bar follows at once */
}

int player_target_ms(const Player *p)
{
    int r = p->req_seek_ms;
    return r >= 0 ? r : p->pos_ms;
}

int player_pending(const Player *p) { return p->req_open || p->req_seek_ms >= 0; }

/* Positions the decoder + resampler window so output continues from source
 * frame `s`, priming `half` frames of history so a seek doesn't click. */
static void position_at(Player *p, int64_t s)
{
    drflac *f = (drflac *)p->flac;
    int64_t sp = p->bypass ? s : s - p->half;
    int c;
    p->chunk_n = p->chunk_i = 0;
    p->eof_hit = 0;
    p->src_end = -1;
    p->pos = s;
    p->rem = 0;
    if (p->bypass) {
        drflac_seek_to_pcm_frame(f, (drflac_uint64)s);
        return;
    }
    if (sp >= 0) {
        drflac_seek_to_pcm_frame(f, (drflac_uint64)sp);
        p->win_base = sp;
        p->win_n = 0;
    } else {
        drflac_seek_to_pcm_frame(f, 0);
        p->win_base = -(int64_t)p->half;
        p->win_n = p->half;
        for (c = 0; c < p->src_ch; c++) memset(p->win + (size_t)c * RS_CAP, 0, sizeof(float) * (size_t)p->half);
    }
}

void player_service(Player *p)
{
    if (p->req_open) {
        char path[256];
        drflac *f;
        p->req_open = 0; /* first, so a request made meanwhile isn't lost */
        __sync_synchronize();
        strcpy(path, p->req_path);
        player_close(p);
        f = drflac_open_file(path, NULL);
        if (!f || f->channels > MAX_CH) {
            if (f) drflac_close(f);
            p->open_failed = 1;
            p->ended = 1;
            return;
        }
        p->flac = f;
        p->src_rate = (int)f->sampleRate;
        p->src_ch = (int)f->channels;
        p->ratio = (double)p->src_rate / OUT_RATE;
        p->bypass = (p->src_rate == OUT_RATE);
        p->dur_ms = p->src_rate ? (int)(f->totalPCMFrameCount * 1000 / p->src_rate) : 0;
        if (!p->bypass) {
            free(p->win);
            p->win = (float *)malloc(sizeof(float) * (size_t)RS_CAP * (size_t)p->src_ch);
            if (!p->win || p->src_rate < 8000 || p->src_rate > 384000 || !build_table(p)) {
                p->open_failed = 1;
                p->ended = 1;
                player_close(p);
                return;
            }
        }
        p->pos_ms = 0;
        p->loaded = 1;
        position_at(p, 0);
    }
    if (p->req_seek_ms >= 0 && p->flac) {
        int ms = p->req_seek_ms;
        drflac *f = (drflac *)p->flac;
        int64_t s = (int64_t)ms * p->src_rate / 1000;
        p->req_seek_ms = -1;
        if (f->totalPCMFrameCount && s >= (int64_t)f->totalPCMFrameCount) s = (int64_t)f->totalPCMFrameCount - 1;
        if (s < 0) s = 0;
        position_at(p, s);
    } else {
        p->req_seek_ms = -1;
    }
}

/* ----------------------------------------------------------- source read */
static int refill(Player *p)
{
    if (p->chunk_i >= p->chunk_n) {
        int got = (int)drflac_read_pcm_frames_f32((drflac *)p->flac, 1024, p->chunk);
        if (got <= 0) return 0;
        p->chunk_n = got;
        p->chunk_i = 0;
    }
    return 1;
}

/* Makes sure the window holds source frame `idx`. The window is planar: one
 * run of RS_CAP floats per channel. Past the end of the file it is silence. */
static void fill_to(Player *p, int64_t idx)
{
    int sc = p->src_ch, c, i;
    while (p->win_base + p->win_n <= idx && p->win_n < RS_CAP) {
        int n = RS_CAP - p->win_n;
        if (p->src_end < 0 && refill(p)) {
            const float *src = p->chunk + (size_t)p->chunk_i * sc;
            if (n > p->chunk_n - p->chunk_i) n = p->chunk_n - p->chunk_i;
            for (c = 0; c < sc; c++) {
                float *d = p->win + (size_t)c * RS_CAP + p->win_n;
                for (i = 0; i < n; i++) d[i] = src[i * sc + c];
            }
            p->chunk_i += n;
        } else {
            if (p->src_end < 0) p->src_end = p->win_base + p->win_n;
            if (n > 256) n = 256;
            for (c = 0; c < sc; c++) memset(p->win + (size_t)c * RS_CAP + p->win_n, 0, sizeof(float) * (size_t)n);
        }
        p->win_n += n;
    }
}

/* Interpolated kernel (r0 + (r1 - r0) * t) applied to every channel. N is a
 * multiple of 4 and the table rows are 16-byte aligned. */
static void fir(const float *r0, const float *r1, float t, const float *win, int sc, int N, float *x)
{
    int k, c;
#ifdef __ALTIVEC__
    static float kern[MAX_TAPS] __attribute__((aligned(16)));
    const __vector float zero = (__vector float)vec_splat_u32(0);
    union { float f[4]; __vector float v; } u;
    u.f[0] = u.f[1] = u.f[2] = u.f[3] = t;
    for (k = 0; k < N; k += 4) {
        __vector float a = vec_ld(k * 4, r0), b = vec_ld(k * 4, r1);
        vec_st(vec_madd(vec_sub(b, a), u.v, a), k * 4, kern);
    }
    for (c = 0; c < sc; c++) {
        const float *w = win + (size_t)c * RS_CAP;
        __vector unsigned char al = vec_lvsl(0, w);
        __vector float acc0 = zero, acc1 = zero, cur = vec_ld(0, w);
        for (k = 0; k + 8 <= N; k += 8) {
            __vector float n1 = vec_ld(k * 4 + 16, w), n2 = vec_ld(k * 4 + 31, w);
            acc0 = vec_madd(vec_perm(cur, n1, al), vec_ld(k * 4, kern), acc0);
            acc1 = vec_madd(vec_perm(n1, n2, al), vec_ld(k * 4 + 16, kern), acc1);
            cur = vec_ld(k * 4 + 32, w);
        }
        if (k < N) acc0 = vec_madd(vec_perm(cur, vec_ld(k * 4 + 15, w), al), vec_ld(k * 4, kern), acc0);
        acc0 = vec_add(acc0, acc1);
        u.v = vec_add(acc0, vec_sld(acc0, acc0, 8));
        x[c] = u.f[0] + u.f[1];
    }
#else
    float kern[MAX_TAPS];
    for (k = 0; k < N; k++) kern[k] = r0[k] + (r1[k] - r0[k]) * t;
    for (c = 0; c < sc; c++) {
        const float *w = win + (size_t)c * RS_CAP;
        float s = 0;
        for (k = 0; k < N; k++) s += kern[k] * w[k];
        x[c] = s;
    }
#endif
}

/* ---------------------------------------------------------- channel maps */
static void stereo_to_out(Player *p, float l, float r, float *o)
{
    int oc = p->out_ch;
    if (oc <= 2 || !p->upmix) {
        o[0] = l;
        o[1] = r;
        return;
    }
    {
        /* Pro-Logic-style matrix: centre from the sum, surrounds from the
         * (delayed, low-passed) difference in anti-phase, LFE from the sum. */
        float m = (l + r) * 0.5f, s = (l - r) * 0.5f, d, sd, lfe;
        d = p->dly[p->dly_i];
        p->dly[p->dly_i] = s;
        p->dly_i = (p->dly_i + 1) % UPMIX_DELAY;
        p->lp_s += 0.6f * (d - p->lp_s);
        sd = p->lp_s;
        p->lp_l1 += 0.0129f * (m - p->lp_l1); /* ~100 Hz, two poles */
        p->lp_l2 += 0.0129f * (p->lp_l1 - p->lp_l2);
        lfe = p->lp_l2;
        o[0] = l * 0.85f;
        o[1] = r * 0.85f;
        o[2] = m * 0.55f;
        o[3] = lfe * 0.9f;
        o[4] = sd * 0.8f;
        o[5] = -sd * 0.8f;
        if (oc >= 8) {
            o[6] = sd * 0.6f;
            o[7] = -sd * 0.6f;
        }
    }
}

static void map_frame(Player *p, const float *x, float *o)
{
    int sc = p->src_ch, oc = p->out_ch, i;
    for (i = 0; i < oc; i++) o[i] = 0.0f;
    if (sc == 1) {
        stereo_to_out(p, x[0], x[0], o);
    } else if (sc == 2) {
        stereo_to_out(p, x[0], x[1], o);
    } else if (sc == 6) {
        if (oc >= 6) {
            for (i = 0; i < 4; i++) o[i] = x[i];
            if (oc == 6) {
                o[4] = x[4];
                o[5] = x[5];
            } else { /* 5.1 on a 7.1 port: feed both surround pairs */
                o[4] = x[4] * SQRT_HALF + 0.0f;
                o[5] = x[5] * SQRT_HALF;
                o[6] = x[4] * SQRT_HALF;
                o[7] = x[5] * SQRT_HALF;
            }
        } else { /* stereo downmix (ITU-style, LFE mixed in lightly) */
            o[0] = (x[0] + SQRT_HALF * x[2] + SQRT_HALF * x[4] + 0.3f * x[3]) * 0.55f;
            o[1] = (x[1] + SQRT_HALF * x[2] + SQRT_HALF * x[5] + 0.3f * x[3]) * 0.55f;
        }
    } else if (sc == 8) {
        if (oc == 8) {
            for (i = 0; i < 8; i++) o[i] = x[i];
        } else if (oc == 6) {
            for (i = 0; i < 4; i++) o[i] = x[i];
            o[4] = (x[4] + x[6]) * 0.6f;
            o[5] = (x[5] + x[7]) * 0.6f;
        } else {
            o[0] = (x[0] + SQRT_HALF * x[2] + 0.5f * (x[4] + x[6]) + 0.3f * x[3]) * 0.5f;
            o[1] = (x[1] + SQRT_HALF * x[2] + 0.5f * (x[5] + x[7]) + 0.3f * x[3]) * 0.5f;
        }
    } else { /* 3,4,5,7 channels: use the front pair */
        stereo_to_out(p, x[0], x[1], o);
    }
}

/* ---------------------------------------------------------------- render */
static void silent_vis(PlayerVis *v)
{
    int b;
    memset(v, 0, sizeof *v);
    for (b = 0; b < SPEC_BANDS; b++) v->spec[b] = SPEC_SILENT;
}

/* ---------------------------------------------------------------- spectrum */
static float fft_c[SPEC_N / 2], fft_s[SPEC_N / 2], fft_win[SPEC_N];
static unsigned short fft_rev[SPEC_N];
static int spec_lo[SPEC_BANDS], spec_hi[SPEC_BANDS];
static float spec_tilt[SPEC_BANDS];

static void spectrum_setup(void)
{
    int i, b, bits = 0;
    while ((1 << bits) < SPEC_N) bits++;
    for (i = 0; i < SPEC_N / 2; i++) {
        fft_c[i] = cosf(2.0f * (float)M_PI * i / SPEC_N);
        fft_s[i] = -sinf(2.0f * (float)M_PI * i / SPEC_N);
    }
    for (i = 0; i < SPEC_N; i++) {
        int r = 0;
        for (b = 0; b < bits; b++) r |= ((i >> b) & 1) << (bits - 1 - b);
        fft_rev[i] = (unsigned short)r;
        fft_win[i] = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / SPEC_N);
    }
    for (b = 0; b < SPEC_BANDS; b++) {
        float f0 = 40.0f * powf(400.0f, (float)b / SPEC_BANDS), f1 = 40.0f * powf(400.0f, (float)(b + 1) / SPEC_BANDS);
        spec_lo[b] = (int)(f0 * SPEC_N / OUT_RATE + 0.5f);
        spec_hi[b] = (int)(f1 * SPEC_N / OUT_RATE + 0.5f);
        if (b && spec_lo[b] < spec_hi[b - 1]) spec_lo[b] = spec_hi[b - 1]; /* every band gets bins of its own */
        if (spec_hi[b] <= spec_lo[b]) spec_hi[b] = spec_lo[b] + 1;
        spec_tilt[b] = 3.0f * log2f(sqrtf(f0 * f1) / 1000.0f); /* music falls ~3 dB per octave: level that out */
    }
}

static void spectrum(Player *p)
{
    static float re[SPEC_N], im[SPEC_N]; /* only the audio thread runs this */
    int i, b, len;
    for (i = 0; i < SPEC_N; i++) {
        int r = fft_rev[i];
        re[r] = p->an_buf[(p->an_pos + i) & (SPEC_N - 1)] * fft_win[i];
        im[r] = 0;
    }
    for (len = 1; len < SPEC_N; len *= 2) {
        int step = SPEC_N / (2 * len), k, j;
        for (k = 0; k < len; k++) {
            float wr = fft_c[k * step], wi = fft_s[k * step];
            for (j = k; j < SPEC_N; j += 2 * len) {
                float xr = re[j + len] * wr - im[j + len] * wi, xi = re[j + len] * wi + im[j + len] * wr;
                re[j + len] = re[j] - xr;
                im[j + len] = im[j] - xi;
                re[j] += xr;
                im[j] += xi;
            }
        }
    }
    for (b = 0; b < SPEC_BANDS; b++) {
        float e = 0;
        for (i = spec_lo[b]; i < spec_hi[b]; i++) e += re[i] * re[i] + im[i] * im[i];
        p->an_spec[b] = 10.0f * log10f(e * (16.0f / ((float)SPEC_N * SPEC_N)) + 1e-12f) + spec_tilt[b];
    }
}

void player_render(Player *p, float *out, int frames)
{
    int i, c, oc = p->out_ch, sc = p->src_ch;
    float vol = p->volume, peak[MAX_CH] = {0}, eb = 0, em = 0, et = 0;
    if (!p->flac || p->paused) {
        memset(out, 0, sizeof(float) * (size_t)oc * (size_t)frames);
        silent_vis(&p->vis);
        return;
    }
    if (p->eof_hit) {
        memset(out, 0, sizeof(float) * (size_t)oc * (size_t)frames);
        silent_vis(&p->vis);
        p->ended = 1;
        player_close(p);
        return;
    }
    for (i = 0; i < frames; i++) {
        float x[MAX_CH], *o = out + (size_t)i * oc;
        if (p->eof_hit) {
            for (c = 0; c < oc; c++) o[c] = 0.0f;
            continue;
        }
        if (p->bypass) {
            const float *src;
            if (!refill(p)) {
                p->eof_hit = 1;
                for (c = 0; c < oc; c++) o[c] = 0.0f;
                continue;
            }
            src = p->chunk + (size_t)p->chunk_i++ * sc;
            for (c = 0; c < sc; c++) x[c] = src[c];
            p->pos++;
        } else {
            /* exact position: source frame p->pos plus p->rem / OUT_RATE */
            int64_t first = p->pos - p->half + 1;
            int ph, N = p->taps, scaled = p->rem * RS_PHASES;
            if (first - p->win_base > RS_CAP / 2) { /* slide the window */
                int drop = (int)(first - p->win_base);
                if (drop > p->win_n) drop = p->win_n;
                for (c = 0; c < sc; c++) {
                    float *w = p->win + (size_t)c * RS_CAP;
                    memmove(w, w + drop, sizeof(float) * (size_t)(p->win_n - drop));
                }
                p->win_base += drop;
                p->win_n -= drop;
            }
            if (p->win_base + p->win_n <= p->pos + p->half) fill_to(p, p->pos + p->half);
            ph = scaled / OUT_RATE;
            fir(p->table + (size_t)ph * N, p->table + (size_t)(ph + 1) * N,
                (float)(scaled - ph * OUT_RATE) * (1.0f / OUT_RATE), p->win + (first - p->win_base), sc, N, x);
            p->rem += p->src_rate;
            while (p->rem >= OUT_RATE) {
                p->rem -= OUT_RATE;
                p->pos++;
            }
            if (p->src_end >= 0 && p->pos >= p->src_end) p->eof_hit = 1;
        }
        { /* split into bass (< 150 Hz), mids and treble (> 2.5 kHz) */
            float m = sc > 1 ? (x[0] + x[1]) * 0.5f : x[0], mid;
            p->an_l += 0.0194f * (m - p->an_l);
            p->an_m += 0.28f * (m - p->an_m);
            mid = p->an_m - p->an_l;
            p->an_buf[p->an_pos] = m;
            p->an_pos = (p->an_pos + 1) & (SPEC_N - 1);
            eb += p->an_l * p->an_l;
            em += mid * mid;
            et += (m - p->an_m) * (m - p->an_m);
        }
        map_frame(p, x, o);
        for (c = 0; c < oc; c++) {
            float v = o[c] * vol;
            v = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
            o[c] = v;
            v = fabsf(v);
            if (v > peak[c]) peak[c] = v;
        }
    }
    for (c = 0; c < MAX_CH; c++) p->vis.peak[c] = peak[c];
    if ((p->an_hop += frames) >= SPEC_N / 4) {
        p->an_hop = 0;
        spectrum(p);
    }
    memcpy(p->vis.spec, p->an_spec, sizeof p->vis.spec);
    p->vis.band[0] = sqrtf(eb / frames);
    p->vis.band[1] = sqrtf(em / frames);
    p->vis.band[2] = sqrtf(et / frames);
    p->pos_ms = p->src_rate ? (int)(p->pos * 1000 / p->src_rate) : 0;
}

void player_publish(Player *p, const PlayerVis *v)
{
    int c;
    for (c = 0; c < MAX_CH; c++) p->level[c] = v->peak[c] > p->level[c] ? v->peak[c] : p->level[c] * 0.93f;
    for (c = 0; c < 3; c++) p->band[c] = v->band[c];
    for (c = 0; c < SPEC_BANDS; c++) p->spec[c] = v->spec[c];
}
