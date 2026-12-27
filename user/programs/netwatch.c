/* netwatch - what goes over the network now: how fast, by which program,
   to where; and the packets themselves. Every second anew.
   F1, F2 and F3 (or a click) change between Programs, Connections and
   Packets. The packets are only for the system to see: sudo netwatch.
   See also: netstat, packets, traceroute, net. */
#include "gui.h"
#include "netlook.h"
#include "ui.h"

#define HISTORY 60
#define ROW 22
#define MAX 2048
#define KEPT 400

typedef struct { unsigned pid; char name[32]; u64 in, out, in_now, out_now; int open; } Program;
typedef struct { unsigned pid; int port; char protocol[4], remote[24]; u64 in, out; } Before;

static gui_window *win;
static canvas *cv;
static connection all[MAX];
static Before before[MAX];
static int count, before_count, tab, scroll, stop, may_see = 1, mouse_x, mouse_y;
static Program programs[128];
static int program_count;
static u64 in_history[HISTORY], out_history[HISTORY], line_in, line_out, last_ms, seen;
static char lines[KEPT][150]; /* the packets in words, a ring */
static char line_dir[KEPT];
static int line_at, line_count;

static void amount(u64 bytes, const char *end, char *out, size_t max) {
    static const char *const UNITS[] = {"B", "KB", "MB", "GB", "TB"};
    int u = 0;
    u64 tenths = bytes * 10;
    while (tenths >= 10240 && u < 4) tenths /= 1024, u++;
    if (u && tenths < 100) snprintf(out, max, "%llu.%llu %s%s", tenths / 10, tenths % 10, UNITS[u], end);
    else snprintf(out, max, "%llu %s%s", tenths / 10, UNITS[u], end);
}
static u64 fact(const char *text, const char *name) {
    const char *p = strstr(text, name);
    u64 v = 0;
    if (p) for (p += strlen(name); *p >= '0' && *p <= '9'; p++) v = v * 10 + (u64)(*p - '0');
    return v;
}
static void one_packet(const packet *p, void *arg) {
    (void)arg;
    int i = (line_at + line_count) % KEPT;
    if (line_count == KEPT) line_at = (line_at + 1) % KEPT;
    else line_count++;
    packet_say(p, lines[i], sizeof(lines[i]));
    line_dir[i] = (char)p->out;
}

/* What went through since the last look goes to each program's account. */
static void look(void) {
    u64 now = uptime_ms(), gap = now - last_ms;
    if (last_ms && gap < 200) return;
    count = connections(all, MAX);
    for (int k = 0; k < program_count; k++) programs[k].in_now = programs[k].out_now = 0, programs[k].open = 0;
    for (int i = 0; i < count; i++) {
        connection *c = &all[i];
        u64 in = c->in, out = c->out;
        for (int b = 0; b < before_count; b++) {
            Before *o = &before[b];
            if (o->port == c->port && !strcmp(o->protocol, c->protocol) && !strcmp(o->remote, c->remote) && o->in <= c->in && o->out <= c->out) { in -= o->in, out -= o->out; break; }
        }
        Program *p = NULL;
        for (int k = 0; k < program_count; k++) if (programs[k].pid == c->pid) p = &programs[k];
        if (!p && program_count < (int)(sizeof(programs) / sizeof(programs[0]))) {
            p = &programs[program_count++];
            memset(p, 0, sizeof(*p)), p->pid = c->pid;
            program_called(c->pid, p->name, sizeof(p->name));
        }
        if (p) p->in += in, p->out += out, p->in_now += last_ms ? in * 1000 / gap : 0, p->out_now += last_ms ? out * 1000 / gap : 0, p->open += strcmp(c->state, "closed") != 0;
    }
    for (int i = 0; i < count; i++) {
        before[i].port = all[i].port, before[i].pid = all[i].pid, before[i].in = all[i].in, before[i].out = all[i].out;
        strcpy(before[i].protocol, all[i].protocol), strcpy(before[i].remote, all[i].remote);
    }
    before_count = count;
    int kept = 0; /* (what is over is of no interest any more) */
    for (int i = 0; i < count; i++) if (strcmp(all[i].state, "closed")) all[kept++] = all[i];
    count = kept;
    for (int i = 1; i < program_count; i++) /* the busiest first */
        for (int k = i; k > 0 && programs[k].in_now + programs[k].out_now + (programs[k].in + programs[k].out) / 1000 > programs[k - 1].in_now + programs[k - 1].out_now + (programs[k - 1].in + programs[k - 1].out) / 1000; k--) {
            Program t = programs[k];
            programs[k] = programs[k - 1], programs[k - 1] = t;
        }
    char *text = read_all("/proc/netinfo", NULL);
    if (text) {
        u64 in = fact(text, "received_bytes="), out = fact(text, "sent_bytes=");
        memmove(in_history, in_history + 1, sizeof(in_history) - sizeof(u64)), memmove(out_history, out_history + 1, sizeof(out_history) - sizeof(u64));
        in_history[HISTORY - 1] = last_ms && in >= line_in ? (in - line_in) * 1000 / gap : 0, out_history[HISTORY - 1] = last_ms && out >= line_out ? (out - line_out) * 1000 / gap : 0;
        line_in = in, line_out = out;
    }
    free(text);
    if (tab == 2 && !stop) may_see = packets_since(&seen, one_packet, NULL) == 0;
    last_ms = now;
}

