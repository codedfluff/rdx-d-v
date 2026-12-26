/* chmod - who may do what with a file.
   Usage: chmod [-R] [-v] MODE <file>...     -R what is in folders too, -v say what is changed
     MODE: three digits, for the owner, the group and everybody else, each the
     sum of 4 (read), 2 (write) and 1 (run; for a folder: go through it): 640.
     Or what is to change: u+x  go-w  a=r  u=rw,go=r  (u owner, g group,
     o others, a all; X: run, but only for folders and what somebody may run) */
#include "tools.h"

static int deep, tell, status;

/* What `mode` becomes, or -1 if this is no way to say it. */
static int changed(const char *how, int mode, int is_folder) {
    if (*how >= '0' && *how <= '7') {
        int v = 0;
        for (; *how >= '0' && *how <= '7'; how++) v = v * 8 + (*how - '0');
        return *how || v > 07777 ? -1 : v;
    }
    for (;;) {
        int who = 0;
        for (; *how && strchr("ugoa", *how); how++) who |= *how == 'u' ? 0700 : *how == 'g' ? 0070 : *how == 'o' ? 0007 : 0777;
        if (!who) who = 0777;
        if (!*how || !strchr("+-=", *how)) return -1;
        while (*how && strchr("+-=", *how)) {
            char op = *how++;
            int bits = 0;
            for (; *how && strchr("rwxXst", *how); how++)
                bits |= *how == 'r' ? 0444 : *how == 'w' ? 0222 : *how == 'x' || (*how == 'X' && (is_folder || mode & 0111)) ? 0111 : 0;
            if (op == '+') mode |= bits & who;
            else if (op == '-') mode &= ~(bits & who);
            else mode = (mode & ~who) | (bits & who);
        }
        if (!*how) return mode;
        if (*how++ != ',') return -1;
    }
}

static void change(const char *path, const char *how, int top) {
    file_info f;
    if (file_look(path, &f, top) != 0) {
        eprintf("chmod: %s: %s\n", path, last_error());
        status = 1;
        return;
    }
    if (f.kind == KIND_LINK) return; /* (what it leads to is not in this folder) */
    int mode = changed(how, (int)f.mode, f.kind == KIND_FOLDER);
    if (file_set_mode(path, mode) != 0) {
        eprintf("chmod: %s: %s\n", path, last_error());
        status = 1;
    } else if (tell && mode != (int)f.mode) printf("%s: %03o, it was %03o\n", path, mode, f.mode);
    if (!deep || f.kind != KIND_FOLDER) return;
    int count;
    char **names = folder_names(path, &count);
    for (int i = 0; names && i < count; i++) {
        size_t n = strlen(names[i]);
        if (n && names[i][n - 1] == '/') names[i][n - 1] = 0;
        char *more = path_join(path, names[i]);
        change(more, how, 0);
        free(more), free(names[i]);
    }
    free(names);
}

int main(int argc, char **argv) {
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && (argv[i][1] == 'R' || argv[i][1] == 'v' || argv[i][1] == '-'); i++)
        for (const char *f = argv[i] + 1; *f; f++) deep |= *f == 'R', tell |= *f == 'v';
    if (argc - i < 2) {
        eprintf("usage: chmod [-R] [-v] MODE <file>...     (MODE: 644, u+x, go-w ...)\n");
        return 1;
    }
    const char *how = argv[i++];
    if (changed(how, 0, 0) < 0) {
        eprintf("chmod: %s: that is no mode (644, u+x, go-w ...)\n", how);
        return 1;
    }
    for (; i < argc; i++) change(argv[i], how, 1);
    return status;
}
