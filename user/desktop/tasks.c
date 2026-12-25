/* desktop/tasks.c - the taskbar's window buttons, the small live pictures
   of windows, and Alt+Tab (part of desktop.c). */

#define START_W 64
#define TASK_W 170
#define TASK_GAP 4

/* A window's letter and colour: its program's, going by its title. */
static void window_look(const Window *w, char *letter, unsigned *color) {
    static const struct { const char *start; const char *command; } TITLES[] = {
        {"Terminal", "terminal"}, {"Files", "files"}, {"Browser", "browser"}, {"Text editor", "notepad"}, {"Paint", "paint"},
        {"Calculator", "calc"}, {"Mines", "mines"}, {"System monitor", "monitor"}, {"Task manager", "monitor"}, {"Control panel", "control"},
    };
    for (int i = 0; i < (int)(sizeof(TITLES) / sizeof(TITLES[0])); i++) {
        if (strncmp(w->title, TITLES[i].start, strlen(TITLES[i].start)) && !strstr(w->title, TITLES[i].start)) continue;
        for (int k = 0; k < APP_COUNT; k++) {
            if (strcmp(APPS[k].command, TITLES[i].command)) continue;
            *letter = APPS[k].letter;
            *color = APPS[k].color;
            return;
        }
    }
    *letter = w->title[0] ? (char)toupper((unsigned char)w->title[0]) : '?';
    *color = 0x4F7A8C;
}

/* This desktop's windows, in the order they were opened (so the buttons
   stay where they are when windows come to the front). */
static int task_list(int *list) {
    int n = 0;
    for (int i = 0; i < window_count; i++) {
        if (windows[order[i]].desk != desk) continue;
        int at = n++;
        while (at > 0 && windows[list[at - 1]].id > windows[order[i]].id) {
            list[at] = list[at - 1];
            at--;
        }
        list[at] = order[i];
    }
    return n;
}

static int task_width(int count) {
    int room = tray_x() - (6 + START_W + 12), w = count ? room / count - TASK_GAP : TASK_W;
    return w > TASK_W ? TASK_W : w < 30 ? 30 : w;
}

static int task_x(int i, int width) { return 6 + START_W + 12 + i * (width + TASK_GAP); }

/* The window whose taskbar button is at x, or -1; *start: the start button. */
static int taskbar_hit(int px, int *start) {
    *start = px < 6 + START_W;
    if (px >= tray_x()) return -1;
    int list[MAX_WINDOWS], n = task_list(list), w = task_width(n);
    for (int i = 0; i < n; i++)
        if (px >= task_x(i, w) && px < task_x(i, w) + w) return list[i];
    return -1;
}

