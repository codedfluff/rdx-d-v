/* cmp - are two files the same? Says where they first differ. -s: say nothing.
   Ends with 0 if they are, 1 if not. */
#include "tools.h"

int main(int argc, char **argv) {
    int quiet = argc > 1 && !strcmp(argv[1], "-s");
    if (argc != 3 + quiet) {
        eprintf("usage: cmp [-s] FILE FILE\n");
        return 2;
    }
    char *data[2];
    size_t len[2];
    for (int i = 0; i < 2; i++) {
        const char *name = argv[1 + quiet + i];
        data[i] = read_all(strcmp(name, "-") ? name : NULL, &len[i]);
        if (!data[i]) {
            eprintf("cmp: %s: no such file\n", name);
            return 2;
        }
    }
    i64 line = 1;
    for (size_t i = 0; i < len[0] && i < len[1]; i++) {
        if (data[0][i] != data[1][i]) {
            if (!quiet) printf("%s %s differ: char %lld, line %lld\n", argv[1], argv[2], (i64)i + 1, line);
            return 1;
        }
        line += data[0][i] == '\n';
    }
    if (len[0] == len[1]) return 0;
    if (!quiet) eprintf("cmp: %s ends first, after byte %lld\n", argv[len[0] < len[1] ? 1 : 2], (i64)(len[0] < len[1] ? len[0] : len[1]));
    return 1;
}
