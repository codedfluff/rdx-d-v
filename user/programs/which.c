/* which - where a program is: which ls prints /ls.exe. (-a: all of that name)
   For what the shell does itself, ask it: type cd */
#include "rdx.h"

int main(int argc, char **argv) {
    int all = argc > 1 && !strcmp(argv[1], "-a"), missing = 0;
    if (argc < 2 + all) {
        eprintf("usage: which [-a] NAMES\n");
        return 2;
    }
    for (int i = 1 + all; i < argc; i++) {
        size_t len = strlen(argv[i]);
        const char *ending = len > 4 && !strcmp(argv[i] + len - 4, ".exe") ? "" : ".exe";
        int found = 0;
        char path[600];
        if (strchr(argv[i], '/')) {
            snprintf(path, sizeof(path), "%s%s", argv[i], ending);
            if ((found = file_stat(path, NULL, NULL) == 0)) puts(path);
        } else {
            const char *dirs = getenv("PATH");
            for (const char *d = dirs ? dirs : "/"; *d && (all || !found);) {
                size_t n = 0;
                while (d[n] && d[n] != ':') n++;
                if (n && n < 300) {
                    snprintf(path, sizeof(path), "%.*s%s%s%s", (int)n, d, d[n - 1] == '/' ? "" : "/", argv[i], ending);
                    if (file_stat(path, NULL, NULL) == 0) puts(path), found = 1;
                }
                d += n + (d[n] == ':');
            }
        }
        if (!found) {
            eprintf("which: there is no program %s\n", argv[i]);
            missing = 1;
        }
    }
    return missing;
}
