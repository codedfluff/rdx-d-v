/* agenda - the calendar in a terminal.
   Usage: agenda [DATE] [DAYS]                 what there is from a day on (today, 7 days)
          agenda add "DATE [HH:MM[-HH:MM]]" TITLE   e.g. agenda add "2027-05-03 09:30-10:15" Dentist
          agenda import FILE.ics | export FILE.ics
   DATE is 2027-05-03, today or tomorrow. The calendar is ~/Calendar.ics. */
#include "agenda.h"
#include "gui.h"

static int number(const char *s, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + s[i] - '0';
    }
    return v;
}

/* A date at the start of the text; returns what is after it, or NULL. */
static const char *date(const char *s, i64 *day) {
    if (!strncmp(s, "today", 5)) return *day = agenda_now() / 1440, s + 5;
    if (!strncmp(s, "tomorrow", 8)) return *day = agenda_now() / 1440 + 1, s + 8;
    int y = number(s, 4), m = y > 0 && s[4] == '-' ? number(s + 5, 2) : -1, d = m > 0 && m < 13 && s[7] == '-' ? number(s + 8, 2) : -1;
    if (d < 1 || d > days_in_month(y, m)) return NULL;
    *day = day_number(y, m, d);
    return s + 10;
}

static const char *clock_time(const char *s, int *minute) {
    int h = number(s, 2), m = h >= 0 && h < 24 && s[2] == ':' ? number(s + 3, 2) : -1;
    if (m < 0 || m > 59) return NULL;
    *minute = h * 60 + m;
    return s + 5;
}

static int usage(void) {
    eprintf("usage: agenda [DATE] [DAYS]\n       agenda add \"DATE [HH:MM[-HH:MM]]\" TITLE\n       agenda import FILE.ics | export FILE.ics\n");
    return 1;
}

static int store(const agenda *a) {
    if (agenda_save(a, AGENDA_FILE) == 0) return 0;
    eprintf("agenda: %s could not be written\n", AGENDA_FILE);
    return 1;
}

int main(int argc, char **argv) {
    agenda a = {0};
    int mine = agenda_read(&a, AGENDA_FILE);
    if (mine < 0 && file_stat(AGENDA_FILE, NULL, NULL) == 0) {
        eprintf("agenda: %s cannot be read\n", AGENDA_FILE);
        return 1;
    }
    if (argc > 1 && !strcmp(argv[1], "add")) {
        if (argc < 4) return usage();
        agenda_event e;
        memset(&e, 0, sizeof(e));
        e.remind = NO_REMINDER;
        const char *p = date(argv[2], &e.day);
        if (!p) return usage();
        while (*p == ' ') p++;
        if (*p) {
            int end;
            if (!(p = clock_time(p, &e.minute))) return usage();
            e.length = 60;
            e.remind = 10;
            if (*p == '-') {
                if (!(p = clock_time(p + 1, &end))) return usage();
                e.length = end > e.minute ? end - e.minute : end + 1440 - e.minute;
            }
            if (*p) return usage();
        } else e.all_day = 1, e.length = 1440;
        for (int i = 3; i < argc; i++) snprintf(e.title + strlen(e.title), sizeof(e.title) - strlen(e.title), "%s%s", i > 3 ? " " : "", argv[i]);
        agenda_add(&a, &e);
        return store(&a);
    }
    if (argc == 3 && !strcmp(argv[1], "import")) {
        int n = agenda_read(&a, argv[2]);
        if (n < 0) {
            eprintf("agenda: %s cannot be read\n", argv[2]);
            return 1;
        }
        printf("%d event%s taken in\n", n, n == 1 ? "" : "s");
        return store(&a);
    }
    if (argc == 3 && !strcmp(argv[1], "export")) {
        if (agenda_save(&a, argv[2]) == 0) return 0;
        eprintf("agenda: %s could not be written\n", argv[2]);
        return 1;
    }
    agenda_birthdays(&a);
    i64 from = agenda_now() / 1440;
    int days = 7, at = 1;
    if (argc > at && date(argv[at], &from)) at++;
    if (argc > at) days = atoi(argv[at++]);
    if (argc > at || days < 1) return usage();
    int any = 0;
    for (i64 day = from; day < from + days; day++) {
        int which[100], n = agenda_day(&a, day, which, 100), y, m, d;
        date_of_day(day, &y, &m, &d);
        for (int i = 0; i < n; i++) {
            char when[30];
            const agenda_event *e = &a.events[which[i]];
            agenda_when(e, when, sizeof(when));
            printf("%.3s %04d-%02d-%02d  %-11s  %s%s%s\n", WEEKDAY_NAMES[day_of_week(y, m, d)], y, m, d, when, e->title, e->place[0] ? ", " : "", e->place);
            any = 1;
        }
    }
    if (!any) printf("nothing in %d day%s\n", days, days == 1 ? "" : "s");
    return 0;
}
