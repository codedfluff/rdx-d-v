/* desktop/tasks.c - the taskbar's window buttons, the small live pictures
   of windows, and Alt+Tab (part of desktop.c). */

#define START_W 48
#define TASK_W 170
#define TASK_GAP 4

/* A window's icon: its program's, going by its title. */
static int window_icon(const Window *w) {
    static const struct { const char *start; const char *command; } TITLES[] = {
        {"Terminal", "terminal"}, {"Files", "files"}, {"Open a file", "files"}, {"Save as", "files"}, {"Browser", "browser"}, {"Text editor", "notepad"}, {"Paint", "paint"},
        {"Calculator", "calc"}, {"Mines", "mines"}, {"System monitor", "monitor"}, {"Task manager", "monitor"}, {"Control panel", "control"},
        {"Kernel log", "logview"}, {"Log", "logview"}, {"Picture", "imgview"}, {"Image", "imgview"},
    };
    for (int pass = 0; pass < 2; pass++) /* (the start of the title before the rest of it) */
        for (int i = 0; i < (int)(sizeof(TITLES) / sizeof(TITLES[0])); i++)
            if (pass ? strstr(w->title, TITLES[i].start) != NULL : !strncmp(w->title, TITLES[i].start, strlen(TITLES[i].start)))
                return ui_icon_for_command(TITLES[i].command);
    return ICON_PROGRAM;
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
    draw_glass(v, 0, y0, screen.width, TASKBAR_H, ox, oy, 0, 0, 0x60355F92, 0x480A1A2E);
    ui_box(v, ox, y0 + oy, screen.width, 1, 0, 0x40081426, 0x40081426);
    ui_box(v, ox, y0 + 1 + oy, screen.width, 1, 0, 0x90FFFFFF, 0x90FFFFFF);
    ui_box(v, ox, y0 + 2 + oy, screen.width, TASKBAR_H / 2 - 3, 0, 0xC8FFFFFF, 0xECFFFFFF);
    int on_bar = pointer_y >= y0, start, over = on_bar ? taskbar_hit(pointer_x, &start) : (start = 0, -1);
    int orb = TASKBAR_H - 4, bx = 6 + (START_W - orb) / 2 + ox, by = y0 + 2 + oy;
    if (menu_open || start) ui_shadow(v, bx + 8, by + 8, orb - 16, orb - 16, 1, 0);
    ui_icon(v, bx, by, orb, ICON_RDX);
    if (menu_open || start) ui_box(v, bx + 1, by + 1, orb - 2, orb - 2, (orb - 2) / 2, menu_open ? 0xC8FFFFFF : 0xA8FFFFFF, 0xE8FFFFFF);
    int list[MAX_WINDOWS], n = task_list(list), bw = task_width(n);
    for (int i = 0; i < n; i++) {
        const Window *w = &windows[list[i]];
        int x = task_x(i, bw), active = list[i] == focused, lit = list[i] == over;
        if (x + bw > tray_x()) break;
        if (active) draw_glow(v, x + ox, y0 + 3 + oy, bw, TASKBAR_H - 6, 1);
        else if (lit) draw_glow(v, x + ox, y0 + 3 + oy, bw, TASKBAR_H - 6, 0);
        else if (!w->minimized) {
            ui_box(v, x + ox, y0 + 3 + oy, bw, TASKBAR_H - 6, 3, 0xD0FFFFFF, 0xF0FFFFFF);
            ui_frame(v, x + ox, y0 + 3 + oy, bw, TASKBAR_H - 6, 3, 0xB0FFFFFF);
        }
        ui_icon(v, x + 7 + ox, y0 + 8 + oy, 24, window_icon(w));
        if (bw > 60) text_on_glass(v, x + 38 + ox, y0 + (TASKBAR_H - 16) / 2 + oy, bw - 46, w->title, w->minimized ? UI_PALE : UI_LIGHT);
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
    touch_card(x, y, PEEK_W, PEEK_H);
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
    draw_card(v, x, y, PEEK_W, PEEK_H);
    ui_icon(v, x + 10, y + 8, 16, window_icon(&windows[peek]));
    ui_text_fit(v, x + 32, y + 8, PEEK_W - 42, windows[peek].title, UI_SIZE, 0, UI_DARK);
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
