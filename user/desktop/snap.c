/* desktop/snap.c - windows side by side, and more than one desktop (part
   of desktop.c).

   A window dragged against an edge of the screen is offered that half (a
   corner: that quarter; the top: all of it). It gets its own size back
   when it is dragged away. There are four desktops; each window is on one
   of them. */

static void tile_dropped(int slot, int x, int y); /* (tiles.c) */
static void tile_sized(int slot, int left, int right, int edges);

/* The part of the screen a zone covers, frame included. */
static void zone_rect(int zone, int *x, int *y, int *w, int *h) {
    static const unsigned char PARTS[][4] = { /* from and to, in sixths across and halves down */
        [ZONE_NONE] = {0, 0, 0, 0},        [ZONE_LEFT] = {0, 3, 0, 2},          [ZONE_RIGHT] = {3, 6, 0, 2},
        [ZONE_TOP_LEFT] = {0, 3, 0, 1},    [ZONE_TOP_RIGHT] = {3, 6, 0, 1},     [ZONE_BOTTOM_LEFT] = {0, 3, 1, 2},
        [ZONE_BOTTOM_RIGHT] = {3, 6, 1, 2}, [ZONE_FULL] = {0, 6, 0, 2},         [ZONE_THIRD_LEFT] = {0, 2, 0, 2},
        [ZONE_THIRD_MIDDLE] = {2, 4, 0, 2}, [ZONE_THIRD_RIGHT] = {4, 6, 0, 2},  [ZONE_TWO_LEFT] = {0, 4, 0, 2},
        [ZONE_TWO_RIGHT] = {2, 6, 0, 2},
    };
    const unsigned char *p = PARTS[zone];
    *x = screen.width * p[0] / 6;
    *y = work_top() + work_height() * p[2] / 2;
    *w = screen.width * p[1] / 6 - *x;
    *h = work_top() + work_height() * p[3] / 2 - *y;
}

/* Where a window is, of the zones. */
static int zone_of(const Window *w) { return w->maximized ? ZONE_FULL : w->snapped; }

static void put_in_zone(int slot, int zone) {
    Window *w = &windows[slot];
    if (!w->resizable || w->full || zone == zone_of(w)) return;
    if (zone == ZONE_NONE) {
        w->maximized = w->snapped = 0;
        resize_window(slot, w->saved_x, w->saved_y, w->saved_w, w->saved_h);
        return;
    }
    if (zone_of(w) == ZONE_NONE) {
        w->saved_x = w->x;
        w->saved_y = w->y;
        w->saved_w = w->w;
        w->saved_h = w->h;
    }
    w->maximized = zone == ZONE_FULL;
    w->snapped = zone == ZONE_FULL ? ZONE_NONE : zone;
    int x, y, width, height;
    zone_rect(zone, &x, &y, &width, &height);
    resize_window(slot, x + BORDER, y + TITLE_H + BORDER, width - 2 * BORDER, height - TITLE_H - 2 * BORDER);
}

static void toggle_maximize(int slot) { put_in_zone(slot, windows[slot].maximized ? ZONE_NONE : ZONE_FULL); }

/* Super and an arrow: a window moves between the zones. */
static void snap_key(int slot, int key) {
    int now = zone_of(&windows[slot]), to = now;
    int left = now == ZONE_LEFT || now == ZONE_TOP_LEFT || now == ZONE_BOTTOM_LEFT;
    int right = now == ZONE_RIGHT || now == ZONE_TOP_RIGHT || now == ZONE_BOTTOM_RIGHT;
    if (key == KEY_LEFT) {
        to = now == ZONE_RIGHT ? ZONE_NONE : now == ZONE_TOP_RIGHT ? ZONE_TOP_LEFT : now == ZONE_BOTTOM_RIGHT ? ZONE_BOTTOM_LEFT : left ? now : ZONE_LEFT;
    } else if (key == KEY_RIGHT) {
        to = now == ZONE_LEFT ? ZONE_NONE : now == ZONE_TOP_LEFT ? ZONE_TOP_RIGHT : now == ZONE_BOTTOM_LEFT ? ZONE_BOTTOM_RIGHT : right ? now : ZONE_RIGHT;
    } else if (key == KEY_UP) {
        to = now == ZONE_LEFT ? ZONE_TOP_LEFT : now == ZONE_RIGHT ? ZONE_TOP_RIGHT : now == ZONE_BOTTOM_LEFT ? ZONE_LEFT : now == ZONE_BOTTOM_RIGHT ? ZONE_RIGHT : ZONE_FULL;
    } else {
        if (now == ZONE_NONE || now == ZONE_BOTTOM_LEFT || now == ZONE_BOTTOM_RIGHT) {
            minimize(slot);
            return;
        }
        to = now == ZONE_LEFT ? ZONE_BOTTOM_LEFT : now == ZONE_RIGHT ? ZONE_BOTTOM_RIGHT : now == ZONE_TOP_LEFT ? ZONE_LEFT : now == ZONE_TOP_RIGHT ? ZONE_RIGHT : ZONE_NONE;
    }
    put_in_zone(slot, to);
}

