/* desktop/tray.c - the right end of the taskbar (part of desktop.c): the
   desktops, the network, the volume and the clock, each with a panel that
   opens above it, and at the very end the strip that shows the desktop. */

#define TRAY_STRIP 10
#define TRAY_CLOCK_W 96
#define TRAY_ICON_W 32
#define TRAY_DESK_W 20
#define TRAY_W (TRAY_STRIP + TRAY_CLOCK_W + 2 * TRAY_ICON_W + DESKS * TRAY_DESK_W + 14)

enum { TRAY_NOTHING, TRAY_SHOW, TRAY_CLOCK, TRAY_VOLUME, TRAY_NETWORK, TRAY_DESK /* + which */ };

static int tray_x(void) { return screen.width - TRAY_W; }

static int tray_hit(int px) {
    int right = screen.width - TRAY_STRIP;
    if (px >= right) return TRAY_SHOW;
    if (px >= (right -= TRAY_CLOCK_W)) return TRAY_CLOCK;
    if (px >= (right -= TRAY_ICON_W)) return TRAY_VOLUME;
    if (px >= (right -= TRAY_ICON_W)) return TRAY_NETWORK;
    right -= DESKS * TRAY_DESK_W;
    if (px >= right) return TRAY_DESK + (px - right) / TRAY_DESK_W;
    return TRAY_NOTHING;
}

/* ---- what they show ---- */

static int volume = 70, muted, sound_card, net_up;
static char net_text[5][60];
static int net_lines;

/* name=value (or name, tab, value) from a file of such lines, or "". */
static void value_of(const char *text, const char *name, char *out, size_t max) {
    size_t n = strlen(name);
    out[0] = 0;
    while (text && *text) {
        const char *end = strchr(text, '\n');
        size_t len = end ? (size_t)(end - text) : strlen(text);
        if (len > n && !memcmp(text, name, n) && (text[n] == '=' || text[n] == '\t')) {
            size_t k = len - n - 1 < max - 1 ? len - n - 1 : max - 1;
            memcpy(out, text + n + 1, k);
            out[k] = 0;
            return;
        }
        text = end ? end + 1 : NULL;
    }
}

/* Read the state again; the taskbar is redrawn if something changed. */
static void tray_refresh(void) {
    int old = volume * 8 + muted * 4 + sound_card * 2 + net_up;
    char v[60];
    char *text = read_all("/proc/sound", NULL);
    if (text) {
        value_of(text, "card", v, sizeof(v));
        sound_card = v[0] && memcmp(v, "none", 4) != 0;
        value_of(text, "volume", v, sizeof(v));
        if (v[0]) volume = atoi(v);
        value_of(text, "muted", v, sizeof(v));
        muted = atoi(v);
        free(text);
    }
    text = read_all("/proc/netinfo", NULL);
    if (text) {
        value_of(text, "adapter", v, sizeof(v));
        int none = !strcmp(v, "none");
        char link[12], state[12];
        value_of(text, "link", link, sizeof(link));
        value_of(text, "state", state, sizeof(state));
        net_up = !none && !strcmp(link, "up") && !strcmp(state, "ready");
        net_lines = 0;
        if (none) {
            strcpy(net_text[net_lines++], "No network adapter");
        } else {
            strcpy(net_text[net_lines++], net_up ? "Connected" : strcmp(link, "up") ? "The cable is unplugged" : "Getting an address...");
            static const char *NAMES[][2] = {{"address", "Address"}, {"gateway", "Gateway"}, {"dns", "DNS"}};
            for (int i = 0; i < 3 && net_up; i++) {
                value_of(text, NAMES[i][0], v, sizeof(v));
                snprintf(net_text[net_lines++], sizeof(net_text[0]), "%s  %s", NAMES[i][1], v);
            }
        }
        free(text);
    }
    if (old != volume * 8 + muted * 4 + sound_card * 2 + net_up) touch_taskbar();
}

static void set_volume(int to, int mute) {
    volume = to < 0 ? 0 : to > 100 ? 100 : to;
    muted = mute;
    char text[60];
    snprintf(text, sizeof(text), "sound.volume=%d\nsound.muted=%d\n", volume, muted);
    file_write("/proc/settings", text, strlen(text));
    touch_taskbar();
}

