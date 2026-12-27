/* desktop/layouts.c - windows laid out side by side (part of desktop.c).

   Resting on a window's maximise button (or Super+Z) shows the ways the
   screen can be shared; a click on a part puts the window there. Then each
   part that is still free offers the other windows, to fill it with one
   click. The same offer comes after a window is dragged to an edge. */

static const struct { int count, zones[4]; } LAYOUTS[] = {
    {2, {ZONE_LEFT, ZONE_RIGHT}},
    {2, {ZONE_TWO_LEFT, ZONE_THIRD_RIGHT}},
    {2, {ZONE_THIRD_LEFT, ZONE_TWO_RIGHT}},
    {3, {ZONE_THIRD_LEFT, ZONE_THIRD_MIDDLE, ZONE_THIRD_RIGHT}},
    {4, {ZONE_TOP_LEFT, ZONE_TOP_RIGHT, ZONE_BOTTOM_LEFT, ZONE_BOTTOM_RIGHT}},
    {1, {ZONE_FULL}},
};
#define LAYOUT_COUNT (int)(sizeof(LAYOUTS) / sizeof(LAYOUTS[0]))
#define LAY_W 88 /* one of them, drawn small */
#define LAY_H 56
#define LAY_GAP 10
#define LAYS_W (3 * (LAY_W + LAY_GAP) + LAY_GAP)
#define LAYS_H (2 * (LAY_H + LAY_GAP) + LAY_GAP)

static int lay_slot = -1, lay_x, lay_y; /* the window being placed (-1: not shown), and where the card is */
static int lay_on = -1;                 /* 10 * layout + part under the pointer */

static void touch_layouts(void) { touch_card(lay_x, lay_y, LAYS_W, LAYS_H); }

static void close_layouts(void) {
    if (lay_slot < 0) return;
    touch_layouts();
    lay_slot = lay_on = -1;
}

static void open_layouts(int slot) {
    const Window *w = &windows[slot];
    int x, y, bw, bh;
    if (!w->resizable || !title_button(w, 1, &x, &y, &bw, &bh)) return;
    close_layouts();
    hide_tip();
    lay_slot = slot;
    lay_on = -1;
    lay_x = x + bw / 2 - LAYS_W / 2;
    lay_y = y + bh + 6;
    if (lay_x + LAYS_W > screen.width - 6) lay_x = screen.width - 6 - LAYS_W;
    if (lay_x < 6) lay_x = 6;
    if (lay_y + LAYS_H > work_bottom() - 6) lay_y = work_bottom() - 6 - LAYS_H;
    touch_layouts();
}

/* Where part `k` of layout `i` is drawn on the card. */
static void lay_part(int i, int k, int *x, int *y, int *w, int *h) {
    zone_rect(LAYOUTS[i].zones[k], x, y, w, h);
    *y -= work_top();
    int right = (*x + *w) * LAY_W / screen.width, low = (*y + *h) * LAY_H / work_height();
    *x = *x * LAY_W / screen.width;
    *y = *y * LAY_H / work_height();
    *w = right - *x - 2;
    *h = low - *y - 2;
    *x += lay_x + LAY_GAP + i % 3 * (LAY_W + LAY_GAP) + 1;
    *y += lay_y + LAY_GAP + i / 3 * (LAY_H + LAY_GAP) + 1;
}

static void draw_layouts(canvas *v, int ox, int oy) {
    if (lay_slot < 0) return;
    draw_card(v, lay_x + ox, lay_y + oy, LAYS_W, LAYS_H);
    for (int i = 0; i < LAYOUT_COUNT; i++)
        for (int k = 0; k < LAYOUTS[i].count; k++) {
            int x, y, w, h, on = lay_on == 10 * i + k;
            lay_part(i, k, &x, &y, &w, &h);
            if (on) ui_box(v, x + ox, y + oy, w, h, 3, ui_accent(0x6DB4EE), ui_accent(0x2C78C4));
            else ui_surface(v, x + ox, y + oy, w, h, 3, 0xEDF2F8, 0xD3DEEA);
            ui_edge(v, x + ox, y + oy, w, h, 3, on ? 0x2C628B : 0x9FB2C8);
        }
}

/* ---- what goes beside it ---- */

static int offer_layout = -1, offer_zone; /* the layout being filled (-1: nothing is offered), and the part */
static int offer_list[MAX_WINDOWS], offer_count, offer_on = -1;
#define OFFER_ROW 44
#define OFFER_W 320

static void touch_offer(void) {
    int x, y, w, h;
    zone_rect(offer_zone, &x, &y, &w, &h);
    touched(x, y, w, h);
}

static void close_offer(void) {
    if (offer_layout < 0) return;
    touch_offer();
    offer_layout = offer_on = -1;
}

/* Offer windows for the next part of the layout that nothing is in. */
static void offer_next(void) {
    int layout = offer_layout;
    close_offer();
    if (layout < 0) return;
    int zone = ZONE_NONE;
    offer_count = 0;
    for (int k = 0; k < LAYOUTS[layout].count && !zone; k++) {
        zone = LAYOUTS[layout].zones[k];
        for (int i = 0; i < window_count; i++)
            if (shown(&windows[order[i]]) && zone_of(&windows[order[i]]) == zone) zone = ZONE_NONE;
    }
    if (!zone) return;
    for (int i = window_count - 1; i >= 0; i--) { /* (those in front first) */
        const Window *w = &windows[order[i]];
        int placed = 0;
        for (int k = 0; k < LAYOUTS[layout].count; k++) placed |= !w->minimized && zone_of(w) == LAYOUTS[layout].zones[k];
        if (w->desk == desk && w->resizable && !placed) offer_list[offer_count++] = order[i];
    }
    if (!offer_count) return;
    offer_layout = layout;
    offer_zone = zone;
    touch_offer();
}

