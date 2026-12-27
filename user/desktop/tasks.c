/* desktop/tasks.c - the taskbar's window buttons, the small live pictures
   of windows, and Alt+Tab (part of desktop.c). */

#define START_W 48
#define TASK_W 170
#define TASK_GAP 4

/* The program a window belongs to: what it said when it connected or, for
   one that did not, going by the window's title. */
static const char *window_program(const Window *w) {
    static const struct { const char *start; const char *command; } TITLES[] = {
        {"Terminal", "terminal"}, {"Files", "files"}, {"Browser", "browser"}, {"Text editor", "notepad"}, {"Paint", "paint"},
        {"Calculator", "calc"}, {"Mines", "mines"}, {"System monitor", "monitor"}, {"Control panel", "control"},
    };
    if (clients[w->client].program[0]) return clients[w->client].program;
    for (int i = 0; i < (int)(sizeof(TITLES) / sizeof(TITLES[0])); i++)
        if (!strncmp(w->title, TITLES[i].start, strlen(TITLES[i].start))) return TITLES[i].command;
    return w->title;
}

static int window_icon(const Window *w) { return ui_icon_for_command(window_program(w)); }

/* What a program is called. */
static const char *program_label(const char *program) {
    static const struct { const char *command, *label; } OTHERS[] = {{"imgview", "Pictures"}, {"logview", "Kernel log"}, {"help", "Help"}, {"usage", "Time and focus"}, {"keys", "Keyboard shortcuts"}, {"run", "Run"}, {"tour", "Welcome"}, {"crashlog", "Crash reports"}};
    for (int i = 0; i < APP_COUNT; i++)
        if (!strcmp(APPS[i].command, program)) return APPS[i].label;
    for (int i = 0; i < (int)(sizeof(OTHERS) / sizeof(OTHERS[0])); i++)
        if (!strcmp(OTHERS[i].command, program)) return OTHERS[i].label;
    return program;
}

/* ---- the buttons: first the pinned programs, then the others that have
   windows on this desktop, in the order they were opened. All windows of a
   program share its button. ---- */

#define PINS_MAX 10
#define PIN_W 42 /* a pinned program with no windows: only its icon */

typedef struct {
    const char *program;
    int pinned, count;
    int windows[MAX_WINDOWS]; /* slots, the first opened first */
} Task;

static char pins[PINS_MAX][32];
static int pin_count;
static Task tasks[MAX_WINDOWS + PINS_MAX];
static int task_count;

static void load_pins(void) {
    char text[512], *p = text;
    if (gui_setting("pins", text, sizeof(text)) != 0) strcpy(text, "browser files terminal");
    pin_count = 0;
    while (*p && pin_count < PINS_MAX) {
        while (*p == ' ') p++;
        char *end = p;
        while (*end && *end != ' ') end++;
        size_t n = (size_t)(end - p);
        if (n && n < sizeof(pins[0]) && *p != '-') { /* ("-": none are pinned) */
            memcpy(pins[pin_count], p, n);
            pins[pin_count++][n] = 0;
        }
        p = end;
    }
}

static int pinned(const char *program) {
    for (int i = 0; i < pin_count; i++)
        if (!strcmp(pins[i], program)) return i;
    return -1;
}

static void pin_toggle(const char *program) {
    int at = pinned(program);
    if (at >= 0) {
        pin_count--;
        memmove(pins[at], pins[at + 1], (size_t)(pin_count - at) * sizeof(pins[0]));
    } else {
        if (pin_count == PINS_MAX || strlen(program) >= sizeof(pins[0]) || strchr(program, ' ')) return;
        strcpy(pins[pin_count++], program);
    }
    char text[512] = "";
    for (int i = 0; i < pin_count; i++) {
        if (i) strcat(text, " ");
        strcat(text, pins[i]);
    }
    gui_setting_set("pins", text[0] ? text : "-");
    touch_taskbar();
}

static void tasks_build(void) {
    int list[MAX_WINDOWS], n = 0;
    for (int i = 0; i < window_count; i++) {
        if (windows[order[i]].desk != desk) continue;
        int at = n++;
        while (at > 0 && windows[list[at - 1]].id > windows[order[i]].id) {
            list[at] = list[at - 1];
            at--;
        }
        list[at] = order[i];
    }
    task_count = 0;
    for (int i = 0; i < pin_count; i++) {
        tasks[task_count].program = pins[i];
        tasks[task_count].pinned = 1;
        tasks[task_count++].count = 0;
    }
    for (int i = 0; i < n; i++) {
        const char *program = window_program(&windows[list[i]]);
        int t = 0;
        while (t < task_count && strcmp(tasks[t].program, program)) t++;
        if (t == task_count) {
            tasks[t].program = program;
            tasks[t].pinned = tasks[t].count = 0;
            task_count++;
        }
        tasks[t].windows[tasks[t].count++] = list[i];
    }
}

