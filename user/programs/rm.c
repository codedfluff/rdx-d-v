/* rm - delete files, or directories with -r.
   Usage: rm [-r] [-f] [-v] <file>...    -f no complaint if there is no such file
                                         -v say what goes */
#include "rdx.h"

int main(int argc, char **argv) {
    int recursive = 0, force = 0, tell = 0, status = 0, targets = 0, no_more = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] && !no_more) {
            if (!strcmp(argv[i], "--")) no_more = 1;
            else
                for (const char *f = argv[i] + 1; *f; f++) {
                    if (*f == 'r' || *f == 'R') recursive = 1;
                    else if (*f == 'f') force = 1;
                    else if (*f == 'v') tell = 1;
                    else {
                        eprintf("rm: there is no option -%c\n", *f);
                        return 2;
                    }
                }
            continue;
        }
        targets++;
        const char *name = argv[i], *last = strrchr(name, '/');
        last = last ? last + 1 : name;
        if (!strcmp(last, ".") || !strcmp(last, "..")) {
            eprintf("rm: not the folder this is in: %s\n", name);
            status = 1;
            continue;
        }
        file_info f; /* (of a link itself: what it leads to stays) */
        int kind = file_look(name, &f, 0) ? -1 : f.kind == KIND_FOLDER;
        if (kind < 0) {
            if (force) continue;
            eprintf("rm: %s: no such file%s\n", name, recursive ? "" : " (use -r for a directory)");
            status = 1;
        } else if (kind == 1 && !recursive && rmdir(name) != 0) {
            eprintf("rm: %s: is a directory (use -r)\n", name);
            status = 1;
        } else if (kind == 0 ? file_delete(name) != 0 : recursive && syscall(42, (i64)name, 1, 0) != 0) {
            eprintf("rm: %s: %s\n", name, last_error());
            status = 1;
        } else if (tell) printf("%s is gone\n", name);
    }
    if (targets == 0 && !force) {
        eprintf("usage: rm [-r] [-f] [-v] <file>...\n");
        return 1;
    }
    return status;
}
