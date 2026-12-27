/* desktop/answers.c - what the start menu's search works out by itself
   (part of desktop.c): sums ("12*7.5") and units ("5 km in miles": sums.c), days
   ("days until 2027-07-01", "today + 30") and the time in other places
   ("time in Tokyo"). */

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

/* ---- days ---- */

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

/* "time in tokyo" */
static int work_out_time(const char *text, char *out, int max) {
    while (*text == ' ') text++;
    if (strncasecmp(text, "time in ", 8) && strncasecmp(text, "time ", 5)) return 0;
    text += strncasecmp(text, "time in ", 8) ? 5 : 8;
    size_t n = strlen(text);
    while (n && text[n - 1] == ' ') n--;
    if (n < 2) return 0;
    char name[60];
    snprintf(name, n + 1 < sizeof(name) ? n + 1 : sizeof(name), "%s", text);
    int city = city_find(name);
    if (city < 0) return 0;
    u64 utc = time_now(), there = utc + (u64)((i64)city_minutes(city, utc) * 60);
    char when[20], day[40];
    format_time(there, when);
    when[16] = 0;
    day_text((i64)(there / 86400), day, sizeof(day));
    *strchr(day, ',') = 0;
    snprintf(out, (size_t)max, "%s in %s, %s", when + 11, city_name(city), day);
    return 1;
}

/* Any of them; 0 if the text asks for none. */
static int answer_to(const char *text, char *out, int max) {
    return sum_question(text, out, (size_t)max) || unit_question(text, out, (size_t)max) || work_out_days(text, out, max) || work_out_time(text, out, max);
}
