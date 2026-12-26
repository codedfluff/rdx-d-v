/* awk - work through text line by line, field by field.
     awk '{ print $2 }' FILE              the second word of every line
     awk -F: '$3 > 100 { n++ } END { print n }' FILE
     awk '{ sum[$1] += $2 } END { for (k in sum) print k, sum[k] }' FILE
   Usage: awk [-F SEPARATOR] [-v NAME=VALUE] [-f PROGRAM-FILE | PROGRAM] [files]

   The whole language of POSIX awk: patterns and ranges, BEGIN and END,
   fields, tables, functions, getline, printf, > >> and | behind print. */
#include "pattern.h"
#include "tools.h"

double strtod(const char *text, char **end);
double sin(double x), cos(double x), atan2(double y, double x), exp(double x), log(double x), sqrt(double x), pow(double x, double y), fmod(double x, double y);

static int line_of_program = 1;

static void fail(const char *why, const char *what) {
    flush();
    eprintf("awk: %s%s%s (line %d of the program)\n", why, what ? ": " : "", what ? what : "", line_of_program);
    exit(2);
}

/* ---------------------------------------------------------------- values */

typedef struct {
    int count;                /* how many hold it */
    size_t n;
    char s[1];
} Str;

/* A value: a number, a text, or both (a field that looks like a number). */
enum { NUM = 1, STR = 2, MAYBE = 4 /* came from the input: a number if it looks like one */ };
typedef struct {
    int is;
    double num;
    Str *str;
} Value;

typedef struct Item {
    struct Item *next;
    Str *key;
    Value value;
} Item;
typedef struct {
    Item **slots;
    int room, count;
} Table;

static Str *str_new(const char *s, size_t n) {
    Str *t = must(malloc(sizeof(Str) + n));
    t->count = 1;
    t->n = n;
    if (s) memcpy(t->s, s, n);
    t->s[n] = 0;
    return t;
}
static Str *str_keep(Str *s) { return s->count++, s; }
static void str_drop(Str *s) {
    if (s && --s->count == 0) free(s);
}
static void drop(Value v) { str_drop(v.str); }
static Value keep(Value v) {
    if (v.str) v.str->count++;
    return v;
}
static Value number(double d) { return (Value){NUM, d, NULL}; }
static Value text(Str *s) { return (Value){STR, 0, s}; }
static Value text_of(const char *s) { return text(str_new(s, strlen(s))); }

static int looks_like_number(const char *s, double *d) {
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    const char *p = s + (*s == '-' || *s == '+');
    if (!((*p >= '0' && *p <= '9') || (*p == '.' && p[1] >= '0' && p[1] <= '9'))) return 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) return 0;
    char *end;
    *d = strtod(s, &end);
    while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r') end++;
    return !*end;
}

/* From the input. */
static Value given(const char *s, size_t n) {
    Value v = {STR, 0, str_new(s, n)};
    if (looks_like_number(v.str->s, &v.num)) v.is = STR | NUM | MAYBE;
    return v;
}

static double to_num(Value v) {
    if (v.is & NUM) return v.num;
    if (!(v.is & STR)) return 0;
    const char *s = v.str->s;
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    const char *p = s + (*s == '-' || *s == '+');
    if (!((*p >= '0' && *p <= '9') || *p == '.')) return 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) return 0;
    return strtod(s, NULL);
}

static int is_true(Value v) {
    if (v.is & MAYBE) return v.num != 0;
    if (v.is & STR) return v.str->n != 0;
    return v.num != 0;
}

enum { V_NF = 1, V_NR, V_FNR, V_FS, V_OFS, V_ORS, V_RS, V_FILENAME, V_SUBSEP, V_RSTART, V_RLENGTH, V_CONVFMT, V_OFMT, V_ENVIRON, V_ARGC, V_ARGV, V_COUNT };

typedef struct {
    char *name;
    Value value;
    Table *table;
} Global;
static Global *globals;
static int global_count, global_room;

static Str *num_to_str(double d, const char *format) {
    char s[400];
    if (d != d) strcpy(s, "nan");
    else if (d - d != 0) strcpy(s, d > 0 ? "inf" : "-inf");
    else if (d < 9.2e18 && d > -9.2e18 && d == (double)(i64)d) snprintf(s, sizeof(s), "%lld", (i64)d);
    else if (d >= 9.2e18 || d <= -9.2e18) snprintf(s, sizeof(s), "%.0f", d); /* (every number of that size is whole) */
    else snprintf(s, sizeof(s), format, d);
    return str_new(s, strlen(s));
}
/* Its text; the caller drops it. */
static Str *to_str(Value v) {
    if (v.is & STR) return str_keep(v.str);
    if (!v.is) return str_new("", 0);
    Value f = globals[V_CONVFMT].value;
    return num_to_str(v.num, f.is & STR ? f.str->s : "%.6g");
}

/* ---------------------------------------------------------------- tables */

static unsigned hash(const Str *s) {
    unsigned h = 2166136261u;
    for (size_t i = 0; i < s->n; i++) h = (h ^ (unsigned char)s->s[i]) * 16777619u;
    return h;
}
static Item **slot_of(Table *t, const Str *key) {
    Item **at = &t->slots[hash(key) & (unsigned)(t->room - 1)];
    while (*at && ((*at)->key->n != key->n || memcmp((*at)->key->s, key->s, key->n))) at = &(*at)->next;
    return at;
}
static Table *table_new(void) {
    Table *t = must(calloc(1, sizeof(Table)));
    t->slots = must(calloc((size_t)(t->room = 16), sizeof(Item *)));
    return t;
}
static Value *table_get(Table *t, Str *key) {
    Item **at = slot_of(t, key);
    if (*at) return &(*at)->value;
    if (t->count >= 2 * t->room) {
        Item **old = t->slots;
        int old_room = t->room;
        t->slots = must(calloc((size_t)(t->room *= 4), sizeof(Item *)));
        for (int i = 0; i < old_room; i++)
            for (Item *it = old[i], *next; it; it = next) {
                next = it->next;
                Item **to = &t->slots[hash(it->key) & (unsigned)(t->room - 1)];
                it->next = *to;
                *to = it;
            }
        free(old);
        at = slot_of(t, key);
    }
    *at = must(calloc(1, sizeof(Item)));
    (*at)->key = str_keep(key);
    t->count++;
    return &(*at)->value;
}
static void table_delete(Table *t, Str *key) {
    Item **at = slot_of(t, key), *it = *at;
    if (!it) return;
    *at = it->next;
    str_drop(it->key);
    drop(it->value);
    free(it);
    t->count--;
}
static void table_clear(Table *t) {
    for (int i = 0; i < t->room; i++) {
        for (Item *it = t->slots[i], *next; it; it = next) {
            next = it->next;
            str_drop(it->key);
            drop(it->value);
            free(it);
        }
        t->slots[i] = NULL;
    }
    t->count = 0;
}
static void table_free(Table *t) {
    if (!t) return;
    table_clear(t);
    free(t->slots);
    free(t);
}

/* ---------------------------------------------------------------- the program */

enum {
    /* expressions */
    X_NUM, X_STR, X_REGEX, X_GLOBAL, X_LOCAL, X_FIELD, X_INDEX, X_ASSIGN, X_COND, X_AND, X_OR, X_NOT, X_MINUS, X_PLUS, X_MATCH, X_NOMATCH, X_IN,
    X_LESS, X_LEQ, X_EQ, X_NEQ, X_MORE, X_GEQ, X_JOIN, X_ADD, X_SUB, X_MUL, X_DIV, X_MOD, X_POW, X_PRE, X_POST, X_CALL, X_BUILTIN, X_GETLINE, X_LIST,
    /* statements */
    S_EXPR, S_PRINT, S_PRINTF, S_IF, S_WHILE, S_DO, S_FOR, S_FORIN, S_BLOCK, S_NEXT, S_NEXTFILE, S_EXIT, S_RETURN, S_BREAK, S_CONTINUE, S_DELETE,
};

typedef struct Node {
    int kind, op;             /* op: which one of a kind; the operator of an assignment; the number of a variable */
    struct Node *a, *b, *c, *d, *next;
    Value value;
    pattern *regex;
} Node;

typedef struct {
    char *name;
    int params, defined;
    char *param_names[32];
    Node *body;
} Function;
static Function functions[200];
static int function_count, current_function = -1;

typedef struct Rule {
    struct Rule *next;
    int kind;                 /* 0 for lines, 1 BEGIN, 2 END */
    Node *from, *to, *body;
    int in_range;
} Rule;
static Rule *rules;

/* --- words --- */

