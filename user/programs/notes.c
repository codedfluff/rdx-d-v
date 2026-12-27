/* notes - things written down, each a text file in ~/Notes, with lines to
   tick off, colours, and a place on the desktop for those to be seen there.
   Usage: notes [NAME | --new]
   Ctrl+N a new one, Ctrl+L lines to tick off, Ctrl+F search. */
#include "gui.h"
#include "ui.h"
#include "fileops.h"
#include "notes.h"
#include "oneline.h"
#include "textbox.h"
#include "print.h"

#define BAR 42
#define LIST 232
#define ROW 52

typedef struct { note_look look; char *text; } Note;

static gui_window *win;
static Note *notes;
static int count, first;        /* first: the row at the top */
static char open_name[100];     /* the one that is open; "" none */
static note_look open_look;
static textbox box;
static int saved, writing = 1;  /* writing: the keyboard is for the note, not for the search */
static u64 typed;
static oneline search;
static int mouse_x = -1, mouse_y = -1, held;

static int over(int x, int y, int w, int h) { return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h; }

/* ---- the notes ---- */

static int find(const char *name) {
    for (int i = 0; i < count; i++)
        if (!strcmp(notes[i].look.name, name)) return i;
    return -1;
}

/* The list again. A text is only read if its file is another one now. */
static void refresh(void) {
    note_look *list = malloc(sizeof(note_look) * NOTES_MOST);
    if (!list) return;
    int n = notes_list(list, NOTES_MOST);
    Note *now = calloc((size_t)n + 1, sizeof(Note));
    if (!now) {
        free(list);
        return;
    }
    for (int i = 0; i < n; i++) {
        now[i].look = list[i];
        int old = find(list[i].name);
        if (old >= 0 && notes[old].text && notes[old].look.size == list[i].size && notes[old].look.modified == list[i].modified) {
            now[i].text = notes[old].text;
            notes[old].text = NULL;
        } else now[i].text = notes_read(list[i].name);
    }
    for (int i = 0; i < count; i++) free(notes[i].text);
    free(notes);
    free(list);
    notes = now;
    count = n;
}

/* A picture of everything in the folder that changes when something there does. */
static u64 folder_sum(void) {
    static note_look list[NOTES_MOST];
    u64 sum = 1469598103934665603ull;
    int n = notes_list(list, NOTES_MOST);
    for (int i = 0; i < n; i++) {
        for (const char *p = list[i].name; *p; p++) sum = (sum ^ (unsigned char)*p) * 1099511628211ull;
        sum = (sum ^ list[i].modified) * 1099511628211ull;
        sum = (sum ^ (u64)list[i].size) * 1099511628211ull;
        sum = (sum ^ (u64)(list[i].color * 2 + list[i].on)) * 1099511628211ull;
    }
    return sum;
}
static u64 seen_sum;

static void name_window(void) {
    char title[60], says[90];
    notes_title(box.text, title, sizeof(title));
    snprintf(says, sizeof(says), "%s - Notes", title[0] ? title : NOTES_NEW);
    gui_set_title(win, says);
}

static void save(void) {
    if (!open_name[0] || saved == box.changed) return;
    if (notes_write(open_name, box.text) != 0) {
        static u64 said;
        if (!said || uptime_ms() - said > 30000) gui_notify("Notes\nThe note could not be written to the disk.");
        said = uptime_ms();
        return;
    }
    saved = box.changed;
    name_window();
    refresh();
    seen_sum = folder_sum();
    gui_unsaved(win, 0);
}

/* Done with the one that is open: it gets its name, an empty one goes. */
static void leave(void) {
    save();
    if (!open_name[0]) return;
    if (!box.text[strspn(box.text, " \n\t")] && !open_look.on) {
        char path[256];
        notes_path(open_name, path);
        file_delete(path);
        notes_look_keep(&open_look, 0);
    } else if (notes_name(&open_look, box.text) && open_look.on) gui_settings_changed();
    open_name[0] = 0;
    refresh();
    seen_sum = folder_sum();
}

static void show_note(const char *name) {
    int i = find(name);
    if (i < 0) return;
    textbox_set(&box, notes[i].text ? notes[i].text : "");
    saved = box.changed;
    open_look = notes[i].look;
    snprintf(open_name, sizeof(open_name), "%s", name);
    name_window();
}

