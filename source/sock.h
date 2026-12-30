#ifndef SOCK_H
#define SOCK_H
/* TCP with time limits, on the PS3 and on a PC (for the tests). */
int sock_open(const char *host, int port, int *err, volatile int *quit); /* -1 = failed, *err is one of NET_... */
int sock_read(int fd, void *b, int n, volatile int *quit);               /* like recv, but gives up after a while */
int sock_write(int fd, const void *b, int n, volatile int *quit);
void sock_close(int fd);
void sock_shutdown(void); /* at exit */
int sock_random(unsigned char *b, int n);
#endif
