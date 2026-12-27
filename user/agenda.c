/* agenda.c - the calendar's events: iCalendar files, and which day has what. */
#include "agenda.h"
#include "people.h"

const char *const MONTH_NAMES[12] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
const char *const WEEKDAY_NAMES[7] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
static const char *const DAY_CODES[7] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
static const char *const COLOR_CODES[AGENDA_COLORS] = {"blue", "green", "orange", "red", "purple", "gray"};

unsigned agenda_color(int color) {
    static const unsigned COLORS[AGENDA_COLORS] = {0x2F7CC8, 0x3C9A4E, 0xD9822B, 0xC93C3C, 0x8456B8, 0x6B7888};
    return COLORS[color >= 0 && color < AGENDA_COLORS ? color : 0];
}

i64 agenda_now(void) { return (i64)(local_time() / 60); }

static int weekday_of(i64 day) { return (int)(((day + 3) % 7 + 7) % 7); } /* (1970-01-01 was a Thursday) */

/* ---- the list ---- */

agenda_event *agenda_add(agenda *a, const agenda_event *e) {
    if (a->count == a->room) {
        int room = a->room * 2 + 16;
        agenda_event *more = realloc(a->events, sizeof(agenda_event) * (size_t)room);
        if (!more) return NULL;
        a->events = more;
        a->room = room;
    }
    agenda_event *it = &a->events[a->count++];
    *it = *e;
    if (it->every < 1) it->every = 1;
    if (!it->uid[0]) {
        char uid[48];
        new_uid(uid);
        strcpy(it->uid, uid);
    }
    return it;
}

void agenda_remove(agenda *a, int i) {
    free(a->events[i].not_on);
    free(a->events[i].other);
    free(a->events[i].alarms);
    memmove(&a->events[i], &a->events[i + 1], sizeof(agenda_event) * (size_t)(a->count - i - 1));
    a->count--;
}

void agenda_free(agenda *a) {
    while (a->count) agenda_remove(a, a->count - 1);
    free(a->events);
    free(a->other);
    memset(a, 0, sizeof(*a));
}

void agenda_leave_out(agenda_event *e, i64 day) {
    i64 *more = realloc(e->not_on, sizeof(i64) * (size_t)(e->not_count + 1));
    if (!more) return;
    e->not_on = more;
    e->not_on[e->not_count++] = day;
}

void agenda_birthdays(agenda *a) {
    people p = {0};
    if (people_read(&p, PEOPLE_FILE) < 0) return;
    for (int i = 0; i < p.count; i++) {
        const person *one = &p.list[i];
        if (!one->born_month) continue;
        agenda_event e;
        memset(&e, 0, sizeof(e));
        snprintf(e.title, sizeof(e.title), "%s's birthday", one->name);
        if (one->born_year) snprintf(e.notes, sizeof(e.notes), "Born in %d", one->born_year);
        snprintf(e.uid, sizeof(e.uid), "birthday-%.60s", one->uid);
        e.day = day_number(one->born_year ? one->born_year : 1904, one->born_month, one->born_date);
        e.length = 1440;
        e.all_day = e.birthday = 1;
        e.repeat = YEARLY;
        e.remind = -9 * 60; /* (at nine on the day) */
        e.color = 4;
        agenda_add(a, &e);
    }
    people_free(&p);
}

/* ---- which days ---- */

int agenda_begins(const agenda_event *e, i64 day) {
    i64 apart = day - e->day;
    if (apart < 0 || (e->until && day > e->until)) return 0;
    for (int i = 0; i < e->not_count; i++)
        if (e->not_on[i] == day) return 0;
    if (apart == 0) return 1;
    int y, m, d, y0, m0, d0, every = e->every < 1 ? 1 : e->every;
    switch (e->repeat) {
    case DAILY: return apart % every == 0;
    case WEEKLY: {
        int own = weekday_of(e->day), is = weekday_of(day);
        unsigned days = e->days ? e->days : 1u << own;
        return (days >> is & 1) && ((day - is) - (e->day - own)) / 7 % every == 0;
    }
    case MONTHLY:
        date_of_day(day, &y, &m, &d);
        date_of_day(e->day, &y0, &m0, &d0);
        if (((y - y0) * 12 + m - m0) % every) return 0;
        if (!e->nth) return d == d0;
        if (weekday_of(day) != weekday_of(e->day)) return 0;
        return e->nth < 0 ? d + 7 > days_in_month(y, m) : (d - 1) / 7 + 1 == e->nth;
    case YEARLY:
        date_of_day(day, &y, &m, &d);
        date_of_day(e->day, &y0, &m0, &d0);
        if ((y - y0) % every || m != m0) return 0;
        return d == d0 || (m == 2 && d0 == 29 && d == 28 && days_in_month(y, 2) == 28); /* (the 29th: a day earlier) */
    }
    return 0;
}