static void open_note(const char *name) {
    char wanted[100];
    snprintf(wanted, sizeof(wanted), "%s", name);
    if (!strcmp(wanted, open_name)) return;
    leave();
    show_note(wanted);
}

static void new_note(void) {
    leave();
    note_look look;
    memset(&look, 0, sizeof(look));
    if (notes_new(&look) != 0) {
        gui_notify("Notes\nA new note could not be written to the disk.");
        return;
    }
    oneline_set(&search, "");
    refresh();
    seen_sum = folder_sum();
    show_note(look.name);
    writing = 1;
    first = 0;
}

static void delete_note(void) {
    if (!open_name[0]) return;
    save();
    char path[256];
    notes_path(open_name, path);
    int empty = !box.text[strspn(box.text, " \n\t")];
    if (empty ? file_delete(path) != 0 : trash_put(path, NULL) != 0) {
        gui_notify("Notes\nThe note could not be put in the Trash.");
        return;
    }
    notes_look_keep(&open_look, 0);
    if (open_look.on) gui_settings_changed();
    if (!empty) gui_notify("Notes\nThe note is in the Trash.");
    open_name[0] = 0;
    refresh();
    seen_sum = folder_sum();
    if (count) show_note(notes[0].look.name);
    else gui_set_title(win, "Notes");
}

static void looks_changed(void) {
    notes_look_keep(&open_look, 1);
    refresh();
    seen_sum = folder_sum();
    gui_settings_changed(); /* (the desktop reads them again) */
}

static void on_desktop(void) {
    if (!open_name[0]) return;
    save();
    open_look.on = !open_look.on;
    if (open_look.on && !open_look.w) {
        int others = 0;
        for (int i = 0; i < count; i++) others += notes[i].look.on;
        open_look.x = 160 + others % 8 * 30;
        open_look.y = 60 + others % 8 * 30;
        open_look.w = 210;
        open_look.h = 190;
    }
    looks_changed();
}

/* ---- what is shown ---- */

static int has_words(const char *text, const char *words) { /* (capitals or not) */
    if (!words[0]) return 1;
    for (; *text; text++) {
        const char *a = text, *b = words;
        while (*b) {
            unsigned x, y;
            int n = utf8_get(a, -1, &x), m = utf8_get(b, -1, &y);
            if (!*a || utf8_lower(utf8_base(x)) != utf8_lower(utf8_base(y))) break;
            a += n;
            b += m;
        }
        if (!*b) return 1;
    }
    return 0;
}

/* The note in the row, or -1. */
static int at_row(int row) {
    for (int i = 0; i < count; i++)
        if ((has_words(notes[i].text ? notes[i].text : "", search.text) || has_words(notes[i].look.name, search.text)) && row-- == 0) return i;
    return -1;
}
static int rows(void) {
    int n = 0;
    while (at_row(n) >= 0) n++;
    return n;
}

#define LIST_TOP (BAR + 42)
static int rows_seen(void) { return (win->height - LIST_TOP) / ROW; }

enum { NEW, LINES, DESKTOP, DELETE, BUTTONS };
static const struct { int x, w; const char *label; } BUTTON[BUTTONS] = {{8, 84, "New note"}, {LIST + 12, 100, "Lines to tick"}, {LIST + 118, 104, "On the desktop"}, {-84, 76, "Delete"}};
static int button_x(int i) { return BUTTON[i].x < 0 ? win->width + BUTTON[i].x : BUTTON[i].x; }
static int color_x(int i) { return LIST + 236 + i * 24; }

static void when_text(u64 modified, char out[24]) {
    char then[20], now[20];
    int apart = (int)((i64)local_time() - (i64)time_now());
    if (!modified) {
        out[0] = 0;
        return;
    }
    format_time(modified + (u64)(i64)apart, then);
    format_time(local_time(), now);
    if (!strncmp(then, now, 10)) snprintf(out, 24, "%.5s", then + 11);
    else snprintf(out, 24, "%.10s", then);
}

