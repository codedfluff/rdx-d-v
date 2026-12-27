/* terminal - a terminal window on the desktop, with a shell in it.

   The shell runs in a pseudo-terminal, so to it this window is just like
   the console: it edits lines, shows its prompt, and full-screen programs
   (edit, top, less) work. Closing the window hangs up the shell.

   Several can be in one window: as tabs, and side by side.
     Ctrl+Shift+T       another tab
     Ctrl+Tab           the next one (with Shift the one before; Alt+1 to 9)
     Ctrl+Shift+D       split: another one on the right
     Ctrl+Shift+E       split: another one below
     Alt and an arrow   go to the one on that side
     Ctrl+Shift+W       close this one
   The line between two can be moved with the mouse.

   What went off the top is kept (10000 lines): the wheel and Shift with
   Page Up and Page Down go through it, Ctrl+Shift+F finds something in it.
   Typing returns to the end.

   Dragging with the mouse selects text and copies it to the clipboard; a
   double click takes a word, three clicks take a line. Ctrl+Shift+V pastes,
   and the right button opens a menu. Where a program uses the mouse
   itself, hold Shift. Ctrl and a click opens the address or the file whose
   name is under the pointer.

   Ctrl with + and - makes the text bigger and smaller (kept for the next
   terminal), Ctrl+0 as it was.

   Started with a command - which is how the desktop and the file manager
   run text programs - the window is titled "Terminal - name.exe" and stays
   open when the program finishes, until a key is pressed, so its output can
   be read. The shell in a terminal window also renames the window after
   whatever it is running, with the standard escape sequence for that
   (ESC ] 0 ; title BEL).

   Usage: terminal [command]    (default: sh) */
#include "gui.h"
#include "ui.h"
#include "print.h"
#include "../terminal/screen.c"
#include "../terminal/view.c"

#define MAX_TABS 20
#define MAX_PANES 40
#define STRIP 30  /* the height of the tabs, when there are several */
#define BORDER 5  /* between two panes */
#define SMALL_W 90
#define SMALL_H 50

/* A tab's window is split in two, and those again: a tree with the panes at
   its ends. */
typedef struct Node {
    struct Node *up, *part[2];
    Pane *pane;         /* or, if NULL, the two parts */
    int stacked;        /* one above the other */
    int share;          /* the first one's, of 1000 */
    int x, y, w, h;
} Node;

typedef struct {
    Node *root;
    Pane *last; /* the one that had the keys */
} Tab;

static Tab tabs[MAX_TABS];
static int tab_count, tab_now;
static char shown_title[GUI_TEXT];
static int closing; /* the window is to go */
static Node *moving; /* the split whose border is being moved */
static int tab_lit = -1; /* what of the strip the pointer is on: a tab, its x (+100), the + (200) */

static int strip_height(void) { return tab_count > 1 ? STRIP : 0; }

/* ---------------------------------------------------------------- the tree */

static int panes_of(Node *n, Pane **out, int count) {
    if (n->pane) {
        out[count] = n->pane;
        return count + 1;
    }
    return panes_of(n->part[1], out, panes_of(n->part[0], out, count));
}

static int all_panes(Pane **out) {
    int count = 0;
    for (int i = 0; i < tab_count; i++) count = panes_of(tabs[i].root, out, count);
    return count;
}

static Node *node_of(Node *n, const Pane *p) {
    if (n->pane) return n->pane == p ? n : NULL;
    Node *found = node_of(n->part[0], p);
    return found ? found : node_of(n->part[1], p);
}

static int tab_of(const Pane *p) {
    for (int i = 0; i < tab_count; i++)
        if (node_of(tabs[i].root, p)) return i;
    return -1;
}

static int is_shown(const Pane *p) { return tab_count && node_of(tabs[tab_now].root, p) != NULL; }

/* ---------------------------------------------------------------- titles and tabs */

static const char *title_of(const Pane *p) { return p->running[0] ? p->running : p->name; }

static void show_title(void) {
    char title[GUI_TEXT];
    const char *what = title_of(now);
    snprintf(title, sizeof(title), *what ? "Terminal - %s" : "Terminal", what);
    utf8_trim(title);
    if (!strcmp(title, shown_title)) return;
    strcpy(shown_title, title);
    gui_set_title(win, title);
}

static int tab_width(void) {
    int w = (win->width - 40) / tab_count;
    return w > 190 ? 190 : w;
}

