/* sleep - do nothing for a while: sleep 2, sleep 0.5, sleep 300ms, sleep 5m
   In seconds; or with ms, s, m, h or d behind it. Several are added up. */
#include "rdx.h"

int main(int argc, char **argv) {
    u64 all = 0;
    for (int i = 1; i < argc; i++) {
        const char *s = argv[i];
        u64 us = 0, part = 1000000;
        for (; *s >= '0' && *s <= '9'; s++) us = us * 10 + (u64)(*s - '0') * 1000000;
        if (*s == '.')
            for (s++; *s >= '0' && *s <= '9'; s++) us += (u64)(*s - '0') * (part /= 10);
        if (!strcmp(s, "ms")) us /= 1000, s += 2;
        else if (*s == 's') s++;
        else if (*s == 'm') us *= 60, s++;
        else if (*s == 'h') us *= 3600, s++;
        else if (*s == 'd') us *= 86400, s++;
        if (*s || s == argv[i]) {
            eprintf("sleep: %s is no time\n", argv[i]);
            return 1;
        }
        all += us;
    }
    if (argc < 2) {
        eprintf("usage: sleep <seconds>   (or 300ms, 5m, 2h)\n");
        return 1;
    }
    sleep_ms((all + 999) / 1000);
    return 0;
}
