/* logview - the kernel's log (/proc/log) in a window.

   The buttons along the top show only one kind of message (network, USB,
   settings, crashes); typing filters the lines to those containing the
   text (Backspace and Esc take it away). The log is read again every
   second; at the end of it, the window follows new lines. Wheel, arrows,
   Page Up/Down, Home and End scroll. Ctrl+Q closes it.

   The same text: cat /proc/log, or dmesg. */
#include "gui.h"
#include "ui.h"
#include "print.h"

#define TOP 44
#define ROW 18
#define FOOT 26
#define TIME_W 76 /* the times, before the messages */
#define FIND_W 190

static gui_window *win;
static char *text;
static char *lines[8192];
static int line_count;
static int shown[8192], shown_count;
static int scroll, follow = 1;
static char find[40];
static int find_len;

#define KINDS 6
static const char *KIND_NAMES[KINDS] = {"All", "Start-up", "Network", "USB", "Settings", "Crashes"};
static const char *KIND_TAGS[KINDS] = {NULL, NULL, "[net]", "[usb]", "[settings]", "[crash]"};
static int kind, hot = -1; /* (hot: the kind the pointer is over) */

static void read_log(void) {
    free(text);
    size_t len = 0;
    text = read_all("/proc/log", &len);
    line_count = 0;
    for (char *p = text; p && *p && line_count < 8192;) {
        lines[line_count++] = p;
        char *end = strchr(p, '\n');
        if (!end) break;
        *end = 0;
        p = end + 1;
    }
}

/* The message, after its "[   1.234] " time. */
static const char *message(const char *line) {
    const char *close = line[0] == '[' ? strchr(line, ']') : NULL;
    return close ? close + (close[1] == ' ' ? 2 : 1) : line;
}

static int contains(const char *hay, const char *needle) {
    for (; *hay; hay++) {
        int i = 0;
        while (needle[i] && hay[i] && (hay[i] | 0x20) == (needle[i] | 0x20)) i++;
        if (!needle[i]) return 1;
    }
    return !needle[0];
}

static void choose_lines(void) {
    shown_count = 0;
    int starting = 1; /* before "(start-up finished..." */
    for (int i = 0; i < line_count; i++) {
        const char *m = message(lines[i]);
        int ok = 1;
        if (kind == 1) ok = starting;
        else if (KIND_TAGS[kind]) ok = strncmp(m, KIND_TAGS[kind], strlen(KIND_TAGS[kind])) == 0;
        if (strncmp(m, "(start-up finished", 18) == 0) starting = 0;
        if (ok && contains(lines[i], find)) shown[shown_count++] = i;
    }
}

static int rows(void) { return (win->height - TOP - FOOT - 6) / ROW; }

static void clamp_scroll(void) {
    int most = shown_count - rows();
    if (most < 0) most = 0;
    if (follow || scroll > most) scroll = most;
    if (scroll < 0) scroll = 0;
}


static unsigned color_of(const char *m) {
    if (strncmp(m, "[crash]", 7) == 0 || strncmp(m, "[disk]", 6) == 0) return ui_theme(0xB93222);
    if (strncmp(m, "[net]", 5) == 0) return UI_BLUE;
    if (strncmp(m, "[usb]", 5) == 0) return ui_theme(0xA85B00);
    if (strncmp(m, "[settings]", 10) == 0) return ui_theme(0x7A3FB0);
    if (strstr(m, "[ ok ]")) return ui_theme(0x1E7B45);
    return UI_INK;
}

static int kind_w(int i) { return ui_text_width(KIND_NAMES[i], UI_SIZE, 0) + 24; }

/* The kind whose button is at a place, or -1. */
static int under(int px, int py) {
    if (py < 9 || py >= 35) return -1;
    for (int i = 0, x = 8; i < KINDS; x += kind_w(i) + 4, i++)
        if (px >= x && px < x + kind_w(i)) return i;
    return -1;
}

