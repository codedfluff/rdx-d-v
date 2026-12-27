/* desktop/sticky.c - sticky notes on the desktop, under the windows (part
   of desktop.c). Each is a note of the Notes program (notes.h): written on
   here or there, it is the same file. A click writes, the bar at the top
   moves it, the corner makes it larger, a click on a box ticks it. */
#include "../notes.h"
#include "../textbox.h"

#define STICKIES 16
#define STICKY_BAR 20
#define STICKY_EDGE 8 /* the shadow */

typedef struct {
    note_look look;
    textbox box;
    int saved;              /* the change (textbox) that is on the disk */
    u64 typed;              /* when the last one was */
} Sticky;

static Sticky stickies[STICKIES];
static int sticky_count, sticky_writing = -1;
static int sticky_held = -1, sticky_part, sticky_dx, sticky_dy; /* what the mouse holds */
enum { STICKY_NONE, STICKY_MOVE, STICKY_AWAY, STICKY_MORE, STICKY_SIZE, STICKY_TEXT };

static void touch_sticky(int i) {
    const note_look *l = &stickies[i].look;
    touched(l->x - STICKY_EDGE, l->y - STICKY_EDGE, l->w + 2 * STICKY_EDGE, l->h + 2 * STICKY_EDGE);
}

static void sticky_keep_in(note_look *l) {
    if (l->w < 120) l->w = l->w ? 120 : 210;
    if (l->h < 80) l->h = l->h ? 80 : 190;
    if (l->w > 600) l->w = 600;
    if (l->h > 600) l->h = 600;
    if (l->x > screen.width - l->w) l->x = screen.width - l->w;
    if (l->y > work_bottom() - l->h) l->y = work_bottom() - l->h;
    if (l->x < 0) l->x = 0;
    if (l->y < work_top()) l->y = work_top();
}

static void sticky_read(Sticky *s) {
    char path[256], *text = notes_read(s->look.name);
    textbox_set(&s->box, text ? text : "");
    free(text);
    s->box.ink = NOTES_INK;
    s->box.faint = NOTES_FAINT;
    s->saved = s->box.changed;
    notes_path(s->look.name, path);
    file_stat(path, &s->look.size, &s->look.modified);
}

static void sticky_save(int i) {
    Sticky *s = &stickies[i];
    char path[256];
    if (s->saved == s->box.changed || notes_write(s->look.name, s->box.text) != 0) return;
    s->saved = s->box.changed;
    notes_path(s->look.name, path);
    file_stat(path, &s->look.size, &s->look.modified);
}

static void sticky_forget(int i) {
    touch_sticky(i);
    textbox_free(&stickies[i].box);
    memmove(&stickies[i], &stickies[i + 1], sizeof(Sticky) * (size_t)(STICKIES - 1 - i));
    memset(&stickies[STICKIES - 1], 0, sizeof(Sticky));
    sticky_count--;
    sticky_held = -1;
    if (sticky_writing == i) sticky_writing = -1;
    else if (sticky_writing > i) sticky_writing--;
}

/* Those that are to be on the desktop, as the list says now. */
static void stickies_load(void) {
    note_look *list = malloc(sizeof(note_look) * NOTES_MOST);
    if (!list) return;
    int count = notes_list(list, NOTES_MOST);
    for (int i = sticky_count - 1; i >= 0; i--) {
        int k = 0;
        while (k < count && (!list[k].on || strcmp(list[k].name, stickies[i].look.name))) k++;
        if (k == count) sticky_forget(i);
        else if (i != sticky_held) {
            note_look *l = &stickies[i].look;
            touch_sticky(i);
            l->color = list[k].color;
            l->x = list[k].x, l->y = list[k].y, l->w = list[k].w, l->h = list[k].h;
            sticky_keep_in(l);
            touch_sticky(i);
        }
    }
    for (int k = 0; k < count && sticky_count < STICKIES; k++) {
        int i = 0;
        while (i < sticky_count && strcmp(list[k].name, stickies[i].look.name)) i++;
        if (!list[k].on || i < sticky_count) continue;
        memset(&stickies[i], 0, sizeof(Sticky));
        stickies[i].look = list[k];
        sticky_keep_in(&stickies[i].look);
        sticky_read(&stickies[i]);
        sticky_count++;
        touch_sticky(i);
    }
    free(list);
}

