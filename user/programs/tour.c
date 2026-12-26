/* tour - a look around for somebody who starts RDX for the first time:
   five pages with the name, the looks, and where things are. The desktop
   opens it when it starts on a disk where nobody has been (the "toured"
   setting); later it is in the start menu. */
#include "oneline.h"
#include "ui.h"

#define W 660
#define H 460
#define PAGES 5
#define LEFT 36
#define ROOM (W - 2 * LEFT)

enum { ON_BACK = 1, ON_NEXT, ON_SKIP, ON_HELP, ON_KEYS, ON_DOT, ON_THEME = 20, ON_TEXT = 40, ON_TRY = 60 };

static gui_window *win;
static int page, lit;
static oneline name;
static struct { int x, y, w, h, id; } hits[32];
static int hit_count;

static void hit(int x, int y, int w, int h, int id) {
    if (hit_count < 32) hits[hit_count].x = x, hits[hit_count].y = y, hits[hit_count].w = w, hits[hit_count].h = h, hits[hit_count++].id = id;
}

static void button(canvas *c, int x, int y, int w, const char *label, int id, int state) {
    ui_button(c, x, y, w, 30, label, state | (lit == id ? UI_LIT : 0));
    hit(x, y, w, 30, id);
}

static void row(canvas *c, int y, int icon, const char *title, const char *about) {
    ui_icon(c, LEFT, y, 32, icon);
    ui_text(c, LEFT + 48, y - 2, title, 14, 1, UI_INK);
    ui_paragraph(c, LEFT + 48, y + 17, ROOM - 48, about, UI_SIZE, UI_FAINT);
}

/* A key as it looks on a keyboard; where the next thing goes. */
static int key(canvas *c, int x, int y, const char *label) {
    int w = ui_text_width(label, UI_SIZE, 1) + 18;
    ui_surface(c, x, y, w, 24, 4, 0xFFFFFF, 0xE2E9F1);
    ui_edge(c, x, y, w, 24, 4, 0xA9B6C6);
    ui_text(c, x + 9, y + 4, label, UI_SIZE, 1, UI_INK);
    return x + w + 6;
}

static void key_row(canvas *c, int y, const char *a, const char *b, const char *about) {
    int x = key(c, LEFT, y, a);
    if (b) key(c, x, y, b);
    ui_text_fit(c, LEFT + 190, y + 4, ROOM - 190, about, UI_SIZE, 0, UI_INK);
}

