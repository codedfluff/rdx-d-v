/* desktop/diary.c - what the desktop knows of the calendar (part of
   desktop.c): days with something on them are marked in the clock's panel,
   today's things are listed there, and reminders come as notifications.
   Those from while the computer was off come when it is on again. */
#include "../agenda.h"

#define DIARY_ROWS 4
#define DIARY_SEEN home_path(".reminded") /* the minute up to which they were given */

static agenda diary;
static u64 diary_time, diary_people;     /* the files as they were read */
static i64 diary_size, diary_checked, diary_day;
static int diary_today[DIARY_ROWS + 1], diary_count; /* (one more: there are more) */

static struct { char title[48], text[200]; u64 at; } laters[8]; /* "In 10 minutes" */
static int later_count;

static void diary_later(const char *title, const char *text) {
    if (later_count == 8) return;
    snprintf(laters[later_count].title, sizeof(laters[0].title), "%s", title);
    snprintf(laters[later_count].text, sizeof(laters[0].text), "%s", text);
    laters[later_count++].at = uptime_ms() + 10 * 60 * 1000;
}

static void diary_remind(const agenda_event *e, i64 day, void *arg) {
    char when[40], text[200];
    i64 today = agenda_now() / 1440, apart = day - today;
    (void)arg;
    agenda_when(e, when, sizeof(when));
    int n = 0, y, m, d;
    if (e->birthday && !apart) n = snprintf(text, sizeof(text), "Today");
    else if (apart == 0) n = snprintf(text, sizeof(text), "%s", e->all_day ? "Today" : when);
    else if (apart == 1) n = snprintf(text, sizeof(text), "Tomorrow%s%s", e->all_day ? "" : ", ", e->all_day ? "" : when);
    else {
        date_of_day(day, &y, &m, &d);
        n = snprintf(text, sizeof(text), "%s, %d %s%s%s", WEEKDAY_NAMES[day_of_week(y, m, d)], d, MONTH_NAMES[m - 1], e->all_day ? "" : ", ", e->all_day ? "" : when);
    }
    if (e->place[0]) snprintf(text + n, sizeof(text) - (size_t)n, "\n%s", e->place);
    utf8_trim(text);
    char title[48];
    snprintf(title, sizeof(title), "%s", e->title);
    utf8_trim(title);
    add_notice_with(title, text, ICON_CALENDAR, AGENDA_FILE, "In 10 minutes", ":later");
}

static void diary_find_today(void) {
    diary_day = agenda_now() / 1440;
    diary_count = agenda_day(&diary, diary_day, diary_today, DIARY_ROWS + 1);
}

/* Read it if it is another one now. */
static void diary_read(void) {
    u64 when = 0, whose = 0;
    i64 size = 0;
    if (file_stat(AGENDA_FILE, &size, &when) != 0) when = 0, size = 0;
    if (file_stat(home_path("Contacts.vcf"), NULL, &whose) != 0) whose = 0;
    if (when == diary_time && size == diary_size && whose == diary_people) {
        if (diary_day != agenda_now() / 1440) diary_find_today();
        return;
    }
    diary_time = when, diary_size = size, diary_people = whose;
    touch_panel();
    agenda_free(&diary);
    if (when) agenda_read(&diary, AGENDA_FILE);
    if (whose) agenda_birthdays(&diary);
    diary_find_today();
    touch_panel();
}

static i64 minutes_in(const char *s) {
    i64 v = 0;
    while (*s >= '0' && *s <= '9' && v < 1000000000) v = v * 10 + *s++ - '0';
    return v;
}

/* Once a second. */
static void diary_second(void) {
    static u64 looked;
    for (int i = later_count - 1; i >= 0; i--)
        if (uptime_ms() >= laters[i].at) {
            char title[48], text[200];
            strcpy(title, laters[i].title);
            strcpy(text, laters[i].text);
            memmove(&laters[i], &laters[i + 1], sizeof(laters[0]) * (size_t)(later_count - i - 1));
            later_count--;
            add_notice_with(title, text, ICON_CALENDAR, AGENDA_FILE, "In 10 minutes", ":later");
        }
    if (looked && uptime_ms() - looked < 5000 && agenda_now() == diary_checked) return;
    looked = uptime_ms();
    diary_read();
    i64 now = agenda_now();
    if (now == diary_checked) return;
    char text[30] = "";
    if (!diary_checked) {
        i64 n = file_read(DIARY_SEEN, text, sizeof(text) - 1);
        text[n > 0 ? n : 0] = 0;
        diary_checked = n > 0 ? minutes_in(text) : now;
        if (diary_checked < now - 2 * 1440) diary_checked = now - 2 * 1440; /* (nothing older than two days) */
    }
    if (diary_checked > now) diary_checked = now; /* (the clock was set back) */
    int any = 0;
    if (diary.count) {
        any = 1;
        agenda_due(&diary, diary_checked, now, diary_remind, NULL);
    }
    diary_checked = now;
    if (any) {
        snprintf(text, sizeof(text), "%lld\n", now);
        file_write(DIARY_SEEN, text, strlen(text));
    }
}

/* In the clock's panel, under the month. */
static int diary_h(void) { return diary_count ? 10 + (diary_count > DIARY_ROWS ? DIARY_ROWS : diary_count) * 21 : 0; }

static void draw_diary(canvas *v, int x, int y, int w) {
    ui_box(v, x + 12, y, w - 24, 1, 0, UI_LINE, UI_LINE);
    for (int i = 0; i < diary_count && i < DIARY_ROWS; i++) {
        const agenda_event *e = &diary.events[diary_today[i]];
        char when[30];
        int ry = y + 7 + i * 21;
        if (i == DIARY_ROWS - 1 && diary_count > DIARY_ROWS) {
            text_at(v, x + 28, ry, "and more", UI_GREY);
            return;
        }
        agenda_when(e, when, sizeof(when));
        ui_box(v, x + 16, ry + 1, 4, 14, 2, agenda_color(e->color), agenda_color(e->color));
        ui_text_fit(v, x + 28, ry, w - 130, e->title, UI_SIZE, 0, UI_DARK);
        text_right(v, x + w - 16, ry, when, UI_GREY);
    }
}

static unsigned diary_mark(i64 day) { /* the colour of a day's mark, 0: none */
    int which[1];
    return agenda_day(&diary, day, which, 1) ? agenda_color(diary.events[which[0]].color) : 0;
}