/* ---- dragging a window by its title bar ---- */

static int drag_from_x, drag_from_y, drag_moved;
static int drag_zone; /* the zone it would go to if it were let go now */

static void touch_zone(int zone) {
    if (zone == ZONE_NONE) return;
    int x, y, w, h;
    zone_rect(zone, &x, &y, &w, &h);
    touched(x, y, w, h);
}

static int zone_at(int x, int y) {
    int corner = work_height() / 5;
    if (x <= 1) return y < work_top() + corner ? ZONE_TOP_LEFT : y > work_bottom() - corner ? ZONE_BOTTOM_LEFT : ZONE_LEFT;
    if (x >= screen.width - 2) return y < work_top() + corner ? ZONE_TOP_RIGHT : y > work_bottom() - corner ? ZONE_BOTTOM_RIGHT : ZONE_RIGHT;
    return y <= 1 ? ZONE_FULL : ZONE_NONE;
}

static void drag_start(int slot, int x, int y) {
    dragging = slot;
    drag_dx = x - windows[slot].x;
    drag_dy = y - windows[slot].y;
    drag_from_x = x;
    drag_from_y = y;
    drag_moved = 0;
    drag_zone = ZONE_NONE;
}

static void drag_event(int x, int y, int released) {
    int slot = dragging;
    Window *w = &windows[slot];
    int far = x - drag_from_x > 5 || drag_from_x - x > 5 || y - drag_from_y > 5 || drag_from_y - y > 5;
    if (!drag_moved && far) {
        drag_moved = 1;
        if (zone_of(w) != ZONE_NONE) { /* pulled out of its zone: its own size again, under the pointer */
            drag_dx = (int)((i64)w->saved_w * drag_dx / (w->w ? w->w : 1));
            w->maximized = w->snapped = 0;
            if (!w->tiled) resize_window(slot, x - drag_dx, y - drag_dy, w->saved_w, w->saved_h);
        }
    }
    if (drag_moved) {
        touch_window(w);
        w->x = x - drag_dx;
        w->y = y - drag_dy;
        /* Keep the title bar where it can be grabbed again. */
        if (w->y < work_top() + TITLE_H + BORDER) w->y = work_top() + TITLE_H + BORDER;
        if (w->y > work_bottom()) w->y = work_bottom();
        if (w->x + w->w < 60) w->x = 60 - w->w;
        if (w->x > screen.width - 60) w->x = screen.width - 60;
        touch_window(w);
        int zone = w->resizable && !w->tiled ? zone_at(x, y) : ZONE_NONE;
        if (zone != drag_zone) {
            touch_zone(drag_zone);
            drag_zone = zone;
            touch_zone(drag_zone);
        }
    }
    if (released) {
        dragging = -1;
        touch_zone(drag_zone);
        if (w->tiled && drag_moved) tile_dropped(slot, x, y);
        if (drag_zone != ZONE_NONE) {
            /* (back to where the drag began, for when it is restored) */
            put_in_zone(slot, drag_zone);
            offer_beside(drag_zone);
        }
        drag_zone = ZONE_NONE;
    }
}

/* Colour laid over part of a canvas, `alpha` of 255. */
static void tint(canvas *v, int x, int y, int w, int h, unsigned color, int alpha) {
    int x1 = x + w > v->width ? v->width : x + w, y1 = y + h > v->height ? v->height : y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    unsigned a = (unsigned)alpha, rb = (color & 0xFF00FF) * a, g = (color & 0x00FF00) * a;
    for (int j = y; j < y1; j++) {
        unsigned *p = v->pixels + (size_t)j * (size_t)v->stride;
        for (int i = x; i < x1; i++) {
            unsigned c = p[i];
            p[i] = (((c & 0xFF00FF) * (255 - a) + rb) >> 8 & 0xFF00FF) | (((c & 0x00FF00) * (255 - a) + g) >> 8 & 0x00FF00);
        }
    }
}

static void draw_zone(canvas *v, int ox, int oy) {
    if (dragging < 0 || drag_zone == ZONE_NONE) return;
    int x, y, w, h;
    zone_rect(drag_zone, &x, &y, &w, &h);
    tint(v, x + 6 + ox, y + 6 + oy, w - 12, h - 12, 0x7FA6F0, 90);
    draw_rect(v, x + 6 + ox, y + 6 + oy, w - 12, h - 12, 0xB9CDF7);
}

/* ---- resizing by any edge ---- */

#define EDGE_LEFT 1
#define EDGE_RIGHT 2
#define EDGE_TOP 4
#define EDGE_BOTTOM 8
#define EDGE_REACH 6 /* how far outside the frame still counts as the edge */

