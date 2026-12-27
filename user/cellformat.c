/* cellformat.c - numbers and dates as text and back (see cells.h): the
   format codes of spreadsheets, "#,##0.00", "0%", "yyyy-mm-dd h:mm",
   "[Red]-0.00", "0.00E+00", "# ?/?", with up to four parts between ";". */
#include "cells.h"
#include "numbers.h"
#include "worldtime.h"
#include "libc/math.h"

static const char *const MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
static const char *const DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

/* ---------------------------------------------------------------- dates */

double date_serial(int year, int month, int day) {
    int m = month - 1, y = year + (m >= 0 ? m / 12 : -((11 - m) / 12));
    m = ((m % 12) + 12) % 12;
    double d = (double)day_number(y, m + 1, 1) + 25569 + day - 1;
    return d < 61 ? d - 1 : d; /* (1900 counts as a leap year in these files: day 60 never was) */
}
void serial_date(double n, int *year, int *month, int *day, int *weekday) {
    i64 d = (i64)floor(n);
    if (weekday) *weekday = (int)(((d - 1) % 7 + 7) % 7);
    int y = 1900, m = 2, x = 29;
    if (d != 60) {
        i64 z = d - 25569 + (d < 60) + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
        i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
        x = (int)(doy - (153 * mp + 2) / 5 + 1), m = (int)(mp < 10 ? mp + 3 : mp - 9), y = (int)(yoe + era * 400 + (m <= 2));
    }
    if (year) *year = y;
    if (month) *month = m;
    if (day) *day = x;
}

/* ---------------------------------------------------------------- "General" */

void number_general(double n, int digits, char *out) {
    char d[24];
    int k = 0;
    if (n != n || isinf(n)) { strcpy(out, "#NUM!"); return; }
    if (n < 0) out[k++] = '-', n = -n;
    if (n == 0) { strcpy(out, "0"); return; }
    int count, exp;
    if (digits >= 17) exp = number_shortest(n, d, &count);
    else {
        exp = number_rounded(n, digits, 0, d);
        for (count = digits; count > 1 && d[count - 1] == '0';) count--;
    }
    /* 0.DIGITS x 10^exp */
    int large = exp > (digits < 11 ? 11 : 21) || exp < (digits < 11 ? -3 : -8);
    if (large && digits < 11 && count > 6) for (exp = number_rounded(n, 6, 0, d), count = 6; count > 1 && d[count - 1] == '0';) count--;
    if (large || exp > (digits < 11 ? 11 : 21) || exp < (digits < 11 ? -3 : -8)) {
        out[k++] = d[0];
        if (count > 1) { out[k++] = '.'; for (int i = 1; i < count; i++) out[k++] = d[i]; }
        snprintf(out + k, 8, "E%c%02d", exp - 1 < 0 ? '-' : '+', exp - 1 < 0 ? 1 - exp : exp - 1);
        return;
    }
    if (exp <= 0) {
        out[k++] = '0', out[k++] = '.';
        for (int i = exp; i < 0; i++) out[k++] = '0';
        for (int i = 0; i < count; i++) out[k++] = d[i];
    } else {
        for (int i = 0; i < exp || i < count; i++) {
            if (i == exp) out[k++] = '.';
            out[k++] = i < count ? d[i] : '0';
        }
    }
    out[k] = 0;
}

/* ---------------------------------------------------------------- the parts of a format */

typedef struct { char *s; size_t len, max; } Out;
static void put(Out *o, const char *s, size_t n) {
    for (size_t i = 0; i < n && o->len + 1 < o->max; i++) o->s[o->len++] = s[i];
    if (o->max) o->s[o->len] = 0;
}
static void puts_(Out *o, const char *s) { put(o, s, strlen(s)); }