static void draw(void) {
    canvas *c = &win->pixels;
    int w = win->width, h = win->height, seen = rows_seen(), all = rows();
    if (first > all - seen) first = all - seen;
    if (first < 0) first = 0;
    ui_box(c, 0, 0, w, h, 0, UI_PAPER, UI_PAPER);
    gui_pointer(win, LIST + 1, BAR, w - LIST - 1, h - BAR, POINT_TEXT);
    ui_toolbar(c, 0, 0, w, BAR);
    for (int i = 0; i < BUTTONS; i++) {
        int state = i != NEW && !open_name[0] ? UI_OFF : 0;
        if (i == DESKTOP && open_name[0] && open_look.on) state |= UI_ON;
        if (over(button_x(i), 8, BUTTON[i].w, 26)) state |= UI_LIT;
        ui_button(c, button_x(i), 8, BUTTON[i].w, 26, BUTTON[i].label, state);
    }
    if (open_name[0])
        for (int i = 0; i < NOTES_COLORS && color_x(i) + 20 < button_x(DELETE); i++) {
            ui_box(c, color_x(i), 12, 18, 18, 9, notes_color(i, 1), notes_color(i, 1));
            ui_frame(c, color_x(i), 12, 18, 18, 9, notes_color(i, 2));
            if (i == open_look.color) ui_frame(c, color_x(i) - 2, 10, 22, 22, 11, UI_INK);
        }
    /* the list */
    ui_box(c, 0, BAR, LIST, h - BAR, 0, UI_PANEL, UI_PANEL);
    ui_box(c, LIST, BAR, 1, h - BAR, 0, UI_RULE, UI_RULE);
    ui_field(c, 8, BAR + 8, LIST - 16, 26, search.text, writing ? -1 : search.caret, "Search");
    for (int r = 0; r <= seen; r++) {
        int i = at_row(first + r), y = LIST_TOP + r * ROW;
        if (i < 0) break;
        char title[60], preview[80], when[24];
        const Note *n = &notes[i];
        int is_open = !strcmp(n->look.name, open_name);
        const char *text = is_open ? box.text : n->text ? n->text : "";
        const char *rest = notes_title(text, title, sizeof(title));
        notes_title(rest, preview, sizeof(preview));
        if (is_open || over(0, y, LIST - 12, ROW)) ui_pick(c, 3, y + 1, LIST - 16, ROW - 2, is_open);
        ui_box(c, 9, y + 9, 5, ROW - 18, 2, notes_color(n->look.color, 1), notes_color(n->look.color, 2));
        ui_text_fit(c, 21, y + 8, LIST - 44, title[0] ? title : NOTES_NEW, UI_SIZE, 1, UI_INK);
        when_text(n->look.modified, when);
        int room = ui_text(c, 21, y + 27, when, 12, 0, UI_FAINT);
        ui_text_fit(c, 21 + room + 8, y + 27, LIST - 52 - room, preview, 12, 0, UI_FAINT);
    }
    if (all > seen) ui_scrollbar(c, LIST - 11, LIST_TOP, 10, h - LIST_TOP, first, seen, all);
    if (!all) ui_paragraph(c, 16, LIST_TOP + 10, LIST - 32, count ? "No note has these words." : "There are no notes yet.", UI_SIZE, UI_FAINT);
    /* the note */
    if (open_name[0]) {
        ui_box(c, LIST + 1, BAR, w - LIST - 1, 3, 0, notes_color(open_look.color, 1), notes_color(open_look.color, 1));
        textbox_draw(&box, c, LIST + 20, BAR + 16, w - LIST - 48, h - BAR - 28, writing);
        int lines = box.line_count, room = (h - BAR - 28) / TEXTBOX_LINE;
        if (lines > room) ui_scrollbar(c, w - 12, BAR + 3, 12, h - BAR - 3, box.scroll / TEXTBOX_LINE, room, lines);
        if (!box.len) ui_text(c, LIST + 24, BAR + 17, "Write something. The first line is its name.", UI_SIZE, 0, UI_FAINT);
    } else {
        ui_text(c, LIST + 24, BAR + 24, "New note, or Ctrl+N, begins one.", UI_SIZE, 0, UI_FAINT);
    }
    gui_update(win, 0, 0, w, h);
}

/* ---- what the person does ---- */