static void draw(void) {
    canvas *c = &win->pixels;
    int w = win->width, h = win->height, x = 8;
    fill_rect(c, 0, 0, w, h, ui_theme(0xFFFFFF));
    ui_toolbar(c, 0, 0, w, TOP);
    for (int i = 0; i < KINDS; i++) {
        ui_button(c, x, 9, kind_w(i), 26, KIND_NAMES[i], (i == kind ? UI_ON : 0) | (i == hot ? UI_LIT : 0));
        x += kind_w(i) + 4;
    }
    int fx = w - FIND_W - 8 > x + 6 ? w - FIND_W - 8 : x + 6;
    ui_field(c, fx, 9, FIND_W, 26, find, find_len, "Type to find");
    if (!find_len) ui_icon(c, fx + FIND_W - 23, 14, 16, ICON_SEARCH);

    for (int r = 0; r < rows() && scroll + r < shown_count; r++) {
        const char *line = lines[shown[scroll + r]], *m = message(line);
        int y = TOP + 4 + r * ROW, n = 0;
        char stamp[24];
        for (const char *p = line; p < m && n < (int)sizeof(stamp) - 1; p++)
            if (*p != '[' && *p != ']' && *p != ' ') stamp[n++] = *p;
        stamp[n] = 0;
        ui_text(c, TIME_W - 8 - ui_text_width(stamp, 12, 0), y, stamp, 12, 0, ui_theme(0x8394A9));
        ui_text_fit(c, TIME_W + 4, y, w - TIME_W - 22, m, UI_SIZE, 0, color_of(m));
    }
    ui_box(c, TIME_W - 2, TOP, 1, h - TOP - FOOT, 0, UI_RULE, UI_RULE);
    if (shown_count == 0) ui_text(c, TIME_W + 4, TOP + 6, line_count ? "No lines match." : "The log is empty (or /proc/log cannot be read).", UI_SIZE, 0, UI_FAINT);
    ui_scrollbar(c, w - 12, TOP, 12, h - TOP - FOOT, scroll, rows(), shown_count);
    ui_surface(c, 0, h - FOOT, w, FOOT, 0, 0xF8FBFE, 0xE4EDF6);
    ui_surface(c, 0, h - FOOT, w, 1, 0, 0xB4C5D8, 0xB4C5D8);
    char status[120];
    snprintf(status, sizeof(status), "%d of %d lines, %s", shown_count, line_count, follow ? "following new ones" : "press End to follow new ones");
    ui_text(c, 10, h - 21, status, UI_SIZE, 0, UI_FAINT);
    gui_update(win, 0, 0, w, h);
}

static void refresh(void) {
    read_log();
    choose_lines();
    clamp_scroll();
}

static void click(int px, int py) {
    int i = under(px, py);
    if (i < 0) return;
    kind = i;
    follow = 1;
    refresh();
}

/* Returns 0 to close. */
static int key(int k) {
    int page = rows() - 1;
    switch (k) {
    case CTRL('Q'): return 0;
    case KEY_UP: scroll--; follow = 0; break;
    case KEY_DOWN: scroll++; break;
    case KEY_PAGE_UP: scroll -= page; follow = 0; break;
    case KEY_PAGE_DOWN: scroll += page; break;
    case KEY_HOME: scroll = 0; follow = 0; break;
    case KEY_END: follow = 1; break;
    case CTRL('P'): { /* the lines that are shown */
        size_t n = 1;
        for (int i = 0; i < shown_count; i++) n += strlen(lines[shown[i]]) + 1;
        char *all = malloc(n), *at = all;
        for (int i = 0; all && i < shown_count; i++) at += snprintf(at, n - (size_t)(at - all), "%s\n", lines[shown[i]]);
        if (all) print_text(win, draw, "Kernel log", all, at - all, 1);
        free(all);
        break;
    }
    case KEY_ESCAPE:
        if (!find_len) return 0;
        find_len = 0;
        find[0] = 0;
        choose_lines();
        break;
    case '\b':
    case 127:
        text_edit(find, sizeof(find), &find_len, k);
        choose_lines();
        break;
    default:
        if (key_types(k)) {
            text_edit(find, sizeof(find), &find_len, k);
            follow = 1;
            choose_lines();
        }
    }
    int most = shown_count - rows();
    if (scroll >= most) follow = 1;
    clamp_scroll();
    return 1;
}

int main(void) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("logview: the desktop is not running (the same text: dmesg)\n");
        return 1;
    }
    win = gui_window_new_resizable(860, 540, "Kernel log");
    if (!win) return 1;
    gui_want_hover(win);
    refresh();
    draw();
    int buttons = 0;
    u64 last = uptime_ms();
    for (;;) {
        gui_message m;
        int got = gui_next(&m, 1000);
        if (got < 0) break;
        if (got > 0) {
            if (m.type == MSG_CLOSE) break;
            if (m.type == MSG_RESIZED) {
                if (gui_resized(win, &m) < 0) break;
                clamp_scroll();
            } else if (m.type == MSG_KEY) {
                if (!key(m.a)) break;
            } else if (m.type == MSG_MOUSE) {
                int down = m.c & ~buttons;
                buttons = m.c;
                int over = under(m.a, m.b);
                if (over == hot && !(down & MOUSE_LEFT)) continue;
                hot = over;
                if (down & MOUSE_LEFT) click(m.a, m.b);
            } else if (m.type == MSG_WHEEL) {
                scroll += m.c * 3;
                if (m.c < 0) follow = 0;
                if (scroll >= shown_count - rows()) follow = 1;
                clamp_scroll();
            }
            draw();
        }
        if (uptime_ms() - last >= 1000) {
            last = uptime_ms();
            int before = line_count;
            refresh();
            if (line_count != before) draw();
        }
    }
    gui_window_close(win);
    return 0;
}
