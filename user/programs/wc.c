/* wc - count lines, words and bytes of files or of standard input.
   -l, -w, -c and -m (letters) print just that. In a pipeline the numbers
   stand alone, as other programs expect them. */
#include "rdx.h"

static char piece[65536];
static int want_lines, want_words, want_bytes, want_letters, plain;

static void show(i64 lines, i64 words, i64 bytes, i64 letters, const char *name, int several) {
    int wanted = want_lines + want_words + want_bytes + want_letters;
    if (!wanted && !plain) {
        printf("%lld lines, %lld words, %lld bytes", lines, words, bytes);
        if (several) printf("  %s", name);
        putchar('\n');
        return;
    }
    i64 v[] = {lines, words, letters, bytes};
    int on[] = {want_lines || !wanted, want_words || !wanted, want_letters, want_bytes || !wanted}, any = 0;
    for (int i = 0; i < 4; i++) {
        if (!on[i]) continue;
        if (wanted == 1) printf("%lld", v[i]);
        else printf(any ? " %7lld" : "%7lld", v[i]);
        any = 1;
    }
    if (name) printf(" %s", name);
    putchar('\n');
}

int main(int argc, char **argv) {
    int i = 1, status = 0;
    i64 all[4] = {0};
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f == 'l') want_lines = 1;
            else if (*f == 'w') want_words = 1;
            else if (*f == 'c') want_bytes = 1;
            else if (*f == 'm') want_letters = 1;
            else {
                eprintf("wc: there is no option -%c\n", *f);
                return 1;
            }
        }
    plain = !isatty(1);
    int several = argc - i > 1;
    for (int first = i; i < argc || i == first; i++) {
        const char *name = i < argc && strcmp(argv[i], "-") ? argv[i] : NULL;
        int fd = name ? open(name, OPEN_READ) : 0;
        if (fd < 0) {
            eprintf("wc: %s: no such file\n", name);
            status = 1;
            continue;
        }
        i64 lines = 0, words = 0, len = 0, letters = 0, n;
        int in_word = 0;
        while ((n = read(fd, piece, sizeof(piece))) > 0) {
            len += n;
            for (i64 k = 0; k < n; k++) {
                char c = piece[k];
                if (c == '\n') lines++;
                letters += (c & 0xC0) != 0x80;
                int space = c == ' ' || (c >= 9 && c <= 13);
                if (!space && !in_word) words++;
                in_word = !space;
            }
        }
        if (n < 0) {
            eprintf("wc: %s: %s\n", name ? name : "input", last_error());
            status = 1;
        }
        if (name) close(fd);
        show(lines, words, len, letters, i < argc ? argv[i] : NULL, several);
        all[0] += lines, all[1] += words, all[2] += len, all[3] += letters;
    }
    if (several) show(all[0], all[1], all[2], all[3], "total", 1);
    return status;
}
