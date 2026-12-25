/* desktop/answers.c - what the start menu's search works out by itself
   (part of desktop.c): sums ("12*7.5"), units ("5 km in miles"), days
   ("days until 2027-07-01", "today + 30") and the time in other places
   ("time in Tokyo"). */

/* ---- a small calculator ---- */

static const char *sum_at;
static int sum_bad;

static double sum_expression(void);

static void sum_space(void) {
    while (*sum_at == ' ') sum_at++;
}

static double sum_value(void) {
    sum_space();
    if (*sum_at == '-') {
        sum_at++;
        return -sum_value();
    }
    if (*sum_at == '(') {
        sum_at++;
        double v = sum_expression();
        sum_space();
        if (*sum_at == ')') sum_at++;
        else sum_bad = 1;
        return v;
    }
    double v = 0, place = 1;
    int digits = 0;
    for (; *sum_at >= '0' && *sum_at <= '9'; sum_at++, digits++) v = v * 10 + (*sum_at - '0');
    if (*sum_at == '.')
        for (sum_at++; *sum_at >= '0' && *sum_at <= '9'; sum_at++, digits++) v += (*sum_at - '0') * (place /= 10);
    if (!digits) sum_bad = 1;
    return v;
}

static double sum_product(void) {
    double v = sum_value();
    for (;;) {
        sum_space();
        if (*sum_at == '*' || *sum_at == 'x') {
            sum_at++;
            v *= sum_value();
        } else if (*sum_at == '/') {
            sum_at++;
            double by = sum_value();
            if (by == 0) sum_bad = 1;
            else v /= by;
        } else {
            return v;
        }
    }
}

static double sum_expression(void) {
    double v = sum_product();
    for (;;) {
        sum_space();
        if (*sum_at == '+') {
            sum_at++;
            v += sum_product();
        } else if (*sum_at == '-') {
            sum_at++;
            v -= sum_product();
        } else {
            return v;
        }
    }
}

/* A number as text, to six places; 0 if it is too big. */
static int number_text(double v, char *out, int max) {
    if (v != v || v > 1e15 || v < -1e15) return 0;
    int minus = v < 0;
    if (minus) v = -v;
    i64 whole = (i64)v, part = (i64)((v - (double)whole) * 1000000 + 0.5);
    if (part >= 1000000) {
        whole++;
        part -= 1000000;
    }
    int n = 0;
    char digits[24], fraction[8];
    do digits[n++] = (char)('0' + whole % 10);
    while (whole /= 10);
    int at = 0;
    if (minus) out[at++] = '-';
    while (n && at < max - 9) out[at++] = digits[--n];
    if (part) {
        for (int i = 5; i >= 0; i--, part /= 10) fraction[i] = (char)('0' + part % 10);
        int last = 6;
        while (last && fraction[last - 1] == '0') last--;
        out[at++] = '.';
        for (int i = 0; i < last; i++) out[at++] = fraction[i];
    }
    out[at] = 0;
    return 1;
}

/* The answer to a sum, as text; 0 if the text is not one. */
static int work_out(const char *text, char *out, int max) {
    int operators = 0;
    for (const char *p = text; *p; p++) {
        if (!strchr("0123456789.+-*/x() ", *p)) return 0;
        operators += p > text && strchr("+-*/x", *p) != NULL;
    }
    if (!operators) return 0;
    sum_at = text;
    sum_bad = 0;
    double v = sum_expression();
    sum_space();
    if (sum_bad || *sum_at) return 0;
    return number_text(v, out, max);
}

/* ---- units: each is so many of its kind's first one ---- */

typedef struct {
    int kind; /* 1 length (m), 2 weight (kg), 3 volume (l), 4 time (s), 5 data (bytes), 6 speed (m/s), 7 area (m2), 8 temperature */
    const char *names; /* the first is how it is written in the answer */
    double size;
} Unit;

