/* dirname - a path without its last part: dirname /docs/a.txt prints /docs */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        eprintf("usage: dirname PATHS\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        char *s = argv[i];
        size_t n = strlen(s);
        while (n > 1 && s[n - 1] == '/') n--;
        while (n && s[n - 1] != '/') n--;
        while (n > 1 && s[n - 1] == '/') n--;
        s[n] = 0;
        puts(n ? s : ".");
    }
    return 0;
}