static void task_rect(int task, int *x, int *w) {
    int idle = 0;
    for (int i = 0; i < task_count; i++) idle += !tasks[i].count;
    int busy = task_count - idle, room = tray_x() - (6 + START_W + 12) - idle * (PIN_W + TASK_GAP), wide = busy ? room / busy - TASK_GAP : TASK_W;
    if (wide > (bar_icons ? PIN_W + 4 : TASK_W)) wide = bar_icons ? PIN_W + 4 : TASK_W;
    if (wide < 30) wide = 30;
    *x = 6 + START_W + 12;
    for (int i = 0; i < task; i++) *x += (tasks[i].count ? wide : PIN_W) + TASK_GAP;
    *w = tasks[task].count ? wide : PIN_W;
}

/* The button at x, or -1; *start: the start button. */
static int taskbar_hit(int px, int *start) {
    *start = px < 6 + START_W;
    if (px >= tray_x()) return -1;
    tasks_build();
    for (int i = 0; i < task_count; i++) {
        int x, w;
        task_rect(i, &x, &w);
        if (px >= x && px < x + w) return i;
    }
    return -1;
}

/* Its window in front of the others. */
static int task_top(const Task *t) {
    for (int i = window_count - 1; i >= 0; i--)
        for (int k = 0; k < t->count; k++)
            if (order[i] == t->windows[k] && !windows[order[i]].minimized) return order[i];
    return t->windows[t->count - 1];
}

static void draw_taskbar(canvas *v, int ox, int oy) {
    int y0 = bar_place();
    draw_glass(v, 0, y0, screen.width, TASKBAR_H, ox, oy, 0, 0, 0x60355F92, 0x480A1A2E);
    ui_box(v, ox, y0 + oy, screen.width, 1, 0, 0x40081426, 0x40081426);
    ui_box(v, ox, y0 + 1 + oy, screen.width, 1, 0, 0x90FFFFFF, 0x90FFFFFF);
    ui_box(v, ox, y0 + 2 + oy, screen.width, TASKBAR_H / 2 - 3, 0, gloss(0xC8FFFFFF), gloss(0xECFFFFFF));
    int on_bar = pointer_y >= bar_top(), start = 0, over = taskbar_hit(on_bar ? pointer_x : screen.width, &start);
    int orb = TASKBAR_H - 4, bx = 6 + (START_W - orb) / 2 + ox, by = y0 + 2 + oy;
    if (menu_open || start) ui_shadow(v, bx + 8, by + 8, orb - 16, orb - 16, 1, 0);
    ui_icon(v, bx, by, orb, ICON_RDX);
    if (menu_open || start) ui_box(v, bx + 1, by + 1, orb - 2, orb - 2, (orb - 2) / 2, menu_open ? 0xC8FFFFFF : 0xA8FFFFFF, 0xE8FFFFFF);
    tasks_build();
    for (int i = 0; i < task_count; i++) {
        const Task *t = &tasks[i];
        int x, bw, h = TASKBAR_H - 6, y = y0 + 3 + oy, icon = ui_icon_for_command(t->program);
        task_rect(i, &x, &bw);
        if (x + bw > tray_x()) break;
        x += ox;
        if (!t->count) {
            if (i == over) draw_glow(v, x, y, bw, h, 0);
            ui_icon(v, x + (bw - 24) / 2, y0 + 8 + oy, 24, icon);
            continue;
        }
        const Window *w = &windows[task_top(t)];
        int active = 0;
        for (int k = 0; k < t->count; k++) active |= t->windows[k] == focused;
        if (t->count > 1) { /* like a pile: another edge behind */
            bw -= 4;
            ui_box(v, x + 5, y, bw - 1, h, 3, 0xD8FFFFFF, 0xF0FFFFFF);
            ui_frame(v, x + 5, y, bw - 1, h, 3, 0xA0FFFFFF);
        }
        if (active) draw_glow(v, x, y, bw, h, 1);
        else if (i == over) draw_glow(v, x, y, bw, h, 0);
        else if (!w->minimized) {
            ui_box(v, x, y, bw, h, 3, 0xD0FFFFFF, 0xF0FFFFFF);
            ui_frame(v, x, y, bw, h, 3, 0xB0FFFFFF);
        }
        for (int k = 0; k < t->count; k++) /* how far its work is */
            if (windows[t->windows[k]].progress > 0) {
                ui_box(v, x + 1, y + 1, 3 + (bw - 5) * (windows[t->windows[k]].progress - 1) / 100, h - 2, 2, 0x5078E08C, 0x502FA84C);
                break;
            }
        ui_icon(v, bw > 60 ? x + 7 : x + (bw - 24) / 2, y0 + 8 + oy, 24, icon);
        if (bw > 60) text_on_glass(v, x + 38, y0 + (TASKBAR_H - 16) / 2 + oy, bw - 46, w->title, w->minimized ? UI_PALE : UI_LIGHT);
    }
    draw_tray(v, ox, oy);
}

