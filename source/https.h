#ifndef HTTPS_H
#define HTTPS_H
/* One HTTPS GET, with the server's certificate checked. Blocks for a few
 * seconds at most, so it runs on its own thread. */
enum { NET_OK, NET_OFF /* no network */, NET_NAME, NET_CONNECT, NET_TLS, NET_DATE /* certificate not valid at the console's date */, NET_CUT };

/* Fills `out` with the body (always 0-terminated) and returns its length, or
 * -1 with *err set. *status is the HTTP status. Stops early if *quit is set. */
int https_get(const char *host, int port, const char *path, char *out, int cap, int *status, int *err, int *detail, volatile int *quit);
#endif
