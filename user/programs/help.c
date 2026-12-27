/* help - how to use RDX: the pages are in /help.txt, and those about
   the programs for the terminal in /manual.txt (as `man` shows them).
   Usage: help [words to look for, or a page's name]

   Its lines: "# Title | icon" begins a page (icon: a program's name),
   "## Heading", "* one of a list", "= key | what it does",
   "> what a button says | the command it starts"; anything else is text,
   and an empty line ends a paragraph. */
#include "oneline.h"
#include "ui.h"
#include "print.h"

#define PAGES_MAX 500
#define SIDE 216
#define TOP 48
#define ROW 30

static gui_window *win;
static char *text; /* all of it, lines ended by NUL */
static struct { const char *title; int icon, first, end; } page[PAGES_MAX];
static int guide_pages; /* the first so many are about the desktop; then come the programs */
static const char **line;
static int line_count, page_count, now, scroll, tall, lit = -1, side_scroll;
static oneline box;
static struct { int y, w; const char *command; } button[16];
static int button_count;

static void add_line(const char *p) {
    static int room;
    if (line_count == room) line = realloc(line, (size_t)(room = room * 2 + 256) * sizeof(char *));
    if (!line) exit(1);
    line[line_count++] = p;
}

static void load_manual(void) {
    char *next;
    for (char *p = read_all("/manual.txt", NULL); p && *p; p = next) {
        char *end = strchr(p, '\n');
        if (end) *end = 0;
        next = end ? end + 1 : NULL;
        if (!strncmp(p, "#### ", 5) && page_count < PAGES_MAX) {
            if (page_count) page[page_count - 1].end = line_count;
            page[page_count].icon = ICON_TERMINAL;
            page[page_count].title = p + 5;
            page[page_count++].first = line_count;
        } else add_line(p);
    }
}

static void load(void) {
    text = read_all("/help.txt", NULL);
    for (char *p = text; p && *p;) {
        char *end = strchr(p, '\n');
        if (end) *end = 0;
        if (end > p && end[-1] == '\r') end[-1] = 0;
        if (p[0] == '#' && p[1] == ' ' && page_count < PAGES_MAX) {
            char *bar = strstr(p, " | ");
            if (page_count) page[page_count - 1].end = line_count;
            page[page_count].icon = bar ? !strcmp(bar + 3, "help") ? ICON_HELP : ui_icon_for_command(bar + 3) : ICON_TEXT;
            if (bar) *bar = 0;
            page[page_count].title = p + 2;
            page[page_count++].first = line_count + 1;
        }
        add_line(p);
        p = end ? end + 1 : NULL;
    }
    if (page_count) page[page_count - 1].end = line_count;
    guide_pages = page_count;
    load_manual();
    if (page_count) page[page_count - 1].end = line_count;
}

static int has(const char *s, const char *words) { return text_find(s, words) != NULL; }

/* How often what is looked for is on a page (its title counts more). */
static int fits(int p) {
    if (!box.text[0]) return 1;
    int n = has(page[p].title, box.text) * 10;
    if (p >= guide_pages && !strcmp(page[p].title, box.text)) n += 100;
    for (int i = page[p].first; i < page[p].end; i++) n += has(line[i], box.text);
    return n;
}

static int wide(void) { return win->width - SIDE; }

