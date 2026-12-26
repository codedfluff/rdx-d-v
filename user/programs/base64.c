/* base64 - any data as plain letters (base64 FILE), and back (base64 -d FILE).
   -w N: lines of N letters (76; 0: one line) */
#include "tools.h"

int main(int argc, char **argv) {
    static const char LETTERS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int back = 0, width = 76;
    const char *name = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d")) back = 1;
        else if (!strcmp(argv[i], "-w") && i + 1 < argc) width = atoi(argv[++i]);
        else if (!strncmp(argv[i], "-w", 2)) width = atoi(argv[i] + 2);
        else name = argv[i];
    }
    size_t len, n = 0;
    unsigned char *in = (unsigned char *)read_all(name && strcmp(name, "-") ? name : NULL, &len);
    if (!in) {
        eprintf("base64: %s: no such file\n", name);
        return 1;
    }
    char *out = must(malloc(len * 2 + 16));
    if (back) {
        unsigned bits = 0;
        int have = 0;
        for (size_t i = 0; i < len && in[i] != '='; i++) {
            const char *at = in[i] ? strchr(LETTERS, in[i]) : NULL;
            if (!at) {
                if (strchr(" \r\n\t", in[i])) continue;
                flush();
                fd_write(1, out, n);
                eprintf("base64: this is not base64\n");
                return 1;
            }
            bits = bits << 6 | (unsigned)(at - LETTERS);
            if ((have += 6) >= 8) out[n++] = (char)(bits >> (have -= 8));
        }
    } else {
        int column = 0;
        for (size_t i = 0; i < len; i += 3) {
            unsigned v = (unsigned)in[i] << 16 | (i + 1 < len ? (unsigned)in[i + 1] << 8 : 0) | (i + 2 < len ? in[i + 2] : 0);
            for (int k = 0; k < 4; k++) {
                out[n++] = i + (size_t)k > len ? '=' : LETTERS[v >> (18 - 6 * k) & 63];
                if (width > 0 && ++column == width) out[n++] = '\n', column = 0;
                if (n + 8 > len * 2 + 16) fd_write(1, out, n), n = 0;
            }
        }
        if (column || (!width && len)) out[n++] = '\n';
    }
    fd_write(1, out, n);
    return 0;
}
