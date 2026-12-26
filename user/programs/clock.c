/* clock - the time here and in other cities, alarms, a timer and a
   stopwatch. Alarms and the timer ring while this window is open (it may
   be minimised). 1 to 4 choose the page, space starts and stops. */
#include "gui.h"
#include "ui.h"
#include "worldtime.h"

#define W 520
#define H 440
#define TABS_H 44

enum { WORLD, ALARMS, TIMER, STOPWATCH, PAGES };
static const char *PAGE_NAMES[PAGES] = {"World clock", "Alarms", "Timer", "Stopwatch"};

static gui_window *win;
static int page, mouse_x, mouse_y, clicked; /* clicked: the button was pressed at the mouse's place just now */

static int over(int x, int y, int w, int h) { return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h; }

/* A button: draws it, and says whether it was just clicked. */
static int button(int x, int y, int w, int h, const char *label, int state) {
    int lit = over(x, y, w, h);
    ui_button(&win->pixels, x, y, w, h, label, state | (lit ? UI_LIT : 0));
    return clicked && lit && !(state & UI_OFF);
}

static void middle(int x, int w, int y, const char *text, int size, int bold, unsigned color) {
    ui_text(&win->pixels, x + (w - ui_text_width(text, size, bold)) / 2, y, text, size, bold, color);
}

/* ---------------------------------------------------------------- ringing */

static char ringing[80];  /* what for; "" silence */
static int card = -1;
static unsigned tone_at;

static int ring_asked;    /* the notification with its buttons */
static u64 again_at;      /* when it rings again (uptime_ms), or 0 */
static char again_for[80];

static void ring(const char *what) {
    snprintf(ringing, sizeof(ringing), "%s", what);
    char text[120];
    snprintf(text, sizeof(text), "%s\nIt rings until you stop it.", what);
    ring_asked = gui_ask(text, "Stop|Again in 5 minutes", NULL);
    card = sound_open(8000);
    tone_at = 0;
}

static void hush(void) {
    ringing[0] = 0;
    if (card >= 0) sound_close(card);
    card = -1;
}

/* Four short beeps, then a rest, over and over. */
static void ring_feed(void) {
    if (!ringing[0] || card < 0) return;
    if (tone_at > 8000 * 60) { /* (after a minute it gives up) */
        hush();
        return;
    }
    for (;;) {
        short out[512];
        for (int i = 0; i < 256; i++) {
            unsigned at = (tone_at + (unsigned)i) % 8000, beep = at / 1000;
            int into = (int)(at % 1000), loud = beep < 4 && into < 600 ? (into < 60 ? into * 100 : into > 500 ? (600 - into) * 60 : 6000) : 0;
            int wave = (int)((tone_at + (unsigned)i) * 880 % 8000); /* a triangle, 880 times a second */
            int v = wave < 2000 ? wave : wave < 6000 ? 4000 - wave : wave - 8000;
            out[2 * i] = out[2 * i + 1] = (short)(v * loud / 2000);
        }
        int took = sound_write(card, out, 256);
        if (took <= 0) return;
        tone_at += (unsigned)took;
        if (took < 256) return;
    }
}

/* ---------------------------------------------------------------- the world */

#define SHOWN_MAX 5
static int shown[SHOWN_MAX], shown_count, picking, pick_first;

static void save_cities(void) {
    char text[120] = "";
    for (int i = 0; i < shown_count; i++) {
        if (i) strcat(text, ",");
        strcat(text, city_name(shown[i]));
    }
    gui_setting_set("clock_cities", text);
}

static void load_cities(void) {
    char text[200];
    if (gui_setting("clock_cities", text, sizeof(text)) != 0) strcpy(text, "London,New York,Tokyo");
    for (char *p = text; p && *p && shown_count < SHOWN_MAX;) {
        char *comma = strchr(p, ',');
        if (comma) *comma = 0;
        int c = city_find(p);
        if (c >= 0) shown[shown_count++] = c;
        p = comma ? comma + 1 : NULL;
    }
}

