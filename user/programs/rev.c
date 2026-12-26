/* rev - reverse each line of a file or of standard input. */
#include "rdx.h"

int main(int argc, char **argv) {
    int count;
    char *data = read_all(argc > 1 ? argv[1] : NULL, NULL);
    if (!data) {
        eprintf("rev: %s: no such file\n", argv[1]);
        return 1;
    }
    char **lines = split_lines(data, &count);
    for (int i = 0; i < count; i++) {
        for (i64 n = (i64)strlen(lines[i]), from; n > 0; n = from) { /* (a letter with its accents as it is) */
            from = utf8_prev(lines[i], n);
            for (i64 k = from; k < n; k++) putchar(lines[i][k]);
        }
        putchar('\n');
    }
    return 0;
}