static void press(int x, int y, int twice, int mods) {
    for (int i = 0; i < BUTTONS; i++)
        if (over(button_x(i), 8, BUTTON[i].w, 26)) {
            if (i == NEW) new_note();
            else if (!open_name[0]) return;
            else if (i == LINES) textbox_make_list(&box), typed = uptime_ms(), writing = 1;
            else if (i == DESKTOP) on_desktop();
            else delete_note();
            return;
        }
    if (y < BAR) {
        for (int i = 0; open_name[0] && i < NOTES_COLORS; i++)
            if (over(color_x(i) - 2, 10, 23, 22) && x < button_x(DELETE)) {
                save();
                open_look.color = i;
                looks_changed();
            }
        return;
    }
    if (x < LIST) {
        if (y < LIST_TOP) {
            writing = 0;
            oneline_click(&search, x - 16);
        } else {
            int i = at_row(first + (y - LIST_TOP) / ROW);
            if (i >= 0) open_note(notes[i].look.name);
            writing = 1;
        }
        return;
    }
    writing = 1;
    if (!open_name[0]) return;
    held = 1;
    if (textbox_mouse(&box, x - LIST - 20, y - BAR - 16, twice ? 2 : 1, mods) == 2) {
        held = 0;
        save();
    }
}

static void key(int k, int mods) {
    if (k == CTRL('N')) new_note();
    else if (k == CTRL('F')) writing = 0;
    else if (k == CTRL('S')) save();
    else if (k == CTRL('P')) {
        if (open_name[0]) print_text(win, draw, open_name, box.text, -1, 0);
    }
    else if (k == CTRL('L') && open_name[0]) textbox_make_list(&box), typed = uptime_ms();
    else if (!writing) {
        if (k == KEY_ESCAPE) oneline_set(&search, ""), writing = 1;
        else if (k == KEY_DOWN || k == '\r' || k == '\n') {
            if (at_row(0) >= 0) open_note(notes[at_row(0)].look.name);
            writing = 1;
        } else if (oneline_key(&search, k, mods)) first = 0;
    } else if (open_name[0] && textbox_key(&box, k, mods) == 2) typed = uptime_ms();
}

/* Did somebody else (the desktop, an editor) write? */
static void look_again(void) {
    u64 sum = folder_sum();
    if (sum == seen_sum) return;
    seen_sum = sum;
    refresh();
    if (!open_name[0]) return;
    int i = find(open_name);
    if (i < 0) {
        if (saved != box.changed) return; /* (what is written here comes back with the next save) */
        open_name[0] = 0;
        if (count) show_note(notes[0].look.name);
        return;
    }
    open_look = notes[i].look;
    if (saved == box.changed && notes[i].text && strcmp(notes[i].text, box.text)) {
        int caret = box.caret, scroll = box.scroll;
        show_note(open_name);
        if (caret <= box.len) box.caret = box.mark = caret;
        box.scroll = scroll;
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    win = gui_window_new_resizable(760, 500, "Notes");
    if (!win) {
        eprintf("notes: the desktop is not running\n");
        return 1;
    }
    gui_want_hover(win);
    refresh();
    seen_sum = folder_sum();
    if (argc > 1 && !strcmp(argv[1], "--new")) new_note();
    else if (argc > 1 && find(argv[1]) >= 0) show_note(argv[1]);
    else if (count) show_note(notes[0].look.name);
    draw();
    int buttons = 0, last_x = 0, last_y = 0;
    u64 last = 0;
    gui_message m;
    for (;;) {
        int got = gui_next(&m, saved != box.changed ? 300 : 2000);
        if (got < 0) break;
        if (got == 0) {
            if (saved != box.changed && uptime_ms() - typed > 1000) save();
            else if (saved == box.changed) {
                u64 before = seen_sum;
                look_again();
                if (seen_sum == before) continue;
            } else continue;
            draw();
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        else if (m.type == MSG_KEY) key(m.a, m.d);
        else if (m.type == MSG_FOCUS) {
            if (m.a) look_again();
            else save();
        } else if (m.type == MSG_WHEEL) {
            if (m.a < LIST) first += m.c;
            else textbox_wheel(&box, m.c);
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons & MOUSE_LEFT;
            mouse_x = m.a, mouse_y = m.b;
            if (pressed) {
                int twice = uptime_ms() - last < 400 && m.a - last_x < 4 && last_x - m.a < 4 && m.b - last_y < 4 && last_y - m.b < 4;
                last = uptime_ms(), last_x = m.a, last_y = m.b;
                press(m.a, m.b, twice, m.d);
            } else if (held && (m.c & MOUSE_LEFT)) textbox_mouse(&box, m.a - LIST - 20, m.b - BAR - 16, 0, m.d);
            if (!(m.c & MOUSE_LEFT)) held = 0;
            buttons = m.c;
        } else if (m.type != MSG_THEME) continue;
        gui_unsaved(win, saved != box.changed);
        if (!gui_waiting()) draw();
    }
    leave();
    return 0;
}