enum { T_END, T_NEWLINE, T_NUM, T_STR, T_NAME, T_CALL /* a name right before a ( */, T_BUILTIN, T_WORD, T_OP };
static const char *const WORDS[] = {"BEGIN", "END", "function", "func", "if", "else", "while", "for", "do", "break", "continue", "next", "nextfile", "exit", "return", "delete", "in", "getline", "print", "printf", NULL};
enum { W_BEGIN, W_END, W_FUNCTION, W_FUNC, W_IF, W_ELSE, W_WHILE, W_FOR, W_DO, W_BREAK, W_CONTINUE, W_NEXT, W_NEXTFILE, W_EXIT, W_RETURN, W_DELETE, W_IN, W_GETLINE, W_PRINT, W_PRINTF };
static const char *const BUILTINS[] = {"length", "substr", "index", "split", "sub", "gsub", "match", "sprintf", "sin", "cos", "atan2", "exp", "log", "sqrt", "int", "rand", "srand", "tolower", "toupper", "system", "close", "fflush", "systime", "strftime", NULL};
enum { F_LENGTH, F_SUBSTR, F_INDEX, F_SPLIT, F_SUB, F_GSUB, F_MATCH, F_SPRINTF, F_SIN, F_COS, F_ATAN2, F_EXP, F_LOG, F_SQRT, F_INT, F_RAND, F_SRAND, F_TOLOWER, F_TOUPPER, F_SYSTEM, F_CLOSE, F_FFLUSH, F_SYSTIME, F_STRFTIME };

static const char *at;
static int token, token_number;
static double token_value;
static char *token_text;
static size_t token_len;
static char op_text[4];

