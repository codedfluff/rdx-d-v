/* readlink - where a link leads. Usage: readlink <link>... */
#include "rdx.h"

int main(int argc, char **argv) {
    int status = 0;
    if (argc < 2) {
        eprintf("usage: readlink <link>...\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        char to[LINK_ROOM];
        if (file_link_target(argv[i], to, sizeof(to)) < 0) status = 1; /* (silent, as scripts expect it) */
        else puts(to);
    }
    return status;
}
