#ifndef LYRICS_H
#define LYRICS_H
/* Lyrics from a .lrc file next to the song, or from the song's own tags. */
#define LY_LINES 400

/* SCRIPT: written in letters the font doesn't have. INSTR: an instrumental.
 * OFFLINE, DATE: the lyrics site can't be reached, or not with this date. */
enum { LY_NONE, LY_OK, LY_SCRIPT, LY_INSTR, LY_OFFLINE, LY_DATE };

typedef struct {
    int state, timed, n, online;
    int ms[LY_LINES];
    char line[LY_LINES][120]; /* Latin-1 */
} Lyrics;

/* UTF-8 text, plain or LRC. */
void lyrics_parse(Lyrics *l, const char *text);
void lyrics_load(Lyrics *l, const char *flac_path);
/* Looks the song up on LRCLIB, or in `dir`, where earlier finds are kept. */
void lyrics_online(Lyrics *l, const char *title, const char *artist, int dur_ms, const char *dir,
                   volatile int *quit, void (*log)(const char *));
extern const char *lyrics_host; /* tests point these elsewhere */
extern int lyrics_port;
/* The line being sung at `ms` (-1 before the first one). */
int lyrics_at(const Lyrics *l, int ms, int dur_ms);
#endif
