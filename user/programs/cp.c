/* cp - copy a file, under a new name or into a folder. */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc != 3) {
        printf("usage: cp <file> <new name or folder>\n");
        return 1;
    }
    size_t len;
    char *data = read_all(argv[1], &len);
    if (!data) {
        printf("cp: %s: no such file\n", argv[1]);
        return 1;
    }
    char to[300];
    const char *slash = strrchr(argv[1], '/');
    if (file_stat(argv[2], NULL, NULL) == 1) snprintf(to, sizeof(to), "%s/%s", argv[2], slash ? slash + 1 : argv[1]);
    else snprintf(to, sizeof(to), "%s", argv[2]);
    if (strcmp(argv[1], to) == 0) {
        printf("cp: the two names are the same\n");
        return 1;
    }
    if (file_write(to, data, len) != 0) {
        printf("cp: %s: %s\n", to, last_error());
        return 1;
    }
    return 0;
}
