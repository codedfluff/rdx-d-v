/* keys - which keys do what on the desktop, and your own.
   Usage: keys                       the window
          keys --list                all of them
          keys --set KEYS WHAT...    KEYS such as Super+Shift+F; WHAT is a
                                     command, or @files, @lock... (--list
                                     shows them). KEYS none: nothing does it
          keys --reset               all as RDX comes
   In the window choose a line and press "Change", then the new keys. "Add"
   puts any program, file or address on a key. */
#include "gui.h"
#include "keys.h"
#include "oneline.h"
#include "ui.h"

#define W 640
#define H 600
#define LIST_Y 52
#define ROW 25
#define ROWS 19

static gui_window *win;
static KeyChoice all[KEY_CHOICES];
static int count, chosen, top, hot = -1, waiting, adding, mouse_x, mouse_y; /* waiting: for the keys to be pressed */
static oneline command;
static char say[160];

static int own(int n) { /* the n-th of the person's own, as its place in all[] */
    for (int i = 0; i < count; i++) if (all[i].does[0] != '@' && !n--) return i;
    return -1;
}
static int own_count(void) { int n = 0; for (int i = 0; i < count; i++) n += all[i].does[0] != '@'; return n; }
static int lines(void) { return KEY_ACTION_COUNT + own_count(); }
static void forget(int i) { memmove(&all[i], &all[i + 1], (size_t)(--count - i) * sizeof(all[0])); }
static void forget_action(const char *id) { for (int i = count - 1; i >= 0; i--) if (all[i].does[0] == '@' && !strcmp(all[i].does + 1, id)) forget(i); }

/* These keys do this from now on, and what they did before has none. */
static int put(int key, int mods, const char *does) {
    char had[200] = "";
    const char *old = keys_do(all, count, key, mods);
    if (key && old && old[0] && strcmp(old, does)) snprintf(had, sizeof(had), "%s", old);
    for (int i = count - 1; i >= 0 && key; i--) if (all[i].key == key && all[i].mods == mods) forget(i);
    if (does[0] == '@') forget_action(does + 1);
    for (int i = 0; i < KEY_ACTION_COUNT && does[0] == '@'; i++) { /* (back to its own: nothing to write) */
        int k, m;
        if (!strcmp(KEY_ACTIONS[i].id, does + 1) && keys_read(KEY_ACTIONS[i].keys, &k, &m) == 0 && k == key && m == mods) goto kept;
    }
    if (count >= KEY_CHOICES - 1 || strlen(does) >= sizeof(all[0].does)) return -1;
    all[count].key = key, all[count].mods = mods, strcpy(all[count++].does, does);
kept:
    if (had[0] == '@') {
        forget_action(had + 1);
        all[count].key = all[count].mods = 0, strcpy(all[count++].does, had);
        for (int i = 0; i < KEY_ACTION_COUNT; i++) if (!strcmp(KEY_ACTIONS[i].id, had + 1)) snprintf(say, sizeof(say), "\"%s\" had these keys; now it has none.", KEY_ACTIONS[i].about);
    } else if (had[0]) snprintf(say, sizeof(say), "They started %.100s before; that is gone.", had);
    return 0;
}
static void save(void) {
    if (keys_save(all, count) != 0) snprintf(say, sizeof(say), "Not saved: %s", last_error());
    else gui_settings_changed();
}
static void line_text(int i, char *what, size_t max, char keys[60]) {
    if (i < KEY_ACTION_COUNT) snprintf(what, max, "%s", KEY_ACTIONS[i].about), keys_for(all, count, KEY_ACTIONS[i].id, keys);
    else { const KeyChoice *c = &all[own(i - KEY_ACTION_COUNT)]; snprintf(what, max, "%s", c->does), keys_name(c->key, c->mods, keys); }
}
static int is_changed(int i) {
    if (i >= KEY_ACTION_COUNT) return 1;
    for (int k = 0; k < count; k++) if (all[k].does[0] == '@' && !strcmp(all[k].does + 1, KEY_ACTIONS[i].id)) return 1;
    return 0;
}

enum { CHANGE, NONE, BACK, ADD, RESET, BUTTONS };
static const struct { const char *label; int x, w; } BUTTON[BUTTONS] = {{"Change...", 14, 90}, {"No keys", 110, 76}, {"As it was", 192, 84}, {"Add a program...", 296, 130}, {"All as they were", 498, 128}};
static int off(int b) { return b == BACK ? chosen >= KEY_ACTION_COUNT || !is_changed(chosen) : b == RESET ? !count : 0; }

