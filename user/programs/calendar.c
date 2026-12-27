/* calendar - what happens when: a month or a week, events that come again,
   and reminders, which the desktop gives (they need nothing to be open).
   Usage: calendar [2027-05-03 | FILE.ics]
   Arrows go from day to day, Page Up and Page Down from month to month,
   N is a new event, T today, M and W the month and the week. */
#include "agenda.h"
#include "fileops.h"
#include "form.h"
#include "textbox.h"

#define BAR 44
#define SIDE 300
#define HOUR 44
#define DAY_MAX 60

static gui_window *win;
static agenda all;
static i64 chosen, today;
static int week, hour_scroll = 7 * HOUR;
static int mouse_x = -1, mouse_y = -1, clicked, twice;
static u64 file_time;
static i64 file_size;

enum { F_TITLE, F_PLACE, F_DAY, F_FROM, F_TO, F_LAST, F_UNTIL };
static int editing;                 /* 1: the card is open */
static char edit_uid[80];           /* "": a new one */
static agenda_event edit;           /* (its numbers; the words are in the fields) */
static form fields;
static textbox notes;
static int in_notes, notes_held, notes_x, notes_y;
static char wrong[100];
static char offered[256];           /* a file somebody wants to take in */
static int offered_count;

/* What is to be asked once the window is drawn (a menu waits for an answer,
   with the window as it is behind it). */
enum { ASK_NOTHING, ASK_REPEAT, ASK_REMIND, ASK_DELETE, ASK_FILE };
static int ask, ask_x, ask_y;
static void ask_for(int what, int x, int y) { ask = what, ask_x = x, ask_y = y; }

static int over(int x, int y, int w, int h) { return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h; }
static int button(int x, int y, int w, int h, const char *label, int state) {
    int lit = over(x, y, w, h);
    ui_button(&win->pixels, x, y, w, h, label, state | (lit ? UI_LIT : 0));
    return clicked && lit && !(state & UI_OFF);
}
static int tick(int x, int y, const char *label, int on) {
    int w = ui_tick(&win->pixels, x, y, label, on, 0, 0);
    return clicked && over(x, y - 2, w, 22);
}
static void middle(canvas *c, int x, int w, int y, const char *text, int size, int bold, unsigned color) {
    ui_text(c, x + (w - ui_text_width(text, size, bold)) / 2, y, text, size, bold, color);
}
static int weekday_of(i64 day) { return (int)(((day + 3) % 7 + 7) % 7); }

/* ---- the file ---- */

static void load(void) {
    agenda_free(&all);
    if (agenda_read(&all, AGENDA_FILE) < 0 && file_stat(AGENDA_FILE, NULL, NULL) == 0) gui_notify("Calendar\nThe file Calendar.ics cannot be read.");
    agenda_birthdays(&all);
    if (file_stat(AGENDA_FILE, &file_size, &file_time) != 0) file_size = 0, file_time = 0;
}

static int changed_elsewhere(void) {
    i64 size = 0;
    u64 when = 0;
    if (file_stat(AGENDA_FILE, &size, &when) != 0) size = 0, when = 0;
    return size != file_size || when != file_time;
}

static int store(void) {
    int ok = agenda_save(&all, AGENDA_FILE) == 0;
    if (!ok) gui_notify("Calendar\nIt could not be written to the disk.");
    file_stat(AGENDA_FILE, &file_size, &file_time);
    return ok;
}

static int find(const char *uid) {
    for (int i = 0; i < all.count; i++)
        if (!strcmp(all.events[i].uid, uid)) return i;
    return -1;
}

/* ---- dates and times as they are written ---- */

static int number(const char **s, int most) {
    int v = 0, n = 0;
    while (**s >= '0' && **s <= '9' && n < most) v = v * 10 + *(*s)++ - '0', n++;
    return n ? v : -1;
}

/* "2027-05-03", "3.5.2027", "3 5 2027". 1 if it is a day. */
static int read_day(const char *s, i64 *day) {
    int part[3];
    while (*s == ' ') s++;
    for (int i = 0; i < 3; i++) {
        if ((part[i] = number(&s, 4)) < 0) return 0;
        while (*s == '-' || *s == '.' || *s == '/' || *s == ' ') s++;
    }
    int y = part[0] > 31 ? part[0] : part[2], m = part[1], d = part[0] > 31 ? part[2] : part[0];
    if (y < 100) y += 2000;
    if (*s || y < 1600 || y > 9999 || m < 1 || m > 12 || d < 1 || d > days_in_month(y, m)) return 0;
    *day = day_number(y, m, d);
    return 1;
}

