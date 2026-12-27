/* vaultkeeper - holds the key to the saved passwords while they are unlocked
   (started by the programs that need it; see "passwords"). It gives the key
   only to programs of its own user, and forgets it and ends when the screen
   is locked, at log-out, or when nobody asked for a quarter of an hour. */
#include "vault.h"

int main(void) {
    char name[40];
    unsigned char key[32], ask;
    int have = 0;
    job_leave();
    snprintf(name, sizeof(name), "vault-%d", user_id());
    int listener = local_listen(name);
    if (listener < 0) return 1; /* (there is one) */
    u64 asked = uptime_ms();
    for (;;) {
        pollfd p = {listener, POLLIN, 0};
        i64 left = (have ? 15 * 60 * 1000 : 10 * 1000) - (i64)(uptime_ms() - asked);
        if (left <= 0) break;
        if (poll(&p, 1, (int)left) <= 0) continue;
        int fd = local_accept(listener);
        if (fd < 0) break;
        pollfd q = {fd, POLLIN, 0};
        if (local_peer(fd) == user_id() && poll(&q, 1, 500) > 0 && read(fd, &ask, 1) == 1) {
            if (ask == 'L') { close(fd); break; }
            if (ask == 'G' && have) fd_write(fd, key, 32), asked = uptime_ms();
            if (ask == 'U' && have) asked = uptime_ms();
            if (ask == 'U' || ask == 'P') fd_write(fd, have ? "+" : "-", 1);
            if (ask == 'K') {
                int got = 0;
                i64 k;
                while (got < 32 && poll(&q, 1, 500) > 0 && (k = read(fd, key + got, (size_t)(32 - got))) > 0) got += (int)k;
                have = got == 32, asked = uptime_ms();
                fd_write(fd, "+", 1);
            }
        }
        close(fd);
    }
    wipe_out(key, 32);
    return 0;
}
