/* chown - whose a file is.
   Usage: chown [-R] [-v] OWNER[:GROUP] <file>...    or :GROUP, for the group only
     -R what is in folders too   -v say what is changed */
#include "tools.h"
#include "accounts.h"

static int deep, tell, status;

static void change(const char *path, int owner, int group, int top) {
    file_info f;
    if (file_look(path, &f, top) != 0 || (f.kind != KIND_LINK && file_set_owner(path, owner, group) != 0)) {
        eprintf("chown: %s: %s\n", path, last_error());
        status = 1;
        return;
    }
    if (f.kind == KIND_LINK) return;
    if (tell) printf("%s\n", path);
    if (!deep || f.kind != KIND_FOLDER) return;
    int count;
    char **names = folder_names(path, &count);
    for (int i = 0; names && i < count; i++) {
        size_t n = strlen(names[i]);
        if (n && names[i][n - 1] == '/') names[i][n - 1] = 0;
        char *more = path_join(path, names[i]);
        change(more, owner, group, 0);
        free(more), free(names[i]);
    }
    free(names);
}

int main(int argc, char **argv) {
    int i = 1, owner = -1, group = -1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
        for (const char *f = argv[i] + 1; *f; f++) deep |= *f == 'R', tell |= *f == 'v';
    if (argc - i < 2) {
        eprintf("usage: chown [-R] [-v] OWNER[:GROUP] <file>...\n");
        return 1;
    }
    char *who = argv[i++], *colon = strchr(who, ':');
    if (colon) *colon++ = 0;
    if (*who && (owner = account_number(who)) < 0) return eprintf("chown: there is no account %s\n", who), 1;
    if (colon && *colon && (group = group_number(colon)) < 0) return eprintf("chown: there is no group %s\n", colon), 1;
    for (; i < argc; i++) change(argv[i], owner, group, 1);
    return status;
}