i64 agenda_on(const agenda_event *e, i64 day) {
    i64 span = (e->minute + (e->length > 0 ? e->length - 1 : 0)) / 1440;
    if (e->repeat == ONCE) return day >= e->day && day <= e->day + span && agenda_begins(e, e->day) ? e->day : -1;
    if (span > 60) span = 60;
    for (i64 s = day; s >= day - span; s--)
        if (agenda_begins(e, s)) return s;
    return -1;
}

int agenda_day(const agenda *a, i64 day, int *which, int max) {
    int count = 0;
    for (int i = 0; i < a->count && count < max; i++) {
        const agenda_event *e = &a->events[i];
        i64 began = agenda_on(e, day);
        if (began < 0) continue;
        int at = e->all_day || began < day ? -1 : e->minute, k = count++;
        for (; k > 0; k--) {
            const agenda_event *o = &a->events[which[k - 1]];
            if ((o->all_day || agenda_on(o, day) < day ? -1 : o->minute) <= at) break;
            which[k] = which[k - 1];
        }
        which[k] = i;
    }
    return count;
}

void agenda_due(const agenda *a, i64 from, i64 to, void (*each)(const agenda_event *e, i64 day, void *arg), void *arg) {
    for (int i = 0; i < a->count; i++) {
        const agenda_event *e = &a->events[i];
        if (e->remind == NO_REMINDER) continue;
        for (i64 day = (from + e->remind) / 1440 - 1; day <= (to + e->remind) / 1440; day++) {
            i64 at = day * 1440 + e->minute - e->remind;
            if (at > from && at <= to && agenda_begins(e, day)) each(e, day, arg);
        }
    }
}

/* ---- in words ---- */

void agenda_when(const agenda_event *e, char *out, int max) {
    int end = (e->minute + e->length) % 1440;
    if (e->all_day) snprintf(out, (size_t)max, "All day");
    else if (!e->length) snprintf(out, (size_t)max, "%02d:%02d", e->minute / 60, e->minute % 60);
    else snprintf(out, (size_t)max, "%02d:%02d-%02d:%02d", e->minute / 60, e->minute % 60, end / 60, end % 60);
}

void agenda_repeats(const agenda_event *e, char *out, int max) {
    static const char *const UNITS[] = {"", "day", "week", "month", "year"};
    out[0] = 0;
    if (e->repeat == ONCE) return;
    int n = e->every > 2 ? snprintf(out, (size_t)max, "every %d %ss", e->every, UNITS[e->repeat]) : snprintf(out, (size_t)max, "every %s%s", e->every == 2 ? "second " : "", UNITS[e->repeat]);
    if (e->repeat == WEEKLY && e->days) {
        int first = 1;
        for (int i = 0; i < 7; i++)
            if (e->days >> i & 1 && n < max) n += snprintf(out + n, (size_t)(max - n), "%s%.3s", first ? " on " : ", ", WEEKDAY_NAMES[i]), first = 0;
    }
    if (e->until && n < max) {
        int y, m, d;
        date_of_day(e->until, &y, &m, &d);
        snprintf(out + n, (size_t)(max - n), " until %d %s %d", d, MONTH_NAMES[m - 1], y);
    }
}

/* ---- reading ---- */

static int digits(const char *s, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + s[i] - '0';
    }
    return v;
}

