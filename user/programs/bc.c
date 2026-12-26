/* bc - a calculator for numbers of any length: echo '2^200' | bc, bc 'scale=50; sqrt(2)'
   + - * / % ^, ( ), names, = += ..., < <= == != > >= && || !, ++ --, sqrt(x), length(x),
   scale(x), if (...) ... else ..., while (...), for (;;), { }, print, define f(x) { ... return x },
   and with -l: scale=20, s(x) c(x) a(x) l(x) e(x). scale is how many digits / keeps. */
#include "tools.h"
#include "jump.h"

/* A number: digits from the last one on, in base 10; `scale` of them are behind the point. */
typedef struct {
    int negative, n, scale;
    signed char *d;
} Num;

static Num num_new(int n, int scale) { return (Num){0, n, scale, must(calloc((size_t)n + 1, 1))}; }
static void trim(Num *a) {
    while (a->n > a->scale && !a->d[a->n - 1]) a->n--;
    int zero = 1;
    for (int i = 0; i < a->n && zero; i++) zero = !a->d[i];
    if (zero) a->negative = 0;
}
static int is_zero(const Num *a) {
    for (int i = 0; i < a->n; i++)
        if (a->d[i]) return 0;
    return 1;
}
static Num copy(const Num *a) {
    Num r = num_new(a->n, a->scale);
    r.negative = a->negative;
    memcpy(r.d, a->d, (size_t)a->n);
    return r;
}
static Num from_int(i64 v) {
    Num r = num_new(20, 0);
    r.negative = v < 0;
    u64 u = v < 0 ? 0 - (u64)v : (u64)v;
    for (int i = 0; i < 20; i++, u /= 10) r.d[i] = (signed char)(u % 10);
    trim(&r);
    return r;
}
static i64 to_int(const Num *a) {
    i64 v = 0;
    for (int i = a->n - 1; i >= a->scale; i--) v = v < (i64)1 << 58 ? v * 10 + a->d[i] : v;
    return a->negative ? -v : v;
}
/* With this many digits behind the point; the rest is cut off. */
static Num rescale(const Num *a, int scale) {
    int by = scale - a->scale;
    Num r = num_new(a->n + by > scale ? a->n + by : scale, scale);
    r.negative = a->negative;
    for (int i = 0; i < a->n; i++)
        if (i + by >= 0) r.d[i + by] = a->d[i];
    trim(&r);
    return r;
}
static int compare_size(const Num *a, const Num *b) {
    int scale = a->scale > b->scale ? a->scale : b->scale, top_a = a->n - a->scale, top_b = b->n - b->scale, top = top_a > top_b ? top_a : top_b;
    for (int i = top - 1; i >= -scale; i--) {
        int x = i + a->scale, y = i + b->scale;
        int p = x >= 0 && x < a->n ? a->d[x] : 0, q = y >= 0 && y < b->n ? b->d[y] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}
static int compare(const Num *a, const Num *b) {
    int x = a->negative && !is_zero(a), y = b->negative && !is_zero(b);
    if (x != y) return x ? -1 : 1;
    return x ? -compare_size(a, b) : compare_size(a, b);
}
static Num add(const Num *a, const Num *b, int minus) {
    int scale = a->scale > b->scale ? a->scale : b->scale, top = a->n - a->scale > b->n - b->scale ? a->n - a->scale : b->n - b->scale;
    Num x = rescale(a, scale), y = rescale(b, scale), r = num_new(top + scale + 1, scale);
    int y_negative = minus ? !y.negative : y.negative;
    Num *big = &x, *small = &y;
    int negative = x.negative, same_sign = x.negative == y_negative;
    if (!same_sign && compare_size(&x, &y) < 0) big = &y, small = &x, negative = y_negative;
    int carry = 0;
    for (int i = 0; i < r.n; i++) {
        int p = i < big->n ? big->d[i] : 0, q = i < small->n ? small->d[i] : 0, s = same_sign ? p + q + carry : p - q - carry;
        carry = same_sign ? s > 9 : s < 0;
        r.d[i] = (signed char)(same_sign ? s % 10 : (s + 10) % 10);
    }
    r.negative = negative;
    trim(&r);
    free(x.d), free(y.d);
    return r;
}
static Num multiply(const Num *a, const Num *b) {
    Num r = num_new(a->n + b->n + 1, a->scale + b->scale);
    int *sum = must(calloc((size_t)r.n, sizeof(int)));
    for (int i = 0; i < a->n; i++)
        if (a->d[i])
            for (int j = 0; j < b->n; j++) sum[i + j] += a->d[i] * b->d[j];
    i64 carry = 0;
    for (int i = 0; i < r.n; i++) {
        carry += sum[i];
        r.d[i] = (signed char)(carry % 10);
        carry /= 10;
    }
    free(sum);
    r.negative = a->negative != b->negative;
    trim(&r);
    return r;
}

static void fail(const char *why);

static Num divide(const Num *a, const Num *b, int scale) {
    if (is_zero(b)) fail("division by zero");
    /* Whole numbers: a * 10^(scale + b's) / b */
    Num x = rescale(a, scale + b->scale > a->scale ? scale + b->scale : a->scale);
    int extra = x.scale - (scale + b->scale), bn = b->n; /* digits too many: cut off afterwards */
    while (bn > 1 && !b->d[bn - 1]) bn--;
    Num r = num_new(x.n + 1, scale + extra);
    signed char *rest = must(calloc((size_t)bn + 2, 1));
    for (int i = x.n - 1; i >= 0; i--) {
        memmove(rest + 1, rest, (size_t)bn + 1);
        rest[0] = x.d[i];
        for (int q = 0;; q++) {
            int k = bn;
            if (!rest[bn]) {
                for (k = bn - 1; k >= 0 && rest[k] == b->d[k]; k--) ;
                if (k >= 0 && rest[k] < b->d[k]) {
                    r.d[i] = (signed char)q;
                    break;
                }
            }
            int borrow = 0;
            for (k = 0; k <= bn; k++) {
                int d = rest[k] - (k < bn ? b->d[k] : 0) - borrow;
                borrow = d < 0;
                rest[k] = (signed char)(d + 10 * borrow);
            }
        }
    }
    free(rest), free(x.d);
    r.negative = a->negative != b->negative;
    Num cut = rescale(&r, scale);
    free(r.d);
    return cut;
}

/* ---------------------------------------------------------------- names and functions */

typedef struct {
    char name[32];
    Num v;
} Var;
static Var vars[512];
static int var_count;
typedef struct {
    char name[32], params[10][32], autos[10][32];
    int param_count, auto_count;
    char *body;
} Function;
static Function functions[100];
static int function_count, scale, with_library;

static const char *at;
static int skipping;          /* reading over what is not to be done */
enum { GO_ON, BREAKS, CONTINUES, RETURNS };
static int leaving, depth;
static Num returned;

static jump_place jump;           /* back to the prompt after an error */
__attribute__((noinline)) static void fail(const char *why) {
    flush();
    eprintf("bc: %s\n", why);
    jump_back(jump, 1);
}

static Num *variable(const char *name) {
    for (int i = var_count - 1; i >= 0; i--)
        if (!strcmp(vars[i].name, name)) return &vars[i].v;
    if (var_count == 512) fail("too many names");
    snprintf(vars[var_count].name, 32, "%s", name);
    vars[var_count].v = from_int(0);
    return &vars[var_count++].v;
}

static void blanks(void) {
    for (;;) {
        if (*at == ' ' || *at == '\t' || *at == '\r') at++;
        else if (*at == '\\' && at[1] == '\n') at += 2;
        else if (*at == '/' && at[1] == '*') {
            const char *end = strstr(at, "*/");
            at = end ? end + 2 : at + strlen(at);
        } else if (*at == '#') while (*at && *at != '\n') at++;
        else return;
    }
}
static int take(const char *op) {
    blanks();
    size_t n = strlen(op);
    if (strncmp(at, op, n)) return 0;
    at += n;
    return 1;
}
static int letter(char c) { return (c >= 'a' && c <= 'z') || c == '_' || (c >= 'A' && c <= 'Z'); }
static int digit(char c) { return c >= '0' && c <= '9'; }
static int read_name(char name[32]) {
    blanks();
    if (!letter(*at)) return 0;
    int n = 0;
    for (; letter(*at) || digit(*at); at++)
        if (n < 31) name[n++] = *at;
    name[n] = 0;
    return 1;
}
static int take_word(const char *word) {
    blanks();
    size_t n = strlen(word);
    if (strncmp(at, word, n) || letter(at[n]) || digit(at[n])) return 0;
    at += n;
    return 1;
}
static void need(const char *op) {
    if (take(op)) return;
    char why[60];
    snprintf(why, sizeof(why), "here should be %s: %.20s", op, *at && *at != '\n' ? at : "(end of line)");
    fail(why);
}

static Num expression(void);
static int assigned; /* the last expression only set a name: it is not printed */
static int run(void);

static Num root(const Num *a) {
    if (a->negative && !is_zero(a)) fail("the square root of a negative number");
    int want = scale > a->scale ? scale : a->scale, work = want + 3;
    if (is_zero(a)) return rescale(a, want);
    /* Newton, from a power of ten above the root. */
    int top = a->n;
    while (top > 1 && !a->d[top - 1]) top--;
    int power = top - a->scale;
    power = power > 0 ? (power + 1) / 2 : 0;
    Num x = num_new(power + 1 + work, work), half = num_new(2, 1);
    x.d[power + work] = 1;
    half.d[0] = 5;
    for (int i = 0; i < 4 * (work + power) + 20; i++) {
        Num q = divide(a, &x, work), s = add(&x, &q, 0), h = multiply(&s, &half), next = rescale(&h, work);
        int c = compare(&next, &x);
        free(q.d), free(s.d), free(h.d), free(x.d);
        x = next;
        if (c >= 0) break;
    }
    Num r = rescale(&x, want);
    free(x.d), free(half.d);
    return r;
}

static Num power_of(const Num *a, const Num *b) {
    i64 n = to_int(b);
    int under = n < 0;
    if (under) n = -n;
    i64 most = (i64)a->scale * n;
    int want = under ? scale : most > (scale > a->scale ? scale : a->scale) ? (scale > a->scale ? scale : a->scale) : (int)most;
    Num r = from_int(1), x = copy(a);
    if ((i64)a->n * n > 2000000) fail("that number would be too long");
    for (; n; n >>= 1) {
        if (n & 1) {
            Num t = multiply(&r, &x);
            free(r.d);
            r = t;
        }
        if (n > 1) {
            Num t = multiply(&x, &x);
            free(x.d);
            x = t;
        }
    }
    free(x.d);
    Num one = from_int(1), t = under ? divide(&one, &r, scale) : rescale(&r, want);
    free(r.d), free(one.d);
    return t;
}

static Num call(const char *name) { /* (after the opening bracket) */
    Num args[10];
    int n = 0;
    if (!take(")")) {
        do {
            if (n == 10) fail("too much is given to a function");
            args[n++] = expression();
        } while (take(","));
        need(")");
    }
    if (skipping) return from_int(0);
    if (!strcmp(name, "sqrt") && n == 1) return root(&args[0]);
    if (!strcmp(name, "scale") && n == 1) return from_int(args[0].scale);
    if (!strcmp(name, "length") && n == 1) {
        int k = args[0].n;
        while (k > 1 && k > args[0].scale && !args[0].d[k - 1]) k--;
        while (args[0].scale && k > 1 && k <= args[0].scale && !args[0].d[k - 1]) k--;
        return from_int(k);
    }
    for (int i = 0; i < function_count; i++) {
        Function *f = &functions[i];
        if (strcmp(f->name, name)) continue;
        if (n != f->param_count) fail("a function got more or less than it wants");
        if (++depth > 500) fail("the functions call each other without end");
        int before = var_count;
        for (int k = 0; k < f->param_count + f->auto_count; k++) {
            if (var_count == 512) fail("too many names");
            snprintf(vars[var_count].name, 32, "%s", k < n ? f->params[k] : f->autos[k - n]);
            vars[var_count++].v = k < n ? args[k] : from_int(0);
        }
        const char *back = at;
        at = f->body;
        returned = from_int(0);
        run();
        leaving = GO_ON;
        at = back;
        depth--;
        /* Names it was the first to use stay: they are everybody's. */
        int own = f->param_count + f->auto_count;
        memmove(vars + before, vars + before + own, (size_t)(var_count - before - own) * sizeof(Var));
        var_count -= own;
        return returned;
    }
    char why[80];
    snprintf(why, sizeof(why), "there is no function %s", name);
    fail(why);
    return from_int(0);
}

static Num one(void) {
    blanks();
    if (take("(")) {
        Num v = expression();
        need(")");
        assigned = 0;
        return v;
    }
    if (take("++") || (at[0] == '-' && at[1] == '-' && take("--"))) {
        int up = at[-1] == '+';
        char name[32];
        if (!read_name(name)) fail("++ and -- need a name");
        Num step = from_int(1), *to = variable(name), v = add(to, &step, !up);
        if (!skipping) *to = copy(&v);
        return v;
    }
    if (take("-")) {
        Num v = one();
        if (take("^")) {
            Num e = one(), t = power_of(&v, &e);
            v = t;
        }
        v.negative = !v.negative && !is_zero(&v);
        return v;
    }
    if (digit(*at) || *at == '.') {
        const char *s = at;
        int whole = 0, part = 0;
        while (digit(*at)) at++, whole++;
        if (*at == '.')
            for (at++; digit(*at); at++) part++;
        Num v = num_new(whole + part, part);
        int i = whole + part;
        for (; s < at; s++)
            if (*s != '.') v.d[--i] = (signed char)(*s - '0');
        trim(&v);
        return v;
    }
    char name[32];
    if (!read_name(name)) {
        char why[60];
        snprintf(why, sizeof(why), "this makes no sense: %.20s", *at && *at != '\n' ? at : "(end of line)");
        fail(why);
    }
    if (take("(")) return call(name);
    int is_scale = !strcmp(name, "scale");
    blanks();
    int op = 0;
    if (*at == '=' && at[1] != '=') op = '=', at++;
    else if (*at && strchr("+-*/%^", *at) && at[1] == '=') op = *at, at += 2;
    Num now = is_scale ? from_int(scale) : skipping ? from_int(0) : copy(variable(name));
    if (op) {
        Num v = expression();
        if (skipping) return v;
        Num r = op == '=' ? v : op == '+' || op == '-' ? add(&now, &v, op == '-') : op == '*' ? multiply(&now, &v) : op == '/' ? divide(&now, &v, scale) : op == '^' ? power_of(&now, &v) : now;
        if (is_scale) scale = (int)to_int(&r);
        else *variable(name) = copy(&r);
        assigned = 1;
        return r;
    }
    if (!strncmp(at, "++", 2) || !strncmp(at, "--", 2)) {
        Num step = from_int(1), v = add(&now, &step, *at == '-');
        at += 2;
        if (skipping) return now;
        if (is_scale) scale = (int)to_int(&v);
        else *variable(name) = v;
    }
    return now;
}

static Num power(void) {
    Num a = one();
    if (take("^")) {
        Num b = power(), r = power_of(&a, &b);
        assigned = 0;
        return r;
    }
    return a;
}
static Num product(void) {
    Num a = power();
    for (;;) {
        blanks();
        char op = *at;
        if ((op != '*' && op != '/' && op != '%') || at[1] == '=') return a;
        at++;
        Num b = power(), r;
        assigned = 0;
        if (skipping) continue;
        if (op == '*') {
            Num all = multiply(&a, &b);
            int most = scale > a.scale ? scale : a.scale;
            if (b.scale > most) most = b.scale;
            r = all.scale > most ? rescale(&all, most) : all;
        } else if (op == '/') r = divide(&a, &b, scale);
        else { /* a - (a/b)*b, with bc's own idea of the digits */
            Num q = divide(&a, &b, scale), t = multiply(&q, &b);
            r = add(&a, &t, 1);
            int want = scale + b.scale > a.scale ? scale + b.scale : a.scale;
            if (r.scale != want) r = rescale(&r, want);
        }
        a = r;
    }
}
static Num sum(void) {
    Num a = product();
    for (;;) {
        blanks();
        char op = *at;
        if ((op != '+' && op != '-') || at[1] == '=') return a;
        at++;
        Num b = product();
        assigned = 0;
        a = add(&a, &b, op == '-');
    }
}
static Num compared(void) {
    Num a = sum();
    static const char *const OPS[] = {"==", "!=", "<=", ">=", "<", ">"};
    for (int i = 0; i < 6; i++) {
        if (!take(OPS[i])) continue;
        Num b = sum();
        int c = compare(&a, &b);
        int r[] = {c == 0, c != 0, c <= 0, c >= 0, c < 0, c > 0};
        assigned = 0;
        return from_int(r[i]);
    }
    return a;
}
static Num negated(void) {
    blanks();
    if (*at == '!' && at[1] != '=') {
        at++;
        Num v = negated();
        assigned = 0;
        return from_int(is_zero(&v));
    }
    return compared();
}
static Num expression(void) {
    assigned = 0;
    Num a = negated();
    for (;;) {
        int and = take("&&");
        if (!and && !take("||")) return a;
        Num b = negated();
        a = from_int(and ? !is_zero(&a) && !is_zero(&b) : !is_zero(&a) || !is_zero(&b));
        assigned = 0;
    }
}

static int column;
static void put(char c) {
    if (column == 68) putchar('\\'), putchar('\n'), column = 0; /* (as bc has always done) */
    putchar(c);
    column++;
}
static void print(const Num *v) {
    int top = v->n;
    while (top > v->scale && !v->d[top - 1]) top--;
    if (is_zero(v)) {
        put('0');
        return;
    }
    if (v->negative) put('-');
    for (int i = top - 1; i >= 0; i--) {
        if (i == v->scale - 1) put('.');
        put((char)('0' + v->d[i]));
    }
}

/* One statement. Everything is run from the text itself, again and again for loops. */
static void statement(void) {
    blanks();
    if (take("{")) {
        for (;;) {
            blanks();
            while (*at == '\n' || *at == ';') at++, blanks();
            if (take("}")) return;
            if (!*at) fail("a { without its }");
            statement();
        }
    }
    if (*at == '"') {
        const char *end = strchr(at + 1, '"');
        if (!end) fail("a text without its \"");
        if (!skipping) printf("%.*s", (int)(end - at - 1), at + 1);
        at = end + 1;
        return;
    }
    if (take_word("if")) {
        need("(");
        Num v = expression();
        need(")");
        int yes = !is_zero(&v), old = skipping;
        skipping = old || !yes;
        while (*at == '\n') at++;
        statement();
        skipping = leaving ? 2 : old; /* (a break in there: nothing more is done up to the loop's end) */
        const char *back = at;
        blanks();
        while (*at == '\n' || *at == ';') at++, blanks();
        if (take_word("else")) {
            skipping = skipping || yes;
            blanks();
            while (*at == '\n') at++, blanks();
            statement();
            skipping = leaving ? 2 : old;
        } else at = back;
        return;
    }
    if (take_word("while") || take_word("for")) {
        int is_for = at[-1] == 'r', old = skipping;
        need("(");
        const char *test = NULL, *step = NULL;
        if (is_for) {
            blanks();
            if (*at != ';') expression();
            need(";");
            test = at;
            skipping = 1;
            blanks();
            if (*at != ';') expression();
            need(";");
            step = at;
            blanks();
            if (*at != ')') expression();
        } else {
            test = at;
            skipping = 1;
            expression();
        }
        need(")");
        blanks();
        while (*at == '\n') at++, blanks();
        const char *body = at, *end;
        statement();
        end = at;
        skipping = old;
        while (!skipping) {
            at = test;
            blanks();
            if (*at != ';') {
                Num v = expression();
                if (is_zero(&v)) break;
            }
            at = body;
            statement();
            if (leaving == BREAKS || leaving == RETURNS) break;
            leaving = GO_ON;
            skipping = 0;
            if (is_for) {
                at = step;
                blanks();
                if (*at != ')') expression();
            }
        }
        if (leaving != RETURNS) leaving = GO_ON, skipping = old;
        at = end;
        return;
    }
    if (take_word("break") || take_word("continue")) {
        if (!skipping) leaving = at[-1] == 'k' ? BREAKS : CONTINUES;
        if (leaving) skipping = skipping ? skipping : 2;
        return;
    }
    if (take_word("return")) {
        blanks();
        Num v = *at && !strchr("\n;}", *at) ? expression() : from_int(0);
        if (!skipping) returned = v, leaving = RETURNS, skipping = 2;
        return;
    }
    if (take_word("quit") || take_word("halt")) {
        if (skipping) return;
        exit(0);
    }
    if (take_word("print")) {
        do {
            blanks();
            if (*at == '"') {
                const char *end = strchr(at + 1, '"');
                if (!end) fail("a text without its \"");
                for (at++; at < end && !skipping; at++) {
                    if (*at == '\\' && at + 1 < end) putchar(*++at == 'n' ? '\n' : *at == 't' ? '\t' : *at);
                    else putchar(*at);
                }
                at = end + 1;
            } else {
                Num v = expression();
                column = 0;
                if (!skipping) print(&v);
            }
        } while (take(","));
        return;
    }
    if (take_word("define")) {
        Function *f = NULL;
        char name[32];
        if (!read_name(name)) fail("a function without a name");
        for (int i = 0; i < function_count; i++)
            if (!strcmp(functions[i].name, name)) f = &functions[i];
        if (!f) {
            if (function_count == 100) fail("too many functions");
            f = &functions[function_count++];
        }
        memset(f, 0, sizeof(*f));
        strcpy(f->name, name);
        need("(");
        while (!take(")")) {
            if (f->param_count == 10 || !read_name(f->params[f->param_count])) fail("the names behind define make no sense");
            f->param_count++;
            take(",");
        }
        blanks();
        while (*at == '\n') at++, blanks();
        const char *from = at;
        need("{");
        blanks();
        while (*at == '\n') at++, blanks();
        if (take_word("auto")) {
            do {
                if (f->auto_count == 10 || !read_name(f->autos[f->auto_count])) fail("the names behind auto make no sense");
                f->auto_count++;
            } while (take(","));
        }
        const char *body = at;
        at = from;
        /* Read over it once, to find its end. */
        char *text = must(malloc(strlen(body) + 2));
        text[0] = '{';
        strcpy(text + 1, body);
        const char *start = at = text;
        int old = skipping;
        skipping = 1;
        statement();
        skipping = old;
        size_t n = (size_t)(at - start);
        at = body + n - 1;
        text[n] = 0;
        f->body = text;
        return;
    }
    Num v = expression();
    int quiet = assigned;
    if (skipping || quiet) return;
    column = 0;
    print(&v);
    putchar('\n');
}

static int run(void) {
    for (;;) {
        blanks();
        while (*at == '\n' || *at == ';') at++, blanks();
        if (!*at) break;
        statement();
        if (leaving && skipping == 2) skipping = 0;
        if (leaving) break;
        blanks();
        if (*at && *at != '\n' && *at != ';') {
            char why[60];
            snprintf(why, sizeof(why), "this makes no sense: %.20s", at);
            fail(why);
        }
    }
    return leaving;
}

static const char LIBRARY[] =
    "define e(x) { auto a, b, c, d, i, s, n\n s = scale; if (x < 0) { a = e(-x); return 1/a }; scale = s + 6 + x/2; while (x > 1) { x = x/2; n = n + 1 }\n"
    " a = 1; b = 1; c = 1; for (i = 1; b != 0; i++) { b = b*x/i; c = c + b }; while (n > 0) { c = c*c; n = n - 1 }; scale = s; return c/1 }\n"
    "define l(x) { auto a, b, c, d, i, s, n\n s = scale; if (x <= 0) { return (1 - 10^s)/1 }; scale = s + 6; n = 2; while (x >= 2) { x = sqrt(x); n = n*2 }; while (x <= .5) { x = sqrt(x); n = n*2 }\n"
    " a = (x - 1)/(x + 1); b = a*a; c = a; d = a; for (i = 3; d != 0; i = i + 2) { a = a*b; d = a/i; c = c + d }; c = c*n; scale = s; return c/1 }\n"
    "define s(x) { auto a, b, c, i, s, m, p, q\n s = scale; scale = s + 6; if (x < 0) { m = 1; x = -x }; if (x > 6) { p = 8*a(1); scale = 0; q = x/p; scale = s + 6; x = x - q*p }\n"
    " a = x; b = x*x; c = x; for (i = 3; a != 0; i = i + 2) { a = -a*b/(i*(i - 1)); c = c + a }; scale = s; if (m) { return -c/1 }; return c/1 }\n"
    "define c(x) { auto v, s\n s = scale; scale = s + 4; v = s(x + 2*a(1)); scale = s; return v/1 }\n"
    "define a(x) { auto a, b, c, i, s, m, n\n s = scale; if (x < 0) { m = 1; x = -x }; scale = s + 6; n = 1; while (x > .2) { x = x/(1 + sqrt(1 + x*x)); n = n*2 }\n"
    " a = x; b = x*x; c = x; for (i = 3; a/i != 0; i = i + 2) { a = -a*b; c = c + a/i }; c = c*n; scale = s; if (m) { return -c/1 }; return c/1 }\n";

/* Is a { or a comment still open? */
static int unfinished(const char *s) {
    int open = 0, last = 0;
    for (; *s; s++) {
        if (*s == '"') {
            s = strchr(s + 1, '"');
            if (!s) return 1;
        } else if (*s == '#') {
            while (s[1] && s[1] != '\n') s++;
        } else if (s[0] == '/' && s[1] == '*') {
            s = strstr(s + 2, "*/");
            if (!s) return 1;
            s++;
        } else if (*s == '{') open++;
        else if (*s == '}') open--;
        if (*s != '\n' && *s != ' ' && *s != '\t') last = *s;
        else if (*s == '\n' && last == '\\') return !s[1];
    }
    return open > 0;
}

static void do_text(const char *text) {
    if (jump_set(jump)) {
        skipping = leaving = depth = 0;
        return;
    }
    at = text;
    run();
    leaving = 0;
}

int main(int argc, char **argv) {
    int any = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l")) with_library = 1;
    }
    if (with_library) {
        do_text(LIBRARY);
        scale = 20;
    }
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l") || !strcmp(argv[i], "-q")) continue;
        any = 1;
        char *text = file_stat(argv[i], NULL, NULL) == 0 ? read_all(argv[i], NULL) : argv[i]; /* a file, or the sum itself */
        do_text(text);
    }
    if (any) return 0;
    line_reader r;
    lines_open(&r, NULL);
    char *line, *all = must(calloc(1, 1));
    size_t len, have = 0;
    int typed = isatty(0);
    if (typed) printf("Type a sum, or quit.\n");
    while (lines_next(&r, &line, &len)) {
        all = must(realloc(all, have + len + 2));
        memcpy(all + have, line, len);
        have += len;
        all[have++] = '\n';
        all[have] = 0;
        if (unfinished(all)) continue;
        /* (an else may stand on the next line, but only inside of { }) */
        do_text(all);
        flush();
        have = 0;
        all[0] = 0;
    }
    if (have) do_text(all);
    return 0;
}