/* ---- small pictures of windows ---- */

/* A window's contents made to fit a box, in the middle of it. */
static void draw_small(canvas *v, const Window *w, int x, int y, int max_w, int max_h) {
    if (w->w <= 0 || w->h <= 0) return;
    int tw = max_w, th = (int)((i64)w->h * max_w / w->w);
    if (th > max_h) {
        th = max_h;
        tw = (int)((i64)w->w * max_h / w->h);
    }
    if (tw > w->w) tw = w->w, th = w->h;
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    x += (max_w - tw) / 2;
    y += (max_h - th) / 2;
    const canvas *c = &w->content;
    for (int j = 0; j < th; j++) {
        if (y + j < 0 || y + j >= v->height) continue;
        int sy = (int)((i64)j * w->h / th), sy2 = sy + w->h / th / 2;
        const unsigned *a = c->pixels + (size_t)sy * (size_t)c->stride, *b = c->pixels + (size_t)sy2 * (size_t)c->stride;
        unsigned *out = v->pixels + (size_t)(y + j) * (size_t)v->stride;
        for (int i = 0; i < tw; i++) {
            if (x + i < 0 || x + i >= v->width) continue;
            int sx = (int)((i64)i * w->w / tw), sx2 = sx + w->w / tw / 2;
            /* (the average of four points, a quarter of each) */
            out[x + i] = (a[sx] >> 2 & 0x3F3F3F) + (a[sx2] >> 2 & 0x3F3F3F) + (b[sx] >> 2 & 0x3F3F3F) + (b[sx2] >> 2 & 0x3F3F3F);
        }
    }
    draw_rect(v, x - 1, y - 1, tw + 2, th + 2, 0x8FA3BA);
}

/* ---- the pictures over a taskbar button the pointer rests on: one for each
   of its windows. A click brings that window forward, its x closes it. ---- */

#define PEEK_W 236
#define PEEK_H 176
#define PEEK_AFTER 350 /* ms */
#define PEEK_LEAVE 300 /* ms the pointer may be elsewhere, on its way to them */

static char peek[32];       /* the program whose windows are shown, or "" */
static char peek_next[32];  /* the one the pointer is on */
static u64 peek_at, peek_leave;

/* Resting on "Show the desktop" makes the windows see-through. */
static int see_through;
static u64 see_through_at;

static void see_through_hover(int on) {
    if (on) {
        if (!see_through_at) see_through_at = uptime_ms() + 500;
        return;
    }
    see_through_at = 0;
    if (see_through) touched(0, 0, screen.width, screen.height);
    see_through = 0;
}

static int peek_waits(void) { return (see_through_at && !see_through) || (peek_next[0] && !peek[0]) || peek_leave; }

/* Which button they belong to (-1: none are shown), and where they are. */
static int peek_rect(int *x, int *y, int *card) {
    if (!peek[0]) return -1;
    tasks_build();
    for (int i = 0; i < task_count; i++) {
        if (strncmp(tasks[i].program, peek, sizeof(peek) - 1) || !tasks[i].count) continue;
        int bx, bw, n = tasks[i].count;
        task_rect(i, &bx, &bw);
        *card = n * PEEK_W > screen.width - 12 ? (screen.width - 12) / n : PEEK_W;
        *x = bx + bw / 2 - n * *card / 2;
        if (*x > screen.width - n * *card - 6) *x = screen.width - n * *card - 6;
        if (*x < 6) *x = 6;
        *y = bar_place() - PEEK_H - 6;
        return i;
    }
    return -1;
}

