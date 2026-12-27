/* desktop/tray.c - the right end of the taskbar (part of desktop.c): the
   desktops, the network, the volume and the clock, each with a panel that
   opens above it, and at the very end the strip that shows the desktop. */

#define TRAY_STRIP 10
#define TRAY_CLOCK_W 96
#define TRAY_ICON_W 32
#define TRAY_DESK_W 20
#define TRAY_W (TRAY_STRIP + TRAY_CLOCK_W + 3 * TRAY_ICON_W + DESKS * TRAY_DESK_W + 14)

static key_layout layouts_used[LAYOUTS_USED]; /* those Super+Space goes through; shown when there are two */
static int layouts_count, layout_now;
#define TRAY_LAYOUT_W (layouts_count > 1 ? 34 : 0)

enum { TRAY_NOTHING, TRAY_SHOW, TRAY_CLOCK, TRAY_VOLUME, TRAY_NETWORK, TRAY_QUICK, TRAY_LAYOUT, TRAY_RECORD, TRAY_MIC, TRAY_DESK /* + which */ };

/* (record.c: while the screen is being recorded) */
static int rec_client;
static void draw_record(canvas *v, int x, int y, int lit);
static void record_stop(void);
#define TRAY_RECORD_W 72

static void touch_panel(void);
static void close_panel(void);
static void draw_card_button(canvas *v, int x, int y, int w, int h, const char *label, int on);
#include "mixer.c"

static int tray_x(void) { return screen.width - TRAY_W - TRAY_LAYOUT_W - (rec_client >= 0 ? TRAY_RECORD_W : 0) - (mic_users[0] ? TRAY_MIC_W : 0); }

static int tray_hit(int px) {
    int right = screen.width - TRAY_STRIP;
    if (px >= right) return TRAY_SHOW;
    if (px >= (right -= TRAY_CLOCK_W)) return TRAY_CLOCK;
    if (px >= (right -= TRAY_ICON_W)) return TRAY_VOLUME;
    if (px >= (right -= TRAY_ICON_W)) return TRAY_NETWORK;
    if (px >= (right -= TRAY_ICON_W)) return TRAY_QUICK;
    if (px >= (right -= TRAY_LAYOUT_W)) return TRAY_LAYOUT;
    right -= DESKS * TRAY_DESK_W;
    if (px >= right) return TRAY_DESK + (px - right) / TRAY_DESK_W;
    if (rec_client >= 0 && px >= (right -= TRAY_RECORD_W)) return TRAY_RECORD;
    if (mic_users[0] && px >= right - TRAY_MIC_W) return TRAY_MIC;
    return TRAY_NOTHING;
}

/* ---- what they show ---- */

static int panel;            /* TRAY_CLOCK, TRAY_VOLUME, TRAY_NETWORK, TRAY_QUICK, or 0 */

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
        if (panel == TRAY_VOLUME) touch_panel();
        if (mix_read(text) && panel == TRAY_VOLUME) touch_panel(); /* (it may be higher now, or was) */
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
    key_layout was = layouts_used[layout_now];
    int count = layouts_count;
    layouts_count = key_layouts_used(layouts_used, &layout_now);
    if (count != layouts_count || strcmp(was.name, layouts_used[layout_now].name)) touch_taskbar();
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

#include "diary.c"

/* ---- the panels ---- */

static u64 panel_until;      /* it closes by itself then (0: it does not) */
static int panel_dragging;   /* the volume is being dragged */
static int cal_year, cal_month; /* the month the calendar shows */

/* The quick settings: tiles to press, and the volume under them. */
enum { QUICK_NETWORK, QUICK_NIGHT, QUICK_DARK, QUICK_QUIET, QUICK_LOCK, QUICK_SHOT, QUICK_THEMES, QUICK_ALL, QUICK_COUNT };
#define QUICK_TILE_H 58
#define QUICK_H (4 * (QUICK_TILE_H + 8) + 100)

static void quick_rect(int i, int *x, int *y, int *w, int *h) { /* (within the panel) */
    *x = 12 + i % 2 * 142;
    *y = 12 + i / 2 * (QUICK_TILE_H + 8);
    *w = 134;
    *h = QUICK_TILE_H;
}

static int clock_panel_open(void) { return panel == TRAY_CLOCK; }

/* The calendar, and as many notifications as there is room for. */
static int clock_h(void) {
    int count;
    return notice_count ? notice_layout(262 + diary_h(), screen.height - TASKBAR_H - 20, &count) + 8 : 266 + diary_h();
}