static void draw_strip(void) {
    if (tab_count < 2) return;
    canvas *g = &win->pixels;
    int w = tab_width();
    fill_rect(g, 0, 0, win->width, STRIP, 0x1A2130);
    for (int i = 0; i < tab_count; i++) {
        int x = 4 + i * w, chosen = i == tab_now, lit = tab_lit % 100 == i && tab_lit >= 0 && tab_lit < 200;
        if (chosen || lit) ui_box(g, x, 4, w - 2, STRIP, 5, chosen ? BG : 0x263042, chosen ? BG : 0x263042);
        else if (i && i != tab_now + 1) fill_rect(g, x - 1, 10, 1, STRIP - 18, 0x3A465A);
        const char *title = title_of(tabs[i].last);
        const char *folder = tabs[i].last->s.folder;
        if (!*title) title = !folder[0] || !folder[1] ? "Shell" : strrchr(folder, '/') && strrchr(folder, '/')[1] ? strrchr(folder, '/') + 1 : folder;
        if (tabs[i].last->rang && !chosen) fill_rect(g, x + 7, 15, 5, 5, 0xFFB454);
        ui_text_fit(g, x + 16, 8, w - 42, title, 12, chosen, chosen ? 0xFFFFFF : 0xAEB9C9);
        if ((chosen || lit) && w > 60) {
            if (tab_lit == 100 + i) ui_box(g, x + w - 23, 9, 16, 16, 4, 0x4A5870, 0x4A5870);
            for (int k = 0; k < 7; k++) fill_rect(g, x + w - 19 + k, 13 + k, 2, 1, 0xC8D0DC), fill_rect(g, x + w - 19 + k, 19 - k, 2, 1, 0xC8D0DC);
        }
    }
    fill_rect(g, 0, STRIP - 1, win->width, 1, BG);
    int x = 4 + tab_count * w + 6;
    if (tab_lit == 200) ui_box(g, x, 6, 20, 20, 4, 0x3A465A, 0x3A465A);
    fill_rect(g, x + 5, 15, 11, 1, 0xC8D0DC);
    fill_rect(g, x + 10, 10, 1, 11, 0xC8D0DC);
    gui_update(win, 0, 0, win->width, STRIP);
}

static int strip_hit(int x, int y) {
    if (tab_count < 2 || y < 0 || y >= STRIP || x < 4) return -1;
    int w = tab_width(), i = (x - 4) / w;
    if (i >= tab_count) return x < 4 + tab_count * w + 30 ? 200 : -1;
    return x - 4 - i * w >= w - 25 && w > 60 ? 100 + i : i;
}

/* ---------------------------------------------------------------- the layout */

static void place_pane(Pane *p, int x, int y, int w, int h) {
    int cols = (w - 2 * PAD) / cell_w, rows = (h - 2 * PAD) / cell_h;
    cols = cols < 2 ? 2 : cols > MAX_COLS ? MAX_COLS : cols;
    rows = rows < 1 ? 1 : rows > MAX_ROWS ? MAX_ROWS : rows;
    p->x = x, p->y = y, p->w = w, p->h = h;
    if (cols != p->s.cols || rows != p->s.rows) {
        screen_resize(&p->s, cols, rows);
        pty_resize(p->master, cols, rows);
        p->chosen = p->link = p->up = 0;
        p->found = -1;
        p->drawn_cy = p->s.cy;
    }
    touch_all(&p->s);
}

static void lay_out(Node *n, int x, int y, int w, int h) {
    n->x = x, n->y = y, n->w = w, n->h = h;
    if (n->pane) {
        place_pane(n->pane, x, y, w, h);
        return;
    }
    int all = (n->stacked ? h : w) - BORDER, first = all * n->share / 1000;
    canvas *g = &win->pixels;
    if (n->stacked) {
        lay_out(n->part[0], x, y, w, first);
        lay_out(n->part[1], x, y + first + BORDER, w, all - first);
        fill_rect(g, x, y + first, w, BORDER, 0x1A2130);
        fill_rect(g, x, y + first + BORDER / 2, w, 1, 0x4A5870);
    } else {
        lay_out(n->part[0], x, y, first, h);
        lay_out(n->part[1], x + first + BORDER, y, all - first, h);
        fill_rect(g, x + first, y, BORDER, h, 0x1A2130);
        fill_rect(g, x + first + BORDER / 2, y, 1, h, 0x4A5870);
    }
}

/* Everything again: another size, tab or split. */
static void show_all(void) {
    gui_pointer(win, 0, strip_height(), win->width, win->height - strip_height(), POINT_TEXT);
    if (!tab_count) return;
    Pane *seen[MAX_PANES];
    fill_rect(&win->pixels, 0, 0, win->width, win->height, BG);
    lay_out(tabs[tab_now].root, 0, strip_height(), win->width, win->height - strip_height());
    now = tabs[tab_now].last;
    now->rang = 0;
    int count = panes_of(tabs[tab_now].root, seen, 0);
    several = count > 1;
    for (int i = 0; i < count; i++) draw_pane(seen[i]);
    draw_strip();
    show_title();
    gui_update(win, 0, 0, win->width, win->height);
}

static void focus_told(Pane *p, int on) {
    if (p && p->s.tell_focus) type(p, on ? "\x1b[I" : "\x1b[O", 3);
}

