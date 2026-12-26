/* mv - rename or move files and directories; into a directory they keep
   their names. A file that is there already is replaced.
   Usage: mv [-n] [-v] <file>... <new name or folder>
     -n  not over files that are there   -v say what is moved */
#include "tools.h"

int main(int argc, char **argv) {
    char **names = must(calloc((size_t)argc + 1, sizeof(char *)));
    int count = 0, no_replace = 0, tell = 0, status = 0, no_more = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1] || no_more) {
            names[count++] = argv[i];
            continue;
        }
        if (!strcmp(argv[i], "--")) {
            no_more = 1;
            continue;
        }
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f == 'n') no_replace = 1;
            else if (*f == 'v') tell = 1;
            else if (*f != 'f') {
                eprintf("mv: there is no option -%c\n", *f);
                return 2;
            }
        }
    }
    if (count < 2) {
        eprintf("usage: mv [-n] [-v] <file>... <new name or folder>\n");
        return 1;
    }
    char *to = names[count - 1];
    int into = file_stat(to, NULL, NULL) == 1;
    if (count > 2 && !into) {
        eprintf("mv: %s: no such directory\n", to);
        return 1;
    }
    for (int i = 0; i < count - 1; i++) {
        size_t n = strlen(names[i]);
        while (n > 1 && names[i][n - 1] == '/') names[i][--n] = 0;
        file_info f;
        int kind = file_look(names[i], &f, 0) ? -1 : f.kind == KIND_FOLDER;
        if (kind < 0) {
            eprintf("mv: %s: no such file\n", names[i]);
            status = 1;
            continue;
        }
        if (!strcmp(names[i], to)) {
            eprintf("mv: the two names are the same\n");
            status = 1;
            continue;
        }
        const char *slash = strrchr(names[i], '/');
        char *place = into ? path_join(to, slash ? slash + 1 : names[i]) : to;
        int there = file_stat(place, NULL, NULL);
        if (there < 0 || !no_replace) {
            if ((there == 0 && kind == 0 ? file_replace(names[i], place) : file_rename(names[i], place)) != 0) {
                eprintf("mv: %s: %s\n", place, last_error());
                status = 1;
            } else if (tell) printf("%s -> %s\n", names[i], place);
        }
        if (into) free(place);
    }
    return status;
}
