/* choose.c - the window that asks for a file, the same in every program:
   gui_choose_file, in gui.h.

   At the left the usual places, at the right the folder's files, below them
   the name. Type a name or pick one (up and down, or a click; a double
   click takes it at once), Enter goes on, Esc gives up. Backspace with no
   name typed goes to the folder above. */
#include "gui.h"
#include "ui.h"

#define TOP 44      /* the toolbar */
#define ASK_H 38    /* the bar with a question, under it */
#define FOOT 84     /* the name and the buttons */
#define SIDE 150    /* the places */
#define ROW 24
#define SCROLL_W 12
#define ITEMS_MAX 2000
#define ROOM 256    /* for a path */

typedef struct {
    char name[128];
    i64 size;
    int folder;
} Item;

static const struct { const char *label, *path; int icon; } PLACES[] = {
    {"Documents", "~/Documents", ICON_DOCUMENTS}, {"Pictures", "~/Pictures", ICON_PICTURES}, {"Music", "~/Music", ICON_MUSIC},
    {"Downloads", "~/Downloads", ICON_DOWNLOADS}, {"Computer", "/", ICON_COMPUTER}};
#define PLACE_COUNT ((int)(sizeof(PLACES) / sizeof(PLACES[0])))

/* What a click can land on. */
enum { NOTHING, UP, NEW_FOLDER, TAKE, CANCEL, EVERY, YES, NO, BAR, PLACE = 100, ITEM = 1000 };

static gui_window *box;
static Item *items;
static int count, chosen, first; /* (first: the top one shown) */
static char folder[ROOM];        /* the one showing; it is the working directory meanwhile */
static char name[128], fresh[128]; /* the name typed; a new folder's */
static int caret, fresh_caret;
static const char *endings;      /* " .png .jpg" or NULL */
static int saving, every, hot, held;
static enum { ASK_NOTHING, ASK_REPLACE, ASK_FOLDER } asking;
static char note[160];