static void draw_taskbar(canvas *v, int ox, int oy) {
    int y0 = work_height();
    fill_rect(v, ox, y0 + oy, screen.width, TASKBAR_H, COLOR_TASKBAR);
    fill_rect(v, ox, y0 + oy, screen.width, 1, 0x2E3445);
    int on_bar = pointer_y >= y0, start, over = on_bar ? taskbar_hit(pointer_x, &start) : (start = 0, -1);
    fill_rect(v, 6 + ox, y0 + 4 + oy, START_W, TASKBAR_H - 8, menu_open ? COLOR_BUTTON_ACTIVE : start ? COLOR_BUTTON_HOVER : 0x2D3A5C);
    draw_text(v, 6 + (START_W - 3 * CHAR_WIDTH) / 2 + ox, y0 + (TASKBAR_H - CHAR_HEIGHT) / 2 + oy, "RDX", COLOR_TEXT);
    int list[MAX_WINDOWS], n = task_list(list), bw = task_width(n);
    for (int i = 0; i < n; i++) {
        const Window *w = &windows[list[i]];
        int x = task_x(i, bw);
        if (x + bw > tray_x()) break;
        int active = list[i] == focused;
        fill_rect(v, x + ox, y0 + 4 + oy, bw, TASKBAR_H - 8, active ? 0x33415F : list[i] == over ? COLOR_BUTTON_HOVER : w->minimized ? 0x1A1E29 : COLOR_BUTTON);
        if (!w->minimized) fill_rect(v, x + (active ? 0 : bw / 3) + ox, y0 + TASKBAR_H - 6 + oy, active ? bw : bw / 3, 2, active ? 0x7FA6F0 : 0x5E6F94);
        char letter;
        unsigned color;
        window_look(w, &letter, &color);
        draw_tile(v, x + 5 + ox, y0 + 8 + oy, 20, color, letter);
        char label[24];
        int room = (bw - 36) / CHAR_WIDTH, k = 0;
        for (; w->title[k] && k < room && k < 23; k++) label[k] = w->title[k];
        label[k] = 0;
        draw_text(v, x + 31 + ox, y0 + (TASKBAR_H - CHAR_HEIGHT) / 2 + oy, label, w->minimized ? COLOR_DIM : COLOR_TEXT);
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
    draw_rect(v, x - 1, y - 1, tw + 2, th + 2, 0x3A4257);
}

/* ---- the picture over a taskbar button the pointer rests on ---- */

#define PEEK_W 236
#define PEEK_H 176
#define PEEK_AFTER 350 /* ms */

static int peek = -1;       /* the window shown */
static int peek_next = -1;  /* the one the pointer is on */
static u64 peek_at;

static void peek_rect(int slot, int *x, int *y) {
    int list[MAX_WINDOWS], n = task_list(list), w = task_width(n), i = 0;
    while (i < n && list[i] != slot) i++;
    *x = task_x(i, w) + w / 2 - PEEK_W / 2;
    if (*x < 6) *x = 6;
    if (*x > screen.width - PEEK_W - 6) *x = screen.width - PEEK_W - 6;
    *y = work_height() - PEEK_H - 6;
}

static void touch_peek(void) {
    if (peek < 0) return;
    int x, y;
    peek_rect(peek, &x, &y);
    touched(x, y, PEEK_W + 4, PEEK_H + 4);
}

static void hide_peek(void) {
    touch_peek();
    peek = peek_next = -1;
}

static void peek_hover(int px, int py) {
    int start, slot = py >= work_height() && !menu_open && !popup_open && !panel ? taskbar_hit(px, &start) : -1;
    if (slot == peek_next) return;
    int was = peek >= 0;
    hide_peek();
    peek_next = slot;
    peek_at = uptime_ms() + (was ? 0 : PEEK_AFTER);
}

static void peek_tick(void) {
    if (peek_next < 0 || peek == peek_next || uptime_ms() < peek_at || !windows[peek_next].used) return;
    peek = peek_next;
    touch_peek();
}

static void draw_peek(canvas *v, int ox, int oy) {
    if (peek < 0 || !windows[peek].used) return;
    int x, y;
    peek_rect(peek, &x, &y);
    x += ox;
    y += oy;
    tint(v, x + 4, y + 4, PEEK_W, PEEK_H, 0, 110);
    fill_rect(v, x, y, PEEK_W, PEEK_H, 0x0E1118);
    fill_rect(v, x + 1, y + 1, PEEK_W - 2, PEEK_H - 2, COLOR_MENU);
    char title[28];
    snprintf(title, sizeof(title), "%s", windows[peek].title);
    draw_text(v, x + 10, y + 8, title, COLOR_TEXT);
    draw_small(v, &windows[peek], x + 10, y + 32, PEEK_W - 20, PEEK_H - 42);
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
    touched(x, y, w + 6, h + 6);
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
    tint(v, x + 5, y + 5, w, h, 0, 110);
    fill_rect(v, x, y, w, h, 0x0E1118);
    fill_rect(v, x + 1, y + 1, w - 2, h - 2, COLOR_MENU);
    int left = x + (w - columns * CARD_W) / 2;
    for (int i = 0; i < switch_count; i++) {
        const Window *win = &windows[switch_list[i]];
        if (!win->used) continue;
        int cx = left + i % columns * CARD_W, cy = y + 10 + i / columns * CARD_H;
        if (i == switch_pick) fill_rect(v, cx + 3, cy + 1, CARD_W - 6, CARD_H - 4, COLOR_MENU_HOVER);
        char letter, label[24];
        unsigned color;
        window_look(win, &letter, &color);
        draw_tile(v, cx + 10, cy + 7, 18, color, letter);
        snprintf(label, sizeof(label), "%s", win->title);
        draw_text(v, cx + 34, cy + 8, label, win->minimized && i != switch_pick ? COLOR_DIM : COLOR_TEXT);
        draw_small(v, win, cx + 12, cy + 32, CARD_W - 24, CARD_H - 46);
    }
    draw_text(v, x + (w - 51 * CHAR_WIDTH) / 2, y + h - 26, "Tab: next   Shift+Tab: back   let go of Alt: choose", COLOR_DIM);
}