static void touch_peek(void) {
    int x, y, card, t = peek_rect(&x, &y, &card);
    if (t >= 0) touch_card(x, y, card * tasks[t].count, PEEK_H);
}

static void hide_peek(void) {
    touch_peek();
    peek[0] = peek_next[0] = 0;
    peek_leave = 0;
}

static void show_peek(const char *program) {
    touch_peek();
    strncpy(peek, program, sizeof(peek) - 1);
    strcpy(peek_next, peek);
    peek_leave = 0;
    touch_peek();
}

/* The window whose picture is at a place, or -1; *cross: on its x. */
static int peek_window_at(int px, int py, int *cross) {
    int x, y, card, t = peek_rect(&x, &y, &card);
    *cross = 0;
    if (t < 0 || !inside(px, py, x, y, card * tasks[t].count, PEEK_H)) return -1;
    int i = (px - x) / card;
    *cross = inside(px, py, x + (i + 1) * card - 28, y + 6, 20, 20);
    return tasks[t].windows[i];
}

static void peek_hover(int px, int py) {
    see_through_hover(py >= bar_top() && tray_hit(px) == TRAY_SHOW && !menu_open && !popup_open && dragging < 0 && !buttons);
    if (menu_open || popup_open || panel) {
        hide_peek();
        return;
    }
    int cross, start;
    if (peek_window_at(px, py, &cross) >= 0) {
        peek_leave = 0;
        touch_peek();
        return;
    }
    int t = py >= bar_top() ? taskbar_hit(px, &start) : -1;
    if (t < 0 || !tasks[t].count) {
        peek_next[0] = 0;
        if (peek[0]) {
            strcpy(peek_next, peek);
            if (!peek_leave) peek_leave = uptime_ms() + PEEK_LEAVE;
            touch_peek();
        }
        return;
    }
    peek_leave = 0;
    if (!strncmp(peek_next, tasks[t].program, sizeof(peek_next) - 1)) return;
    char program[32] = "";
    strncpy(program, tasks[t].program, sizeof(program) - 1);
    int was = peek[0] != 0;
    hide_peek();
    strcpy(peek_next, program);
    peek_at = uptime_ms() + (was ? 0 : PEEK_AFTER);
}

static void peek_tick(void) {
    if (see_through_at && !see_through && uptime_ms() >= see_through_at && top_visible() >= 0) {
        see_through = 1;
        touched(0, 0, screen.width, screen.height);
    }
    int x, y, card;
    if (peek[0] && peek_rect(&x, &y, &card) < 0) hide_peek(); /* (its last window went) */
    if (peek_leave && uptime_ms() > peek_leave) hide_peek();
    if (peek_next[0] && !peek[0] && uptime_ms() >= peek_at) {
        char program[32];
        strcpy(program, peek_next);
        show_peek(program);
    }
}

/* A press at a place: 1 if it was on one of the pictures. */
static int peek_press(int px, int py, int pressed) {
    int cross, slot = peek_window_at(px, py, &cross);
    if (slot < 0) return 0;
    if ((pressed & MOUSE_MIDDLE) || ((pressed & MOUSE_LEFT) && cross)) {
        send_to(windows[slot].client, MSG_CLOSE, windows[slot].id, 0, 0, 0, NULL);
    } else if (pressed & MOUSE_LEFT) {
        hide_peek();
        raise_window(slot);
    }
    return 1;
}

static void draw_peek(canvas *v, int ox, int oy) {
    int x, y, card, cross, on = peek_window_at(pointer_x, pointer_y, &cross), t = peek_rect(&x, &y, &card);
    if (t < 0) return;
    x += ox;
    y += oy;
    draw_card(v, x, y, card * tasks[t].count, PEEK_H);
    for (int i = 0; i < tasks[t].count; i++, x += card) {
        int slot = tasks[t].windows[i];
        const Window *w = &windows[slot];
        if (slot == on) draw_pick(v, x + 3, y + 3, card - 6, PEEK_H - 6);
        ui_icon(v, x + 10, y + 8, 16, window_icon(w));
        ui_text_fit(v, x + 32, y + 8, card - 42 - (slot == on ? 24 : 0), w->title, UI_SIZE, 0, UI_DARK);
        if (slot == on) {
            if (cross) ui_box(v, x + card - 28, y + 6, 20, 20, 3, 0xD9685C, 0xC04A3E);
            ui_text(v, x + card - 23, y + 7, "\xC3\x97", 16, 0, cross ? 0xFFFFFF : UI_GREY);
        }
        draw_small(v, w, x + 10, y + 32, card - 20, PEEK_H - 42);
    }
}

