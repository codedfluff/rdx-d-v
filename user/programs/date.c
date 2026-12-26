/* date - the date and time where you are (the hardware clock is taken to
   be UTC, moved by the time zone set in the Control panel).
   Usage: date [-u] [-d @SECONDS] [+FORMAT]     -u  UTC   -d  that time, not now
     date +%Y-%m-%d_%H%M    %Y %y %m %d %e %j  %H %I %M %S %p  %A %a %B %b %u %s %z %F %T %D %R
          -s  the seconds since 1970 */
#include "rdx.h"

static const char *const DAYS[] = {"Thursday", "Friday", "Saturday", "Sunday", "Monday", "Tuesday", "Wednesday"};
static const char *const MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

static void show(const char *f, u64 utc, int zone) {
    char t[20];
    u64 here = (u64)((i64)utc + zone * 60);
    format_time(here, t); /* 2026-11-13 14:02:11 */
    int month = atoi(t + 5), day = atoi(t + 8), hour = atoi(t + 11), year = atoi(t), hour12 = hour % 12 ? hour % 12 : 12;
    const char *weekday = DAYS[here / 86400 % 7];
    for (; *f; f++) {
        if (*f != '%' || !f[1]) {
            putchar(*f);
            continue;
        }
        switch (*++f) {
        case 'Y': printf("%.4s", t); break;
        case 'C': printf("%.2s", t); break;
        case 'y': printf("%.2s", t + 2); break;
        case 'm': printf("%.2s", t + 5); break;
        case 'd': printf("%.2s", t + 8); break;
        case 'e': printf("%2d", day); break;
        case 'H': printf("%.2s", t + 11); break;
        case 'k': printf("%2d", hour); break;
        case 'I': printf("%02d", hour12); break;
        case 'l': printf("%2d", hour12); break;
        case 'M': printf("%.2s", t + 14); break;
        case 'S': printf("%.2s", t + 17); break;
        case 'p': printf(hour < 12 ? "AM" : "PM"); break;
        case 'A': printf("%s", weekday); break;
        case 'a': printf("%.3s", weekday); break;
        case 'B': printf("%s", MONTHS[month - 1]); break;
        case 'b': case 'h': printf("%.3s", MONTHS[month - 1]); break;
        case 'u': printf("%d", (int)((here / 86400 + 3) % 7) + 1); break;
        case 'w': printf("%d", (int)((here / 86400 + 4) % 7)); break;
        case 'j': {
            static const int BEFORE[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
            int leap = year % 4 == 0 && (year % 100 || year % 400 == 0);
            printf("%03d", BEFORE[month - 1] + day + (leap && month > 2));
            break;
        }
        case 's': printf("%llu", utc); break;
        case 'z': printf("%c%02d%02d", zone < 0 ? '-' : '+', (zone < 0 ? -zone : zone) / 60, (zone < 0 ? -zone : zone) % 60); break;
        case 'F': printf("%.10s", t); break;
        case 'T': case 'X': printf("%.8s", t + 11); break;
        case 'R': printf("%.5s", t + 11); break;
        case 'D': printf("%.2s/%.2s/%.2s", t + 5, t + 8, t + 2); break;
        case 'c': printf("%.3s %.3s %2d %.8s %.4s", weekday, MONTHS[month - 1], day, t + 11, t); break;
        case 'N': printf("%09llu", time_us() % 1000000 * 1000); break;
        case 'n': putchar('\n'); break;
        case 't': putchar('\t'); break;
        default: putchar(*f);
        }
    }
    putchar('\n');
}

int main(int argc, char **argv) {
    u64 now = time_now();
    int zone = time_zone_minutes(), utc = 0;
    const char *format = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s")) format = "%s";
        else if (!strcmp(argv[i], "-u")) utc = 1, zone = 0;
        else if (!strcmp(argv[i], "-d") && i + 1 < argc && argv[i + 1][0] == '@') {
            now = 0;
            for (const char *s = argv[++i] + 1; *s >= '0' && *s <= '9'; s++) now = now * 10 + (u64)(*s - '0');
        } else if (argv[i][0] == '+') format = argv[i] + 1;
        else {
            eprintf("usage: date [-u] [-d @SECONDS] [+FORMAT]\n");
            return 1;
        }
    }
    if (format) {
        show(format, now, zone);
        return 0;
    }
    char text[20];
    format_time((u64)((i64)now + zone * 60), text);
    if (utc) printf("%s UTC\n", text);
    else if (zone == 0) printf("%s\n", text);
    else printf("%s UTC%c%02d:%02d\n", text, zone < 0 ? '-' : '+', (zone < 0 ? -zone : zone) / 60, (zone < 0 ? -zone : zone) % 60);
    return 0;
}
