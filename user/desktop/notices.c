/* desktop/notices.c - notifications (part of desktop.c): in the corner for a
   few seconds, and then in the clock's panel until they are put away, those
   of one program together. A program can put buttons in one, or a line to
   write an answer in (gui_ask); it is told what was chosen. */

static int is_quiet(void); /* (usage.c: that, or a focus time) */
static int quiet; /* do not disturb: notifications only go into the clock's list */

#include "desktop/sounds.c"

static void clock_text(char *out, int size, int seconds);
static int clock_panel_open(void); /* (tray.c) */
static void touch_panel(void);
static void diary_later(const char *title, const char *text); /* (diary.c) */

#define NOTICES 24
#define NOTICE_BUTTONS 3
typedef struct {
    unsigned number;      /* 0: none */
    char program[32];     /* "" the desktop itself */
    char title[48], text[GUI_NOTIFY_MAX + 1], when[12];
    char open[120];       /* a file a click on it opens, or "" */
    char run[200];        /* what the desktop's own button starts */
    char buttons[NOTICE_BUTTONS][24], hint[32]; /* hint: an answer can be written */
    int icon, button_count, client, ask;        /* client: who is told, by its number for it (-1: nobody) */
} Notice;

static Notice notices[NOTICES]; /* newest first */
static int notice_count, notice_unread;
static unsigned notice_number;

static unsigned answering; /* the notification that is being written in */
static oneline answer_line;

/* The ones in the corner, newest lowest. */
#define TOASTS 4
#define TOAST_W 340
#define TOAST_LINES 5
#define TOAST_MS 6000
typedef struct {
    unsigned number;
    char lines[TOAST_LINES][100];
    int line_count;
    u64 until;
} Toast;

static Toast toasts[TOASTS];
static int toast_count;

static Notice *notice_of(unsigned number) {
    for (int i = 0; i < notice_count; i++)
        if (notices[i].number == number) return &notices[i];
    return NULL;
}

/* ---- buttons, and the line for an answer ---- */

enum { ON_NOTHING, ON_BUTTON /* + which */, ON_FIELD = 10, ON_SEND };

static int actions_h(const Notice *n) { return (n->button_count ? 32 : 0) + (n->hint[0] ? 34 : 0); }

/* Where one is, in a notification whose actions begin at x, y. */
static void action_rect(const Notice *n, int what, int *x, int *y, int *w, int *h) {
    *h = 26;
    if (what >= ON_FIELD) {
        *y += n->button_count ? 34 : 2;
        *x += what == ON_SEND ? *w - 60 : 0;
        *w = what == ON_SEND ? 60 : *w - 66;
        return;
    }
    *y += 2;
    for (int i = 0; i < what - ON_BUTTON; i++) *x += ui_text_width(n->buttons[i], UI_SIZE, 0) + 36;
    *w = ui_text_width(n->buttons[what - ON_BUTTON], UI_SIZE, 0) + 28;
}

static int action_at(const Notice *n, int x, int y, int w, int px, int py) {
    for (int i = 0; i < n->button_count + 2; i++) {
        int what = i < n->button_count ? ON_BUTTON + i : ON_FIELD + i - n->button_count;
        if (what >= ON_FIELD && !n->hint[0]) break;
        int ax = x, ay = y, aw = w, ah;
        action_rect(n, what, &ax, &ay, &aw, &ah);
        if (inside(px, py, ax, ay, aw, ah)) return what;
    }
    return ON_NOTHING;
}