static int letter(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int digit(int c) { return c >= '0' && c <= '9'; }

/* What stands behind a \ in a text. */
static int escape(const char **s) {
    int c = *(*s)++;
    static const char KNOWN[] = "abfnrtv", MEANS[] = "\a\b\f\n\r\t\v";
    const char *k = c ? strchr(KNOWN, c) : NULL;
    if (k) return MEANS[k - KNOWN];
    if (c >= '0' && c <= '7') {
        int v = c - '0';
        for (int i = 0; i < 2 && **s >= '0' && **s <= '7'; i++) v = v * 8 + (*(*s)++ - '0');
        return v & 255;
    }
    return c;
}

static void next_token(void) {
    for (;;) {
        if (*at == ' ' || *at == '\t' || *at == '\r') at++;
        else if (*at == '\\' && at[1] == '\n') at += 2, line_of_program++;
        else if (*at == '\\' && at[1] == '\r' && at[2] == '\n') at += 3, line_of_program++;
        else if (*at == '#') while (*at && *at != '\n') at++;
        else break;
    }
    op_text[0] = 0;
    if (!*at) {
        token = T_END;
        return;
    }
    if (*at == '\n') {
        at++;
        line_of_program++;
        token = T_NEWLINE;
        return;
    }
    if (digit(*at) || (*at == '.' && digit(at[1]))) {
        char *end;
        token_value = strtod(at, &end);
        at = end;
        token = T_NUM;
        return;
    }
    if (*at == '"') {
        at++;
        free(token_text);
        token_text = must(malloc(strlen(at) + 1));
        token_len = 0;
        while (*at && *at != '"') {
            if (*at == '\n') fail("a text without its \"", NULL);
            if (*at != '\\') {
                token_text[token_len++] = *at++;
                continue;
            }
            at++;
            if (*at == '\n') {
                at++;
                continue;
            }
            if (!strchr("abfnrtv/\"\\01234567", *at)) token_text[token_len++] = '\\'; /* (for patterns written as texts: "\.") */
            token_text[token_len++] = (char)escape(&at);
        }
        if (*at) at++;
        token_text[token_len] = 0;
        token = T_STR;
        return;
    }
    if (letter(*at)) {
        size_t n = 0;
        while (letter(at[n]) || digit(at[n])) n++;
        free(token_text);
        token_text = must(malloc(n + 1));
        memcpy(token_text, at, n);
        token_text[n] = 0;
        at += n;
        for (token_number = 0; WORDS[token_number]; token_number++)
            if (!strcmp(WORDS[token_number], token_text)) {
                token = T_WORD;
                return;
            }
        for (token_number = 0; BUILTINS[token_number]; token_number++)
            if (!strcmp(BUILTINS[token_number], token_text)) {
                token = T_BUILTIN;
                return;
            }
        token = *at == '(' ? T_CALL : T_NAME;
        return;
    }
    static const char *const TWO[] = {"&&", "||", "==", "!=", "<=", ">=", "++", "--", "+=", "-=", "*=", "/=", "%=", "^=", ">>", "!~", "**"};
    token = T_OP;
    if (!strncmp(at, "**=", 3)) {
        at += 3;
        strcpy(op_text, "^=");
        return;
    }
    for (int i = 0; i < 17; i++)
        if (at[0] == TWO[i][0] && at[1] == TWO[i][1]) {
            strcpy(op_text, i == 16 ? "^" : TWO[i]);
            at += 2;
            return;
        }
    op_text[0] = *at++;
    op_text[1] = 0;
    if (!strchr("{}()[];,+-*/%^!><|?:~$=", op_text[0])) fail("this does not belong here", op_text);
}

static int is_op(const char *op) { return token == T_OP && !strcmp(op_text, op); }
static int is_word(int word) { return token == T_WORD && token_number == word; }
static int accept(const char *op) {
    if (!is_op(op)) return 0;
    next_token();
    return 1;
}
static void need(const char *op) {
    if (!accept(op)) fail("here should be", op);
}
static void skip_newlines(void) {
    while (token == T_NEWLINE) next_token();
}
static void skip_ends(void) {
    while (token == T_NEWLINE || is_op(";")) next_token();
}

/* --- from words to a tree --- */

static Node *node(int kind, Node *a, Node *b) {
    Node *n = must(calloc(1, sizeof(Node)));
    n->kind = kind;
    n->a = a;
    n->b = b;
    return n;
}

static int find_global(const char *name) {
    for (int i = 1; i < global_count; i++)
        if (!strcmp(globals[i].name, name)) return i;
    if (global_count == global_room) globals = must(realloc(globals, (size_t)(global_room = 2 * global_room + 64) * sizeof(Global)));
    globals[global_count] = (Global){must(malloc(strlen(name) + 1)), {0}, NULL};
    strcpy(globals[global_count].name, name);
    return global_count++;
}

static int find_function(const char *name) {
    int i = 0;
    while (i < function_count && strcmp(functions[i].name, name)) i++;
    if (i < function_count) return i;
    if (function_count == 200) fail("too many functions", NULL);
    functions[i].name = must(malloc(strlen(name) + 1));
    strcpy(functions[i].name, name);
    return function_count++;
}

static Node *variable(const char *name) {
    Node *n = node(X_GLOBAL, NULL, NULL);
    if (current_function >= 0) {
        Function *f = &functions[current_function];
        for (int i = 0; i < f->params; i++)
            if (!strcmp(f->param_names[i], name)) {
                n->kind = X_LOCAL;
                n->op = i;
                return n;
            }
    }
    n->op = find_global(name);
    return n;
}

static Node *expression(void);
static int no_in, no_more; /* in `for (x in y)`; behind print, where > is a file */

static pattern *make_regex(const char *s) {
    const char *why;
    pattern *p = pattern_new(s, PATTERN_EXTENDED | PATTERN_AWK, &why);
    if (!p) fail(why, s);
    return p;
}

static Node *list_until(const char *end) {
    Node *first = NULL, **to = &first;
    int old_in = no_in, old_more = no_more;
    no_in = no_more = 0;
    skip_newlines();
    while (!is_op(end)) {
        *to = expression();
        to = &(*to)->next;
        skip_newlines();
        if (!is_op(end)) need(",");
        skip_newlines();
    }
    no_in = old_in, no_more = old_more;
    next_token();
    return first;
}

static int is_place(Node *n) { return n->kind == X_GLOBAL || n->kind == X_LOCAL || n->kind == X_FIELD || n->kind == X_INDEX; }

static Node *one(void);

static Node *place_or_nothing(void) { /* behind getline */
    if (token != T_NAME && !is_op("$")) return NULL;
    if (is_op("$")) {
        next_token();
        return node(X_FIELD, one(), NULL);
    }
    return one();
}

static Node *one(void) {
    Node *n;
    if (token == T_NUM) {
        n = node(X_NUM, NULL, NULL);
        n->value = number(token_value);
        next_token();
        return n;
    }
    if (token == T_STR) {
        n = node(X_STR, NULL, NULL);
        n->value = text(str_new(token_text, token_len));
        next_token();
        return n;
    }
    if (is_op("/") || is_op("/=")) { /* a pattern */
        const char *begin = at - (op_text[1] == '=');
        char *s = must(malloc(strlen(begin) + 1));
        size_t k = 0;
        int inside = 0;
        for (at = begin; *at && *at != '\n' && (*at != '/' || inside); at++) {
            if (*at == '\\' && at[1] == '/') at++;
            else if (*at == '\\' && at[1]) s[k++] = *at++;
            else if (*at == '[' && !inside) {
                inside = 1;
                if (at[1] == '^') s[k++] = *at++;
                if (at[1] == ']') s[k++] = *at++;
            } else if (*at == ']') inside = 0;
            s[k++] = *at;
        }
        if (*at != '/') fail("a pattern without its /", NULL);
        at++;
        s[k] = 0;
        n = node(X_REGEX, NULL, NULL);
        n->regex = make_regex(s);
        n->value = text_of(s);
        free(s);
        next_token();
        return n;
    }
    if (accept("(")) {
        int old_in = no_in, old_more = no_more;
        no_in = no_more = 0;
        skip_newlines();
        n = expression();
        skip_newlines();
        if (is_op(",")) { /* (a, b) in table - or the list behind print */
            Node *list = node(X_LIST, n, NULL), **to = &n->next;
            while (accept(",")) {
                skip_newlines();
                *to = expression();
                to = &(*to)->next;
                skip_newlines();
            }
            n = list;
        }
        no_in = old_in, no_more = old_more;
        need(")");
        if (n->kind != X_LIST) { /* (in brackets it is no place any more, and `a b` stays together) */
            Node *whole = node(X_LIST, n, NULL);
            whole->op = 1;
            return whole;
        }
        return n;
    }
    if (accept("$")) {
        if (is_op("++") || is_op("--")) {
            int up = op_text[0] == '+';
            next_token();
            n = node(X_PRE, one(), NULL);
            n->op = up ? 1 : -1;
            return node(X_FIELD, n, NULL);
        }
        if (accept("-")) return node(X_FIELD, node(X_MINUS, one(), NULL), NULL);
        return node(X_FIELD, one(), NULL);
    }
    if (is_word(W_GETLINE)) {
        next_token();
        n = node(X_GETLINE, place_or_nothing(), NULL);
        if (accept("<")) {
            n->op = '<';
            n->b = one();
        }
        return n;
    }
    if (token == T_BUILTIN) {
        n = node(X_BUILTIN, NULL, NULL);
        n->op = token_number;
        next_token();
        if (accept("(")) n->a = list_until(")");
        else if (n->op != F_LENGTH) fail("here should be", "(");
        return n;
    }
    if (token == T_CALL) {
        n = node(X_CALL, NULL, NULL);
        n->op = find_function(token_text);
        next_token();
        next_token();
        n->a = list_until(")");
        return n;
    }
    if (token == T_NAME) {
        n = variable(token_text);
        next_token();
        if (accept("[")) {
            Node *keys = list_until("]");
            n = node(X_INDEX, n, keys);
        }
        return n;
    }
    fail("this makes no sense", token == T_OP ? op_text : token == T_WORD || token == T_STR ? token_text : token == T_NEWLINE ? "end of line" : "end");
    return NULL;
}

static Node *stepped(void) { /* ++ -- */
    if (is_op("++") || is_op("--")) {
        int up = op_text[0] == '+';
        next_token();
        Node *n = node(X_PRE, stepped(), NULL);
        if (!is_place(n->a)) fail("++ and -- need a variable", NULL);
        n->op = up ? 1 : -1;
        return n;
    }
    Node *n = one();
    if (is_place(n) && (is_op("++") || is_op("--"))) {
        n = node(X_POST, n, NULL);
        n->op = op_text[0] == '+' ? 1 : -1;
        next_token();
    }
    return n;
}

static Node *signs(void);
static Node *power(void) {
    Node *n = stepped();
    if (accept("^")) return node(X_POW, n, is_op("-") || is_op("+") || is_op("!") ? signs() : power());
    return n;
}
static Node *signs(void) {
    if (accept("!")) return node(X_NOT, signs(), NULL);
    if (accept("-")) return node(X_MINUS, signs(), NULL);
    if (accept("+")) return node(X_PLUS, signs(), NULL);
    return power();
}
static Node *product(void) {
    Node *n = signs();
    for (;;) {
        int kind = is_op("*") ? X_MUL : is_op("/") ? X_DIV : is_op("%") ? X_MOD : 0;
        if (!kind) return n;
        next_token();
        n = node(kind, n, signs());
    }
}
static Node *sum(void) {
    Node *n = product();
    for (;;) {
        int kind = is_op("+") ? X_ADD : is_op("-") ? X_SUB : 0;
        if (!kind) return n;
        next_token();
        n = node(kind, n, product());
    }
}
static int begins_value(void) {
    if (token == T_NUM || token == T_STR || token == T_NAME || token == T_CALL || token == T_BUILTIN) return 1;
    return token == T_OP && strchr("$!(-+", op_text[0]) && (!op_text[1] || !strcmp(op_text, "++") || !strcmp(op_text, "--"));
}
static Node *joined(void) {
    Node *n = sum();
    while (begins_value() && !is_op("+") && !is_op("-")) n = node(X_JOIN, n, sum());
    return n;
}
static Node *compared(void) {
    Node *n = joined();
    for (;;) {
        if (is_op("|") && !no_more) { /* "command" | getline */
            const char *back = at;
            int line = line_of_program;
            next_token();
            if (!is_word(W_GETLINE)) {
                at = back;
                line_of_program = line;
                token = T_OP;
                strcpy(op_text, "|");
                return n;
            }
            next_token();
            Node *g = node(X_GETLINE, place_or_nothing(), n);
            g->op = '|';
            n = g;
            continue;
        }
        int kind = is_op("<") ? X_LESS : is_op("<=") ? X_LEQ : is_op("==") ? X_EQ : is_op("!=") ? X_NEQ : is_op(">") && !no_more ? X_MORE : is_op(">=") ? X_GEQ : 0;
        if (!kind) return n;
        next_token();
        n = node(kind, n, joined());
    }
}
static Node *matched(void) {
    Node *n = compared();
    while (is_op("~") || is_op("!~")) {
        int kind = op_text[0] == '~' ? X_MATCH : X_NOMATCH;
        next_token();
        n = node(kind, n, compared());
    }
    return n;
}
static Node *contained(void) {
    Node *n = matched();
    while (is_word(W_IN) && !no_in) {
        next_token();
        if (token != T_NAME) fail("behind in there should be a table", NULL);
        n = node(X_IN, variable(token_text), n->kind == X_LIST ? n->a : n);
        next_token();
    }
    return n;
}
static Node *both(void) {
    Node *n = contained();
    while (accept("&&")) {
        skip_newlines();
        n = node(X_AND, n, contained());
    }
    return n;
}
static Node *either(void) {
    Node *n = both();
    while (accept("||")) {
        skip_newlines();
        n = node(X_OR, n, both());
    }
    return n;
}
static Node *expression(void) {
    Node *n = either();
    if (accept("?")) {
        n = node(X_COND, n, NULL);
        skip_newlines();
        n->b = expression();
        skip_newlines();
        need(":");
        skip_newlines();
        n->c = expression();
        return n;
    }
    if (token == T_OP && (!strcmp(op_text, "=") || (op_text[1] == '=' && strchr("+-*/%^", op_text[0])))) {
        /* `1 == x = 2` and `!x = y` bind to the place right before the =. */
        Node *to = n, *above = NULL;
        while (!is_place(to) && (to->kind == X_NOT || to->kind == X_MINUS || (to->kind >= X_AND && to->kind <= X_JOIN))) {
            above = to;
            to = to->b ? to->b : to->a;
        }
        if (!is_place(to)) fail("only a variable can be given a value", NULL);
        Node *set = node(X_ASSIGN, to, NULL);
        set->op = op_text[1] ? op_text[0] : '=';
        next_token();
        skip_newlines();
        set->b = expression();
        if (!above) return set;
        if (above->b) above->b = set;
        else above->a = set;
    }
    return n;
}

static Node *statement(void);

static Node *block(void) {
    need("{");
    Node *n = node(S_BLOCK, NULL, NULL), **to = &n->a;
    skip_ends();
    while (!is_op("}")) {
        if (token == T_END) fail("a { without its }", NULL);
        *to = statement();
        to = &(*to)->next;
        skip_ends();
    }
    next_token();
    return n;
}

static void end_statement(void) {
    if (token == T_NEWLINE || is_op(";")) next_token();
    else if (!is_op("}") && token != T_END) fail("here the statement should end", token == T_OP ? op_text : token_text);
}

static Node *body(void) { /* of if, while, for: may be a ; */
    skip_newlines();
    if (accept(";")) return node(S_BLOCK, NULL, NULL);
    return statement();
}

static Node *simple(void) {
    Node *n;
    if (is_word(W_PRINT) || is_word(W_PRINTF)) {
        n = node(is_word(W_PRINT) ? S_PRINT : S_PRINTF, NULL, NULL);
        next_token();
        Node **to = &n->a;
        int old = no_more;
        no_more = 1;
        while (token != T_NEWLINE && token != T_END && !is_op(";") && !is_op("}") && !is_op(">") && !is_op(">>") && !is_op("|")) {
            *to = expression();
            to = &(*to)->next;
            if (!accept(",")) break;
            skip_newlines();
        }
        no_more = old;
        if (n->a && !n->a->next && n->a->kind == X_LIST) n->a = n->a->a; /* print(a, b) */
        if (is_op(">") || is_op(">>") || is_op("|")) {
            n->op = op_text[1] ? 'a' : op_text[0];
            next_token();
            no_more = 1;
            n->b = joined();
            no_more = old;
        }
        return n;
    }
    if (is_word(W_DELETE)) {
        next_token();
        n = node(S_DELETE, one(), NULL);
        return n;
    }
    return node(S_EXPR, expression(), NULL);
}

static Node *statement(void) {
    Node *n;
    if (is_op("{")) return block();
    if (token == T_WORD) {
        switch (token_number) {
        case W_IF:
            next_token();
            need("(");
            n = node(S_IF, expression(), NULL);
            skip_newlines();
            need(")");
            n->b = body();
            { /* an else may come after ; and new lines */
                const char *back = at;
                int line = line_of_program, was = token;
                char was_op[4];
                strcpy(was_op, op_text);
                skip_ends();
                if (is_word(W_ELSE)) {
                    next_token();
                    n->c = body();
                } else {
                    at = back;
                    line_of_program = line;
                    token = was;
                    strcpy(op_text, was_op);
                }
            }
            return n;
        case W_WHILE:
            next_token();
            need("(");
            n = node(S_WHILE, expression(), NULL);
            skip_newlines();
            need(")");
            n->b = body();
            return n;
        case W_DO:
            next_token();
            n = node(S_DO, NULL, body());
            skip_ends();
            if (!is_word(W_WHILE)) fail("a do without its while", NULL);
            next_token();
            need("(");
            n->a = expression();
            need(")");
            end_statement();
            return n;
        case W_FOR: {
            next_token();
            need("(");
            Node *first = NULL;
            if (!is_op(";")) {
                no_in = 1;
                first = simple();
                no_in = 0;
                if (is_word(W_IN)) {
                    next_token();
                    n = node(S_FORIN, first->a, variable(token_text));
                    next_token();
                    need(")");
                    n->c = body();
                    return n;
                }
            }
            n = node(S_FOR, first, NULL);
            need(";");
            skip_newlines();
            if (!is_op(";")) n->b = expression();
            need(";");
            skip_newlines();
            if (!is_op(")")) n->c = simple();
            need(")");
            n->d = body();
            return n;
        }
        case W_BREAK: case W_CONTINUE: case W_NEXT: case W_NEXTFILE:
            n = node(token_number == W_BREAK ? S_BREAK : token_number == W_CONTINUE ? S_CONTINUE : token_number == W_NEXT ? S_NEXT : S_NEXTFILE, NULL, NULL);
            next_token();
            end_statement();
            return n;
        case W_EXIT: case W_RETURN:
            n = node(token_number == W_EXIT ? S_EXIT : S_RETURN, NULL, NULL);
            next_token();
            if (token != T_NEWLINE && token != T_END && !is_op(";") && !is_op("}")) n->a = expression();
            end_statement();
            return n;
        }
    }
    n = simple();
    end_statement();
    return n;
}

static void read_program(const char *program) {
    Rule **to = &rules;
    at = program;
    next_token();
    for (skip_ends(); token != T_END; skip_ends()) {
        if (is_word(W_FUNCTION) || is_word(W_FUNC)) {
            next_token();
            if (token != T_NAME && token != T_CALL) fail("a function without a name", NULL);
            current_function = find_function(token_text);
            Function *f = &functions[current_function];
            if (f->defined) fail("this function is there twice", f->name);
            f->defined = 1;
            next_token();
            need("(");
            while (!is_op(")")) {
                if (token != T_NAME || f->params == 32) fail("the names behind the function make no sense", f->name);
                f->param_names[f->params] = must(malloc(strlen(token_text) + 1));
                strcpy(f->param_names[f->params++], token_text);
                next_token();
                if (!is_op(")")) need(",");
                skip_newlines();
            }
            next_token();
            skip_newlines();
            f->body = block();
            current_function = -1;
            continue;
        }
        Rule *r = must(calloc(1, sizeof(Rule)));
        if (is_word(W_BEGIN) || is_word(W_END)) {
            r->kind = is_word(W_BEGIN) ? 1 : 2;
            next_token();
            skip_newlines();
        } else if (!is_op("{")) {
            r->from = expression();
            if (accept(",")) {
                skip_newlines();
                r->to = expression();
            }
        }
        if (is_op("{")) r->body = block();
        *to = r;
        to = &r->next;
    }
    for (int i = 0; i < function_count; i++)
        if (!functions[i].defined) fail("there is no such function", functions[i].name);
}

/* ---------------------------------------------------------------- the line and its fields */

static Value *fields;         /* [0] is the whole line */
static int field_count, field_room, fields_ready = 1, line_ready = 1;

static void need_fields(int n) {
    if (n < field_room) return;
    int room = 2 * n + 32;
    fields = must(realloc(fields, (size_t)room * sizeof(Value)));
    memset(fields + field_room, 0, (size_t)(room - field_room) * sizeof(Value));
    field_room = room;
}

static Str *global_str(int which) { return to_str(globals[which].value); }

/* Cut s into pieces; `add` gets each. How many. */
static int cut_up(const char *s, size_t n, const Str *by, pattern *regex, void (*add)(int, const char *, size_t, void *), void *context) {
    int count = 0;
    if (!regex && by->n == 1 && by->s[0] == ' ') {
        size_t i = 0;
        for (;;) {
            while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) i++;
            if (i >= n) return count;
            size_t from = i;
            while (i < n && s[i] != ' ' && s[i] != '\t' && s[i] != '\n') i++;
            add(++count, s + from, i - from, context);
        }
    }
    if (!n) return 0;
    if (!regex && !by->n) {
        for (size_t i = 0; i < n; i++) add(++count, s + i, 1, context);
        return count;
    }
    size_t from = 0;
    if (!regex && by->n == 1 && by->s[0] != '\\') {
        for (;;) {
            const char *end = memchr(s + from, by->s[0], n - from);
            add(++count, s + from, end ? (size_t)(end - s) - from : n - from, context);
            if (!end) return count;
            from = (size_t)(end - s) + 1;
        }
    }
    static pattern *last;
    static Str *last_by;
    if (!regex) {
        if (!last_by || last_by->n != by->n || memcmp(last_by->s, by->s, by->n)) {
            pattern_free(last);
            str_drop(last_by);
            last = make_regex(by->s);
            last_by = str_new(by->s, by->n);
        }
        regex = last;
    }
    size_t look = 0;
    pattern_span m[PATTERN_GROUPS];
    while (pattern_find(regex, s, n, look, m)) {
        if (m[0].to == m[0].from) { /* (nothing parts nothing) */
            if ((look = (size_t)m[0].to + 1) > n) break;
            continue;
        }
        add(++count, s + from, (size_t)m[0].from - from, context);
        from = look = (size_t)m[0].to;
    }
    add(++count, s + from, n - from, context);
    return count;
}

