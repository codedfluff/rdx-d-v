/* usage - how long each program was used, and time to work undisturbed.
   Usage: usage                      the window: seven days, and what was
                                     used on the one that is chosen
          usage --list [DAYS]        the same as text (today, or DAYS days)
          usage --focus MINUTES      no notifications for so long (0: stop)
          usage --forget             begin anew
   What is counted is the program in front while somebody is there. It
   stays in ~/usage.cfg, for 60 days, and goes nowhere else. */
#include "gui.h"
#include "fileops.h"
#include "ui.h"

#define W 620
#define H 560
#define DAYS 7
#define BARS_Y 142
#define BARS_H 110
#define LIST_Y 300
#define ROW 30
#define ROWS ((H - LIST_Y - 44) / ROW)

typedef struct { int day, seconds; char program[60], label[80]; } Use;
static Use uses[4000];
static int count, today, chosen, top, counting, mouse_x = -1, mouse_y = -1; /* chosen: how many days ago */
static u64 focus_until;
static gui_window *win;

static void load(void) {
    char *text = read_all(home_path("usage.cfg"), NULL), value[24];
    today = (int)(local_time() / 86400), count = 0;
    for (char *line = text, *end; line && *line && count < 4000; line = end ? end + 1 : NULL) {
        if ((end = strchr(line, '\n'))) *end = 0;
        Use *u = &uses[count];
        char *p = strchr(line, ' '), *name = p ? strchr(p + 1, ' ') : NULL, *label = name ? strchr(name + 1, ' ') : NULL;
        if (!label) continue;
        *label++ = 0;
        u->day = atoi(line), u->seconds = atoi(p + 1);
        snprintf(u->program, sizeof(u->program), "%s", name + 1), snprintf(u->label, sizeof(u->label), "%s", label);
        if (u->seconds <= 0) continue;
        Use one = *u;
        int k = count++;
        for (; k > 0 && uses[k - 1].seconds < one.seconds; k--) uses[k] = uses[k - 1]; /* (the longest first) */
        uses[k] = one;
    }
    free(text);
    focus_until = gui_setting("focus_until", value, sizeof(value)) == 0 ? (u64)atoi(value) : 0;
    if (focus_until <= time_now()) focus_until = 0;
    counting = gui_setting("usage", value, sizeof(value)) != 0 || atoi(value);
}
static int day_total(int day) { int n = 0; for (int i = 0; i < count; i++) if (uses[i].day == day) n += uses[i].seconds; return n; }
static const char *long_text(int seconds, char out[24]) {
    int m = (seconds + 30) / 60;
    if (seconds < 60) snprintf(out, 24, "%d s", seconds);
    else if (m < 60) snprintf(out, 24, "%d min", m);
    else snprintf(out, 24, "%d h %02d min", m / 60, m % 60);
    return out;
}
static const char *day_name(int day) {
    static const char *const NAMES[] = {"Thursday", "Friday", "Saturday", "Sunday", "Monday", "Tuesday", "Wednesday"}; /* (1970 began with a Thursday) */
    return day == today ? "Today" : day == today - 1 ? "Yesterday" : NAMES[day % 7];
}
static int focus_for(int minutes) {
    char text[24];
    snprintf(text, sizeof(text), "%lu", (unsigned long)(time_now() + (u64)minutes * 60));
    int ok = gui_setting_set("focus_until", minutes > 0 ? text : NULL);
    gui_settings_changed();
    return ok;
}

enum { B_25, B_50, B_90, B_COUNTING, B_FORGET, BUTTONS };
static const struct { int x, y, w; } PLACE[BUTTONS] = {{304, 50, 84}, {396, 50, 84}, {488, 50, 84}, {14, H - 36, 330}, {W - 124, H - 36, 110}};
static int sure; /* "Forget all" was pressed once */
static int button_at(int x, int y) {
    for (int b = 0; b < BUTTONS; b++) if (x >= PLACE[b].x && x < PLACE[b].x + PLACE[b].w && y >= PLACE[b].y && y < PLACE[b].y + 26 && !(focus_until && (b == B_25 || b == B_50))) return b;
    return -1;
}
static int bar_at(int x, int y) { return y >= BARS_Y - 24 && y < BARS_Y + BARS_H + 24 && x >= 20 && x < 20 + DAYS * 83 ? DAYS - 1 - (x - 20) / 83 : -1; }