static void draw_actions(canvas *v, const Notice *n, int x, int y, int w, int ox, int oy) {
    int over = action_at(n, x, y, w, pointer_x, pointer_y);
    for (int i = 0; i < n->button_count; i++) {
        int ax = x, ay = y, aw = w, ah;
        action_rect(n, ON_BUTTON + i, &ax, &ay, &aw, &ah);
        ui_button(v, ax + ox, ay + oy, aw, ah, n->buttons[i], over == ON_BUTTON + i ? UI_LIT : 0);
    }
    if (!n->hint[0]) return;
    int ax = x, ay = y, aw = w, ah, on = answering == n->number;
    action_rect(n, ON_FIELD, &ax, &ay, &aw, &ah);
    ui_field(v, ax + ox, ay + oy, aw, ah, on ? answer_line.text : "", on ? answer_line.caret : -1, n->hint);
    ax = x, ay = y, aw = w;
    action_rect(n, ON_SEND, &ax, &ay, &aw, &ah);
    ui_button(v, ax + ox, ay + oy, aw, ah, "Send", (over == ON_SEND ? UI_LIT : 0) | (on && answer_line.text[0] ? 0 : UI_OFF));
}

/* ---- the corner ---- */

static int toast_h(const Toast *t) {
    const Notice *n = notice_of(t->number);
    int h = 22 + (n && n->title[0] ? 20 : 0) + t->line_count * 17;
    return (h < 56 ? 56 : h) + (n ? actions_h(n) : 0);
}

/* The notifications stand on this. */
static int toast_floor(void) { return bar_first ? screen.height : bar_place(); }

/* The whole stack's area (to redraw it). */
static void touch_toasts(void) {
    int h = 0;
    for (int i = 0; i < toast_count; i++) h += toast_h(&toasts[i]) + 10;
    touched(screen.width - TOAST_W - 24, toast_floor() - h - 12, TOAST_W + 24, h + 12 + CARD_SHADOW);
}

static void remove_toast(int i) {
    touch_toasts();
    memmove(&toasts[i], &toasts[i + 1], sizeof(Toast) * (size_t)(toast_count - i - 1));
    toast_count--;
}

/* Where toast i is (the newest is at the bottom). */
static void toast_rect(int i, int *x, int *y, int *w, int *h) {
    int bottom = toast_floor() - 8;
    for (int k = toast_count - 1; k > i; k--) bottom -= toast_h(&toasts[k]) + 10;
    *w = TOAST_W;
    *h = toast_h(&toasts[i]);
    *x = screen.width - TOAST_W - 10;
    *y = bottom - *h;
}

static int toast_at(int px, int py) {
    for (int i = 0; i < toast_count; i++) {
        int x, y, w, h;
        toast_rect(i, &x, &y, &w, &h);
        if (inside(px, py, x, y, w, h)) return i;
    }
    return -1;
}

/* Its little cross, at the top right. */
static int on_toast_cross(int i, int px, int py) {
    int x, y, w, h;
    toast_rect(i, &x, &y, &w, &h);
    return inside(px, py, x + w - 26, y + 4, 22, 20);
}

static int toast_action(int i, int px, int py) {
    int x, y, w, h;
    const Notice *n = notice_of(toasts[i].number);
    if (!n) return ON_NOTHING;
    toast_rect(i, &x, &y, &w, &h);
    return action_at(n, x + 56, y + h - actions_h(n) - 6, w - 72, px, py);
}

static void expire_toasts(void) {
    u64 now = uptime_ms();
    int read = toast_at(pointer_x, pointer_y); /* (one under the pointer is being read: it stays) */
    if (read >= 0 && toasts[read].until < now + 1500) toasts[read].until = now + 1500;
    for (int i = 0; i < toast_count;) {
        if (now >= toasts[i].until && toasts[i].number != answering) remove_toast(i);
        else i++;
    }
}

static void draw_little_cross(canvas *v, int x, int y, int lit) {
    for (int k = 0; k < 7; k++) {
        fill_rect(v, x + k, y + k, 2, 1, lit ? ui_theme(0xC0392B) : ui_theme(0x8A98AA));
        fill_rect(v, x + 6 - k, y + k, 2, 1, lit ? ui_theme(0xC0392B) : ui_theme(0x8A98AA));
    }
}

