/* date - the date and time where you are (the hardware clock is taken to
   be UTC, moved by the time zone set in the Control panel).
   Usage: date [-s | -u]   -s prints seconds since 1970 (UTC) instead;
                           -u shows UTC. */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "-s") == 0) {
        printf("%llu\n", time_now());
        return 0;
    }
    int utc = argc > 1 && strcmp(argv[1], "-u") == 0;
    int zone = utc ? 0 : time_zone_minutes();
    char text[20];
    format_time(utc ? time_now() : local_time(), text);
    if (utc) printf("%s UTC\n", text);
    else if (zone == 0) printf("%s\n", text);
    else printf("%s UTC%c%02d:%02d\n", text, zone < 0 ? '-' : '+', (zone < 0 ? -zone : zone) / 60, (zone < 0 ? -zone : zone) % 60);
    return 0;
}
