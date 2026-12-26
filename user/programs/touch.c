/* touch - make empty files, and say of those that are there that they were
   changed just now.
   Usage: touch [-c] [-r FILE] [-d SECONDS] <file>...
     -c  make none   -r  as old as that file   -d  that many seconds after 1970 */
#include "rdx.h"

int main(int argc, char **argv) {
    int i = 1, make = 1, status = 0;
    u64 when = time_now();
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-c")) make = 0;
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) {
            if (file_stat(argv[++i], NULL, &when) < 0) {
                eprintf("touch: %s: no such file\n", argv[i]);
                return 1;
            }
        } else if (!strcmp(argv[i], "-d") && i + 1 < argc) {
            when = 0;
            for (const char *s = argv[++i]; *s >= '0' && *s <= '9'; s++) when = when * 10 + (u64)(*s - '0');
        } else {
            eprintf("touch: there is no option %s\n", argv[i]);
            return 1;
        }
    }
    if (i >= argc) {
        eprintf("usage: touch [-c] [-r FILE] [-d SECONDS] <file>...\n");
        return 1;
    }
    for (; i < argc; i++) {
        if (file_stat(argv[i], NULL, NULL) < 0 && (!make || file_write(argv[i], "", 0) != 0)) {
            if (make) eprintf("touch: %s: %s\n", argv[i], last_error()), status = 1;
            continue;
        }
        if (file_set_time(argv[i], when) != 0) {
            eprintf("touch: %s: %s\n", argv[i], last_error());
            status = 1;
        }
    }
    return status;
}