/* A window was put into a zone by hand: is there a layout to fill? */
static void offer_beside(int zone) {
    close_offer();
    offer_layout = -1;
    for (int i = 0; i < LAYOUT_COUNT && offer_layout < 0; i++)
        for (int k = 0; k < LAYOUTS[i].count; k++)
            if (LAYOUTS[i].count > 1 && LAYOUTS[i].zones[k] == zone) offer_layout = i;
    offer_zone = zone;
    offer_next();
}

static int offer_rows(int *x, int *y, int *w) {
    int zx, zy, zw, zh;
    zone_rect(offer_zone, &zx, &zy, &zw, &zh);
    int rows = (zh - 80) / OFFER_ROW;
    if (rows > offer_count) rows = offer_count;
    *w = zw - 40 < OFFER_W ? zw - 40 : OFFER_W;
    *x = zx + (zw - *w) / 2;
    *y = zy + (zh - rows * OFFER_ROW) / 2 + 12;
    return rows;
}

static void draw_offer(canvas *v, int ox, int oy) {
    if (offer_layout < 0) return;
    int x, y, w, h;
    zone_rect(offer_zone, &x, &y, &w, &h);
    draw_glass(v, x + 6, y + 6, w - 12, h - 12, ox, oy, 7, ROUND_TOP | ROUND_BOTTOM, 0x40264A74, 0x380A1B30);
    ui_frame(v, x + 6 + ox, y + 6 + oy, w - 12, h - 12, 7, gloss(0x90FFFFFF));
    int rows = offer_rows(&x, &y, &w);
    text_on_glass(v, x + 4 + ox, y - 26 + oy, w, "What goes here?", UI_LIGHT);
    for (int i = 0; i < rows; i++) {
        const Window *it = &windows[offer_list[i]];
        int ry = y + i * OFFER_ROW;
        ui_surface(v, x + ox, ry + oy, w, OFFER_ROW - 6, 4, i == offer_on ? 0xEAF6FD : 0xF7F9FB, i == offer_on ? 0xB6DDF7 : 0xDDE4EC);
        ui_edge(v, x + ox, ry + oy, w, OFFER_ROW - 6, 4, i == offer_on ? 0x3C7FB1 : 0x8D9DB2);
        ui_icon(v, x + 9 + ox, ry + 7 + oy, 24, ui_icon_for_command(window_program(it)));
        ui_text_fit(v, x + 42 + ox, ry + 11 + oy, w - 52, it->title, UI_SIZE, 0, UI_DARK);
    }
}

/* ---- the mouse ---- */

/* Returns 1 if it was for one of the two. */
static int layouts_mouse(int x, int y, int pressed) {
    if (lay_slot >= 0 && !windows[lay_slot].used) close_layouts();
    if (lay_slot >= 0) {
        int on = -1, bx, by, bw, bh;
        for (int i = 0; i < LAYOUT_COUNT; i++)
            for (int k = 0; k < LAYOUTS[i].count; k++) {
                lay_part(i, k, &bx, &by, &bw, &bh);
                if (inside(x, y, bx - 1, by - 1, bw + 2, bh + 2)) on = 10 * i + k;
            }
        if (on != lay_on) {
            lay_on = on;
            touch_layouts();
        }
        if ((pressed & MOUSE_LEFT) && on >= 0) {
            int slot = lay_slot;
            close_layouts();
            raise_window(slot);
            put_in_zone(slot, LAYOUTS[on / 10].zones[on % 10]);
            offer_layout = on / 10;
            offer_zone = LAYOUTS[on / 10].zones[on % 10];
            offer_next();
            return 1;
        }
        if (inside(x, y, lay_x, lay_y, LAYS_W, LAYS_H)) return 1;
        if (pressed || !inside(x, y, lay_x - 30, lay_y - 40, LAYS_W + 60, LAYS_H + 70)) close_layouts();
        return 0;
    }
    if (offer_layout < 0) return 0;
    int zx, zy, zw, zh, rx, ry, rw, rows = offer_rows(&rx, &ry, &rw), on = -1;
    zone_rect(offer_zone, &zx, &zy, &zw, &zh);
    if (inside(x, y, rx, ry, rw, rows * OFFER_ROW)) on = (y - ry) / OFFER_ROW;
    if (on != offer_on) {
        offer_on = on;
        touch_offer();
    }
    if (pressed && on >= 0 && windows[offer_list[on]].used) {
        int slot = offer_list[on], zone = offer_zone;
        raise_window(slot);
        put_in_zone(slot, zone);
        offer_next();
        return 1;
    }
    if (pressed) {
        close_offer();
        return inside(x, y, zx, zy, zw, zh);
    }
    return inside(x, y, zx, zy, zw, zh);
}

/* A window went away. */
static void layouts_forget(int slot) {
    if (lay_slot == slot) close_layouts();
    for (int i = 0; offer_layout >= 0 && i < offer_count; i++)
        if (offer_list[i] == slot) close_offer();
}