static void draw_toasts(canvas *v, int ox, int oy) {
    for (int i = 0; i < toast_count; i++) {
        const Toast *t = &toasts[i];
        const Notice *n = notice_of(t->number);
        if (!n) continue;
        int x, y, w, h;
        toast_rect(i, &x, &y, &w, &h);
        draw_card(v, x + ox, y + oy, w, h);
        ui_icon(v, x + 12 + ox, y + 12 + oy, 32, n->icon);
        int room = h - actions_h(n), ty = n->title[0] || t->line_count > 1 ? y + 11 : y + (room - 16) / 2;
        if (n->title[0]) {
            ui_text_fit(v, x + 56 + ox, ty + oy, w - 86, n->title, UI_SIZE, 1, ui_theme(0x1D4F91));
            ty += 20;
        }
        for (int l = 0; l < t->line_count; l++) text_at(v, x + 56 + ox, ty + l * 17 + oy, t->lines[l], UI_DARK);
        draw_actions(v, n, x + 56, y + room - 6, w - 72, ox, oy);
        draw_little_cross(v, x + w - 19 + ox, y + 10 + oy, on_toast_cross(i, pointer_x, pointer_y));
    }
}

/* ---- coming and going ---- */

static void touch_notices(void) {
    touch_toasts();
    if (clock_panel_open()) touch_panel();
}

/* One goes for good (and its toast with it). */
static void remove_notice(unsigned number) {
    touch_notices();
    if (answering == number) answering = 0;
    for (int i = 0; i < toast_count; i++)
        if (toasts[i].number == number) remove_toast(i--);
    for (int i = 0; i < notice_count; i++)
        if (notices[i].number == number) {
            memmove(&notices[i], &notices[i + 1], sizeof(Notice) * (size_t)(notice_count - i - 1));
            notice_count--;
            break;
        }
    touch_notices();
}

/* The program that asked is told, once: what as in MSG_ANSWER. */
static void tell_answer(Notice *n, int what, const char *text) {
    if (n->client < 0 || !n->ask) return;
    send_to(n->client, MSG_ANSWER, 0, n->ask, what, 0, text);
    n->ask = 0;
}

static void put_notice_away(unsigned number) {
    Notice *n = notice_of(number);
    if (!n) return;
    tell_answer(n, -1, NULL);
    remove_notice(number);
}

static Notice *new_notice(const char *program, const char *title, const char *text, int icon) {
    if (notice_count == NOTICES) put_notice_away(notices[NOTICES - 1].number);
    memmove(&notices[1], &notices[0], sizeof(Notice) * (size_t)notice_count);
    notice_count++;
    Notice *n = &notices[0];
    memset(n, 0, sizeof(*n));
    n->number = ++notice_number;
    n->client = -1;
    n->icon = icon;
    snprintf(n->program, sizeof(n->program), "%s", program);
    snprintf(n->title, sizeof(n->title), "%s", title);
    snprintf(n->text, sizeof(n->text), "%s", text);
    clock_text(n->when, sizeof(n->when), 0);
    return n;
}

/* Show the newest. */
static void show_notice(void) {
    const Notice *n = &notices[0];
    if (!is_quiet()) sound_play(n->icon == ICON_WARNING ? SOUND_WARNING : SOUND_NOTICE);
    if (clock_panel_open()) { /* (it is seen there) */
        touch_panel();
        return;
    }
    notice_unread++;
    touch_taskbar();
    if (is_quiet() && n->icon != ICON_WARNING) return; /* (it is in the clock's list) */
    touch_toasts();
    if (toast_count == TOASTS) remove_toast(0); /* full: the oldest goes */
    Toast *t = &toasts[toast_count++];
    memset(t, 0, sizeof(*t));
    t->number = n->number;
    /* Word-wrapped into lines that fit. */
    for (const char *p = n->text; *p && t->line_count < TOAST_LINES;) {
        int len = ui_text_break(p, TOAST_W - 56 - 30, UI_SIZE, 0);
        if (len > (int)sizeof(t->lines[0]) - 1) len = (int)sizeof(t->lines[0]) - 1;
        memcpy(t->lines[t->line_count++], p, (size_t)len);
        p += len;
        while (*p == ' ' || *p == '\n') p++;
    }
    t->until = uptime_ms() + (actions_h(n) ? 3 : 1) * TOAST_MS;
    touch_toasts();
}

