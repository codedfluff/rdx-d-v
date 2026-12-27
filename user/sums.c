/* sums.c - see sums.h. A sum is read once into steps for a small stack
   machine, so that a graph can work it out a thousand times. */
#include "libc/math.h"
#include "sums.h"

#define STEPS 200
#define DEEP 60

typedef unsigned char u8;
enum { NUMBER, X, ANS, MEMORY, ADD, SUB, MUL, DIV, MOD, POWER, NEGATE, FACTORIAL, PERCENT, PERCENT_MORE, PERCENT_LESS, CALL };
enum { SIN, COS, TAN, ASIN, ACOS, ATAN, SINH, COSH, TANH, SQRT, CBRT, LN, LOG, LOG2, EXP, ABS, FLOOR, CEIL, ROUND, SIGN, MIN, MAX, GCD, ROOT, CHOOSE };

struct Sum {
    int count, uses_x;
    struct { u8 what, which; double number; } step[STEPS];
};

static const struct { const char *name; u8 which, takes; } FUNCTIONS[] = {
    {"sin", SIN, 1}, {"cos", COS, 1}, {"tan", TAN, 1}, {"asin", ASIN, 1}, {"acos", ACOS, 1}, {"atan", ATAN, 1}, {"arcsin", ASIN, 1}, {"arccos", ACOS, 1}, {"arctan", ATAN, 1},
    {"sinh", SINH, 1}, {"cosh", COSH, 1}, {"tanh", TANH, 1}, {"sqrt", SQRT, 1}, {"cbrt", CBRT, 1}, {"ln", LN, 1}, {"log", LOG, 1}, {"lg", LOG, 1}, {"log2", LOG2, 1}, {"exp", EXP, 1},
    {"abs", ABS, 1}, {"floor", FLOOR, 1}, {"ceil", CEIL, 1}, {"round", ROUND, 1}, {"sign", SIGN, 1}, {"min", MIN, 2}, {"max", MAX, 2}, {"gcd", GCD, 2}, {"root", ROOT, 2}, {"choose", CHOOSE, 2}};
#define FUNCTION_COUNT (int)(sizeof(FUNCTIONS) / sizeof(FUNCTIONS[0]))

/* ---------------------------------------------------------------- reading */

typedef struct {
    const char *start, *p, *why;
    Sum *s;
    int depth, height, percent; /* percent: what was read last is "10%" and nothing else */
} Reader;

static void wrong(Reader *r, const char *why) {
    if (!r->why) r->why = why;
}

static void step(Reader *r, int what, int which, double number) {
    if (r->s->count == STEPS) {
        wrong(r, "This is too long");
        return;
    }
    r->height += what <= MEMORY ? 1 : (what >= ADD && what <= POWER) || what == PERCENT_MORE || what == PERCENT_LESS ? -1 : 0;
    if (what == CALL && which >= MIN) r->height--;
    if (r->height > DEEP) wrong(r, "This is too deep");
    r->s->step[r->s->count].what = (u8)what, r->s->step[r->s->count].which = (u8)which, r->s->step[r->s->count++].number = number;
}

static int take(Reader *r, const char *sign) { /* the sign, if it is next */
    while (*r->p == ' ') r->p++;
    size_t n = strlen(sign);
    if (strncmp(r->p, sign, n)) return 0;
    r->p += n;
    return 1;
}

static int letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int figure(char c) { return c >= '0' && c <= '9'; }

static int name_next(Reader *r, char *out, int max) { /* a name, without taking it: its length */
    while (*r->p == ' ') r->p++;
    int n = 0;
    while ((letter(r->p[n]) || (n && figure(r->p[n]) && !strncasecmp(r->p, "log", 3))) && n < max - 1) out[n] = (char)tolower((u8)r->p[n]), n++;
    out[n] = 0;
    return n;
}

static double tens(double v, int by) { /* v * 10^by, rounded as seldom as possible */
    static const double TEN[] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    while (by) {
        int now = by > 22 ? 22 : by < -22 ? -22 : by;
        v = now > 0 ? v * TEN[now] : v / TEN[-now];
        by -= now;
    }
    return v;
}

