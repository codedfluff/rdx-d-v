/* desktop/motion.c - windows that move (part of desktop.c): a new one
   fades in and slides up into its place, one put away shrinks into its
   taskbar button and comes back out of it, and a closed one fades away.

   Nothing waits for this: a window can be used while it still moves, for
   its place is the real one from the start. The "motion" setting turns it
   off (Control panel, Themes). */

#define APPEAR_MS 150
#define FLY_MS 190
#define APPEAR_RISE 14 /* pixels it comes from below */
#define FLIGHTS 4      /* pictures on their way at once; what comes on top of that just happens */

static int motion_on = 1;

/* Windows that are appearing: since when, and how much of them there is
   now (0 to 256). */
static struct { u64 since; int now; } appearing[MAX_WINDOWS];

/* A picture of a window on its way from one place to another. */
typedef struct {
    canvas picture; /* no pixels: this one is free */
    int from[4], to[4], at[4]; /* x, y, width, height */
    int solid_from, solid_to, solid; /* 0 to 256 */
    u64 since;
    int slot; /* the window that is there once it has arrived, or -1 */
} Flight;
static Flight flights[FLIGHTS];

static int can_move(int slot) {
    return motion_on && !locked_now() && !overview_now() && !quit && screen.width > 0 && shown(&windows[slot]);
}

static void touch_appearing(int slot) {
    int x, y, w, h;
    outer_rect(&windows[slot], &x, &y, &w, &h);
    touched(x - WINDOW_SHADOW, y - WINDOW_SHADOW, w + 2 * WINDOW_SHADOW, h + 2 * WINDOW_SHADOW + APPEAR_RISE);
}

static void motion_appear(int slot) {
    appearing[slot].since = 0;
    if (!can_move(slot)) return;
    appearing[slot].since = uptime_ms();
    appearing[slot].now = 0;
    touch_appearing(slot);
}

static void flight_end(Flight *f) {
    touched(f->at[0], f->at[1], f->at[2], f->at[3]);
    if (f->slot >= 0 && windows[f->slot].used) touch_window(&windows[f->slot]);
    free(f->picture.pixels);
    f->picture.pixels = NULL;
}

/* Is a picture still on its way to where this window is? */
static int in_flight(int slot) {
    for (int i = 0; i < FLIGHTS; i++)
        if (flights[i].picture.pixels && flights[i].slot == slot) return 1;
    return 0;
}

/* Forget what moves for a window (it is going, or going the other way). */
static void motion_stop(int slot) {
    appearing[slot].since = 0;
    for (int i = 0; i < FLIGHTS; i++)
        if (flights[i].picture.pixels && flights[i].slot == slot) flight_end(&flights[i]);
}

/* Send a picture of the window off; NULL if it cannot be done. */
static Flight *flight_new(int slot) {
    Flight *f = NULL;
    for (int i = 0; i < FLIGHTS && !f; i++)
        if (!flights[i].picture.pixels) f = &flights[i];
    if (!f) return NULL;
    const Window *w = &windows[slot];
    int x, y, width, height;
    outer_rect(w, &x, &y, &width, &height);
    f->picture = canvas_new(width, height);
    if (!f->picture.pixels) return NULL;
    fill_rect(&f->picture, 0, 0, width, height, 0);
    blit(&f->picture, 0, 0, &wallpaper, x, y, width, height); /* (behind its round corners) */
    draw_window(&f->picture, w, -x, -y);
    f->since = uptime_ms();
    f->slot = -1;
    int place[4] = {x, y, width, height};
    memcpy(f->from, place, sizeof(place));
    memcpy(f->to, place, sizeof(place));
    memcpy(f->at, place, sizeof(place));
    f->solid_from = f->solid = 256;
    f->solid_to = 0;
    return f;
}

/* Its taskbar button. */
static void button_place(int slot, int place[4]) {
    tasks_build();
    place[0] = screen.width / 2 - 40, place[2] = 80;
    for (int i = 0; i < task_count; i++)
        for (int k = 0; k < tasks[i].count; k++)
            if (tasks[i].windows[k] == slot) task_rect(i, &place[0], &place[2]);
    place[1] = work_height() + 6;
    place[3] = TASKBAR_H - 12;
}

/* About to be put away. */
static void motion_away(int slot) {
    motion_stop(slot);
    Flight *f = can_move(slot) ? flight_new(slot) : NULL;
    if (f) button_place(slot, f->to);
}