/* What stands for itself: "text", \x, _x (as wide as x), *x (left out). Its length, 0: none. */
static size_t literal(const char *p, const char *end, Out *o) {
    if (*p == '"') {
        const char *q = p + 1;
        while (q < end && *q != '"') q++;
        if (o) put(o, p + 1, (size_t)(q - p - 1));
        return (size_t)(q - p) + (q < end);
    }
    if ((*p == '\\' || *p == '_' || *p == '*') && p + 1 < end) {
        size_t n = 1;
        while (p + 1 + n < end && (p[1 + n] & 0xC0) == 0x80) n++;
        if (o && *p == '\\') put(o, p + 1, n);
        if (o && *p == '_') put(o, " ", 1);
        return 1 + n;
    }
    if (*p == '[') {
        const char *q = p;
        while (q < end && *q != ']') q++;
        if (o && p[1] == '$') { /* [$EUR-407]: a currency */
            const char *e = p + 2;
            while (e < q && *e != '-') e++;
            put(o, p + 2, (size_t)(e - p - 2));
        }
        return (size_t)(q - p) + (q < end);
    }
    return 0;
}
static int elapsed(const char *p, const char *end) { /* [h] [mm] [s]: its letter */
    if (*p != '[' || p + 2 >= end || !strchr("hmsHMS", p[1])) return 0;
    int i = 1;
    while (p + i < end && p[i] == p[1]) i++;
    return p + i < end && p[i] == ']' ? p[1] | 32 : 0;
}

static const char *part_end(const char *p) {
    while (*p && *p != ';') {
        size_t n = literal(p, p + strlen(p), NULL);
        p += n ? n : 1;
    }
    return p;
}
static int date_part(const char *p, const char *end) {
    while (p < end) {
        if (elapsed(p, end)) return 1;
        size_t n = literal(p, end, NULL);
        if (n) { p += n; continue; }
        if (strchr("ymdhsYMDHS", *p)) return 1;
        if (end - p >= 7 && !strncasecmp(p, "general", 7)) return 0;
        if (*p == 'E' || *p == 'e') p++;
        p++;
    }
    return 0;
}
int format_is_date(const char *code) { return date_part(code, part_end(code)); }

static void write_date(const char *p, const char *end, double n, int from_1904, Out *o) {
    int half = 0, decimals = 0, y, m, d, w, last = 0;
    char t[32];
    for (const char *q = p; q < end;) {
        size_t k = elapsed(q, end) ? 1 : literal(q, end, NULL);
        if (k) { q += k; continue; }
        if (end - q >= 5 && !strncasecmp(q, "AM/PM", 5)) half = 1;
        if (*q == '.' && q[1] == '0') for (decimals = 0; q[1 + decimals] == '0' && decimals < 3;) decimals++;
        q++;
    }
    double unit = 86400 * pow(10, decimals), all = floor(n * unit + 0.5), days = floor(all / unit);
    double left = all - days * unit, whole = floor(left / pow(10, decimals));
    int s = (int)whole, fraction = (int)(left - whole * pow(10, decimals));
    serial_date(days + (from_1904 ? 1462 : 0), &y, &m, &d, &w);
    while (p < end) {
        int e = elapsed(p, end), k = 0;
        if (e) {
            int digits = 0;
            while (*p != ']') p++, digits++;
            p++, digits--;
            double v = floor(all / pow(10, decimals)) / (e == 'h' ? 3600 : e == 'm' ? 60 : 1);
            snprintf(t, sizeof(t), "%0*lld", digits, (long long)floor(v + 1e-9));
            puts_(o, t), last = e;
            continue;
        }
        size_t skip = literal(p, end, o);
        if (skip) { p += skip; continue; }
        if (end - p >= 5 && !strncasecmp(p, "AM/PM", 5)) { puts_(o, s >= 43200 ? "PM" : "AM"), p += 5; continue; }
        if (end - p >= 3 && !strncasecmp(p, "A/P", 3)) { puts_(o, s >= 43200 ? "P" : "A"), p += 3; continue; }
        char c = (char)(*p | 32);
        while (p + k < end && (p[k] | 32) == c) k++;
        t[0] = 0;
        if (c == 'y') snprintf(t, sizeof(t), k > 2 ? "%04d" : "%02d", k > 2 ? y : y % 100);
        else if (c == 'd') {
            if (k > 2) snprintf(t, sizeof(t), "%.*s", k == 3 ? 3 : 20, DAYS[w]);
            else snprintf(t, sizeof(t), "%0*d", k, d);
        } else if (c == 'h') {
            int h = s / 3600;
            if (half) h = h % 12 ? h % 12 : 12;
            snprintf(t, sizeof(t), "%0*d", k > 2 ? 2 : k, h);
        } else if (c == 's') snprintf(t, sizeof(t), "%0*d", k > 2 ? 2 : k, s % 60);
        else if (c == 'm') {
            /* minutes after hours or before seconds, or else months */
            const char *q = p + k;
            while (q < end && !strchr("ymdhsYMDHS", *q)) { size_t x = elapsed(q, end) ? 0 : literal(q, end, NULL); if (!x && *q == '[') { q++; break; } q += x ? x : 1; }
            int minutes = last == 'h' || (q < end && (*q | 32) == 's');
            if (minutes) snprintf(t, sizeof(t), "%0*d", k > 2 ? 2 : k, s / 60 % 60);
            else if (k > 2) snprintf(t, sizeof(t), "%.*s", k == 3 ? 3 : k == 5 ? 1 : 20, MONTHS[m - 1]);
            else snprintf(t, sizeof(t), "%0*d", k, m);
        } else if (*p == '.' && decimals && p + 1 < end && p[1] == '0') {
            snprintf(t, sizeof(t), ".%0*d", decimals, fraction);
            k = 1 + decimals;
        } else {
            put(o, p, 1), p++;
            continue;
        }
        puts_(o, t);
        last = c, p += k;
    }
}

