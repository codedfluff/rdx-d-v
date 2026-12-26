/* tee - copy standard input to standard output and also into a file. */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc != 2) {
        printf("usage: tee <file>\n");
        return 1;
    }
    int out = open(argv[1], OPEN_WRITE), status = 0;
    if (out < 0) {
        printf("tee: %s: %s\n", argv[1], last_error());
        status = 1;
    }
    static char piece[65536];
    i64 n;
    flush();
    while ((n = read(0, piece, sizeof(piece))) > 0) {
        if (out >= 0 && fd_write(out, piece, (size_t)n) < 0) {
            fd_write(2, "tee: the file could not be written\n", 35);
            file_abandon(out);
            close(out);
            out = -1;
            status = 1;
        }
        fd_write(1, piece, (size_t)n);
    }
    if (out >= 0) close(out);
    return status;
}