/* "9:30", "0930", "9". */
static int read_clock(const char *s, int *minute) {
    while (*s == ' ') s++;
    const char *from = s;
    int h = number(&s, 4), m = 0;
    if (h < 0) return 0;
    if (s - from > 2) m = h % 100, h /= 100;
    else if (*s == ':' || *s == '.') {
        s++;
        if ((m = number(&s, 2)) < 0) return 0;
    }
    while (*s == ' ') s++;
    if (*s || h > 23 || m > 59) return 0;
    *minute = h * 60 + m;
    return 1;
}

static void put_day(int field, i64 day) {
    char text[20];
    int y, m, d;
    date_of_day(day, &y, &m, &d);
    snprintf(text, sizeof(text), "%04d-%02d-%02d", y, m, d);
    oneline_set(&fields.line[field], text);
}
static void put_clock(int field, int minute) {
    char text[20];
    snprintf(text, sizeof(text), "%02d:%02d", minute / 60 % 24, minute % 60);
    oneline_set(&fields.line[field], text);
}

/* ---- the card ---- */

static void open_card(const agenda_event *e, int is_new) {
    edit = *e;
    editing = 1;
    wrong[0] = 0;
    in_notes = 0;
    snprintf(edit_uid, sizeof(edit_uid), "%s", is_new ? "" : e->uid);
    for (int i = 0; i < FORM_FIELDS; i++) oneline_set(&fields.line[i], "");
    oneline_set(&fields.line[F_TITLE], e->title);
    oneline_set(&fields.line[F_PLACE], e->place);
    put_day(F_DAY, e->day);
    put_clock(F_FROM, e->minute);
    put_clock(F_TO, e->minute + e->length);
    put_day(F_LAST, e->day + (e->minute + (e->length ? e->length - 1 : 0)) / 1440);
    if (e->until) put_day(F_UNTIL, e->until);
    textbox_set(&notes, e->notes);
    fields.at = F_TITLE;
}

static void new_event(i64 day, int minute) {
    agenda_event e;
    memset(&e, 0, sizeof(e));
    e.day = day;
    e.minute = minute;
    e.length = 60;
    e.every = 1;
    e.remind = 10;
    open_card(&e, 1);
}

static void open_event(int i) {
    if (!all.events[i].birthday) open_card(&all.events[i], 0);
    else gui_launch("contacts");
}

static void save_card(void) {
    i64 day, last, until = 0;
    int from = 0, to = 0;
    wrong[0] = 0;
    if (!fields.line[F_TITLE].text[strspn(fields.line[F_TITLE].text, " ")]) strcpy(wrong, "It needs a title.");
    else if (!read_day(fields.line[F_DAY].text, &day)) strcpy(wrong, "The day is not one: 2027-05-03 is.");
    else if (edit.all_day && !read_day(fields.line[F_LAST].text, &last)) strcpy(wrong, "The last day is not one.");
    else if (edit.all_day && last < day) strcpy(wrong, "It is over before it begins.");
    else if (!edit.all_day && (!read_clock(fields.line[F_FROM].text, &from) || !read_clock(fields.line[F_TO].text, &to))) strcpy(wrong, "The times are like 9:30.");
    else if (edit.repeat != ONCE && fields.line[F_UNTIL].text[0] && !read_day(fields.line[F_UNTIL].text, &until)) strcpy(wrong, "The day it ends is not one.");
    else if (until && until < day) strcpy(wrong, "It ends before it begins.");
    if (wrong[0]) return;
    int days_long = edit.all_day ? 0 : edit.length / 1440;
    if (changed_elsewhere()) load();
    int i = edit_uid[0] ? find(edit_uid) : -1;
    agenda_event *e = i >= 0 ? &all.events[i] : NULL;
    if (!e) {
        agenda_event fresh;
        memset(&fresh, 0, sizeof(fresh));
        if (!(e = agenda_add(&all, &fresh))) return;
    }
    if (e->repeat != edit.repeat || e->every != edit.every || e->days != edit.days || e->nth != edit.nth || e->until != until || e->day != day) e->rule[0] = 0;
    snprintf(e->title, sizeof(e->title), "%s", fields.line[F_TITLE].text);
    utf8_trim(e->title);
    snprintf(e->place, sizeof(e->place), "%s", fields.line[F_PLACE].text);
    utf8_trim(e->place);
    snprintf(e->notes, sizeof(e->notes), "%s", notes.text);
    utf8_trim(e->notes);
    e->day = day;
    e->all_day = edit.all_day;
    e->minute = from;
    e->length = edit.all_day ? (int)(last - day + 1) * 1440 : to >= from ? to - from + days_long * 1440 : to + 1440 - from + days_long * 1440;
    e->repeat = edit.repeat;
    e->every = edit.every;
    e->days = edit.repeat == WEEKLY ? edit.days : 0;
    if (e->days) e->days |= 1u << weekday_of(day);
    e->nth = edit.repeat == MONTHLY && edit.nth ? edit.nth : 0;
    if (e->nth > 0) {
        int y, m, d;
        date_of_day(day, &y, &m, &d);
        e->nth = (d - 1) / 7 + 1 > 4 ? -1 : (d - 1) / 7 + 1;
    }
    e->until = edit.repeat == ONCE ? 0 : until;
    e->remind = edit.remind;
    e->color = edit.color;
    store();
    chosen = day;
    editing = 0;
}

