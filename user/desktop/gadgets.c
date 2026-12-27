/* desktop/gadgets.c - small things that live on the desktop, under the
   windows (part of desktop.c): a clock, a meter for the processors and
   memory and a calendar (notes: sticky.c). Right-click the desktop to put
   them there; drag them anywhere. Which there are and where is kept in the
   "gadgets" setting. */

enum { GADGET_CLOCK, GADGET_METER, GADGET_CALENDAR, GADGET_KINDS };
static const struct { const char *name, *add, *remove; int w, h, icon; } GADGETS[GADGET_KINDS] = {
    {"clock", "Put a clock here", "Take the clock away", 136, 136, ICON_CLOCK},
    {"meter", "Put a meter here", "Take the meter away", 176, 96, ICON_MONITOR},
    {"calendar", "Put a calendar here", "Take the calendar away", 208, 202, ICON_PROGRAM},
};
#define GADGET_EDGE 8 /* their shadow */

static struct { int on, x, y; } gadget[GADGET_KINDS];
static int gadget_held = -1, gadget_moved, gadget_dx, gadget_dy; /* the one being dragged */

static void touch_gadget(int i) {
    if (gadget[i].on) touched(gadget[i].x - GADGET_EDGE, gadget[i].y - GADGET_EDGE, GADGETS[i].w + 2 * GADGET_EDGE, GADGETS[i].h + 2 * GADGET_EDGE);
}

static void gadget_keep_in(int i) {
    int x = screen.width - GADGETS[i].w, y = work_bottom() - GADGETS[i].h;
    if (gadget[i].x > x) gadget[i].x = x;
    if (gadget[i].y > y) gadget[i].y = y;
    if (gadget[i].x < 0) gadget[i].x = 0;
    if (gadget[i].y < work_top()) gadget[i].y = work_top();
}

static void gadgets_save(void);
static void gadgets_load(void) {
    char text[200];
    if (gui_setting("gadgets", text, sizeof(text)) != 0) text[0] = 0;
    for (int i = 0; i < GADGET_KINDS; i++) {
        const char *at = strstr(text, GADGETS[i].name);
        gadget[i].on = at != NULL;
        if (!at || i == gadget_held) continue;
        at += strlen(GADGETS[i].name);
        gadget[i].x = atoi(at + (*at == ' '));
        while (*at == ' ') at++;
        while (*at && *at != ' ') at++;
        gadget[i].y = atoi(at + (*at == ' '));
        gadget_keep_in(i);
    }
    const char *note = strstr(text, "note ");
    if (note) { /* (there was one note, before there were several) */
        const char *y = strchr(note + 5, ' ');
        sticky_from_gadget(atoi(note + 5), y ? atoi(y + 1) : 0);
        gadgets_save();
    }
    stickies_load();
}

static void gadgets_save(void) {
    char text[200] = "";
    size_t at = 0;
    for (int i = 0; i < GADGET_KINDS; i++)
        if (gadget[i].on) at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%s %d %d", at ? "," : "", GADGETS[i].name, gadget[i].x, gadget[i].y);
    gui_setting_set("gadgets", at ? text : NULL);
}

/* The one at a place on the desktop, or -1. */
static int gadget_at(int x, int y) {
    for (int i = GADGET_KINDS - 1; i >= 0; i--)
        if (gadget[i].on && inside(x, y, gadget[i].x, gadget[i].y, GADGETS[i].w, GADGETS[i].h)) return i;
    return -1;
}

/* Put it there (its middle at the pointer), or take it away. */
static void gadget_toggle(int i, int x, int y) {
    touch_gadget(i);
    gadget[i].on = !gadget[i].on;
    if (gadget[i].on) {
        gadget[i].x = x - GADGETS[i].w / 2;
        gadget[i].y = y - GADGETS[i].h / 2;
        gadget_keep_in(i);
    }
    touch_gadget(i);
    gadgets_save();
}

static void gadget_press(int i, int x, int y) {
    gadget_held = i;
    gadget_moved = 0;
    gadget_dx = x - gadget[i].x;
    gadget_dy = y - gadget[i].y;
}

