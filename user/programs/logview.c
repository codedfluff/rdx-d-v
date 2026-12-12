/* logview - the kernel's log (/proc/log) in a window.

   The buttons along the top show only one kind of message (network, USB,
   settings, crashes); typing filters the lines to those containing the
   text (Backspace and Esc take it away). The log is read again every
   second; at the end of it, the window follows new lines. Wheel, arrows,
   Page Up/Down, Home and End scroll. Ctrl+Q closes it.

   The same text: cat /proc/log, or dmesg. */
#include "gui.h"

#define TOP 40
#define ROW 16
#define C_BG 0x14181F
#define C_BAR 0x232A3B
#define C_TEXT 0xD8DEE9
#define C_DIM 0x7A8499
#define C_ON 0x3D5A99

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
static int kind;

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

static int rows(void) { return (win->height - TOP - 26) / ROW; }

static void clamp_scroll(void) {
    int most = shown_count - rows();
    if (most < 0) most = 0;
    if (follow || scroll > most) scroll = most;
    if (scroll < 0) scroll = 0;
}

/* At most n characters of src (printf here has no precision). */
static void copy_n(char *dst, const char *src, int n) {
    int i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static unsigned color_of(const char *m) {
    if (strncmp(m, "[crash]", 7) == 0) return 0xFF6B6B;
    if (strncmp(m, "[net]", 5) == 0) return 0x6FA8FF;
    if (strncmp(m, "[usb]", 5) == 0) return 0xF0A04B;
    if (strncmp(m, "[settings]", 10) == 0) return 0xC792EA;
    if (strncmp(m, "[disk]", 6) == 0) return 0xFF6B6B;
    if (strstr(m, "[ ok ]")) return 0x7FD18B;
    return C_TEXT;
}

static void draw(void) {
    canvas *c = &win->pixels;
    int w = win->width, h = win->height;
    fill_rect(c, 0, 0, w, h, C_BG);
    fill_rect(c, 0, 0, w, TOP - 6, C_BAR);
    int x = 8;
    for (int i = 0; i < KINDS; i++) {
        int bw = (int)strlen(KIND_NAMES[i]) * CHAR_WIDTH + 16;
        fill_rect(c, x, 6, bw, 22, i == kind ? C_ON : 0x2F3850);
        draw_text(c, x + 8, 9, KIND_NAMES[i], i == kind ? 0xFFFFFF : 0xB8C2D8);
        x += bw + 6;
    }
    char label[64];
    snprintf(label, sizeof(label), "Find: %s_", find);
    draw_text(c, x + 12, 9, label, find_len ? 0xFFFFFF : C_DIM);

    char cut[256];
    int chars = (w - 16) / CHAR_WIDTH;
    if (chars > (int)sizeof(cut) - 1) chars = (int)sizeof(cut) - 1;
    for (int r = 0; r < rows() && scroll + r < shown_count; r++) {
        const char *line = lines[shown[scroll + r]];
        const char *m = message(line);
        int y = TOP + r * ROW;
        int stamp = (int)(m - line);
        copy_n(cut, line, stamp < chars ? stamp : chars);
        draw_text(c, 8, y, cut, C_DIM);
        if (stamp < chars) {
            copy_n(cut, m, chars - stamp);
            draw_text(c, 8 + stamp * CHAR_WIDTH, y, cut, color_of(m));
        }
    }
    if (shown_count == 0) draw_text(c, 8, TOP, line_count ? "No lines match." : "The log is empty (or /proc/log cannot be read).", C_DIM);
    fill_rect(c, 0, h - 22, w, 22, C_BAR);
    char status[120];
    snprintf(status, sizeof(status), "%d of %d lines%s", shown_count, line_count,
             follow ? "  -  following new lines" : "  -  End follows new lines");
    draw_text(c, 8, h - 19, status, C_DIM);
    gui_update(win, 0, 0, w, h);
}

static void refresh(void) {
    read_log();
    choose_lines();
    clamp_scroll();
}

static void click(int px, int py) {
    if (py >= TOP - 6) return;
    int x = 8;
    for (int i = 0; i < KINDS; i++) {
        int bw = (int)strlen(KIND_NAMES[i]) * CHAR_WIDTH + 16;
        if (px >= x && px < x + bw) {
            kind = i;
            follow = 1;
            refresh();
            return;
        }
        x += bw + 6;
    }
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
    case KEY_ESCAPE:
        if (!find_len) return 0;
        find_len = 0;
        find[0] = 0;
        choose_lines();
        break;
    case '\b':
    case 127:
        if (find_len) find[--find_len] = 0;
        choose_lines();
        break;
    default:
        if (k >= 32 && k < 127 && find_len < (int)sizeof(find) - 1) {
            find[find_len++] = (char)k;
            find[find_len] = 0;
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
