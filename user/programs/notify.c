/* notify - show a notification on the desktop.

   Usage: notify <text>

   The text appears in the corner of the screen for a few seconds, e.g.
   at the end of a long job: `wget http://example.com/ > page.html; notify done`.
   Use \n in the text to start a new line. */
#include "gui.h"

int main(int argc, char **argv) {
    (void)argv;
    if (argc < 2) {
        eprintf("usage: notify <text>\n");
        return 1;
    }
    char text[GUI_NOTIFY_MAX + 1];
    const char *from = command_tail();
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
    if (gui_notify(text) < 0) {
        eprintf("notify: the desktop is not running\n");
        return 1;
    }
    return 0;
}