static void draw(void) {
    canvas *c = &win->pixels;
    hit_count = 0;
    fill_rect(c, 0, 0, W, H, UI_PAPER);
    ui_box(c, 0, 0, W, 84, 0, ui_accent(0x3C8AD8), ui_accent(0x174C85));
    ui_icon(c, LEFT, 18, 48, ICON_RDX);
    static const char *TITLES[PAGES] = {"Welcome to RDX", "Make it look like yours", "Finding things", "Many windows", "You are ready"};
    static const char *UNDER[PAGES] = {"A short look around: five pages, one minute.", "You can change all of this later in the Control panel.", "One key opens nearly everything.",
                                       "They arrange themselves.", "That was all. Have fun."};
    ui_text(c, LEFT + 66, 18, TITLES[page], 22, 1, 0xFFFFFF);
    ui_text(c, LEFT + 66, 50, UNDER[page], 14, 0, 0xDCEBFA);
    if (page == 0) {
        int y = ui_paragraph(c, LEFT, 108, ROOM, "RDX is an operating system of its own: its kernel, this desktop, the browser and nearly all programs were written for it. It works much like the systems you know, with a start menu, a taskbar, folders and a Trash you can take things back out of.", 14, UI_INK);
        if (user_id()) { /* (the account has a name) */
            ui_paragraph(c, LEFT, y + 22, ROOM, "This is your own desktop: its files, settings and background are yours, and nobody else who uses this computer can open them. Your picture and your password are in the Control panel, under Accounts.", 14, UI_INK);
        } else {
        ui_text(c, LEFT, y + 22, "What should it call you?", 14, 1, UI_INK);
        ui_field(c, LEFT, y + 48, 280, 30, name.text, name.caret, "Your name");
        ui_paragraph(c, LEFT, y + 90, ROOM, "It is shown on the start menu and the lock screen, and stays on this disk.", UI_SIZE, UI_FAINT);
        }
    } else if (page == 1) {
        int step = ROOM / 4, bw = step - 16, accent = ui_theme_accent(), dark = ui_theme_dark();
        for (int i = 0; i < UI_THEME_COUNT; i++) {
            const ui_theme_set *t = &UI_THEMES[i];
            int x = LEFT + i % 4 * step + 8, y = 104 + i / 4 * 116, on = t->accent == accent && t->dark == dark;
            if (on || lit == ON_THEME + i) ui_pick(c, x - 6, y - 6, bw + 12, 110, on);
            ui_theme_picture(c, x, y, bw, 78, t);
            ui_text(c, x + (bw - ui_text_width(t->name, UI_SIZE, 0)) / 2, y + 83, t->name, UI_SIZE, 0, on ? UI_BLUE : UI_INK);
            hit(x - 6, y - 6, bw + 12, 110, ON_THEME + i);
        }
        static const char *SIZES[] = {"Usual", "Larger", "Largest"};
        ui_text(c, LEFT, 351, "Text", 14, 1, UI_INK);
        for (int i = 0; i < 3; i++) button(c, LEFT + 60 + i * 96, 345, 90, SIZES[i], ON_TEXT + i, ui_text_size() == i ? UI_ON : 0);
    } else if (page == 2) {
        row(c, 108, ICON_RDX, "The start menu", "The round button at the bottom left, or the Super key (the one with the Windows sign). Then just type: it finds programs, files and settings, and works out sums.");
        row(c, 178, ICON_FILES, "Your files", "Documents, Pictures, Music and Downloads are in Files. What you delete goes to the Trash first.");
        row(c, 238, ICON_BROWSER, "The internet", "The web browser is on the taskbar. If a page does not come, the network page of the Control panel says why.");
        row(c, 298, ICON_CONTROL, "Settings", "Everything is in the Control panel, with a search box.");
        button(c, LEFT + 48, 350, 130, "Try the start menu", ON_TRY, 0);
    } else if (page == 3) {
        ui_paragraph(c, LEFT, 104, ROOM, "Drag a window to a side of the screen and it fills that half; to a corner, a quarter; to the top, everything. The same with keys:", 14, UI_INK);
        key_row(c, 160, "Super", "arrows", "Left half, right half, everything, and back");
        key_row(c, 192, "Alt", "Tab", "From one window to the next");
        key_row(c, 224, "Super", "Tab", "All windows at once, and four desktops");
        key_row(c, 256, "Super", "D", "Put them all away, and bring them back");
        key_row(c, 288, "Super", "R", "Run something by its name");
        key_row(c, 320, "Super", "V", "What you copied lately");
        key_row(c, 352, "Super", "L", "Lock the screen");
    } else {
        row(c, 108, ICON_HELP, "Help", "Pages about everything RDX can do, with a search. In the start menu, or press Super and F1.");
        row(c, 168, ICON_DOOM, "Games", "Mines, Solitaire, Blocks and Doom are under All programs.");
        row(c, 218, ICON_TERMINAL, "The terminal", "The shell understands what other Unix shells do. Type help there.");
        row(c, 268, ICON_LOCK, "A password", "None is set. If others use this computer, set one in the Control panel under Desktop.");
        button(c, LEFT + 48, 334, 110, "Open Help", ON_HELP, 0);
        button(c, LEFT + 168, 334, 150, "Set a password", ON_KEYS, 0);
    }
    ui_box(c, 0, H - 56, W, 56, 0, UI_PANEL, UI_PANEL);
    ui_box(c, 0, H - 56, W, 1, 0, UI_RULE, UI_RULE);
    if (page < PAGES - 1) button(c, LEFT, H - 43, 100, "Skip the tour", ON_SKIP, 0);
    for (int i = 0; i < PAGES; i++) {
        int x = W / 2 - PAGES * 10 + i * 20;
        ui_box(c, x + 4, H - 33, 10, 10, 5, i == page ? UI_BLUE : UI_RULE, i == page ? UI_BLUE : UI_RULE);
        hit(x, H - 40, 20, 24, ON_DOT + i);
    }
    if (page) button(c, W - LEFT - 190, H - 43, 88, "Back", ON_BACK, 0);
    button(c, W - LEFT - 96, H - 43, 96, page == PAGES - 1 ? "Done" : "Next", ON_NEXT, UI_ON);
    gui_update(win, 0, 0, W, H);
}