/* The desktop's own. */
static void add_notice_with(const char *title, const char *text, int icon, const char *open, const char *button, const char *run) {
    Notice *n = new_notice("", title, text, icon);
    if (open) snprintf(n->open, sizeof(n->open), "%s", open);
    if (button) {
        snprintf(n->buttons[0], sizeof(n->buttons[0]), "%s", button);
        snprintf(n->run, sizeof(n->run), "%s", run);
        n->button_count = 1;
    }
    show_notice();
}

static void add_notice(const char *title, const char *text, int icon, const char *open) { add_notice_with(title, text, icon, open, NULL, NULL); }

/* A message by itself: with more than one line, the first is its title. If
   the last line is a file, a click opens it. What a program sends can go on
   after a 1F: buttons with | between them, another 1F, the words in an empty
   line for an answer. */
static void add_message(int client, char *text, int ask) {
    char title[48] = "", *buttons = strchr(text, 0x1F), *hint = NULL;
    if (buttons) {
        *buttons++ = 0;
        hint = strchr(buttons, 0x1F);
        if (hint) *hint++ = 0;
    }
    const char *end = strchr(text, '\n');
    int bad = !strncmp(text, "Could not", 9);
    if (end && end - text < (int)sizeof(title)) {
        snprintf(title, (size_t)(end - text) + 1, "%s", text);
        text += end + 1 - text;
    }
    const char *last = strrchr(text, '\n') ? strrchr(text, '\n') + 1 : text;
    Notice *n = new_notice(client >= 0 ? clients[client].program : "", title, text, bad ? ICON_WARNING : ICON_INFO);
    if (!bad && last[0] == '/' && file_stat(last, NULL, NULL) >= 0) snprintf(n->open, sizeof(n->open), "%s", last);
    n->client = client;
    n->ask = ask;
    while (ask && buttons && *buttons && n->button_count < NOTICE_BUTTONS) {
        char *next = strchr(buttons, '|');
        if (next) *next++ = 0;
        snprintf(n->buttons[n->button_count++], sizeof(n->buttons[0]), "%s", buttons);
        buttons = next;
    }
    if (ask && hint) snprintf(n->hint, sizeof(n->hint), "%s", hint);
    show_notice();
}

static void add_toast(const char *text) {
    char copy[GUI_NOTIFY_MAX + 1];
    snprintf(copy, sizeof(copy), "%s", text);
    add_message(-1, copy, 0);
}

static char notify_text[MAX_CLIENTS][GUI_NOTIFY_MAX + GUI_TEXT]; /* pieces arriving */

static void notify_piece(int client, const gui_message *m) {
    char *buf = notify_text[client];
    if (m->a < 0 || m->a > GUI_NOTIFY_MAX / GUI_PIECE) return;
    if (m->a == 0) buf[0] = 0;
    char piece[GUI_TEXT];
    memcpy(piece, m->text, GUI_PIECE);
    piece[GUI_PIECE] = 0;
    size_t at = (size_t)m->a * GUI_PIECE;
    if (strlen(buf) != at) return; /* (a piece went missing) */
    strcpy(buf + at, piece);
    if (m->c) add_message(client, buf, m->d);
}

/* A program is gone: nobody is there for an answer. */
static void notices_without(int client) {
    for (int i = 0; i < notice_count; i++) {
        Notice *n = &notices[i];
        if (n->client != client) continue;
        touch_notices();
        n->client = -1;
        n->ask = 0;
        n->button_count = 0;
        n->hint[0] = 0;
        if (answering == n->number) answering = 0;
        touch_notices();
    }
}

/* ---- clicks and keys ---- */

static void notice_send(unsigned number) {
    Notice *n = notice_of(number);
    if (!n || answering != number || !answer_line.text[0]) return;
    char text[GUI_TEXT];
    snprintf(text, sizeof(text), "%s", answer_line.text);
    tell_answer(n, 100, text);
    remove_notice(number);
}