static void note_leave(void) {
    int i = sticky_writing;
    if (i < 0) return;
    sticky_writing = -1;
    sticky_save(i);
    notes_name(&stickies[i].look, stickies[i].box.text);
    touch_sticky(i);
}

static void stickies_save(void) {
    for (int i = 0; i < sticky_count; i++) sticky_save(i);
}

/* Once a second: what was written goes to the disk, what another program
   wrote comes from there. */
static void stickies_second(void) {
    for (int i = 0; i < sticky_count; i++) {
        Sticky *s = &stickies[i];
        if (s->saved != s->box.changed) {
            if (uptime_ms() - s->typed > 1500) sticky_save(i);
            continue;
        }
        char path[256];
        i64 size;
        u64 modified;
        notes_path(s->look.name, path);
        int there = file_stat(path, &size, &modified);
        if (there == 0 && size == s->look.size && modified == s->look.modified) continue;
        if (there != 0) { /* (deleted, or another name) */
            stickies_load();
            return;
        }
        sticky_read(s);
        touch_sticky(i);
    }
}

static int sticky_at(int x, int y) {
    for (int i = sticky_count - 1; i >= 0; i--)
        if (inside(x, y, stickies[i].look.x, stickies[i].look.y, stickies[i].look.w, stickies[i].look.h)) return i;
    return -1;
}

static int sticky_part_at(int i, int x, int y) {
    const note_look *l = &stickies[i].look;
    x -= l->x;
    y -= l->y;
    if (y < STICKY_BAR) return x >= l->w - 22 ? STICKY_AWAY : x < 22 ? STICKY_MORE : STICKY_MOVE;
    return x >= l->w - 14 && y >= l->h - 14 ? STICKY_SIZE : STICKY_TEXT;
}

/* It on top of the others; returns where it is now. */
static int sticky_raise(int i) {
    if (i == sticky_count - 1) return i;
    Sticky it = stickies[i];
    memmove(&stickies[i], &stickies[i + 1], sizeof(Sticky) * (size_t)(sticky_count - 1 - i));
    stickies[sticky_count - 1] = it;
    if (sticky_writing == i) sticky_writing = sticky_count - 1;
    else if (sticky_writing > i) sticky_writing--;
    touch_sticky(sticky_count - 1);
    return sticky_count - 1;
}

static void sticky_write(int i) {
    if (sticky_writing != i) note_leave();
    sticky_writing = i;
    touch_sticky(i);
}

static void sticky_new(int x, int y, int color) {
    if (sticky_count == STICKIES) {
        add_toast("Notes\nThere is no room for more notes on the desktop.");
        return;
    }
    note_leave();
    note_look look = {.color = color, .on = 1, .x = x, .y = y, .w = 210, .h = 190};
    sticky_keep_in(&look);
    if (notes_new(&look) != 0 || notes_look_keep(&look, 1) != 0) {
        add_toast("Notes\nThe note could not be written to the disk.");
        return;
    }
    stickies_load();
    for (int i = 0; i < sticky_count; i++)
        if (!strcmp(stickies[i].look.name, look.name)) {
            sticky_write(sticky_raise(i));
            return;
        }
}

/* Off the desktop. It stays in Notes, unless nothing is on it. */
static void sticky_away(int i) {
    if (sticky_writing == i) note_leave();
    sticky_save(i);
    note_look look = stickies[i].look;
    look.on = 0;
    int empty = stickies[i].box.text[strspn(stickies[i].box.text, " \n\t")] == 0;
    notes_look_keep(&look, !empty);
    if (empty) {
        char path[256];
        notes_path(look.name, path);
        file_delete(path);
    }
    sticky_forget(i);
}

static void sticky_press(int i, int x, int y) {
    i = sticky_raise(i);
    const note_look *l = &stickies[i].look;
    int part = sticky_part_at(i, x, y);
    if (part == STICKY_AWAY) {
        sticky_away(i);
        return;
    }
    if (part == STICKY_MORE) {
        sticky_new(l->x + 28, l->y + 28, l->color);
        return;
    }
    sticky_held = i;
    sticky_part = part;
    sticky_dx = part == STICKY_SIZE ? l->x + l->w - x : x - l->x;
    sticky_dy = part == STICKY_SIZE ? l->y + l->h - y : y - l->y;
    if (part != STICKY_TEXT) return;
    static u64 last;
    static int last_x, last_y;
    int twice = uptime_ms() - last < 400 && x - last_x < 4 && last_x - x < 4 && y - last_y < 4 && last_y - y < 4;
    last = uptime_ms(), last_x = x, last_y = y;
    if (textbox_mouse(&stickies[i].box, x - l->x - 11, y - l->y - STICKY_BAR - 6, twice ? 2 : 1, mods) == 2) {
        stickies[i].typed = 0; /* (a box was ticked: saved at once) */
        sticky_save(i);
        sticky_held = -1;
        touch_sticky(i);
        return;
    }
    sticky_write(i);
}