static void gadget_drag(int x, int y, int released) {
    int i = gadget_held, far = x - gadget_dx - gadget[i].x, down = y - gadget_dy - gadget[i].y;
    if (gadget_moved || far > 4 || far < -4 || down > 4 || down < -4) {
        gadget_moved = 1;
        touch_gadget(i);
        gadget[i].x = x - gadget_dx;
        gadget[i].y = y - gadget_dy;
        gadget_keep_in(i);
        touch_gadget(i);
    }
    if (!released) return;
    gadget_held = -1;
    if (gadget_moved) {
        gadgets_save();
    } else {
        launch(i == GADGET_CLOCK ? "clock" : i == GADGET_METER ? "monitor" : "calendar");
    }
}

/* ---- how they look ---- */

/* How far right and up (in thousandths) a hand at `at` sixtieths points. */
static void hand_way(int at, int *right, int *up) {
    static const short SINES[16] = {0, 105, 208, 309, 407, 500, 588, 669, 743, 809, 866, 914, 951, 978, 995, 1000};
    at = (at % 60 + 60) % 60;
    int part = at % 30, sine = SINES[part <= 15 ? part : 30 - part], other = SINES[part <= 15 ? 15 - part : part - 15];
    *right = at < 30 ? sine : -sine;
    *up = at <= 15 || at >= 45 ? other : -other;
}

static void draw_hand(canvas *v, int cx, int cy, int at, int from, int to, int thick, unsigned color) {
    int right, up;
    hand_way(at, &right, &up);
    for (int r = from; r <= to; r++) ui_box(v, cx + right * r / 1000 - thick / 2, cy - up * r / 1000 - thick / 2, thick, thick, thick / 2, color, color);
}

static void draw_clock_gadget(canvas *v, int x, int y) {
    int r = 62, cx = x + 68, cy = y + 68, seconds = (int)(local_time() % 86400), right, up;
    for (int i = 6; i > 0; i--) ui_box(v, cx - r - i, cy - r - i + 2, 2 * (r + i), 2 * (r + i), r + i, 0xEC000000, 0xEC000000);
    ui_box(v, cx - r, cy - r, 2 * r, 2 * r, r, ui_accent(0x9CC4EE), ui_accent(0x1D4F91));
    ui_box(v, cx - r + 5, cy - r + 5, 2 * r - 10, 2 * r - 10, r - 5, UI_PAPER, ui_theme(0xE4ECF5));
    for (int i = 0; i < 60; i += 5) {
        hand_way(i, &right, &up);
        int size = i % 15 ? 3 : 5, at = r - 13;
        ui_box(v, cx + right * at / 1000 - size / 2, cy - up * at / 1000 - size / 2, size, size, size / 2, UI_GREY, UI_GREY);
    }
    draw_hand(v, cx, cy, seconds / 720, 0, 30, 4, UI_DARK); /* (twelve hours in 60 parts) */
    draw_hand(v, cx, cy, seconds / 60 % 60, 0, 44, 3, UI_DARK);
    draw_hand(v, cx, cy, seconds % 60, 0, 48, 1, 0xD8483A);
    ui_box(v, cx - 4, cy - 4, 8, 8, 4, 0xD8483A, 0xB02C20);
}

/* The dark glass two of them are on. */
static void gadget_glass(canvas *v, int i, int ox, int oy) {
    int x = gadget[i].x, y = gadget[i].y, w = GADGETS[i].w, h = GADGETS[i].h;
    ui_shadow(v, x + ox, y + oy, w, h, GADGET_EDGE, 90);
    draw_glass(v, x, y, w, h, ox, oy, 7, ROUND_TOP | ROUND_BOTTOM, 0x60264A74, 0x500A1B30);
    ui_box(v, x + 1 + ox, y + 1 + oy, w - 2, h / 3, 6, gloss(0xB0FFFFFF), gloss(0xF4FFFFFF));
    ui_frame(v, x + ox, y + oy, w, h, 7, 0x60081426);
    ui_frame(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, 6, gloss(0xA0FFFFFF));
}

static int meter_cpu, meter_memory; /* percent */

static void meter_sample(void) {
    static u64 idle_before, then;
    u64 idle = 0, now = uptime_ms();
    sys_info sys;
    proc_info p;
    if (sysinfo(&sys) != 0) return;
    for (int i = 0; proc_list(i, &p) == 0; i++)
        if (!strncmp(p.name, "idle/", 5)) idle += p.cpu_ms;
    if (then && now > then && sys.cpus) {
        int busy = 100 - (int)((idle - idle_before) * 100 / ((now - then) * sys.cpus));
        meter_cpu = busy < 0 ? 0 : busy > 100 ? 100 : busy;
    }
    idle_before = idle;
    then = now;
    meter_memory = sys.mem_total ? (int)(sys.mem_used * 100 / sys.mem_total) : 0;
}

