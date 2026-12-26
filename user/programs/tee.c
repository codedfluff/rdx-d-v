/* tee - copy standard input to standard output and also into files.
   -a adds to their ends. */
#include "rdx.h"

int main(int argc, char **argv) {
    int append = argc > 1 && !strcmp(argv[1], "-a"), status = 0, count = 0, out[16];
    const char *names[16];
    for (int i = 1 + append; i < argc && count < 16; i++) {
        out[count] = open(argv[i], append ? OPEN_APPEND : OPEN_WRITE);
        names[count] = argv[i];
        if (out[count] < 0) {
            eprintf("tee: %s: %s\n", argv[i], last_error());
            status = 1;
        } else count++;
    }
    static char piece[65536];
    i64 n;
    while ((n = read(0, piece, sizeof(piece))) > 0) {
        for (int i = 0; i < count; i++) {
            if (out[i] < 0 || fd_write(out[i], piece, (size_t)n) >= 0) continue;
            eprintf("tee: %s could not be written\n", names[i]);
            file_abandon(out[i]);
            close(out[i]);
            out[i] = -1;
            status = 1;
        }
        fd_write(1, piece, (size_t)n);
    }
    for (int i = 0; i < count; i++)
        if (out[i] >= 0 && close(out[i]) != 0) status = 1;
    return status;
}
