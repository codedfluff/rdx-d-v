/* ln - make a link: a file that stands for another path.
   Usage: ln -s [-f] [-v] <where it leads> [name of the link, or a folder for it]
     -f  over a link or file that is there already   -v  say what is made
   A path that does not begin with / is counted from the link's folder.
   (Every link in RDX is a symbolic one; a file has one name.) */
#include "tools.h"

int main(int argc, char **argv) {
    int symbolic = 0, force = 0, tell = 0, count = 0, no_more = 0, status = 0;
    char **names = must(calloc((size_t)argc + 1, sizeof(char *)));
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
            if (*f == 's') symbolic = 1;
            else if (*f == 'f') force = 1;
            else if (*f == 'v') tell = 1;
            else if (*f != 'n') {
                eprintf("ln: there is no option -%c\n", *f);
                return 2;
            }
        }
    }
    if (!count) {
        eprintf("usage: ln -s [-f] [-v] <where it leads> [name of the link]\n");
        return 2;
    }
    if (!symbolic) {
        eprintf("ln: a file has one name in RDX; ln -s makes a link to it\n");
        return 1;
    }
    char *to = count > 1 ? names[--count] : ".";
    int into = file_stat(to, NULL, NULL) == 1;
    if (count > 1 && !into) {
        eprintf("ln: %s: no such directory\n", to);
        return 1;
    }
    for (int i = 0; i < count; i++) {
        size_t n = strlen(names[i]);
        while (n > 1 && names[i][n - 1] == '/') n--;
        size_t from = n;
        while (from && names[i][from - 1] != '/') from--;
        char *last = must(calloc(1, n - from + 1));
        memcpy(last, names[i] + from, n - from);
        char *place = into ? path_join(to, last) : to;
        file_info there;
        if (force && file_look(place, &there, 0) == 0 && there.kind != KIND_FOLDER) file_delete(place);
        if (file_link(names[i], place) != 0) {
            eprintf("ln: %s: %s\n", place, last_error());
            status = 1;
        } else if (tell) printf("%s -> %s\n", place, names[i]);
        if (into) free(place);
        free(last);
    }
    return status;
}