static void draw(void) {
    canvas *c = &win->pixels;
    char what[220], keys[60];
    ui_surface(c, 0, 0, W, H, 0, 0xF1F5FA, 0xF1F5FA);
    ui_text(c, 14, 12, "What the keys do", 18, 0, UI_BLUE);
    ui_text(c, 180, 18, "Super is the key with the Windows sign.", 12, 0, UI_FAINT);
    ui_surface(c, 14, LIST_Y, W - 28, ROWS * ROW + 4, 0, 0xFFFFFF, 0xFFFFFF), ui_edge(c, 14, LIST_Y, W - 28, ROWS * ROW + 4, 0, 0xB9C6D6);
    int n = lines();
    if (top > n - ROWS) top = n - ROWS;
    if (top < 0) top = 0;
    for (int i = top; i < n && i < top + ROWS; i++) {
        int y = LIST_Y + 2 + (i - top) * ROW;
        if (i == chosen || i == hot) ui_pick(c, 16, y, W - 46, ROW, i == chosen);
        line_text(i, what, sizeof(what), keys);
        if (i >= KEY_ACTION_COUNT) ui_icon(c, 22, y + 3, 18, ui_icon_for_command(what));
        ui_text_fit(c, i < KEY_ACTION_COUNT ? 24 : 46, y + 5, i < KEY_ACTION_COUNT ? 360 : 338, what, UI_SIZE, 0, UI_INK);
        ui_text(c, 410, y + 5, keys[0] ? keys : "none", UI_SIZE, is_changed(i), keys[0] ? is_changed(i) ? UI_BLUE : UI_INK : UI_FAINT);
    }
    if (n > ROWS) ui_scrollbar(c, W - 29, LIST_Y + 1, 14, ROWS * ROW + 2, top, ROWS, n);
    for (int b = 0; b < BUTTONS; b++) ui_button(c, BUTTON[b].x, H - 38, BUTTON[b].w, 26, b == NONE && chosen >= KEY_ACTION_COUNT ? "Remove" : BUTTON[b].label, (off(b) ? UI_OFF : 0) | (mouse_y >= H - 38 && mouse_y < H - 12 && mouse_x >= BUTTON[b].x && mouse_x < BUTTON[b].x + BUTTON[b].w ? UI_LIT : 0));
    if (say[0] && !waiting && !adding) ui_text_fit(c, 16, H - 60, W - 32, say, 12, 0, UI_BLUE);
    if (waiting || adding) {
        ui_card(c, 110, 190, 420, 130);
        ui_text(c, 130, 204, waiting ? "Press the new keys" : "A program, a file or an address", 17, 1, UI_BLUE);
        if (waiting) {
            if (waiting == 2) snprintf(what, sizeof(what), "%s", command.text);
            else line_text(chosen, what, sizeof(what), keys);
            ui_text_fit(c, 130, 234, 380, what, UI_SIZE, 1, UI_INK);
            ui_paragraph(c, 130, 258, 380, say[0] ? say : "For example Super+Shift and a letter. Escape changes nothing.", UI_SIZE, say[0] ? 0xB03020 : UI_FAINT);
        } else {
            ui_field(c, 130, 236, 380, 28, command.text, command.caret, "calc, /Documents/plan.txt, browser example.org");
            ui_text(c, 130, 274, "Enter goes on to its keys. Escape changes nothing.", UI_SIZE, 0, UI_FAINT);
        }
    }
    gui_update(win, 0, 0, W, H);
}
static void wait_for_keys(int how) { waiting = how, say[0] = 0, gui_catch_keys(win, how != 0); }