static void graph(int x, int y, int w, int h) {
    u64 most = 10240;
    for (int i = 0; i < HISTORY; i++) { if (in_history[i] > most) most = in_history[i]; if (out_history[i] > most) most = out_history[i]; }
    ui_box(cv, x, y, w, h, 4, UI_PAPER, UI_PAPER), ui_edge(cv, x, y, w, h, 4, UI_RULE);
    for (int i = 1; i < 4; i++) fill_rect(cv, x + 1, y + h * i / 4, w - 2, 1, ui_theme(0xE6EBF2));
    for (int k = 0; k < 2; k++) {
        const u64 *v = k ? out_history : in_history;
        unsigned color = k ? 0xE08A2E : 0x2F78C0;
        int before_y = -1;
        for (int px = 0; px < w - 4; px++) {
            int at = px * (HISTORY - 1), i = at / (w - 4), part = at % (w - 4);
            u64 here = i + 1 < HISTORY ? (v[i] * (u64)(w - 4 - part) + v[i + 1] * (u64)part) / (u64)(w - 4) : v[i];
            int py = y + h - 3 - (int)(here * (u64)(h - 8) / most), from = before_y < 0 ? py : before_y;
            int top = py < from ? py : from, tall = (py < from ? from : py) - top + 2;
            fill_rect(cv, x + 2 + px, top, 1, tall, color);
            before_y = py;
        }
    }
    char s[40], t[60];
    ui_text(cv, x + 8, y + 5, "Through the network card", 12, 0, UI_FAINT);
    amount(most, "/s", s, sizeof(s)), ui_text(cv, x + w + 8, y - 2, s, 12, 0, UI_FAINT), ui_text(cv, x + w + 8, y + h - 14, "0", 12, 0, UI_FAINT);
    amount(in_history[HISTORY - 1], "/s", s, sizeof(s)), snprintf(t, sizeof(t), "In: %s", s), ui_text(cv, x + w + 8, y + 26, t, UI_SIZE, 1, ui_theme(0x2F78C0));
    amount(out_history[HISTORY - 1], "/s", s, sizeof(s)), snprintf(t, sizeof(t), "Out: %s", s), ui_text(cv, x + w + 8, y + 46, t, UI_SIZE, 1, ui_theme(0xB8650E));
}

static const char *const TABS[] = {"Programs", "Connections", "Packets"};
#define TOP 126
static int tab_at(int x, int y) { return y >= TOP && y < TOP + 28 && x >= 12 && x < 12 + 3 * 116 && (x - 12) % 116 < 110 ? (x - 12) / 116 : -1; }