/* "20270503" or "20270503T093000" (Z: UTC). 1 if it is one; minute -1: only a date. */
static int read_time(const char *v, i64 *day, int *minute) {
    int y = digits(v, 4), m = y < 0 ? -1 : digits(v + 4, 2), d = m < 0 ? -1 : digits(v + 6, 2);
    if (y < 1 || m < 1 || m > 12 || d < 1 || d > days_in_month(y, m)) return 0;
    *day = day_number(y, m, d);
    *minute = -1;
    if (v[8] != 'T') return 1;
    int h = digits(v + 9, 2), min = h < 0 ? -1 : digits(v + 11, 2);
    if (h < 0 || h > 23 || min < 0 || min > 59) return 0;
    *minute = h * 60 + min;
    if (digits(v + 13, 2) >= 0 && v[15] == 'Z') {
        i64 at = *day * 1440 + *minute + time_zone_minutes();
        *day = at / 1440;
        *minute = (int)(at % 1440);
    }
    return 1;
}

/* "-P1DT2H30M" in minutes; no more than about two years. */
static int read_length(const char *v) {
    int sign = 1;
    i64 total = 0, n = 0;
    if (*v == '-') sign = -1, v++;
    else if (*v == '+') v++;
    for (; *v; v++) {
        if (*v >= '0' && *v <= '9') {
            if (n < 10000000) n = n * 10 + *v - '0';
            continue;
        }
        total += *v == 'W' ? n * 10080 : *v == 'D' ? n * 1440 : *v == 'H' ? n * 60 : *v == 'M' ? n : 0;
        n = 0;
        if (total > 1000000) total = 1000000;
    }
    return sign * (int)total;
}

static void read_rule(agenda_event *e, const char *v, int *times) {
    snprintf(e->rule, sizeof(e->rule), "%s", v);
    e->every = 1;
    while (*v) {
        char part[80];
        int n = 0;
        while (*v && *v != ';') {
            if (n < (int)sizeof(part) - 1) part[n++] = *v;
            v++;
        }
        part[n] = 0;
        if (*v) v++;
        if (!strcmp(part, "FREQ=DAILY")) e->repeat = DAILY;
        else if (!strcmp(part, "FREQ=WEEKLY")) e->repeat = WEEKLY;
        else if (!strcmp(part, "FREQ=MONTHLY")) e->repeat = MONTHLY;
        else if (!strcmp(part, "FREQ=YEARLY")) e->repeat = YEARLY;
        else if (!strncmp(part, "INTERVAL=", 9)) e->every = atoi(part + 9);
        else if (!strncmp(part, "COUNT=", 6)) *times = atoi(part + 6);
        else if (!strncmp(part, "UNTIL=", 6)) {
            i64 day;
            int minute;
            if (read_time(part + 6, &day, &minute)) e->until = day;
        } else if (!strncmp(part, "BYDAY=", 6)) {
            for (const char *p = part + 6; *p;) {
                int nth = atoi(p);
                while (*p == '-' || *p == '+' || (*p >= '0' && *p <= '9')) p++;
                for (int i = 0; i < 7; i++)
                    if (!strncmp(p, DAY_CODES[i], 2)) e->days |= 1u << i;
                if (nth) e->nth = nth;
                while (*p && *p != ',') p++;
                if (*p) p++;
            }
        }
    }
    if (e->every < 1 || e->every > 1000) e->every = 1;
    if (e->repeat != WEEKLY) e->days = 0;
    if (e->repeat != MONTHLY) e->nth = 0;
}

/* The last day of one that is only so many times. */
static void count_out(agenda_event *e, int times) {
    i64 day = e->day, last = e->day;
    int left_out = e->not_count;
    e->not_count = 0; /* (days that are left out are counted) */
    for (; times > 0 && day < e->day + 366 * 100; day++)
        if (agenda_begins(e, day)) last = day, times--;
    e->until = last;
    e->not_count = left_out;
}

int agenda_read(agenda *a, const char *path) { return agenda_take(a, vlines_read(path)); }