static void go_to_pane(Pane *p) {
    if (p == now) return;
    Pane *was = now;
    int same = is_shown(p);
    focus_told(was, 0);
    if (!same) tab_now = tab_of(p);
    tabs[tab_now].last = now = p;
    if (focused) focus_told(p, 1);
    if (same) {
        touch_all(&was->s);
        touch_all(&p->s);
        draw_pane(was);
        draw_pane(p);
        draw_strip();
        show_title();
    } else show_all();
}

static void go_to_tab(int i) {
    if (i >= 0 && i < tab_count && i != tab_now) go_to_pane(tabs[i].last);
}

/* ---------------------------------------------------------------- opening and closing */

/* Show a line of our own. */
static void say(Pane *p, const char *text) { screen_put(&p->s, text, strlen(text)); }

/* A terminal with this running in it, in the folder of `like`. */
static Pane *new_pane(const char *command, const char *name, const Pane *like, int cols, int rows) {
    Pane *had[MAX_PANES];
    if (all_panes(had) >= MAX_PANES) return NULL;
    int ends[2];
    if (pty_open(ends) != 0) return NULL;
    Pane *p = calloc(1, sizeof(Pane));
    if (!p) {
        close(ends[0]);
        close(ends[1]);
        return NULL;
    }
    screen_init(&p->s, cols, rows);
    p->master = ends[0];
    p->found = -1;
    p->own_program = name != NULL;
    snprintf(p->name, sizeof(p->name), "%s", name ? name : "");
    pty_resize(p->master, cols, rows);
    char here[300];
    getcwd(here, sizeof(here));
    int moved = like && like->s.folder[0] && chdir(like->s.folder) == 0;
    getcwd(p->s.folder, sizeof(p->s.folder));
    p->child = spawn_fds(command, ends[1], ends[1], ends[1]);
    if (moved) chdir(here);
    close(ends[1]);
    /* A program with no shell around it: Ctrl+C goes straight to it, and
       closing the window hangs it up. */
    if (name && p->child >= 0) pty_foreground(p->master, &p->child, 1);
    if (p->child < 0) {
        say(p, "cannot start ");
        say(p, command);
        say(p, ": ");
        say(p, last_error());
        p->over = 1;
    }
    return p;
}

static Node *new_node(Pane *p) {
    Node *n = need(calloc(1, sizeof(Node)));
    n->pane = p;
    n->share = 500;
    return n;
}

static void add_tab(Pane *p) {
    if (!p) return;
    int at = tab_count ? tab_now + 1 : 0;
    memmove(&tabs[at + 1], &tabs[at], sizeof(Tab) * (size_t)(tab_count - at));
    tabs[at] = (Tab){new_node(p), p};
    tab_count++;
    if (now) focus_told(now, 0);
    tab_now = at;
    now = p;
}

static void new_tab(void) {
    if (tab_count >= MAX_TABS) return;
    add_tab(new_pane("sh", NULL, now, now->s.cols, now->s.rows));
    show_all();
}

static void split(int stacked) {
    Node *n = node_of(tabs[tab_now].root, now);
    if (stacked ? n->h < 2 * SMALL_H + BORDER : n->w < 2 * SMALL_W + BORDER) return;
    Pane *p = new_pane("sh", NULL, now, now->s.cols, now->s.rows);
    if (!p) return;
    focus_told(now, 0);
    n->part[0] = new_node(n->pane);
    n->part[1] = new_node(p);
    n->part[0]->up = n->part[1]->up = n;
    n->pane = NULL;
    n->stacked = stacked;
    n->share = 500;
    tabs[tab_now].last = p;
    show_all();
}

/* Take a terminal away; closing our end of it hangs up what runs in it. */
static void close_pane(Pane *p) {
    int t = tab_of(p);
    if (t < 0) return;
    Node *n = node_of(tabs[t].root, p), *up = n->up;
    moving = NULL;
    if (up) { /* the other half takes the whole place */
        Node *other = up->part[up->part[0] == n];
        Node *above = up->up;
        int x = up->x, y = up->y, w = up->w, h = up->h;
        *up = *other;
        up->up = above;
        up->x = x, up->y = y, up->w = w, up->h = h;
        for (int i = 0; i < 2; i++)
            if (up->part[i]) up->part[i]->up = up;
        free(other);
        if (tabs[t].last == p) {
            Pane *rest[MAX_PANES];
            panes_of(up, rest, 0);
            tabs[t].last = rest[0];
        }
    } else {
        memmove(&tabs[t], &tabs[t + 1], sizeof(Tab) * (size_t)(tab_count - t - 1));
        tab_count--;
        if (tab_now > t || tab_now >= tab_count) tab_now--;
    }
    free(n);
    close(p->master);
    screen_free(&p->s);
    free(p->waiting);
    free(p);
    tab_lit = -1;
    if (!tab_count) {
        closing = 1;
        now = NULL;
        return;
    }
    show_all();
}

/* The program has ended. Of one without a shell the output stays until it
   has been read. */
