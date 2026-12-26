/* cat - print files one after another, or standard input if none given.
   -n numbers the lines, -A shows tabs as ^I and line ends as $ */
#include "tools.h"

static char piece[65536];

int main(int argc, char **argv) {
    int status = 0, numbers = 0, marks = 0, i = 1, line = 0, begin = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-n")) numbers = 1;
        else if (!strcmp(argv[i], "-A")) marks = 1;
        else if (strcmp(argv[i], "-u")) {
            eprintf("cat: there is no option %s\n", argv[i]);
            return 1;
        }
    }
    for (int first = i; i < argc || i == first; i++) {
        const char *name = i < argc && strcmp(argv[i], "-") ? argv[i] : NULL;
        int fd = name ? open(name, OPEN_READ) : 0;
        if (fd < 0) {
            eprintf("cat: %s: %s\n", name, last_error());
            status = 1;
            continue;
        }
        flush();
        i64 n;
        while ((n = read(fd, piece, sizeof(piece))) > 0) {
            if (!numbers && !marks) {
                if (fd_write(1, piece, (size_t)n) < 0) return 1;
                continue;
            }
            for (i64 k = 0; k < n; k++) {
                unsigned char c = (unsigned char)piece[k];
                if (begin && numbers) printf("%6d\t", ++line);
                begin = c == '\n';
                if (marks && c == '\n') printf("$\n");
                else if (marks && c < 32) printf("^%c", c + 64);
                else putchar(c);
            }
        }
        if (n < 0 && name) {
            eprintf("cat: %s: %s\n", name, last_error());
            status = 1;
        }
        if (name) close(fd);
    }
    return status;
}