static void columns(int y, const int *at, const char *const *names, int n) {
    ui_box(cv, 0, y, win->width, ROW, 0, UI_PANEL, UI_PANEL), fill_rect(cv, 0, y + ROW - 1, win->width, 1, UI_RULE);
    for (int i = 0; i < n; i++) ui_text(cv, at[i], y + 3, names[i], 12, 1, UI_FAINT);
}
static void draw(void) {
    int W = win->width, H = win->height, y = TOP + 36, over = tab_at(mouse_x, mouse_y);
    cv = &win->pixels;
    fill_rect(cv, 0, 0, W, H, UI_PAPER);
    ui_box(cv, 0, 0, W, TOP + 36, 0, UI_PANEL, UI_PANEL);
    graph(12, 14, W - 150, 98);
    for (int i = 0; i < 3; i++) ui_button(cv, 12 + i * 116, TOP, 110, 28, TABS[i], (i == tab ? UI_ON : 0) | (over == i ? UI_LIT : 0));
    int room = (H - y - ROW - 6) / ROW, all_rows = tab == 0 ? program_count : tab == 1 ? count : line_count;
    if (tab == 2) ui_button(cv, W - 102, TOP, 90, 28, stop ? "Go on" : "Stop", may_see ? 0 : UI_OFF);
    if (scroll > all_rows - room) scroll = all_rows - room;
    if (scroll < 0) scroll = 0;
    char a[40], b[40], c[40], d[40];
    if (tab == 0) {
        const int at[] = {14, W - 440, W - 340, W - 240, W - 150, W - 66};
        static const char *const N[] = {"Program", "In now", "Out now", "In", "Out", "Open"};
        columns(y, at, N, 6);
        for (int i = 0; i < room && i + scroll < program_count; i++) {
            Program *p = &programs[i + scroll];
            int py = y + ROW + 3 + i * ROW;
            amount(p->in_now, "/s", a, sizeof(a)), amount(p->out_now, "/s", b, sizeof(b)), amount(p->in, "", c, sizeof(c)), amount(p->out, "", d, sizeof(d));
            ui_text_fit(cv, at[0], py, at[1] - 24, p->name, UI_SIZE, 0, p->open ? UI_INK : UI_FAINT);
            ui_text(cv, at[1], py, a, UI_SIZE, p->in_now > 0, UI_INK), ui_text(cv, at[2], py, b, UI_SIZE, p->out_now > 0, UI_INK);
            ui_text(cv, at[3], py, c, UI_SIZE, 0, UI_INK), ui_text(cv, at[4], py, d, UI_SIZE, 0, UI_INK);
            snprintf(a, sizeof(a), "%d", p->open), ui_text(cv, at[5], py, a, UI_SIZE, 0, UI_INK);
        }
        if (!program_count) ui_text(cv, 14, y + ROW + 8, "No program uses the network", UI_SIZE, 0, UI_FAINT);
    } else if (tab == 1) {
        const int at[] = {14, 60, 124, 304, 404, W - 180, W - 90};
        static const char *const N[] = {"Kind", "Port", "Other side", "State", "Program", "In", "Out"};
        columns(y, at, N, 7);
        for (int i = 0; i < room && i + scroll < count; i++) {
            connection *k = &all[i + scroll];
            int py = y + ROW + 3 + i * ROW;
            program_called(k->pid, c, sizeof(c));
            for (int p = 0; p < program_count && c[0] == '-'; p++) if (programs[p].pid == k->pid) snprintf(c, sizeof(c), "%s", programs[p].name);
            snprintf(a, sizeof(a), "%d", k->port), amount(k->in, "", b, sizeof(b)), amount(k->out, "", d, sizeof(d));
            ui_text(cv, at[0], py, k->protocol, UI_SIZE, 0, UI_FAINT), ui_text(cv, at[1], py, a, UI_SIZE, 0, UI_INK), ui_text(cv, at[2], py, k->remote, UI_SIZE, 0, UI_INK);
            ui_text(cv, at[3], py, k->state, UI_SIZE, 0, UI_INK), ui_text_fit(cv, at[4], py, at[5] - at[4] - 8, c, UI_SIZE, 0, UI_INK);
            ui_text(cv, at[5], py, b, UI_SIZE, 0, UI_INK), ui_text(cv, at[6], py, d, UI_SIZE, 0, UI_INK);
        }
        if (!count) ui_text(cv, 14, y + ROW + 8, "Nothing is open", UI_SIZE, 0, UI_FAINT);
    } else {
        for (int i = 0; i < room + 1 && i + scroll < line_count; i++) { /* (the latest first) */
            int k = (line_at + line_count - 1 - i - scroll) % KEPT, py = y + 4 + i * ROW;
            ui_text(cv, 14, py, line_dir[k] ? "out" : "in", 12, 1, line_dir[k] ? ui_theme(0xB8650E) : ui_theme(0x2F78C0));
            ui_text_fit(cv, 48, py, W - 70, lines[k], UI_SIZE, 0, UI_INK);
        }
        if (!line_count) ui_text(cv, 14, y + 8, may_see ? "No packet yet" : "Only the system may see the packets, as others' are among them: \"sudo netwatch\" in a terminal", UI_SIZE, 0, UI_FAINT);
    }
    ui_scrollbar(cv, W - 13, y + ROW, 12, room * ROW, scroll, room, all_rows);
    gui_update(win, 0, 0, W, H);
}

int main(void) {
    GUI_PROGRAM();
    win = gui_window_new_resizable(720, 480, "Network activity");
    if (!win) return 1;
    gui_want_hover(win);
    int buttons = 0;
    for (;;) {
        if (uptime_ms() - last_ms >= 1000 || !last_ms) look();
        draw();
        gui_message m;
        u64 since = uptime_ms() - last_ms;
        int got = gui_next(&m, since >= 1000 ? 0 : (int)(1000 - since));
        if (got < 0) return 0;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) return 0;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        int to = -1;
        if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE || m.a == CTRL('Q')) return 0;
            if (m.a >= KEY_F1 && m.a < KEY_F1 + 3) to = m.a - KEY_F1;
            if (m.a == KEY_DOWN) scroll++;
            if (m.a == KEY_UP) scroll--;
            if (m.a == ' ' && tab == 2) stop = !stop;
        }
        if (m.type == MSG_WHEEL) scroll += m.c * 3;
        if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c, mouse_x = m.a, mouse_y = m.b;
            if (pressed & MOUSE_LEFT) {
                to = tab_at(m.a, m.b);
                if (tab == 2 && may_see && m.a >= win->width - 102 && m.b >= TOP && m.b < TOP + 28) stop = !stop;
            }
        }
        if (to >= 0 && to != tab) tab = to, scroll = 0, may_see = to == 2 ? packets_since(&seen, one_packet, NULL) == 0 : may_see;
    }
}
