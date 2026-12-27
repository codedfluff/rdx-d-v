/* volume - show or set how loud RDX is: volume, volume 40, volume +10,
   volume -10, volume mute, volume unmute. volume music 50 (or mute, unmute)
   is for that program alone. */
#include "rdx.h"

static int setting(const char *text, const char *name) {
    const char *at = strstr(text, name);
    return at ? atoi(at + strlen(name)) : -1;
}

int main(int argc, char **argv) {
    char *text = read_all("/proc/settings", NULL);
    int volume = text ? setting(text, "sound.volume=") : -1, muted = text ? setting(text, "sound.muted=") : 0;
    if (volume < 0) return 1;
    if (argc == 3) { /* one program's */
        char line[100], want[50];
        const char *a = argv[2], *list = text ? strstr(text, "sound.programs=") : NULL, *at = NULL;
        int now = 100, off = !strcmp(a, "mute");
        snprintf(want, sizeof(want), "%s:", argv[1]);
        for (const char *p = list ? list + 15 : NULL; p && *p && *p != '\n'; p++)
            if ((p[-1] == '=' || p[-1] == ',') && !strncmp(p, want, strlen(want))) at = p + strlen(want);
        if (at) now = atoi(at);
        if (a[0] == '+' || a[0] == '-') now += atoi(a[0] == '+' ? a + 1 : a);
        else if (a[0] >= '0' && a[0] <= '9') now = atoi(a);
        else if (!off && strcmp(a, "unmute")) {
            eprintf("usage: volume [PROGRAM] [0-100 | +N | -N | mute | unmute]\n");
            return 1;
        }
        now = now < 0 ? 0 : now > 100 ? 100 : now;
        snprintf(line, sizeof(line), "sound.program=%s:%d%s\n", argv[1], now, off ? "m" : "");
        if (file_write("/proc/settings", line, strlen(line)) != 0) {
            eprintf("volume: %s\n", last_error());
            return 1;
        }
        printf("volume of %s %d%%%s\n", argv[1], now, off ? ", muted" : "");
        return 0;
    }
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