static void save_name(void) {
    if (user_id()) return;
    char was[64] = "";
    gui_setting("name", was, sizeof(was));
    name.text[31] = 0;
    if (!strcmp(was, name.text)) return;
    gui_setting_set("name", name.text[0] ? name.text : NULL);
    gui_settings_changed();
}

/* 1 when it is over. */
static int choose(int id) {
    if (page == 0) save_name();
    if (id == ON_SKIP) return 1;
    if (id == ON_BACK && page) page--;
    if (id == ON_NEXT && ++page == PAGES) return 1;
    if (id >= ON_DOT && id < ON_DOT + PAGES) page = id - ON_DOT;
    if (id == ON_HELP) gui_launch("help");
    if (id == ON_KEYS) gui_launch("control desktop");
    if (id == ON_TRY) gui_power(GUI_START_MENU);
    if (id >= ON_THEME && id < ON_THEME + UI_THEME_COUNT) {
        ui_theme_apply(UI_THEMES[id - ON_THEME].set);
        ui_theme_read();
        gui_settings_changed();
    }
    if (id >= ON_TEXT && id < ON_TEXT + 3) {
        char size[4] = {(char)('0' + id - ON_TEXT), 0};
        gui_setting_set("textsize", id == ON_TEXT ? NULL : size);
        ui_theme_read();
        gui_settings_changed();
    }
    return 0;
}

int main(void) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        eprintf("tour: the desktop is not running\n");
        return 1;
    }
    char was[64] = "";
    gui_setting("name", was, sizeof(was));
    oneline_set(&name, was);
    gui_setting_set("toured", "1"); /* (once is enough, also if it is not looked at) */
    win = gui_window_new(W, H, "Welcome");
    if (!win) return 1;
    gui_want_hover(win);
    draw();
    gui_message m;
    int held = 0;
    while (gui_next(&m, -1) > 0 && m.type != MSG_CLOSE) {
        if (m.type == MSG_THEME) draw();
        else if (m.type == MSG_KEY) {
            int over = 0;
            if (m.a == KEY_ESCAPE) over = 1;
            else if (m.a == '\n' || m.a == '\r' || (page && m.a == KEY_RIGHT)) over = choose(ON_NEXT);
            else if (page && m.a == KEY_LEFT) choose(ON_BACK);
            else if (!page) oneline_key(&name, m.a, m.d);
            if (over) break;
            draw();
        } else if (m.type == MSG_MOUSE) {
            int on = 0, down = (m.c & MOUSE_LEFT) && !held;
            held = m.c & MOUSE_LEFT;
            for (int i = 0; i < hit_count; i++)
                if (m.a >= hits[i].x && m.a < hits[i].x + hits[i].w && m.b >= hits[i].y && m.b < hits[i].y + hits[i].h) on = hits[i].id;
            if (on != lit) {
                lit = on;
                draw();
            }
            if (down && on) {
                if (choose(on)) break;
                draw();
            }
        }
    }
    save_name();
    return 0;
}
