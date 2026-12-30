/* A small HTTPS client on BearSSL. The PS3's own one only knows TLS versions
 * that servers no longer accept. */
#include "https.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "bearssl.h"
#include "sock.h"

#ifdef FD_TEST_TRUST
#include FD_TEST_TRUST
#else
#include "trust.h"
#endif

#define BUILT 1798500000LL /* 28 December 2026: the real date can't be earlier */

typedef struct {
    int fd;
    volatile int *quit;
} Sock;

static int from_net(void *ctx, unsigned char *b, size_t n) { return sock_read(((Sock *)ctx)->fd, b, (int)n, ((Sock *)ctx)->quit); }
static int to_net(void *ctx, const unsigned char *b, size_t n) { return sock_write(((Sock *)ctx)->fd, b, (int)n, ((Sock *)ctx)->quit); }

/* Undoes "Transfer-Encoding: chunked" in place. */
static int unchunk(char *b, int n)
{
    int in = 0, out = 0;
    while (in < n) {
        char *e;
        long len = strtol(b + in, &e, 16);
        char *nl = memchr(b + in, '\n', (size_t)(n - in));
        if (e == b + in || !nl || len <= 0) break;
        in = (int)(nl - b) + 1;
        if (len > n - in) len = n - in;
        memmove(b + out, b + in, (size_t)len);
        out += (int)len;
        in += (int)len + 2;
    }
    b[out] = 0;
    return out;
}

static int has_header(const char *b, const char *end, const char *want) /* `want` in lower case */
{
    size_t k, n = strlen(want);
    for (; b + n <= end; b++) {
        for (k = 0; k < n; k++) {
            char c = b[k];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (c != want[k]) break;
        }
        if (k == n) return 1;
    }
    return 0;
}

typedef struct {
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    br_sslio_context io;
    unsigned char buf[BR_SSL_BUFSIZE_BIDI];
} Tls;

int https_get(const char *host, int port, const char *path, char *out, int cap, int *status, int *err, int *detail, volatile int *quit)
{
    static br_ssl_session_parameters last; /* lets the next connection skip most of the arithmetic */
    static int have_last;
    Tls *t;
    Sock s;
    struct timeval tv;
    int64_t now;
    unsigned char seed[32];
    char head[256], *body;
    int n = 0, r, e;
    *status = *detail = 0;
    out[0] = 0;
    s.quit = quit;
    if (!sock_random(seed, sizeof seed)) {
        *err = NET_OFF;
        return -1;
    }
    if ((s.fd = sock_open(host, port, err, quit)) < 0) return -1;
    *err = NET_TLS;
    t = calloc(1, sizeof *t);
    if (!t) {
        sock_close(s.fd);
        return -1;
    }
    br_ssl_client_init_full(&t->sc, &t->xc, TAs, TAs_NUM);
    br_ssl_engine_set_versions(&t->sc.eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_buffer(&t->sc.eng, t->buf, sizeof t->buf, 1);
    br_ssl_engine_inject_entropy(&t->sc.eng, seed, sizeof seed);
    gettimeofday(&tv, NULL);
    now = (int64_t)tv.tv_sec;
    if (now < BUILT) now = BUILT; /* clock never set: better than nothing */
    br_x509_minimal_set_time(&t->xc, (uint32_t)(now / 86400 + 719528), (uint32_t)(now % 86400));
    if (have_last) br_ssl_engine_set_session_parameters(&t->sc.eng, &last);
    br_ssl_client_reset(&t->sc, host, have_last);
    br_sslio_init(&t->io, &t->sc.eng, from_net, &s, to_net, &s);

    snprintf(head, sizeof head, " HTTP/1.1\r\nHost: %s\r\nUser-Agent: FlacDeck/13 (PS3 homebrew music player)\r\nAccept: application/json\r\nConnection: close\r\n\r\n", host);
    if (br_sslio_write_all(&t->io, "GET ", 4) || br_sslio_write_all(&t->io, path, strlen(path)) ||
        br_sslio_write_all(&t->io, head, strlen(head)) || br_sslio_flush(&t->io)) r = -1;
    else
        while (n < cap - 1 && (r = br_sslio_read(&t->io, out + n, (size_t)(cap - 1 - n))) > 0) n += r;
    out[n] = 0;
    e = br_ssl_engine_last_error(&t->sc.eng);
    have_last = n > 0;
    if (have_last) br_ssl_engine_get_session_parameters(&t->sc.eng, &last);
    sock_close(s.fd);
    free(t);
    *detail = e;
    if (!n) {
        if (e == BR_ERR_X509_EXPIRED) *err = NET_DATE;
        else if (e == BR_ERR_IO || e == BR_ERR_OK) *err = NET_CUT;
        return -1;
    }
    *err = NET_CUT;
    body = strstr(out, "\r\n\r\n");
    if (!body || strncmp(out, "HTTP/1.", 7) || (*status = atoi(out + 9)) < 100) return -1;
    body += 4;
    n -= (int)(body - out);
    r = has_header(out, body, "transfer-encoding: chunked");
    memmove(out, body, (size_t)n + 1);
    if (r) n = unchunk(out, n);
    *err = NET_OK;
    return n;
}
