/* stat - what is known about files: kind, size, when it was changed.
   -c FORMAT: %n name, %s size, %y when, %Y the same in seconds since 1970, %F kind,
   %a rights (644), %A the same as rw-r--r--, %U owner, %u its number, %G and %g the group, %N name and where a link leads */
#include "rdx.h"
#include "accounts.h"

int main(int argc, char **argv) {
    const char *format = NULL;
    int i = 1, status = 0;
    if (argc > 2 && !strcmp(argv[1], "-c")) format = argv[2], i = 3;
    if (i >= argc) {
        eprintf("usage: stat [-c FORMAT] FILES\n");
        return 1;
    }
    for (; i < argc; i++) {
        file_info f0;
        if (file_look(argv[i], &f0, 0) != 0) {
            eprintf("stat: %s: no such file\n", argv[i]);
            status = 1;
            continue;
        }
        i64 size = f0.size;
        u64 changed = f0.changed;
        int kind = f0.kind == KIND_FOLDER;
        char when[20] = "unknown", rights[11] = "-rwxrwxrwx", leads[LINK_ROOM] = "", owner[32], group[32];
        rights[0] = "?-dl"[f0.kind & 3];
        for (int k = 0; k < 9; k++)
            if (!(f0.mode >> (8 - k) & 1)) rights[1 + k] = '-';
        if (f0.kind == KIND_LINK) file_link_target(argv[i], leads, sizeof(leads));
        if (changed) format_time((u64)((i64)changed + 60 * time_zone_minutes()), when);
        const char *what = f0.kind == KIND_LINK ? "symbolic link" : kind ? "directory" : size ? "regular file" : "regular empty file";
        if (!format) {
            printf("  File: %s%s%s\n  Kind: %s\n  Size: %lld bytes\nRights: %03o %s\n Owner: %s, group %s\nChange: %s\n", argv[i], *leads ? " -> " : "", leads, what,
                   kind ? 0 : size, f0.mode, rights + 1, account_name((int)f0.owner, owner), group_name((int)f0.group, group), when);
            continue;
        }
        for (const char *f = format; *f; f++) {
            if (*f != '%' || !f[1]) {
                putchar(*f);
                continue;
            }
            switch (*++f) {
            case 'n': printf("%s", argv[i]); break;
            case 's': printf("%lld", kind ? 0 : size); break;
            case 'y': printf("%s", when); break;
            case 'Y': printf("%llu", changed); break;
            case 'F': printf("%s", what); break;
            case 'a': printf("%o", f0.mode); break;
            case 'A': printf("%s", rights); break;
            case 'U': printf("%s", account_name((int)f0.owner, owner)); break;
            case 'u': printf("%u", f0.owner); break;
            case 'G': printf("%s", group_name((int)f0.group, group)); break;
            case 'g': printf("%u", f0.group); break;
            case 'N': printf("%s%s%s", argv[i], *leads ? " -> " : "", leads); break;
            default: putchar(*f);
            }
        }
        putchar('\n');
    }
    return status;
}
