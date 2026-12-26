/* stat - what is known about files: kind, size, when it was changed.
   -c FORMAT: %n name, %s size, %y when, %Y the same in seconds since 1970, %F kind */
#include "rdx.h"

int main(int argc, char **argv) {
    const char *format = NULL;
    int i = 1, status = 0;
    if (argc > 2 && !strcmp(argv[1], "-c")) format = argv[2], i = 3;
    if (i >= argc) {
        eprintf("usage: stat [-c FORMAT] FILES\n");
        return 1;
    }
    for (; i < argc; i++) {
        i64 size = 0;
        u64 changed = 0;
        int kind = file_stat(argv[i], &size, &changed);
        if (kind < 0) {
            eprintf("stat: %s: no such file\n", argv[i]);
            status = 1;
            continue;
        }
        char when[20] = "unknown";
        if (changed) format_time((u64)((i64)changed + 60 * time_zone_minutes()), when);
        const char *what = kind ? "directory" : size ? "regular file" : "regular empty file";
        if (!format) {
            printf("  File: %s\n  Kind: %s\n  Size: %lld bytes\nChange: %s\n", argv[i], what, kind ? 0 : size, when);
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
            default: putchar(*f);
            }
        }
        putchar('\n');
    }
    return status;
}
