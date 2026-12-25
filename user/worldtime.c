/* worldtime.c - the time in other cities (see worldtime.h). The rules for
   summer time are the ones in force in 2026. */
#include "worldtime.h"

int days_in_month(int year, int month) {
    static const char DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return DAYS[month - 1] + (month == 2 && year % 4 == 0 && (year % 100 || year % 400 == 0));
}

int day_of_week(int year, int month, int day) { return (int)((day_number(year, month, day) + 3) % 7); }

/* Days since 1970-01-01. */
i64 day_number(int year, int month, int day) {
    year -= month <= 2;
    i64 era = year / 400, of_era = year - era * 400;
    i64 of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

enum { SUMMER_NONE, SUMMER_EUROPE, SUMMER_AMERICA, SUMMER_AUSTRALIA };

static const struct { const char *name; short minutes; char summer; } CITIES[] = {
    {"London", 0, SUMMER_EUROPE}, {"Dublin", 0, SUMMER_EUROPE}, {"Lisbon", 0, SUMMER_EUROPE}, {"Reykjavik", 0, 0}, {"Paris", 60, SUMMER_EUROPE},
    {"Berlin", 60, SUMMER_EUROPE}, {"Madrid", 60, SUMMER_EUROPE}, {"Rome", 60, SUMMER_EUROPE}, {"Amsterdam", 60, SUMMER_EUROPE}, {"Brussels", 60, SUMMER_EUROPE},
    {"Vienna", 60, SUMMER_EUROPE}, {"Zurich", 60, SUMMER_EUROPE}, {"Stockholm", 60, SUMMER_EUROPE}, {"Oslo", 60, SUMMER_EUROPE}, {"Copenhagen", 60, SUMMER_EUROPE},
    {"Warsaw", 60, SUMMER_EUROPE}, {"Prague", 60, SUMMER_EUROPE}, {"Budapest", 60, SUMMER_EUROPE}, {"Athens", 120, SUMMER_EUROPE}, {"Helsinki", 120, SUMMER_EUROPE},
    {"Bucharest", 120, SUMMER_EUROPE}, {"Kyiv", 120, SUMMER_EUROPE}, {"Johannesburg", 120, 0}, {"Lagos", 60, 0}, {"Nairobi", 180, 0}, {"Istanbul", 180, 0},
    {"Moscow", 180, 0}, {"Riyadh", 180, 0}, {"Dubai", 240, 0}, {"Karachi", 300, 0}, {"Delhi", 330, 0}, {"Mumbai", 330, 0}, {"Dhaka", 360, 0}, {"Bangkok", 420, 0},
    {"Jakarta", 420, 0}, {"Hanoi", 420, 0}, {"Singapore", 480, 0}, {"Hong Kong", 480, 0}, {"Beijing", 480, 0}, {"Shanghai", 480, 0}, {"Taipei", 480, 0}, {"Manila", 480, 0},
    {"Perth", 480, 0}, {"Tokyo", 540, 0}, {"Seoul", 540, 0}, {"Brisbane", 600, 0}, {"Sydney", 600, SUMMER_AUSTRALIA}, {"Melbourne", 600, SUMMER_AUSTRALIA},
    {"Sao Paulo", -180, 0}, {"Buenos Aires", -180, 0}, {"New York", -300, SUMMER_AMERICA}, {"Toronto", -300, SUMMER_AMERICA}, {"Miami", -300, SUMMER_AMERICA},
    {"Boston", -300, SUMMER_AMERICA}, {"Washington", -300, SUMMER_AMERICA}, {"Lima", -300, 0}, {"Bogota", -300, 0}, {"Chicago", -360, SUMMER_AMERICA},
    {"Dallas", -360, SUMMER_AMERICA}, {"Mexico City", -360, 0}, {"Denver", -420, SUMMER_AMERICA}, {"Phoenix", -420, 0}, {"Los Angeles", -480, SUMMER_AMERICA},
    {"San Francisco", -480, SUMMER_AMERICA}, {"Seattle", -480, SUMMER_AMERICA}, {"Vancouver", -480, SUMMER_AMERICA}, {"Honolulu", -600, 0}, {"UTC", 0, 0},
};
#define CITY_COUNT (int)(sizeof(CITIES) / sizeof(CITIES[0]))

/* The day number of a month's nth Sunday (0: its last). */
static i64 nth_sunday(int year, int month, int nth) {
    int days = days_in_month(year, month);
    int first = 1 + (6 - day_of_week(year, month, 1));
    int day = first + (nth ? nth - 1 : (days - first) / 7) * 7;
    return day_number(year, month, day);
}

int city_minutes(int i, u64 utc) {
    char text[20];
    int base = CITIES[i].minutes;
    format_time(utc, text);
    int year = atoi(text);
    i64 now = (i64)utc, hour = 3600, day = 86400, local = now + base * 60;
    switch (CITIES[i].summer) {
    case SUMMER_EUROPE: return base + 60 * (now >= nth_sunday(year, 3, 0) * day + hour && now < nth_sunday(year, 10, 0) * day + hour);
    case SUMMER_AMERICA: return base + 60 * (local >= nth_sunday(year, 3, 2) * day + 2 * hour && local < nth_sunday(year, 11, 1) * day + hour);
    case SUMMER_AUSTRALIA: return base + 60 * !(local >= nth_sunday(year, 4, 1) * day + 2 * hour && local < nth_sunday(year, 10, 1) * day + 2 * hour);
    }
    return base;
}

int city_count(void) { return CITY_COUNT; }
const char *city_name(int i) { return CITIES[i].name; }

int city_find(const char *text) {
    size_t n = strlen(text);
    for (int i = 0; n && i < CITY_COUNT; i++)
        if (!strncasecmp(CITIES[i].name, text, n)) return i;
    return -1;
}