static double read_number(const char **at) {
    const char *p = *at;
    u64 whole = 0;
    int places = 0, point = 0;
    for (; figure(*p) || (*p == '.' && !point); p++) {
        if (*p == '.') point = 1;
        else if (whole < 100000000000000000ull) whole = whole * 10 + (u64)(*p - '0'), places -= point;
        else places += !point; /* (more figures than count) */
    }
    if ((*p == 'e' || *p == 'E') && (figure(p[1]) || ((p[1] == '-' || p[1] == '+') && figure(p[2])))) {
        int minus = p[1] == '-', e = 0;
        for (p += 1 + (p[1] == '-' || p[1] == '+'); figure(*p); p++) if (e < 9999) e = e * 10 + (*p - '0');
        places += minus ? -e : e;
    }
    *at = p;
    double v = (double)whole;
    if (!whole) return 0;
    if (places > 400) return INFINITY;
    return tens(v, places);
}

static void read_sum(Reader *r);
static void read_signed(Reader *r);

static void read_basic(Reader *r) {
    char name[16];
    if (++r->depth > DEEP) wrong(r, "This is too deep");
    if (r->why) {
        r->depth--;
        return;
    }
    if (take(r, "(")) {
        read_sum(r);
        if (!take(r, ")") && *r->p) wrong(r, "A ) is missing"); /* (at the end it may be left out) */
    } else if (figure(*r->p) || (*r->p == '.' && figure(r->p[1]))) {
        double v = read_number(&r->p);
        step(r, NUMBER, 0, v);
    } else if (take(r, "\xCF\x80")) step(r, NUMBER, 0, M_PI);
    else if (take(r, "\xE2\x88\x9A")) read_basic(r), step(r, CALL, SQRT, 0);
    else if (name_next(r, name, sizeof(name))) {
        int f = -1, n = (int)strlen(name);
        for (int i = 0; i < FUNCTION_COUNT; i++) if (!strcmp(FUNCTIONS[i].name, name)) f = i;
        if (f >= 0) {
            r->p += n;
            if (take(r, "(")) {
                read_sum(r);
                if (FUNCTIONS[f].takes == 2) {
                    if (!take(r, ",") && !take(r, ";")) wrong(r, "This needs two numbers, with a comma between them");
                    else read_sum(r);
                }
                if (!take(r, ")") && *r->p) wrong(r, "A ) is missing");
            } else if (FUNCTIONS[f].takes == 2) wrong(r, "This needs two numbers in brackets");
            else read_signed(r); /* (sin 30, sqrt 2) */
            step(r, CALL, FUNCTIONS[f].which, 0);
        } else if (!strcmp(name, "pi")) r->p += 2, step(r, NUMBER, 0, M_PI);
        else if (!strcmp(name, "e")) r->p += 1, step(r, NUMBER, 0, M_E);
        else if (!strcmp(name, "ans")) r->p += 3, step(r, ANS, 0, 0);
        else if (!strcmp(name, "m")) r->p += 1, step(r, MEMORY, 0, 0);
        else if (name[0] == 'x') r->p += 1, step(r, X, 0, 0), r->s->uses_x = 1;
        else wrong(r, "There is no such name");
    } else wrong(r, *r->p ? "A number is missing here" : "Something is missing at the end");
    /* What may stand behind it. */
    r->percent = 0;
    for (;;) {
        if (take(r, "!")) step(r, FACTORIAL, 0, 0);
        else if (take(r, "\xC2\xB2")) step(r, NUMBER, 0, 2), step(r, POWER, 0, 0);
        else if (take(r, "\xC2\xB3")) step(r, NUMBER, 0, 3), step(r, POWER, 0, 0);
        else if (take(r, "%")) { /* (behind something that ends here: else it is the rest of a division) */
            while (*r->p == ' ') r->p++;
            if (figure(*r->p) || *r->p == '(' || (letter(*r->p) && strncasecmp(r->p, "of ", 3) && strncasecmp(r->p, "mod", 3))) {
                r->p--;
                while (*r->p != '%') r->p--;
                break;
            }
            step(r, PERCENT, 0, 0);
            r->percent = 1;
        } else break;
    }
    r->depth--;
}

static void read_power(Reader *r) { /* 2^3^2 is 2^9, -2^2 is -4 */
    read_basic(r);
    if (take(r, "^") || take(r, "**")) {
        read_signed(r);
        step(r, POWER, 0, 0);
        r->percent = 0;
    }
}