static void panel_rect(int *x, int *y, int *w, int *h) {
    *w = panel == TRAY_CLOCK ? CLOCK_W : panel == TRAY_QUICK || panel == TRAY_VOLUME ? 300 : 260;
    *h = panel == TRAY_LAYOUT ? 52 + layouts_count * 30 : panel == TRAY_CLOCK ? clock_h() : panel == TRAY_VOLUME ? 84 + (sound_card ? mix_h() : 0) : panel == TRAY_QUICK ? QUICK_H : 60 + net_lines * 20 + 10;
    *x = screen.width - *w - 8;
    *y = beside_bar(*h, 6);
}

static void touch_panel(void) {
    if (!panel) return;
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    touch_card(x, y, w, h);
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
        diary_read();
        char now[20];
        format_time(local_time(), now);
        cal_year = atoi(now);
        cal_month = atoi(now + 5);
        notice_unread = 0;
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

/* Super+Space: the kernel has switched. Say to what, and remember it. */
static void layout_switched(void) {
    tray_refresh();
    key_layout_use(layouts_used[layout_now].name);
    if (locked_now()) return;
    if (panel != TRAY_LAYOUT) {
        close_panel();
        panel = TRAY_LAYOUT;
    }
    panel_until = uptime_ms() + 1500;
    touch_panel();
    touch_taskbar();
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

static void draw_volume(canvas *v, int x, int y, int w) {
    char text[30];
    snprintf(text, sizeof(text), "Volume %d%%", volume);
    text_at(v, x + 16, y + 12, text, UI_DARK);
    draw_card_button(v, x + w - 84, y + 8, 70, 24, muted ? "Unmute" : "Mute", muted);
    draw_slider(v, x + 16, y + 46, w - 32, volume, muted);
}

static void draw_quick(canvas *v, int x, int y, int w) {
    static const char *NAMES[] = {"Network", "Night light", "Dark colours", "Do not disturb", "Lock", "Part of the screen", "Themes", "All settings"};
    static const int ICONS[] = {ICON_NETWORK, ICON_SCREEN, ICON_RDX, ICON_INFO, ICON_LOCK, ICON_PICTURE, ICON_PAINT, ICON_CONTROL};
    const char *says[] = {net_lines ? net_text[0] : "", night == 0 ? "Off" : night == 1 ? "On" : "In the evenings", ui_theme_dark() ? "On" : "Off", focus_until ? "Focus time" : quiet ? "On" : "Off", "", "Save a picture", ui_color_name(ui_theme_accent()), ""};
    int on[] = {net_up, night != 0, ui_theme_dark(), is_quiet(), 0, 0, 0, 0};
    for (int i = 0; i < QUICK_COUNT; i++) {
        int tx, ty, tw, th, px, py, pw, ph;
        quick_rect(i, &tx, &ty, &tw, &th);
        panel_rect(&px, &py, &pw, &ph);
        int lit = inside(pointer_x, pointer_y, px + tx, py + ty, tw, th);
        if (on[i]) ui_box(v, x + tx, y + ty, tw, th, 5, ui_accent(lit ? 0x57A3E4 : 0x4A97DB), ui_accent(lit ? 0x2F7CC8 : 0x276FB8));
        else ui_surface(v, x + tx, y + ty, tw, th, 5, lit ? 0xEAF4FC : 0xF4F7FA, lit ? 0xCFE5F7 : 0xE2E8EF);
        ui_frame(v, x + tx, y + ty, tw, th, 5, on[i] ? ui_accent(0x1F5C9C) : ui_theme(0xB4C1D0));
        ui_icon(v, x + tx + 10, y + ty + 7, 20, ICONS[i]);
        if (says[i][0]) ui_text_fit(v, x + tx + 36, y + ty + 9, tw - 42, says[i], UI_SIZE, 0, on[i] ? ui_accent(0xE3F0FB) : UI_GREY);
        ui_text_fit(v, x + tx + 10, y + ty + 34, tw - 16, NAMES[i], UI_SIZE, 1, on[i] ? 0xFFFFFF : UI_DARK);
    }
    if (sound_card) draw_volume(v, x, y + QUICK_H - 84, w);
    else text_at(v, x + 16, y + QUICK_H - 50, "No sound card", UI_GREY);
}

static void draw_panel(canvas *v, int ox, int oy) {
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    x += ox;
    y += oy;
    draw_card(v, x, y, w, h);
    char text[60];
    if (panel == TRAY_VOLUME) {
        if (!sound_card) {
            text_at(v, x + 16, y + 34, "No sound card", UI_GREY);
            return;
        }
        draw_volume(v, x, y, w);
        draw_mix(v, x, y + 84, w);
    } else if (panel == TRAY_QUICK) {
        draw_quick(v, x, y, w);
    } else if (panel == TRAY_LAYOUT) {
        for (int i = 0; i < layouts_count; i++) {
            int ry = y + 8 + i * 30;
            if (i == layout_now) draw_pick(v, x + 6, ry, w - 12, 28);
            else if (inside(pointer_x - (x - ox) + x, pointer_y - (y - oy) + y, x + 6, ry, w - 12, 28)) ui_frame(v, x + 6, ry, w - 12, 28, 4, ui_theme(0xB4C1D0));
            ui_text(v, x + 16, ry + 6, layouts_used[i].brief, UI_SIZE, 1, UI_ACCENT);
            ui_text_fit(v, x + 50, ry + 6, w - 66, layouts_used[i].title, UI_SIZE, 0, UI_DARK);
        }
        draw_card_button(v, x + 16, y + h - 38, w - 32, 28, "Keyboard settings", 0);
    } else if (panel == TRAY_NETWORK) {
        for (int i = 0; i < net_lines; i++) ui_text(v, x + 16, y + 14 + i * 20, net_text[i], UI_SIZE, !i, i ? UI_GREY : UI_DARK);
        draw_card_button(v, x + 16, y + h - 40, w - 32, 28, "Network settings", 0);
    } else {
        char now[20];
        format_time(local_time(), now);
        int year = atoi(now), month = atoi(now + 5), today = atoi(now + 8);
        snprintf(text, sizeof(text), "%s %d", MONTHS[cal_month - 1], cal_year);
        ui_text(v, x + (w - ui_text_width(text, 14, 1)) / 2, y + 13, text, 14, 1, UI_DARK);
        draw_card_button(v, x + 12, y + 9, 26, 26, "<", 0);
        draw_card_button(v, x + w - 38, y + 9, 26, 26, ">", 0);
        static const char *NAMES[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
        for (int i = 0; i < 7; i++) text_middle(v, x + 12 + i * 45, 45, y + 46, NAMES[i], UI_GREY);
        ui_box(v, x + 14, y + 64, w - 28, 1, 0, UI_LINE, UI_LINE);
        int first = weekday(cal_year, cal_month, 1), days = days_in(cal_year, cal_month);
        for (int day = 1; day <= days; day++) {
            int cell = first + day - 1, cx = x + 12 + cell % 7 * 45, cy = y + 68 + cell / 7 * 26;
            if (day == today && cal_month == month && cal_year == year) draw_pick(v, cx + 7, cy - 1, 31, 24);
            snprintf(text, sizeof(text), "%d", day);
            text_middle(v, cx, 45, cy + 3, text, cell % 7 >= 5 ? ui_theme(0x8A5A6A) : UI_DARK);
            unsigned mark = diary_mark(day_number(cal_year, cal_month, day));
            if (mark) ui_box(v, cx + 19, cy + 19, 7, 3, 1, mark, mark);
        }
        if (diary_count) draw_diary(v, x, y + 228, w);
        int ny = y + 230 + diary_h();
        ui_box(v, x + 12, ny, w - 24, 1, 0, UI_LINE, UI_LINE);
        text_at(v, x + 16, ny + 10, notice_count ? "Notifications" : "No notifications", notice_count ? UI_DARK : UI_GREY);
        if (notice_count) text_right(v, x + w - 16, ny + 10, "Clear", UI_ACCENT);
        int count, py = y - oy + 262 + diary_h();
        notice_layout(py, y - oy + h - 4, &count);
        draw_notice_rows(v, x - ox, w, count, ox, oy);
    }
}

static void panel_volume_to(int px) {
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    if (panel_dragging > 1) {
        int i = panel_dragging - 2;
        if (i < mix_count) mix_set(i, (px - x - 54) * 100 / (w - 76), 0), touch_panel();
        return;
    }
    int to = (px - x - 16) * 100 / (w - 32);
    if (to < 0) to = 0;
    if (to > 100) to = 100;
    if (to != volume || muted) {
        set_volume(to, 0);
        touch_panel();
    }
}

static void lock_screen(void);
static void snip_start(void);
static void theme_changed(void);

static void quick_press(int what) {
    char text[4];
    switch (what) {
    case QUICK_NIGHT:
        night = (night + 1) % 3;
        snprintf(text, sizeof(text), "%d", night);
        gui_setting_set("night", text);
        touched(0, 0, screen.width, screen.height);
        return;
    case QUICK_DARK:
        gui_setting_set("dark", ui_theme_dark() ? "0" : "1");
        theme_changed();
        return;
    case QUICK_QUIET:
        quiet = !is_quiet();
        if (focus_until) focus_until = 0, gui_setting_set("focus_until", NULL);
        gui_setting_set("quiet", quiet ? "1" : "0");
        return;
    }
    close_panel();
    if (what == QUICK_NETWORK) launch("control network");
    else if (what == QUICK_ALL) launch("control");
    else if (what == QUICK_THEMES) launch("control themes");
    else if (what == QUICK_LOCK) lock_screen();
    else if (what == QUICK_SHOT) snip_start();
}

/* A press while a panel is open: 1 if it was for the panel. */
static int panel_press(int px, int py) {
    int x, y, w, h;
    panel_rect(&x, &y, &w, &h);
    if (!inside(px, py, x, y, w, h)) {
        if (!on_bar(py)) close_panel();
        return 0;
    }
    panel_until = 0;
    if (panel == TRAY_QUICK) {
        for (int i = 0; i < QUICK_COUNT; i++) {
            int tx, ty, tw, th;
            quick_rect(i, &tx, &ty, &tw, &th);
            if (!inside(px, py, x + tx, y + ty, tw, th)) continue;
            quick_press(i);
            touch_panel();
            return 1;
        }
        y += QUICK_H - 84; /* (the volume, as in its own panel) */
    }
    if (panel == TRAY_VOLUME || panel == TRAY_QUICK) {
        if (inside(px, py, x + w - 84, y + 8, 70, 24)) set_volume(volume, !muted);
        else if (panel == TRAY_VOLUME && py >= y + 84) {
            if (sound_card) panel_dragging = mix_press(px - x, py - y - 84, w) + 2;
            if (panel_dragging == 1) panel_dragging = 0;
        } else if (sound_card && py > y + 40) {
            panel_dragging = 1;
            panel_volume_to(px);
        }
    } else if (panel == TRAY_LAYOUT) {
        int i = (py - y - 8) / 30;
        close_panel();
        if (py >= y + h - 38) launch("control input");
        else if (py >= y + 8 && i < layouts_count) key_layout_use(layouts_used[i].name);
        tray_refresh();
        return 1;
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
    } else if (py < y + 230 + diary_h()) { /* a day, or what is on today */
        int cell = (py - y - 68) / 26 * 7 + (px - x - 12) / 45, day = cell - weekday(cal_year, cal_month, 1) + 1, year = cal_year, month = cal_month;
        char command[40];
        if (py >= y + 228) date_of_day(agenda_now() / 1440, &year, &month, &day);
        else if (py < y + 68 || px < x + 12 || px >= x + 12 + 7 * 45 || day < 1 || day > days_in(cal_year, cal_month)) return 1;
        snprintf(command, sizeof(command), "calendar %04d-%02d-%02d", year, month, day);
        close_panel();
        launch(command);
        return 1;
    } else if (py >= y + 232 + diary_h() && py < y + 262 + diary_h() && px >= x + w - 64) {
        touch_panel();
        while (notice_count) put_notice_away(notices[0].number);
    } else if (py >= y + 262 + diary_h()) {
        int count;
        notice_layout(y + 262 + diary_h(), y + h - 4, &count);
        notice_rows_press(x, w, count, px, py);
    }
    touch_panel();
    return 1;
}

static void draw_tray(canvas *v, int ox, int oy) {
    int y = bar_place() + oy, x = screen.width + ox - TRAY_STRIP, mid = y + TASKBAR_H / 2;
    int over = on_bar(pointer_y) ? tray_hit(pointer_x) : TRAY_NOTHING;
    ui_box(v, x + 1, y + 1, TRAY_STRIP - 1, TASKBAR_H - 1, 0, over == TRAY_SHOW ? 0x80FFFFFF : 0xD0FFFFFF, over == TRAY_SHOW ? 0xB0FFFFFF : 0xE8FFFFFF);
    ui_box(v, x, y + 1, 1, TASKBAR_H - 1, 0, 0x60081426, 0x60081426);
    x -= TRAY_CLOCK_W;
    if (over == TRAY_CLOCK || panel == TRAY_CLOCK) draw_glow(v, x, y + 3, TRAY_CLOCK_W - 2, TASKBAR_H - 6, panel == TRAY_CLOCK);
    /* The time (in the time zone set in the Control panel) and the date. */
    char now[20], text[24];
    clock_text(text, sizeof(text), 0);
    text_on_glass(v, x + (TRAY_CLOCK_W - text_w(text)) / 2, y + 5, TRAY_CLOCK_W, text, UI_LIGHT);
    format_time(local_time(), now);
    int year = atoi(now), month = atoi(now + 5), day = atoi(now + 8);
    static const char *DAY_NAMES[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    if (month >= 1 && month <= 12) {
        snprintf(text, sizeof(text), "%s %d ", DAY_NAMES[weekday(year, month, day)], day);
        size_t n = strlen(text);
        memcpy(text + n, MONTHS[month - 1], 3);
        text[n + 3] = 0;
        text_on_glass(v, x + (TRAY_CLOCK_W - text_w(text)) / 2, y + 20, TRAY_CLOCK_W, text, UI_LIGHT);
    }
    if (notice_unread) ui_box(v, x + 5, y + 6, 8, 8, 4, 0xFFD777, 0xF0962A);
    x -= TRAY_ICON_W;
    if (over == TRAY_VOLUME || panel == TRAY_VOLUME) draw_glow(v, x, y + 3, TRAY_ICON_W, TASKBAR_H - 6, panel == TRAY_VOLUME);
    draw_speaker(v, x + 7, mid - 8, UI_LIGHT);
    x -= TRAY_ICON_W;
    if (over == TRAY_NETWORK || panel == TRAY_NETWORK) draw_glow(v, x, y + 3, TRAY_ICON_W, TASKBAR_H - 6, panel == TRAY_NETWORK);
    draw_network(v, x + 8, mid - 7, UI_LIGHT);
    x -= TRAY_ICON_W;
    if (over == TRAY_QUICK || panel == TRAY_QUICK) draw_glow(v, x, y + 3, TRAY_ICON_W, TASKBAR_H - 6, panel == TRAY_QUICK);
    for (int i = 0; i < 3; i++) { /* three little sliders */
        int ly = mid - 5 + i * 5;
        ui_box(v, x + 8, ly, 16, 1, 0, UI_LIGHT, UI_LIGHT);
        ui_box(v, x + (i == 1 ? 17 : 10 + i), ly - 1, 3, 3, 0, is_quiet() || night ? 0xFFD777 : UI_LIGHT, is_quiet() || night ? 0xFFD777 : UI_LIGHT);
    }
    if (layouts_count > 1) {
        const char *brief = layouts_used[layout_now].brief;
        x -= TRAY_LAYOUT_W;
        if (over == TRAY_LAYOUT || panel == TRAY_LAYOUT) draw_glow(v, x, y + 3, TRAY_LAYOUT_W, TASKBAR_H - 6, panel == TRAY_LAYOUT);
        text_on_glass(v, x + (TRAY_LAYOUT_W - text_w(brief)) / 2, mid - 8, TRAY_LAYOUT_W, brief, UI_LIGHT);
    }
    x -= DESKS * TRAY_DESK_W;
    if (rec_client >= 0) draw_record(v, x - TRAY_RECORD_W, y, over == TRAY_RECORD);
    if (mic_users[0]) draw_mic(v, x - (rec_client >= 0 ? TRAY_RECORD_W : 0) - TRAY_MIC_W, y, over == TRAY_MIC);
    for (int i = 0; i < DESKS; i++) {
        int used = 0;
        for (int k = 0; k < window_count; k++) used |= windows[order[k]].desk == i;
        int cx = x + i * TRAY_DESK_W;
        if (i == desk || over == TRAY_DESK + i) draw_glow(v, cx + 1, mid - 10, TRAY_DESK_W - 2, 20, i == desk);
        char digit[2] = {(char)('1' + i), 0};
        text_on_glass(v, cx + (TRAY_DESK_W - text_w(digit)) / 2, mid - 8, TRAY_DESK_W, digit, i == desk || used ? UI_LIGHT : 0x9FB3CC);
    }
}

static void tray_click(int what) {
    if (what == TRAY_RECORD) {
        record_stop();
        return;
    }
    if (what == TRAY_MIC) what = TRAY_VOLUME;
    if (what == TRAY_SHOW) show_desktop();
    else if (what >= TRAY_DESK) show_desk(what - TRAY_DESK);
    else if (what != TRAY_NOTHING) open_panel(what);
}
