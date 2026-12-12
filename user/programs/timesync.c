/* timesync - set the clock from an internet time server (NTP).

   Usage: timesync [-q] [server[:port]]     (default pool.ntp.org:123)

   Asks the server for the time and sets RDX's clock with it (clock.set in
   /proc/settings) until the next boot; the computer's hardware clock is
   left alone. Waits up to 20 seconds for the network to have an address
   (at boot it may not yet). -q prints nothing unless it fails (for
   startup.rc, where "Set the time from the internet" in the Control
   panel's Date and time page puts it). */
#include "ntp.h"

int main(int argc, char **argv) {
    int quiet = 0;
    const char *server = "pool.ntp.org";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-q") == 0) quiet = 1;
        else server = argv[i];
    }
    i64 off = 0;
    const char *why = "";
    if (ntp_sync(server, 20000, &off, &why) != 0) {
        printf("timesync: %s (%s)\n", why, server);
        return 1;
    }
    if (!quiet) {
        char shown[20];
        format_time(local_time(), shown);
        printf("timesync: %s from %s (the clock was %lld s %s)\n", shown, server, off < 0 ? -off : off, off > 0 ? "ahead" : "behind");
    }
    return 0;
}
