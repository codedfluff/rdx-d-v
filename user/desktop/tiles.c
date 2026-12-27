/* desktop/tiles.c - windows that share the desktop by themselves (part of
   desktop.c), chosen for each desktop (Super+Y; setting tiling=, a bit for
   each).

   The first window has the left part, the others share the rest, split
   along its longer side again and again. Nothing tells this file that a
   window came or went: tiles_tick looks at what there is each time, and
   lays it out if that is not what it laid out last. Windows that cannot be
   resized, and those taken out (Super+G), float above. */

#define TILE_GAP 3
static int tiling;                                   /* a bit for each desktop */
static int tile_share[DESKS] = {500, 500, 500, 500}; /* what the first one has, of 1000 */
static int tile_ranks;
static u64 tile_laid; /* what was laid out last, as one number */

static int tiling_here(void) { return tiling >> desk & 1; }
static int is_tile(const Window *w) { return tiling_here() && shown(w) && w->resizable && !w->floats && !w->full; }

/* The tiles of this desktop, the first first. */
static int tiles_list(int out[MAX_WINDOWS]) {
    int n = 0;
    for (int i = 0; i < window_count; i++) {
        Window *w = &windows[order[i]];
        if (!is_tile(w)) continue;
        if (!w->tile) w->tile = ++tile_ranks;
        int k = n++;
        for (; k > 0 && windows[out[k - 1]].tile > w->tile; k--) out[k] = out[k - 1];
        out[k] = order[i];
    }
    return n;
}

static void tile_put(int slot, int x, int y, int w, int h) {
    Window *t = &windows[slot];
    if (!t->tiled) {
        if (zone_of(t) == ZONE_NONE) t->own[0] = t->x, t->own[1] = t->y, t->own[2] = t->w, t->own[3] = t->h;
        else t->own[0] = t->saved_x, t->own[1] = t->saved_y, t->own[2] = t->saved_w, t->own[3] = t->saved_h;
        t->tiled = 1;
        t->snapped = ZONE_NONE;
    }
    x += TILE_GAP + BORDER, y += TILE_GAP + TITLE_H + BORDER, w -= 2 * (TILE_GAP + BORDER), h -= 2 * (TILE_GAP + BORDER) + TITLE_H;
    if (t->maximized) t->saved_x = x, t->saved_y = y, t->saved_w = w, t->saved_h = h; /* (its place waits for it) */
    else if (t->x != x || t->y != y || t->w != w || t->h != h) resize_window(slot, x, y, w, h);
}

static void tiles_split(const int *slots, int n, int x, int y, int w, int h) {
    if (n == 1) { tile_put(slots[0], x, y, w, h); return; }
    int half = n / 2; /* (the later ones get the smaller places) */
    if (w > h) {
        int a = w * half / n;
        tiles_split(slots, half, x, y, a, h), tiles_split(slots + half, n - half, x + a, y, w - a, h);
    } else {
        int a = h * half / n;
        tiles_split(slots, half, x, y, w, a), tiles_split(slots + half, n - half, x, y + a, w, h - a);
    }
}

static void tile_free(int slot) { /* back to its own size and place */
    Window *w = &windows[slot];
    if (!w->tiled) return;
    w->tiled = 0;
    if (w->maximized) w->saved_x = w->own[0], w->saved_y = w->own[1], w->saved_w = w->own[2], w->saved_h = w->own[3];
    else if (!w->full) resize_window(slot, w->own[0], w->own[1], w->own[2], w->own[3]);
}

static void tiles_tick(void) {
    int list[MAX_WINDOWS];
    if (dragging >= 0 || sizing >= 0 || locked_now()) return;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const Window *w = &windows[i];
        if (w->used && w->tiled && (w->floats || !(tiling >> w->desk & 1))) tile_free(i);
    }
    int n = tiles_list(list);
    u64 now = (u64)desk * 31 + (u64)tile_share[desk] * 7919 + (u64)screen.width * 104729 + (u64)work_height() + (u64)work_top() * 31337;
    for (int i = 0; i < n; i++) now = now * 1000003 + windows[list[i]].id * 2u + (unsigned)windows[list[i]].maximized;
    if (!n) now = 0;
    if (now == tile_laid) return;
    tile_laid = now;
    if (!n) return;
    int first = n > 1 ? screen.width * tile_share[desk] / 1000 : screen.width;
    tile_put(list[0], 0, work_top(), first, work_height());
    if (n > 1) tiles_split(list + 1, n - 1, first, work_top(), screen.width - first, work_height());
}

