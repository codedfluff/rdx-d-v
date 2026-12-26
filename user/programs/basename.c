/* basename - the last part of a path: basename /docs/a.txt prints a.txt;
   basename /docs/a.txt .txt prints a */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc < 2 || argc > 3) {
        eprintf("usage: basename PATH [ENDING]\n");
        return 1;
    }
    char *s = argv[1];
    size_t n = strlen(s);
    while (n > 1 && s[n - 1] == '/') s[--n] = 0;
    char *slash = strrchr(s, '/');
    if (slash && n > 1) s = slash + 1;
    n = strlen(s);
    size_t k = argc > 2 ? strlen(argv[2]) : 0;
    if (k && k < n && !strcmp(s + n - k, argv[2])) s[n - k] = 0;
    puts(s);
    return 0;
}
