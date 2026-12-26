/* watch - run something again and again and show what it says: watch free
   Usage: watch [-n SECONDS] COMMAND    (every 2 seconds; Ctrl+C or q ends it) */
#include "rdx.h"

static size_t line_length(const char *s) {
    size_t n = 0;
    while (s[n] && s[n] != '\n') n++;
    return n;
}

int main(int argc, char **argv) {
    int from = 1;
    u64 every = 2000;
    if (argc > 3 && !strcmp(argv[1], "-n")) {
        const char *s = argv[2];
        every = (u64)atoi(s) * 1000;
        const char *dot = strchr(s, '.');
        if (dot && dot[1] >= '0' && dot[1] <= '9') every += (u64)(dot[1] - '0') * 100;
        if (every < 100) every = 100;
        from = 3;
    }
    if (argc <= from || argv[from][0] == '-') {
        eprintf("usage: watch [-n SECONDS] COMMAND\n");
        return 1;
    }
    /* All of it is one line for the shell: watch 'ps | grep doom' */
    size_t n = 1;
    for (int i = from; i < argc; i++) n += strlen(argv[i]) + 1;
    char *line = calloc(1, n);
    for (int i = from; line && i < argc; i++) {
        if (i > from) strcat(line, " ");
        strcat(line, argv[i]);
    }
    for (;;) {
        int fds[2], cols, rows, row = 2;
        char *shell[] = {"sh", "-c", line, NULL};
        if (pipe(fds) != 0) return 1;
        u64 begun = uptime_ms();
        int pid = spawn_args(shell, -1, fds[1], fds[1]);
        close(fds[1]);
        if (pid < 0) return 1;
        size_t have = 0, room = 65536;
        char *text = malloc(room);
        i64 got;
        while (text && (got = read(fds[0], text + have, room - have - 1)) > 0) {
            have += (size_t)got;
            if (room - have < 4096) text = realloc(text, room *= 2);
        }
        close(fds[0]);
        wait(pid);
        if (!text) return 1;
        text[have] = 0;
        char now[20];
        format_time(local_time(), now);
        screen_size(&cols, &rows);
        screen_goto(0, 0);
        screen_color(0x57C7FF);
        printf("%.*s", cols - 12, line);
        screen_color(COLOR_DEFAULT);
        screen_clear_eol();
        screen_goto(cols - 9, 0);
        printf("%s", now + 11);
        screen_goto(0, 1);
        screen_clear_eol();
        for (char *p = text; row < rows - 1; row++) {
            size_t len = line_length(p);
            screen_goto(0, row);
            printf("%.*s", (int)(len < (size_t)cols - 1 ? len : (size_t)cols - 1), p);
            screen_clear_eol();
            p += len;
            if (*p) p++;
        }
        flush();
        free(text);
        while (uptime_ms() - begun < every) {
            int c = pollchar();
            if (c == 'q' || c == 3) {
                screen_goto(0, rows - 1);
                return 0;
            }
            sleep_ms(50);
        }
    }
}
