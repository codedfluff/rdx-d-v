/* desktop/overview.c - every window of the desktop side by side, and the
   four desktops above them (part of desktop.c). Super+Tab opens it. A
   click goes to a window or a desktop, dragging a window onto a desktop
   moves it there, the cross closes it. */

#define OV_DESK_W 176
#define OV_DESK_H 110
#define OV_DESK_Y (24 + work_top())
#define OV_TOP (170 + work_top())

static int overview, ov_count, ov_pick, ov_press = -1, ov_dragging, ov_from_x, ov_from_y;
static int ov_list[MAX_WINDOWS]; /* the windows' slots */

static void touch_overview(void) { touched(0, 0, screen.width, screen.height); }

static void ov_build(void) {
    ov_count = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && windows[i].desk == desk) ov_list[ov_count++] = i;
    if (ov_pick >= ov_count) ov_pick = ov_count ? ov_count - 1 : 0;
}

static int ov_columns(void) {
    int columns = 1;
    while (columns * columns < ov_count) columns++;
    return columns;
}

static void ov_cell(int i, int *x, int *y, int *w, int *h) {
    int columns = ov_columns(), rows = (ov_count + columns - 1) / columns, room = screen.width - 80;
    int in_row = i / columns == rows - 1 ? ov_count - (rows - 1) * columns : columns;
    *w = room / (columns < 2 ? 2 : columns);
    *h = (low_end() - OV_TOP - 16) / rows;
    *x = (screen.width - in_row * *w) / 2 + i % columns * *w;
    *y = OV_TOP + i / columns * *h;
}

static int ov_desk_x(int i) { return (screen.width - DESKS * (OV_DESK_W + 16) + 16) / 2 + i * (OV_DESK_W + 16); }

static int ov_desk_at(int x, int y) {
    for (int i = 0; i < DESKS; i++)
        if (inside(x, y, ov_desk_x(i), OV_DESK_Y, OV_DESK_W, OV_DESK_H)) return i;
    return -1;
}

static int ov_window_at(int px, int py) {
    int x, y, w, h;
    for (int i = 0; i < ov_count; i++) {
        ov_cell(i, &x, &y, &w, &h);
        if (inside(px, py, x + 6, y + 4, w - 12, h - 8)) return i;
    }
    return -1;
}

static int ov_on_cross(int i, int px, int py) {
    int x, y, w, h;
    ov_cell(i, &x, &y, &w, &h);
    return inside(px, py, x + w - 38, y + 8, 26, 24);
}

static void set_overview(int open) {
    if (open) {
        set_menu(0);
        close_popup();
        close_panel();
        hide_peek();
        ov_pick = 0;
        ov_build();
        for (int i = 0; i < ov_count; i++)
            if (ov_list[i] == focused) ov_pick = i;
    }
    overview = open;
    ov_press = -1;
    ov_dragging = 0;
    touch_overview();
}

static void ov_mouse(int x, int y, int pressed, int released) {
    ov_build();
    int at = ov_window_at(x, y);
    if (ov_press < 0 && at >= 0 && at != ov_pick) {
        ov_pick = at;
        touch_overview();
    }
    if (pressed & MOUSE_LEFT) {
        if (at >= 0 && ov_on_cross(at, x, y)) {
            const Window *w = &windows[ov_list[at]];
            send_to(w->client, MSG_CLOSE, w->id, 0, 0, 0, NULL);
        } else if (at >= 0) {
            ov_press = ov_list[at];
            ov_from_x = x;
            ov_from_y = y;
        } else if (ov_desk_at(x, y) >= 0) {
            show_desk(ov_desk_at(x, y));
            ov_build();
            touch_overview();
        } else {
            set_overview(0);
        }
        return;
    }
    if (ov_press < 0) return;
    if (x - ov_from_x > 6 || ov_from_x - x > 6 || y - ov_from_y > 6 || ov_from_y - y > 6) ov_dragging = 1;
    if (ov_dragging) touch_overview();
    if (!(released & MOUSE_LEFT)) return;
    int slot = ov_press, to = ov_desk_at(x, y);
    ov_press = -1;
    if (!windows[slot].used) ov_dragging = 0;
    else if (ov_dragging) {
        ov_dragging = 0;
        if (to >= 0) move_to_desk(slot, to);
    } else {
        set_overview(0);
        raise_window(slot);
    }
}

