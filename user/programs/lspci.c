/* lspci - list the PCI devices in the computer, and the driver RDX runs
   each one with (from /proc/pci).

   Usage: lspci [-n]     (-n: also the vendor:device and class numbers) */
#include "rdx.h"

/* Print text, then spaces up to `width` (printf here has no widths). */
static void column(const char *text, int width) {
    int n = (int)strlen(text);
    printf("%s", text);
    for (int i = n; i < width; i++) printf(" ");
    printf(" ");
}

int main(int argc, char **argv) {
    int numbers = argc > 1 && strcmp(argv[1], "-n") == 0;
    size_t len = 0;
    char *text = read_all("/proc/pci", &len);
    if (!text) {
        eprintf("lspci: cannot read /proc/pci\n");
        return 1;
    }
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        /* slot, vendor:device, class, driver, maker, name, kind */
        char *f[7] = {0};
        int n = 0;
        for (char *p = line; n < 7;) {
            f[n++] = p;
            char *tab = strchr(p, '\t');
            if (!tab) break;
            *tab = 0;
            p = tab + 1;
        }
        if (n == 7) {
            char what[96];
            snprintf(what, sizeof(what), "%s %s", f[4], f[5]);
            column(f[0], 8);
            column(f[6], 24);
            column(what, 44);
            printf("%s", strcmp(f[3], "none") == 0 ? "-" : f[3]);
            if (numbers) printf("  [%s class %s]", f[1], f[2]);
            printf("\n");
        }
        if (!end) break;
        line = end + 1;
    }
    free(text);
    return 0;
}