static void delete_event(int only_here) {
    if (changed_elsewhere()) load();
    int i = find(edit_uid);
    if (i >= 0) {
        if (only_here) agenda_leave_out(&all.events[i], agenda_on(&all.events[i], chosen));
        else agenda_remove(&all, i);
        store();
    }
    editing = 0;
}

static const struct { int minutes; const char *says; } REMIND[] = {
    {NO_REMINDER, "No reminder"}, {0, "When it begins"}, {5, "5 minutes before"}, {10, "10 minutes before"}, {30, "30 minutes before"}, {60, "An hour before"}, {1440, "A day before"}, {10080, "A week before"},
};
static const struct { int minutes; const char *says; } REMIND_DAY[] = {
    {NO_REMINDER, "No reminder"}, {-540, "On the day, at 9:00"}, {360, "The day before, at 18:00"}, {900, "The day before, at 9:00"}, {10080 - 540, "A week before, at 9:00"},
};
static const char *remind_says(void) {
    static char other[40];
    if (edit.all_day) {
        for (int i = 0; i < 5; i++)
            if (REMIND_DAY[i].minutes == edit.remind) return REMIND_DAY[i].says;
    } else
        for (int i = 0; i < 8; i++)
            if (REMIND[i].minutes == edit.remind) return REMIND[i].says;
    snprintf(other, sizeof(other), "%d minutes %s", edit.remind < 0 ? -edit.remind : edit.remind, edit.remind < 0 ? "after" : "before");
    return other;
}

static const struct { int repeat, every, nth; unsigned days; const char *says; } REPEAT[] = {
    {ONCE, 1, 0, 0, "Once"}, {DAILY, 1, 0, 0, "Every day"}, {WEEKLY, 1, 0, 0x1F, "Monday to Friday"}, {WEEKLY, 1, 0, 0, "Every week"}, {WEEKLY, 2, 0, 0, "Every second week"},
    {MONTHLY, 1, 0, 0, "Every month, this date"}, {MONTHLY, 1, 1, 0, "Every month, this weekday"}, {YEARLY, 1, 0, 0, "Every year"},
};
#define REPEAT_COUNT 8
static const char *repeat_says(void) {
    static char other[80];
    for (int i = 0; i < REPEAT_COUNT; i++)
        if (REPEAT[i].repeat == edit.repeat && (edit.repeat == ONCE || (REPEAT[i].every == edit.every && !REPEAT[i].nth == !edit.nth && REPEAT[i].days == edit.days))) return REPEAT[i].says;
    agenda_event e = edit;
    e.until = 0;
    agenda_repeats(&e, other, sizeof(other));
    other[0] = (char)toupper((unsigned char)other[0]);
    return other;
}

