/* mv - rename or move a file or directory. Refuses to replace an existing
   file; into a directory, it keeps its name. */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc != 3) {
        printf("usage: mv <file> <new name>\n");
        return 1;
    }
    if (file_stat(argv[1], NULL, NULL) < 0) {
        printf("mv: %s: no such file\n", argv[1]);
        return 1;
    }
    if (strcmp(argv[1], argv[2]) == 0) {
        printf("mv: the two names are the same\n");
        return 1;
    }
    char to[256];
    int kind = file_stat(argv[2], NULL, NULL);
    const char *slash = strrchr(argv[1], '/');
    if (kind == 1) snprintf(to, sizeof(to), "%s/%s", strcmp(argv[2], "/") ? argv[2] : "", slash ? slash + 1 : argv[1]);
    else snprintf(to, sizeof(to), "%s", argv[2]);
    if (file_stat(to, NULL, NULL) >= 0) {
        printf("mv: a file with the new name already exists (rm it first)\n");
        return 1;
    }
    if (file_rename(argv[1], to) != 0) {
        printf("mv: %s\n", last_error());
        return 1;
    }
    return 0;
}