static void ended(Pane *p) {
    if (!p->own_program || p->child < 0) {
        close_pane(p);
        return;
    }
    int status = wait(p->child);
    char text[120];
    p->running[0] = 0;
    use_other(&p->s, 0);
    p->s.fg = 0x6C7380;
    p->s.bg = 0;
    if (status == 0) snprintf(text, sizeof(text), "[%s finished]", p->name);
    else if (status == -1) snprintf(text, sizeof(text), "[%s was stopped]", p->name);
    else if (status == CRASHED) snprintf(text, sizeof(text), "[%s crashed: there is a report in /crashes]", p->name);
    else snprintf(text, sizeof(text), "[%s exited with code %d]", p->name, status);
    say(p, p->s.cx ? "\r\n\n" : "\r\n");
    say(p, text);
    say(p, "  Press any key to close this window.");
    p->over = 1;
}

/* ---------------------------------------------------------------- what the program sends */

static void take_output(Pane *p) {
    static char buf[32768];
    u64 began = uptime_ms();
    int over = 0;
    do {
        i64 n = read(p->master, buf, sizeof(buf));
        if (n <= 0) {
            over = 1;
            break;
        }
        screen_put(&p->s, buf, (size_t)n);
        if (p->s.answer_len) {
            type(p, p->s.answer, (size_t)p->s.answer_len);
            p->s.answer_len = 0;
        }
        pollfd more = {p->master, POLLIN, 0};
        if (poll(&more, 1, 0) <= 0 || !(more.revents & (POLLIN | POLLHUP))) break;
    } while (uptime_ms() - began < 12); /* (then what was typed gets its turn) */
    int strip = 0;
    if (p->s.new_title) {
        strcpy(p->running, p->s.title);
        p->s.new_title = 0;
        strip = 1;
    }
    if (p->s.new_folder) {
        p->s.new_folder = 0;
        strip = 1;
    }
    if (p->s.bell) {
        p->s.bell = 0;
        if (!is_shown(p)) p->rang = strip = 1;
    }
    if (over) {
        ended(p);
        if (closing) return;
        /* (p may be gone) */
        Pane *left[MAX_PANES];
        int count = all_panes(left), there = 0;
        for (int i = 0; i < count; i++) there |= left[i] == p;
        if (!there) return;
    }
    if (is_shown(p)) draw_pane(p);
    if (strip || over) {
        draw_strip();
        show_title();
    }
}

/* ---------------------------------------------------------------- keys */

/* The text bigger or smaller: as many characters as fit then. */
static void text_size(int to) {
    char value[8];
    if (to < 6 || to > 20 || to == cell_w) return;
    cell_w = to;
    cell_h = 2 * to;
    snprintf(value, sizeof(value), "%d", to);
    gui_setting_set("terminal_text", value);
    show_all();
}

/* What terminals of other systems send for a key that is no letter. */
static int strict_key(const Pane *p, int key, int mods, char *out, size_t max) {
    static const struct { int key; char last; int number; } KEYS[] = {
        {KEY_UP, 'A', 0}, {KEY_DOWN, 'B', 0}, {KEY_RIGHT, 'C', 0}, {KEY_LEFT, 'D', 0}, {KEY_HOME, 'H', 0}, {KEY_END, 'F', 0},
        {KEY_INSERT, '~', 2}, {KEY_DELETE, '~', 3}, {KEY_PAGE_UP, '~', 5}, {KEY_PAGE_DOWN, '~', 6},
        {KEY_F1, 'P', 0}, {KEY_F1 + 1, 'Q', 0}, {KEY_F1 + 2, 'R', 0}, {KEY_F1 + 3, 'S', 0}, {KEY_F1 + 4, '~', 15}, {KEY_F1 + 5, '~', 17},
        {KEY_F1 + 6, '~', 18}, {KEY_F1 + 7, '~', 19}, {KEY_F1 + 8, '~', 20}, {KEY_F1 + 9, '~', 21}, {KEY_F1 + 10, '~', 23}, {KEY_F1 + 11, '~', 24}};
    int with = 1 + (mods & MOD_SHIFT ? 1 : 0) + (mods & MOD_ALT ? 2 : 0) + (mods & MOD_CTRL ? 4 : 0);
    for (int i = 0; i < (int)(sizeof(KEYS) / sizeof(KEYS[0])); i++) {
        if (KEYS[i].key != key) continue;
        if (KEYS[i].number) return with > 1 ? snprintf(out, max, "\x1b[%d;%d~", KEYS[i].number, with) : snprintf(out, max, "\x1b[%d~", KEYS[i].number);
        if (with > 1) return snprintf(out, max, "\x1b[1;%d%c", with, KEYS[i].last);
        return snprintf(out, max, "\x1b%c%c", key >= KEY_F1 || p->s.app_keys ? 'O' : '[', KEYS[i].last);
    }
    return 0;
}