int agenda_take(agenda *a, char *text) {
    if (!text) return -1;
    int raw_room = (int)strlen(text) + 1, read = 0, inside = 0 /* 1 event, 2 its alarm, 3 something else */, deep = 0, times = 0, has_end = 0, end_minute = 0, alarm = NO_REMINDER;
    char *raw = malloc((size_t)raw_room), *at = text, *alarm_text = NULL;
    i64 end_day = 0;
    agenda_event e;
    vline line;
    memset(&e, 0, sizeof(e));
    while (raw && vline_next(&at, &line, raw, raw_room)) {
        const char *n = line.name;
        int begin = !strcmp(n, "BEGIN"), end = !strcmp(n, "END");
        if (inside == 3) {
            a->other = more_text(a->other, raw);
            deep += begin - end;
            if (!deep) inside = 0;
        } else if (inside == 2) {
            alarm_text = more_text(alarm_text, raw);
            if (!strcmp(n, "TRIGGER")) {
                char related[12];
                if (line.value[0] == '-' || line.value[0] == '+' || line.value[0] == 'P')
                    if (!vline_parameter(&line, "RELATED", related, sizeof(related)) || strcmp(related, "END")) alarm = -read_length(line.value);
            }
            deep += begin - end;
            if (deep) continue;
            inside = 1;
            if (alarm != NO_REMINDER && e.remind == NO_REMINDER) e.remind = alarm;
            else if (alarm_text) e.alarms = more_text(e.alarms, alarm_text); /* (a second one, or of another kind: kept) */
            free(alarm_text);
            alarm_text = NULL;
        } else if (!inside) {
            if (begin && !strcmp(line.value, "VEVENT")) {
                memset(&e, 0, sizeof(e));
                e.remind = NO_REMINDER;
                e.every = 1;
                e.day = -1000000000;
                times = has_end = 0;
                inside = 1;
            } else if (begin && strcmp(line.value, "VCALENDAR")) {
                a->other = more_text(a->other, raw);
                inside = 3;
                deep = 1;
            }
        } else if (begin) {
            inside = 2;
            deep = 1;
            alarm = NO_REMINDER;
            alarm_text = more_text(NULL, raw);
        } else if (end) {
            inside = 0;
            if (e.day == -1000000000) {
                free(e.other);
                free(e.alarms);
                free(e.not_on);
                continue;
            }
            if (has_end) {
                i64 length = (end_day - e.day) * 1440 + (e.all_day ? 0 : end_minute - e.minute);
                e.length = length < 0 ? 0 : length > 100000000 ? 100000000 : (int)length;
            }
            if (e.all_day && e.length < 1440) e.length = 1440;
            if (times > 0) count_out(&e, times);
            if (e.repeat != ONCE && e.repeat != WEEKLY && e.nth && !agenda_begins(&e, e.day)) e.nth = 0;
            for (int i = 0; e.uid[0] && !(e.other && strstr(e.other, "RECURRENCE-ID")) && i < a->count; i++)
                if (!strcmp(a->events[i].uid, e.uid)) {
                    agenda_remove(a, i);
                    break;
                }
            if (agenda_add(a, &e)) read++;
        } else if (!strcmp(n, "UID")) snprintf(e.uid, sizeof(e.uid), "%s", line.value);
        else if (!strcmp(n, "SUMMARY")) vline_text(line.value, e.title, sizeof(e.title));
        else if (!strcmp(n, "LOCATION")) vline_text(line.value, e.place, sizeof(e.place));
        else if (!strcmp(n, "DESCRIPTION") && strlen(line.value) < sizeof(e.notes)) vline_text(line.value, e.notes, sizeof(e.notes));
        else if (!strcmp(n, "DTSTART")) {
            int minute;
            if (read_time(line.value, &e.day, &minute)) e.all_day = minute < 0, e.minute = minute < 0 ? 0 : minute;
        } else if (!strcmp(n, "DTEND")) {
            has_end = read_time(line.value, &end_day, &end_minute);
        } else if (!strcmp(n, "DURATION")) {
            e.length = read_length(line.value);
            if (e.length < 0) e.length = 0;
        } else if (!strcmp(n, "RRULE")) read_rule(&e, line.value, &times);
        else if (!strcmp(n, "EXDATE")) {
            for (const char *p = line.value; *p;) {
                i64 day;
                int minute;
                if (read_time(p, &day, &minute)) agenda_leave_out(&e, day);
                while (*p && *p != ',') p++;
                if (*p) p++;
            }
        } else if (!strcmp(n, "COLOR")) {
            for (int i = 0; i < AGENDA_COLORS; i++)
                if (!strcmp(line.value, COLOR_CODES[i])) e.color = i;
        } else if (strcmp(n, "DTSTAMP")) e.other = more_text(e.other, raw);
    }
    if (inside == 1 || inside == 2) {
        free(e.other);
        free(e.alarms);
        free(e.not_on);
    }
    free(alarm_text);
    free(raw);
    free(text);
    return read;
}

/* ---- writing ---- */