static void add_field(int i, const char *s, size_t n, void *unused) {
    (void)unused;
    need_fields(i);
    drop(fields[i]);
    fields[i] = given(s, n);
}

static void set_global(int which, Value v) {
    drop(globals[which].value);
    globals[which].value = v;
}

static void make_fields(void) {
    if (fields_ready) return;
    fields_ready = 1;
    Str *by = global_str(V_FS), *line = to_str(fields[0]);
    field_count = cut_up(line->s, line->n, by, NULL, add_field, NULL);
    str_drop(by);
    str_drop(line);
    set_global(V_NF, number(field_count));
}

static void make_line(void) {
    if (line_ready) return;
    line_ready = 1;
    Str *by = global_str(V_OFS);
    Str **parts = must(malloc((size_t)(field_count + 1) * sizeof(Str *)));
    size_t n = 0;
    for (int i = 1; i <= field_count; i++) n += (parts[i] = to_str(fields[i]))->n + (i > 1 ? by->n : 0);
    Str *line = str_new(NULL, n);
    char *o = line->s;
    for (int i = 1; i <= field_count; i++) {
        if (i > 1) memcpy(o, by->s, by->n), o += by->n;
        memcpy(o, parts[i]->s, parts[i]->n);
        o += parts[i]->n;
        str_drop(parts[i]);
    }
    free(parts);
    str_drop(by);
    drop(fields[0]);
    fields[0] = given(line->s, n);
    str_drop(line);
}

static void set_line(Value v) {
    drop(fields[0]);
    fields[0] = v;
    fields_ready = 0;
    line_ready = 1;
}

static void set_field_count(int n) {
    make_fields();
    if (n < 0) n = 0;
    need_fields(n);
    for (int i = field_count + 1; i <= n; i++) drop(fields[i]), fields[i] = (Value){0};
    field_count = n;
    line_ready = 0;
}

static Value get_field(int i) {
    if (i < 0) fail("there are no fields before $0", NULL);
    if (!i) {
        make_line();
        return keep(fields[0]);
    }
    make_fields();
    return i > field_count ? (Value){0} : keep(fields[i]);
}

/* ---------------------------------------------------------------- files and programs */

typedef struct {
    char *name;
    int kind;                 /* '>' a file written, '|' a program written to, '<' a file read, 'g' a program read */
    int fd, pid;
    char *out;
    size_t out_len;
    line_reader in;
} Stream;
static Stream streams[64];
static int stream_count;
static char main_out[32768];
static size_t main_len;

static void flush_main(void) {
    if (main_len) fd_write(1, main_out, main_len);
    main_len = 0;
}
static void flush_stream(Stream *s) {
    if (s->out_len) fd_write(s->fd, s->out, s->out_len);
    s->out_len = 0;
}
static void emit(Stream *s, const char *data, size_t n) {
    char *to = s ? s->out : main_out;
    size_t *len = s ? &s->out_len : &main_len;
    if (*len + n > sizeof(main_out)) {
        if (s) flush_stream(s);
        else flush_main();
        if (n > sizeof(main_out)) {
            fd_write(s ? s->fd : 1, data, n);
            return;
        }
    }
    memcpy(to + *len, data, n);
    *len += n;
}

