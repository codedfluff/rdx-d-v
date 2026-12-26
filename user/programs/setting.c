/* setting - the machine's settings (/proc/settings).
   Usage: setting                 all of them
          setting NAME            one
          setting NAME=VALUE...   change some, all or none (the network, the
                                  clock and the disk: sudo setting ...) */
#include "tools.h"

int main(int argc, char **argv) {
    size_t n = 0;
    char text[2000];
    if (argc == 1) return print_file("/proc/settings");
    if (argc == 2 && !strchr(argv[1], '=')) {
        char *all = read_all("/proc/settings", NULL);
        size_t k = strlen(argv[1]);
        for (char *line = all; line && *line;) {
            char *end = strchr(line, '\n');
            if (end) *end = 0;
            if (!strncmp(line, argv[1], k) && line[k] == '=') return puts(line + k + 1), 0;
            line = end ? end + 1 : NULL;
        }
        return eprintf("setting: there is no setting %s\n", argv[1]), 1;
    }
    for (int i = 1; i < argc; i++) {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s\n", argv[i]);
        if (n >= sizeof(text)) return eprintf("setting: that is too much at once\n"), 1;
    }
    if (file_write("/proc/settings", text, n) < 0) return eprintf("setting: %s\n", last_error()), 1;
    return 0;
}
