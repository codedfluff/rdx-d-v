/* volume - show or set how loud RDX is: volume, volume 40, volume +10,
   volume -10, volume mute, volume unmute. */
#include "rdx.h"

static int setting(const char *text, const char *name) {
    const char *at = strstr(text, name);
    return at ? atoi(at + strlen(name)) : -1;
}

int main(int argc, char **argv) {
    char *text = read_all("/proc/settings", NULL);
    int volume = text ? setting(text, "sound.volume=") : -1, muted = text ? setting(text, "sound.muted=") : 0;
    if (volume < 0) return 1;
    if (argc == 2) {
        const char *a = argv[1];
        if (!strcmp(a, "mute")) muted = 1;
        else if (!strcmp(a, "unmute")) muted = 0;
        else if ((a[0] >= '0' && a[0] <= '9') || ((a[0] == '+' || a[0] == '-') && a[1] >= '0' && a[1] <= '9')) {
            int n = atoi(a[0] == '+' ? a + 1 : a);
            volume = a[0] == '+' || a[0] == '-' ? volume + n : n;
            volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
            muted = 0;
        } else argc = 3;
        char line[64];
        snprintf(line, sizeof(line), "sound.volume=%d\nsound.muted=%d\n", volume, muted);
        if (argc == 2 && file_write("/proc/settings", line, strlen(line)) < 0) {
            eprintf("volume: could not change it\n");
            return 1;
        }
    }
    if (argc > 2) {
        eprintf("usage: volume [0-100 | +N | -N | mute | unmute]\n");
        return 1;
    }
    printf("volume %d%%%s\n", volume, muted ? ", muted" : "");
    return 0;
}