static int close_stream(int i) {
    Stream *s = &streams[i];
    int code = 0;
    if (s->kind == '>' || s->kind == '|') {
        flush_stream(s);
        free(s->out);
        if (s->fd > 2) code = close(s->fd);
    } else lines_close(&s->in);
    if (s->pid > 0) code = wait(s->pid);
    free(s->name);
    streams[i] = streams[--stream_count];
    return code;
}

static int start_shell(const char *command, int in, int out) {
    char *args[] = {"sh", "-c", (char *)command, NULL};
    return spawn_args(args, in, out, 2);
}

/* NULL: it cannot be opened. */
static Stream *stream(const char *name, int kind, int append) {
    for (int i = 0; i < stream_count; i++)
        if (streams[i].kind == kind && !strcmp(streams[i].name, name)) return &streams[i];
    if (stream_count == 64) fail("too many files are open", name);
    Stream *s = &streams[stream_count];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    int fds[2];
    flush_main();
    if (kind == '>') {
        s->fd = !strcmp(name, "/dev/stdout") || !strcmp(name, "-") ? 1 : !strcmp(name, "/dev/stderr") ? 2 : open(name, append ? OPEN_APPEND : OPEN_WRITE);
        if (s->fd < 0) return NULL;
    } else if (kind == '<') {
        if (strcmp(name, "-") && file_stat(name, NULL, NULL) != 0) return NULL;
        if (lines_open(&s->in, name) != 0) return NULL;
    } else {
        if (pipe(fds) != 0) return NULL;
        int mine = kind == '|';
        s->pid = start_shell(name, mine ? fds[0] : 0, mine ? 1 : fds[1]);
        close(fds[!mine]);
        if (mine) s->fd = fds[1];
        else s->in.fd = fds[0];
        if (s->pid < 0) return NULL;
    }
    if (kind == '>' || kind == '|') s->out = must(malloc(sizeof(main_out)));
    s->name = must(malloc(strlen(name) + 1));
    strcpy(s->name, name);
    stream_count++;
    return s;
}

/* One record, as RS says. 1, or 0 at the end. */
static int read_record(line_reader *r, Value *v) {
    char *line;
    size_t len;
    Str *rs = global_str(V_RS);
    int found = 0;
    if (rs->n == 1 && rs->s[0] == '\n') {
        found = lines_next(r, &line, &len) != 0;
        if (found) *v = given(line, len);
        str_drop(rs);
        return found;
    }
    /* Anything else: the rest of the file is read whole, and records are cut from it. */
    if (!r->ended) {
        while (!r->ended) {
            if (r->room < r->have + 65537) r->data = must(realloc(r->data, r->room = 2 * r->room + 131072));
            i64 n = read(r->fd, r->data + r->have, r->room - r->have - 1);
            if (n <= 0) r->ended = 1;
            else r->have += (size_t)n;
        }
        r->data[r->have] = 0;
    }
    pattern *p = NULL;
    if (!rs->n) {
        while (r->at < r->have && r->data[r->at] == '\n') r->at++;
        p = make_regex("\n\n+");
    } else if (rs->n > 1) p = make_regex(rs->s);
    if (r->at < r->have) {
        char *from = r->data + r->at;
        size_t left = r->have - r->at, n = left, skip = 0;
        pattern_span m[PATTERN_GROUPS];
        if (p) {
            if (pattern_find(p, from, left, 0, m) && m[0].to > m[0].from) n = (size_t)m[0].from, skip = (size_t)(m[0].to - m[0].from);
        } else {
            char *end = memchr(from, rs->s[0], left);
            if (end) n = (size_t)(end - from), skip = 1;
        }
        r->at += n + skip;
        if (r->at >= r->have && !skip && n && from[n - 1] == '\n') n--; /* (the last newline of the file) */
        *v = given(from, n);
        found = n || r->at < r->have || skip;
        if (!found) drop(*v);
    }
    pattern_free(p);
    str_drop(rs);
    return found;
}

static line_reader main_in;
static int main_open, argument = 1, any_file;

static void assign_from_argument(const char *a) {
    const char *equals = strchr(a, '=');
    char name[200];
    snprintf(name, sizeof(name), "%.*s", (int)(equals - a), a);
    char *s = must(malloc(strlen(equals) + 1)), *o = s;
    for (const char *p = equals + 1; *p;) {
        if (*p == '\\' && p[1]) p++, *o++ = (char)escape(&p);
        else *o++ = *p++;
    }
    int which = find_global(name);
    set_global(which, given(s, (size_t)(o - s)));
    free(s);
}

static int is_assignment(const char *a) {
    if (!letter(*a)) return 0;
    while (letter(*a) || digit(*a)) a++;
    return *a == '=';
}

static void add_to(int which, double by) { set_global(which, number(to_num(globals[which].value) + by)); }

static int status;

static int next_main(Value *v) {
    for (;;) {
        if (!main_open) {
            const char *name = NULL;
            int argc = (int)to_num(globals[V_ARGC].value);
            while (argument < argc && !name) {
                char key[16];
                snprintf(key, sizeof(key), "%d", argument++);
                Str *k = str_new(key, strlen(key));
                Item *it = *slot_of(globals[V_ARGV].table, k);
                str_drop(k);
                if (!it) continue;
                Str *s = to_str(it->value);
                if (is_assignment(s->s)) assign_from_argument(s->s);
                else if (s->n) name = s->s; /* (kept: FILENAME needs it) */
            }
            if (!name) {
                if (any_file) return 0;
                name = "-";
            }
            any_file = 1;
            if ((strcmp(name, "-") && file_stat(name, NULL, NULL) != 0) || lines_open(&main_in, name) != 0) {
                flush_main();
                eprintf("awk: %s: no such file\n", name);
                status = 2;
                continue;
            }
            main_open = 1;
            set_global(V_FILENAME, text_of(strcmp(name, "-") ? name : ""));
            set_global(V_FNR, number(0));
        }
        if (read_record(&main_in, v)) {
            add_to(V_NR, 1);
            add_to(V_FNR, 1);
            return 1;
        }
        lines_close(&main_in);
        main_open = 0;
    }
}

/* ---------------------------------------------------------------- running it */

typedef struct Frame {
    Value values[32];
    Table *tables[32];
    char own[32];             /* the table was made here */
    struct Frame *up;
    Node *passed[32];         /* a variable that was still nothing: it may become a table in here */
} Frame;
static Frame *frame;
static int depth;
static Value returned;
static u64 random_state = 1;
static double last_seed;

enum { GO_ON, BREAKS, CONTINUES, NEXTS, NEXT_FILES, EXITS, RETURNS };

static Value eval(Node *n);

static Table *table_of(Node *n) {
    if (n->kind == X_GLOBAL) {
        if (!globals[n->op].table) globals[n->op].table = table_new();
        return globals[n->op].table;
    }
    if (n->kind != X_LOCAL) fail("this is no table", NULL);
    Frame *f = frame;
    if (!f->tables[n->op]) {
        if (f->passed[n->op]) { /* made here, but it belongs to who called */
            Frame *here = frame;
            Node *theirs = f->passed[n->op];
            frame = f->up;
            Table *t = table_of(theirs);
            frame = here;
            return f->tables[n->op] = t;
        }
        f->tables[n->op] = table_new();
        f->own[n->op] = 1;
    }
    return f->tables[n->op];
}

static Str *key_of(Node *list) {
    Value v = eval(list);
    Str *key = to_str(v);
    drop(v);
    for (Node *n = list->next; n; n = n->next) {
        Str *by = global_str(V_SUBSEP);
        v = eval(n);
        Str *more = to_str(v), *all = str_new(NULL, key->n + by->n + more->n);
        memcpy(all->s, key->s, key->n);
        memcpy(all->s + key->n, by->s, by->n);
        memcpy(all->s + key->n + by->n, more->s, more->n);
        drop(v);
        str_drop(key), str_drop(by), str_drop(more);
        key = all;
    }
    return key;
}

/* v goes in there (and is not dropped by the caller). */
static void assign(Node *to, Value v) {
    switch (to->kind) {
    case X_GLOBAL:
        set_global(to->op, v);
        if (to->op == V_NF) set_field_count((int)to_num(v));
        return;
    case X_LOCAL:
        drop(frame->values[to->op]);
        frame->values[to->op] = v;
        return;
    case X_INDEX: {
        Str *key = key_of(to->b);
        Value *at_ = table_get(table_of(to->a), key);
        drop(*at_);
        *at_ = v;
        str_drop(key);
        return;
    }
    case X_FIELD: {
        Value w = eval(to->a);
        int i = (int)to_num(w);
        drop(w);
        if (i < 0) fail("there are no fields before $0", NULL);
        if (!i) {
            Str *s = to_str(v);
            drop(v);
            set_line(given(s->s, s->n));
            str_drop(s);
            return;
        }
        make_fields();
        if (i > field_count) {
            set_field_count(i);
            set_global(V_NF, number(i));
        }
        drop(fields[i]);
        fields[i] = v;
        line_ready = 0;
        return;
    }
    default: fail("only a variable can be given a value", NULL);
    }
}

