/* cat - print files one after another, or standard input if none given. */
#include "rdx.h"

static char piece[65536];

int main(int argc, char **argv) {
    int status = 0;
    for (int i = 1; i < argc || i == 1; i++) {
        const char *name = argc > 1 ? argv[i] : NULL;
        int fd = name ? open(name, OPEN_READ) : 0;
        if (fd < 0) {
            printf("cat: %s: %s\n", name, last_error());
            status = 1;
            continue;
        }
        flush();
        i64 n;
        while ((n = read(fd, piece, sizeof(piece))) > 0) {
            if (fd_write(1, piece, (size_t)n) < 0) return 1;
        }
        if (n < 0 && name) {
            printf("cat: %s: %s\n", name, last_error());
            status = 1;
        }
        if (name) close(fd);
    }
    return status;
}