static void draw_card(int x, int y, int w) {
    canvas *c = &win->pixels;
    ui_text(c, x + 14, y + 12, edit_uid[0] ? "Event" : "New event", 15, 1, UI_INK);
    if (over(x + w - 34, y + 8, 24, 24)) ui_pick(c, x + w - 34, y + 8, 24, 24, 0);
    ui_text(c, x + w - 27, y + 10, "\xC3\x97", 16, 0, UI_FAINT);
    if (clicked && over(x + w - 34, y + 8, 24, 24)) {
        editing = 0;
        return;
    }
    x += 14;
    w -= 28;
    y += 42;
    form_begin(&fields);
    form_field(&fields, c, F_TITLE, x, y, w, "Title");
    form_field(&fields, c, F_PLACE, x, y + 32, w, "Place");
    y += 68;
    if (tick(x, y, "All day", edit.all_day)) {
        edit.all_day = !edit.all_day;
        edit.remind = edit.remind == NO_REMINDER ? NO_REMINDER : edit.all_day ? -540 : 10;
        if (edit.all_day) oneline_set(&fields.line[F_LAST], fields.line[F_DAY].text);
        else {
            edit.length = 60;
            put_clock(F_FROM, 540);
            put_clock(F_TO, 600);
        }
    }
    y += 26;
    form_field(&fields, c, F_DAY, x, y, 96, "Day");
    if (edit.all_day) {
        ui_text(c, x + 104, y + 5, "to", UI_SIZE, 0, UI_FAINT);
        form_field(&fields, c, F_LAST, x + 122, y, 96, "Last day");
    } else {
        form_field(&fields, c, F_FROM, x + 106, y, 60, "9:00");
        ui_text(c, x + 172, y + 5, "to", UI_SIZE, 0, UI_FAINT);
        form_field(&fields, c, F_TO, x + 190, y, 60, "10:00");
    }
    y += 34;
    if (button(x, y, w, 26, repeat_says(), 0)) ask_for(ASK_REPEAT, x, y + 26);
    y += 32;
    if (edit.repeat == WEEKLY) {
        i64 day;
        unsigned own = read_day(fields.line[F_DAY].text, &day) ? 1u << weekday_of(day) : 0;
        for (int i = 0; i < 7; i++) {
            char name[3] = {WEEKDAY_NAMES[i][0], WEEKDAY_NAMES[i][1], 0};
            if (button(x + i * 39, y, 35, 24, name, (edit.days | own) >> i & 1 ? UI_ON : 0) && !(own >> i & 1)) edit.days = (edit.days | own) ^ 1u << i;
        }
        y += 30;
    }
    if (edit.repeat != ONCE) {
        ui_text(c, x, y + 5, "Until", UI_SIZE, 0, UI_FAINT);
        form_field(&fields, c, F_UNTIL, x + 40, y, 110, "for ever");
        y += 32;
    }
    if (button(x, y, w, 26, remind_says(), 0)) ask_for(ASK_REMIND, x, y + 26);
    y += 34;
    for (int i = 0; i < AGENDA_COLORS; i++) {
        ui_box(c, x + 2 + i * 28, y, 20, 20, 10, agenda_color(i), agenda_color(i));
        if (i == edit.color) ui_frame(c, x + i * 28, y - 2, 24, 24, 12, UI_INK);
        if (clicked && over(x + i * 28, y - 2, 26, 24)) edit.color = i;
    }
    y += 30;
    int bottom = win->height - 48, room = bottom - y - 8;
    if (wrong[0]) room -= 20;
    if (room > 30) {
        ui_surface(c, x, y, w, room, 3, 0xFFFFFF, 0xFFFFFF);
        ui_edge(c, x, y, w, room, 3, in_notes ? 0x3C7FB1 : 0x9FB2C8);
        notes_x = x + 8;
        notes_y = y + 6;
        textbox_draw(&notes, c, notes_x, notes_y, w - 20, room - 12, in_notes);
        if (!notes.len && !in_notes) ui_text(c, x + 8, y + 7, "Notes", UI_SIZE, 0, UI_FAINT);
        if (clicked && over(x, y, w, room)) {
            in_notes = notes_held = 1;
            fields.at = -1;
            textbox_mouse(&notes, mouse_x - notes_x, mouse_y - notes_y, twice ? 2 : 1, 0);
        }
    }
    if (wrong[0]) ui_text_fit(c, x, bottom - 20, w, wrong, UI_SIZE, 0, 0xC23B2A);
    if (clicked && form_press(&fields, mouse_x, mouse_y)) in_notes = 0;
    if (edit_uid[0] && button(x, bottom + 8, 76, 28, "Delete", UI_DANGER)) {
        if (edit.repeat == ONCE) delete_event(0);
        else ask_for(ASK_DELETE, x, bottom - 60);
        clicked = 0;
        return;
    }
    if (button(x + w - 84, bottom + 8, 84, 28, "Save", UI_ON)) save_card();
}

/* ---- the side: one day ---- */