/* Draw the page; how tall it is. */
static int draw_page(canvas *all, int show) {
    int left = 28, room = wide() - 2 * left - 10, y = 22 - scroll;
    canvas c = *all;
    c.pixels += SIDE;
    c.width -= SIDE;
    if (show) button_count = 0;
    if (!page_count) {
        ui_text(&c, left, y, "The help pages (/help.txt) are not there.", UI_SIZE, 0, UI_INK);
        return 0;
    }
    ui_icon(&c, left, y - 4, 32, page[now].icon);
    ui_text(&c, left + 44, y, page[now].title, 20, 1, UI_BLUE);
    y += 44;
    if (now >= guide_pages) { /* as it stands in the source, in letters of one width */
        int cell = 8, across = room / cell;
        for (int i = page[now].first; i < page[now].end; i++) {
            const char *s = line[i];
            int len = (int)strlen(s), indent = (int)strspn(s, " ");
            if (box.text[0] && len && has(s, box.text)) ui_box(&c, left - 12, y, 3, 17, 0, UI_BLUE, UI_BLUE);
            for (int at = 0, part; at < len || !at; at += part) { /* (cut at a space, if it is too long) */
                int in = at ? indent + 2 : 0;
                part = len - at;
                if (part > across - in && across > in + 10) {
                    part = across - in;
                    for (int k = part; k > part / 2; k--)
                        if (s[at + k] == ' ') { part = k + 1; break; }
                }
                ui_mono(&c, left + in * cell, y, s + at, part, cell, 0, UI_INK);
                y += 18;
                if (!len) break;
            }
        }
        return y + scroll + 10;
    }
    char paragraph[2000];
    paragraph[0] = 0;
    char kind = 0; /* what the last line was */
    for (int i = page[now].first; i <= page[now].end; i++) {
        const char *s = i < page[now].end ? line[i] : "";
        int plain = s[0] && strncmp(s, "## ", 3) && strncmp(s, "* ", 2) && strncmp(s, "= ", 2) && strncmp(s, "> ", 2);
        int found = box.text[0] && has(s, box.text);
        if (plain) { /* (lines of the file run together) */
            size_t n = strlen(paragraph);
            snprintf(paragraph + n, sizeof(paragraph) - n, "%s%s", n ? " " : "", s);
            continue;
        }
        if (paragraph[0]) {
            if (box.text[0] && has(paragraph, box.text)) ui_box(&c, left - 12, y, 3, 17, 0, UI_BLUE, UI_BLUE);
            y = ui_paragraph(&c, left, y, room, paragraph, 14, UI_INK) + 9;
            paragraph[0] = 0;
        }
        if (!s[0]) continue;
        if (kind && kind != s[0] && (kind == '*' || kind == '=')) y += 9;
        kind = s[0];
        if (found) ui_box(&c, left - 12, y + (s[0] == '#' ? 10 : 0), 3, 17, 0, UI_BLUE, UI_BLUE);
        if (s[0] == '#') {
            y += 8;
            ui_text(&c, left, y, s + 3, 16, 1, UI_INK);
            ui_box(&c, left, y + 23, room, 1, 0, UI_RULE, UI_RULE);
            y += 33;
        } else if (s[0] == '*') {
            ui_box(&c, left + 5, y + 7, 5, 5, 2, UI_BLUE, UI_BLUE);
            y = ui_paragraph(&c, left + 20, y, room - 20, s + 2, 14, UI_INK) + 5;
        } else if (s[0] == '=') {
            char key[120];
            const char *bar = strstr(s, " | ");
            snprintf(key, sizeof(key), "%.*s", bar ? (int)(bar - s) - 2 : 100, s + 2);
            ui_text_fit(&c, left, y, 186, key, 14, 1, UI_BLUE);
            y = ui_paragraph(&c, left + 196, y, room - 196, bar ? bar + 3 : "", 14, UI_INK) + 4;
        } else {
            char label[80];
            const char *bar = strstr(s, " | ");
            snprintf(label, sizeof(label), "%.*s", bar ? (int)(bar - s) - 2 : 60, s + 2);
            int w = ui_text_width(label, UI_SIZE, 0) + 36;
            ui_button(&c, left, y + 2, w, 28, label, lit == 1000 + button_count ? UI_LIT : 0);
            if (show && button_count < 16 && bar) {
                button[button_count].y = y + 2;
                button[button_count].w = w;
                button[button_count++].command = bar + 3;
            }
            y += 38;
        }
    }
    return y + scroll + 10;
}

static int body(void) { return win->height; }

static void draw(void) {
    canvas *c = &win->pixels;
    fill_rect(c, SIDE, 0, win->width - SIDE, win->height, UI_PAPER);
    tall = draw_page(c, 1);
    int most = tall - body();
    if (scroll > most && scroll > 0) {
        scroll = most < 0 ? 0 : most;
        fill_rect(c, SIDE, 0, win->width - SIDE, win->height, UI_PAPER);
        draw_page(c, 1);
    }
    if (most > 0) ui_scrollbar(c, win->width - 13, 1, 12, win->height - 2, scroll, body(), tall);
    fill_rect(c, 0, 0, SIDE, win->height, UI_PANEL);
    ui_box(c, SIDE - 1, 0, 1, win->height, 0, UI_RULE, UI_RULE);
    int y = TOP - side_scroll;
    for (int i = 0; i < page_count; i++) {
        if (!fits(i)) continue;
        if (y > TOP - ROW && y < win->height) {
            if (i == now || lit == i) ui_pick(c, 6, y, SIDE - 13, ROW - 2, i == now);
            ui_icon(c, 14, y + 6, 16, page[i].icon);
            ui_text_fit(c, 38, y + 6, SIDE - 50, page[i].title, UI_SIZE, 0, UI_INK);
        }
        y += ROW;
    }
    fill_rect(c, 0, 0, SIDE - 1, TOP - 4, UI_PANEL);
    ui_field(c, 10, 10, SIDE - 21, 28, box.text, box.caret, "Look for...");
    gui_update(win, 0, 0, win->width, win->height);
}

