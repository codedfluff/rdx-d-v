/* wc - count lines, words and bytes of a file or of standard input.
   -l, -w or -c prints just that one number. */
#include "rdx.h"

static char piece[65536];

int main(int argc, char **argv) {
    char only = 0;
    const char *name = NULL;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) only = argv[i][1];
        else name = argv[i];
    }
    int fd = name ? open(name, OPEN_READ) : 0;
    if (fd < 0) {
        printf("wc: %s: no such file\n", name);
        return 1;
    }
    i64 lines = 0, words = 0, len = 0, n;
    int in_word = 0;
    while ((n = read(fd, piece, sizeof(piece))) > 0) {
        len += n;
        for (i64 i = 0; i < n; i++) {
            char c = piece[i];
            if (c == '\n') lines++;
            int space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
            if (!space && !in_word) words++;
            in_word = !space;
        }
    }
    if (n < 0) {
        printf("wc: %s: %s\n", name ? name : "input", last_error());
        return 1;
    }
    if (only == 'l') printf("%lld\n", lines);
    else if (only == 'w') printf("%lld\n", words);
    else if (only == 'c') printf("%lld\n", len);
    else printf("%lld lines, %lld words, %lld bytes\n", lines, words, len);
    return 0;
}