/* n (>= 0) with so many decimals, half up, as its 15 digits say: "1234" and "50" */
static int digits_of(double n, int decimals, char *whole, char *rest, int room) {
    char d[20] = "0";
    int exp = n == 0 ? 1 : number_rounded(n, 15, 0, d), count = n == 0 ? 1 : 15, cut = exp + decimals, k = 0;
    if (cut < 0) count = 0;
    else if (cut < count) { /* round there */
        int up = d[cut] >= '5';
        count = cut;
        for (int i = cut - 1; up && i >= 0; i--) {
            if (d[i] == '9') { d[i] = '0'; continue; }
            d[i]++, up = 0;
        }
        if (up) { memmove(d + 1, d, (size_t)count), d[0] = '1', count++, exp++; }
    }
    for (int i = 0; i < exp && k < room - 1; i++) whole[k++] = i < count ? d[i] : '0';
    whole[k] = 0;
    for (k = 0; k < decimals; k++) { int i = exp + k; rest[k] = i >= 0 && i < count ? d[i] : '0'; }
    rest[k] = 0;
    return (int)strlen(whole);
}

static void write_fraction(const char *p, const char *end, double n, Out *o) {
    /* "# ?/?" or "# ?/8": the nearest one with so many digits below */
    const char *slash = p;
    while (slash < end && *slash != '/') slash++;
    int digits = 0, fixed = 0;
    for (const char *q = slash + 1; q < end && (strchr("?#0", *q) || (*q >= '1' && *q <= '9')); q++) {
        digits++;
        if (*q >= '0' && *q <= '9') fixed = fixed * 10 + *q - '0';
    }
    int with_whole = 0;
    for (const char *q = p; q < slash; q++) if (*q == ' ' && q > p) with_whole = 1;
    double whole = with_whole ? floor(n) : 0, part = n - whole, best = 2;
    int most = digits > 3 ? 999 : digits == 3 ? 999 : digits == 2 ? 99 : 9, top = 0, below = 1;
    for (int b = fixed ? fixed : 1; b <= (fixed ? fixed : most); b++) {
        double a = floor(part * b + 0.5), off = fabs(part - a / b);
        if (off < best - 1e-12) best = off, top = (int)a, below = b;
    }
    if (with_whole && top == below) whole++, top = 0;
    char t[64];
    if (with_whole && (whole || !top)) snprintf(t, sizeof(t), "%.0f%s", whole, top ? " " : ""), puts_(o, t);
    if (top || !with_whole) snprintf(t, sizeof(t), "%d/%d", top, below), puts_(o, t);
}