static void draw(void) {
    canvas *c = &win->pixels;
    char text[120], t[24];
    int hot = button_at(mouse_x, mouse_y), most = 3600;
    ui_surface(c, 0, 0, W, H, 0, 0xF1F5FA, 0xF1F5FA);
    ui_text(c, 14, 10, "Focus time", 18, 0, UI_BLUE);
    if (focus_until) {
        int left = (int)(focus_until - time_now());
        if (left < 0) left = 0;
        snprintf(text, sizeof(text), "%d:%02d", left / 60, left % 60);
        ui_text(c, 14, 38, text, 30, 0, UI_INK);
        ui_text(c, 130, 55, "left without notifications", UI_SIZE, 0, UI_FAINT);
        ui_button(c, PLACE[B_90].x, PLACE[B_90].y, PLACE[B_90].w, 26, "Stop", hot == B_90 ? UI_LIT : 0);
    } else {
        ui_text(c, 14, 55, "Work undisturbed: notifications wait.", UI_SIZE, 0, UI_FAINT);
        static const char *const LABEL[] = {"25 min", "50 min", "90 min"};
        for (int b = B_25; b <= B_90; b++) ui_button(c, PLACE[b].x, PLACE[b].y, PLACE[b].w, 26, LABEL[b], hot == b ? UI_LIT : 0);
    }
    ui_box(c, 14, 86, W - 28, 1, 0, UI_RULE, UI_RULE);
    for (int i = 0; i < DAYS; i++) if (day_total(today - i) > most) most = day_total(today - i);
    for (int i = 0; i < DAYS; i++) {
        int ago = DAYS - 1 - i, x = 20 + i * 83, all = day_total(today - ago), h = (int)((i64)all * BARS_H / most), y = BARS_Y + BARS_H - h;
        if (ago == chosen || ago == bar_at(mouse_x, mouse_y)) ui_pick(c, x, BARS_Y - 24, 80, BARS_H + 48, ago == chosen);
        if (h > 0) ui_surface(c, x + 20, y, 40, h, 0, 0x5FA8DE, 0x2F7CC0);
        ui_box(c, x + 12, BARS_Y + BARS_H, 56, 1, 0, UI_RULE, UI_RULE);
        if (all) { long_text(all, t); ui_text(c, x + 40 - ui_text_width(t, 11, 0) / 2, y - 16, t, 11, 0, UI_FAINT); }
        snprintf(text, sizeof(text), ago > 1 ? "%.3s" : "%s", day_name(today - ago));
        ui_text(c, x + 40 - ui_text_width(text, 12, ago == chosen) / 2, BARS_Y + BARS_H + 5, text, 12, ago == chosen, UI_INK);
    }
    int day = today - chosen, all = day_total(day), n = 0, longest = 1;
    snprintf(text, sizeof(text), "%s: %s", day_name(day), all ? long_text(all, t) : "nothing was counted");
    ui_text(c, 14, LIST_Y - 20, text, UI_SIZE, 1, UI_BLUE);
    for (int i = 0; i < count; i++) if (uses[i].day == day && !n++) longest = uses[i].seconds;
    if (top > n - ROWS) top = n - ROWS;
    if (top < 0) top = 0;
    for (int i = 0, k = 0; i < count; i++) {
        if (uses[i].day != day) continue;
        int row = k++ - top, y = LIST_Y + row * ROW;
        if (row < 0 || row >= ROWS) continue;
        ui_icon(c, 18, y + 3, 24, ui_icon_for_command(uses[i].program));
        ui_text_fit(c, 52, y + 7, 150, uses[i].label, UI_SIZE, 0, UI_INK);
        int w = (int)((i64)uses[i].seconds * 270 / longest);
        ui_surface(c, 210, y + 8, w < 2 ? 2 : w, 14, 0, 0x8CC4EA, 0x5FA8DE);
        ui_text(c, 492, y + 7, long_text(uses[i].seconds, t), UI_SIZE, 0, UI_FAINT);
    }
    if (n > ROWS) ui_scrollbar(c, W - 20, LIST_Y, 14, ROWS * ROW, top, ROWS, n);
    ui_tick(c, PLACE[B_COUNTING].x, PLACE[B_COUNTING].y + 4, "Count (it stays on this computer, for 60 days)", counting, 0, hot == B_COUNTING ? UI_LIT : 0);
    ui_button(c, PLACE[B_FORGET].x, PLACE[B_FORGET].y, PLACE[B_FORGET].w, 26, sure ? "Really?" : "Forget all", (hot == B_FORGET ? UI_LIT : 0) | (count ? 0 : UI_OFF));
    gui_update(win, 0, 0, W, H);
}

