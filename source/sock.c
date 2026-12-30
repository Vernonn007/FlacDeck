/* On the PS3 this must not see the C library's own socket declarations, so it
 * stays apart from everything else. */
#include "sock.h"

#include <stdio.h>
#include <string.h>

#ifdef FD_PS3
#include <errno.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <net/netdb.h>
#include <net/socket.h>
s32 netInitialize(void); /* net/net.h, which would bring in select.h */
s32 netDeinitialize(void);
u32 sysGetRandomNumber(void *addr, u64 size); /* lv2/system.h */
int closesocket(int socket);
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
#endif

#include "https.h"

#define WAIT_MS 8000

#ifdef FD_PS3
static int up;
static int net_up(void) { return up || (up = netInitialize() == 0); }
void sock_shutdown(void)
{
    if (up) netDeinitialize();
    up = 0;
}
int sock_random(unsigned char *b, int n) { return sysGetRandomNumber(b, (u64)n) == 0; }
static int no_wait(int fd)
{
    int on = 1;
    return setsockopt(fd, SOL_SOCKET, SO_NBIO, &on, sizeof on);
}
#else
static int net_up(void) { return 1; }
void sock_shutdown(void) {}
int sock_random(unsigned char *b, int n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    int ok = f && fread(b, 1, (size_t)n, f) == (size_t)n;
    if (f) fclose(f);
    return ok;
}
static int no_wait(int fd) { return fcntl(fd, F_SETFL, O_NONBLOCK); }
#endif

static int again(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINPROGRESS || e == EALREADY || e == EINTR; }

int sock_read(int fd, void *b, int n, volatile int *quit)
{
    int left;
    for (left = WAIT_MS; left > 0 && !*quit; left -= 5) {
        int r = (int)recv(fd, b, (size_t)n, 0);
        if (r > 0) return r;
        if (r == 0 || !again(errno)) return -1;
        usleep(5000);
    }
    return -1;
}

int sock_write(int fd, const void *b, int n, volatile int *quit)
{
    int left;
    for (left = WAIT_MS; left > 0 && !*quit; left -= 5) {
        int r = (int)send(fd, b, (size_t)n, 0);
        if (r > 0) return r;
        if (r == 0 || !again(errno)) return -1;
        usleep(5000);
    }
    return -1;
}

void sock_close(int fd) { closesocket(fd); }

int sock_open(const char *host, int port, int *err, volatile int *quit)
{
    struct sockaddr_in to;
    struct hostent *h;
    int fd, left;
    if (!net_up()) {
        *err = NET_OFF;
        return -1;
    }
    h = gethostbyname(host);
    if (!h || h->h_addrtype != AF_INET || !h->h_addr_list[0]) {
        *err = NET_NAME;
        return -1;
    }
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)port);
    memcpy(&to.sin_addr, h->h_addr_list[0], 4);
    *err = NET_CONNECT;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    no_wait(fd);
    for (left = WAIT_MS; left > 0 && !*quit; left -= 20) { /* asking again tells how it is going */
        if (connect(fd, (struct sockaddr *)&to, sizeof to) == 0 || errno == EISCONN) return fd;
        if (!again(errno)) break;
        usleep(20000);
    }
    closesocket(fd);
    return -1;
}
