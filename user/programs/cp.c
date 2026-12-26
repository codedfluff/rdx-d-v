/* cp - copy a file, under a new name or into a folder; several into a folder.
   Usage: cp [-r] [-n] [-u] [-p] [-v] <file>... <new name or folder>
     -r folders too (links in them stay links)   -n not over files that are there   -u only what is newer
     -p keep the time it was changed   -v say what is copied */
#include "tools.h"

static int recursive, no_replace, newer, keep_time, tell, status;

static void trouble(const char *name, const char *why) {
    eprintf("cp: %s: %s\n", name, why);
    status = 1;
}

/* 1 if it is the same place, however it is written. */
static int same_place(const char *a, const char *b) {
    char here[512], x[512], y[512];
    getcwd(here, sizeof(here));
    const char *names[2] = {a, b};
    char *full[2] = {x, y};
    for (int i = 0; i < 2; i++) {
        const char *slash = strrchr(names[i], '/');
        char folder[512];
        snprintf(folder, sizeof(folder), "%.*s", slash ? (int)(slash - names[i]) + 1 : 1, slash ? names[i] : ".");
        if (chdir(folder) != 0) return chdir(here), 0;
        getcwd(full[i], 512);
        chdir(here);
        size_t n = strlen(full[i]);
        snprintf(full[i] + n, 512 - n, "/%s", slash ? slash + 1 : names[i]);
    }
    return !strcmp(x, y);
}

static void copy(const char *from, const char *to) {
    file_info link;
    if (recursive && file_look(from, &link, 0) == 0 && link.kind == KIND_LINK) {
        char leads[LINK_ROOM];
        file_info old;
        int there = file_look(to, &old, 0) == 0;
        if (there && no_replace) return;
        if (there && old.kind != KIND_FOLDER) file_delete(to);
        if (file_link_target(from, leads, sizeof(leads)) < 0 || file_link(leads, to) != 0) trouble(to, last_error());
        else if (tell) printf("%s -> %s\n", from, to);
        return;
    }
    u64 when = 0, there = 0;
    int kind = file_stat(from, NULL, &when);
    if (kind < 0) {
        trouble(from, "no such file");
        return;
    }
    if (same_place(from, to)) {
        eprintf("cp: the two names are the same\n");
        status = 1;
        return;
    }
    if (kind == 1) {
        if (!recursive) {
            trouble(from, "is a directory (use -r)");
            return;
        }
        int count;
        char **inside = folder_names(from, &count); /* (read before the new one is made: it may be in here) */
        if (file_stat(to, NULL, NULL) != 1 && mkdir(to) != 0) {
            trouble(to, last_error());
            return;
        }
        for (int i = 0; i < count; i++) {
            size_t n = strlen(inside[i]);
            if (n && inside[i][n - 1] == '/') inside[i][n - 1] = 0;
            char *a = path_join(from, inside[i]), *b = path_join(to, inside[i]);
            copy(a, b);
            free(a), free(b), free(inside[i]);
        }
        free(inside);
        if (keep_time && when) file_set_time(to, when);
        return;
    }
    int old = file_stat(to, NULL, &there);
    if (old == 1) {
        trouble(to, "is a directory");
        return;
    }
    if (old == 0 && (no_replace || (newer && there >= when))) return;
    if (file_copy(from, to, NULL) != 0) {
        trouble(to, last_error());
        return;
    }
    if (keep_time && when) file_set_time(to, when);
    if (tell) printf("%s -> %s\n", from, to);
}

int main(int argc, char **argv) {
    char **names = must(calloc((size_t)argc + 1, sizeof(char *)));
    int count = 0, no_more = 0;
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
            if (*f == 'r' || *f == 'R') recursive = 1;
            else if (*f == 'a') recursive = keep_time = 1;
            else if (*f == 'n') no_replace = 1;
            else if (*f == 'u') newer = 1;
            else if (*f == 'p') keep_time = 1;
            else if (*f == 'v') tell = 1;
            else if (*f != 'f') {
                eprintf("cp: there is no option -%c\n", *f);
                return 2;
            }
        }
    }
    if (count < 2) {
        eprintf("usage: cp [-r] [-n] [-u] [-p] [-v] <file>... <new name or folder>\n");
        return 1;
    }
    char *to = names[count - 1];
    int into = file_stat(to, NULL, NULL) == 1;
    if (count > 2 && !into) {
        eprintf("cp: %s: no such directory\n", to);
        return 1;
    }
    for (int i = 0; i < count - 1; i++) {
        size_t n = strlen(names[i]);
        while (n > 1 && names[i][n - 1] == '/') names[i][--n] = 0;
        const char *slash = strrchr(names[i], '/');
        char *place = into ? path_join(to, slash ? slash + 1 : names[i]) : to;
        copy(names[i], place);
        if (into) free(place);
    }
    return status;
}