static void send_key(Pane *p, int key, int mods) {
    char out[24];
    int n = 0;
    if (p->up) { /* typing returns to the end */
        p->up = 0;
        touch_all(&p->s);
    }
    drop_selection(p);
    if (p->s.strict) {
        n = strict_key(p, key, mods, out, sizeof(out));
        if (!n && key < KEY_SPECIAL) {
            if (mods & MOD_ALT) out[n++] = 0x1B;
            if (key == '\n') key = '\r';
            if (key == 8) key = 127;
            char text[5];
            int k = key_text(key, text);
            if (k) memcpy(out + n, text, (size_t)k), n += k;
            else out[n++] = (char)key;
        }
    } else {
        if (key > KEY_SWITCH_BACK) return; /* (F1 and the like: RDX's text programs do not know them) */
        n = key_text(key, out); /* (a character as UTF-8, an arrow as its byte) */
        if (!n) out[n++] = (char)key;
    }
    type(p, out, (size_t)n);
    draw_pane(p);
}

static void find_key(Pane *p, int key, int mods) {
    char was[sizeof(p->find)];
    strcpy(was, p->find);
    if (key == KEY_ESCAPE) {
        p->finding = 0;
        touch_all(&p->s);
    } else if (key == '\n' || key == '\r' || key == KEY_UP || key == KEY_DOWN) {
        find_next(p, key == KEY_DOWN || (key != KEY_UP && (mods & MOD_SHIFT)) ? 1 : -1);
    } else {
        text_edit(p->find, sizeof(p->find), &p->find_caret, key);
        if (strcmp(was, p->find)) { /* (from the end again) */
            p->found = -1;
            find_next(p, -1);
        }
    }
    draw_pane(p);
}

/* The pane next to this one on one side. */
static Pane *beside(const Pane *p, int key) {
    Pane *all[MAX_PANES], *best = NULL;
    int count = panes_of(tabs[tab_now].root, all, 0), best_far = 1 << 30;
    int mx = p->x + p->w / 2, my = p->y + p->h / 2;
    for (int i = 0; i < count; i++) {
        const Pane *q = all[i];
        int along = key == KEY_LEFT || key == KEY_RIGHT, far, off;
        if (q == p) continue;
        far = key == KEY_LEFT ? p->x - (q->x + q->w) : key == KEY_RIGHT ? q->x - (p->x + p->w) : key == KEY_UP ? p->y - (q->y + q->h) : q->y - (p->y + p->h);
        if (far < 0) continue;
        if (along) off = my < q->y ? q->y - my : my > q->y + q->h ? my - q->y - q->h : 0;
        else off = mx < q->x ? q->x - mx : mx > q->x + q->w ? mx - q->x - q->w : 0;
        if (far + off * 4 < best_far) best = all[i], best_far = far + off * 4;
    }
    return best;
}

/* 1 if the key is for the terminal itself. */
static int own_key(int key, int mods) {
    int three = mods & (MOD_CTRL | MOD_SHIFT | MOD_ALT);
    if (three == (MOD_CTRL | MOD_SHIFT)) {
        switch (key) {
        case CTRL('T'): new_tab(); return 1;
        case CTRL('W'): close_pane(now); return 1;
        case CTRL('D'): split(0); return 1;
        case CTRL('E'): split(1); return 1;
        case CTRL('C'): copy_selection(now); return 1;
        case CTRL('V'): paste(now); return 1;
        case CTRL('F'):
            now->finding = 1;
            now->find_caret = (int)strlen(now->find);
            now->found = -1;
            if (now->find[0]) find_next(now, -1);
            touch_all(&now->s);
            draw_pane(now);
            return 1;
        }
    }
    if (key == '\t' && (mods & MOD_CTRL)) {
        if (tab_count > 1) go_to_tab((tab_now + (mods & MOD_SHIFT ? tab_count - 1 : 1)) % tab_count);
        return tab_count > 1;
    }
    if (three == MOD_ALT && key >= '1' && key <= '9' && tab_count > 1) {
        go_to_tab(key - '1');
        return 1;
    }
    if (three == MOD_ALT && (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) && several) {
        Pane *to = beside(now, key);
        if (to) go_to_pane(to);
        return 1;
    }
    if (three == MOD_SHIFT && (key == KEY_PAGE_UP || key == KEY_PAGE_DOWN || key == KEY_HOME || key == KEY_END) && !now->s.on_other) {
        if (key == KEY_HOME) scroll_to(now, 0);
        else if (key == KEY_END) scroll_to(now, screen_line(&now->s));
        else scroll_by(now, key == KEY_PAGE_UP ? 1 - now->s.rows : now->s.rows - 1);
        draw_pane(now);
        return 1;
    }
    if ((mods & MOD_CTRL) && !(mods & MOD_ALT) && (key == '+' || key == '=' || key == '-' || key == '0')) {
        text_size(key == '0' ? CHAR_WIDTH : key == '-' ? cell_w - 1 : cell_w + 1);
        return 1;
    }
    return 0;
}

