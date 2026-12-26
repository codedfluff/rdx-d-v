/* strings - the readable parts of any file (4 letters and more; -n N). */
#include "tools.h"

int main(int argc, char **argv) {
    int least = 4, i = 1, status = 0;
    if (argc > 2 && !strcmp(argv[1], "-n")) least = atoi(argv[2]), i = 3;
    for (int first = i; i < argc || i == first; i++) {
        size_t len;
        char *data = read_all(i < argc ? argv[i] : NULL, &len);
        if (!data) {
            eprintf("strings: %s: no such file\n", argv[i]);
            status = 1;
            continue;
        }
        size_t from = 0;
        for (size_t k = 0; k <= len; k++) {
            if (k < len && ((data[k] >= 32 && data[k] < 127) || data[k] == '\t')) continue;
            if (k - from >= (size_t)least) printf("%.*s\n", (int)(k - from), data + from);
            from = k + 1;
        }
        free(data);
    }
    return status;
}
