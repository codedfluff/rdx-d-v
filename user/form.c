/* form.c - fields to write in. */
#include "form.h"

void form_begin(form *f) { memset(f->w, 0, sizeof(f->w)); }

void form_field(form *f, canvas *c, int i, int x, int y, int w, const char *hint) {
    f->x[i] = x;
    f->y[i] = y;
    f->w[i] = w;
    ui_field(c, x, y, w, 26, f->line[i].text, f->at == i ? f->line[i].caret : -1, hint);
}

int form_press(form *f, int x, int y) {
    for (int i = 0; i < FORM_FIELDS; i++)
        if (f->w[i] && x >= f->x[i] && x < f->x[i] + f->w[i] && y >= f->y[i] && y < f->y[i] + 26) {
            f->at = i;
            oneline_click(&f->line[i], x - f->x[i] - 8);
            return 1;
        }
    return 0;
}

int form_key(form *f, int key, int mods) {
    if (f->at < 0) return 0;
    if (key == '\t') {
        for (int k = 0, i = f->at; k < FORM_FIELDS; k++) {
            i = (i + (mods & MOD_SHIFT ? FORM_FIELDS - 1 : 1)) % FORM_FIELDS;
            if (!f->w[i]) continue;
            f->at = i;
            f->line[i].caret = (int)strlen(f->line[i].text);
            break;
        }
        return 1;
    }
    return oneline_key(&f->line[f->at], key, mods);
}