static void write_number(const char *p, const char *end, double n, Out *o) {
    int whole = 0, zeros = 0, decimals = 0, least = 0, commas = 0, scale = 0, percent = 0, point = 0, exponent = 0, exp_digits = 0, plus = 0, slash = 0;
    const char *last_digit = NULL;
    for (const char *q = p; q < end;) {
        size_t k = literal(q, end, NULL);
        if (k) { q += k; continue; }
        if (*q == '0' || *q == '#' || *q == '?') {
            if (exponent) exp_digits++;
            else if (point) { decimals++; if (*q == '0') least = decimals; }
            else { whole++; if (*q == '0' || zeros) zeros++; }
            last_digit = q;
        } else if (*q == '.' && !exponent) point = 1;
        else if (*q == '%') percent++;
        else if (*q == ',' && last_digit) { if (q + 1 < end && strchr("0#?", q[1]) && !point) commas = 1; }
        else if ((*q == 'E' || *q == 'e') && q + 1 < end && (q[1] == '+' || q[1] == '-')) exponent = 1, plus = q[1] == '+', q++;
        else if (*q == '/') slash = 1;
        q++;
    }
    if (last_digit) for (const char *q = last_digit + 1; q < end && *q == ','; q++) scale++;
    if (!last_digit) { /* only texts */
        for (const char *q = p; q < end;) { size_t k = literal(q, end, o); if (!k) put(o, q, 1), k = 1; q += k; }
        return;
    }
    for (int i = 0; i < percent; i++) n *= 100;
    for (int i = 0; i < scale; i++) n /= 1000;
    if (slash && !exponent) { write_fraction(p, end, n, o); return; }
    int e = 0;
    if (decimals > 30) decimals = 30;
    char w[340], rest[40];
    if (exponent) {
        if (n) {
            char d[20];
            int unit = whole > 0 ? whole : 1, x = number_rounded(n, unit + decimals < 15 ? unit + decimals : 15, 1, d);
            e = x - unit;
            if (unit > 1) e = (int)(floor((double)(x - 1) / unit) * unit);
            n = e >= 0 ? n / pow(10, e) : n * pow(10, -e);
        }
    }
    int count = digits_of(n, decimals, w, rest, sizeof(w)), at = 0, places = count > whole ? count : whole, seen = 0, shown = decimals;
    if (count == 1 && w[0] == '0') count = 0; /* (# shows no 0) */
    if (!count) places = whole;
    while (shown > least && rest[shown - 1] == '0') shown--;
    exponent = point = 0;
    for (const char *q = p; q < end;) {
        size_t k = literal(q, end, o);
        if (k) { q += k; continue; }
        char c = *q++;
        if (c == '0' || c == '#' || c == '?') {
            if (exponent) {
                if (exponent == 1) {
                    char t[16];
                    snprintf(t, sizeof(t), "%0*d", exp_digits, e < 0 ? -e : e);
                    puts_(o, t), exponent = 2;
                }
            } else if (point) {
                if (seen < shown) put(o, &rest[seen], 1);
                else if (c == '?') put(o, " ", 1);
                seen++;
            } else {
                /* the first place takes all that has no place of its own */
                int upto = places - whole + 1 + seen++;
                for (; at < upto; at++) {
                    int from_right = places - at, i = count - from_right;
                    if (i >= 0) put(o, &w[i], 1);
                    else if (whole - (seen - 1) <= zeros) put(o, "0", 1);
                    else if (c == '?') put(o, " ", 1);
                    else continue;
                    if (commas && from_right > 1 && (from_right - 1) % 3 == 0) put(o, ",", 1);
                }
            }
        } else if (c == '.' && !point && !exponent) {
            point = 1, seen = 0;
            if (!whole && count) put(o, w, (size_t)count);
            put(o, ".", 1);
        } else if (c == ',') continue;
        else if ((c == 'E' || c == 'e') && q < end && (*q == '+' || *q == '-')) {
            put(o, &c, 1);
            if (e < 0 || plus) put(o, e < 0 ? "-" : "+", 1);
            exponent = 1, q++;
        } else put(o, &c, 1);
    }
}