/* Sines of whole minutes of a turn (60 to a turn), times 1000. */
static int sine60(int i) {
    static const short QUARTER[] = {0, 105, 208, 309, 407, 500, 588, 669, 743, 809, 866, 914, 951, 978, 995, 1000};
    i = ((i % 60) + 60) % 60;
    return i <= 15 ? QUARTER[i] : i <= 30 ? QUARTER[30 - i] : i <= 45 ? -QUARTER[i - 30] : -QUARTER[60 - i];
}

static void hand(int cx, int cy, int length, int minute, int thick, unsigned color) {
    draw_line(&win->pixels, cx, cy, cx + sine60(minute) * length / 1000, cy - sine60(minute + 15) * length / 1000, thick, color);
}

static void face(int cx, int cy, int r, u64 seconds, int with_seconds) {
    canvas *c = &win->pixels;
    int h = (int)(seconds / 3600 % 24), m = (int)(seconds / 60 % 60), s = (int)(seconds % 60), night = h < 7 || h >= 19;
    for (int i = 5; i > 0; i--) ui_box(c, cx - r - i, cy - r - i + 2, 2 * (r + i), 2 * (r + i), r + i, 0xF0000000, 0xF0000000); /* (a round shadow) */
    ui_box(c, cx - r, cy - r, 2 * r, 2 * r, r, 0x9FB2C8, 0x51657F);
    int in = r - (r > 60 ? 5 : 3);
    ui_box(c, cx - in, cy - in, 2 * in, 2 * in, in, night ? 0x24344D : 0xFFFFFF, night ? 0x101A2A : 0xE4ECF5);
    unsigned ink = night ? 0xDCE8F4 : 0x24344D;
    for (int i = 0; i < 60; i += r > 60 ? 1 : 5) {
        int out = in - 4, len = i % 5 ? 3 : r / 8;
        draw_line(c, cx + sine60(i) * out / 1000, cy - sine60(i + 15) * out / 1000, cx + sine60(i) * (out - len) / 1000, cy - sine60(i + 15) * (out - len) / 1000,
                  i % 15 ? 1 : 2, ink);
    }
    hand(cx, cy, in * 55 / 100, h % 12 * 5 + m / 12, r > 60 ? 5 : 3, ink);
    hand(cx, cy, in * 82 / 100, m, r > 60 ? 3 : 2, ink);
    if (with_seconds) hand(cx, cy, in * 86 / 100, s, 1, 0xD8483A);
    ui_box(c, cx - 4, cy - 4, 8, 8, 4, 0xD8483A, 0xB02C20);
}

