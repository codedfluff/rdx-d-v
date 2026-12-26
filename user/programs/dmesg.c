/* dmesg - the kernel's log: what RDX printed while starting, then its own
   reports ([net], [usb], [settings], [crash], ...), each with the time
   since boot.

   Usage: dmesg [text]    only the lines containing text (any case)

   The same as cat /proc/log; the Log viewer (logview) shows it in a window. */
#include "rdx.h"

static int contains(const char *hay, const char *needle) {
    for (; *hay; hay++) {
        int i = 0;
        while (needle[i] && hay[i] && (hay[i] | 0x20) == (needle[i] | 0x20)) i++;
        if (!needle[i]) return 1;
    }
    return !needle[0];
}

int main(int argc, char **argv) {
    size_t len = 0;
    char *text = read_all("/proc/log", &len);
    if (!text) {
        eprintf("dmesg: cannot read /proc/log\n");
        return 1;
    }
    const char *want = argc > 1 ? argv[1] : "";
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (contains(line, want)) printf("%s\n", line);
        if (!end) break;
        line = end + 1;
    }
    free(text);
    return 0;
}