static int compare(Value a, Value b) {
    if ((!a.is || a.is & NUM) && (!b.is || b.is & NUM) && !(a.is == STR) && !(b.is == STR)) {
        double x = to_num(a), y = to_num(b);
        return (x > y) - (x < y);
    }
    Str *x = to_str(a), *y = to_str(b);
    size_t n = x->n < y->n ? x->n : y->n;
    int c = memcmp(x->s, y->s, n);
    if (!c) c = (x->n > y->n) - (x->n < y->n);
    str_drop(x), str_drop(y);
    return c;
}

/* The pattern a node stands for; texts used as patterns are kept made. */
static pattern *regex_of(Node *n) {
    while (n->kind == X_LIST && n->op) n = n->a;
    if (n->kind == X_REGEX) return n->regex;
    static struct {
        Str *s;
        pattern *p;
    } made[64];
    Value v = eval(n);
    Str *s = to_str(v);
    drop(v);
    int i = (int)(hash(s) & 63);
    if (!made[i].s || made[i].s->n != s->n || memcmp(made[i].s->s, s->s, s->n)) {
        str_drop(made[i].s);
        pattern_free(made[i].p);
        made[i].p = make_regex(s->s);
        made[i].s = str_keep(s);
    }
    str_drop(s);
    return made[i].p;
}

static double power_of(double x, double y) {
    if (y == (double)(int)y && y >= 0 && y < 1024) {
        double r = 1;
        for (int n = (int)y; n; n >>= 1, x *= x)
            if (n & 1) r *= x;
        return r;
    }
    return pow(x, y);
}

static double calculate(int op, double x, double y) {
    switch (op) {
    case '+': return x + y;
    case '-': return x - y;
    case '*': return x * y;
    case '/': case '%':
        if (!y) fail("division by zero", NULL);
        return op == '/' ? x / y : fmod(x, y);
    default: return power_of(x, y);
    }
}

typedef struct {
    char *s;
    size_t n, room;
} Text;
static void add_text(Text *t, const char *s, size_t n) {
    if (t->n + n + 1 > t->room) t->s = must(realloc(t->s, t->room = 2 * (t->n + n) + 128));
    memcpy(t->s + t->n, s, n);
    t->s[t->n += n] = 0;
}

static Str *format(Node *args) {
    Value f = eval(args);
    Str *how = to_str(f);
    drop(f);
    Node *next = args->next;
    Text t = {0};
    add_text(&t, "", 0);
    for (const char *p = how->s; *p;) {
        if (*p != '%') {
            size_t n = 0;
            while (p[n] && p[n] != '%') n++;
            add_text(&t, p, n);
            p += n;
            continue;
        }
        if (p[1] == '%') {
            add_text(&t, "%", 1);
            p += 2;
            continue;
        }
        char spec[80] = "%";
        size_t n = 1;
        for (p++; *p && strchr("-+ #0123456789.*", *p); p++) {
            if (*p == '*') {
                Value v = next ? eval(next) : number(0);
                if (next) next = next->next;
                if (n < 50) n += (size_t)snprintf(spec + n, sizeof(spec) - n, "%d", (int)to_num(v));
                drop(v);
            } else if (n < 50) spec[n++] = *p;
        }
        while (*p == 'l' || *p == 'h') p++;
        char kind = *p ? *p++ : 0;
        if (!kind) break;
        Value v = next ? eval(next) : (Value){0};
        if (next) next = next->next;
        char small[512];
        if (kind == 's') {
            Str *s = to_str(v);
            strcpy(spec + n, "s");
            if (n == 1) add_text(&t, s->s, s->n);
            else {
                int size = snprintf(small, sizeof(small), spec, s->s);
                char *big = size < (int)sizeof(small) ? NULL : must(malloc((size_t)size + 1));
                if (big) snprintf(big, (size_t)size + 1, spec, s->s);
                add_text(&t, big ? big : small, (size_t)size);
                free(big);
            }
            str_drop(s);
        } else if (kind == 'c') {
            char one_[5] = "";
            if ((v.is & NUM) && !(v.is & STR)) {
                unsigned c = (unsigned)v.num;
                if (c < 256) one_[0] = (char)c;
            } else if (v.is & STR) one_[0] = v.str->s[0];
            strcpy(spec + n, "s");
            snprintf(small, sizeof(small), spec, one_);
            add_text(&t, small, strlen(small));
        } else if (strchr("diouxX", kind)) {
            double d = to_num(v);
            spec[n] = spec[n + 1] = 'l';
            spec[n + 2] = kind == 'i' ? 'd' : kind;
            spec[n + 3] = 0;
            snprintf(small, sizeof(small), spec, d >= 9.2e18 ? 0x7FFFFFFFFFFFFFFFll : d <= -9.2e18 ? -0x7FFFFFFFFFFFFFFFll - 1 : (i64)d);
            add_text(&t, small, strlen(small));
        } else if (strchr("feEgG", kind)) {
            spec[n] = kind;
            spec[n + 1] = 0;
            snprintf(small, sizeof(small), spec, to_num(v));
            add_text(&t, small, strlen(small));
        } else fail("printf does not know this", spec);
        drop(v);
    }
    str_drop(how);
    Str *s = str_new(t.s, t.n);
    free(t.s);
    return s;
}

static Value substitute(Node *args, int everywhere) {
    if (!args || !args->next) fail("sub and gsub need a pattern and a text", NULL);
    static Node whole_line, zero;
    whole_line.kind = X_FIELD, whole_line.a = &zero, zero.kind = X_NUM, zero.value = number(0);
    pattern *p = regex_of(args);
    Value v = eval(args->next);
    Str *by = to_str(v);
    drop(v);
    Node *where = args->next->next ? args->next->next : &whole_line;
    v = eval(where);
    Str *s = to_str(v);
    drop(v);
    Text t = {0};
    pattern_span m[PATTERN_GROUPS];
    size_t from = 0, copied = 0;
    i64 last_end = -1;
    int count = 0;
    while (from <= s->n && pattern_find(p, s->s, s->n, from, m)) {
        size_t a = (size_t)m[0].from, b = (size_t)m[0].to;
        if (a == b && (i64)a == last_end) {
            from = a + 1;
            continue;
        }
        last_end = (i64)b;
        count++;
        add_text(&t, s->s + copied, a - copied);
        for (size_t i = 0; i < by->n; i++) {
            if (by->s[i] == '\\' && i + 1 < by->n && (by->s[i + 1] == '&' || by->s[i + 1] == '\\')) add_text(&t, by->s + ++i, 1);
            else if (by->s[i] == '&') add_text(&t, s->s + a, b - a);
            else add_text(&t, by->s + i, 1);
        }
        copied = b;
        from = a == b ? b + 1 : b;
        if (!everywhere) break;
    }
    if (count) {
        add_text(&t, s->s + copied, s->n - copied);
        assign(where, text(str_new(t.s, t.n)));
    }
    free(t.s);
    str_drop(s), str_drop(by);
    return number(count);
}

static void add_piece(int i, const char *s, size_t n, void *table) {
    char key[16];
    snprintf(key, sizeof(key), "%d", i);
    Str *k = str_new(key, strlen(key));
    *table_get(table, k) = given(s, n);
    str_drop(k);
}

/* The byte that is `count` characters after `from`. */
static size_t byte_of(const Str *s, size_t from, i64 count) {
    unsigned code;
    while (count-- > 0 && from < s->n) from += (size_t)utf8_get(s->s + from, (i64)(s->n - from), &code);
    return from;
}