static void ov_key(int key) {
    ov_build();
    int columns = ov_columns(), to = ov_pick;
    if (key == KEY_LEFT) to--;
    if (key == KEY_RIGHT || key == '\t') to++;
    if (key == KEY_UP) to -= columns;
    if (key == KEY_DOWN) to += columns;
    if (key == '\t' && to >= ov_count) to = 0;
    if (to >= 0 && to < ov_count) ov_pick = to;
    if (key == KEY_DELETE && ov_count) send_to(windows[ov_list[ov_pick]].client, MSG_CLOSE, windows[ov_list[ov_pick]].id, 0, 0, 0, NULL);
    if (key == '\n' || key == '\r' || key == KEY_ESCAPE) {
        set_overview(0);
        if (key != KEY_ESCAPE && ov_count) raise_window(ov_list[ov_pick]);
    }
    touch_overview();
}

static void draw_overview(canvas *v, int ox, int oy) {
    ov_build();
    if (glass.pixels) blit(v, 0, 0, &glass, -ox, -oy, v->width, v->height);
    tint(v, 0, 0, v->width, v->height, 0x061222, 110);
    int over = ov_desk_at(pointer_x, pointer_y);
    for (int i = 0; i < DESKS; i++) { /* the desktops, small, with their windows as panes */
        int x = ov_desk_x(i) + ox, y = OV_DESK_Y + oy;
        char name[16];
        snprintf(name, sizeof(name), "Desktop %d", i + 1);
        ui_box(v, x, y, OV_DESK_W, OV_DESK_H, 5, i == desk ? 0x605AA6E8 : 0xB0FFFFFF, i == desk ? 0x802C78C4 : 0xD0FFFFFF);
        ui_frame(v, x, y, OV_DESK_W, OV_DESK_H, 5, i == over ? 0xFFFFFF : 0x80FFFFFF);
        for (int k = 0; k < window_count; k++) {
            const Window *w = &windows[order[k]];
            if (!w->used || w->desk != i || w->minimized) continue;
            int px = ox, py = oy;
            canvas part = part_of(v, ov_desk_x(i) + 1, OV_DESK_Y + 1, OV_DESK_W - 2, OV_DESK_H - 2, &px, &py);
            int wx = ov_desk_x(i) + px + w->x * OV_DESK_W / screen.width, wy = OV_DESK_Y + py + w->y * OV_DESK_H / screen.height;
            int ww = w->w * OV_DESK_W / screen.width, wh = w->h * OV_DESK_H / screen.height;
            ui_box(&part, wx, wy, ww, wh, 2, 0xF6F9FC, 0xD5E0EC);
            ui_frame(&part, wx, wy, ww, wh, 2, 0x4F6B8C);
        }
        text_middle(v, x, OV_DESK_W, y + OV_DESK_H + 6, name, 0xFFFFFF);
    }
    if (!ov_count) draw_centered(v, screen.height / 2, "No windows on this desktop", 18, 0xE3ECF7, ox, oy);
    for (int i = 0; i < ov_count; i++) {
        int x, y, w, h;
        const Window *win = &windows[ov_list[i]];
        if (ov_dragging && ov_list[i] == ov_press) continue;
        ov_cell(i, &x, &y, &w, &h);
        x += ox;
        y += oy;
        if (i == ov_pick) {
            ui_box(v, x + 6, y + 4, w - 12, h - 8, 7, 0x98A8D4FF, 0xB878B4F0);
            ui_frame(v, x + 6, y + 4, w - 12, h - 8, 7, 0x60FFFFFF);
            int red = ov_on_cross(i, pointer_x, pointer_y);
            ui_box(v, x + w - 38, y + 8, 26, 24, 4, red ? 0xE4705F : 0x90FFFFFF, red ? 0xB93222 : 0xB0FFFFFF);
            draw_button_glyph(v, x + w - 35, y + 10, 20, 0, 0xFFFFFF);
        }
        ui_icon(v, x + 16, y + 11, 20, window_icon(win));
        ui_text_fit(v, x + 44, y + 13, w - 90, win->title, UI_SIZE, 0, 0xFFFFFF);
        draw_small(v, win, x + 18, y + 40, w - 36, h - 58);
    }
    if (ov_dragging && ov_press >= 0 && windows[ov_press].used) draw_small(v, &windows[ov_press], pointer_x - 90 + ox, pointer_y - 60 + oy, 180, 120);
}
