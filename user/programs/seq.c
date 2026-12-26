/* seq - print a run of numbers: seq 5, seq 3 9, or seq 10 -2 0 (in steps).
   -s TEXT  that between them, and not new lines   -w  all of the same width */
#include "rdx.h"

static int width_of(i64 v) {
    char s[24];
    return snprintf(s, sizeof(s), "%lld", v);
}

int main(int argc, char **argv) {
    const char *between = "\n";
    int wide = 0, i = 1;
    for (; i < argc && argv[i][0] == '-' && (argv[i][1] == 's' || argv[i][1] == 'w'); i++) {
        if (argv[i][1] == 'w') wide = 1;
        else if (argv[i][2]) between = argv[i] + 2;
        else if (i + 1 < argc) between = argv[++i];
    }
    int count = argc - i;
    if (count < 1 || count > 3) {
        eprintf("usage: seq [-s TEXT] [-w] [first [step]] <last>\n");
        return 1;
    }
    i64 n[3];
    for (int k = 0; k < count; k++) {
        const char *s = argv[i + k];
        int minus = *s == '-';
        if (minus) s++;
        n[k] = 0;
        const char *begin = s;
        for (; *s >= '0' && *s <= '9'; s++) n[k] = n[k] * 10 + (*s - '0');
        if (*s || s == begin) {
            eprintf("seq: %s is no whole number\n", argv[i + k]);
            return 1;
        }
        if (minus) n[k] = -n[k];
    }
    i64 first = count > 1 ? n[0] : 1, step = count > 2 ? n[1] : 1, last = n[count - 1];
    if (!step) {
        eprintf("seq: steps of 0 lead nowhere\n");
        return 1;
    }
    int width = 0, any = 0;
    if (wide) width = width_of(first) > width_of(last) ? width_of(first) : width_of(last);
    for (i64 v = first; step > 0 ? v <= last : v >= last; v += step, any = 1) {
        if (any) printf("%s", between);
        printf("%0*lld", width, v);
    }
    if (any) putchar('\n');
    return 0;
}