static void put_time(vout *o, const char *name, i64 day, int minute, int only_date) {
    char what[40], text[24];
    int y, m, d;
    date_of_day(day + minute / 1440, &y, &m, &d);
    minute %= 1440;
    snprintf(what, sizeof(what), "%s%s", name, only_date ? ";VALUE=DATE" : "");
    if (only_date) snprintf(text, sizeof(text), "%04d%02d%02d", y, m, d);
    else snprintf(text, sizeof(text), "%04d%02d%02dT%02d%02d00", y, m, d, minute / 60, minute % 60);
    vout_line(o, what, text);
}

static void put_event(vout *o, const agenda_event *e) {
    static const char *const FREQ[] = {"", "DAILY", "WEEKLY", "MONTHLY", "YEARLY"};
    char text[200], now[20];
    vout_line(o, "BEGIN", "VEVENT");
    vout_line(o, "UID", e->uid);
    format_time(time_now(), now);
    snprintf(text, sizeof(text), "%.4s%.2s%.2sT%.2s%.2s%.2sZ", now, now + 5, now + 8, now + 11, now + 14, now + 17);
    vout_line(o, "DTSTAMP", text);
    put_time(o, "DTSTART", e->day, e->minute, e->all_day);
    put_time(o, "DTEND", e->day, e->minute + e->length, e->all_day);
    vout_words(o, "SUMMARY", e->title);
    vout_words(o, "LOCATION", e->place);
    vout_words(o, "DESCRIPTION", e->notes);
    if (e->color) vout_line(o, "COLOR", COLOR_CODES[e->color]);
    if (e->rule[0]) vout_line(o, "RRULE", e->rule);
    else if (e->repeat != ONCE) {
        int n = snprintf(text, sizeof(text), "FREQ=%s", FREQ[e->repeat]);
        if (e->every > 1) n += snprintf(text + n, sizeof(text) - (size_t)n, ";INTERVAL=%d", e->every);
        if (e->repeat == WEEKLY && e->days) {
            n += snprintf(text + n, sizeof(text) - (size_t)n, ";BYDAY=");
            for (int i = 0, first = 1; i < 7; i++)
                if (e->days >> i & 1) n += snprintf(text + n, sizeof(text) - (size_t)n, "%s%s", first ? "" : ",", DAY_CODES[i]), first = 0;
        }
        if (e->repeat == MONTHLY && e->nth) n += snprintf(text + n, sizeof(text) - (size_t)n, ";BYDAY=%d%s", e->nth, DAY_CODES[weekday_of(e->day)]);
        if (e->until) {
            int y, m, d;
            date_of_day(e->until, &y, &m, &d);
            snprintf(text + n, sizeof(text) - (size_t)n, e->all_day ? ";UNTIL=%04d%02d%02d" : ";UNTIL=%04d%02d%02dT235959", y, m, d);
        }
        vout_line(o, "RRULE", text);
    }
    for (int i = 0; i < e->not_count; i++) put_time(o, "EXDATE", e->not_on[i], e->minute, e->all_day);
    vout_raw(o, e->other);
    if (e->remind != NO_REMINDER) {
        int by = e->remind < 0 ? -e->remind : e->remind;
        vout_line(o, "BEGIN", "VALARM");
        vout_line(o, "ACTION", "DISPLAY");
        vout_words(o, "DESCRIPTION", e->title[0] ? e->title : "Reminder");
        snprintf(text, sizeof(text), "%sPT%dM", e->remind > 0 ? "-" : "", by);
        vout_line(o, "TRIGGER", text);
        vout_line(o, "END", "VALARM");
    }
    vout_raw(o, e->alarms);
    vout_line(o, "END", "VEVENT");
}

static vout written(const agenda *a) {
    vout o = {0};
    vout_line(&o, "BEGIN", "VCALENDAR");
    vout_line(&o, "VERSION", "2.0");
    vout_line(&o, "PRODID", "-//RDX//Calendar//EN");
    vout_raw(&o, a->other);
    for (int i = 0; i < a->count; i++)
        if (!a->events[i].birthday) put_event(&o, &a->events[i]);
    vout_line(&o, "END", "VCALENDAR");
    return o;
}

char *agenda_text(const agenda *a) {
    vout o = written(a);
    return vout_text(&o);
}

int agenda_save(const agenda *a, const char *path) {
    vout o = written(a);
    return vout_save(&o, path);
}
