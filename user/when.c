/* when.c - see when.h. */
#include "when.h"
#include "tools.h"
#include "vlines.h"
#include "worldtime.h"

static const char *const DAYS[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
static const char *const MONTHS[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"};

/* A name, or its first three letters; -1: none of them. */
static int name_of(const char *s, size_t n, const char *const *names, int count) {
    for (int i = 0; i < count; i++) if (n >= 3 && n <= strlen(names[i]) && !strncasecmp(s, names[i], n)) return i;
    return -1;
}
static int number(const char **s) {
    int v = 0;
    if (**s < '0' || **s > '9') return -1;
    while (**s >= '0' && **s <= '9' && v < 100000) v = v * 10 + *(*s)++ - '0';
    return v;
}

/* One field of cron: *, 5, 1-5, 0-59/10, lists of them. */
static int field(const char *s, size_t len, int low, int high, const char *const *names, int name_count, int name_low, u64 *out) {
    const char *end = s + len;
    *out = 0;
    while (s < end) {
        int a, b, step = 1;
        if (*s == '*') a = low, b = high, s++;
        else {
            for (int k = 0; k < 2; k++) {
                size_t n = 0;
                while (s + n < end && ((s[n] | 32) >= 'a' && (s[n] | 32) <= 'z')) n++;
                int v = n ? name_of(s, n, names, name_count) : number(&s);
                if (v < 0) return -1;
                if (n) v += name_low, s += n;
                if (!k) a = b = v;
                else b = v;
                if (!k && s < end && *s == '-') s++;
                else break;
            }
            if (s < end && *s == '/') b = a == b ? high : b;
        }
        if (s < end && *s == '/') { s++; if ((step = number(&s)) < 1) return -1; }
        if (a < low || b > high || a > high) return -1;
        if (b < a) { /* (fri-mon) */
            if (names != DAYS) return -1;
            for (int i = a; i <= 6; i += step) *out |= 1ull << i;
            a = 0;
        }
        for (int i = a; i <= b; i += step) *out |= 1ull << i;
        if (s < end && *s++ != ',') return -1;
        if (s == end && s[-1] == ',') return -1;
    }
    return *out ? 0 : -1;
}

/* 7:30; nothing: midnight. */
static int clock_of(const char *s, When *w) {
    int h = 0, m = 0;
    while (*s == ' ') s++;
    if (*s) {
        if ((h = number(&s)) < 0 || h > 23) return -1;
        if (*s == ':') { s++; if ((m = number(&s)) < 0 || m > 59) return -1; }
        while (*s == ' ') s++;
        if (*s) return -1;
    }
    w->hours = 1u << h, w->minutes = 1ull << m;
    return 0;
}

int when_read(const char *s, When *w) {
    memset(w, 0, sizeof(*w));
    while (*s == ' ' || *s == '@') s++;
    size_t n = strcspn(s, " ");
    w->days = 0xFFFFFFFE, w->months = 0x1FFE, w->weekdays = 127, w->any_day = w->any_weekday = 1;
#define WORD(x) (n == sizeof(x) - 1 && !strncasecmp(s, x, n))
    if (WORD("every")) {
        for (s += n; *s == ' ';) s++;
        int v = number(&s);
        while (*s == ' ') s++;
        int unit = !*s || *s == 'm' ? 60 : *s == 'h' ? 3600 : *s == 'd' ? 86400 : 0;
        if (v < 1 || !unit || v > 100000) return -1;
        w->every = v * unit;
        return 0;
    }
    if (WORD("once")) {
        int y, m, d;
        for (s += n; *s == ' ';) s++;
        if ((y = number(&s)) < 1970 || y > 9999 || *s++ != '-' || (m = number(&s)) < 1 || m > 12 || *s++ != '-' || (d = number(&s)) < 1 || d > days_in_month(y, m) || clock_of(s, w)) return -1;
        int h = 0, k = 0;
        while (!(w->hours >> h & 1)) h++;
        while (!(w->minutes >> k & 1)) k++;
        w->once = day_number(y, m, d) * 86400 + h * 3600 + k * 60;
        return 0;
    }
    if (WORD("hourly")) { w->hours = 0xFFFFFF, w->minutes = 1; return s[strspn(s + n, " ") + n] ? -1 : 0; }
    if (WORD("daily")) return clock_of(s + n, w);
    if (WORD("weekdays")) { w->weekdays = 0x3E, w->any_weekday = 0; return clock_of(s + n, w); }
    if (WORD("weekend") || WORD("weekends")) { w->weekdays = 0x41, w->any_weekday = 0; return clock_of(s + n, w); }
    if (WORD("weekly")) { w->weekdays = 2, w->any_weekday = 0; return clock_of(s + n, w); }
    if (WORD("monthly")) { w->days = 2, w->any_day = 0; return clock_of(s + n, w); }
    u64 bits;
    if ((*s | 32) >= 'a' && (*s | 32) <= 'z') { /* monday,friday 18:00 */
        if (field(s, n, 0, 6, DAYS, 7, 0, &bits)) return -1;
        w->weekdays = (unsigned)bits, w->any_weekday = 0;
        return clock_of(s + n, w);
    }
    if (field(s, n, 0, 59, NULL, 0, 0, &w->minutes)) return -1;
    static const struct { int low, high; } RANGE[4] = {{0, 23}, {1, 31}, {1, 12}, {0, 7}};
    for (int i = 0; i < 4; i++) {
        for (s += n; *s == ' ';) s++;
        if (!(n = strcspn(s, " ")) || field(s, n, RANGE[i].low, RANGE[i].high, i == 2 ? MONTHS : i == 3 ? DAYS : NULL, i == 2 ? 12 : i == 3 ? 7 : 0, i == 2, &bits)) return -1;
        if (i == 0) w->hours = (unsigned)bits;
        if (i == 1) w->days = (unsigned)bits, w->any_day = *s == '*';
        if (i == 2) w->months = (unsigned)bits;
        if (i == 3) w->weekdays = (unsigned)((bits | bits >> 7) & 127), w->any_weekday = *s == '*';
    }
    return s[n + strspn(s + n, " ")] ? -1 : 0;
}

i64 when_next(const When *w, i64 after) {
    if (after < 0) after = 0;
    if (w->once) return w->once > after ? w->once : -1;
    if (w->every) return (after / w->every + 1) * w->every;
    i64 t = (after / 60 + 1) * 60, day = t / 86400;
    int minute = (int)(t % 86400 / 60);
    for (int i = 0; i < 3660; i++, day++, minute = 0) {
        int y, m, d, on = (int)((day + 4) % 7); /* (1970 began on a Thursday) */
        date_of_day(day, &y, &m, &d);
        if (!(w->months >> m & 1)) continue;
        int a = w->days >> d & 1, b = w->weekdays >> on & 1;
        if (!(w->any_day || w->any_weekday ? a && b : a || b)) continue;
        for (int h = minute / 60; h < 24; h++) {
            if (!(w->hours >> h & 1)) continue;
            for (int k = h == minute / 60 ? minute % 60 : 0; k < 60; k++) if (w->minutes >> k & 1) return day * 86400 + h * 3600 + k * 60;
        }
    }
    return -1;
}

int tasks_read(const char *path, Task **out) {
    char *text = read_all(path, NULL);
    int n, count = 0;
    *out = NULL;
    if (!text) return 0;
    char **lines = split_lines(text, &n);
    Task *all = lines ? calloc((size_t)n + 1, sizeof(Task)) : NULL;
    for (int i = 0; all && i < n; i++) {
        char *s = lines[i], *bar;
        Task *t = &all[count];
        When w;
        while (*s == ' ' || *s == '#') t->off |= *s++ == '#';
        if (!(bar = strstr(s, " | "))) { t->off = 0; continue; } /* (a remark) */
        *bar = 0, bar += 3;
        while (*bar == ' ') bar++;
        size_t len = strlen(bar);
        while (len && (unsigned char)bar[len - 1] <= ' ') bar[--len] = 0;
        if (!len || len >= sizeof(t->command) || strlen(s) >= sizeof(t->when) || when_read(s, &w) != 0) { t->off = 0; continue; }
        strcpy(t->when, s), strcpy(t->command, bar);
        t->id = crc32_of(crc32_of(0, t->when, strlen(t->when)), t->command, len);
        count++;
    }
    free(lines), free(text);
    *out = all;
    return all ? count : 0;
}