static const Unit UNITS[] = {
    {1, "m metre metres meter meters", 1}, {1, "km kilometre kilometres kilometer kilometers", 1000}, {1, "cm centimetre centimetres centimeter centimeters", 0.01},
    {1, "mm millimetre millimetres millimeter millimeters", 0.001}, {1, "miles mile mi", 1609.344}, {1, "yards yard yd", 0.9144}, {1, "feet foot ft", 0.3048},
    {1, "inches inch in", 0.0254}, {1, "nmi", 1852},
    {2, "kg kilo kilos kilogram kilograms", 1}, {2, "g gram grams", 0.001}, {2, "mg milligram milligrams", 0.000001}, {2, "t tonne tonnes ton tons", 1000},
    {2, "lb lbs pound pounds", 0.45359237}, {2, "oz ounce ounces", 0.028349523125}, {2, "st stone", 6.35029318},
    {3, "l litre litres liter liters", 1}, {3, "ml millilitre millilitres milliliter milliliters", 0.001}, {3, "cups cup", 0.2365882365},
    {3, "gal gallon gallons", 3.785411784}, {3, "pints pint pt", 0.473176473}, {3, "tbsp tablespoon tablespoons", 0.01478676478}, {3, "tsp teaspoon teaspoons", 0.00492892159},
    {4, "s sec second seconds", 1}, {4, "minutes minute min mins", 60}, {4, "hours hour h hr hrs", 3600}, {4, "days day d", 86400}, {4, "weeks week", 604800},
    {4, "years year", 31557600},
    {5, "bytes byte b", 1}, {5, "kB kb", 1000}, {5, "MB mb", 1e6}, {5, "GB gb", 1e9}, {5, "TB tb", 1e12}, {5, "KiB kib", 1024}, {5, "MiB mib", 1048576}, {5, "GiB gib", 1073741824.0},
    {5, "TiB tib", 1099511627776.0},
    {6, "m/s", 1}, {6, "km/h kmh kph", 1 / 3.6}, {6, "mph", 0.44704}, {6, "knots knot kn", 1852 / 3600.0},
    {7, "m2 sqm", 1}, {7, "km2", 1e6}, {7, "ha hectare hectares", 10000}, {7, "acres acre", 4046.8564224}, {7, "sqft ft2", 0.09290304},
    {8, "\xC2\xB0" "C c celsius", 0}, {8, "\xC2\xB0" "F f fahrenheit", 1}, {8, "K k kelvin", 2},
};
#define UNIT_COUNT (int)(sizeof(UNITS) / sizeof(UNITS[0]))

/* The word at *text (up to a space), which is moved past it. */
static int next_word(const char **text, char *out, int max) {
    const char *p = *text;
    int n = 0;
    while (*p == ' ') p++;
    for (; *p && *p != ' '; p++)
        if (n < max - 1) out[n++] = (char)tolower((unsigned char)*p);
    out[n] = 0;
    *text = p;
    return n;
}

/* Is `word` one of the words of `names` (any case)? */
static int one_of(const char *names, const char *word) {
    char name[24];
    while (next_word(&names, name, sizeof(name)))
        if (!strcmp(name, word)) return 1;
    return 0;
}

static const Unit *unit_named(const char *word) {
    for (int i = 0; *word && i < UNIT_COUNT; i++)
        if (one_of(UNITS[i].names, word)) return &UNITS[i];
    return NULL;
}

static double plain_number(const char **text, int *found) {
    const char *p = *text;
    double v = 0, place = 1;
    int minus = *p == '-', digits = 0;
    if (minus) p++;
    for (; *p >= '0' && *p <= '9'; p++, digits++) v = v * 10 + (*p - '0');
    if (*p == '.')
        for (p++; *p >= '0' && *p <= '9'; p++, digits++) v += (*p - '0') * (place /= 10);
    *found = digits > 0;
    if (digits) *text = p;
    return minus ? -v : v;
}

static double to_kelvin(double v, int scale) { return scale == 0 ? v + 273.15 : scale == 1 ? (v - 32) / 1.8 + 273.15 : v; }
static double from_kelvin(double k, int scale) { return scale == 0 ? k - 273.15 : scale == 1 ? (k - 273.15) * 1.8 + 32 : k; }

/* "5 km in miles", "100 f to c" */
static int convert_units(const char *text, char *out, int max) {
    int found;
    char from[24], word[24], to[24];
    while (*text == ' ') text++;
    double v = plain_number(&text, &found);
    if (!found) return 0;
    next_word(&text, from, sizeof(from));
    next_word(&text, word, sizeof(word));
    if (!strcmp(word, "in") || !strcmp(word, "to") || !strcmp(word, "as")) next_word(&text, to, sizeof(to));
    else return 0;
    const Unit *a = unit_named(from), *b = unit_named(to);
    if (!a || !b || a->kind != b->kind) return 0;
    double answer = a->kind == 8 ? from_kelvin(to_kelvin(v, (int)a->size), (int)b->size) : v * a->size / b->size;
    char number[40], name[24];
    if (!number_text(answer, number, sizeof(number))) return 0;
    int n = 0;
    while (b->names[n] && b->names[n] != ' ' && n < 23) name[n] = b->names[n], n++;
    name[n] = 0;
    snprintf(out, (size_t)max, "%s %s", number, name);
    return 1;
}