static void read_signed(Reader *r) {
    int minus = 0;
    for (;;) {
        if (take(r, "-") || take(r, "\xE2\x88\x92")) minus ^= 1;
        else if (!take(r, "+")) break;
    }
    if (++r->depth > DEEP) wrong(r, "This is too deep");
    else read_power(r);
    r->depth--;
    if (minus) step(r, NEGATE, 0, 0);
}

static void read_product(Reader *r) {
    char name[16];
    read_signed(r);
    int percent = r->percent;
    while (!r->why) {
        int what;
        if (take(r, "**")) {
            r->p -= 2;
            break;
        }
        if (take(r, "*") || take(r, "\xC3\x97") || take(r, "\xC2\xB7")) what = MUL;
        else if (take(r, "/") || take(r, "\xC3\xB7") || take(r, ":")) what = DIV;
        else if (take(r, "%")) what = MOD;
        else if (name_next(r, name, sizeof(name)) && !strcmp(name, "mod")) r->p += 3, what = MOD;
        else if (!strcmp(name, "of")) r->p += 2, what = MUL; /* (10% of 50) */
        else if (name[0] || *r->p == '(' || !strncmp(r->p, "\xCF\x80", 2) || !strncmp(r->p, "\xE2\x88\x9A", 3)) { /* 2pi, 3(4+5) */
            read_power(r);
            step(r, MUL, 0, 0);
            percent = 0;
            continue;
        } else break;
        read_signed(r);
        step(r, what, 0, 0);
        percent = 0;
    }
    r->percent = percent;
}

static void read_sum(Reader *r) {
    if (++r->depth > DEEP) wrong(r, "This is too deep");
    else read_product(r);
    while (!r->why) {
        int minus = take(r, "-") || take(r, "\xE2\x88\x92");
        if (!minus && !take(r, "+")) break;
        read_product(r);
        if (r->percent) { /* 200 + 10% is 220 */
            r->s->count--; /* (the step PERCENT) */
            step(r, minus ? PERCENT_LESS : PERCENT_MORE, 0, 0);
        } else step(r, minus ? SUB : ADD, 0, 0);
    }
    r->percent = 0;
    r->depth--;
}

Sum *sum_read(const char *text, const char **why, int *at) {
    Reader r = {text, text, NULL, calloc(1, sizeof(Sum)), 0, 0, 0};
    if (!r.s) {
        if (why) *why = "There is not enough memory";
        return NULL;
    }
    read_sum(&r);
    while (*r.p == ' ') r.p++;
    if (!r.why && *r.p) wrong(&r, *r.p == ')' ? "There is a ) too many" : "This does not belong here");
    if (at) *at = (int)(r.p - text);
    if (why) *why = r.why;
    if (!r.why) return r.s;
    free(r.s);
    return NULL;
}

void sum_free(Sum *s) { free(s); }
int sum_uses_x(const Sum *s) { return s->uses_x; }

/* ---------------------------------------------------------------- working it out */

/* What is only the rounding's fault is nothing: 0.1 + 0.2 - 0.3, sin(pi). */
static double clean(double v, double of) { return fabs(v) < fabs(of) * 9e-16 ? 0 : v; }

static double turned(int which, double a, int degrees) {
    if (degrees) {
        a = fmod(a, 360);
        if (which != TAN && fmod(a, 90) == 0) { /* exactly */
            int q = ((int)(a / 90) + 4) & 3;
            return which == SIN ? (q == 1) - (q == 3) : (q == 0) - (q == 2);
        }
        a *= M_PI / 180;
    }
    if (fabs(a) > 1e15) return NAN; /* (there the numbers are further apart than a turn is long) */
    double s = clean(sin(a), fabs(a) > 1 ? a : 1), c = clean(cos(a), fabs(a) > 1 ? a : 1);
    return which == SIN ? s : which == COS ? c : c == 0 ? NAN : s / c;
}

static double whole_power(double a, double b) { /* small whole powers exactly */
    int n = (int)(b < 0 ? -b : b);
    double v = 1;
    for (double q = a; n; n >>= 1, q *= q) if (n & 1) v *= q;
    return b < 0 ? 1 / v : v;
}

