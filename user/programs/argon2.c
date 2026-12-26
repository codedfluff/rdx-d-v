/* argon2 - a password's slow hash (Argon2id).
   Usage: argon2 PASSWORD                     as accounts keep it, with a new salt
          argon2 PASSWORD KEPT                does it fit?
          argon2 PASSWORD SALT KIB TIMES LANES LENGTH    just the hash, in hex */
#include "argon2.h"

int main(int argc, char **argv) {
    char text[PASSWORD_ROOM];
    if (argc == 2) {
        u64 start = time_us();
        if (password_hash(argv[1], text) != 0) return eprintf("argon2: out of memory\n"), 1;
        puts(text);
        eprintf("%llu ms\n", (time_us() - start) / 1000);
        return 0;
    }
    if (argc == 3) {
        int fits = password_fits(argv[1], argv[2]);
        puts(fits ? "it fits" : "it does not fit");
        return !fits;
    }
    if (argc != 7) return eprintf("usage: argon2 PASSWORD [KEPT], or argon2 PASSWORD SALT KIB TIMES LANES LENGTH\n"), 2;
    unsigned char out[1024];
    size_t len = (size_t)atoi(argv[6]);
    if (len > sizeof(out) || argon2id(argv[1], strlen(argv[1]), argv[2], strlen(argv[2]), (unsigned)atoi(argv[3]), (unsigned)atoi(argv[4]), (unsigned)atoi(argv[5]), NULL, 0, NULL, 0, out, len) != 0)
        return eprintf("argon2: that cannot be done\n"), 1;
    for (size_t i = 0; i < len; i++) printf("%02x", out[i]);
    putchar('\n');
    return 0;
}