static unsigned color_of(const char *p, const char *end) {
    static const struct { const char *name; unsigned c; } NAMES[] = {{"[Red]", 0xD02020}, {"[Blue]", 0x2040D0}, {"[Green]", 0x108030}, {"[Black]", 0}, {"[White]", 0xFFFFFF}, {"[Yellow]", 0xC09000}, {"[Magenta]", 0xC020C0}, {"[Cyan]", 0x10A0B0}};
    for (; p < end && *p == '['; ) {
        for (int i = 0; i < 8; i++) if (!strncasecmp(p, NAMES[i].name, strlen(NAMES[i].name))) return COLOR_SET | NAMES[i].c;
        while (p < end && *p++ != ']') {}
    }
    return 0;
}
/* [>=100] at the start: does it hold? -1: there is none */
static int bracket_holds(const char *p, const char *end, double n) {
    for (; p < end && *p == '['; ) {
        if (p[1] == '<' || p[1] == '>' || p[1] == '=') {
            int less = p[1] == '<', more = p[1] == '>', same = p[1] == '=' || p[2] == '=', other = less && p[2] == '>', used;
            p += 1 + (less || more || p[1] == '=') + ((less || more) && (p[2] == '=' || other));
            double x = number_from_text(p, (int)(end - p), &used);
            return other ? n != x : (less && n < x) || (more && n > x) || (same && n == x);
        }
        while (p < end && *p++ != ']') {}
    }
    return -1;
}

void number_format(const char *code, const CellValue *v, int from_1904, char *out, size_t max, unsigned *color) {
    Out o = {.s = out, .max = max};
    const char *from[4], *to[4];
    int parts = 0;
    out[0] = 0;
    if (color) *color = 0;
    if (v->kind == IS_EMPTY) return;
    if (v->kind == IS_BOOL) { puts_(&o, v->n ? "TRUE" : "FALSE"); return; }
    if (v->kind == IS_ERROR) { puts_(&o, CELL_ERRORS[v->error]); return; }
    for (const char *p = code; parts < 4;) {
        from[parts] = p, to[parts] = p = part_end(p), parts++;
        if (!*p) break;
        p++;
    }
    if (v->kind == IS_TEXT) {
        int k = parts == 4 ? 3 : -1;
        for (int i = 0; k < 0 && i < parts; i++) for (const char *q = from[i]; q < to[i];) { size_t n = literal(q, to[i], NULL); if (!n && *q == '@') { k = i; break; } q += n ? n : 1; }
        if (k < 0) { puts_(&o, v->text); return; }
        if (color) *color = color_of(from[k], to[k]);
        for (const char *q = from[k]; q < to[k];) {
            size_t n = literal(q, to[k], &o);
            if (!n) { if (*q == '@') puts_(&o, v->text); else put(&o, q, 1); n = 1; }
            q += n;
        }
        return;
    }
    double n = v->n;
    int k = 0, minus = n < 0, own = bracket_holds(from[0], to[0], n);
    if (own >= 0) { /* [<1]...;[<10]...;... */
        if (!own) { k = parts > 1 ? 1 : 0; if (parts > 2 && bracket_holds(from[1], to[1], n) == 0) k = 2; }
        n = fabs(n);
    } else if (n < 0 && parts > 1) k = 1, minus = 0, n = -n;
    else if (n == 0 && parts > 2) k = 2;
    else n = fabs(n);
    const char *p = from[k], *end = to[k];
    if (color) *color = color_of(p, end);
    for (const char *q = p; q < end;) { /* "General" with something before or after it */
        size_t skip = literal(q, end, NULL);
        if (skip) { q += skip; continue; }
        if ((end - q >= 7 && !strncasecmp(q, "general", 7)) || *q == '@') {
            char t[48];
            if (minus) put(&o, "-", 1);
            for (const char *r = p; r < q;) { size_t x = literal(r, q, &o); if (!x) put(&o, r, 1), x = 1; r += x; }
            number_general(n, 10, t), puts_(&o, t);
            for (const char *r = q + (*q == '@' ? 1 : 7); r < end;) { size_t x = literal(r, end, &o); if (!x) put(&o, r, 1), x = 1; r += x; }
            return;
        }
        q++;
    }
    if (p == end) return; /* (an empty part: nothing to see) */
    if (date_part(p, end)) {
        if (v->n < 0 || v->n >= 2958466) { puts_(&o, "########"); return; }
        write_date(p, end, v->n, from_1904, &o);
        return;
    }
    if (minus) {
        /* no "-0.00" */
        char t[400], *q = t;
        Out test = {.s = t, .max = sizeof(t)};
        t[0] = 0;
        write_number(p, end, n, &test);
        while (*q && !(*q >= '1' && *q <= '9')) q++;
        if (*q) put(&o, "-", 1);
    }
    write_number(p, end, n, &o);
}