/* A press on one, on something of ON_... (or anywhere on it). */
static void notice_press(unsigned number, int what, int field_x) {
    Notice *n = notice_of(number);
    if (!n) return;
    if (what == ON_SEND) {
        notice_send(number);
    } else if (what == ON_FIELD) {
        if (answering != number) oneline_set(&answer_line, "");
        answering = number;
        oneline_click(&answer_line, field_x);
        touch_notices();
    } else if (what >= ON_BUTTON) {
        char run[200];
        strcpy(run, n->run);
        if (!strcmp(run, ":later")) { /* (a reminder) */
            diary_later(n->title, n->text);
            run[0] = 0;
        }
        tell_answer(n, what - ON_BUTTON + 1, NULL);
        remove_notice(number);
        if (run[0]) launch(run);
    } else {
        char open[120];
        strcpy(open, n->open);
        if (!open[0]) return; /* (a click beside the buttons is no answer) */
        remove_notice(number);
        gui_open(open);
    }
}

static void toast_press(int i, int px, int py) {
    unsigned number = toasts[i].number;
    int x, y, w, h;
    toast_rect(i, &x, &y, &w, &h);
    const Notice *n = notice_of(number);
    int what = toast_action(i, px, py), plain = n && !n->open[0] && !n->ask && what == ON_NOTHING;
    if (plain || on_toast_cross(i, px, py)) remove_toast(i); /* (it is in the clock's list still) */
    else notice_press(number, what, px - x - 56 - 8);
}

/* Written in one: 1 if the key was for that. */
static int answer_key(int key) {
    if (!answering || (mods & (MOD_SUPER | MOD_ALT))) return 0;
    if (key == KEY_ESCAPE) answering = 0;
    else if (key == '\r' || key == '\n') notice_send(answering);
    else oneline_key(&answer_line, key, mods);
    touch_notices();
    return 1;
}

/* A press somewhere: what is not on the line leaves it. */
static void answer_left(void) {
    if (!answering) return;
    touch_notices();
    answering = 0;
}

/* ---- in the clock's panel: by program, the newest of each, or all ---- */

typedef struct {
    int head;  /* the line with the program's name (else a notification) */
    int at;    /* in notices[] */
    int y, h, count;
} NoticeRow;
#define CLOCK_W 340 /* (the panel) */
#define NOTICE_ROWS (2 * NOTICES)
static NoticeRow notice_rows[NOTICE_ROWS];
static char notice_group[33] = "-"; /* the program whose are all shown */

/* Title and text in one: "Done: 3 files were copied" */
static void notice_words(const Notice *n, char *all, size_t max) {
    size_t len = strlen(n->title);
    const char *between = !len || !n->text[0] ? "" : strchr(".!?:", n->title[len - 1]) ? " " : ": ";
    snprintf(all, max, "%s%s%s", n->title, between, n->text);
    for (char *p = all; *p; p++)
        if (*p == '\n') *p = ' ';
}
#define NOTICE_WORDS (GUI_NOTIFY_MAX + 60)

static int notice_break(const Notice *n, const char *all, int w) { return ui_text_break(all, w - 62 - text_w(n->when), UI_SIZE, 0); }

/* How high the words are in the panel. */
static int notice_words_h(const Notice *n) {
    char all[NOTICE_WORDS];
    notice_words(n, all, sizeof(all));
    return all[notice_break(n, all, CLOCK_W)] ? 36 : 20;
}

