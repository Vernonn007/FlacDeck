#ifndef PLAYER_H
#define PLAYER_H
/* FLAC player core. Platform-independent: the platform layer calls
 * player_service() and player_render() from its audio thread, and the UI
 * thread only sets request fields / reads the volatile status fields.
 *
 * - Sample-rate conversion to the PS3's fixed 48 kHz uses a windowed-sinc
 *   (Kaiser, ~90 dB stopband) polyphase filter, per channel; 48 kHz files
 *   pass through untouched.
 * - Output is 2, 6 or 8 channels (set by the platform layer from the PS3
 *   audio port): 5.1/7.1 files are mapped, multichannel files are downmixed
 *   to stereo when the output is stereo, and stereo files can be upmixed to
 *   surround with a Pro-Logic-style matrix.
 *
 * Output channel order (SMPTE, as used by FLAC and assumed for the PS3 port):
 *   6ch: FL FR C LFE BL BR      8ch: FL FR C LFE BL BR SL SR
 */
#include <stdint.h>

#define OUT_RATE 48000 /* PS3 audio ports run at 48 kHz */
#define RS_CAP 8192    /* source-frame window capacity */
#define MAX_CH 8
#define UPMIX_DELAY 576 /* 12 ms at 48 kHz */

#define SPEC_BANDS 20   /* 40 Hz to 16 kHz, equal musical steps */
#define SPEC_N 2048     /* samples per spectrum: 23 Hz resolution */
#define SPEC_SILENT -120.0f

/* What one rendered block sounds like. The platform keeps these next to its
 * audio blocks and publishes each when it is actually played, so the picture
 * stays in time with the sound however long the audio buffer is. */
typedef struct {
    float peak[MAX_CH], band[3];
    float spec[SPEC_BANDS]; /* loudness in dB per frequency band, low to high */
} PlayerVis;

typedef struct Player {
    void *flac;            /* drflac*, owned by the audio thread */
    int src_rate, src_ch;
    int bypass;            /* source already 48 kHz */

    /* source chunk reader (interleaved, src_ch wide) */
    float chunk[1024 * MAX_CH];
    int chunk_n, chunk_i;

    /* resampler state */
    int64_t pos;           /* output position: whole source frames... */
    int rem;               /* ...plus rem / OUT_RATE of one */
    double ratio;          /* src_rate / OUT_RATE */
    float *win;            /* src_ch runs of RS_CAP frames */
    int win_n;
    int64_t win_base;      /* absolute source index of win[0] */
    int64_t src_end;       /* absolute index one past last real frame, or -1 */
    float *table;          /* (phases+1) x taps */
    int taps, half;        /* taps = 2*half */
    int table_rate;        /* source rate the table was built for */
    int eof_hit;

    /* surround upmix state (stereo -> 5.1/7.1) */
    float dly[UPMIX_DELAY];
    int dly_i;
    float lp_s, lp_l1, lp_l2;

    /* config (platform / UI) */
    volatile int out_ch;        /* 2, 6 or 8 */
    volatile int upmix;         /* stereo -> surround matrix on/off */
    volatile int mode_req;      /* UI request: 0 stereo, 1 = 5.1, 2 = 7.1 */
    volatile int mode_cur;      /* mode the platform layer has applied */
    volatile float level[MAX_CH]; /* decaying peak per output channel, for the UI */
    volatile float band[3];       /* bass / mid / treble loudness being heard now */
    volatile float spec[SPEC_BANDS]; /* spectrum being heard now, dB */
    float an_buf[SPEC_N];         /* last SPEC_N mono samples, a ring */
    int an_pos, an_hop;
    float an_spec[SPEC_BANDS];
    float an_l, an_m;             /* band-split filter state */
    PlayerVis vis;                /* measured from the block rendered last */

    /* requests (UI -> audio thread) */
    char req_path[256];
    volatile int req_open;
    volatile int req_seek_ms;   /* absolute, -1 = none */
    volatile int paused;
    volatile float volume;      /* 0..1 */

    /* status (audio thread -> UI) */
    volatile int pos_ms, dur_ms;
    volatile int loaded;
    volatile int ended;         /* set once when a track finishes */
    volatile int open_failed;
} Player;

void player_init(Player *p);
void player_close(Player *p);
/* UI side */
void player_request_open(Player *p, const char *path);
void player_request_seek(Player *p, int ms);
/* Where playback is, or is about to be if a seek is still waiting. */
int player_target_ms(const Player *p);
/* Audio-thread side. player_pending: an open or seek is waiting for
 * player_service. player_render writes frames * p->out_ch interleaved floats. */
int player_pending(const Player *p);
void player_service(Player *p);
void player_render(Player *p, float *out, int frames);
void player_publish(Player *p, const PlayerVis *v);

#endif
