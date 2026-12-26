/* fsck - look the RDX disk over: is everything where it should be, and is
   what is in the files what was written? "fsck repair" puts it in order.
   (After a power cut RDX does the first part by itself when it starts.) */
#include "rdx.h"

int main(int argc, char **argv) {
    int repair = argc == 2 && !strcmp(argv[1], "repair");
    if (argc > 2 || (argc == 2 && !repair)) {
        printf("usage: fsck [repair]\n");
        return 1;
    }
    const char *ask = repair ? "disk.repair=1\n" : "disk.check=1\n";
    if (file_write("/proc/settings", ask, strlen(ask)) != 0) {
        printf("fsck: %s\n", last_error());
        return 1;
    }
    for (;;) {
        char *text = read_all("/proc/fsck", NULL);
        if (!text) return 1;
        if (strcmp(text, "checking\n")) {
            printf("%s", text);
            return strstr(text, "in order") || strstr(text, "Repaired.") ? 0 : 1;
        }
        free(text);
        sleep_ms(50);
    }
}