static void does(int b) {
    char id[60];
    if (off(b)) return;
    say[0] = 0;
    if (b == CHANGE) wait_for_keys(1);
    else if (b == ADD) adding = 1, oneline_set(&command, "");
    else if (b == RESET) count = 0, chosen = 0, save();
    else if (chosen >= KEY_ACTION_COUNT) { if (b == NONE) forget(own(chosen - KEY_ACTION_COUNT)), chosen--, save(); }
    else {
        snprintf(id, sizeof(id), "@%s", KEY_ACTIONS[chosen].id);
        if (b == NONE) put(0, 0, id);
        else { int k, m; keys_read(KEY_ACTIONS[chosen].keys, &k, &m), put(k, m, id); }
        save();
    }
}
static void pressed(int key, int mods) {
    char id[220];
    if (key == KEY_ESCAPE) { wait_for_keys(0); return; }
    keys_plain(&key, &mods);
    const char *no = keys_refused(key, mods);
    if (no) { snprintf(say, sizeof(say), "%s.", no); return; }
    int how = waiting, i = chosen >= KEY_ACTION_COUNT ? own(chosen - KEY_ACTION_COUNT) : -1;
    wait_for_keys(0);
    if (how == 2) snprintf(id, sizeof(id), "%.199s", command.text);
    else if (i < 0) snprintf(id, sizeof(id), "@%s", KEY_ACTIONS[chosen].id);
    else snprintf(id, sizeof(id), "%s", all[i].does), forget(i);
    if (put(key, mods, id) != 0) snprintf(say, sizeof(say), "There are too many");
    if (id[0] != '@') chosen = lines() - 1, top = chosen;
    save();
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    count = keys_load(all);
    if (argc > 1) {
        char what[220], keys[60];
        int key, mods;
        if (!strcmp(argv[1], "--list")) {
            for (int i = 0; i < lines(); i++) {
                line_text(i, what, sizeof(what), keys);
                if (i < KEY_ACTION_COUNT) printf("%-20s @%-10s %s\n", keys[0] ? keys : "none", KEY_ACTIONS[i].id, what);
                else printf("%-20s %s\n", keys, what);
            }
            return 0;
        }
        if (!strcmp(argv[1], "--reset")) count = 0;
        else if (!strcmp(argv[1], "--set") && argc > 3) {
            const char *no = NULL;
            what[0] = 0;
            for (int i = 3; i < argc; i++) snprintf(what + strlen(what), sizeof(what) - strlen(what), "%s%s", i > 3 ? " " : "", argv[i]);
            if (keys_read(argv[2], &key, &mods) != 0) no = "these are no keys (they look like Super+Shift+F)";
            keys_plain(&key, &mods);
            if (!no && key) no = keys_refused(key, mods);
            if (!no && !key && what[0] != '@') no = "only what RDX does itself can have none";
            int known = what[0] != '@';
            for (int i = 0; i < KEY_ACTION_COUNT; i++) known |= !strcmp(KEY_ACTIONS[i].id, what + 1);
            if (!no && !known) no = "there is no such thing to do (see: keys --list)";
            if (!no && put(key, mods, what) != 0) no = "there are too many";
            if (no) return eprintf("keys: %s\n", no), 1;
            if (say[0]) printf("%s\n", say);
        } else return eprintf("usage: keys, keys --list, keys --set KEYS WHAT, keys --reset\n"), 2;
        if (keys_save(all, count) != 0) return eprintf("keys: %s\n", last_error()), 1;
        gui_settings_changed();
        return 0;
    }
    win = gui_window_new(W, H, "Keyboard shortcuts");
    if (!win) { eprintf("keys: the desktop is not running\n"); return 1; }
    gui_want_hover(win);
    draw();
    int buttons = 0;
    gui_message m;
    while (gui_next(&m, -1) > 0 && m.type != MSG_CLOSE) {
        if (m.type == MSG_KEY) {
            if (waiting) pressed(m.a, m.d);
            else if (adding) {
                if (m.a == KEY_ESCAPE) adding = 0;
                else if (m.a == '\n' || m.a == '\r') { adding = 0; if (command.text[0] && command.text[0] != '@') wait_for_keys(2); }
                else oneline_key(&command, m.a, m.d);
            } else {
                if (m.a == KEY_UP && chosen) chosen--;
                if (m.a == KEY_DOWN && chosen + 1 < lines()) chosen++;
                if (chosen < top) top = chosen;
                if (chosen >= top + ROWS) top = chosen - ROWS + 1;
                if (m.a == '\n' || m.a == '\r') does(CHANGE);
                if (m.a == KEY_DELETE) does(NONE);
            }
        } else if (m.type == MSG_WHEEL) top += m.c * 3;
        else if (m.type == MSG_MOUSE) {
            int press = m.c & ~buttons & MOUSE_LEFT;
            static u64 last;
            buttons = m.c, mouse_x = m.a, mouse_y = m.b, hot = -1;
            if (waiting || adding) { if (press && (m.a < 110 || m.a >= 530 || m.b < 190 || m.b >= 320)) { adding = 0; if (waiting) wait_for_keys(0); } draw(); continue; }
            if (m.a >= W - 29 && m.a < W - 15 && m.b >= LIST_Y && m.b < LIST_Y + ROWS * ROW && (m.c & MOUSE_LEFT)) top = (m.b - LIST_Y) * lines() / (ROWS * ROW) - ROWS / 2;
            else if (m.a >= 14 && m.a < W - 29 && m.b >= LIST_Y + 2 && m.b < LIST_Y + 2 + ROWS * ROW) {
                int i = top + (m.b - LIST_Y - 2) / ROW;
                if (i < lines()) hot = i;
                if (press && hot >= 0) {
                    if (chosen == hot && uptime_ms() - last < 450) does(CHANGE);
                    chosen = hot, last = uptime_ms();
                }
            }
            for (int b = 0; press && b < BUTTONS; b++) if (m.b >= H - 38 && m.b < H - 12 && m.a >= BUTTON[b].x && m.a < BUTTON[b].x + BUTTON[b].w) does(b);
            if (chosen < 0) chosen = 0;
        } else if (m.type != MSG_THEME) continue;
        draw();
    }
    gui_window_close(win);
    return 0;
}
