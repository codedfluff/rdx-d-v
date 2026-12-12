/* ntp.c - asking an internet time server for the time (see ntp.h). */
#include "ntp.h"

#define NTP_TO_UNIX 2208988800ull /* seconds from 1900 to 1970 */

int ntp_time(const char *server, int wait_ms, u64 *now, const char **why) {
    char host[128];
    int port = 123;
    snprintf(host, sizeof(host), "%s", server && *server ? server : "pool.ntp.org");
    char *colon = strchr(host, ':');
    if (colon) {
        *colon = 0;
        port = atoi(colon + 1);
    }
    /* At boot the address may not be there yet. */
    unsigned char cfg[16];
    for (u64 until = uptime_ms() + (u64)wait_ms; net_info(cfg) != 0;) {
        if (uptime_ms() >= until) {
            *why = "no network address yet";
            return -1;
        }
        sleep_ms(250);
    }
    unsigned char ip[4];
    if (net_resolve(host, ip) != 0) {
        *why = "the time server's name could not be looked up";
        return -1;
    }
    int fd = udp_open(0);
    if (fd < 0) {
        *why = "no network";
        return -1;
    }
    for (int attempt = 0; attempt < 4; attempt++) {
        unsigned char packet[48];
        memset(packet, 0, sizeof(packet));
        packet[0] = 0x23; /* no leap warning, version 4, a client asking */
        u64 sent_ms = uptime_ms();
        if (udp_sendto(fd, ip, port, packet, sizeof(packet)) < 0) {
            sleep_ms(300); /* (still finding the way there) */
            continue;
        }
        pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 2000) <= 0) continue;
        unsigned char reply[64], from[4];
        int from_port = 0;
        i64 n = udp_recvfrom(fd, reply, sizeof(reply), from, &from_port);
        if (n < 48 || (reply[0] & 7) != 4) continue; /* not a server's answer */
        /* The server's transmit time: seconds since 1900, at byte 40. */
        u64 ntp = (u64)reply[40] << 24 | (u64)reply[41] << 16 | (u64)reply[42] << 8 | reply[43];
        if (ntp < NTP_TO_UNIX) continue;
        u64 round_trip = uptime_ms() - sent_ms;
        *now = ntp - NTP_TO_UNIX + (round_trip / 2 + 500) / 1000;
        close(fd);
        return 0;
    }
    close(fd);
    *why = "the time server did not answer";
    return -1;
}

int ntp_sync(const char *server, int wait_ms, i64 *off, const char **why) {
    u64 now;
    if (ntp_time(server, wait_ms, &now, why) != 0) return -1;
    i64 was = (i64)time_now();
    char text[48];
    snprintf(text, sizeof(text), "clock.set=%llu\n", now);
    if (file_write("/proc/settings", text, strlen(text)) < 0) {
        *why = last_error();
        return -1;
    }
    *off = was - (i64)now;
    return 0;
}