static void key_pressed(const gui_message *m) {
    if (m->a == CTRL('V') && m->b == 1) { /* (chosen from what was copied lately) */
        paste(now);
        return;
    }
    if (now->link) {
        drop_link(now);
        draw_pane(now);
    }
    if (own_key(m->a, m->d)) return;
    if (now->finding) find_key(now, m->a, m->d);
    else if (now->over) close_pane(now);
    else send_key(now, m->a, m->d);
}

/* ---------------------------------------------------------------- the mouse */

static Pane *pane_at(int x, int y) {
    Pane *all[MAX_PANES];
    int count = panes_of(tabs[tab_now].root, all, 0);
    for (int i = 0; i < count; i++)
        if (x >= all[i]->x && x < all[i]->x + all[i]->w && y >= all[i]->y && y < all[i]->y + all[i]->h) return all[i];
    return NULL;
}

static Node *border_at(Node *n, int x, int y) {
    if (n->pane || x < n->x || y < n->y || x >= n->x + n->w || y >= n->y + n->h) return NULL;
    int first = ((n->stacked ? n->h : n->w) - BORDER) * n->share / 1000, at = n->stacked ? y - n->y : x - n->x;
    if (at >= first - 1 && at <= first + BORDER) return n;
    Node *in = border_at(n->part[0], x, y);
    return in ? in : border_at(n->part[1], x, y);
}

/* Tell a program that asked for it what the mouse does. */
static void send_mouse(Pane *p, int button, int x, int y, int mods, int up) {
    int c = (x - p->x - PAD) / cell_w, r = (y - p->y - PAD) / cell_h;
    c = c < 0 ? 0 : c >= p->s.cols ? p->s.cols - 1 : c;
    r = r < 0 ? 0 : r >= p->s.rows ? p->s.rows - 1 : r;
    button += (mods & MOD_ALT ? 8 : 0) + (mods & MOD_CTRL ? 16 : 0);
    char out[32];
    int n;
    if (p->s.mouse_sgr) n = snprintf(out, sizeof(out), "\x1b[<%d;%d;%d%c", button, c + 1, r + 1, up ? 'm' : 'M');
    else {
        if (c > 222 || r > 222) return;
        out[0] = 0x1B, out[1] = '[', out[2] = 'M';
        out[3] = (char)(32 + (up ? 3 : button)), out[4] = (char)(33 + c), out[5] = (char)(33 + r);
        n = 6;
    }
    type(p, out, (size_t)n);
}

static void open_menu(Pane *p, int x, int y) {
    char some[2];
    int alone = tab_count < 2 && !several;
    enum { COPY, PASTE, FIND, BIGGER = 5, SMALLER, TAB = 8, RIGHT, BELOW, FORGET = 12, CLOSE, PRINT };
    const gui_menu_item items[] = {
        {"Copy", "Ctrl+Shift+C", 0, !p->chosen}, {"Paste", "Ctrl+Shift+V", 0, !gui_clipboard_get(some, 2) || p->over}, {"Find...", "Ctrl+Shift+F", 0, 0}, {NULL, NULL, 0, 0},
        {NULL, NULL, 0, 0}, {"Bigger text", "Ctrl++", 0, cell_w >= 20}, {"Smaller text", "Ctrl+-", 0, cell_w <= 6}, {NULL, NULL, 0, 0},
        {"New tab", "Ctrl+Shift+T", 0, tab_count >= MAX_TABS}, {"Split: one on the right", "Ctrl+Shift+D", 0, p->w < 2 * SMALL_W + BORDER},
        {"Split: one below", "Ctrl+Shift+E", 0, p->h < 2 * SMALL_H + BORDER}, {NULL, NULL, 0, 0},
        {"Forget the lines above", NULL, 0, !p->s.history_count}, {alone ? "Close" : several ? "Close this part" : "Close this tab", "Ctrl+Shift+W", 0, 0}, {"Print...", NULL, 0, 0}};
    /* (the second line is left out: it keeps the numbers simple) */
    gui_menu_item shown[15];
    int what[15], n = 0;
    for (int i = 0; i < 15; i++)
        if (i != 4) shown[n] = items[i], what[n++] = i;
    int pick = gui_menu(win, x, y, shown, n);
    if (pick < 0) return;
    switch (what[pick]) {
    case COPY: copy_selection(p); break;
    case PASTE: paste(p); break;
    case FIND: own_key(CTRL('F'), MOD_CTRL | MOD_SHIFT); break;
    case BIGGER: text_size(cell_w + 1); break;
    case SMALLER: text_size(cell_w - 1); break;
    case TAB: new_tab(); break;
    case RIGHT: split(0); break;
    case BELOW: split(1); break;
    case FORGET:
        p->up = p->chosen = p->link = 0;
        p->found = -1;
        drop_history(&p->s);
        draw_pane(p);
        break;
    case CLOSE: close_pane(p); break;
    case PRINT: print_lines(p, show_all); break;
    }
}