static void draw_meter_gadget(canvas *v, int x, int y) {
    static const char *const SAYS[] = {"Processors", "Memory"};
    for (int i = 0; i < 2; i++) {
        char text[8];
        int is = i ? meter_memory : meter_cpu, w = GADGETS[GADGET_METER].w - 28, top = y + 12 + i * 40;
        snprintf(text, sizeof(text), "%d%%", is);
        text_on_glass(v, x + 14, top, 100, SAYS[i], UI_LIGHT);
        text_on_glass(v, x + 14 + w - text_w(text), top, 50, text, UI_LIGHT);
        ui_box(v, x + 14, top + 20, w, 9, 4, 0x80000000, 0xA0000000);
        if (is * w / 100 > 7) ui_box(v, x + 14, top + 20, is * w / 100, 9, 4, is > 85 ? 0xF09A8C : i ? 0x9BE8B4 : ui_accent(0x9BD0F3), is > 85 ? 0xC23B2A : i ? 0x2FA85A : ui_accent(0x2C84D0));
    }
}

static void draw_calendar_gadget(canvas *v, int x, int y) {
    static const char *const NAMES[] = {"M", "T", "W", "T", "F", "S", "S"};
    char now[20], text[40];
    format_time(local_time(), now);
    int year = atoi(now), month = atoi(now + 5), today = atoi(now + 8);
    if (month < 1 || month > 12) return;
    snprintf(text, sizeof(text), "%s %d", MONTHS[month - 1], year);
    ui_text(v, x + (208 - ui_text_width(text, 14, 1)) / 2 + 1, y + 11, text, 14, 1, 0x70000000);
    ui_text(v, x + (208 - ui_text_width(text, 14, 1)) / 2, y + 10, text, 14, 1, UI_LIGHT);
    int first = weekday(year, month, 1), days = days_in(year, month);
    for (int i = 0; i < 7; i++) text_middle(v, x + 10 + i * 27, 27, y + 34, NAMES[i], UI_PALE);
    for (int day = 1; day <= days; day++) {
        int cell = first + day - 1, cx = x + 10 + cell % 7 * 27, cy = y + 54 + cell / 7 * 23;
        if (day == today) {
            ui_box(v, cx + 1, cy - 2, 25, 20, 4, ui_accent(0x6DB4EE), ui_accent(0x2C78C4));
            ui_frame(v, cx + 1, cy - 2, 25, 20, 4, 0x60FFFFFF);
        }
        snprintf(text, sizeof(text), "%d", day);
        text_middle(v, cx, 27, cy, text, day == today || cell % 7 < 5 ? UI_LIGHT : UI_PALE);
    }
}

static void draw_gadgets(canvas *v, int ox, int oy) {
    for (int i = 0; i < GADGET_KINDS; i++) {
        int x = gadget[i].x + ox, y = gadget[i].y + oy, e = GADGET_EDGE;
        if (!gadget[i].on || x - e >= v->width || y - e >= v->height || x + GADGETS[i].w + e <= 0 || y + GADGETS[i].h + e <= 0) continue;
        if (i == GADGET_METER || i == GADGET_CALENDAR) gadget_glass(v, i, ox, oy);
        if (i == GADGET_CLOCK) draw_clock_gadget(v, x, y);
        else if (i == GADGET_METER) draw_meter_gadget(v, x, y);
        else draw_calendar_gadget(v, x, y);
    }
}

/* Once a second. */
static void gadgets_second(void) {
    static u64 day;
    if (gadget[GADGET_CLOCK].on) touch_gadget(GADGET_CLOCK);
    if (gadget[GADGET_METER].on) {
        int cpu = meter_cpu, memory = meter_memory;
        meter_sample();
        if (cpu != meter_cpu || memory != meter_memory) touch_gadget(GADGET_METER);
    }
    if (day != local_time() / 86400) {
        day = local_time() / 86400;
        touch_gadget(GADGET_CALENDAR);
    }
    stickies_second();
}
