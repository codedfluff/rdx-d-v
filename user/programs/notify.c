/* notify - show a notification on the desktop.

   Usage: notify <text>
          notify [--button LABEL]... [--answer HINT] <text>

   The text appears in the corner of the screen for a few seconds, e.g.
   at the end of a long job: `wget http://example.com/ > page.html; notify done`.
   Use \n in the text to start a new line.

   With up to three buttons, or a line for an answer, it waits for one and
   prints it: `case $(notify --button Yes --button No "Go on?") in Yes) ...`.
   Put away without an answer: nothing is printed, and the exit code is 1. */
#include "gui.h"

static int usage(void) {
    eprintf("usage: notify [--button LABEL]... [--answer HINT] <text>\n");
    return 1;
}

int main(int argc, char **argv) {
    char buttons[100] = "", *names[3], *hint = NULL, text[GUI_NOTIFY_MAX + 1], joined[GUI_NOTIFY_MAX + 1] = "";
    int count = 0, i = 1;
    for (; i + 1 < argc && argv[i][0] == '-' && argv[i][1] == '-'; i += 2) {
        if (!strcmp(argv[i], "--answer")) {
            hint = argv[i + 1];
        } else if (!strcmp(argv[i], "--button") && count < 3 && strlen(argv[i + 1]) < 24 && !strchr(argv[i + 1], '|')) {
            names[count] = argv[i + 1];
            snprintf(buttons + strlen(buttons), sizeof(buttons) - strlen(buttons), count++ ? "|%s" : "%s", argv[i + 1]);
        } else {
            return usage();
        }
    }
    if (i >= argc) return usage();
    const char *from = command_tail();
    if (i > 1) { /* (the words after the options) */
        for (; i < argc; i++) snprintf(joined + strlen(joined), sizeof(joined) - strlen(joined), joined[0] ? " %s" : "%s", argv[i]);
        from = joined;
    }
    size_t n = 0;
    for (const char *p = from; *p && n < GUI_NOTIFY_MAX; p++) {
        if (p[0] == '\\' && p[1] == 'n') {
            text[n++] = '\n';
            p++;
        } else {
            text[n++] = *p;
        }
    }
    text[n] = 0;
    int asked = count || hint ? gui_ask(text, buttons, hint) : 0;
    if (asked < 0 || (!asked && gui_notify(text) < 0)) {
        eprintf("notify: the desktop is not running\n");
        return 1;
    }
    gui_message m;
    while (asked && gui_next(&m, 60000) >= 0) {
        if (m.type != MSG_ANSWER || m.a != asked) continue;
        if (m.b < 0) return 1;
        printf("%s\n", m.b == 100 ? m.text : m.b <= count ? names[m.b - 1] : "");
        return 0;
    }
    return asked ? 1 : 0;
}