static void mouse(const gui_message *m) {
    static int buttons, clicks, sent, sent_c, sent_r;
    static u64 last_click;
    static i64 press_line;
    static int press_col, selecting;
    int x = m->a, y = m->b, mods = m->d, pressed = m->c & ~buttons, released = buttons & ~m->c;
    buttons = m->c;
    if (moving) {
        int all = (moving->stacked ? moving->h : moving->w) - BORDER, least = moving->stacked ? SMALL_H : SMALL_W;
        int at = (moving->stacked ? y - moving->y : x - moving->x) - BORDER / 2;
        if (all >= 2 * least) {
            at = at < least ? least : at > all - least ? all - least : at;
            if (at * 1000 / all != moving->share) {
                moving->share = at * 1000 / all;
                show_all();
            }
        }
        if (!m->c) moving = NULL;
        return;
    }
    if (!selecting && !sent) {
        int lit = strip_hit(x, y);
        if (lit != tab_lit) {
            tab_lit = lit;
            draw_strip();
        }
        if (y >= 0 && y < strip_height()) {
            if (now->link) drop_link(now), draw_pane(now);
            if (lit == 200 && (pressed & MOUSE_LEFT)) new_tab();
            else if (lit >= 0 && lit < 200) {
                if ((pressed & MOUSE_MIDDLE) || (lit >= 100 && (pressed & MOUSE_LEFT))) { /* the whole tab */
                    Pane *all[MAX_PANES];
                    int count = panes_of(tabs[lit % 100].root, all, 0);
                    for (int i = 0; i < count; i++) close_pane(all[i]);
                } else if (pressed & MOUSE_LEFT) go_to_tab(lit);
            }
            return;
        }
        if (pressed & MOUSE_LEFT && (moving = border_at(tabs[tab_now].root, x, y)) != NULL) return;
    }
    Pane *p = selecting || sent ? now : pane_at(x, y);
    if (!p || p != now) {
        if (now->link) drop_link(now), draw_pane(now);
        if (!p) return;
    }
    if (pressed && p != now) go_to_pane(p);
    if (!m->c && !released) {
        if (p == now) { /* only pointing */
            if (p->s.mouse == 1003 && !(mods & MOD_SHIFT)) send_mouse(p, 35, x, y, mods, 0);
            look_for_link(p, x, y, (mods & MOD_CTRL) != 0);
            draw_pane(p);
        }
        return;
    }
    if ((p->s.mouse && !(mods & MOD_SHIFT) && !selecting) || sent) {
        int changed = pressed | released, which = changed ? changed : m->c;
        int button = which & MOUSE_LEFT ? 0 : which & MOUSE_MIDDLE ? 1 : 2, c = x / cell_w, r = y / cell_h;
        if (changed) {
            send_mouse(p, button, x, y, mods, !pressed);
            sent = m->c != 0;
        } else if (p->s.mouse >= 1002 && (c != sent_c || r != sent_r)) send_mouse(p, button + 32, x, y, mods, 0);
        sent_c = c, sent_r = r;
        return;
    }
    i64 line;
    int col;
    if (pressed & MOUSE_LEFT) {
        if (mods & MOD_CTRL) {
            look_for_link(p, x, y, 1);
            if (p->link) {
                open_link(p);
                return;
            }
        }
        place_at(p, x, y, 0, &line, &col);
        clicks = uptime_ms() - last_click < 400 && line == press_line && (col == press_col || clicks) ? clicks % 3 + 1 : 1;
        last_click = uptime_ms();
        if (clicks == 2) look_for_link(p, x, y, 0);
        else drop_link(p);
        drop_selection(p);
        press_line = line, press_col = col;
        if (clicks == 2 && p->link) { /* (the whole address) */
            p->a = p->la, p->ac = p->lac, p->b = p->lb, p->bc = p->lbc;
            p->chosen = 1;
        } else if (clicks == 2) choose_word(p, line, col);
        else if (clicks == 3) choose_line(p, line);
        else {
            place_at(p, x, y, 1, &line, &col);
            p->a = p->b = line, p->ac = p->bc = col;
        }
        selecting = 1;
        draw_pane(p);
    } else if (selecting && (m->c & MOUSE_LEFT)) {
        if (clicks > 1) return;
        if (y < p->y) scroll_by(p, -1); /* (dragged out at the top or bottom: more comes into view) */
        else if (y >= p->y + p->h && p->up) scroll_by(p, 1);
        place_at(p, x, y, 1, &line, &col);
        if (line != p->b || col != p->bc) {
            p->b = line, p->bc = col;
            p->chosen = p->a != p->b || p->ac != p->bc;
            touch_all(&p->s);
        }
        draw_pane(p);
    } else if (selecting) {
        selecting = 0;
        copy_selection(p);
    }
    if (pressed & MOUSE_MIDDLE) paste(p);
    if (pressed & MOUSE_RIGHT) {
        drop_link(p);
        draw_pane(p);
        open_menu(p, x, y);
        buttons = 0;
    }
}