static int size_edges, size_x, size_y;

/* The window whose edge is at a point (and which edges), or -1. */
static int edge_at(int px, int py, int *edges) {
    *edges = 0;
    if (on_bar(py)) return -1;
    for (int i = window_count - 1; i >= 0; i--) {
        const Window *w = &windows[order[i]];
        if (!shown(w)) continue;
        int x, y, width, height;
        outer_rect(w, &x, &y, &width, &height);
        if (inside(px, py, x, y, width, height)) {
            if (!on_grip(w, px, py)) return -1;
            *edges = EDGE_RIGHT | EDGE_BOTTOM;
            return order[i];
        }
        if (!w->resizable || w->maximized || !inside(px, py, x - EDGE_REACH, y - EDGE_REACH, width + 2 * EDGE_REACH, height + 2 * EDGE_REACH)) continue;
        int near = 16; /* (this close to a corner, both edges move) */
        if (px < x + near && (px < x || py < y || py >= y + height)) *edges |= EDGE_LEFT;
        if (px >= x + width - near && (px >= x + width || py < y || py >= y + height)) *edges |= EDGE_RIGHT;
        if (py < y + near && (py < y || px < x || px >= x + width)) *edges |= EDGE_TOP;
        if (py >= y + height - near && (py >= y + height || px < x || px >= x + width)) *edges |= EDGE_BOTTOM;
        return order[i];
    }
    return -1;
}

static void size_start(int slot, int edges) {
    sizing = slot;
    size_edges = edges;
    size_x = windows[slot].x;
    size_y = windows[slot].y;
    size_w = windows[slot].w;
    size_h = windows[slot].h;
}

static void touch_outline(void) { touched(size_x - BORDER, size_y - TITLE_H - BORDER, size_w + 2 * BORDER, size_h + TITLE_H + 2 * BORDER); }

static void size_event(int x, int y, int released) {
    Window *w = &windows[sizing];
    touch_outline();
    if (size_edges & EDGE_RIGHT) size_w = clamp_w(x - w->x);
    if (size_edges & EDGE_BOTTOM) size_h = clamp_h((y < work_bottom() ? y : work_bottom() - BORDER) - w->y);
    if (size_edges & EDGE_LEFT) {
        size_w = clamp_w(w->x + w->w - x);
        size_x = w->x + w->w - size_w;
    }
    if (size_edges & EDGE_TOP) {
        int top = y < work_top() + BORDER ? work_top() + BORDER : y;
        size_h = clamp_h(w->y + w->h - top - TITLE_H);
        size_y = w->y + w->h - size_h;
    }
    touch_outline();
    if (released) {
        int slot = sizing;
        sizing = -1;
        w->snapped = ZONE_NONE;
        if (w->tiled) tile_sized(slot, size_x, size_x + size_w, size_edges);
        else resize_window(slot, size_x, size_y, size_w, size_h);
    }
}

static void draw_outline(canvas *v, int ox, int oy) {
    if (sizing < 0) return;
    int x = size_x - BORDER + ox, y = size_y - TITLE_H - BORDER + oy, w = size_w + 2 * BORDER, h = size_h + TITLE_H + 2 * BORDER;
    for (int i = 0; i < 2; i++) draw_rect(v, x + i, y + i, w - 2 * i, h - 2 * i, 0xFFFFFF);
}

/* ---- the desktops ---- */

static void show_desk(int which) {
    close_popup();
    hide_peek();
    if (which < 0 || which >= DESKS || which == desk) return;
    dragging = sizing = mouse_target = -1;
    if (focused >= 0) set_focus(-1);
    desk = which;
    if (backgrounds_differ()) make_wallpaper();
    if (top_visible() >= 0) set_focus(top_visible());
    touched(0, 0, screen.width, screen.height);
}

static void move_to_desk(int slot, int which) {
    if (which < 0 || which >= DESKS || which == windows[slot].desk) return;
    windows[slot].desk = which;
    if (focused == slot) {
        set_focus(-1);
        if (top_visible() >= 0) set_focus(top_visible());
    }
    touched(0, 0, screen.width, screen.height);
}

/* Everything out of the way, and (the second time) back. */
static int put_away[MAX_WINDOWS], put_away_count;

static void show_desktop(void) {
    if (top_visible() >= 0) {
        put_away_count = 0;
        for (int i = 0; i < window_count; i++)
            if (shown(&windows[order[i]])) put_away[put_away_count++] = order[i];
        for (int i = 0; i < put_away_count; i++) minimize(put_away[i]);
        return;
    }
    for (int i = 0; i < put_away_count; i++)
        if (windows[put_away[i]].used && windows[put_away[i]].minimized && windows[put_away[i]].desk == desk) raise_window(put_away[i]);
    put_away_count = 0;
}