/* Just brought back. */
static void motion_back(int slot) {
    motion_stop(slot);
    Flight *f = can_move(slot) ? flight_new(slot) : NULL;
    if (!f) return;
    button_place(slot, f->from);
    memcpy(f->at, f->from, sizeof(f->at));
    f->solid_from = f->solid = 40;
    f->solid_to = 256;
    f->slot = slot;
}

/* About to be closed for good. */
static void motion_close(int slot) {
    motion_stop(slot);
    Flight *f = can_move(slot) ? flight_new(slot) : NULL;
    if (!f) return;
    f->to[0] += f->to[2] / 24;
    f->to[1] += f->to[3] / 24;
    f->to[2] -= f->to[2] / 12;
    f->to[3] -= f->to[3] / 12;
    f->solid_from = 230;
}

/* Everything one step on. Returns whether something still moves. */
static int motion_tick(void) {
    int busy = 0;
    u64 now = uptime_ms();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!appearing[i].since) continue;
        if (!windows[i].used || !shown(&windows[i])) {
            appearing[i].since = 0;
            continue;
        }
        touch_appearing(i);
        int t = (int)((now - appearing[i].since) * 256 / APPEAR_MS);
        if (t >= 256) appearing[i].since = 0;
        else appearing[i].now = 256 - (256 - t) * (256 - t) / 256, busy = 1; /* (fast, then slower) */
    }
    for (int i = 0; i < FLIGHTS; i++) {
        Flight *f = &flights[i];
        if (!f->picture.pixels) continue;
        int t = (int)((now - f->since) * 256 / FLY_MS);
        if (t >= 256) {
            flight_end(f);
            continue;
        }
        t = 256 - (256 - t) * (256 - t) / 256;
        touched(f->at[0], f->at[1], f->at[2], f->at[3]);
        for (int k = 0; k < 4; k++) f->at[k] = f->from[k] + (f->to[k] - f->from[k]) * t / 256;
        f->solid = f->solid_from + (f->solid_to - f->solid_from) * t / 256;
        touched(f->at[0], f->at[1], f->at[2], f->at[3]);
        busy = 1;
    }
    return busy;
}

static unsigned blend(unsigned under, unsigned over, unsigned much) { /* much: 0 to 256 */
    return (((under & 0xFF00FF) * (256 - much) + (over & 0xFF00FF) * much) >> 8 & 0xFF00FF) | (((under & 0x00FF00) * (256 - much) + (over & 0x00FF00) * much) >> 8 & 0x00FF00);
}

/* A window that is only partly there yet: drawn, and mixed with what was
   behind it. */
static void draw_appearing(canvas *v, int slot, int ox, int oy) {
    int x, y, w, h, px = ox, py = oy, much = appearing[slot].now;
    outer_rect(&windows[slot], &x, &y, &w, &h);
    canvas part = part_of(v, x - WINDOW_SHADOW, y - WINDOW_SHADOW, w + 2 * WINDOW_SHADOW, h + 2 * WINDOW_SHADOW + APPEAR_RISE, &px, &py);
    if (!part.width) return;
    canvas behind = canvas_new(part.width, part.height);
    if (!behind.pixels) {
        draw_window(v, &windows[slot], ox, oy);
        return;
    }
    blit(&behind, 0, 0, &part, 0, 0, part.width, part.height);
    draw_window(&part, &windows[slot], px, py + (256 - much) * APPEAR_RISE / 256);
    for (int j = 0; j < part.height; j++) {
        unsigned *to = part.pixels + (size_t)j * (size_t)part.stride;
        const unsigned *from = behind.pixels + (size_t)j * (size_t)behind.stride;
        for (int i = 0; i < part.width; i++) to[i] = blend(from[i], to[i], (unsigned)much);
    }
    free(behind.pixels);
}

static void draw_flights(canvas *v, int ox, int oy) {
    for (int k = 0; k < FLIGHTS; k++) {
        const Flight *f = &flights[k];
        if (!f->picture.pixels || f->at[2] < 1 || f->at[3] < 1) continue;
        int x = f->at[0] + ox, y = f->at[1] + oy, w = f->at[2], h = f->at[3];
        for (int j = y < 0 ? -y : 0; j < h && y + j < v->height; j++) {
            const unsigned *from = f->picture.pixels + (size_t)(j * f->picture.height / h) * (size_t)f->picture.stride;
            unsigned *to = v->pixels + (size_t)(y + j) * (size_t)v->stride;
            for (int i = x < 0 ? -x : 0; i < w && x + i < v->width; i++) to[x + i] = blend(to[x + i], from[i * f->picture.width / w], (unsigned)f->solid);
        }
    }
}