static Value builtin(Node *n) {
    Node *args = n->a;
    int count = 0;
    for (Node *a = args; a; a = a->next) count++;
    static const char NEED[] = {0, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 0, 0, 0};
    if (count < NEED[n->op]) fail("something is missing behind", BUILTINS[n->op]);
    if (n->op == F_LENGTH && args && (args->kind == X_GLOBAL || args->kind == X_LOCAL)) {
        Table *t = args->kind == X_GLOBAL ? globals[args->op].table : frame->tables[args->op];
        if (t) return number(t->count);
    }
    if (n->op == F_SUB || n->op == F_GSUB) return substitute(args, n->op == F_GSUB);
    if (n->op == F_SPRINTF) return text(format(args));
    Value a = n->op == F_SPLIT || !args ? (Value){0} : eval(args), b;
    if (n->op == F_LENGTH && !args) a = get_field(0);
    Str *s = NULL, *t = NULL;
    double x = 0;
    Value r = {0};
    switch (n->op) {
    case F_LENGTH: s = to_str(a); r = number((double)text_length(s->s, (i64)s->n)); break;
    case F_SUBSTR: {
        s = to_str(a);
        b = eval(args->next);
        double from = to_num(b), len = 1e18;
        drop(b);
        if (args->next->next) {
            b = eval(args->next->next);
            len = to_num(b);
            drop(b);
        }
        /* (rounded, as POSIX wants it) */
        double begin = (double)(i64)(from + (from < 0 ? -0.5 : 0.5)), end = len >= 1e17 ? 1e18 : begin + (double)(i64)(len + (len < 0 ? -0.5 : 0.5));
        if (begin < 1) begin = 1;
        if (end > (double)s->n + 1) end = (double)s->n + 1;
        if (end > begin) { /* (counted in characters) */
            size_t first = byte_of(s, 0, (i64)begin - 1), last = byte_of(s, first, (i64)(end - begin));
            r = text(str_new(s->s + first, last - first));
        } else r = text(str_new("", 0));
        break;
    }
    case F_INDEX: {
        s = to_str(a);
        b = eval(args->next);
        t = to_str(b);
        drop(b);
        for (size_t i = 0; i + t->n <= s->n && !x; i++)
            if (!memcmp(s->s + i, t->s, t->n)) x = (double)text_length(s->s, (i64)i) + 1;
        r = number(x);
        break;
    }
    case F_SPLIT: {
        a = eval(args);
        s = to_str(a);
        Table *table = table_of(args->next);
        Node *by = args->next->next;
        Str *sep = NULL;
        if (by && by->kind != X_REGEX) {
            b = eval(by);
            sep = to_str(b);
            drop(b);
        } else if (!by) sep = global_str(V_FS);
        table_clear(table);
        r = number(cut_up(s->s, s->n, sep, by && by->kind == X_REGEX ? by->regex : NULL, add_piece, table));
        str_drop(sep);
        break;
    }
    case F_MATCH: {
        s = to_str(a);
        pattern_span m[PATTERN_GROUPS];
        int found = pattern_find(regex_of(args->next), s->s, s->n, 0, m);
        double first = found ? (double)text_length(s->s, m[0].from) + 1 : 0;
        set_global(V_RSTART, number(first));
        set_global(V_RLENGTH, number(found ? (double)text_length(s->s + m[0].from, m[0].to - m[0].from) : -1));
        r = number(first);
        break;
    }
    case F_SIN: r = number(sin(to_num(a))); break;
    case F_COS: r = number(cos(to_num(a))); break;
    case F_ATAN2:
        b = eval(args->next);
        r = number(atan2(to_num(a), to_num(b)));
        drop(b);
        break;
    case F_EXP: r = number(exp(to_num(a))); break;
    case F_LOG: r = number(log(to_num(a))); break;
    case F_SQRT: r = number(sqrt(to_num(a))); break;
    case F_INT: x = to_num(a); r = number(x < 9e18 && x > -9e18 ? (double)(i64)x : x); break;
    case F_RAND:
        random_state = random_state * 6364136223846793005ull + 1442695040888963407ull;
        r = number((double)(random_state >> 11) / 9007199254740992.0);
        break;
    case F_SRAND:
        r = number(last_seed);
        last_seed = args ? to_num(a) : (double)time_now();
        random_state = (u64)(i64)last_seed * 2654435761u + 1;
        break;
    case F_TOLOWER: case F_TOUPPER:
        s = to_str(a);
        {
            i64 made;
            char *other = must(text_to_case(s->s, (i64)s->n, n->op == F_TOUPPER, &made));
            t = str_new(other, (size_t)made);
            free(other);
        }
        r = text(str_keep(t));
        break;
    case F_SYSTEM: {
        s = to_str(a);
        flush_main();
        for (int i = 0; i < stream_count; i++)
            if (streams[i].out) flush_stream(&streams[i]);
        int pid = start_shell(s->s, 0, 1);
        if (pid > 0) set_foreground(&pid, 1);
        r = number(pid < 0 ? 127 : wait(pid));
        break;
    }
    case F_CLOSE: {
        s = to_str(a);
        int code = -1;
        for (int i = stream_count - 1; i >= 0; i--)
            if (!strcmp(streams[i].name, s->s)) code = close_stream(i);
        r = number(code);
        break;
    }
    case F_FFLUSH:
        flush_main();
        for (int i = 0; i < stream_count; i++)
            if (streams[i].out) flush_stream(&streams[i]);
        r = number(0);
        break;
    case F_SYSTIME: r = number((double)time_now()); break;
    case F_STRFTIME: { /* only the plain form: 2027-01-31 12:00:00 */
        char when[20];
        u64 seconds = time_now();
        if (args && args->next) {
            b = eval(args->next);
            seconds = (u64)to_num(b);
            drop(b);
        }
        format_time((u64)((i64)seconds + 60 * time_zone_minutes()), when);
        r = text_of(when);
        break;
    }
    }
    drop(a);
    str_drop(s), str_drop(t);
    return r;
}

static int run(Node *n);

static Value call(Node *n) {
    Function *f = &functions[n->op];
    if (depth > 2000) fail("the functions call each other without end", f->name);
    Frame *next = must(calloc(1, sizeof(Frame)));
    next->up = frame;
    int i = 0;
    for (Node *a = n->a; a; a = a->next, i++) {
        if (i >= f->params) fail("too much is given to the function", f->name);
        if (a->kind == X_GLOBAL && globals[a->op].table) next->tables[i] = globals[a->op].table;
        else if (a->kind == X_LOCAL && frame->tables[a->op]) next->tables[i] = frame->tables[a->op];
        else {
            next->values[i] = eval(a);
            if (!next->values[i].is && (a->kind == X_GLOBAL || a->kind == X_LOCAL)) next->passed[i] = a;
        }
    }
    frame = next;
    depth++;
    drop(returned);
    returned = (Value){0};
    run(f->body);
    depth--;
    for (i = 0; i < f->params; i++) {
        drop(next->values[i]);
        if (next->own[i]) table_free(next->tables[i]);
    }
    frame = next->up;
    free(next);
    Value v = returned;
    returned = (Value){0};
    return v;
}

static Value get_line(Node *n) {
    Value line = {0};
    int found;
    if (!n->op) {
        found = next_main(&line);
    } else {
        Value v = eval(n->b);
        Str *name = to_str(v);
        drop(v);
        Stream *s = stream(name->s, n->op == '<' ? '<' : 'g', 0);
        str_drop(name);
        if (!s) return number(-1);
        found = read_record(&s->in, &line);
        if (found && n->op == '|') add_to(V_NR, 1);
    }
    if (!found) return number(0);
    if (n->a) assign(n->a, line);
    else set_line(line);
    return number(1);
}

static Value eval(Node *n) {
    Value a, b, r;
    double x, y;
    int c;
    switch (n->kind) {
    case X_NUM: case X_STR: return keep(n->value);
    case X_REGEX: {
        a = get_field(0);
        Str *s = to_str(a);
        c = pattern_find(n->regex, s->s, s->n, 0, NULL);
        str_drop(s);
        drop(a);
        return number(c);
    }
    case X_GLOBAL:
        if (n->op == V_NF) make_fields();
        return keep(globals[n->op].value);
    case X_LOCAL: return keep(frame->values[n->op]);
    case X_FIELD:
        a = eval(n->a);
        c = (int)to_num(a);
        drop(a);
        return get_field(c);
    case X_INDEX: {
        Str *key = key_of(n->b);
        r = keep(*table_get(table_of(n->a), key));
        str_drop(key);
        return r;
    }
    case X_LIST: return eval(n->a);
    case X_ASSIGN:
        if (n->op == '=') {
            r = eval(n->b);
            assign(n->a, keep(r));
            return r;
        }
        b = eval(n->b);
        y = to_num(b);
        a = eval(n->a);
        r = number(calculate(n->op, to_num(a), y));
        drop(a), drop(b);
        assign(n->a, r);
        return r;
    case X_PRE: case X_POST:
        a = eval(n->a);
        x = to_num(a);
        drop(a);
        assign(n->a, number(x + n->op));
        return number(n->kind == X_PRE ? x + n->op : x);
    case X_COND:
        a = eval(n->a);
        c = is_true(a);
        drop(a);
        return eval(c ? n->b : n->c);
    case X_AND: case X_OR:
        a = eval(n->a);
        c = is_true(a);
        drop(a);
        if (c == (n->kind == X_OR)) return number(c);
        b = eval(n->b);
        c = is_true(b);
        drop(b);
        return number(c);
    case X_NOT:
        a = eval(n->a);
        c = !is_true(a);
        drop(a);
        return number(c);
    case X_MINUS: case X_PLUS:
        a = eval(n->a);
        x = to_num(a);
        drop(a);
        return number(n->kind == X_MINUS ? -x : x);
    case X_MATCH: case X_NOMATCH: {
        a = eval(n->a);
        Str *s = to_str(a);
        c = pattern_find(regex_of(n->b), s->s, s->n, 0, NULL);
        str_drop(s);
        drop(a);
        return number(c == (n->kind == X_MATCH));
    }
    case X_IN: {
        Str *key = key_of(n->b);
        c = *slot_of(table_of(n->a), key) != NULL;
        str_drop(key);
        return number(c);
    }
    case X_LESS: case X_LEQ: case X_EQ: case X_NEQ: case X_MORE: case X_GEQ: {
        a = eval(n->a);
        b = eval(n->b);
        c = compare(a, b);
        drop(a), drop(b);
        int is[] = {c < 0, c <= 0, c == 0, c != 0, c > 0, c >= 0};
        return number(is[n->kind - X_LESS]);
    }
    case X_JOIN: {
        a = eval(n->a);
        b = eval(n->b);
        Str *s = to_str(a), *t = to_str(b), *all = str_new(NULL, s->n + t->n);
        memcpy(all->s, s->s, s->n);
        memcpy(all->s + s->n, t->s, t->n);
        str_drop(s), str_drop(t);
        drop(a), drop(b);
        return text(all);
    }
    case X_ADD: case X_SUB: case X_MUL: case X_DIV: case X_MOD: case X_POW:
        a = eval(n->a);
        b = eval(n->b);
        x = to_num(a), y = to_num(b);
        drop(a), drop(b);
        return number(calculate("+-*/%^"[n->kind - X_ADD], x, y));
    case X_CALL: return call(n);
    case X_BUILTIN: return builtin(n);
    case X_GETLINE: return get_line(n);
    }
    return (Value){0};
}

