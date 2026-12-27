/* packets - shows the packets that come and go, in words, until Ctrl+C.
   Only the system may see them (sudo packets): others' are among them.
   Usage: packets [-n COUNT] [TEXT]     only those whose line has TEXT in it
          packets --save FILE.pcap [-n COUNT]
                  keeps them (the first 200 bytes of each) for other programs,
                  such as Wireshark on another computer */
#include "netlook.h"

static const char *only;
static int left = -1, file = -1;
static u64 first_us, before_us;

static void put(unsigned char *p, u64 v, int n) { while (n--) *p++ = (unsigned char)v, v >>= 8; }
static void one(const packet *p, void *arg) {
    (void)arg;
    if (left == 0) return;
    char text[200];
    packet_say(p, text, sizeof(text));
    if (only && !strstr(text, only)) return;
    if (left > 0) left--;
    if (file >= 0) {
        unsigned char head[16];
        u64 at = before_us + p->us;
        put(head, at / 1000000, 4), put(head + 4, at % 1000000, 4), put(head + 8, (u64)p->have, 4), put(head + 12, (u64)p->length, 4);
        fd_write(file, head, 16), fd_write(file, p->data, (size_t)p->have);
        return;
    }
    if (!first_us) first_us = p->us;
    u64 ms = (p->us - first_us) / 1000;
    printf("%4llu.%03llu %s %s\n", ms / 1000, ms % 1000, p->out ? "->" : "<-", text);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n") && i + 1 < argc) left = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) {
            unsigned char head[24] = {0xD4, 0xC3, 0xB2, 0xA1, 2, 0, 4, 0};
            put(head + 16, 200, 4), put(head + 20, 1, 4);
            file = open(argv[++i], OPEN_WRITE);
            if (file < 0) { eprintf("packets: %s\n", last_error()); return 1; }
            fd_write(file, head, 24);
        } else if (argv[i][0] == '-' || only) { eprintf("usage: packets [--save FILE.pcap] [-n COUNT] [TEXT]\n"); return 1; }
        else only = argv[i];
    }
    before_us = time_now() * 1000000 - uptime_ms() * 1000;
    u64 seen = 0;
    while (left != 0) {
        if (packets_since(&seen, one, NULL) != 0) { eprintf("packets: only the system can see the packets (try: sudo packets)\n"); return 1; }
        sleep_ms(200);
    }
    if (file >= 0) close(file);
    return 0;
}