static void draw_side(int x, int y, int w) {
    canvas *c = &win->pixels;
    int yy, m, d, which[DAY_MAX], n = agenda_day(&all, chosen, which, DAY_MAX);
    char text[160];
    date_of_day(chosen, &yy, &m, &d);
    snprintf(text, sizeof(text), "%s, %d %s", WEEKDAY_NAMES[weekday_of(chosen)], d, MONTH_NAMES[m - 1]);
    ui_text(c, x + 14, y + 12, text, 15, 1, UI_INK);
    i64 apart = chosen - today;
    if (apart == 0) strcpy(text, "today");
    else if (apart == 1 || apart == -1) strcpy(text, apart > 0 ? "tomorrow" : "yesterday");
    else if (apart > 0) snprintf(text, sizeof(text), "in %lld days", apart);
    else snprintf(text, sizeof(text), "%lld days ago", -apart);
    ui_text(c, x + 14, y + 33, text, 12, 0, UI_FAINT);
    int top = y + 58, bottom = win->height - 48;
    for (int i = 0; i < n; i++) {
        const agenda_event *e = &all.events[which[i]];
        char again[100];
        agenda_repeats(e, again, sizeof(again));
        int h = 44 + (e->place[0] ? 17 : 0) + (again[0] ? 17 : 0);
        if (top + h > bottom) {
            snprintf(text, sizeof(text), "%d more", n - i);
            ui_text(c, x + 26, top + 4, text, 12, 0, UI_FAINT);
            break;
        }
        if (over(x + 8, top, w - 16, h)) ui_pick(c, x + 8, top, w - 16, h, 0);
        ui_box(c, x + 14, top + 5, 4, h - 10, 2, agenda_color(e->color), agenda_color(e->color));
        ui_text_fit(c, x + 26, top + 5, w - 44, e->title, UI_SIZE, 1, UI_INK);
        agenda_when(e, text, sizeof(text));
        ui_text(c, x + 26, top + 23, text, 12, 0, UI_FAINT);
        int line = top + 40;
        if (e->place[0]) ui_text_fit(c, x + 26, line, w - 44, e->place, 12, 0, UI_FAINT), line += 17;
        if (again[0]) ui_text_fit(c, x + 26, line, w - 44, again, 12, 0, UI_FAINT);
        if (clicked && over(x + 8, top, w - 16, h)) {
            open_event(which[i]);
            clicked = 0;
            return;
        }
        top += h + 4;
    }
    if (!n) ui_text(c, x + 14, top + 2, "Nothing on this day.", UI_SIZE, 0, UI_FAINT);
    if (button(x + 14, bottom + 8, w - 28, 28, "New event on this day", 0)) new_event(chosen, 540), clicked = 0;
}

/* ---- the month ---- */

static void draw_month(int x, int y, int w, int h) {
    canvas *c = &win->pixels;
    int yy, m, d;
    date_of_day(chosen, &yy, &m, &d);
    i64 first = day_number(yy, m, 1);
    int lead = weekday_of(first), rows = (lead + days_in_month(yy, m) + 6) / 7;
    for (int i = 0; i < 7; i++) {
        char name[4];
        snprintf(name, sizeof(name), "%.3s", WEEKDAY_NAMES[i]);
        middle(c, x + w * i / 7, w / 7, y + 6, name, 12, 1, UI_FAINT);
    }
    y += 26;
    h -= 26;
    for (int k = 0; k < rows * 7; k++) {
        i64 day = first - lead + k;
        int cx = x + w * (k % 7) / 7, cy = y + h * (k / 7) / rows, cw = x + w * (k % 7 + 1) / 7 - cx, ch = y + h * (k / 7 + 1) / rows - cy;
        int which[DAY_MAX], n = agenda_day(&all, day, which, DAY_MAX), dy, dm, dd;
        date_of_day(day, &dy, &dm, &dd);
        if (dm != m) ui_surface(c, cx, cy, cw, ch, 0, 0xF6F8FB, 0xF6F8FB);
        else if (k % 7 > 4) ui_surface(c, cx, cy, cw, ch, 0, 0xFBFBF8, 0xFBFBF8);
        if (day == chosen) ui_pick(c, cx + 1, cy + 1, cw - 2, ch - 2, 0);
        ui_box(c, cx, cy, cw, 1, 0, UI_RULE, UI_RULE);
        if (k % 7) ui_box(c, cx, cy, 1, ch, 0, UI_RULE, UI_RULE);
        char text[24];
        snprintf(text, sizeof(text), "%d", dd);
        if (day == today) {
            ui_box(c, cx + 4, cy + 3, 24, 20, 10, ui_accent(0x3F8FD6), ui_accent(0x1F69B4));
            middle(c, cx + 4, 24, cy + 5, text, UI_SIZE, 1, 0xFFFFFF);
        } else ui_text(c, cx + 8, cy + 5, text, UI_SIZE, 0, dm == m ? UI_INK : UI_FAINT);
        int fit = (ch - 27) / 18, shown = n <= fit ? n : fit - 1;
        for (int i = 0; i < shown; i++) {
            const agenda_event *e = &all.events[which[i]];
            int ey = cy + 25 + i * 18;
            unsigned color = agenda_color(e->color);
            char line[150];
            if (e->all_day) {
                ui_box(c, cx + 3, ey, cw - 6, 16, 3, color, color);
                ui_text_fit(c, cx + 8, ey, cw - 14, e->title, 12, 0, 0xFFFFFF);
            } else {
                ui_box(c, cx + 5, ey + 5, 6, 6, 3, color, color);
                snprintf(line, sizeof(line), "%02d:%02d %s", e->minute / 60, e->minute % 60, e->title);
                ui_text_fit(c, cx + 15, ey, cw - 19, line, 12, 0, UI_INK);
            }
            if (clicked && over(cx + 3, ey, cw - 6, 18)) {
                chosen = day;
                open_event(which[i]);
                clicked = 0;
                return;
            }
        }
        if (n > shown && fit > 0) {
            snprintf(text, sizeof(text), shown > 0 ? "%d more" : "%d", n - (shown > 0 ? shown : 0));
            ui_text(c, cx + 8, cy + 25 + (shown > 0 ? shown : 0) * 18, text, 12, 0, UI_FAINT);
        } else if (n && fit <= 0) ui_box(c, cx + cw - 14, cy + 8, 7, 7, 3, UI_BLUE, UI_BLUE);
        if (clicked && over(cx, cy, cw, ch)) {
            chosen = day;
            if (twice) new_event(day, 540);
            else editing = 0;
            clicked = 0;
            return;
        }
    }
}