static int test(Node *n) {
    Value v = eval(n);
    int yes = is_true(v);
    drop(v);
    return yes;
}

static int print(Node *n) {
    Stream *to = NULL;
    Text t = {0};
    if (n->kind == S_PRINTF) {
        if (!n->a) fail("printf without anything", NULL);
        Str *s = format(n->a);
        add_text(&t, s->s, s->n);
        str_drop(s);
    } else {
        Str *by = global_str(V_OFS), *end = global_str(V_ORS);
        if (!n->a) {
            Value v = get_field(0);
            Str *s = to_str(v);
            add_text(&t, s->s, s->n);
            str_drop(s);
            drop(v);
        }
        for (Node *a = n->a; a; a = a->next) {
            Value v = eval(a), f = globals[V_OFMT].value;
            Str *s = (v.is & STR) || !v.is ? to_str(v) : num_to_str(v.num, f.is & STR ? f.str->s : "%.6g");
            add_text(&t, s->s, s->n);
            if (a->next) add_text(&t, by->s, by->n);
            str_drop(s);
            drop(v);
        }
        add_text(&t, end->s, end->n);
        str_drop(by), str_drop(end);
    }
    if (n->op) {
        Value v = eval(n->b);
        Str *name = to_str(v);
        to = stream(name->s, n->op == '|' ? '|' : '>', n->op == 'a');
        if (!to) fail("this cannot be written", name->s);
        str_drop(name);
        drop(v);
    }
    emit(to, t.s, t.n);
    if (to && to->fd == 2) flush_stream(to);
    free(t.s);
    return GO_ON;
}

static int run(Node *n) {
    int r;
    switch (n->kind) {
    case S_EXPR: drop(eval(n->a)); return GO_ON;
    case S_PRINT: case S_PRINTF: return print(n);
    case S_BLOCK:
        for (Node *s = n->a; s; s = s->next)
            if ((r = run(s)) != GO_ON) return r;
        return GO_ON;
    case S_IF:
        if (test(n->a)) return run(n->b);
        return n->c ? run(n->c) : GO_ON;
    case S_WHILE: case S_DO:
        if (n->kind == S_WHILE && !test(n->a)) return GO_ON;
        do {
            r = run(n->b);
            if (r == BREAKS) return GO_ON;
            if (r > CONTINUES) return r;
        } while (test(n->a));
        return GO_ON;
    case S_FOR:
        if (n->a) run(n->a);
        while (!n->b || test(n->b)) {
            r = run(n->d);
            if (r == BREAKS) return GO_ON;
            if (r > CONTINUES) return r;
            if (n->c) run(n->c);
        }
        return GO_ON;
    case S_FORIN: {
        Table *t = table_of(n->b);
        int count = 0;
        Str **keys = must(malloc((size_t)(t->count + 1) * sizeof(Str *)));
        for (int i = 0; i < t->room; i++)
            for (Item *it = t->slots[i]; it; it = it->next) keys[count++] = str_keep(it->key);
        r = GO_ON;
        for (int i = 0; i < count; i++) {
            if (r <= CONTINUES && r != BREAKS && *slot_of(t, keys[i])) {
                assign(n->a, given(keys[i]->s, keys[i]->n));
                r = run(n->c);
            }
            str_drop(keys[i]);
        }
        free(keys);
        return r <= CONTINUES ? GO_ON : r;
    }
    case S_DELETE:
        if (n->a->kind == X_INDEX) {
            Str *key = key_of(n->a->b);
            table_delete(table_of(n->a->a), key);
            str_drop(key);
        } else table_clear(table_of(n->a));
        return GO_ON;
    case S_NEXT: return NEXTS;
    case S_NEXTFILE: return NEXT_FILES;
    case S_BREAK: return BREAKS;
    case S_CONTINUE: return CONTINUES;
    case S_EXIT:
        if (n->a) {
            Value v = eval(n->a);
            status = (int)to_num(v);
            drop(v);
        }
        return EXITS;
    case S_RETURN: {
        Value v = n->a ? eval(n->a) : (Value){0};
        drop(returned);
        returned = v;
        return RETURNS;
    }
    }
    return GO_ON;
}

static int run_rules(int kind) {
    static Node print_line = {.kind = S_PRINT};
    for (Rule *r = rules; r; r = r->next) {
        if (r->kind != kind) continue;
        if (r->from) {
            if (!r->in_range && !test(r->from)) continue;
            if (r->to) r->in_range = !test(r->to);
        }
        int how = run(r->body ? r->body : &print_line);
        if (how >= NEXTS) return how;
    }
    return GO_ON;
}

int main(int argc, char **argv) {
    static const char *const NAMES[] = {"", "NF", "NR", "FNR", "FS", "OFS", "ORS", "RS", "FILENAME", "SUBSEP", "RSTART", "RLENGTH", "CONVFMT", "OFMT", "ENVIRON", "ARGC", "ARGV"};
    global_count = 1;
    globals = must(calloc((size_t)(global_room = 64), sizeof(Global)));
    globals[0].name = "";
    for (int i = 1; i < V_COUNT; i++) find_global(NAMES[i]);
    set_global(V_FS, text_of(" ")), set_global(V_OFS, text_of(" "));
    set_global(V_ORS, text_of("\n")), set_global(V_RS, text_of("\n"));
    set_global(V_SUBSEP, text_of("\034"));
    set_global(V_CONVFMT, text_of("%.6g")), set_global(V_OFMT, text_of("%.6g"));
    set_global(V_NR, number(0)), set_global(V_FNR, number(0)), set_global(V_NF, number(0));
    need_fields(1);
    fields[0] = text_of("");
    Text program = {0};
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        char c = argv[i][1];
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        char *word = argv[i][2] ? argv[i] + 2 : i + 1 < argc ? argv[++i] : NULL;
        if (!word || !strchr("Fvf", c)) {
            eprintf("usage: awk [-F SEPARATOR] [-v NAME=VALUE] [-f FILE | PROGRAM] [files]\n");
            return 2;
        }
        if (c == 'F') {
            char set[300];
            snprintf(set, sizeof(set), "FS=%s", strcmp(word, "t") ? word : "\\t");
            assign_from_argument(set);
        } else if (c == 'v') {
            if (!is_assignment(word)) fail("-v wants NAME=VALUE", word);
            assign_from_argument(word);
        } else {
            size_t len;
            char *s = read_all(strcmp(word, "-") ? word : NULL, &len);
            if (!s) {
                eprintf("awk: %s: no such file\n", word);
                return 2;
            }
            add_text(&program, s, len);
            add_text(&program, "\n", 1);
        }
    }
    if (!program.s) {
        if (i >= argc) {
            eprintf("usage: awk [-F SEPARATOR] [-v NAME=VALUE] [-f FILE | PROGRAM] [files]\n");
            return 2;
        }
        add_text(&program, argv[i], strlen(argv[i]));
        i++;
    }
    Table *t = globals[V_ARGV].table = table_new();
    add_piece(0, "awk", 3, t);
    int count = 1;
    for (; i < argc; i++) add_piece(count++, argv[i], strlen(argv[i]), t);
    set_global(V_ARGC, number(count));
    t = globals[V_ENVIRON].table = table_new();
    static char entry[65536];
    for (int k = 0; env_entry(k, entry, sizeof(entry)) >= 0; k++) {
        char *equals = strchr(entry, '=');
        if (!equals) continue;
        Str *key = str_new(entry, (size_t)(equals - entry));
        *table_get(t, key) = given(equals + 1, strlen(equals + 1));
        str_drop(key);
    }
    read_program(program.s);
    line_of_program = 0;
    int how = run_rules(1), has_rest = 0;
    for (Rule *r = rules; r; r = r->next) has_rest |= r->kind != 1;
    Value line;
    while (how != EXITS && has_rest && next_main(&line)) {
        set_line(line);
        how = run_rules(0);
        if (how == NEXT_FILES) {
            lines_close(&main_in);
            main_open = 0;
        }
    }
    int before = status;
    if (run_rules(2) != EXITS) status = before;
    flush_main();
    while (stream_count) close_stream(stream_count - 1);
    return status & 255;
}
