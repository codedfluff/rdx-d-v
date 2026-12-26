/* gzip - make files smaller: gzip FILE makes FILE.gz of it (-d, or gunzip: back)
   Usage: gzip [-1 to -9] [-k] [-c] [-d] [-f] [files]
     -k  keep the file too    -c  write to standard output    -f  over an old FILE.gz
     without files: from standard input to standard output */
#include "deflate.h"
#include "inflate.h"
#include "tools.h"

int main(int argc, char **argv) {
    int level = 6, keep = 0, out = 0, back = 0, force = 0, status = 0, count = 0;
    char **files = must(calloc((size_t)argc + 1, sizeof(char *)));
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1]) {
            files[count++] = argv[i];
            continue;
        }
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f >= '1' && *f <= '9') level = *f - '0';
            else if (*f == 'k') keep = 1;
            else if (*f == 'c') out = 1;
            else if (*f == 'd') back = 1;
            else if (*f == 'f') force = 1;
            else {
                eprintf("usage: gzip [-1 to -9] [-k] [-c] [-d] [-f] [files]\n");
                return 1;
            }
        }
    }
    for (int i = 0; i < count || !i; i++) {
        const char *name = i < count && strcmp(files[i], "-") ? files[i] : NULL;
        size_t len, made_len;
        char *data = name && file_stat(name, NULL, NULL) == 1 ? NULL : read_all(name, &len);
        if (!data) {
            eprintf("gzip: %s: no such file\n", name);
            status = 1;
            continue;
        }
        unsigned char *made = NULL;
        if (back) {
            if (gzip_decompress((unsigned char *)data, len, &made, &made_len, (size_t)1 << 31) != 0) {
                eprintf("gzip: %s: not gzip data, or damaged\n", name ? name : "input");
                status = 1;
                continue;
            }
        } else made = must(gzip_compress((unsigned char *)data, len, level, &made_len));
        if (!name || out) {
            fd_write(1, made, made_len);
        } else {
            size_t n = strlen(name);
            char *to = must(malloc(n + 5));
            strcpy(to, name);
            if (!back) strcat(to, ".gz");
            else if (n > 3 && !strcmp(name + n - 3, ".gz")) to[n - 3] = 0;
            else if (n > 4 && !strcmp(name + n - 4, ".tgz")) strcpy(to + n - 4, ".tar");
            else {
                eprintf("gzip: %s: the name does not end with .gz (-c writes to standard output)\n", name);
                status = 1;
                continue;
            }
            if (!force && file_stat(to, NULL, NULL) >= 0) {
                eprintf("gzip: %s is there already (-f replaces it)\n", to);
                status = 1;
            } else if (file_write(to, made, made_len) != 0) {
                eprintf("gzip: %s: %s\n", to, last_error());
                status = 1;
            } else if (!keep) file_delete(name);
            free(to);
        }
        free(made);
        free(data);
    }
    return status;
}