/* ---- the week ---- */

static void draw_week(int x, int y, int w, int h) {
    canvas *c = &win->pixels;
    i64 monday = chosen - weekday_of(chosen);
    int left = 48, strip = 46, most = 0;
    int which[7][DAY_MAX], n[7];
    for (int i = 0; i < 7; i++) {
        int whole = 0;
        n[i] = agenda_day(&all, monday + i, which[i], DAY_MAX);
        for (int k = 0; k < n[i]; k++) whole += all.events[which[i][k]].all_day;
        if (whole > most) most = whole;
    }
    if (most > 4) most = 4;
    strip += most * 18;
    int room = h - strip, scroll_most = 24 * HOUR - room;
    if (hour_scroll > scroll_most) hour_scroll = scroll_most;
    if (hour_scroll < 0) hour_scroll = 0;
    canvas v = {c->pixels + (size_t)(y + strip) * (size_t)c->stride + x, w, room, c->stride};
    for (int hour = 0; hour < 24; hour++) {
        char text[8];
        int ly = hour * HOUR - hour_scroll;
        ui_box(&v, left, ly, w - left, 1, 0, UI_RULE, UI_RULE);
        snprintf(text, sizeof(text), "%02d:00", hour);
        ui_text(&v, 8, ly + 2, text, 12, 0, UI_FAINT);
    }
    for (int i = 0; i < 7; i++) {
        i64 day = monday + i;
        int cx = left + (w - left) * i / 7, cw = left + (w - left) * (i + 1) / 7 - cx, yy, m, d, row = 0;
        char text[24];
        date_of_day(day, &yy, &m, &d);
        if (day == chosen) ui_pick(c, x + cx + 1, y + 2, cw - 2, 40, 0);
        snprintf(text, sizeof(text), "%.3s", WEEKDAY_NAMES[i]);
        middle(c, x + cx, cw, y + 4, text, 12, 0, UI_FAINT);
        snprintf(text, sizeof(text), "%d", d);
        middle(c, x + cx, cw, y + 20, text, 15, day == today, day == today ? UI_BLUE : UI_INK);
        ui_box(c, x + cx, y, 1, h, 0, UI_RULE, UI_RULE);
        for (int k = 0; k < n[i]; k++) {
            const agenda_event *e = &all.events[which[i][k]];
            unsigned color = agenda_color(e->color);
            if (e->all_day) {
                if (row >= most) continue;
                int ey = y + 44 + row++ * 18;
                ui_box(c, x + cx + 2, ey, cw - 4, 16, 3, color, color);
                ui_text_fit(c, x + cx + 7, ey, cw - 12, e->title, 12, 0, 0xFFFFFF);
                if (clicked && over(x + cx + 2, ey, cw - 4, 17)) {
                    chosen = day;
                    open_event(which[i][k]);
                    clicked = 0;
                    return;
                }
                continue;
            }
            /* Those at the same time share the width. */
            i64 began = agenda_on(e, day);
            int from = (int)(began - day) * 1440 + e->minute, to = from + (e->length < 30 ? 30 : e->length), beside = 0, before = 0;
            for (int j = 0; j < n[i]; j++) {
                const agenda_event *o = &all.events[which[i][j]];
                if (o->all_day) continue;
                int f = (int)(agenda_on(o, day) - day) * 1440 + o->minute, t = f + (o->length < 30 ? 30 : o->length);
                if (f < to && t > from) beside++, before += j < k;
            }
            if (from < 0) from = 0;
            if (to > 1440) to = 1440;
            int bw = (cw - 5) / (beside ? beside : 1), bx = cx + 3 + bw * before, by = from * HOUR / 60 - hour_scroll, bh = (to - from) * HOUR / 60 - 1;
            ui_box(&v, bx, by, bw - 1, bh, 3, color, color);
            snprintf(text, sizeof(text), "%02d:%02d", e->minute / 60, e->minute % 60);
            if (bh > 34) {
                ui_text_fit(&v, bx + 5, by + 2, bw - 9, text, 12, 0, 0xFFFFFF);
                ui_text_fit(&v, bx + 5, by + 17, bw - 9, e->title, 12, 1, 0xFFFFFF);
            } else ui_text_fit(&v, bx + 5, by + 2, bw - 9, e->title, 12, 1, 0xFFFFFF);
            if (clicked && mouse_y >= y + strip && over(x + bx, y + strip + by, bw, bh)) {
                chosen = day;
                open_event(which[i][k]);
                clicked = 0;
                return;
            }
        }
        if (day == today) {
            int ly = (int)(agenda_now() % 1440) * HOUR / 60 - hour_scroll;
            ui_box(&v, cx, ly, cw, 2, 0, 0xD8483A, 0xD8483A);
        }
        if (clicked && over(x + cx, y, cw, h)) {
            chosen = day;
            if (twice) new_event(day, mouse_y < y + strip ? 540 : (mouse_y - y - strip + hour_scroll) * 2 / HOUR * 30 % 1440);
            else editing = 0;
            clicked = 0;
            return;
        }
    }
    ui_box(c, x, y + strip - 1, w, 1, 0, UI_RULE, UI_RULE);
}