/* ---------------------------------------------------------------- reading what a person wrote */

static int figures(const char **p, int most, int *value) {
    int n = 0;
    for (*value = 0; **p >= '0' && **p <= '9'; (*p)++) if (++n > most) return 0; else *value = *value * 10 + **p - '0';
    return n;
}
static int read_time(const char *s, double *n, const char **format) {
    int h, m, x = 0, seconds = 0;
    double part = 0;
    if (!figures(&s, 4, &h) || *s++ != ':' || figures(&s, 2, &m) < 1 || m > 59) return 0;
    if (*s == ':') {
        s++, seconds = 1;
        if (!figures(&s, 2, &x) || x > 59) return 0;
        if (*s == '.') { int used; part = number_from_text(s, (int)strlen(s), &used); if (!used) return 0; s += used; }
    }
    while (*s == ' ') s++;
    int half = !strncasecmp(s, "am", 3) ? 1 : !strncasecmp(s, "pm", 3) ? 2 : 0;
    if (half) {
        if (h < 1 || h > 12) return 0;
        h = h % 12 + (half == 2 ? 12 : 0), s += 2;
    }
    if (*s) return 0;
    *n = (h * 3600.0 + m * 60 + x + part) / 86400;
    *format = half ? (seconds ? "h:mm:ss AM/PM" : "h:mm AM/PM") : h > 23 ? "[h]:mm:ss" : seconds ? "h:mm:ss" : "h:mm";
    return 1;
}
static int month_read(const char **p) {
    for (int i = 0; i < 12; i++) {
        size_t n = strlen(MONTHS[i]);
        if (!strncasecmp(*p, MONTHS[i], n)) { *p += n; return i + 1; }
        if (!strncasecmp(*p, MONTHS[i], 3) && !((*p)[3] >= 'a' && (*p)[3] <= 'z')) { *p += 3; if (**p == '.') (*p)++; return i + 1; }
    }
    return 0;
}
static int read_date(const char *s, double *n, const char **format) {
    int y = -1, m = 0, d = 0, a, b, c, k;
    const char *f = "yyyy-mm-dd";
    if (*s >= '0' && *s <= '9') {
        k = figures(&s, 4, &a);
        if (!k) return 0;
        char between = *s;
        if (between == ' ' || (between == '-' && (s[1] | 32) >= 'a')) { /* 27 December 2026 */
            s++;
            if (!(m = month_read(&s))) return 0;
            while (*s == ' ' || *s == '-') s++;
            d = a;
            if (*s && figures(&s, 4, &y) < 2) return 0;
            f = "d mmm yyyy";
        } else if (between == '-' || between == '/' || between == '.') {
            s++;
            if (!figures(&s, 2, &b)) return 0;
            if (*s != between) return 0;
            s++;
            if (k == 4) {
                if (!figures(&s, 2, &c)) return 0;
                y = a, m = b, d = c;
            } else {
                int kk = figures(&s, 4, &c);
                if (kk != 2 && kk != 4) return 0;
                y = kk == 2 ? c + (c < 30 ? 2000 : 1900) : c;
                if (between == '/' && a <= 12) m = a, d = b, f = "m/d/yyyy";
                else d = a, m = b, f = between == '/' ? "dd/mm/yyyy" : between == '.' ? "dd.mm.yyyy" : f;
            }
        } else return 0;
    } else if ((m = month_read(&s)) > 0) { /* December 27, 2026 */
        while (*s == ' ') s++;
        if (!figures(&s, 2, &d)) return 0;
        while (*s == ',' || *s == ' ') s++;
        if (figures(&s, 4, &y) != 4) return 0;
        f = "mmm d, yyyy";
    } else return 0;
    if (y < 0) serial_date(25569 + (double)local_time() / 86400, &y, NULL, NULL, NULL);
    if (y < 100) y += y < 30 ? 2000 : 1900;
    if (y < 1900 || y > 9999 || m < 1 || m > 12 || d < 1 || d > days_in_month(y, m)) return 0;
    *n = date_serial(y, m, d), *format = f;
    if (*s == ' ' || *s == 'T') {
        double t;
        const char *tf;
        if (!read_time(s + 1, &t, &tf) || t >= 1) return 0;
        *n += t, *format = "yyyy-mm-dd h:mm";
        return 1;
    }
    return !*s;
}