/* A click on a program's button, or Super with its number: start it, show or
   minimize its one window, or choose among several. */
static void task_use(int task, int by_key) {
    if (task < 0 || task >= task_count) return;
    const Task *t = &tasks[task];
    if (!t->count) {
        launch(t->program);
    } else if (t->count == 1) {
        int slot = t->windows[0];
        if (slot == focused && !windows[slot].minimized) minimize(slot);
        else raise_window(slot);
    } else if (by_key) { /* the next one round: the one longest behind */
        for (int i = 0; i < window_count; i++)
            for (int k = 0; k < t->count; k++)
                if (order[i] == t->windows[k]) {
                    raise_window(order[i]);
                    return;
                }
    } else {
        show_peek(t->program);
    }
}

/* ---------------------------------------------------------------- Alt+Tab */

/* While Alt is held, a picture of each window, the most recently used
   first, with one picked; letting Alt go brings that one forward. */
static int switching, switch_count, switch_pick;
static int switch_list[MAX_WINDOWS];

#define CARD_W 212
#define CARD_H 158

static int switch_columns(void) {
    int most = (screen.width - 60) / CARD_W;
    return switch_count < most ? switch_count : most < 1 ? 1 : most;
}

static void switch_rect(int *x, int *y, int *w, int *h) {
    int columns = switch_columns(), rows = (switch_count + columns - 1) / columns;
    *w = columns * CARD_W + 20;
    if (*w < 440) *w = 440;
    *h = rows * CARD_H + 48;
    *x = (screen.width - *w) / 2;
    *y = (work_height() - *h) / 2;
}

static void touch_switcher(void) {
    int x, y, w, h;
    switch_rect(&x, &y, &w, &h);
    touch_card(x, y, w, h);
}

static void switch_key(int key) {
    if (key == KEY_SWITCH || key == KEY_SWITCH_BACK) {
        int back = key == KEY_SWITCH_BACK;
        if (!switching) {
            switch_count = 0;
            for (int i = window_count - 1; i >= 0; i--)
                if (windows[order[i]].desk == desk) switch_list[switch_count++] = order[i];
            if (switch_count == 0) return;
            /* The focused window is first; start on the one after it
               (or, going backwards, on the last). */
            set_menu(0);
            close_popup();
            close_panel();
            hide_peek();
            switching = 1;
            if (back) switch_pick = switch_count - 1;
            else switch_pick = switch_count > 1 && switch_list[0] == focused ? 1 : 0;
        } else if (back) {
            switch_pick = (switch_pick + switch_count - 1) % switch_count;
        } else {
            switch_pick = (switch_pick + 1) % switch_count;
        }
        touch_switcher();
    } else if (key == KEY_SWITCH_DONE && switching) {
        touch_switcher();
        switching = 0;
        int slot = switch_list[switch_pick];
        if (windows[slot].used) raise_window(slot);
    }
}

static void draw_switcher(canvas *v, int ox, int oy) {
    int x, y, w, h, columns = switch_columns();
    switch_rect(&x, &y, &w, &h);
    x += ox;
    y += oy;
    draw_card(v, x, y, w, h);
    int left = x + (w - columns * CARD_W) / 2;
    for (int i = 0; i < switch_count; i++) {
        const Window *win = &windows[switch_list[i]];
        if (!win->used) continue;
        int cx = left + i % columns * CARD_W, cy = y + 10 + i / columns * CARD_H;
        if (i == switch_pick) draw_pick(v, cx + 3, cy + 1, CARD_W - 6, CARD_H - 4);
        ui_icon(v, cx + 10, cy + 6, 20, window_icon(win));
        ui_text_fit(v, cx + 36, cy + 8, CARD_W - 48, win->title, UI_SIZE, 0, win->minimized && i != switch_pick ? UI_GREY : UI_DARK);
        draw_small(v, win, cx + 12, cy + 32, CARD_W - 24, CARD_H - 46);
    }
    text_middle(v, x, w, y + h - 26, "Tab: next   Shift+Tab: back   let go of Alt: choose", UI_GREY);
}