static void press(int b) {
    static const int MINUTES[] = {25, 50, 90};
    if (b == B_FORGET && count) {
        if (sure) file_delete(home_path("usage.cfg")), chosen = 0;
        sure = !sure;
    } else sure = 0;
    if (b >= B_25 && b <= B_90) focus_for(focus_until ? 0 : MINUTES[b]);
    if (b == B_COUNTING) gui_setting_set("usage", counting ? "0" : NULL), gui_settings_changed();
    load();
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    char t[24];
    load();
    if (argc > 1) {
        if (!strcmp(argv[1], "--list")) {
            int days = argc > 2 ? atoi(argv[2]) : 1;
            for (int d = 0; d < days && d < 60; d++) {
                if (!day_total(today - d)) continue;
                printf("%s: %s\n", day_name(today - d), long_text(day_total(today - d), t));
                for (int i = 0; i < count; i++) if (uses[i].day == today - d) printf("  %-24s %s\n", uses[i].label, long_text(uses[i].seconds, t));
            }
            return 0;
        }
        if (!strcmp(argv[1], "--focus") && argc == 3 && atoi(argv[2]) >= 0 && atoi(argv[2]) <= 720 && argv[2][0] >= '0' && argv[2][0] <= '9')
            return focus_for(atoi(argv[2])) == 0 ? 0 : (eprintf("usage: %s\n", last_error()), 1);
        if (!strcmp(argv[1], "--forget")) return !count || file_delete(home_path("usage.cfg")) == 0 ? 0 : (eprintf("usage: %s\n", last_error()), 1);
        eprintf("usage: usage, usage --list [DAYS], usage --focus MINUTES (up to 720), usage --forget\n");
        return 2;
    }
    win = gui_window_new(W, H, "Time and focus");
    if (!win) { eprintf("usage: the desktop is not running\n"); return 1; }
    gui_want_hover(win);
    draw();
    int buttons = 0;
    u64 loaded = uptime_ms();
    for (gui_message m;;) {
        int got = gui_next(&m, focus_until ? 1000 : 20000);
        if (got < 0 || (got == 1 && m.type == MSG_CLOSE)) break;
        if (got == 0) {
            if (uptime_ms() - loaded > 15000 || (focus_until && time_now() >= focus_until)) load(), loaded = uptime_ms();
        } else if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE) break;
            if (m.a == KEY_LEFT && chosen < DAYS - 1) chosen++, top = 0;
            if (m.a == KEY_RIGHT && chosen) chosen--, top = 0;
            if (m.a == KEY_DOWN) top++;
            if (m.a == KEY_UP && top) top--;
        } else if (m.type == MSG_WHEEL) top += m.c;
        else if (m.type == MSG_MOUSE) {
            int down = m.c & ~buttons & MOUSE_LEFT;
            buttons = m.c, mouse_x = m.a, mouse_y = m.b;
            if (down) {
                int b = button_at(m.a, m.b), d = bar_at(m.a, m.b);
                if (d >= 0) chosen = d, top = 0;
                press(b);
            }
        } else if (m.type != MSG_THEME && m.type != MSG_FOCUS) continue;
        if (!gui_waiting()) draw();
    }
    gui_window_close(win);
    return 0;
}
