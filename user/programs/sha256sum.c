/* sha256sum - a file's checksum (SHA-256), to see whether two are the same.
   -c LIST: check the files of such a list. */
#include "tls.h"
#include "tools.h"

static int sum_of(const char *name, char hex[65]) {
    static unsigned char piece[65536];
    unsigned char out[32];
    sha256_ctx c;
    int fd = name && strcmp(name, "-") ? open(name, OPEN_READ) : 0;
    if (fd < 0) return -1;
    sha256_init(&c);
    i64 n;
    while ((n = read(fd, piece, sizeof(piece))) > 0) sha256_update(&c, piece, (size_t)n);
    sha256_final(&c, out);
    if (fd) close(fd);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", out[i]);
    return n < 0 ? -1 : 0;
}

int main(int argc, char **argv) {
    char hex[65];
    int status = 0;
    if (argc > 1 && !strcmp(argv[1], "-c")) {
        line_reader r;
        char *line;
        size_t len;
        if (lines_open(&r, argc > 2 ? argv[2] : NULL) != 0) {
            eprintf("sha256sum: %s: no such file\n", argv[2]);
            return 1;
        }
        while (lines_next(&r, &line, &len)) {
            if (len < 67) continue;
            const char *name = line + 66;
            int ok = sum_of(name, hex) == 0 && !strncasecmp(hex, line, 64);
            printf("%s: %s\n", name, ok ? "OK" : "FAILED");
            status |= !ok;
        }
        return status;
    }
    for (int i = 1; i < argc || i == 1; i++) {
        if (sum_of(i < argc ? argv[i] : NULL, hex) != 0) {
            eprintf("sha256sum: %s: no such file\n", argv[i]);
            status = 1;
        } else printf("%s  %s\n", hex, i < argc ? argv[i] : "-");
    }
    return status;
}
