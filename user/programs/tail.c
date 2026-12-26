/* tail - the last lines (10, or -n N) of files or of standard input.
   -n +N: from line N on   -c N: the last N bytes   -f: go on as the file grows */
#include "tools.h"

int main(int argc, char **argv) {
    i64 want = 10;
    int bytes = 0, from_start = 0, follow = 0, i = 1, status = 0;
    for (; i < argc && ((argv[i][0] == '-' && argv[i][1]) || (argv[i][0] == '+' && argv[i][1] >= '0' && argv[i][1] <= '9')); i++) {
        const char *s = argv[i] + (argv[i][0] == '-');
        if (*s == 'f' || *s == 'F') {
            follow = 1;
            continue;
        }
        if (*s == 'n' || *s == 'c') {
            bytes = *s == 'c';
            s = s[1] ? s + 1 : i + 1 < argc ? argv[++i] : "10";
        }
        from_start = *s == '+';
        if (*s == '+' || *s == '-') s++;
        if (*s < '0' || *s > '9') {
            eprintf("tail: there is no option %s\n", argv[i]);
            return 1;
        }
        want = atoi(s);
    }
    int several = argc - i > 1;
    const char *name = NULL;
    i64 seen = 0;
    for (int first = i; i < argc || i == first; i++) {
        name = i < argc && strcmp(argv[i], "-") ? argv[i] : NULL;
        size_t len, from = 0;
        char *data = read_all(name, &len);
        if (!data) {
            eprintf("tail: %s: no such file\n", name);
            status = 1;
            continue;
        }
        if (several) printf("%s==> %s <==\n", i > first ? "\n" : "", name ? name : "standard input");
        if (bytes) from = from_start ? (want ? (size_t)want - 1 : 0) : len > (size_t)want ? len - (size_t)want : 0;
        else if (from_start) {
            for (i64 k = 1; k < want && from < len; k++) {
                while (from < len && data[from] != '\n') from++;
                if (from < len) from++;
            }
        } else {
            i64 left = want;
            from = len;
            if (from && data[from - 1] == '\n') from--;
            while (from && left) {
                if (data[from - 1] == '\n' && --left == 0) break;
                from--;
            }
            if (!want) from = len;
        }
        flush();
        if (from < len) fd_write(1, data + from, len - from);
        seen = (i64)len;
        free(data);
    }
    while (follow && name) {
        i64 size;
        sleep_ms(250);
        if (file_stat(name, &size, NULL) != 0) continue;
        if (size < seen) { /* it was begun anew */
            printf("(%s is shorter now)\n", name);
            flush();
            seen = 0;
        }
        if (size == seen) continue;
        int fd = open(name, OPEN_READ);
        static char piece[65536];
        i64 n;
        if (fd < 0) continue;
        file_seek(fd, seen, SEEK_SET);
        while ((n = read(fd, piece, sizeof(piece))) > 0) fd_write(1, piece, (size_t)n), seen += n;
        close(fd);
    }
    return status;
}