/* ---- days ---- */

/* Days since 1970-01-01. */
static i64 day_number(int year, int month, int day) {
    year -= month <= 2;
    i64 era = year / 400, of_era = year - era * 400;
    i64 of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

/* A date like 2027-07-01, "today", "tomorrow" or "christmas" as its day number; 0 if it is none. */
static i64 date_named(const char *word) {
    i64 today = (i64)(local_time() / 86400);
    if (!strcmp(word, "today") || !strcmp(word, "now")) return today;
    if (!strcmp(word, "tomorrow")) return today + 1;
    if (!strcmp(word, "yesterday")) return today - 1;
    char now[20];
    format_time(local_time(), now);
    int year = atoi(now);
    if (!strcmp(word, "christmas")) {
        i64 day = day_number(year, 12, 25);
        return day < today ? day_number(year + 1, 12, 25) : day;
    }
    int digits = 0;
    while (word[digits] >= '0' && word[digits] <= '9') digits++;
    if (digits != 4 || word[4] != '-') return 0;
    int month = atoi(word + 5);
    const char *dash = strchr(word + 5, '-');
    int day = dash ? atoi(dash + 1) : 0;
    year = atoi(word);
    if (year < 1970 || month < 1 || month > 12 || day < 1 || day > days_in(year, month)) return 0;
    return day_number(year, month, day);
}

static void day_text(i64 day, char *out, int max) {
    static const char *DAYS[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
    char text[20];
    format_time((u64)day * 86400, text);
    int year = atoi(text), month = atoi(text + 5), date = atoi(text + 8);
    snprintf(out, (size_t)max, "%s, %d %s %d", DAYS[weekday(year, month, date)], date, MONTHS[month - 1], year);
}

/* "days until 2027-07-01", "days since 2000-01-01", "today + 30" */
static int work_out_days(const char *text, char *out, int max) {
    char word[24], how[24], date[24];
    next_word(&text, word, sizeof(word));
    next_word(&text, how, sizeof(how));
    next_word(&text, date, sizeof(date));
    if (!strcmp(word, "days") && (!strcmp(how, "until") || !strcmp(how, "till") || !strcmp(how, "to") || !strcmp(how, "since"))) {
        i64 day = date_named(date), today = (i64)(local_time() / 86400);
        if (!day) return 0;
        i64 n = !strcmp(how, "since") ? today - day : day - today;
        snprintf(out, (size_t)max, n == 1 || n == -1 ? "%d day" : "%d days", (int)n);
        return 1;
    }
    if ((!strcmp(how, "+") || !strcmp(how, "-")) && date_named(word) && date[0] >= '0' && date[0] <= '9') {
        i64 day = date_named(word) + (*how == '+' ? 1 : -1) * (i64)atoi(date);
        if (day < 0 || day > 2900000) return 0;
        day_text(day, out, max);
        return 1;
    }
    return 0;
}

/* ---- the time elsewhere ---- */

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
    int days = days_in(year, month);
    int first = 1 + (6 - weekday(year, month, 1));
    int day = first + (nth ? nth - 1 : (days - first) / 7) * 7;
    return day_number(year, month, day);
}

/* How far a place is from UTC at a moment, in minutes. */
static int city_minutes(int i, u64 utc) {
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

/* "time in tokyo" */
static int work_out_time(const char *text, char *out, int max) {
    while (*text == ' ') text++;
    if (strncasecmp(text, "time in ", 8) && strncasecmp(text, "time ", 5)) return 0;
    text += strncasecmp(text, "time in ", 8) ? 5 : 8;
    size_t n = strlen(text);
    while (n && text[n - 1] == ' ') n--;
    if (n < 2) return 0;
    for (int i = 0; i < CITY_COUNT; i++) {
        if (strncasecmp(CITIES[i].name, text, n)) continue;
        u64 utc = time_now(), there = utc + (u64)((i64)city_minutes(i, utc) * 60);
        char when[20], day[40];
        format_time(there, when);
        when[16] = 0;
        day_text((i64)(there / 86400), day, sizeof(day));
        *strchr(day, ',') = 0;
        snprintf(out, (size_t)max, "%s in %s, %s", when + 11, CITIES[i].name, day);
        return 1;
    }
    return 0;
}

/* Any of them; 0 if the text asks for none. */
static int answer_to(const char *text, char *out, int max) {
    return work_out(text, out, max) || convert_units(text, out, max) || work_out_days(text, out, max) || work_out_time(text, out, max);
}