/* Fills notice_rows, from `y` on and to `most` at the furthest; gives where they end. */
static int notice_layout(int y, int most, int *count) {
    int n = 0;
    for (int i = 0; i < notice_count; i++) {
        int first = 1, same = 0;
        for (int k = 0; k < notice_count; k++) {
            if (strcmp(notices[k].program, notices[i].program)) continue;
            if (k < i) first = 0;
            same++;
        }
        if (!first) continue;
        int all = !strcmp(notice_group, notices[i].program);
        if (y + 30 + notice_words_h(&notices[i]) + actions_h(&notices[i]) > most) break;
        notice_rows[n++] = (NoticeRow){1, i, y, 26, same};
        y += 26;
        for (int k = i; k < notice_count; k++) {
            if (strcmp(notices[k].program, notices[i].program) || (k > i && !all)) continue;
            int h = 4 + notice_words_h(&notices[k]) + actions_h(&notices[k]);
            if (y + h > most) break;
            notice_rows[n++] = (NoticeRow){0, k, y, h, 0};
            y += h;
        }
    }
    *count = n;
    return y;
}

static const App *notice_app(const Notice *n) {
    for (int i = 0; i < APP_COUNT; i++)
        if (!strcmp(APPS[i].command, strcmp(n->program, "notify") ? n->program : "terminal")) return &APPS[i];
    return NULL;
}

static void draw_notice_rows(canvas *v, int x, int w, int count, int ox, int oy) {
    for (int i = 0; i < count; i++) {
        const NoticeRow *r = &notice_rows[i];
        const Notice *n = &notices[r->at];
        int over = inside(pointer_x, pointer_y, x, r->y, w, r->h);
        if (r->head) {
            const App *app = notice_app(n);
            char name[40];
            snprintf(name, sizeof(name), "%s", app ? app->label : !n->program[0] ? "Desktop" : !strcmp(n->program, "record") ? "Screen recorder" : n->program);
            ui_icon(v, x + 14 + ox, r->y + 4 + oy, 16, app ? app->icon : n->program[0] ? ICON_PROGRAM : ICON_RDX);
            ui_text(v, x + 38 + ox, r->y + 4 + oy, name, UI_SIZE, 1, UI_DARK);
            if (r->count > 1) {
                char more[24];
                if (!strcmp(notice_group, n->program)) strcpy(more, "Only the newest");
                else snprintf(more, sizeof(more), "All %d", r->count);
                text_right(v, x + w - 40 + ox, r->y + 4 + oy, more, UI_ACCENT);
            }
            if (over) draw_little_cross(v, x + w - 24 + ox, r->y + 9 + oy, pointer_x >= x + w - 32);
            continue;
        }
        if (over && n->open[0]) ui_box(v, x + 8 + ox, r->y + oy, w - 16, r->h - 2, 4, ui_theme(0xE3EEF8), ui_theme(0xE3EEF8));
        char all[NOTICE_WORDS];
        notice_words(n, all, sizeof(all));
        int cut = notice_break(n, all, w);
        const char *rest = all + cut;
        while (*rest == ' ') rest++;
        text_right(v, x + w - 16 + ox, r->y + oy, n->when, UI_GREY);
        ui_text_fit(v, x + 38 + ox, r->y + 16 + oy, w - 54, rest, UI_SIZE, 0, UI_GREY);
        all[cut] = 0;
        text_at(v, x + 38 + ox, r->y + oy, all, UI_DARK);
        draw_actions(v, n, x + 38, r->y + r->h - 4 - actions_h(n), w - 54, ox, oy);
    }
}

static void notice_rows_press(int x, int w, int count, int px, int py) {
    for (int i = 0; i < count; i++) {
        NoticeRow r = notice_rows[i];
        if (!inside(px, py, x, r.y, w, r.h)) continue;
        const Notice *n = &notices[r.at];
        if (!r.head) {
            notice_press(n->number, action_at(n, x + 38, r.y + r.h - 4 - actions_h(n), w - 54, px, py), px - x - 38 - 8);
            return;
        }
        char program[32];
        strcpy(program, n->program);
        if (px < x + w - 32) {
            strcpy(notice_group, strcmp(notice_group, program) ? program : "-");
            return;
        }
        for (int k = 0; k < notice_count; k++) /* the cross: all of this program */
            if (!strcmp(notices[k].program, program)) put_notice_away(notices[k--].number);
        return;
    }
}