static double power(double a, double b) {
    if (b == floor(b) && fabs(b) <= 1024) return a == 0 && b < 0 ? NAN : whole_power(a, b);
    if (a == 0) return b > 0 ? 0 : NAN;
    if (a < 0) { /* the third root of -8 is -2 */
        double n = 1 / b;
        if (fabs(n - round(n)) < 1e-9 && fmod(fabs(round(n)), 2) == 1) return -pow(-a, b);
        return NAN;
    }
    double v = pow(a, b);
    if (v > 0 && v < 1e15 && fabs(v - round(v)) < v * 1e-14) v = round(v); /* 8^(1/3) */
    return v;
}

static double factorial(double a) {
    if (a < 0 || a != floor(a)) return NAN;
    if (a > 170) return INFINITY;
    double v = 1;
    for (int i = 2; i <= (int)a; i++) v *= i;
    return v;
}

static double call(int which, double a, double b, int degrees) {
    double turn = degrees ? 180 / M_PI : 1, v;
    switch (which) {
    case SIN: case COS: case TAN: return turned(which, a, degrees);
    case ASIN: return a < -1 || a > 1 ? NAN : asin(a) * turn;
    case ACOS: return a < -1 || a > 1 ? NAN : acos(a) * turn;
    case ATAN: return atan(a) * turn;
    case SINH: return fabs(a) < 1e-5 ? a : (exp(a) - exp(-a)) / 2;
    case COSH: return (exp(a) + exp(-a)) / 2;
    case TANH: return a > 20 ? 1 : a < -20 ? -1 : fabs(a) < 1e-5 ? a : (exp(a) - exp(-a)) / (exp(a) + exp(-a));
    case SQRT: return a < 0 ? NAN : sqrt(a);
    case CBRT: return a < 0 ? -power(-a, 1.0 / 3) : power(a, 1.0 / 3);
    case LN: return a <= 0 ? NAN : log(a);
    case LOG: case LOG2:
        if (a <= 0) return NAN;
        v = which == LOG ? log10(a) : log2(a);
        return fabs(v - round(v)) < 1e-14 * (1 + fabs(v)) ? round(v) : v;
    case EXP: return exp(a);
    case ABS: return fabs(a);
    case FLOOR: return floor(a);
    case CEIL: return ceil(a);
    case ROUND: return a < 0 ? -floor(-a + 0.5) : floor(a + 0.5);
    case SIGN: return (a > 0) - (a < 0);
    case MIN: return a < b ? a : b;
    case MAX: return a > b ? a : b;
    case GCD:
        a = fabs(a), b = fabs(b);
        if (a != floor(a) || b != floor(b) || a > 9e15 || b > 9e15) return NAN;
        while (b > 0) v = fmod(a, b), a = b, b = v;
        return a;
    case ROOT: return b == 0 ? NAN : power(a, 1 / b);
    case CHOOSE:
        if (a != floor(a) || b != floor(b) || a < 0) return NAN;
        if (b < 0 || b > a) return 0;
        if (b > a - b) b = a - b;
        if (b > 1e6) return INFINITY;
        v = 1;
        for (double i = 1; i <= b; i++) v = v * (a - b + i) / i;
        return v < 9e15 ? round(v) : v;
    }
    return NAN;
}

double sum_value(const Sum *s, const SumWith *with) {
    double stack[DEEP + 4];
    int n = 0;
    for (int i = 0; i < s->count; i++) {
        int what = s->step[i].what, two = (what >= ADD && what <= POWER) || what == PERCENT_MORE || what == PERCENT_LESS || (what == CALL && s->step[i].which >= MIN);
        double b = two ? stack[--n] : 0, a = what > MEMORY ? stack[n - 1] : 0, v = NAN;
        switch (what) {
        case NUMBER: v = s->step[i].number; break;
        case X: v = with->x; break;
        case ANS: v = with->ans; break;
        case MEMORY: v = with->memory; break;
        case ADD: v = clean(a + b, a); break;
        case SUB: v = clean(a - b, a); break;
        case MUL: v = a * b; break;
        case DIV: v = b == 0 ? NAN : a / b; break;
        case MOD: v = b == 0 ? NAN : fmod(a, b); break;
        case POWER: v = power(a, b); break;
        case NEGATE: v = -a; break;
        case FACTORIAL: v = factorial(a); break;
        case PERCENT: v = a / 100; break;
        case PERCENT_MORE: v = a + a * b / 100; break;
        case PERCENT_LESS: v = a - a * b / 100; break;
        case CALL: v = call(s->step[i].which, a, b, with->degrees); break;
        }
        if (what <= MEMORY) stack[n++] = v;
        else stack[n - 1] = v;
    }
    return n == 1 ? stack[0] : NAN;
}