static void draw_speaker(canvas *v, int x, int y, unsigned color) {
    fill_rect(v, x, y + 5, 4, 6, color);
    for (int i = 0; i < 5; i++) fill_rect(v, x + 4 + i, y + 5 - i, 1, 6 + 2 * i, color);
    if (muted || !sound_card || volume == 0) {
        for (int i = 0; i < 6; i++) {
            fill_rect(v, x + 11 + i, y + 5 + i, 2, 1, 0xE06C60);
            fill_rect(v, x + 11 + i, y + 10 - i, 2, 1, 0xE06C60);
        }
        return;
    }
    int waves = volume > 66 ? 3 : volume > 33 ? 2 : 1;
    for (int k = 0; k < waves; k++) {
        int half = 2 + k * 2;
        fill_rect(v, x + 11 + k * 3, y + 8 - half, 1, 2 * half, color);
    }
}

static void draw_network(canvas *v, int x, int y, unsigned color) { /* a screen on a wire */
    draw_rect(v, x + 1, y + 1, 14, 9, color);
    fill_rect(v, x + 7, y + 10, 2, 3, color);
    fill_rect(v, x + 3, y + 13, 10, 1, color);
    if (net_up) fill_rect(v, x + 4, y + 4, 8, 3, 0x5AC98A);
    else {
        for (int i = 0; i < 5; i++) {
            fill_rect(v, x + 5 + i, y + 3 + i, 2, 1, 0xE06C60);
            fill_rect(v, x + 5 + i, y + 7 - i, 2, 1, 0xE06C60);
        }
    }
}

/* ---- the notifications of this session ---- */

#define PAST_MAX 6
static struct {
    char text[GUI_NOTIFY_MAX + 4];
    char when[12];
} past[PAST_MAX]; /* newest first */
static int past_count, past_unread;

static void remember_notification(const char *text) {
    memmove(&past[1], &past[0], sizeof(past[0]) * (PAST_MAX - 1));
    snprintf(past[0].text, sizeof(past[0].text), "%s", text);
    for (char *p = past[0].text; *p; p++)
        if (*p == '\n') *p = ' ';
    clock_text(past[0].when, sizeof(past[0].when), 0);
    if (past_count < PAST_MAX) past_count++;
    past_unread++;
    touch_taskbar();
}

/* ---- the panels ---- */

static int panel;            /* TRAY_CLOCK, TRAY_VOLUME, TRAY_NETWORK, or 0 */
static u64 panel_until;      /* it closes by itself then (0: it does not) */
static int panel_dragging;   /* the volume is being dragged */
static int cal_year, cal_month; /* the month the calendar shows */

static void panel_rect(int *x, int *y, int *w, int *h) {
    *w = panel == TRAY_CLOCK ? 300 : 260;
    *h = panel == TRAY_CLOCK ? 236 + (past_count ? 30 + past_count * 38 : 30) : panel == TRAY_VOLUME ? 84 : 60 + net_lines * 20 + 10;
    *x = screen.width - *w - 8;
    *y = work_height() - *h - 6;
}

static void touch_panel(void) {
    if (!panel) return;
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    touched(x, y, w + 4, h + 4);
}

static void close_panel(void) {
    if (!panel) return;
    touch_panel();
    panel = panel_dragging = 0;
    touch_taskbar();
}

static void open_panel(int which) {
    int same = panel == which && !panel_until;
    close_panel();
    if (same) return;
    set_menu(0);
    tray_refresh();
    panel = which;
    panel_until = 0;
    while (toast_count) remove_toast(0); /* (they are where the panel goes, and in the clock's list) */
    if (which == TRAY_CLOCK) {
        char now[20];
        format_time(local_time(), now);
        cal_year = atoi(now);
        cal_month = atoi(now + 5);
        past_unread = 0;
    }
    touch_panel();
    touch_taskbar();
}

/* A volume key: change it, and show where it is for a moment. */
static void volume_key(int key) {
    if (key == KEY_VOLUME_MUTE) set_volume(volume, !muted);
    else set_volume(volume + (key == KEY_VOLUME_UP ? 5 : -5), 0);
    if (panel != TRAY_VOLUME) {
        close_panel();
        panel = TRAY_VOLUME;
    }
    panel_until = uptime_ms() + 1500;
    touch_panel();
}

static int days_in(int year, int month) {
    static const char DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return DAYS[month - 1] + (month == 2 && (year % 4 == 0 && (year % 100 || year % 400 == 0)));
}

/* The day of the week: 0 Monday to 6 Sunday. */
static int weekday(int year, int month, int day) {
    static const char SHIFT[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) year--;
    return (year + year / 4 - year / 100 + year / 400 + SHIFT[month - 1] + day + 6) % 7;
}

static const char *MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

