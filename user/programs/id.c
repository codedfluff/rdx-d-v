/* id - who a program would run as: user and group, with their numbers.
   Usage: id [-u|-g|-un|-gn] [NAME] */
#include "accounts.h"

int main(int argc, char **argv) {
    char u[32], g[32];
    int user = user_id(), group = user_group(), i = argc > 1 && argv[1][0] == '-' ? 2 : 1;
    if (i < argc) {
        account a;
        if (account_find(argv[i], &a) != 0) return eprintf("id: there is no account %s\n", argv[i]), 1;
        user = a.user, group = a.group;
    }
    const char *name = account_name(user, u), *in = group_name(group, g);
    if (i == 1) printf("uid=%d(%s) gid=%d(%s)\n", user, name, group, in);
    else if (strchr(argv[1], 'n')) puts(strchr(argv[1], 'g') ? in : name);
    else printf("%d\n", strchr(argv[1], 'g') ? group : user);
    return 0;
}