/* ---------------------------------------------------------------- numbers as text */

void sum_number(double v, char *out, size_t max, int digits) {
    char d[24];
    const char *sign = v < 0 ? "-" : "";
    if (v != v) {
        snprintf(out, max, "undefined");
        return;
    }
    if (v < 0) v = -v;
    if (isinf(v)) {
        snprintf(out, max, "%stoo big", sign);
        return;
    }
    if (v == 0 || (v < 1e15 && v == floor(v))) {
        snprintf(out, max, "%s%lld", v == 0 ? "" : sign, (long long)v);
        return;
    }
    int e = 0;
    for (double q = v; q >= 10; e++) q /= 10;
    for (double q = v; q < 1 && e > -330; e--) q *= 10;
    i64 most = 1, m;
    for (int i = 0; i < digits; i++) most *= 10;
    m = (i64)(tens(v, digits - 1 - e) + 0.5);
    if (m >= most) m = (i64)(tens(v, digits - 2 - e) + 0.5), e++;
    else if (m < most / 10) e--, m = (i64)(tens(v, digits - 1 - e) + 0.5);
    snprintf(d, sizeof(d), "%lld", (long long)m);
    int n = (int)strlen(d);
    while (n > 1 && d[n - 1] == '0') d[--n] = 0;
    if (e >= 15 || e < -6) snprintf(out, max, "%s%c%s%se%d", sign, d[0], n > 1 ? "." : "", d + 1, e);
    else if (e < 0) snprintf(out, max, "%s0.%.*s%s", sign, -e - 1, "00000000", d);
    else if (n <= e + 1) snprintf(out, max, "%s%s%.*s", sign, d, e + 1 - n, "0000000000000000");
    else snprintf(out, max, "%s%.*s.%s", sign, e + 1, d, d + e + 1);
}

int sum_question(const char *text, char *out, size_t max) {
    char copy[200];
    int n = 0, signs = 0;
    for (const char *p = text; *p; p++) { /* "3 x 4" */
        if (n > 190) return 0;
        int times = (*p == 'x' || *p == 'X') && n && (figure(p[1]) || (p[1] == ' ' && figure(p[2]))) && (figure(p[-1]) || p[-1] == ' ' || p[-1] == ')');
        copy[n++] = times ? '*' : *p;
        signs += (n > 1 && strchr("+-*/^!%(", copy[n - 1])) || (letter(*p) && !times) || (u8)*p >= 0x80;
    }
    copy[n] = 0;
    if (!signs) return 0; /* (a number alone asks nothing) */
    int named = 0; /* "e", "pi" alone may be the beginning of a word */
    for (int i = 0; i < n; i++) named += figure(copy[i]);
    if (!named) return 0;
    Sum *s = sum_read(copy, NULL, NULL);
    if (!s) return 0;
    SumWith with = {0, 0, 0, 1};
    double v = sum_value(s, &with);
    int bad = sum_uses_x(s) || v != v || isinf(v);
    sum_free(s);
    if (!bad) sum_number(v, out, max, 12);
    return !bad;
}

/* ---------------------------------------------------------------- whole numbers, for programmers */

typedef struct {
    const char *p, *why;
    int base, bits, depth;
} Whole;

static i64 cut(const Whole *w, u64 v) { /* to so many bits, with the sign */
    return w->bits == 64 ? (i64)v : (i64)(v << (64 - w->bits)) >> (64 - w->bits);
}

static int word_is(Whole *w, const char *word) { /* taken, if it is next */
    size_t n = strlen(word);
    while (*w->p == ' ') w->p++;
    if (strncasecmp(w->p, word, n)) return 0;
    if (letter(word[0]) && (letter(w->p[n]) || figure(w->p[n]))) return 0;
    if (!letter(word[0]) && n == 1 && (word[0] == '<' || word[0] == '>')) return 0;
    w->p += n;
    return 1;
}

static i64 whole_or(Whole *w);