static void draw_panel(canvas *v, int ox, int oy) {
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    tint(v, x + 4 + ox, y + 4 + oy, w, h, 0, 110);
    fill_rect(v, x + ox, y + oy, w, h, 0x0E1118);
    fill_rect(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, COLOR_MENU);
    x += ox;
    y += oy;
    char text[60];
    if (panel == TRAY_VOLUME) {
        if (!sound_card) {
            draw_text(v, x + 16, y + 34, "No sound card", COLOR_DIM);
            return;
        }
        snprintf(text, sizeof(text), "Volume %d%%", volume);
        draw_text(v, x + 16, y + 12, text, COLOR_TEXT);
        fill_rect(v, x + w - 84, y + 8, 70, 24, muted ? 0x8C3A3A : COLOR_BUTTON);
        draw_text(v, x + w - 84 + (muted ? 11 : 19), y + 12, muted ? "Unmute" : "Mute", COLOR_TEXT);
        int bar = w - 32, at = bar * volume / 100;
        fill_rect(v, x + 16, y + 54, bar, 6, 0x10141D);
        fill_rect(v, x + 16, y + 54, at, 6, muted ? COLOR_DIM : 0x6C93E8);
        fill_rect(v, x + 16 + at - 4, y + 47, 9, 20, COLOR_TEXT);
    } else if (panel == TRAY_NETWORK) {
        for (int i = 0; i < net_lines; i++) draw_text(v, x + 16, y + 14 + i * 20, net_text[i], i ? COLOR_DIM : COLOR_TEXT);
        fill_rect(v, x + 16, y + h - 40, w - 32, 28, COLOR_BUTTON);
        draw_text(v, x + (w - 16 * CHAR_WIDTH) / 2, y + h - 34, "Network settings", COLOR_TEXT);
    } else {
        char now[20];
        format_time(local_time(), now);
        int year = atoi(now), month = atoi(now + 5), today = atoi(now + 8);
        snprintf(text, sizeof(text), "%s %d", MONTHS[cal_month - 1], cal_year);
        draw_text(v, x + (w - (int)strlen(text) * CHAR_WIDTH) / 2, y + 14, text, COLOR_TEXT);
        fill_rect(v, x + 12, y + 9, 26, 26, COLOR_BUTTON);
        draw_text(v, x + 21, y + 14, "<", COLOR_TEXT);
        fill_rect(v, x + w - 38, y + 9, 26, 26, COLOR_BUTTON);
        draw_text(v, x + w - 29, y + 14, ">", COLOR_TEXT);
        static const char *NAMES[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
        for (int i = 0; i < 7; i++) draw_text(v, x + 18 + i * 39, y + 46, NAMES[i], COLOR_DIM);
        int first = weekday(cal_year, cal_month, 1), days = days_in(cal_year, cal_month);
        for (int day = 1; day <= days; day++) {
            int cell = first + day - 1, cx = x + 10 + cell % 7 * 39, cy = y + 68 + cell / 7 * 26;
            if (day == today && cal_month == month && cal_year == year) fill_rect(v, cx + 2, cy - 1, 30, 24, COLOR_BUTTON_ACTIVE);
            snprintf(text, sizeof(text), "%2d", day);
            draw_text(v, cx + 9, cy + 3, text, cell % 7 >= 5 ? 0xB9C2D6 : COLOR_TEXT);
        }
        int ny = y + 230;
        fill_rect(v, x + 12, ny, w - 24, 1, 0x343C50);
        draw_text(v, x + 16, ny + 10, past_count ? "Notifications" : "No notifications", past_count ? COLOR_TEXT : COLOR_DIM);
        if (past_count) draw_text(v, x + w - 56, ny + 10, "Clear", 0x9FB8F0);
        for (int i = 0; i < past_count; i++) {
            int py = ny + 32 + i * 38, room = (w - 32) / CHAR_WIDTH, n = (int)strlen(past[i].text);
            draw_text(v, x + w - 16 - (int)strlen(past[i].when) * CHAR_WIDTH, py, past[i].when, COLOR_DIM);
            int top = room - (int)strlen(past[i].when) - 1, cut = n;
            if (n > top) { /* two lines, broken at a space */
                for (cut = top; cut > 0 && past[i].text[cut] != ' '; cut--) {}
                if (!cut) cut = top;
            }
            memcpy(text, past[i].text, (size_t)cut);
            text[cut] = 0;
            draw_text(v, x + 16, py, text, COLOR_TEXT);
            const char *rest = past[i].text + cut;
            while (*rest == ' ') rest++;
            snprintf(text, (size_t)room + 1, "%s", rest);
            draw_text(v, x + 16, py + 16, text, 0xB9C2D6);
        }
    }
}

static void panel_volume_to(int px) {
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    int to = (px - x - 16) * 100 / (w - 32);
    if (to < 0) to = 0;
    if (to > 100) to = 100;
    if (to != volume || muted) {
        set_volume(to, 0);
        touch_panel();
    }
}

/* A press while a panel is open: 1 if it was for the panel. */
static int panel_press(int px, int py) {
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    if (!inside(px, py, x, y, w, h)) {
        if (py < work_height()) close_panel();
        return 0;
    }
    panel_until = 0;
    if (panel == TRAY_VOLUME) {
        if (inside(px, py, x + w - 84, y + 8, 70, 24)) set_volume(volume, !muted);
        else if (sound_card && py > y + 40) {
            panel_dragging = 1;
            panel_volume_to(px);
        }
    } else if (panel == TRAY_NETWORK) {
        if (py >= y + h - 40) {
            close_panel();
            launch("control network");
            return 1;
        }
    } else if (py < y + 40) {
        int step = px < x + 44 ? -1 : px >= x + w - 44 ? 1 : 0;
        cal_month += step;
        if (cal_month < 1) cal_month = 12, cal_year--;
        if (cal_month > 12) cal_month = 1, cal_year++;
    } else if (py >= y + 232 && py < y + 262 && px >= x + w - 64) {
        touch_panel();
        past_count = 0;
    }
    touch_panel();
    return 1;
}

static void draw_tray(canvas *v, int ox, int oy) {
    int y = work_height() + oy, x = screen.width + ox - TRAY_STRIP;
    int over = pointer_y >= work_height() ? tray_hit(pointer_x) : TRAY_NOTHING;
    fill_rect(v, x + 3, y + 4, 1, TASKBAR_H - 8, 0x3A4257);
    if (over == TRAY_SHOW) fill_rect(v, x + 4, y + 1, TRAY_STRIP - 4, TASKBAR_H - 1, COLOR_BUTTON_HOVER);
    x -= TRAY_CLOCK_W;
    if (over == TRAY_CLOCK || panel == TRAY_CLOCK) fill_rect(v, x, y + 2, TRAY_CLOCK_W, TASKBAR_H - 4, COLOR_BUTTON);
    /* The time (in the time zone set in the Control panel) and the date. */
    char now[20], text[24];
    clock_text(text, sizeof(text), 0);
    draw_text(v, x + TRAY_CLOCK_W - 8 - (int)strlen(text) * CHAR_WIDTH, y + 3, text, COLOR_TEXT);
    format_time(local_time(), now);
    int year = atoi(now), month = atoi(now + 5), day = atoi(now + 8);
    static const char *DAY_NAMES[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    if (month >= 1 && month <= 12) {
        snprintf(text, sizeof(text), "%s %d ", DAY_NAMES[weekday(year, month, day)], day);
        size_t n = strlen(text);
        memcpy(text + n, MONTHS[month - 1], 3);
        text[n + 3] = 0;
        draw_text(v, x + TRAY_CLOCK_W - 8 - (int)strlen(text) * CHAR_WIDTH, y + 18, text, COLOR_DIM);
    }
    if (past_unread) fill_rect(v, x + 4, y + 7, 7, 7, 0xF0B24A);
    x -= TRAY_ICON_W;
    if (over == TRAY_VOLUME || panel == TRAY_VOLUME) fill_rect(v, x, y + 2, TRAY_ICON_W, TASKBAR_H - 4, COLOR_BUTTON);
    draw_speaker(v, x + 6, y + 10, COLOR_TEXT);
    x -= TRAY_ICON_W;
    if (over == TRAY_NETWORK || panel == TRAY_NETWORK) fill_rect(v, x, y + 2, TRAY_ICON_W, TASKBAR_H - 4, COLOR_BUTTON);
    draw_network(v, x + 8, y + 11, COLOR_TEXT);
    x -= DESKS * TRAY_DESK_W;
    for (int i = 0; i < DESKS; i++) {
        int used = 0;
        for (int k = 0; k < window_count; k++) used |= windows[order[k]].desk == i;
        int cx = x + i * TRAY_DESK_W;
        fill_rect(v, cx + 1, y + 9, TRAY_DESK_W - 2, TASKBAR_H - 18, i == desk ? COLOR_BUTTON_ACTIVE : over == TRAY_DESK + i ? COLOR_BUTTON_HOVER : COLOR_BUTTON);
        char digit[2] = {(char)('1' + i), 0};
        draw_text(v, cx + (TRAY_DESK_W - CHAR_WIDTH) / 2, y + (TASKBAR_H - CHAR_HEIGHT) / 2, digit, i == desk || used ? COLOR_TEXT : 0x5E677C);
    }
}

static void tray_click(int what) {
    if (what == TRAY_SHOW) show_desktop();
    else if (what >= TRAY_DESK) show_desk(what - TRAY_DESK);
    else if (what != TRAY_NOTHING) open_panel(what);
}
