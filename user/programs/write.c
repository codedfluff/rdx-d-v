/* write - create or replace a file with one line of text.
   Usage: write <file> <text...>
   The text is taken as it was typed: the shell changes nothing in it. */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        eprintf("usage: write <file> <text>\n");
        return 1;
    }
    /* The text is everything after the file name, spacing and all. */
    const char *text = command_tail() + strlen(argv[1]);
    while (*text == ' ') text++;
    size_t len = strlen(text);
    char *data = malloc(len + 2);
    if (!data) return 1;
    memcpy(data, text, len);
    data[len] = '\n';
    const char *path = strncmp(argv[1], "~/", 2) ? argv[1] : home_path(argv[1] + 2);
    if (file_write(path, data, len + 1) != 0) {
        eprintf("write: %s: %s\n", argv[1], last_error());
        return 1;
    }
    return 0;
}