static i64 whole_basic(Whole *w) {
    i64 v = 0;
    if (++w->depth > 200) w->why = "This is too deep";
    if (w->why) {
        w->depth--;
        return 0;
    }
    if (word_is(w, "-")) v = cut(w, 0 - (u64)whole_basic(w));
    else if (word_is(w, "+")) v = whole_basic(w);
    else if (word_is(w, "~") || word_is(w, "not")) v = cut(w, ~(u64)whole_basic(w));
    else if (word_is(w, "(")) {
        v = whole_or(w);
        if (!word_is(w, ")") && *w->p && !w->why) w->why = "A ) is missing";
    } else {
        int base = w->base, n = 0;
        u64 u = 0;
        if (w->p[0] == '0' && w->p[1] && strchr("xXoO", w->p[1])) base = w->p[1] == 'x' || w->p[1] == 'X' ? 16 : 8, w->p += 2;
        else if (w->p[0] == '0' && (w->p[1] == 'b' || w->p[1] == 'B') && w->base != 16) base = 2, w->p += 2;
        for (;; w->p++, n++) {
            char c = (char)tolower((u8)*w->p);
            if (c == '_' || c == '\'') continue;
            int d = figure(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
            if (d >= base) {
                if (d < 16 && !w->why) w->why = "This figure is not in that base";
                break;
            }
            if (u > (~0ull - (u64)d) / (u64)base && !w->why) w->why = "This number has more than 64 bits";
            u = u * (u64)base + (u64)d;
        }
        if (!n && !w->why) w->why = *w->p ? "A number is missing here" : "Something is missing at the end";
        v = cut(w, u);
    }
    w->depth--;
    return v;
}

static i64 whole_product(Whole *w) {
    i64 v = whole_basic(w);
    for (;;) {
        int times = word_is(w, "*") || word_is(w, "\xC3\x97"), by = !times && (word_is(w, "/") || word_is(w, "\xC3\xB7"));
        if (!times && !by && !word_is(w, "%") && !word_is(w, "mod")) return v;
        i64 b = whole_basic(w);
        if (times) v = cut(w, (u64)v * (u64)b);
        else if (!b) {
            if (!w->why) w->why = "Nothing can be divided by 0";
        } else if (b == -1) v = by ? cut(w, 0 - (u64)v) : 0;
        else v = by ? v / b : v % b;
    }
}

static i64 whole_plus(Whole *w) {
    i64 v = whole_product(w);
    for (;;) {
        if (word_is(w, "+")) v = cut(w, (u64)v + (u64)whole_product(w));
        else if (word_is(w, "-") || word_is(w, "\xE2\x88\x92")) v = cut(w, (u64)v - (u64)whole_product(w));
        else return v;
    }
}

static i64 whole_shift(Whole *w) {
    i64 v = whole_plus(w);
    for (;;) {
        int left = word_is(w, "<<") || word_is(w, "shl");
        if (!left && !word_is(w, ">>") && !word_is(w, "shr")) return v;
        i64 by = whole_plus(w);
        if (by < 0 || by >= w->bits) v = !left && v < 0 ? -1 : 0;
        else v = left ? cut(w, (u64)v << by) : v >> by;
    }
}

static i64 whole_and(Whole *w) {
    i64 v = whole_shift(w);
    while (word_is(w, "&") || word_is(w, "and")) v &= whole_shift(w);
    return v;
}

static i64 whole_xor(Whole *w) {
    i64 v = whole_and(w);
    while (word_is(w, "^") || word_is(w, "xor")) v ^= whole_and(w);
    return v;
}

static i64 whole_or(Whole *w) {
    i64 v = whole_xor(w);
    while (word_is(w, "|") || word_is(w, "or")) v |= whole_xor(w);
    return v;
}

int sum_whole(const char *text, int base, int bits, i64 *out, const char **why) {
    Whole w = {text, NULL, base, bits, 0};
    i64 v = whole_or(&w);
    while (*w.p == ' ') w.p++;
    if (!w.why && *w.p) w.why = "This does not belong here";
    if (why) *why = w.why;
    if (w.why) return -1;
    *out = v;
    return 0;
}

void sum_in_base(i64 v, int base, int bits, char *out) {
    char back[70];
    int n = 0;
    u64 u = base == 10 && v < 0 ? 0 - (u64)v : bits == 64 ? (u64)v : (u64)v & ((1ull << bits) - 1);
    if (base == 10 && v < 0) *out++ = '-';
    do back[n++] = "0123456789ABCDEF"[u % (u64)base];
    while (u /= (u64)base);
    while (n) *out++ = back[--n];
    *out = 0;
}

/* ---------------------------------------------------------------- units */

const char *const UNIT_KINDS[UNIT_KIND_COUNT] = {"Length", "Weight", "Volume", "Time", "Data", "Speed", "Area", "Temperature", "Pressure", "Energy", "Power", "Angle"};
enum { LENGTH, WEIGHT, VOLUME, TIME, DATA, SPEED, AREA, TEMPERATURE, PRESSURE, ENERGY, POWERS, ANGLE };

const Unit UNITS[] = {
    {LENGTH, "m metres metre meter meters", 1}, {LENGTH, "km kilometres kilometre kilometer kilometers", 1000}, {LENGTH, "cm centimetres centimetre centimeter centimeters", 0.01},
    {LENGTH, "mm millimetres millimetre millimeter millimeters", 0.001}, {LENGTH, "\xC2\xB5m micrometres um micron microns", 1e-6}, {LENGTH, "nm nanometres", 1e-9},
    {LENGTH, "miles miles mile mi", 1609.344}, {LENGTH, "yards yards yard yd", 0.9144}, {LENGTH, "feet feet foot ft", 0.3048},
    {LENGTH, "inches inches inch in", 0.0254}, {LENGTH, "nmi nautical_miles", 1852}, {LENGTH, "ly light_years lightyear lightyears", 9460730472580800.0}, {LENGTH, "au astronomical_units", 149597870700.0},
    {WEIGHT, "kg kilograms kilo kilos kilogram", 1}, {WEIGHT, "g grams gram", 0.001}, {WEIGHT, "mg milligrams milligram", 0.000001}, {WEIGHT, "t tonnes tonne ton tons", 1000},
    {WEIGHT, "lb pounds lbs pound", 0.45359237}, {WEIGHT, "oz ounces ounce", 0.028349523125}, {WEIGHT, "st stone", 6.35029318}, {WEIGHT, "ct carats carat", 0.0002},
    {VOLUME, "l litres litre liter liters", 1}, {VOLUME, "ml millilitres millilitre milliliter milliliters", 0.001}, {VOLUME, "m3 cubic_metres", 1000}, {VOLUME, "cups US_cups cup", 0.2365882365},
    {VOLUME, "gal US_gallons gallon gallons", 3.785411784}, {VOLUME, "pints US_pints pint pt", 0.473176473}, {VOLUME, "floz US_fluid_ounces", 0.0295735295625},
    {VOLUME, "tbsp tablespoons tablespoon", 0.01478676478125}, {VOLUME, "tsp teaspoons teaspoon", 0.00492892159375}, {VOLUME, "ft3 cubic_feet", 28.316846592},
    {TIME, "s seconds sec second", 1}, {TIME, "ms milliseconds millisecond", 0.001}, {TIME, "minutes minutes minute min mins", 60}, {TIME, "hours hours hour h hr hrs", 3600}, {TIME, "days days day d", 86400},
    {TIME, "weeks weeks week", 604800}, {TIME, "years years year", 31557600},
    {DATA, "bytes bytes byte b", 1}, {DATA, "bits bits bit", 0.125}, {DATA, "kB kilobytes kb", 1000}, {DATA, "MB megabytes mb", 1e6}, {DATA, "GB gigabytes gb", 1e9}, {DATA, "TB terabytes tb", 1e12},
    {DATA, "KiB kibibytes kib", 1024}, {DATA, "MiB mebibytes mib", 1048576}, {DATA, "GiB gibibytes gib", 1073741824.0}, {DATA, "TiB tebibytes tib", 1099511627776.0},
    {SPEED, "m/s metres_a_second", 1}, {SPEED, "km/h kilometres_an_hour kmh kph", 1 / 3.6}, {SPEED, "mph miles_an_hour", 0.44704}, {SPEED, "knots knots knot kn", 1852 / 3600.0}, {SPEED, "ft/s feet_a_second", 0.3048},
    {SPEED, "light the_speed_of_light", 299792458.0},
    {AREA, "m2 square_metres sqm", 1}, {AREA, "km2 square_kilometres", 1e6}, {AREA, "cm2 square_centimetres", 1e-4}, {AREA, "ha hectares hectare", 10000}, {AREA, "acres acres acre", 4046.8564224},
    {AREA, "sqft square_feet ft2", 0.09290304}, {AREA, "mi2 square_miles", 2589988.110336},
    {TEMPERATURE, "\xC2\xB0" "C Celsius c celsius", 0}, {TEMPERATURE, "\xC2\xB0" "F Fahrenheit f", 1}, {TEMPERATURE, "K Kelvin", 2},
    {PRESSURE, "Pa pascal", 1}, {PRESSURE, "kPa kilopascal", 1000}, {PRESSURE, "bar bar bars", 100000}, {PRESSURE, "mbar millibar hpa", 100}, {PRESSURE, "psi pounds_a_square_inch", 6894.757293168361},
    {PRESSURE, "atm atmospheres atmosphere", 101325}, {PRESSURE, "mmHg millimetres_of_mercury", 133.322387415},
    {ENERGY, "J joules joule", 1}, {ENERGY, "kJ kilojoules kilojoule", 1000}, {ENERGY, "cal calories calorie", 4.184}, {ENERGY, "kcal kilocalories kilocalorie", 4184}, {ENERGY, "Wh watt_hours", 3600},
    {ENERGY, "kWh kilowatt_hours", 3.6e6}, {ENERGY, "eV electronvolts", 1.602176634e-19}, {ENERGY, "BTU British_thermal_units", 1055.05585262},
    {POWERS, "W watts watt", 1}, {POWERS, "kW kilowatts kilowatt", 1000}, {POWERS, "MW megawatts megawatt", 1e6}, {POWERS, "hp horsepower", 745.6998715822702}, {POWERS, "PS metric_horsepower", 735.49875},
    {ANGLE, "\xC2\xB0 degrees deg degree", 1}, {ANGLE, "rad radians radian", 180 / M_PI}, {ANGLE, "turns turns turn", 360}, {ANGLE, "gon gradians grad", 0.9}, {ANGLE, "' arc_minutes arcmin", 1 / 60.0},
};
const int UNIT_COUNT = (int)(sizeof(UNITS) / sizeof(UNITS[0]));

static int next_word(const char **text, char *out, int max) { /* any case; the text is moved past it */
    const char *p = *text;
    int n = 0;
    while (*p == ' ') p++;
    for (; *p && *p != ' '; p++) if (n < max - 1) out[n++] = (char)tolower((u8)*p);
    out[n] = 0;
    *text = p;
    return n;
}

const Unit *unit_named(const char *word) {
    char want[32], name[32];
    if (!next_word(&word, want, sizeof(want))) return NULL;
    for (int i = 0; i < UNIT_COUNT; i++)
        for (const char *names = UNITS[i].names; next_word(&names, name, sizeof(name));)
            if (!strcmp(name, want)) return &UNITS[i];
    return NULL;
}

void unit_name(const Unit *u, int full, char *out, size_t max) {
    const char *p = u->names, *space = strchr(p, ' ');
    if (full && space) p = space + 1;
    size_t n = 0;
    for (; p[n] && p[n] != ' ' && n < max - 1; n++) out[n] = p[n] == '_' ? ' ' : p[n];
    out[n] = 0;
}

double unit_convert(double v, const Unit *a, const Unit *b) {
    if (a->kind != TEMPERATURE) return a == b ? v : a->size >= b->size ? v * (a->size / b->size) : v / (b->size / a->size);
    double c = a->size == 0 ? v : a->size == 1 ? (v - 32) / 1.8 : v - 273.15;
    return b->size == 0 ? c : b->size == 1 ? c * 1.8 + 32 : c + 273.15;
}

int unit_question(const char *text, char *out, size_t max) {
    char from[32], word[32], number[40], name[32];
    while (*text == ' ') text++;
    int minus = *text == '-';
    text += minus;
    if (!figure(*text) && *text != '.') return 0;
    double v = read_number(&text);
    next_word(&text, from, sizeof(from));
    next_word(&text, word, sizeof(word));
    if (strcmp(word, "in") && strcmp(word, "to") && strcmp(word, "as")) return 0;
    next_word(&text, name, sizeof(name));
    const Unit *a = unit_named(from), *b = unit_named(name);
    if (!a || !b || a->kind != b->kind || next_word(&text, name, sizeof(name))) return 0;
    sum_number(unit_convert(minus ? -v : v, a, b), number, sizeof(number), 10);
    unit_name(b, 0, name, sizeof(name));
    snprintf(out, max, "%s %s", number, name);
    return 1;
}
