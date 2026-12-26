/* expr - work out an expression: expr 1 + 2, expr length abc, expr abc : 'a\(.*\)'
   | & = != < <= > >= + - * / % : ( ) and match, substr, index, length.
   (The shell itself has $((1+2)), ${#name} and ${name%...}.) */
#include "pattern.h"
#include "tools.h"

static char **word;
static int left;

static void fail(const char *why) {
    eprintf("expr: %s\n", why);
    exit(2);
}

static char *number(i64 v) {
    char *s = must(malloc(24));
    snprintf(s, 24, "%lld", v);
    return s;
}

static int is_number(const char *s, i64 *v) {
    int minus = *s == '-';
    if (minus) s++;
    if (!*s) return 0;
    for (*v = 0; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        *v = *v * 10 + (*s - '0');
    }
    if (minus) *v = -*v;
    return 1;
}

static int is_nothing(const char *s) {
    i64 v;
    return !*s || (is_number(s, &v) && !v);
}

static int next_is(const char *op) {
    if (!left || strcmp(*word, op)) return 0;
    word++, left--;
    return 1;
}

static char *either(void);

static char *match(const char *s, const char *text) {
    const char *why;
    pattern *p = pattern_new(text, 0, &why);
    if (!p) fail(why);
    pattern_span at[PATTERN_GROUPS];
    int group = strstr(text, "\\(") != NULL;
    int found = pattern_find(p, s, strlen(s), 0, at) && at[0].from == 0;
    if (!group) return number(found ? text_length(s, at[0].to) : 0);
    if (!found || at[1].from < 0) return "";
    size_t n = (size_t)(at[1].to - at[1].from);
    char *r = must(calloc(1, n + 1));
    memcpy(r, s + at[1].from, n);
    return r;
}

static char *one(void) {
    if (!left) fail("something is missing at the end");
    if (left > 1) {
        if (next_is("(")) {
            char *v = either();
            if (!next_is(")")) fail("a ( without its )");
            return v;
        }
        if (next_is("length")) return number(text_length(one(), -1));
        if (left > 2 && next_is("match")) {
            char *s = one();
            return match(s, one());
        }
        if (left > 2 && next_is("index")) {
            char *s = one(), *set = one();
            i64 count = 1;
            for (unsigned c, d; *s; count++) {
                s += utf8_get(s, -1, &c);
                for (const char *t = set; *t;) {
                    t += utf8_get(t, -1, &d);
                    if (c == d) return number(count);
                }
            }
            return "0";
        }
        if (left > 3 && next_is("substr")) {
            char *s = one();
            i64 from = 0, n = 0, len = text_length(s, -1);
            if (!is_number(one(), &from) || !is_number(one(), &n) || from < 1 || n < 1 || from > len) return "";
            if (n > len - from + 1) n = len - from + 1;
            unsigned c;
            while (--from > 0) s += utf8_get(s, -1, &c);
            char *end = s;
            while (n-- > 0) end += utf8_get(end, -1, &c);
            *end = 0;
            return s;
        }
    }
    left--;
    return *word++;
}

static char *matched(void) {
    char *a = one();
    while (next_is(":")) a = match(a, one());
    return a;
}

static i64 value(const char *s) {
    i64 v = 0;
    if (!is_number(s, &v)) fail("that is not a number");
    return v;
}

static char *product(void) {
    char *a = matched();
    for (;;) {
        int op = next_is("*") ? '*' : next_is("/") ? '/' : next_is("%") ? '%' : 0;
        if (!op) return a;
        i64 x = value(a), y = value(matched());
        if (op != '*' && !y) fail("division by zero");
        a = number(op == '*' ? x * y : op == '/' ? x / y : x % y);
    }
}

static char *sum(void) {
    char *a = product();
    for (;;) {
        int op = next_is("+") ? '+' : next_is("-") ? '-' : 0;
        if (!op) return a;
        i64 x = value(a), y = value(product());
        a = number(op == '+' ? x + y : x - y);
    }
}

static char *compared(void) {
    char *a = sum();
    static const char *const OPS[] = {"=", "==", "!=", "<=", ">=", "<", ">"};
    for (;;) {
        int op = 0;
        while (op < 7 && !next_is(OPS[op])) op++;
        if (op == 7) return a;
        char *b = sum();
        i64 x, y;
        int c = is_number(a, &x) && is_number(b, &y) ? (x > y) - (x < y) : strcmp(a, b);
        int r[] = {c == 0, c == 0, c != 0, c <= 0, c >= 0, c < 0, c > 0};
        a = r[op] ? "1" : "0";
    }
}

static char *both(void) {
    char *a = compared();
    while (next_is("&")) {
        char *b = compared();
        if (is_nothing(a) || is_nothing(b)) a = "0";
    }
    return a;
}

static char *either(void) {
    char *a = both();
    while (next_is("|")) {
        char *b = both();
        if (is_nothing(a)) a = is_nothing(b) ? "0" : b;
    }
    return a;
}

int main(int argc, char **argv) {
    word = argv + 1;
    left = argc - 1;
    if (left && !strcmp(*word, "--")) word++, left--;
    if (!left) {
        eprintf("usage: expr EXPRESSION, each part a word of its own: expr 1 + 2\n");
        return 2;
    }
    char *v = either();
    if (left) fail("this makes no sense");
    puts(v);
    return is_nothing(v);
}