static void wheel(const gui_message *m) {
    if (tab_count > 1 && m->b < STRIP) {
        go_to_tab(tab_now + (m->c > 0 ? 1 : -1));
        return;
    }
    Pane *p = pane_at(m->a, m->b);
    if (!p) return;
    int steps = m->c < 0 ? -m->c : m->c;
    if (steps > 10) steps = 10;
    if (m->d & MOD_CTRL) text_size(cell_w + (m->c < 0 ? 1 : -1));
    else if (p->s.mouse && !(m->d & MOD_SHIFT)) while (steps--) send_mouse(p, m->c < 0 ? 64 : 65, m->a, m->b, m->d, 0);
    else if (p->s.on_other) { /* a full-screen program: as the arrow keys */
        for (int i = 0; i < steps * 3; i++) send_key(p, m->c < 0 ? KEY_UP : KEY_DOWN, 0);
    } else {
        drop_link(p);
        scroll_by(p, m->c * 3);
        draw_pane(p);
    }
}

/* Files were dropped here: their names, as if typed. */
static void type_names(const gui_message *m) {
    Pane *p = pane_at(m->a, m->b);
    char *list = gui_dropped_files();
    if (p) go_to_pane(p);
    for (char *line = list; line && *line;) {
        char *end = strchr(line, '\n'), text[600];
        if (end) *end = 0;
        int n = snprintf(text, sizeof(text), strchr(line, ' ') ? "\"%s\" " : "%s ", line);
        if (n > 0 && n < (int)sizeof(text)) type(now, text, (size_t)n);
        line = end ? end + 1 : NULL;
    }
    free(list);
}

static void message(const gui_message *m) {
    switch (m->type) {
    case MSG_KEY: key_pressed(m); break;
    case MSG_WHEEL: wheel(m); break;
    case MSG_MOUSE: mouse(m); break;
    case MSG_DROP: type_names(m); break;
    case MSG_CLOSE: closing = 1; break;
    case MSG_THEME: show_all(); break;
    case MSG_FOCUS:
        focused = m->a;
        focus_told(now, focused);
        touch_all(&now->s);
        draw_pane(now);
        break;
    case MSG_RESIZED:
        if (gui_resized(win, m) == 0) show_all();
        break;
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    /* One argument may be a whole command line: terminal "ls -l". */
    char *command = argc > 2 ? join_args(argv + 1) : argc > 1 ? argv[1] : "sh";
    char name[48] = "";
    if (argc > 1) { /* The program's name, for the title. */
        size_t n = 0;
        while (argv[1][n] && argv[1][n] != ' ' && n < 40) name[n] = argv[1][n], n++;
        name[n] = 0;
        const char *base = strrchr(name, '/');
        if (base) memmove(name, base + 1, strlen(base));
        n = strlen(name);
        if (n < 4 || strcmp(name + n - 4, ".exe") != 0) strcpy(name + n, ".exe");
    }
    if (gui_connect() < 0) {
        printf("terminal: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    char value[8];
    if (gui_setting("terminal_text", value, sizeof(value)) == 0 && atoi(value) >= 6 && atoi(value) <= 20) {
        cell_w = atoi(value);
        cell_h = 2 * cell_w;
    }
    snprintf(shown_title, sizeof(shown_title), *name ? "Terminal - %s" : "Terminal", name);
    win = gui_window_new_resizable(80 * cell_w + 2 * PAD, 25 * cell_h + 2 * PAD, shown_title);
    if (!win) return 1;
    gui_want_files(win, "Type the name here");
    gui_want_hover(win);
    /* The shell checks this to know it may rename the window. */
    setenv("TERM_WINDOW", "1");
    /* (big text: the window may have been kept to the screen) */
    Pane *first = new_pane(command, argc > 1 ? name : NULL, NULL, (win->width - 2 * PAD) / cell_w, (win->height - 2 * PAD) / cell_h);
    if (!first) return 1;
    add_tab(first);
    show_all();

    while (!closing) {
        Pane *all[MAX_PANES];
        pollfd watch[MAX_PANES + 1];
        int count = all_panes(all);
        for (int i = 0; i < count; i++) watch[i] = (pollfd){all[i]->over ? -1 : all[i]->master, (short)(POLLIN | (all[i]->waiting_len ? POLLOUT : 0)), 0};
        watch[count] = (pollfd){gui_fd(), POLLIN, 0};
        int ready = poll(watch, count + 1, -1);
        if (ready == EINTR) continue;
        if (ready < 0) break;
        for (int i = 0; i < count && !closing; i++) {
            if (watch[i].revents & POLLOUT) push(all[i]);
            if (watch[i].revents & (POLLIN | POLLHUP)) take_output(all[i]);
        }
        if (watch[count].revents) {
            gui_message m;
            int got = 0;
            while (!closing && (got = gui_poll(&m)) > 0) message(&m);
            if (got < 0) break; /* the desktop has gone */
        }
    }
    gui_window_close(win);
    Pane *left[MAX_PANES];
    for (int i = all_panes(left) - 1; i >= 0; i--) close(left[i]->master); /* hangs up whatever is still running */
    return 0;
}