static int order(const char *a, const char *b) {
    for (; *a && tolower((unsigned char)*a) == tolower((unsigned char)*b); a++, b++) {}
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

/* Does the name end in one of the endings asked for? */
static int right_kind(const char *n) {
    size_t len = strlen(n);
    for (const char *e = endings; e && *e;) {
        while (*e == ' ') e++;
        size_t k = 0;
        while (e[k] && e[k] != ' ') k++;
        size_t same = 0;
        if (k && len > k)
            while (same < k && tolower((unsigned char)n[len - k + same]) == e[same]) same++;
        if (k && same == k) return 1;
        e += k;
    }
    return !endings;
}

static int list_top(void) { return TOP + (asking ? ASK_H : 0); }
static int rows(void) {
    int n = (box->height - FOOT - list_top() - 4) / ROW;
    return n > 0 ? n : 1;
}

static void scroll_to(int to) {
    if (to > count - rows()) to = count - rows();
    first = to < 0 ? 0 : to;
}

static void pick(int i) {
    if (i < 0 || i >= count) return;
    chosen = i;
    if (i < first) first = i;
    if (i >= first + rows()) first = i - rows() + 1;
    if (!items[i].folder) {
        strcpy(name, items[i].name);
        caret = (int)strlen(name);
    } else if (!saving) {
        name[0] = 0;
        caret = 0;
    }
}

/* Read the working directory; `at` is chosen if it is there. */
static void list(const char *at) {
    char n[128], wanted[128];
    i64 size;
    snprintf(wanted, sizeof(wanted), "%s", at ? at : "");
    if (getcwd(folder, sizeof(folder)) < 0) strcpy(folder, "/");
    count = first = 0;
    chosen = -1;
    for (int i = 0; count < ITEMS_MAX && (size = file_list(i, n, sizeof(n))) != -1; i++) {
        int is_folder = size == -2;
        if (n[0] == '.' || (!is_folder && !every && !right_kind(n))) continue;
        int k = count++;
        while (k > 0 && (is_folder != items[k - 1].folder ? is_folder : order(n, items[k - 1].name) < 0)) k--;
        memmove(items + k + 1, items + k, (size_t)(count - 1 - k) * sizeof(Item));
        strcpy(items[k].name, n);
        items[k].size = size;
        items[k].folder = is_folder;
    }
    for (int i = 0; wanted[0] && i < count; i++)
        if (!strcmp(items[i].name, wanted)) {
            chosen = i;
            scroll_to(i - rows() / 2);
        }
}

/* Go to a folder; the usual places are made when first gone to. */
static int go_to(const char *where) {
    for (int i = 0; i < PLACE_COUNT; i++)
        if (!strcmp(where, home_at(PLACES[i].path)) && file_stat(where, NULL, NULL) < 0) mkdir(where);
    return chdir(where);
}

static void visit(const char *where) {
    note[0] = 0;
    if (go_to(where) < 0) {
        snprintf(note, sizeof(note), "%s cannot be opened", where);
        return;
    }
    if (!saving) {
        name[0] = 0;
        caret = 0;
    }
    list(NULL);
}

static void go_up(void) {
    char from[128];
    const char *base = strrchr(folder, '/');
    snprintf(from, sizeof(from), "%s", base ? base + 1 : "");
    if (!from[0]) return; /* (the top) */
    visit("..");
    list(from);
}

static void size_text(char *out, size_t max, i64 size) {
    if (size < 1024) snprintf(out, max, "%d bytes", (int)size);
    else if (size < 1024 * 1024) snprintf(out, max, "%d KiB", (int)((size + 1023) / 1024));
    else snprintf(out, max, "%d.%d MiB", (int)(size >> 20), (int)((size & 0xFFFFF) * 10 >> 20));
}

static int under(int x, int y) {
    int W = box->width, H = box->height, top = list_top();
    if (y < 0 || x < 0) return NOTHING;
    if (y < TOP) return y < 9 || y >= 35 ? NOTHING : x >= 8 && x < 42 ? UP : x >= W - 112 && x < W - 10 ? NEW_FOLDER : NOTHING;
    if (y < top) return y < TOP + 6 || y >= TOP + 32 ? NOTHING : x >= W - 92 && x < W - 12 ? NO : x >= W - 180 && x < W - 100 ? YES : NOTHING;
    if (y >= H - FOOT) {
        if (y >= H - 36 && y < H - 8) return x >= W - 92 && x < W - 12 ? CANCEL : x >= W - 180 && x < W - 100 ? TAKE : endings && x >= 12 && x < 200 ? EVERY : NOTHING;
        return NOTHING;
    }
    if (x < SIDE) {
        int i = (y - top - 8) / 30;
        return y >= top + 8 && i < PLACE_COUNT ? PLACE + i : NOTHING;
    }
    if (x >= W - SCROLL_W) return count > rows() ? BAR : NOTHING;
    int i = first + (y - top - 4) / ROW;
    return y >= top + 4 && i < count && i < first + rows() ? ITEM + i : NOTHING;
}

static void draw(void) {
    canvas *c = &box->pixels;
    int W = box->width, H = box->height, top = list_top(), foot = H - FOOT;
    scroll_to(first);
    fill_rect(c, 0, 0, W, H, ui_theme(0xFFFFFF));
    /* The files (drawn first: what is around them covers a last, cut row). */
    for (int i = first; i < count && i < first + rows(); i++) {
        int y = top + 4 + (i - first) * ROW, x = SIDE + 6;
        char size[32] = "";
        if (i == chosen || hot == ITEM + i) ui_pick(c, x, y, W - SCROLL_W - x - 4, ROW, i == chosen);
        ui_icon(c, x + 6, y + 4, 16, ui_icon_for_file(items[i].name, items[i].folder));
        if (!items[i].folder) size_text(size, sizeof(size), items[i].size);
        int sw = ui_text_width(size, UI_SIZE, 0), end = W - SCROLL_W - 14;
        ui_text(c, end - sw, y + 4, size, UI_SIZE, 0, UI_FAINT);
        ui_text_fit(c, x + 28, y + 4, end - sw - x - 44, items[i].name, UI_SIZE, 0, UI_INK);
    }
    if (!count) ui_text(c, SIDE + 18, top + 14, endings && !every ? "No files of the right kind here" : "This folder is empty", UI_SIZE, 0, UI_FAINT);
    ui_scrollbar(c, W - SCROLL_W, top, SCROLL_W, foot - top, first, rows(), count);
    /* The places. */
    fill_rect(c, 0, top, SIDE, foot - top, UI_PANEL);
    fill_rect(c, SIDE - 1, top, 1, foot - top, UI_RULE);
    for (int i = 0; i < PLACE_COUNT; i++) {
        int y = top + 8 + i * 30;
        if (y + 28 > foot) break;
        int here = !strcmp(folder, home_at(PLACES[i].path));
        if (here || hot == PLACE + i) ui_pick(c, 6, y, SIDE - 13, 28, here);
        ui_icon(c, 12, y + 4, 20, PLACES[i].icon);
        ui_text(c, 40, y + 6, PLACES[i].label, UI_SIZE, 0, UI_INK);
    }
    /* The toolbar: up, where this is, a new folder. */
    ui_toolbar(c, 0, 0, W, TOP);
    ui_button(c, 8, 9, 34, 26, "\xE2\x86\x91", (hot == UP ? UI_LIT : 0) | (strcmp(folder, "/") ? 0 : UI_OFF));
    ui_text_fit(c, 54, 14, W - 180, folder, UI_SIZE, 0, UI_INK);
    ui_button(c, W - 112, 9, 102, 26, "New folder", hot == NEW_FOLDER ? UI_LIT : 0);
    if (asking) {
        ui_surface(c, 0, TOP, W, ASK_H, 0, 0xFFF9E3, 0xFDF1C4);
        fill_rect(c, 0, TOP + ASK_H - 1, W, 1, ui_theme(0xD9C88C));
        if (asking == ASK_REPLACE) {
            char q[200];
            snprintf(q, sizeof(q), "%s is there already. Replace it?", name);
            ui_text_fit(c, 12, TOP + 11, W - 204, q, UI_SIZE, 0, UI_INK);
        } else {
            int x = 24 + ui_text(c, 12, TOP + 11, "The new folder's name", UI_SIZE, 0, UI_INK);
            ui_field(c, x, TOP + 6, W - 190 - x, 26, fresh, fresh_caret, NULL);
        }
        ui_button(c, W - 180, TOP + 6, 80, 26, asking == ASK_REPLACE ? "Replace" : "Make it", UI_ON | (hot == YES ? UI_LIT : 0));
        ui_button(c, W - 92, TOP + 6, 80, 26, "Cancel", hot == NO ? UI_LIT : 0);
    }
    /* The name, and the buttons. */
    ui_surface(c, 0, foot, W, FOOT, 0, 0xF8FBFE, 0xE4EDF6);
    fill_rect(c, 0, foot, W, 1, ui_theme(0xB4C5D8));
    int x = 24 + ui_text(c, 12, foot + 15, "File name", UI_SIZE, 0, UI_INK);
    ui_field(c, x, foot + 9, W - x - 12, 28, name, asking ? -1 : caret, saving ? "What to call it" : "Pick a file, or type its name");
    int left = 12;
    if (endings) left += ui_tick(c, 12, H - 31, "Every kind of file", every, 0, hot == EVERY ? UI_LIT : 0) + 14;
    ui_text_fit(c, left, H - 30, W - 190 - left, note, UI_SIZE, 0, ui_theme(0xA03028));
    ui_button(c, W - 180, H - 36, 80, 28, saving ? "Save" : "Open", UI_ON | (hot == TAKE ? UI_LIT : 0));
    ui_button(c, W - 92, H - 36, 80, 28, "Cancel", hot == CANCEL ? UI_LIT : 0);
    gui_update(box, 0, 0, W, H);
}

/* Take what is typed or picked. Returns 1 with the file's path in `out`, or
   0 if there is more to do here (a folder was opened, or a question asked). */
static int take(char *out, int max, int replace) {
    note[0] = 0;
    if (chosen >= 0 && items[chosen].folder) {
        visit(items[chosen].name);
        return 0;
    }
    if (!name[0]) {
        strcpy(note, saving ? "It needs a name" : "Pick a file first");
        return 0;
    }
    char full[ROOM + 140];
    if (name[0] == '/') strcpy(full, name);
    else snprintf(full, sizeof(full), "%s/%s", strcmp(folder, "/") ? folder : "", name);
    int there = file_stat(full, NULL, NULL);
    if (there == 1) {
        name[0] = 0;
        caret = 0;
        visit(full);
        return 0;
    }
    if (saving && !right_kind(full)) { /* the first of the endings is the usual one */
        const char *e = endings;
        while (*e == ' ') e++;
        size_t n = strlen(full), k = strlen(name);
        while (*e && *e != ' ' && n < sizeof(full) - 1 && k < sizeof(name) - 1) full[n++] = name[k++] = *e++;
        full[n] = name[k] = 0;
        caret = (int)k;
        there = file_stat(full, NULL, NULL);
    }
    if ((int)strlen(full) >= max) {
        strcpy(note, "That name is too long");
        return 0;
    }
    if (!saving && there != 0) {
        strcpy(note, "There is no such file here");
        return 0;
    }
    if (saving && there == 1) {
        strcpy(note, "A folder has that name");
        return 0;
    }
    if (saving && there == 0 && !replace) {
        asking = ASK_REPLACE;
        return 0;
    }
    strcpy(out, full);
    return 1;
}

static void make_folder(void) {
    note[0] = 0;
    asking = ASK_NOTHING;
    if (!fresh[0]) return;
    if (strchr(fresh, '/') || mkdir(fresh) < 0) {
        snprintf(note, sizeof(note), "The folder %s could not be made", fresh);
        return;
    }
    visit(fresh);
}

static void type(char *text, int *at, int max, int k) {
    int n = (int)strlen(text);
    if (k == KEY_LEFT && *at > 0) (*at)--;
    else if (k == KEY_RIGHT && *at < n) (*at)++;
    else if (k == KEY_HOME) *at = 0;
    else if (k == KEY_END) *at = n;
    else if ((k == 8 && *at > 0) || (k == KEY_DELETE && *at < n)) {
        if (k == 8) (*at)--;
        memmove(text + *at, text + *at + 1, (size_t)(n - *at));
    } else if (k >= 32 && k < 127 && n < max - 1) {
        memmove(text + *at + 1, text + *at, (size_t)(n - *at + 1));
        text[(*at)++] = (char)k;
    }
}

/* Both of these return 1 when a file is taken, -1 to give up. */
static int key(int k, char *out, int max) {
    int enter = k == '\n' || k == '\r';
    if (asking) {
        int what = asking;
        if (k == KEY_ESCAPE) asking = ASK_NOTHING;
        else if (what == ASK_FOLDER && enter) make_folder();
        else if (what == ASK_FOLDER) type(fresh, &fresh_caret, 100, k);
        else if (enter) {
            asking = ASK_NOTHING;
            return take(out, max, 1);
        }
        return 0;
    }
    if (k == KEY_ESCAPE) return -1;
    if (enter) return take(out, max, 0);
    if (k == KEY_DOWN) pick(chosen < 0 ? first : chosen + 1);
    else if (k == KEY_UP) pick(chosen < 0 ? first : chosen - 1);
    else if (k == KEY_PAGE_DOWN) pick(chosen + rows() < count ? chosen + rows() : count - 1);
    else if (k == KEY_PAGE_UP) pick(chosen > rows() ? chosen - rows() : 0);
    else if (k == 8 && !name[0]) go_up();
    else {
        if ((k >= 32 && k < 127) || k == 8 || k == KEY_DELETE) chosen = -1; /* (the name counts now) */
        type(name, &caret, (int)sizeof(name), k);
        note[0] = 0;
    }
    return 0;
}

static void drag_bar(int y) {
    int room = box->height - FOOT - list_top();
    scroll_to((int)((i64)(y - list_top()) * count / (room > 0 ? room : 1)) - rows() / 2);
}

static int click(int x, int y, char *out, int max) {
    static u64 last_time;
    static int last_item = -1;
    int on = under(x, y), twice = on >= ITEM && on == last_item && uptime_ms() - last_time < 450;
    last_item = twice ? -1 : on;
    last_time = uptime_ms();
    if (asking) { /* (nothing else until it is answered) */
        int what = asking;
        if (on == NO) asking = ASK_NOTHING;
        else if (on == YES && what == ASK_FOLDER) make_folder();
        else if (on == YES) {
            asking = ASK_NOTHING;
            return take(out, max, 1);
        }
        return 0;
    }
    if (on == UP) go_up();
    else if (on == NEW_FOLDER) {
        asking = ASK_FOLDER;
        strcpy(fresh, "New folder");
        fresh_caret = (int)strlen(fresh);
    } else if (on == TAKE) return take(out, max, 0);
    else if (on == CANCEL) return -1;
    else if (on == EVERY) {
        every = !every;
        list(NULL);
    } else if (on == BAR) {
        held = 1;
        drag_bar(y);
    } else if (on >= ITEM) {
        note[0] = 0;
        pick(on - ITEM);
        if (twice) return take(out, max, 0);
    } else if (on >= PLACE) visit(home_at(PLACES[on - PLACE].path));
    return 0;
}

int gui_choose_file(gui_window *parent, void (*resized)(void), int to_save, const char *kinds, char *path, int max) {
    static char last[ROOM]; /* where the last one was found */
    if (!last[0]) snprintf(last, sizeof(last), "%s", home_path("Documents"));
    char was[ROOM], start[ROOM];
    if (getcwd(was, sizeof(was)) < 0) strcpy(was, "/");
    items = malloc(ITEMS_MAX * sizeof(Item));
    if (!items) return 0;
    box = gui_window_new_resizable(620, 440, to_save ? "Save as" : "Open a file");
    if (!box) {
        free(items);
        return 0;
    }
    gui_want_hover(box);
    saving = to_save;
    endings = kinds;
    every = hot = held = 0;
    asking = ASK_NOTHING;
    note[0] = 0;
    /* Start where the path given is, with its name typed if it is to be saved. */
    snprintf(start, sizeof(start), "%s", path);
    char *base = strrchr(start, '/');
    snprintf(name, sizeof(name), "%s", !saving ? "" : base ? base + 1 : start);
    caret = (int)strlen(name);
    if (base) base[base == start] = 0;
    if (base ? go_to(start) < 0 : !path[0] && go_to(last) < 0) chdir("/");
    list(NULL);

    int done = 0, buttons = 0;
    while (!done) {
        draw();
        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) break;
        if (got == 0) continue;
        if (parent && m.window == parent->id) { /* it waits, but must not lose its new size */
            if ((m.type == MSG_RESIZED && gui_resized(parent, &m) == 0) || m.type == MSG_THEME) resized();
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(box, &m);
        if (m.type == MSG_KEY) done = key(m.a, path, max);
        if (m.type == MSG_WHEEL) scroll_to(first + m.c * 3);
        if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c;
            if (!(buttons & MOUSE_LEFT)) held = 0;
            if (pressed & MOUSE_LEFT) done = click(m.a, m.b, path, max);
            else if (held) drag_bar(m.b);
            hot = under(m.a, m.b);
        }
    }
    if (done == 1) strcpy(last, folder);
    chdir(was);
    gui_window_close(box);
    free(items);
    return done == 1;
}