static void draw_world(void) {
    canvas *c = &win->pixels;
    u64 here = local_time(), utc = time_now();
    char text[40], date[60];
    static const char *DAYS[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
    static const char *MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    if (picking) {
        ui_text(c, 20, TABS_H + 14, "Which city?", 15, 1, UI_INK);
        if (button(W - 100, TABS_H + 10, 80, 26, "Never mind", 0)) picking = 0;
        for (int i = 0; i < 39 && pick_first + i < city_count(); i++) {
            int x = 16 + i % 3 * 164, y = TABS_H + 48 + i / 3 * 25;
            if (over(x, y, 160, 24)) {
                ui_pick(c, x, y, 160, 24, 1);
                if (clicked) {
                    if (shown_count < SHOWN_MAX) shown[shown_count++] = pick_first + i;
                    save_cities();
                    picking = 0;
                }
            }
            ui_text(c, x + 10, y + 4, city_name(pick_first + i), UI_SIZE, 0, UI_INK);
        }
        if (pick_first + 39 < city_count()) {
            if (button(W - 100, H - 36, 80, 26, "More", 0)) pick_first += 39;
        } else if (pick_first && button(W - 100, H - 36, 80, 26, "Back", 0)) pick_first = 0;
        return;
    }
    face(110, TABS_H + 112, 84, here, 1);
    format_time(here, text);
    int year = atoi(text), month = atoi(text + 5), day = atoi(text + 8);
    ui_text(c, 220, TABS_H + 54, text + 11, 44, 0, UI_INK);
    snprintf(date, sizeof(date), "%s, %d %s %d", DAYS[day_of_week(year, month, day)], day, MONTHS[month - 1], year);
    ui_text(c, 222, TABS_H + 114, date, 15, 0, UI_FAINT);
    if (button(222, TABS_H + 146, 96, 28, "Add a city", shown_count == SHOWN_MAX ? UI_OFF : 0)) picking = 1, pick_first = 0;
    ui_box(c, 16, TABS_H + 212, W - 32, 1, 0, UI_RULE, UI_RULE);
    for (int i = 0; i < shown_count; i++) {
        int x = 12 + i * 100, y = TABS_H + 222;
        u64 there = utc + (u64)((i64)city_minutes(shown[i], utc) * 60);
        if (over(x, y, 96, 164)) {
            ui_pick(c, x, y, 96, 164, 0);
            if (over(x + 74, y + 2, 20, 20)) ui_box(c, x + 74, y + 3, 19, 19, 3, 0xE4705F, 0xB93222);
            ui_text(c, x + 79, y + 4, "\xC3\x97", 15, 0, over(x + 74, y + 2, 20, 20) ? 0xFFFFFF : UI_FAINT);
            if (clicked && over(x + 74, y + 2, 20, 20)) {
                for (int k = i; k < shown_count - 1; k++) shown[k] = shown[k + 1];
                shown_count--;
                save_cities();
                return;
            }
        }
        face(x + 48, y + 56, 32, there, 0);
        format_time(there, text);
        text[16] = 0;
        middle(x, 96, y + 96, text + 11, 17, 1, UI_INK);
        middle(x, 96, y + 119, city_name(shown[i]), 12, 0, UI_INK);
        int apart = (int)(there / 86400) - (int)(here / 86400);
        middle(x, 96, y + 137, apart > 0 ? "tomorrow" : apart < 0 ? "yesterday" : "today", 11, 0, UI_FAINT);
    }
}

/* ---------------------------------------------------------------- alarms */

#define ALARM_MAX 6
static struct { int minute, on; } alarm[ALARM_MAX]; /* minute of the day */
static int alarm_count, new_minute = 7 * 60 + 30;
static u64 alarm_looked; /* the minute they were last compared with */

static void save_alarms(void) {
    char text[100];
    size_t at = 0;
    text[0] = 0;
    for (int i = 0; i < alarm_count; i++) at += (size_t)snprintf(text + at, sizeof(text) - at, "%d:%d ", alarm[i].minute, alarm[i].on);
    gui_setting_set("clock_alarms", text);
}

static void load_alarms(void) {
    char text[100];
    if (gui_setting("clock_alarms", text, sizeof(text)) != 0) return;
    for (char *p = text; *p >= '0' && *p <= '9' && alarm_count < ALARM_MAX;) {
        char *colon = strchr(p, ':'), *space = strchr(p, ' ');
        if (!colon || !space) break;
        alarm[alarm_count].minute = atoi(p) % 1440;
        alarm[alarm_count++].on = atoi(colon + 1) != 0;
        p = space + 1;
    }
}

static void look_at_alarms(void) {
    if (again_at && uptime_ms() >= again_at && !ringing[0]) {
        again_at = 0;
        ring(again_for);
    }
    u64 minute = local_time() / 60;
    if (minute == alarm_looked) return;
    alarm_looked = minute;
    for (int i = 0; i < alarm_count; i++)
        if (alarm[i].on && (u64)alarm[i].minute == minute % 1440) {
            char text[40];
            snprintf(text, sizeof(text), "Alarm: it is %02d:%02d", alarm[i].minute / 60, alarm[i].minute % 60);
            if (!ringing[0]) ring(text);
        }
}

/* Two numbers with + and - above and below them. */
static void number_wheel(int x, int y, int *value, int step, int all) {
    canvas *c = &win->pixels;
    char text[8];
    int part = step == 1 ? *value % 60 : *value / step;
    if (button(x, y, 64, 24, "+", 0)) *value = (*value + step) % all;
    snprintf(text, sizeof(text), "%02d", part);
    ui_surface(c, x, y + 28, 64, 52, 4, 0xFFFFFF, 0xF1F5FA);
    ui_edge(c, x, y + 28, 64, 52, 4, 0x9FB2C8);
    middle(x, 64, y + 34, text, 34, 0, UI_INK);
    if (button(x, y + 84, 64, 24, "\xE2\x88\x92", 0)) *value = (*value + all - step) % all;
}

static void draw_alarms(void) {
    canvas *c = &win->pixels;
    ui_text(c, 24, TABS_H + 18, "A new alarm", 15, 1, UI_INK);
    number_wheel(24, TABS_H + 48, &new_minute, 60, 1440);
    ui_text(c, 94, TABS_H + 82, ":", 34, 0, UI_INK);
    int hour = new_minute / 60, minute = new_minute % 60; /* (the minutes go round without the hour) */
    int was = minute;
    number_wheel(110, TABS_H + 48, &minute, 1, 60);
    if (minute != was) new_minute = hour * 60 + minute;
    if (over(110, TABS_H + 48, 64, 108)) ui_text(c, 24, TABS_H + 164, "The wheel changes it by five", 11, 0, UI_FAINT);
    if (button(24, TABS_H + 186, 150, 30, "Set the alarm", UI_ON | (alarm_count == ALARM_MAX ? UI_OFF : 0))) {
        alarm[alarm_count].minute = new_minute;
        alarm[alarm_count++].on = 1;
        alarm_looked = local_time() / 60;
        save_alarms();
    }
    ui_paragraph(c, 24, TABS_H + 240, 170, "Alarms ring while the clock is open; it can be minimised.", 12, UI_FAINT);
    ui_box(c, 212, TABS_H + 16, 1, H - TABS_H - 32, 0, UI_RULE, UI_RULE);
    if (!alarm_count) ui_text(c, 236, TABS_H + 24, "No alarms yet", UI_SIZE, 0, UI_FAINT);
    for (int i = 0; i < alarm_count; i++) {
        int y = TABS_H + 16 + i * 58;
        char text[10];
        ui_surface(c, 230, y, W - 250, 50, 5, 0xFFFFFF, 0xF4F7FB);
        ui_edge(c, 230, y, W - 250, 50, 5, 0xC3CFDD);
        snprintf(text, sizeof(text), "%02d:%02d", alarm[i].minute / 60, alarm[i].minute % 60);
        ui_text(c, 246, y + 9, text, 26, 0, alarm[i].on ? UI_INK : ui_theme(0xA9B4C2));
        if (button(W - 160, y + 12, 56, 26, alarm[i].on ? "On" : "Off", alarm[i].on ? UI_ON : 0)) {
            alarm[i].on = !alarm[i].on;
            save_alarms();
        }
        if (button(W - 96, y + 12, 66, 26, "Remove", 0)) {
            for (int k = i; k < alarm_count - 1; k++) alarm[k] = alarm[k + 1];
            alarm_count--;
            save_alarms();
            return;
        }
    }
}

/* ---------------------------------------------------------------- the timer and the stopwatch */

static int timer_set = 5 * 60; /* seconds */
static i64 timer_left = 5 * 60 * 1000;
static u64 timer_end; /* uptime when it is over; 0: not running */

static u64 watch_from; /* uptime it was started at; 0: not running */
static u64 watch_before;
static u64 laps[8];
static int lap_count;

static u64 watch_time(void) { return watch_before + (watch_from ? uptime_ms() - watch_from : 0); }

static void timer_look(void) {
    if (!timer_end) return;
    timer_left = (i64)timer_end - (i64)uptime_ms();
    if (timer_left > 0) return;
    timer_end = 0;
    timer_left = (i64)timer_set * 1000;
    ring("The timer is over");
}

static void timer_toggle(void) {
    if (timer_end) timer_end = 0;
    else if (timer_left > 0) timer_end = uptime_ms() + (u64)timer_left;
}

static void draw_timer(void) {
    canvas *c = &win->pixels;
    char text[24];
    int s = (int)((timer_left + 999) / 1000);
    int cx = W / 2, cy = TABS_H + 120, r = 92;
    ui_surface(c, cx - r, cy - r, 2 * r, 2 * r, r, 0xDCE5EF, 0xC3CFDD);
    if (timer_set > 0) /* the part of the ring that is left */
        for (int i = 0; i < 240; i++) {
            if ((i64)i * timer_set * 1000 >= timer_left * 240) break;
            int a = sine60(i / 4), b = sine60(i / 4 + 1), p = sine60(i / 4 + 15), q = sine60(i / 4 + 16);
            int sx = a + (b - a) * (i % 4) / 4, sy = p + (q - p) * (i % 4) / 4;
            ui_box(c, cx + sx * (r - 7) / 1000 - 5, cy - sy * (r - 7) / 1000 - 5, 10, 10, 5, ui_accent(0x3F8CD6), ui_accent(0x2C78C4));
        }
    ui_surface(c, cx - r + 14, cy - r + 14, 2 * r - 28, 2 * r - 28, r - 14, 0xFFFFFF, 0xF1F5FA);
    if (s >= 3600) snprintf(text, sizeof(text), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(text, sizeof(text), "%02d:%02d", s / 60, s % 60);
    middle(cx - r, 2 * r, cy - 24, text, s >= 3600 ? 32 : 42, 0, UI_INK);
    static const struct { const char *label; int seconds; } ADD[] = {{"+ 10 s", 10}, {"+ 1 min", 60}, {"+ 5 min", 300}, {"+ 30 min", 1800}};
    for (int i = 0; i < 4; i++)
        if (button(70 + i * 98, TABS_H + 232, 88, 28, ADD[i].label, timer_end ? UI_OFF : 0) && timer_set + ADD[i].seconds < 86400) {
            timer_set += ADD[i].seconds;
            timer_left = (i64)timer_set * 1000;
        }
    if (button(W / 2 - 130, TABS_H + 280, 124, 38, timer_end ? "Pause" : "Start", UI_ON | (timer_left <= 0 ? UI_OFF : 0))) timer_toggle();
    if (button(W / 2 + 6, TABS_H + 280, 124, 38, timer_left == (i64)timer_set * 1000 ? "Set to zero" : "Start again", 0)) {
        if (timer_left == (i64)timer_set * 1000) timer_set = 0;
        timer_left = (i64)timer_set * 1000;
        timer_end = 0;
    }
}

static void watch_words(u64 ms, char *out, size_t max) {
    if (ms >= 3600000) snprintf(out, max, "%d:%02d:%02d.%d", (int)(ms / 3600000), (int)(ms / 60000 % 60), (int)(ms / 1000 % 60), (int)(ms / 100 % 10));
    else snprintf(out, max, "%02d:%02d.%d", (int)(ms / 60000), (int)(ms / 1000 % 60), (int)(ms / 100 % 10));
}

static void watch_toggle(void) {
    if (watch_from) {
        watch_before = watch_time();
        watch_from = 0;
    } else {
        watch_from = uptime_ms();
    }
}

static void draw_stopwatch(void) {
    canvas *c = &win->pixels;
    char text[32], line[60];
    u64 now = watch_time();
    watch_words(now, text, sizeof(text));
    ui_text(c, W / 2 - 100, TABS_H + 30, text, 54, 0, UI_INK); /* (from a fixed place: it does not dance) */
    if (button(W / 2 - 192, TABS_H + 118, 120, 36, watch_from ? "Stop" : "Start", UI_ON)) watch_toggle();
    if (button(W / 2 - 60, TABS_H + 118, 120, 36, "Lap", watch_from ? 0 : UI_OFF)) {
        memmove(laps + 1, laps, sizeof(laps) - sizeof(laps[0]));
        laps[0] = now;
        lap_count++;
    }
    if (button(W / 2 + 72, TABS_H + 118, 120, 36, "Clear", now ? 0 : UI_OFF)) {
        watch_from = watch_before = 0;
        lap_count = 0;
    }
    for (int i = 0; i < lap_count && i < 7; i++) {
        int y = TABS_H + 176 + i * 28;
        u64 before = i + 1 < lap_count && i < 7 ? laps[i + 1] : 0;
        ui_surface(c, 68, y, W - 136, 27, 0, i & 1 ? 0xF6F9FC : 0xFFFFFF, i & 1 ? 0xF6F9FC : 0xFFFFFF);
        snprintf(line, sizeof(line), "Lap %d", lap_count - i);
        ui_text(c, 84, y + 6, line, UI_SIZE, 0, UI_FAINT);
        watch_words(laps[i] - before, line, sizeof(line));
        ui_text(c, 210, y + 6, line, UI_SIZE, 1, UI_INK);
        watch_words(laps[i], line, sizeof(line));
        ui_text(c, W - 84 - ui_text_width(line, UI_SIZE, 0), y + 6, line, UI_SIZE, 0, UI_FAINT);
    }
}

/* ---------------------------------------------------------------- the window */

static void draw(void) {
    canvas *c = &win->pixels;
    ui_box(c, 0, 0, W, H, 0, UI_PANEL, UI_PANEL);
    ui_toolbar(c, 0, 0, W, TABS_H);
    for (int i = 0; i < PAGES; i++)
        if (button(12 + i * 126, 8, 118, 28, PAGE_NAMES[i], page == i ? UI_ON : 0)) page = i, picking = 0, clicked = 0;
    if (page == WORLD) draw_world();
    if (page == ALARMS) draw_alarms();
    if (page == TIMER) draw_timer();
    if (page == STOPWATCH) draw_stopwatch();
    if (ringing[0]) {
        ui_card(c, W / 2 - 160, H / 2 - 60, 320, 120);
        ui_icon(c, W / 2 - 144, H / 2 - 42, 40, ICON_CLOCK);
        ui_text(c, W / 2 - 92, H / 2 - 32, ringing, 16, 1, UI_INK);
        if (button(W / 2 - 60, H / 2 + 14, 120, 32, "Stop ringing", UI_ON)) hush();
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("clock: the desktop is not running (date shows the time)\n");
        return 1;
    }
    for (int i = 0; argc > 1 && i < PAGES; i++)
        if (tolower((unsigned char)PAGE_NAMES[i][0]) == argv[1][0]) page = i;
    load_cities();
    load_alarms();
    alarm_looked = local_time() / 60;
    win = gui_window_new(W, H, "Clock");
    if (!win) return 1;
    gui_want_hover(win);
    int buttons = 0;
    u64 drawn = 0;
    for (;;) {
        look_at_alarms();
        timer_look();
        ring_feed();
        draw();
        if (clicked) { /* (with what the click changed) */
            clicked = 0;
            draw();
        }
        gui_update(win, 0, 0, W, H);
        drawn = local_time();
        gui_message m;
        int got = 0, wait = ringing[0] || (page == STOPWATCH && watch_from) ? 90 : 250;
        while ((got = gui_next(&m, wait)) == 0 && drawn == local_time() && wait == 250 && !timer_end) {}
        if (got < 0) break;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_ANSWER && m.a == ring_asked && ringing[0]) {
            if (m.b == 2) {
                strcpy(again_for, ringing);
                again_at = uptime_ms() + 5 * 60000;
            }
            hush();
        }
        if (m.type == MSG_KEY) {
            if (m.a >= '1' && m.a <= '4') page = m.a - '1', picking = 0;
            if (ringing[0]) hush();
            else if (m.a == ' ' && page == TIMER) timer_toggle();
            else if (m.a == ' ' && page == STOPWATCH) watch_toggle();
            if (m.a == 'q' || m.a == KEY_ESCAPE) break;
        }
        if (m.type == MSG_WHEEL && page == ALARMS) {
            int hour = new_minute / 60, minute = new_minute % 60;
            if (m.a < 100) hour = (hour + (m.c < 0 ? 1 : 23)) % 24;
            else if (m.a < 200) minute = (minute + (m.c < 0 ? 5 : 55)) % 60;
            new_minute = hour * 60 + minute;
        }
        if (m.type == MSG_MOUSE) {
            clicked = (m.c & ~buttons & MOUSE_LEFT) != 0;
            buttons = m.c;
            mouse_x = m.a;
            mouse_y = m.b;
        }
    }
    hush();
    gui_window_close(win);
    return 0;
}
