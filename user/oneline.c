/* oneline.c - a line of text that is typed into a box. */
#include "oneline.h"
#include "ui.h"

void oneline_set(oneline *o, const char *text) {
    snprintf(o->text, sizeof(o->text), "%s", text);
    o->caret = (int)strlen(o->text);
}

int oneline_key(oneline *o, int key, int mods) {
    int len = (int)strlen(o->text);
    if ((key == KEY_LEFT || key == KEY_RIGHT) && (mods & MOD_CTRL)) { /* word by word */
        do {
            int was = o->caret;
            text_edit(o->text, sizeof(o->text), &o->caret, key);
            if (o->caret == was) break;
        } while (o->caret && o->caret < len && !(o->text[o->caret - 1] == ' ' && o->text[o->caret] != ' '));
    } else if (key == ('u' & 31)) oneline_set(o, "");
    else if (key == ('c' & 31)) gui_clipboard_set(o->text, len);
    else if (key == ('v' & 31)) {
        char clip[260];
        int n = gui_clipboard_get(clip, sizeof(clip)), k = 0;
        while (k < n && (unsigned char)clip[k] >= ' ') k++;
        text_insert(o->text, sizeof(o->text), &o->caret, clip, k);
    } else return text_edit(o->text, sizeof(o->text), &o->caret, key);
    return 1;
}

void oneline_click(oneline *o, int x) {
    int best = 0, before = 0, len = (int)strlen(o->text);
    char part[260];
    for (int i = 0; i < len;) {
        int next = (int)utf8_next(o->text, len, i);
        memcpy(part, o->text, (size_t)next);
        part[next] = 0;
        int after = ui_text_width(part, UI_SIZE, 0);
        if (x > (before + after) / 2) best = next;
        before = after;
        i = next;
    }
    o->caret = best;
}
