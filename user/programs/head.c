/* head - the first lines (10, or -n N) of files or of standard input.
   -n -N: all but the last N   -c N: the first N bytes */
#include "tools.h"

int main(int argc, char **argv) {
    i64 want = 10;
    int bytes = 0, i = 1, status = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *s = argv[i] + 1;
        if (*s == 'n' || *s == 'c') {
            bytes = *s == 'c';
            s = s[1] ? s + 1 : i + 1 < argc ? argv[++i] : "10";
        } else if (*s < '0' || *s > '9') {
            eprintf("head: there is no option %s\n", argv[i]);
            return 1;
        }
        want = atoi(s);
    }
    int several = argc - i > 1;
    for (int first = i; i < argc || i == first; i++) {
        const char *name = i < argc && strcmp(argv[i], "-") ? argv[i] : NULL;
        int fd = name ? open(name, OPEN_READ) : 0;
        if (fd < 0) {
            eprintf("head: %s: no such file\n", name);
            status = 1;
            continue;
        }
        if (several) printf("%s==> %s <==\n", i > first ? "\n" : "", name ? name : "standard input");
        if (want < 0) {
            int count;
            char **lines = split_lines(must(read_all(name, NULL)), &count);
            for (int k = 0; k < count + want; k++) puts(lines[k]);
        } else {
            /* As it comes, and no more than needed: the program feeding us
               may never finish on its own. */
            char piece[4096];
            i64 left = want, n;
            flush();
            while (left > 0 && (n = read(fd, piece, bytes && left < (i64)sizeof(piece) ? (size_t)left : sizeof(piece))) > 0) {
                i64 k = 0;
                if (bytes) k = n, left -= n;
                else
                    while (k < n && left) left -= piece[k++] == '\n';
                fd_write(1, piece, (size_t)k);
            }
        }
        if (name) close(fd);
    }
    return status;
}
