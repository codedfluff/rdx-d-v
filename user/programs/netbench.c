/* netbench - how fast the network is: how long a small question and its
   answer take, and how much comes in per second.
   Usage: netbench ADDRESS PORT [SMALL-PATH BIG-PATH]   (a web server) */
#include "rdx.h"

static i64 fetch(const char *host, int port, const char *path, u64 *first) {
    static char buf[1 << 16];
    int s = tcp_connect_name(host, port);
    if (s < 0) return -1;
    char ask[300];
    int n = snprintf(ask, sizeof(ask), "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", path, host);
    fd_write(s, ask, (size_t)n);
    i64 got = 0, k;
    *first = 0;
    while ((k = read(s, buf, sizeof(buf))) > 0) {
        if (!got) *first = time_us();
        got += k;
    }
    close(s);
    return got;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        eprintf("usage: netbench ADDRESS PORT [SMALL-PATH BIG-PATH]\n");
        return 2;
    }
    const char *small = argc > 3 ? argv[3] : "/", *big = argc > 4 ? argv[4] : "/";
    int port = atoi(argv[2]), times = 100;
    u64 first, began = time_us();
    for (int i = 0; i < times; i++)
        if (fetch(argv[1], port, small, &first) < 0) {
            eprintf("netbench: %s\n", last_error());
            return 1;
        }
    printf("a small page: %llu us each\n", (time_us() - began) / (u64)times);
    began = time_us();
    i64 got = fetch(argv[1], port, big, &first);
    u64 us = time_us() - began;
    printf("%lld KB in %llu ms: %llu KB/s\n", got / 1024, us / 1000, (u64)got * 1000 / (us / 1000 + 1) / 1024);
    return got <= 0;
}