int number_read(const char *text, double *n, const char **format) {
    char t[80];
    size_t len = strlen(text);
    *format = NULL;
    while (*text == ' ') text++, len--;
    while (len && text[len - 1] == ' ') len--;
    if (!len || len >= sizeof(t) || !((*text >= '0' && *text <= '9') || strchr("+-.($", *text) || (*text & 0x80) || (*text | 32) >= 'a')) return 0;
    memcpy(t, text, len), t[len] = 0;
    if (read_date(t, n, format) || read_time(t, n, format)) return 1;
    /* a number, perhaps with a sign, a currency, commas, % */
    char d[80];
    const char *p = t, *money = NULL;
    int k = 0, minus = 0, group = 0, commas = 0, digits = 0, point = 0, used, places = 0;
    static const struct { const char *sign, *f0, *f2; } MONEY[] = {{"$", "$#,##0", "$#,##0.00"}, {"\xE2\x82\xAC", "#,##0 \xE2\x82\xAC", "#,##0.00 \xE2\x82\xAC"}, {"\xC2\xA3", "\xC2\xA3#,##0", "\xC2\xA3#,##0.00"}, {"\xC2\xA5", "\xC2\xA5#,##0", "\xC2\xA5#,##0.00"}};
    int which = -1;
    for (int round = 0; round < 3; round++) {
        if (*p == '-' && !minus) p++, minus = 1;
        else if (*p == '+' && !minus && !round) p++;
        for (int i = 0; i < 4 && which < 0; i++) if (!strncmp(p, MONEY[i].sign, strlen(MONEY[i].sign))) which = i, p += strlen(MONEY[i].sign);
        while (*p == ' ' && which >= 0) p++;
    }
    for (; *p; p++) {
        if (*p >= '0' && *p <= '9') { digits++, group++; if (point) places++; d[k++] = *p; }
        else if (*p == ',' && digits && !point) { if (commas ? group != 3 : group > 3) return 0; commas = 1, group = 0; }
        else if (*p == '.' && !point) { if (commas && group != 3) return 0; point = 1, d[k++] = '.'; }
        else break;
    }
    if (!digits || (commas && !point && group != 3)) return 0;
    if ((*p | 32) == 'e' && !commas) {
        const char *q = p + 1;
        if (*q == '+' || *q == '-') q++;
        if (*q < '0' || *q > '9') return 0;
        d[k++] = 'e';
        for (p++; *p && k < 78 && (*p == '+' || *p == '-' || (*p >= '0' && *p <= '9')); p++) d[k++] = *p;
        *format = "0.00E+00";
    }
    d[k] = 0;
    while (*p == ' ') p++;
    int percent = *p == '%' ? (p++, 1) : 0;
    for (int i = 0; i < 4 && which < 0; i++) if (!strncmp(p, MONEY[i].sign, strlen(MONEY[i].sign))) which = i, p += strlen(MONEY[i].sign);
    (void)money;
    if (*p || (percent && which >= 0)) return 0;
    *n = number_from_text(d, k, &used);
    if (used != k || isinf(*n)) return 0;
    if (percent) { /* (5.5% is 0.055 to the last bit) */
        char e[90];
        if (strchr(d, 'e')) *n /= 100;
        else snprintf(e, sizeof(e), "%se-2", d), *n = number_from_text(e, (int)strlen(e), &used);
        *format = places ? "0.00%" : "0%";
    } else if (which >= 0) *format = places ? MONEY[which].f2 : MONEY[which].f0;
    else if (commas) *format = places ? "#,##0.00" : "#,##0";
    if (minus) *n = -*n;
    return 1;
}