static void sticky_drag(int x, int y, int released) {
    int i = sticky_held;
    note_look *l = &stickies[i].look;
    touch_sticky(i);
    if (sticky_part == STICKY_TEXT) {
        textbox_mouse(&stickies[i].box, x - l->x - 11, y - l->y - STICKY_BAR - 6, 0, mods);
    } else if (sticky_part == STICKY_SIZE) {
        l->w = x + sticky_dx - l->x;
        l->h = y + sticky_dy - l->y;
        if (l->w < 120) l->w = 120;
        if (l->h < 80) l->h = 80;
        sticky_keep_in(l);
    } else {
        l->x = x - sticky_dx;
        l->y = y - sticky_dy;
        sticky_keep_in(l);
    }
    touch_sticky(i);
    if (!released) return;
    sticky_held = -1;
    if (sticky_part != STICKY_TEXT) notes_look_keep(l, 1);
}

static void sticky_wheel(int i, int steps) {
    textbox_wheel(&stickies[i].box, steps);
    touch_sticky(i);
}

static void note_key(int key) {
    int i = sticky_writing;
    if (i < 0) return;
    if (key == KEY_ESCAPE) {
        note_leave();
        return;
    }
    if (key == CTRL('L')) textbox_make_list(&stickies[i].box);
    else if (!textbox_key(&stickies[i].box, key, mods)) return;
    stickies[i].typed = uptime_ms();
    touch_sticky(i);
}

static void sticky_recolor(int i, int color) {
    stickies[i].look.color = color;
    notes_look_keep(&stickies[i].look, 1);
    touch_sticky(i);
}

static void sticky_open(int i) {
    char command[140];
    note_leave();
    snprintf(command, sizeof(command), "notes \"%s\"", stickies[i].look.name);
    launch(command);
}

static void draw_stickies(canvas *v, int ox, int oy) {
    for (int i = 0; i < sticky_count; i++) {
        Sticky *s = &stickies[i];
        int x = s->look.x + ox, y = s->look.y + oy, w = s->look.w, h = s->look.h, e = STICKY_EDGE;
        if (x - e >= v->width || y - e >= v->height || x + w + e <= 0 || y + h + e <= 0) continue;
        unsigned paper = notes_color(s->look.color, 0), bar = notes_color(s->look.color, 1), edge = notes_color(s->look.color, 2);
        ui_shadow(v, x, y, w, h, e, 90);
        ui_box(v, x, y, w, h, 2, paper, paper);
        ui_box(v, x, y, w, STICKY_BAR, 2, bar, bar);
        if (sticky_writing == i) ui_frame(v, x, y, w, h, 2, edge);
        ui_text(v, x + 7, y + 1, "+", 15, 0, NOTES_FAINT);
        ui_text(v, x + w - 16, y + 1, "\xC3\x97", 15, 0, NOTES_FAINT);
        for (int k = 1; k <= 3; k++)
            for (int j = 0; j < k; j++) ui_box(v, x + w - 4 - 3 * j, y + h - 13 + 3 * k, 1, 1, 0, edge, edge);
        textbox_draw(&s->box, v, x + 11, y + STICKY_BAR + 6, w - 22, h - STICKY_BAR - 14, sticky_writing == i);
        if (!s->box.len && sticky_writing != i) ui_paragraph(v, x + 11, y + STICKY_BAR + 7, w - 22, "Click to write something here.", UI_SIZE, NOTES_FAINT);
    }
}

/* Before there could be several, the one note was a gadget: `x`, `y` is where it was. */
static void sticky_from_gadget(int x, int y) {
    char path[256];
    note_look look = {.on = 1, .x = x, .y = y, .w = 210, .h = 190};
    strcpy(look.name, "Desktop note");
    notes_path(look.name, path);
    mkdir(NOTES_FOLDER);
    if (file_stat(path, NULL, NULL) != 0 && file_rename(home_path("Documents/Desktop note.txt"), path) != 0) notes_write(look.name, "");
    notes_look_keep(&look, 1);
}
