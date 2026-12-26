/* mktemp - make an empty file (-d: a folder) with a name nobody else has, and
   say its name. mktemp work.XXXXXX: like this, in this folder. */
#include "rdx.h"

int main(int argc, char **argv) {
    int folder = argc > 1 && !strcmp(argv[1], "-d");
    char path[300];
    snprintf(path, sizeof(path), "%s", argc > 1 + folder ? argv[1 + folder] : "/tmp/tmp.XXXXXX");
    if (argc <= 1 + folder && file_stat("/tmp", NULL, NULL) != 1) mkdir("/tmp"), file_set_mode("/tmp", 01777);
    size_t n = strlen(path), from = n;
    while (from && path[from - 1] == 'X') from--;
    if (n - from < 3) {
        eprintf("mktemp: the name should end with XXXXXX\n");
        return 1;
    }
    for (int tries = 0; tries < 100; tries++) {
        for (size_t i = from; i < n; i++) {
            unsigned char c;
            getrandom(&c, 1);
            path[i] = "abcdefghijklmnopqrstuvwxyz0123456789"[c % 36];
        }
        if (file_stat(path, NULL, NULL) >= 0) continue;
        if ((folder ? mkdir(path) : (int)file_write(path, "", 0)) != 0) break;
        file_set_mode(path, folder ? 0700 : 0600); /* (nobody else's business) */
        puts(path);
        return 0;
    }
    eprintf("mktemp: %s: %s\n", path, last_error());
    return 1;
}
