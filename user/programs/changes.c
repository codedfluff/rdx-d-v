/* changes - say what changes in a folder, as it happens
   Usage: changes [-d] [-n COUNT] [FOLDER]
     -d  also in the folders in it
     -n  end after so many changes (otherwise with Ctrl+C) */
#include "rdx.h"

int main(int argc, char **argv) {
    const char *folder = ".";
    int deep = 0, left = -1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d")) deep = 1;
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) left = atoi(argv[++i]);
        else if (argv[i][0] == '-' && argv[i][1]) {
            eprintf("usage: changes [-d] [-n COUNT] [FOLDER]\n");
            return 2;
        } else folder = argv[i];
    }
    int fd = file_watch(folder, deep);
    if (fd < 0) {
        eprintf("changes: %s: %s\n", folder, last_error());
        return 1;
    }
    char buf[4096], line[1200];
    size_t n = 0;
    for (;;) {
        i64 got = read(fd, buf, sizeof(buf));
        if (got <= 0) return 0;
        for (i64 i = 0; i < got; i++) {
            if (buf[i] != '\n') {
                if (n < sizeof(line) - 1) line[n++] = buf[i];
                continue;
            }
            line[n] = 0;
            n = 0;
            const char *says = line[0] == '+' ? "new     " : line[0] == '-' ? "gone    " : line[0] == '*' ? "changed " : "(much changed at once)";
            printf("%s%s\n", says, line[0] == '!' ? "" : line + 1);
            if (left > 0 && !--left) return 0;
        }
        flush();
    }
}
