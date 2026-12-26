/* oneline.c - a line of text that is typed into a box. */
#include "oneline.h"
#include "ui.h"

void oneline_set(oneline *o, const char *text) {
    snprintf(o->text, sizeof(o->text), "%s", text);
    o->caret = (int)strlen(o->text);
}

static void put(oneline *o, const char *s, int n) {
    int len = (int)strlen(o->text);
    if (len + n >= (int)sizeof(o->text)) n = (int)sizeof(o->text) - 1 - len;
    if (n <= 0) return;
    memmove(o->text + o->caret + n, o->text + o->caret, (size_t)(len - o->caret + 1));
    memcpy(o->text + o->caret, s, (size_t)n);
    o->caret += n;
}

int oneline_key(oneline *o, int key, int mods) {
    int len = (int)strlen(o->text);
    if (key == KEY_LEFT || key == KEY_RIGHT) {
        int by = key == KEY_LEFT ? -1 : 1;
        do {
            if (o->caret + by < 0 || o->caret + by > len) break;
            o->caret += by;
        } while ((o->text[o->caret] & 0xC0) == 0x80 || ((mods & MOD_CTRL) && o->caret && o->caret < len && !(o->text[o->caret - 1] == ' ' && o->text[o->caret] != ' ')));
    } else if (key == KEY_HOME) o->caret = 0;
    else if (key == KEY_END) o->caret = len;
    else if (key == '\b' || key == 127 || key == KEY_DELETE) {
        if (key != KEY_DELETE) {
            if (!o->caret) return 1;
            oneline_key(o, KEY_LEFT, 0);
        }
        int to = o->caret + (o->caret < len);
        while ((o->text[to] & 0xC0) == 0x80) to++;
        memmove(o->text + o->caret, o->text + to, (size_t)(len - to + 1));
    } else if (key == ('u' & 31)) oneline_set(o, "");
    else if (key == ('c' & 31)) gui_clipboard_set(o->text, len);
    else if (key == ('v' & 31)) {
        char clip[260];
        int n = gui_clipboard_get(clip, sizeof(clip)), k = 0;
        while (k < n && (unsigned char)clip[k] >= ' ') k++;
        put(o, clip, k);
    } else if (key >= ' ' && key < 127) {
        char c = (char)key;
        put(o, &c, 1);
    } else return 0;
    return 1;
}

void oneline_click(oneline *o, int x) {
    int best = 0;
    char part[260];
    for (int i = 0; o->text[i]; i++) {
        memcpy(part, o->text, (size_t)i + 1);
        part[i + 1] = 0;
        int before = i ? ui_text_width((part[i] = 0, part), UI_SIZE, 0) : 0;
        part[i] = o->text[i];
        if (x > (before + ui_text_width(part, UI_SIZE, 0)) / 2) best = i + 1;
    }
    while ((o->text[best] & 0xC0) == 0x80) best++;
    o->caret = best;
}
