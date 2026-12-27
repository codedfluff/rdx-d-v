/* traceroute - the way to another machine: every router on it, and how long
   an answer from there takes.
   Usage: traceroute <address or name> [most routers, 30]
   Packets are sent that may go over one router, then two, and so on; the one
   where a packet's time is over says so. Some say nothing: "*". */
#include "rdx.h"

int main(int argc, char **argv) {
    unsigned char ip[4], who[5];
    int most = argc > 2 ? atoi(argv[2]) : 30;
    if (argc < 2 || most < 1 || most > 255) { eprintf("usage: traceroute <address or name> [most routers]\n"); return 1; }
    if (net_resolve(argv[1], ip) != 0) { eprintf("traceroute: no address found for %s\n", argv[1]); return 1; }
    printf("the way to %s (%d.%d.%d.%d), over at most %d routers\n", argv[1], ip[0], ip[1], ip[2], ip[3], most);
    int number = (int)((uptime_ms() / 7 + (u64)getpid() * 64) & 0x7FFF), silent = 0;
    for (int hops = 1; hops <= most; hops++) {
        int there = 0, known = 0;
        printf("%3d ", hops);
        for (int i = 0; i < 3; i++) {
            u64 began = uptime_ms(), sent_us;
            int sent;
            number = (number + 1) & 0x7FFF;
            while ((sent = ping_send_far(ip, number, hops)) == -3 && uptime_ms() < began + 1000) sleep_ms(5);
            sent_us = uptime_ms();
            if (sent != 0) {
                printf("\n%s\n", sent == -1 ? "there is no network adapter" : sent == -2 ? "no address yet (see: net)" : "the first machine on the way does not answer");
                return 1;
            }
            i64 answered = -1;
            while (uptime_ms() < sent_us + 1000 && (answered = ping_reply_from(number, who)) < 0) sleep_ms(1);
            if (answered < 0) { printf(" *"); continue; }
            if (!known) printf(" %d.%d.%d.%d ", who[0], who[1], who[2], who[3]);
            known = 1, there |= who[4] || !memcmp(who, ip, 4);
            printf(" %llu ms", (u64)answered > sent_us ? (u64)answered - sent_us : 0);
        }
        printf("\n");
        if (there) return 0;
        silent = known ? 0 : silent + 1;
        if (silent == 5) { printf("nobody has answered five times: given up\n"); return 1; }
    }
    return 1;
}
