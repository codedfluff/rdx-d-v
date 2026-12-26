/* cal - a calendar: this month, cal 2027 (a whole year), cal 3 2027 (March).
   The weeks begin on Monday; -s: on Sunday. Today is in colour. */
#include "rdx.h"

static const char *const MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
static int sunday_first, today_y, today_m, today_d;

static int days_in(int y, int m) {
    static const int DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && (y % 4 == 0 && (y % 100 || y % 400 == 0)) ? 29 : DAYS[m - 1];
}

/* 0 = Monday */
static int weekday(int y, int m, int d) {
    if (m < 3) m += 12, y--;
    return (d + 13 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400 + 5) % 7;
}

/* One row of a month: 0 its name, 1 the days' names, 2 to 7 the weeks. */
static void row(int y, int m, int n, int with_year) {
    char title[32];
    if (n == 0) {
        if (with_year) snprintf(title, sizeof(title), "%s %d", MONTHS[m - 1], y);
        else snprintf(title, sizeof(title), "%s", MONTHS[m - 1]);
        int before = (20 - (int)strlen(title)) / 2;
        printf("%*s%-*s", before, "", 20 - before, title);
        return;
    }
    if (n == 1) {
        printf(sunday_first ? "Su Mo Tu We Th Fr Sa" : "Mo Tu We Th Fr Sa Su");
        return;
    }
    int first = weekday(y, m, 1) + sunday_first;
    int day = (n - 2) * 7 - first % 7 + 1;
    for (int i = 0; i < 7; i++, day++) {
        if (i) putchar(' ');
        if (day < 1 || day > days_in(y, m)) {
            printf("  ");
            continue;
        }
        int is_today = y == today_y && m == today_m && day == today_d && isatty(1);
        if (is_today) screen_color(0x5AF78E);
        printf("%2d", day);
        if (is_today) screen_color(COLOR_DEFAULT);
    }
}

int main(int argc, char **argv) {
    char now[20];
    format_time(local_time(), now);
    today_y = atoi(now), today_m = atoi(now + 5), today_d = atoi(now + 8);
    if (argc > 1 && !strcmp(argv[1], "-s")) sunday_first = 1, argc--, argv++;
    int y = argc > 1 ? atoi(argv[argc - 1]) : today_y, m = argc > 2 ? atoi(argv[1]) : argc > 1 ? 0 : today_m;
    if (argc > 3 || y < 1 || y > 9999 || m < 0 || m > 12) {
        eprintf("usage: cal [-s] [[month] year]\n");
        return 1;
    }
    if (m) {
        for (int n = 0; n < 8; n++) row(y, m, n, 1), putchar('\n');
        return 0;
    }
    printf("%32s%d\n", "", y);
    for (int q = 1; q <= 12; q += 3) {
        putchar('\n');
        for (int n = 0; n < 8; n++) {
            for (int k = 0; k < 3; k++) row(y, q + k, n, 0), printf(k < 2 ? "   " : "\n");
        }
    }
    return 0;
}