static void tiles_settings(void) {
    char text[12];
    tiling = gui_setting("tiling", text, sizeof(text)) == 0 ? atoi(text) & ((1 << DESKS) - 1) : 0;
}
static void set_tiling(int on) {
    char text[12];
    tiling = on ? tiling | 1 << desk : tiling & ~(1 << desk);
    snprintf(text, sizeof(text), "%d", tiling);
    gui_setting_set("tiling", tiling ? text : NULL);
    add_notice("Desktop", on ? "Windows share this desktop by themselves now. Super+arrows: go to another one; with Shift: change places; Super+G: let one float." : "Windows stay where you put them again.", ICON_RDX, "");
}

/* The tile beside this one in the direction of an arrow key, or -1: the
   nearest of those that lie there. */
static int tile_beside(int slot, int key) {
    const Window *a = &windows[slot];
    int ax = a->x + a->w / 2, ay = a->y + a->h / 2, best = -1, list[MAX_WINDOWS], n = tiles_list(list);
    i64 near = 0;
    for (int i = 0; i < n; i++) {
        const Window *b = &windows[list[i]];
        if (list[i] == slot) continue;
        int there = key == KEY_LEFT ? b->x + b->w <= a->x : key == KEY_RIGHT ? b->x >= a->x + a->w : key == KEY_UP ? b->y + b->h <= a->y : b->y >= a->y + a->h;
        i64 dx = b->x + b->w / 2 - ax, dy = b->y + b->h / 2 - ay, far = dx * dx + dy * dy;
        if (there && (best < 0 || far < near)) best = list[i], near = far;
    }
    return best;
}
static void tiles_swap(int a, int b) {
    int t = windows[a].tile;
    windows[a].tile = windows[b].tile, windows[b].tile = t;
    tile_laid = 0;
}
/* Super and an arrow, with tiles: 1 if it was for them. */
static int tile_key(int slot, int key, int swap) {
    if (!is_tile(&windows[slot]) || windows[slot].maximized) return 0;
    int to = tile_beside(slot, key);
    if (to >= 0) swap ? tiles_swap(slot, to) : raise_window(to);
    return 1;
}

/* A tile was dragged and let go at (x, y): it changes places with the one
   there, or goes back. */
static void tile_dropped(int slot, int x, int y) {
    int list[MAX_WINDOWS], n = tiles_list(list);
    tile_laid = 0;
    for (int i = 0; i < n; i++) {
        const Window *w = &windows[list[i]];
        if (list[i] != slot && inside(x, y, w->x - BORDER, w->y - TITLE_H - BORDER, w->w + 2 * BORDER, w->h + TITLE_H + 2 * BORDER)) { tiles_swap(slot, list[i]); return; }
    }
}
/* An edge of a tile was dragged: if it is the one beside the first tile,
   that is how much the first one has from now on. */
static void tile_sized(int slot, int left, int right, int edges) {
    int list[MAX_WINDOWS], n = tiles_list(list), at = -1;
    tile_laid = 0;
    if (n < 2) return;
    int split = screen.width * tile_share[desk] / 1000;
    if (slot == list[0] && (edges & EDGE_RIGHT)) at = right + BORDER + TILE_GAP;
    else if (slot != list[0] && (edges & EDGE_LEFT) && windows[slot].x - split < 30 && split - windows[slot].x < 30) at = left - BORDER - TILE_GAP;
    if (at < 0) return;
    int share = at * 1000 / screen.width;
    tile_share[desk] = share < 200 ? 200 : share > 800 ? 800 : share;
}