static void print_it(void) { /* this page, its marks made into plain text */
    size_t room = strlen(page[now].title) + 8, n;
    for (int i = page[now].first; i < page[now].end; i++) room += strlen(line[i]) + 8;
    char *all = malloc(room);
    if (!all) return;
    n = (size_t)snprintf(all, room, "%s\n\n", page[now].title);
    for (int i = page[now].first; i < page[now].end; i++) {
        const char *s = line[i], *bar = strstr(s, " | ");
        if (now >= guide_pages) n += (size_t)snprintf(all + n, room - n, "%s\n", s);
        else if (!strncmp(s, "> ", 2)) continue;
        else if (!strncmp(s, "= ", 2) && bar) n += (size_t)snprintf(all + n, room - n, "%.*s: %s\n", (int)(bar - s) - 2, s + 2, bar + 3);
        else if (!strncmp(s, "* ", 2)) n += (size_t)snprintf(all + n, room - n, "- %s\n", s + 2);
        else n += (size_t)snprintf(all + n, room - n, "%s\n", !strncmp(s, "## ", 3) ? s + 3 : s);
    }
    print_text(win, draw, page[now].title, all, (i64)n, now >= guide_pages);
    free(all);
}

static void show(int p) {
    now = p;
    scroll = 0;
}

/* The page that has most of what is looked for. */
static void search(void) {
    int best = -1, most = 0;
    side_scroll = 0;
    if (!box.text[0]) return;
    for (int i = 0; i < page_count; i++) {
        int n = fits(i);
        if (n > most) most = n, best = i;
    }
    if (best >= 0) show(best);
}

static void step(int by) {
    for (int i = now + by; i >= 0 && i < page_count; i += by)
        if (fits(i)) {
            show(i);
            int row = 0;
            for (int k = 0; k < i; k++) row += fits(k) > 0;
            int y = row * ROW, room = win->height - TOP;
            if (y < side_scroll) side_scroll = y;
            if (y + ROW > side_scroll + room) side_scroll = y + ROW - room;
            return;
        }
}

static int at(int x, int y) {
    if (x < SIDE) {
        if (y < TOP) return -1;
        int row = (y - TOP + side_scroll) / ROW;
        for (int i = 0; i < page_count; i++)
            if (fits(i) && !row--) return i;
        return -1;
    }
    for (int i = 0; i < button_count; i++)
        if (x >= SIDE + 28 && x < SIDE + 28 + button[i].w && y >= button[i].y && y < button[i].y + 28) return 1000 + i;
    return -1;
}

static void scroll_by(int by) {
    scroll += by;
    if (scroll > tall - body()) scroll = tall - body();
    if (scroll < 0) scroll = 0;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    load();
    if (gui_connect() < 0) { /* without the desktop: just the text */
        for (int i = 0; i < line_count; i++) printf("%s\n", line[i]);
        return 0;
    }
    int w = 960, h = 600;
    win = gui_window_new_resizable(w, h, "Help");
    if (!win) return 1;
    gui_want_hover(win);
    if (argc > 1) {
        char words[200] = "";
        for (int i = 1; i < argc; i++) {
            size_t n = strlen(words);
            snprintf(words + n, sizeof(words) - n, "%s%s", n ? " " : "", argv[i]);
        }
        int is_title = 0;
        for (int i = 0; i < page_count && !is_title; i++)
            if (strlen(words) == strlen(page[i].title) && has(page[i].title, words)) show(i), is_title = 1;
        if (!is_title) oneline_set(&box, words), search();
    }
    draw();
    gui_message m;
    int held = 0;
    while (gui_next(&m, -1) > 0 && m.type != MSG_CLOSE) {
        if (m.type == MSG_RESIZED) {
            gui_resized(win, &m);
            draw();
        } else if (m.type == MSG_THEME) draw();
        else if (m.type == MSG_WHEEL) {
            if (m.a < SIDE) {
                int rows = 0;
                for (int i = 0; i < page_count; i++) rows += fits(i) > 0;
                side_scroll += m.c * ROW;
                if (side_scroll > rows * ROW - (win->height - TOP)) side_scroll = rows * ROW - (win->height - TOP);
                if (side_scroll < 0) side_scroll = 0;
            } else scroll_by(m.c * 60);
            draw();
        } else if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE) {
                if (!box.text[0]) break;
                oneline_set(&box, "");
            } else if (m.a == CTRL('P')) {
                if (page_count) print_it();
            } else if (m.a == KEY_DOWN) step(1);
            else if (m.a == KEY_UP) step(-1);
            else if (m.a == KEY_PAGE_DOWN || m.a == '\n') scroll_by(body() - 60);
            else if (m.a == KEY_PAGE_UP) scroll_by(60 - body());
            else if (oneline_key(&box, m.a, m.d)) search();
            draw();
        } else if (m.type == MSG_MOUSE) {
            int on = at(m.a, m.b), down = (m.c & MOUSE_LEFT) && !held;
            held = m.c & MOUSE_LEFT;
            if (held && m.a >= win->width - 13 && tall > body()) {
                scroll = 0;
                scroll_by((int)((i64)m.b * tall / win->height) - body() / 2);
                draw();
                continue;
            }
            if (on != lit) {
                lit = on;
                draw();
            }
            if (!down) continue;
            if (on >= 1000) gui_launch(button[on - 1000].command);
            else if (on >= 0) show(on);
            else if (m.a < SIDE && m.b < TOP) oneline_click(&box, m.a - 18);
            draw();
        }
    }
    return 0;
}