/* ---- the window ---- */

static void step_month(int way) {
    int y, m, d;
    if (week) {
        chosen += way * 7;
        return;
    }
    date_of_day(chosen, &y, &m, &d);
    m += way;
    if (m < 1) m = 12, y--;
    if (m > 12) m = 1, y++;
    if (d > days_in_month(y, m)) d = days_in_month(y, m);
    chosen = day_number(y, m, d);
}

static void take_in(const char *path) {
    agenda other = {0};
    int n = agenda_read(&other, path);
    agenda_free(&other);
    if (n < 1) {
        gui_notify(n < 0 ? "Calendar\nThis file cannot be read." : "Calendar\nThere are no events in this file.");
        return;
    }
    snprintf(offered, sizeof(offered), "%s", path);
    offered_count = n;
}

static void draw(void) {
    canvas *c = &win->pixels;
    int w = win->width, h = win->height, yy, m, d, top = BAR;
    char text[200];
    today = agenda_now() / 1440;
    ui_box(c, 0, 0, w, h, 0, UI_PAPER, UI_PAPER);
    ui_toolbar(c, 0, 0, w, BAR);
    if (button(8, 9, 28, 26, "<", 0)) step_month(-1);
    if (button(40, 9, 60, 26, "Today", 0)) chosen = today;
    if (button(104, 9, 28, 26, ">", 0)) step_month(1);
    date_of_day(chosen, &yy, &m, &d);
    snprintf(text, sizeof(text), "%s %d", MONTH_NAMES[m - 1], yy);
    ui_text(c, 146, 13, text, 16, 1, UI_INK);
    if (button(w - 312, 9, 62, 26, "Month", week ? 0 : UI_ON)) week = 0;
    if (button(w - 248, 9, 62, 26, "Week", week ? UI_ON : 0)) week = 1;
    if (button(w - 176, 9, 78, 26, "Take in...", 0)) ask_for(ASK_FILE, 0, 0);
    if (button(w - 92, 9, 84, 26, "New event", 0)) new_event(chosen, 540), clicked = 0;
    if (offered[0]) {
        ui_surface(c, 0, top, w, 38, 0, 0xFFF6D8, 0xFFEFC0);
        snprintf(text, sizeof(text), "%d event%s in %s.", offered_count, offered_count == 1 ? "" : "s", path_name(offered));
        ui_text_fit(c, 14, top + 11, w - 240, text, UI_SIZE, 0, UI_INK);
        if (button(w - 212, top + 6, 120, 26, "Take them in", 0)) {
            if (changed_elsewhere()) load();
            int from = all.count;
            agenda_read(&all, offered);
            if (all.count > from) chosen = all.events[all.count - 1].day;
            store();
            offered[0] = 0;
        }
        if (button(w - 86, top + 6, 76, 26, "No", 0)) offered[0] = 0;
        top += 38;
    }
    int main_w = w - SIDE;
    if (week) draw_week(0, top, main_w, h - top);
    else draw_month(0, top, main_w, h - top);
    ui_surface(c, main_w, top, SIDE, h - top, 0, 0xF1F5FA, 0xF1F5FA);
    ui_box(c, main_w, top, 1, h - top, 0, UI_RULE, UI_RULE);
    if (editing) draw_card(main_w, top, SIDE);
    else draw_side(main_w, top, SIDE);
}

static void redraw(void) {
    clicked = twice = 0;
    draw();
    gui_update(win, 0, 0, win->width, win->height);
}

