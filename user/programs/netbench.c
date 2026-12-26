/* netbench - how fast the network is: how long a small question and its
   answer take, and how much comes in per second.
   Usage: netbench ADDRESS PORT [SMALL-PATH BIG-PATH]   (a web server)
          netbench -u ADDRESS PORT KILOBYTES   (sends so much to a server that
          answers with the number of bytes and the sum of them all) */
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

static int upload(const char *host, int port, i64 total) {
    static unsigned char buf[1 << 16];
    int s = tcp_connect_name(host, port);
    if (s < 0) {
        eprintf("netbench: %s\n", last_error());
        return 1;
    }
    u64 began = time_us(), sum = 0, x = 88172645463325252ull;
    for (i64 sent = 0; sent < total;) {
        i64 n = total - sent < (i64)sizeof(buf) ? total - sent : (i64)sizeof(buf);
        for (i64 i = 0; i < n; i++) {
            x ^= x << 13, x ^= x >> 7, x ^= x << 17;
            buf[i] = (unsigned char)x;
            sum = sum * 31 + buf[i];
        }
        if (fd_write(s, buf, (size_t)n) < 0) {
            eprintf("netbench: the connection broke\n");
            return 1;
        }
        sent += n;
    }
    tcp_shutdown(s);
    char got[100], want[100];
    int len = 0;
    i64 k;
    while (len < 99 && (k = read(s, got + len, (size_t)(99 - len))) > 0) len += (int)k;
    got[len] = 0;
    u64 ms = (time_us() - began) / 1000;
    close(s);
    snprintf(want, sizeof(want), "%lld %llu", total, sum);
    printf("sent %lld KB in %llu ms: %llu KB/s, %s\n", total / 1024, ms, (u64)total / (ms + 1) * 1000 / 1024,
           strcmp(got, want) == 0 ? "all arrived" : "NOT what arrived");
    return strcmp(got, want) != 0;
}

int main(int argc, char **argv) {
    if (argc == 5 && strcmp(argv[1], "-u") == 0) return upload(argv[2], atoi(argv[3]), (i64)atoi(argv[4]) * 1024);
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
