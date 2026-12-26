/* split - cut a file into several: split -l 1000 FILE [PREFIX] (lines), or -b 10M
   (bytes; K, M and G work). They are called xaa, xab... ; cat x* puts them together. */
#include "tools.h"

int main(int argc, char **argv) {
    i64 lines = 1000, bytes = 0;
    const char *names[2] = {NULL, "x"};
    int given = 0;
    for (int i = 1; i < argc; i++) {
        if ((!strcmp(argv[i], "-l") || !strcmp(argv[i], "-b")) && i + 1 < argc) {
            const char *s = argv[++i];
            i64 v = 0;
            for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0');
            v <<= *s == 'K' || *s == 'k' ? 10 : *s == 'M' || *s == 'm' ? 20 : *s == 'G' ? 30 : 0;
            if (argv[i - 1][1] == 'l') lines = v;
            else bytes = v;
        } else if (given < 2) names[given++] = argv[i];
    }
    if (lines < 1 || bytes < 0) {
        eprintf("usage: split [-l LINES | -b BYTES] [FILE [PREFIX]]\n");
        return 1;
    }
    int in = names[0] && strcmp(names[0], "-") ? open(names[0], OPEN_READ) : 0, out = -1, number = 0;
    if (in < 0) {
        eprintf("split: %s: no such file\n", names[0]);
        return 1;
    }
    static char piece[65536];
    i64 n, left = 0;
    while ((n = read(in, piece, sizeof(piece))) > 0) {
        for (i64 at = 0; at < n;) {
            if (!left) {
                char name[300];
                if (out >= 0) close(out);
                if (number == 26 * 26) {
                    eprintf("split: that would be more than %d files\n", number);
                    return 1;
                }
                snprintf(name, sizeof(name), "%s%c%c", names[1], 'a' + number / 26, 'a' + number % 26);
                number++;
                out = open(name, OPEN_WRITE);
                if (out < 0) {
                    eprintf("split: %s: %s\n", name, last_error());
                    return 1;
                }
                left = bytes ? bytes : lines;
            }
            i64 end = at;
            if (bytes) {
                end = n - at > left ? at + left : n;
                left -= end - at;
            } else
                while (end < n && left) left -= piece[end++] == '\n';
            if (fd_write(out, piece + at, (size_t)(end - at)) < 0) {
                eprintf("split: %s\n", last_error());
                return 1;
            }
            at = end;
        }
    }
    if (out >= 0) close(out);
    return 0;
}