static void ask_now(void) {
    int what = ask, i = -1, n = 0;
    gui_menu_item items[REPEAT_COUNT];
    memset(items, 0, sizeof(items));
    ask = ASK_NOTHING;
    if (what == ASK_FILE) {
        char path[256] = "";
        if (gui_choose_file(win, redraw, 0, " .ics", path, sizeof(path))) take_in(path);
        return;
    }
    if (what == ASK_REPEAT)
        for (; n < REPEAT_COUNT; n++) items[n].label = REPEAT[n].says;
    else if (what == ASK_REMIND)
        for (; n < (edit.all_day ? 5 : 8); n++) items[n].label = edit.all_day ? REMIND_DAY[n].says : REMIND[n].says;
    else items[0].label = "Only on this day", items[1].label = "All of them", n = 2;
    i = gui_menu(win, ask_x, ask_y, items, n);
    if (i < 0) return;
    if (what == ASK_REPEAT) edit.repeat = REPEAT[i].repeat, edit.every = REPEAT[i].every, edit.nth = REPEAT[i].nth, edit.days = REPEAT[i].days;
    else if (what == ASK_REMIND) edit.remind = edit.all_day ? REMIND_DAY[i].minutes : REMIND[i].minutes;
    else delete_event(i == 0);
}

/* (What a click did shows with the drawing after it.) */
static void show(void) {
    if (clicked) draw();
    redraw();
    if (ask) {
        ask_now();
        redraw();
    }
}

static void key(int k, int mods) {
    if (editing) {
        if (k == KEY_ESCAPE) editing = 0;
        else if (k == CTRL('S')) save_card();
        else if (in_notes) {
            if (k == '\t') in_notes = 0, fields.at = F_TITLE;
            else textbox_key(&notes, k, mods);
        } else if (k == '\r' || k == '\n') save_card();
        else form_key(&fields, k, mods);
        return;
    }
    if (k == KEY_LEFT) chosen--;
    else if (k == KEY_RIGHT) chosen++;
    else if (k == KEY_UP) chosen -= 7;
    else if (k == KEY_DOWN) chosen += 7;
    else if (k == KEY_PAGE_UP) step_month(-1);
    else if (k == KEY_PAGE_DOWN) step_month(1);
    else if (k == 't' || k == KEY_HOME) chosen = today;
    else if (k == 'm') week = 0;
    else if (k == 'w') week = 1;
    else if (k == 'n' || k == CTRL('N')) new_event(chosen, 540);
    else if (k == '\r' || k == '\n') {
        int which[1];
        if (agenda_day(&all, chosen, which, 1)) open_event(which[0]);
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    win = gui_window_new_resizable(960, 620, "Calendar");
    if (!win) {
        eprintf("calendar: the desktop is not running\n");
        return 1;
    }
    gui_want_hover(win);
    chosen = today = agenda_now() / 1440;
    load();
    if (argc > 1 && !read_day(argv[1], &chosen) && strcmp(argv[1], AGENDA_FILE)) take_in(argv[1]);
    show();
    int buttons = 0, last_x = 0, last_y = 0;
    u64 last = 0;
    i64 minute = agenda_now();
    gui_message m;
    for (;;) {
        int got = gui_next(&m, 5000);
        if (got < 0) break;
        if (got == 0) {
            if (agenda_now() == minute && !changed_elsewhere()) continue;
            minute = agenda_now();
            if (!editing && changed_elsewhere()) load();
            show();
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        else if (m.type == MSG_KEY) key(m.a, m.d);
        else if (m.type == MSG_FOCUS) {
            if (!m.a) continue;
            if (!editing) load(); /* (the contacts' birthdays, too) */
        } else if (m.type == MSG_WHEEL) {
            if (m.a < win->width - SIDE) {
                if (week) hour_scroll += m.c * HOUR;
                else step_month(m.c < 0 ? -1 : 1);
            } else if (in_notes) textbox_wheel(&notes, m.c);
        } else if (m.type == MSG_MOUSE) {
            mouse_x = m.a, mouse_y = m.b;
            if (m.c & ~buttons & MOUSE_LEFT) {
                clicked = 1;
                twice = uptime_ms() - last < 400 && m.a - last_x < 4 && last_x - m.a < 4 && m.b - last_y < 4 && last_y - m.b < 4;
                last = uptime_ms(), last_x = m.a, last_y = m.b;
            } else if (notes_held && (m.c & MOUSE_LEFT)) textbox_mouse(&notes, m.a - notes_x, m.b - notes_y, 0, 0);
            if (!(m.c & MOUSE_LEFT)) notes_held = 0;
            buttons = m.c;
        } else if (m.type != MSG_THEME) continue;
        gui_unsaved(win, editing && fields.line[F_TITLE].text[0]);
        if (clicked || !gui_waiting()) show();
    }
    return 0;
}
