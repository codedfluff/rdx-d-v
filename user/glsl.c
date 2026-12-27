/* glsl.c - the compiler for shaders; see glsl.h. The text becomes tokens
   (the preprocessor's work is done there), and the tokens are turned into
   instructions as they are read; only expressions become a tree first. A
   function is read again for every call. In the end what is not needed goes,
   and the many registers become few. */
#include "glsl.h"
#include "glsl_run.h"

double atof(const char *s);

/* ---- what is known while compiling ---- */

enum { T_END, T_NAME, T_INT, T_UINT, T_FLOAT, T_OP };
typedef struct {
    unsigned char kind, bol;            /* first of its line */
    short op;                           /* '+', or two or three of them: OP2('+', '=') */
    int line, id;                       /* id: which name */
    unsigned v;                         /* a number's bits */
} Tok;
#define OP2(a, b) ((a) | (b) << 7)
#define OP3(a, b, c) (OP2(a, b) + 0x4000 + (c))

typedef struct { int name; GlslType t; } Field;
typedef struct { int name; Field *f; int n, words; } Struct;

/* A value: the register of each of its numbers, or (mem > 0) their words in
   the uniforms: mem 1, or block mem - 2. dyn: a register with what is to be
   added to all of them, 0: nothing. */
typedef struct {
    GlslType t;
    int *s;
    int dyn, mem;
    unsigned char can, fixed;           /* may be written; const with a known value */
    int sym;                            /* the variable it is (part of), + 1 */
} Val;

enum { S_VAR, S_TYPE };
typedef struct { int name, kind; Val v; int strukt, written, global; } Sym;
typedef struct { GlslType t; int name, out, in, written; } Param;
typedef struct Func { int name, body, returns, simple, busy; GlslType t; Param *p; int n; } Func;

enum { E_NUM, E_NAME, E_CALL, E_FIELD, E_INDEX, E_UNARY, E_POST, E_BIN, E_ASSIGN, E_COND, E_COMMA };
typedef struct Node { int kind, op, n, effects; struct Node *a, *b, *c, **args; const Tok *t; GlslType type; } Node;

typedef struct { int group, uses, defs; unsigned char konst, pre; unsigned v; } Slot;
typedef struct { int first, n, from, to, keep, reg; } Group;
typedef struct Block { struct Block *next; size_t used, size; } ArenaBlock;

enum { M_IF, M_LOOP, M_BODY, M_FUNC, M_SWITCH, M_CASE };

typedef struct {
    GlslShader *out;
    ArenaBlock *arena;
    char **names;
    int names_n, *hash;
    Tok *tok;
    int tok_n, tok_room, at, bad;
    Struct *structs;
    int structs_n;
    Sym *syms;
    int syms_n, globals, floor;         /* names from floor on, and the globals, can be seen */
    int scope;                          /* where the current block's begin */
    Func *funcs;
    int funcs_n;
    Slot *slots;
    int slots_n, slots_room;
    Group *groups;
    int groups_n, groups_room;
    GlslIns *code, *pre;
    int code_n, code_room, pre_n, pre_room;
    int *konst_hash;                    /* constants by value */
    struct { int mem, at, slot; } *loads;
    int loads_n, *load_hash;
    struct { int from, to; } *loops;
    int loops_n;
    struct { int slot, kind; } masks[256];
    int masks_n, cur;                   /* the register of the lanes that work now; 0: all */
    int checking, depth;
    Func *func;
    Val ret;
    int ret_mask;
    int kill, all;
    int vertex, v300, v300_ok, uses /* GLSL_...: the extensions it has switched on */;
    int frag_color, frag_data, position;
} C;

#define T(b, r) ((GlslType){b, 1, r, 0, 0, 0})
static const GlslType FLOAT1 = T(G_FLOAT, 1), INT1 = T(G_INT, 1), UINT1 = T(G_UINT, 1), BOOL1 = T(G_BOOL, 1), VOID1 = T(G_VOID, 1);

static void *get(C *c, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!c->arena || c->arena->used + n > c->arena->size) {
        size_t size = n > 65000 ? n : 65000;
        ArenaBlock *b = malloc(sizeof(ArenaBlock) + 16 + size);
        if (!b) {
            c->bad = 1;
            return NULL;
        }
        b->next = c->arena, b->used = 0, b->size = size;
        c->arena = b;
    }
    char *p = (char *)(((unsigned long long)(c->arena + 1) + 15) & ~15ull) + c->arena->used;
    c->arena->used += n;
    memset(p, 0, n);
    return p;
}

static const char *name_of(C *c, int id) { return id >= 0 && id < c->names_n ? c->names[id] : ""; }
static int intern(C *c, const char *s, int len) {
    unsigned h = 2166136261u;
    for (int i = 0; i < len; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    for (h &= 4095;; h = (h + 1) & 4095) {
        int id = c->hash[h] - 1;
        if (id < 0) break;
        if ((int)strlen(c->names[id]) == len && !memcmp(c->names[id], s, (size_t)len)) return id;
    }
    if (c->names_n >= 3500) return c->bad = 1, 0;
    char *copy = get(c, (size_t)len + 1);
    if (!copy) return 0;
    memcpy(copy, s, (size_t)len);
    c->names[c->names_n] = copy;
    c->hash[h] = ++c->names_n;
    return c->names_n - 1;
}

static void fail(C *c, int line, const char *what, const char *why) {
    if (c->bad) return;
    c->bad = 1;
    size_t n = strlen(what) + strlen(why) + 64;
    if ((c->out->log = malloc(n))) snprintf(c->out->log, n, "ERROR: 0:%d: '%s' : %s\n", line, what, why);
    c->at = c->tok_n; /* (the end is there) */
}

/* ---- text to tokens ---- */

typedef struct { int name, params, n, busy; int *param; Tok *body; } Macro; /* params -1: without brackets */
typedef struct { Macro *m; int n; } Macros;

static int alnum(int ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_'; }

static Tok *tokens_of(C *c, const char *s, int *count) {
    int room = 1024, n = 0, line = 1, bol = 1;
    Tok *t = malloc(sizeof(Tok) * (size_t)room);
    while (t) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\f' || *s == '\v' || *s == '\n' || (*s == '\\' && (s[1] == '\n' || (s[1] == '\r' && s[2] == '\n')))) {
            if (*s == '\\') s += s[1] == '\r' ? 2 : 1, line++;
            else if (*s == '\n') line++, bol = 1;
            s++;
        }
        if (*s == '/' && s[1] == '/') {
            while (*s && *s != '\n') s++;
            continue;
        }
        if (*s == '/' && s[1] == '*') {
            for (s += 2; *s && !(*s == '*' && s[1] == '/'); s++) if (*s == '\n') line++, bol = 1;
            if (*s) s += 2;
            continue;
        }
        if (n + 2 > room) {
            Tok *more = realloc(t, sizeof(Tok) * (size_t)(room *= 2));
            if (!more) return free(t), NULL;
            t = more;
        }
        Tok *k = &t[n++];
        *k = (Tok){.line = line, .bol = (unsigned char)bol, .id = -1};
        bol = 0;
        if (!*s) break;
        if (alnum(*s) && !(*s >= '0' && *s <= '9')) {
            const char *e = s;
            while (alnum(*e)) e++;
            k->kind = T_NAME, k->id = intern(c, s, (int)(e - s));
            s = e;
        } else if ((*s >= '0' && *s <= '9') || (*s == '.' && s[1] >= '0' && s[1] <= '9')) {
            const char *e = s;
            int hex = *s == '0' && (s[1] | 32) == 'x', real = 0;
            u64 v = 0;
            if (hex) for (e += 2; alnum(*e) && (*e | 32) != 'u'; e++) v = v << 4 | (unsigned)(*e <= '9' ? *e - '0' : (*e | 32) - 'a' + 10);
            else {
                while (*e >= '0' && *e <= '9') e++;
                if (*e == '.') for (real = 1, e++; *e >= '0' && *e <= '9';) e++;
                if ((*e | 32) == 'e' && ((e[1] >= '0' && e[1] <= '9') || ((e[1] == '-' || e[1] == '+') && e[2] >= '0' && e[2] <= '9'))) for (real = 1, e += 2; *e >= '0' && *e <= '9';) e++;
                if (!real) for (const char *q = s; q < e; q++) v = v * (*s == '0' ? 8 : 10) + (unsigned)(*q - '0');
            }
            if (real) {
                char text[64];
                size_t len = (size_t)(e - s) < 63 ? (size_t)(e - s) : 63;
                memcpy(text, s, len), text[len] = 0;
                float f = (float)atof(text);
                memcpy(&k->v, &f, 4);
                k->kind = T_FLOAT;
                if ((*e | 32) == 'f') e++;
            } else {
                k->kind = T_INT, k->v = (unsigned)v;
                if ((*e | 32) == 'u') k->kind = T_UINT, e++;
                else if ((*e | 32) == 'f') { /* 1f */
                    float f = (float)v;
                    memcpy(&k->v, &f, 4);
                    k->kind = T_FLOAT, e++;
                }
            }
            s = e;
        } else {
            static const char *const LONG[] = {"<<=", ">>=", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "^^", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^="};
            k->kind = T_OP, k->op = (unsigned char)*s;
            k->v = *s == '(' && n > 1 && !k->bol && alnum(s[-1]); /* (right after a name) */
            int len = 1;
            for (int i = 0; i < 21; i++) {
                len = (int)strlen(LONG[i]);
                if (!strncmp(s, LONG[i], (size_t)len)) {
                    k->op = (short)(len == 3 ? OP3(s[0], s[1], s[2]) : OP2(s[0], s[1]));
                    break;
                }
                len = 1;
            }
            s += len;
        }
    }
    *count = n;
    return t;
}

static void tok_put(C *c, Tok t) {
    if (c->tok_n + 1 >= c->tok_room) {
        if (c->tok_n > 2000000) return fail(c, t.line, "", "the program is too long"), (void)0;
        int room = c->tok_room ? c->tok_room * 2 : 4096;
        Tok *more = realloc(c->tok, sizeof(Tok) * (size_t)room);
        if (!more) { c->bad = 1; return; }
        c->tok = more, c->tok_room = room;
    }
    c->tok[c->tok_n++] = t;
}

typedef struct Feed { struct Feed *under; const Tok *t; int n, at; Macro *of; } Feed;
static const Tok *feed_next(Feed **f, int take) {
    while (*f && (*f)->at == (*f)->n) {
        if (!(*f)->under) return NULL;
        if ((*f)->of) (*f)->of->busy--;
        *f = (*f)->under;
    }
    return *f ? &(*f)->t[take ? (*f)->at++ : (*f)->at] : NULL;
}
static Macro *macro_of(Macros *ms, int name) {
    for (int i = ms->n - 1; i >= 0; i--) if (ms->m[i].name == name) return ms->m[i].params == -2 ? NULL : &ms->m[i];
    return NULL;
}
/* Puts macros in. The result goes to `out` (grown), or to the program. */
typedef struct { Tok *t; int n, room; } Toks;
static void toks_put(C *c, Toks *o, Tok t) {
    if (!o) return tok_put(c, t);
    if (o->n == o->room) {
        int room = o->room ? o->room * 2 : 32;
        Tok *more = get(c, sizeof(Tok) * (size_t)room);
        if (!more) return;
        if (o->n) memcpy(more, o->t, sizeof(Tok) * (size_t)o->n);
        o->t = more, o->room = room;
    }
    o->t[o->n++] = t;
}
static void expand(C *c, Macros *ms, const Tok *in, int n, Toks *out, int depth) {
    Feed first = {NULL, in, n, 0, NULL}, *f = &first;
    const Tok *t;
    if (depth > 40) return fail(c, n ? in[0].line : 0, "", "macros are too deep"), (void)0;
    while (!c->bad && (t = feed_next(&f, 1))) {
        Macro *m = t->kind == T_NAME ? macro_of(ms, t->id) : NULL;
        if (!m || m->busy) {
            toks_put(c, out, *t);
            continue;
        }
        int line = t->line;
        Toks body = {0};
        if (m->params >= 0) {
            const Tok *p = feed_next(&f, 0);
            if (!p || p->kind != T_OP || p->op != '(') {
                toks_put(c, out, *t);
                continue;
            }
            feed_next(&f, 1);
            Toks args[32] = {{0}}, done[32] = {{0}};
            int k = 0, deep = 0;
            for (;;) {
                p = feed_next(&f, 1);
                if (!p) return fail(c, line, name_of(c, m->name), "the macro's brackets are not closed"), (void)0;
                if (p->kind == T_OP && !deep && (p->op == ')' || p->op == ',')) {
                    k++;
                    if (p->op == ')') break;
                    if (k >= 32) return fail(c, line, name_of(c, m->name), "too many arguments"), (void)0;
                    continue;
                }
                if (p->kind == T_OP) deep += (p->op == '(') - (p->op == ')');
                toks_put(c, &args[k], *p);
            }
            if (k != m->params && !(m->params == 0 && k == 1 && !args[0].n)) return fail(c, line, name_of(c, m->name), "wrong number of arguments"), (void)0;
            for (int i = 0; i < m->params; i++) expand(c, ms, args[i].t, args[i].n, &done[i], depth + 1);
            for (int i = 0; i < m->n; i++) {
                int which = -1;
                for (int j = 0; j < m->params && m->body[i].kind == T_NAME; j++) if (m->param[j] == m->body[i].id) which = j;
                if (which < 0) toks_put(c, &body, m->body[i]);
                else for (int j = 0; j < done[which].n; j++) toks_put(c, &body, done[which].t[j]);
            }
        } else body.t = m->body, body.n = m->n;
        Feed *more = get(c, sizeof(Feed));
        Tok *copy = get(c, sizeof(Tok) * (size_t)(body.n + 1));
        if (!more || !copy) return;
        for (int i = 0; i < body.n; i++) copy[i] = body.t[i], copy[i].line = line, copy[i].bol = 0;
        *more = (Feed){f, copy, body.n, 0, m};
        m->busy++;
        f = more;
    }
}

/* #if: a sum of whole numbers */
typedef struct { C *c; const Tok *t; int n, at, line; } If;
static long long if_value(If *f, int level) {
    static const struct { int op, level; } OPS[] = {{OP2('|', '|'), 1}, {OP2('&', '&'), 2}, {'|', 3}, {'^', 4}, {'&', 5}, {OP2('=', '='), 6}, {OP2('!', '='), 6}, {'<', 7}, {'>', 7}, {OP2('<', '='), 7}, {OP2('>', '='), 7}, {OP2('<', '<'), 8}, {OP2('>', '>'), 8}, {'+', 9}, {'-', 9}, {'*', 10}, {'/', 10}, {'%', 10}};
    long long v = 0;
    if (f->at >= f->n) return fail(f->c, f->line, "#if", "something is missing"), 0;
    const Tok *t = &f->t[f->at++];
    if (t->kind == T_INT || t->kind == T_UINT) v = (int)t->v;
    else if (t->kind == T_NAME) v = 0;
    else if (t->op == '(') {
        v = if_value(f, 0);
        if (f->at >= f->n || f->t[f->at++].op != ')') fail(f->c, f->line, "#if", "a bracket is missing");
    } else if (t->op == '!') v = !if_value(f, 11);
    else if (t->op == '-') v = -if_value(f, 11);
    else if (t->op == '+') v = if_value(f, 11);
    else if (t->op == '~') v = ~if_value(f, 11);
    else fail(f->c, f->line, "#if", "not understood");
    while (!f->c->bad && f->at < f->n) {
        int i = 0, op = f->t[f->at].kind == T_OP ? f->t[f->at].op : 0;
        while (i < 18 && OPS[i].op != op) i++;
        if (i == 18 || OPS[i].level <= level) break;
        f->at++;
        long long w = if_value(f, OPS[i].level);
        if ((op == '/' || op == '%') && !w) return fail(f->c, f->line, "#if", "division by zero"), 0;
        v = op == OP2('|', '|') ? v || w : op == OP2('&', '&') ? v && w : op == '|' ? (v | w) : op == '^' ? (v ^ w) : op == '&' ? (v & w) : op == OP2('=', '=') ? v == w : op == OP2('!', '=') ? v != w : op == '<' ? v < w : op == '>' ? v > w :
            op == OP2('<', '=') ? v <= w : op == OP2('>', '=') ? v >= w : op == OP2('<', '<') ? (long long)((u64)v << (w & 63)) : op == OP2('>', '>') ? v >> (w & 63) : op == '+' ? v + w : op == '-' ? v - w : op == '*' ? v * w : op == '/' ? v / w : v % w;
    }
    return v;
}

static void define(C *c, Macros *ms, const char *name, int value) {
    Tok *t = get(c, sizeof(Tok));
    if (!t) return;
    *t = (Tok){.kind = T_INT, .v = (unsigned)value, .id = -1};
    ms->m[ms->n++] = (Macro){intern(c, name, (int)strlen(name)), -1, 1, 0, NULL, t};
}

static void preprocess(C *c, const char *text, int may) {
    int n = 0, version = 100, on[64] = {1}, was[64] = {1}, deep = 0, from = -1;
    Tok *t = tokens_of(c, text, &n);
    if (!t) { c->bad = 1; return; }
    static const char *const EXTENSIONS[] = {"GL_OES_standard_derivatives", "GL_EXT_shader_texture_lod", "GL_EXT_frag_depth", "GL_EXT_draw_buffers", NULL};
    int directives = 0;
    for (int i = 0; i < n; i++) directives += t[i].bol && t[i].kind == T_OP && t[i].op == '#';
    Macros ms = {get(c, sizeof(Macro) * (size_t)(directives + 16)), 0};
#define IS(tok, word) ((tok).kind == T_NAME && !strcmp(name_of(c, (tok).id), word))
    if (n > 3 && t[0].kind == T_OP && t[0].op == '#' && IS(t[1], "version") && t[2].kind == T_INT) version = (int)t[2].v;
    if (version != 100 && !(version == 300 && (may & GLSL_WEBGL2) && IS(t[3], "es"))) fail(c, t[0].line, "version", "this version is not supported");
    c->v300 = version == 300;
    c->out->version = version;
    if (ms.m) {
        define(c, &ms, "GL_ES", 1), define(c, &ms, "__VERSION__", version), define(c, &ms, "GL_FRAGMENT_PRECISION_HIGH", 1);
        for (int i = 0; EXTENSIONS[i] && !c->v300; i++) if (may & 2 << i) define(c, &ms, EXTENSIONS[i], 1);
    }
    for (int i = 0; i < n && !c->bad;) {
        int end = i + 1;
        while (end < n && t[end].kind != T_END && !(t[end].bol)) end++;
        if (t[i].kind == T_END || (t[i].bol && t[i].kind == T_OP && t[i].op == '#')) {
            if (from >= 0) expand(c, &ms, t + from, i - from, NULL, 0); /* the text before it */
            from = -1;
            if (t[i].kind == T_END) break;
            int line = t[i].line, k = i + 2, a = i + 1, live = on[deep];
            if (a >= end) { i = end; continue; }
            if (IS(t[a], "ifdef") || IS(t[a], "ifndef") || IS(t[a], "if")) {
                if (deep == 63) { fail(c, line, "#if", "too deep"); break; }
                int yes = 0;
                if (live && name_of(c, t[a].id)[2]) {
                    if (k >= end || t[k].kind != T_NAME) { fail(c, line, name_of(c, t[a].id), "a name is missing"); break; }
                    yes = (macro_of(&ms, t[k].id) != NULL) == !IS(t[a], "ifndef");
                } else if (live) goto condition;
            opened:
                deep++, on[deep] = live && yes, was[deep] = !live || yes;
                if (0) {
                condition:;
                    Toks raw = {0}, done = {0};
                    for (int j = k; j < end; j++) {
                        if (!IS(t[j], "defined")) { toks_put(c, &raw, t[j]); continue; }
                        int br = j + 1 < end && t[j + 1].op == '(';
                        if (j + 1 + br >= end) { fail(c, line, "defined", "a name is missing"); break; }
                        toks_put(c, &raw, (Tok){.kind = T_INT, .v = macro_of(&ms, t[j + 1 + br].id) != NULL, .line = line});
                        j += br ? 3 : 1;
                    }
                    expand(c, &ms, raw.t, raw.n, &done, 0);
                    If f = {c, done.t, done.n, 0, line};
                    yes = !c->bad && if_value(&f, 0) != 0;
                    if (!c->bad && f.at < f.n) fail(c, line, "#if", "more than a condition");
                    if (IS(t[a], "elif")) on[deep] = yes, was[deep] = yes;
                    else goto opened;
                }
            } else if (IS(t[a], "elif") || IS(t[a], "else")) {
                if (!deep) { fail(c, line, name_of(c, t[a].id), "there is no #if"); break; }
                if (was[deep]) on[deep] = 0;
                else if (IS(t[a], "else")) on[deep] = was[deep] = 1;
                else goto condition;
            } else if (IS(t[a], "endif")) {
                if (!deep) { fail(c, line, "endif", "there is no #if"); break; }
                deep--;
            } else if (live && IS(t[a], "define")) {
                if (k >= end || t[k].kind != T_NAME) { fail(c, line, "define", "a name is missing"); break; }
                Macro m = {t[k].id, -1, 0, 0, get(c, sizeof(int) * 32), NULL};
                if (!strncmp(name_of(c, m.name), "GL_", 3)) { fail(c, line, name_of(c, m.name), "names that begin with GL_ are reserved"); break; }
                k++;
                /* (a bracket right after the name: the text tells) */
                int close = 0;
                if (k < end && t[k].op == '(' && t[k].v == 1) {
                    for (m.params = 0, k++; k < end && t[k].op != ')'; k++) if (t[k].kind == T_NAME && m.params < 32 && m.param) m.param[m.params++] = t[k].id;
                    close = k++ < end;
                    if (!close) { fail(c, line, "define", "a bracket is missing"); break; }
                }
                m.n = end > k ? end - k : 0;
                m.body = get(c, sizeof(Tok) * (size_t)(m.n + 1));
                if (m.body && m.n) memcpy(m.body, t + k, sizeof(Tok) * (size_t)m.n);
                if (ms.m) ms.m[ms.n++] = m;
            } else if (live && IS(t[a], "undef")) {
                if (k < end && ms.m) ms.m[ms.n++] = (Macro){t[k].id, -2, 0, 0, NULL, NULL};
            } else if (live && IS(t[a], "error")) fail(c, line, "#error", k < end && t[k].kind == T_NAME ? name_of(c, t[k].id) : "");
            else if (live && IS(t[a], "extension") && k + 2 < end && t[k].kind == T_NAME) {
                int on_now = IS(t[k + 2], "enable") || IS(t[k + 2], "require") || IS(t[k + 2], "warn");
                int which = 0;
                while (EXTENSIONS[which] && strcmp(EXTENSIONS[which], name_of(c, t[k].id))) which++;
                if (EXTENSIONS[which] && !c->v300 && may & 2 << which) c->uses = on_now ? c->uses | 2 << which : c->uses & ~(2 << which);
                else if (IS(t[k + 2], "require")) fail(c, line, name_of(c, t[k].id), "this extension is not supported");
            } else if (live && !IS(t[a], "version") && !IS(t[a], "extension") && !IS(t[a], "pragma") && !IS(t[a], "line")) fail(c, line, "#", "this directive is not known");
            i = end;
            continue;
        }
        if (on[deep] && from < 0) from = i;
        else if (!on[deep]) from = -1;
        i = end;
    }
    if (!c->bad && deep) fail(c, t[n - 1].line, "#if", "#endif is missing");
    int line = n ? t[n - 1].line : 1;
    tok_put(c, (Tok){.kind = T_END, .line = line, .id = -1});
    if (c->bad && c->tok_n) c->at = c->tok_n - 1;
    free(t);
}

/* ---- types ---- */

static int one_words(C *c, GlslType t) { return t.base == G_STRUCT ? c->structs[t.strukt].words : t.cols * t.rows; }
static int words(C *c, GlslType t) { return one_words(c, t) * (t.array ? t.array : 1); }
static int same(GlslType a, GlslType b) { return a.base == b.base && a.cols == b.cols && a.rows == b.rows && a.array == b.array && a.strukt == b.strukt; }
static int numeric(GlslType t) { return (t.base == G_FLOAT || t.base == G_INT || t.base == G_UINT) && !t.array; }
static int is_scalar(GlslType t) { return t.cols == 1 && t.rows == 1 && t.base != G_STRUCT && !t.array; }
static GlslType element(GlslType t) { return t.array = 0, t; }

/* The kind of each of its numbers. */
static unsigned char *bases(C *c, GlslType t, unsigned char *out) {
    for (int i = 0; i < (t.array ? t.array : 1); i++) {
        if (t.base != G_STRUCT) memset(out, t.base, (size_t)(t.cols * t.rows)), out += t.cols * t.rows;
        else for (int k = 0; k < c->structs[t.strukt].n; k++) out = bases(c, c->structs[t.strukt].f[k].t, out);
    }
    return out;
}
static int has_sampler(C *c, GlslType t) {
    if (t.base >= G_SAMPLER2D) return 1;
    for (int k = 0; t.base == G_STRUCT && k < c->structs[t.strukt].n; k++) if (has_sampler(c, c->structs[t.strukt].f[k].t)) return 1;
    return 0;
}

/* Where each number is in memory from word `at` on; returns the end. Blocks
   (std140) leave gaps. */
static int up(int x, int by) { return (x + by - 1) / by * by; }
static int align_of(GlslType t) {
    if (t.base == G_STRUCT || t.array || t.cols > 1) return 4;
    return t.rows == 3 ? 4 : t.rows;
}
static int place(C *c, GlslType t, int at, int std, int **out) {
    if (std) at = up(at, align_of(t));
    for (int i = 0; i < (t.array ? t.array : 1); i++) {
        if (t.base == G_STRUCT) {
            Struct *s = &c->structs[t.strukt];
            for (int k = 0; k < s->n; k++) at = place(c, s->f[k].t, at, std, out);
        } else {
            int step = std ? 4 : t.rows, lines = t.row_major ? t.rows : t.cols;
            if (out) for (int k = 0; k < t.cols; k++) for (int r = 0; r < t.rows; r++) *(*out)++ = t.row_major ? at + r * 4 + k : at + k * step + r;
            at += t.cols > 1 ? lines * step : t.rows;
        }
        if (std && (t.array || t.base == G_STRUCT)) at = up(at, 4);
    }
    return at;
}

/* ---- registers and instructions ---- */

static int slots_new(C *c, int n) {
    if (c->slots_n + n > c->slots_room) {
        int room = (c->slots_n + n) * 2;
        Slot *more = c->slots_n + n > 400000 ? NULL : realloc(c->slots, sizeof(Slot) * (size_t)room);
        if (!more) return fail(c, c->at < c->tok_n ? c->tok[c->at].line : 0, "", "the program is too large"), 1;
        c->slots = more, c->slots_room = room;
    }
    if (c->groups_n == c->groups_room) {
        int room = c->groups_room * 2 + 1000;
        Group *more = realloc(c->groups, sizeof(Group) * (size_t)room);
        if (!more) return c->bad = 1, 1;
        c->groups = more, c->groups_room = room;
    }
    int s = c->slots_n;
    c->groups[c->groups_n] = (Group){s, n, -1, -1, 0, 0};
    memset(c->slots + s, 0, sizeof(Slot) * (size_t)n);
    for (int i = 0; i < n; i++) c->slots[s + i].group = c->groups_n;
    c->groups_n++;
    c->slots_n += n;
    return s;
}
static GlslIns *put(GlslIns **list, int *n, int *room) {
    if (*n == *room) {
        int more = *room * 2 + 1000;
        GlslIns *p = realloc(*list, sizeof(GlslIns) * (size_t)more);
        if (!p) return NULL;
        *list = p, *room = more;
    }
    return &(*list)[(*n)++];
}
static int emit(C *c, int op, int d, int a, int b, int e) {
    if (c->code_n > 300000) return fail(c, c->at < c->tok_n ? c->tok[c->at].line : 0, "", "the program is too large"), 0;
    GlslIns *i = put(&c->code, &c->code_n, &c->code_room);
    if (!i) return c->bad = 1, 0;
    *i = (GlslIns){(unsigned short)op, 0, d, a, b, e};
    return c->code_n - 1;
}
static int konst(C *c, unsigned v) {
    unsigned h = (v * 2654435761u) >> 18;
    for (;; h = (h + 1) & 16383) {
        int s = c->konst_hash[h];
        if (!s) break;
        if (c->slots[s].v == v) return s;
    }
    int s = slots_new(c, 1);
    if (c->bad) return 1;
    c->slots[s].konst = c->slots[s].pre = 1;
    c->slots[s].v = v;
    c->konst_hash[h] = s;
    if (++c->out->consts_n > 12000) fail(c, 0, "", "too many constants");
    return s;
}
static int kf(C *c, float f) { unsigned v; memcpy(&v, &f, 4); return konst(c, v); }
static int is_konst(C *c, int s, float f) { unsigned v; memcpy(&v, &f, 4); return c->slots[s].konst && c->slots[s].v == v; }

static unsigned fold(int op, unsigned a, unsigned b, unsigned e) {
    V r[4 * GLSL_LANES / 4];
    const GlslIns two[2] = {{(unsigned short)op, 0, 0, 16, 32, 48}, {O_END, 0, 0, 0, 0, 0}};
    r[16] = (V)(VU){a, a, a, a}, r[32] = (V)(VU){b, b, b, b}, r[48] = (V)(VU){e, e, e, e};
    GlslRun env = {0};
    env.fuel = 10;
    run(two, r, &env, 1, 0);
    return ((VU)r[0])[0];
}
/* A new value from up to three others: worked out now, once a drawing, or then. */
static int op3(C *c, int op, int a, int b, int e) {
    int f = OP_FLAGS[op];
    const Slot *s = c->slots;
    if (c->bad) return 1;
    if ((!(f & R_A) || s[a].konst) && (!(f & R_B) || s[b].konst) && (!(f & R_C) || s[e].konst)) return konst(c, fold(op, s[a].v, f & R_B ? s[b].v : 0, f & R_C ? s[e].v : 0));
    if (op == O_ADD || op == O_SUB) {
        if (is_konst(c, b, 0)) return a;
        if (op == O_ADD && is_konst(c, a, 0)) return b;
    } else if (op == O_MUL) {
        if (is_konst(c, a, 1)) return b;
        if (is_konst(c, b, 1)) return a;
        if (is_konst(c, a, 0) || is_konst(c, b, 0)) return kf(c, 0);
    } else if (op == O_DIV && is_konst(c, b, 1)) return a;
    else if (op == O_AND && s[a].konst && !s[a].v) return a;
    int pre = (!(f & R_A) || s[a].pre) && (!(f & R_B) || s[b].pre) && (!(f & R_C) || s[e].pre);
    int d = slots_new(c, 1);
    if (!pre) return emit(c, op, d, a, b, e), d;
    GlslIns *i = put(&c->pre, &c->pre_n, &c->pre_room);
    if (!i) return c->bad = 1, 1;
    *i = (GlslIns){(unsigned short)op, 0, d, a, b, e};
    c->slots[d].pre = 1;
    return d;
}
static int op2(C *c, int op, int a, int b) { return op3(c, op, a, b, 0); }
static int op1(C *c, int op, int a) { return op3(c, op, a, 0, 0); }

/* A word of the uniforms (mem 1) or a block. */
static int load(C *c, int mem, int at) {
    unsigned h = ((unsigned)at * 31 + (unsigned)mem) * 2654435761u >> 18;
    for (;; h = (h + 1) & 16383) {
        int i = c->load_hash[h] - 1;
        if (i < 0) break;
        if (c->loads[i].mem == mem && c->loads[i].at == at) return c->loads[i].slot;
    }
    if (c->loads_n >= 12000) return fail(c, 0, "", "too many uniforms are used"), 1;
    int d = slots_new(c, 1);
    GlslIns *i = put(&c->pre, &c->pre_n, &c->pre_room);
    if (!i) return c->bad = 1, 1;
    *i = (GlslIns){O_UNI, mem - 1, d, at, 0, 0};
    c->slots[d].pre = 1;
    c->loads[c->loads_n].mem = mem, c->loads[c->loads_n].at = at, c->loads[c->loads_n].slot = d;
    c->load_hash[h] = ++c->loads_n;
    return d;
}

static int mask_now(C *c) { return c->cur ? c->cur : c->all; }
static void move(C *c, int d, int s) { if (d != s) emit(c, O_MOV, d, s, 0, 0); }
static void label(C *c) { emit(c, O_LABEL, 0, 0, 0, 0); }
static void mask_push(C *c, int slot, int kind) {
    if (c->masks_n == 256) return fail(c, c->tok[c->at].line, "", "too deep"), (void)0;
    c->masks[c->masks_n].slot = slot, c->masks[c->masks_n++].kind = kind;
    c->cur = slot;
}
static void mask_pop(C *c, int to) {
    c->masks_n = to;
    c->cur = to ? c->masks[to - 1].slot : 0;
}
/* The lanes that work now stop doing so in all masks from `from` on. */
static void leave(C *c, int from) {
    int cur = c->cur;
    for (int i = from; i < c->masks_n; i++) emit(c, O_ANDN, c->masks[i].slot, cur, 0, 0);
}

/* ---- values ---- */

static Val val(C *c, GlslType t) {
    Val v = {0};
    v.t = t;
    v.s = get(c, sizeof(int) * (size_t)(words(c, t) + 1));
    static int none[4] = {1, 1, 1, 1};
    if (!v.s) v.s = none, v.t = VOID1;
    return v;
}
static Val single(C *c, GlslType t, int s) { Val v = val(c, t); v.s[0] = s; return v; }
static Val nothing(C *c) { return single(c, FLOAT1, 1); }
/* A new variable. */
static Val fresh(C *c, GlslType t, int zero) {
    Val v = val(c, t);
    int n = words(c, t), s = slots_new(c, n ? n : 1);
    if (c->bad) return v;
    for (int i = 0; i < n; i++) v.s[i] = s + i;
    v.can = 1;
    if (zero) for (int i = 0; i < n; i++) move(c, s + i, konst(c, 0));
    return v;
}
/* The numbers themselves, in registers. */
static Val value(C *c, Val v) {
    if ((!v.mem && !v.dyn) || c->bad) return v;
    if (v.t.base >= G_SAMPLER2D) return v;
    int n = words(c, v.t);
    if (v.mem && has_sampler(c, v.t)) return fail(c, c->tok[c->at].line, "", "samplers cannot be copied"), v;
    Val r = val(c, v.t);
    unsigned char *kind = get(c, (size_t)n + 1);
    if (!kind) return v;
    bases(c, v.t, kind);
    for (int i = 0; i < n && !c->bad; i++) {
        if (!v.mem) r.s[i] = op2(c, O_LOADD, v.s[i], v.dyn);
        else if (!v.dyn) r.s[i] = load(c, v.mem, v.s[i]);
        else {
            int d = slots_new(c, 1), pre = c->slots[v.dyn].pre;
            GlslIns *p = pre ? put(&c->pre, &c->pre_n, &c->pre_room) : put(&c->code, &c->code_n, &c->code_room);
            if (!p) return c->bad = 1, v;
            *p = (GlslIns){O_UNID, v.mem - 1, d, v.dyn, v.s[i], 0};
            c->slots[d].pre = (unsigned char)pre;
            r.s[i] = d;
        }
        if (v.mem && kind[i] == G_BOOL) r.s[i] = op2(c, O_INE, r.s[i], konst(c, 0));
    }
    return r;
}
static void store(C *c, Val to, Val from) {
    int n = words(c, to.t);
    from = value(c, from);
    if (c->bad) return;
    if (to.sym) c->syms[to.sym - 1].written = 1;
    int copy = 0;
    for (int i = 0; i < n && !copy && !to.dyn; i++) for (int j = i + 1; j < n; j++) if (to.s[i] == from.s[j]) copy = 1;
    if (copy) {
        Val t = val(c, from.t);
        for (int i = 0; i < n; i++) t.s[i] = slots_new(c, 1), move(c, t.s[i], from.s[i]);
        from = t;
    }
    for (int i = 0; i < n; i++) {
        if (to.dyn) emit(c, O_STORED, to.s[i], from.s[i], to.dyn, mask_now(c));
        else if (c->cur) emit(c, O_MOVM, to.s[i], from.s[i], c->cur, 0);
        else move(c, to.s[i], from.s[i]);
    }
}
static int convert(C *c, int s, int from, int to) {
    if (from == to || (from == G_INT && to == G_UINT) || (from == G_UINT && to == G_INT)) return s;
    switch (to) {
    case G_FLOAT: return from == G_BOOL ? op2(c, O_AND, s, kf(c, 1)) : op1(c, from == G_INT ? O_I2F : O_U2F, s);
    case G_INT: return from == G_BOOL ? op2(c, O_AND, s, konst(c, 1)) : op1(c, O_F2I, s);
    case G_UINT: return from == G_BOOL ? op2(c, O_AND, s, konst(c, 1)) : op1(c, O_F2U, s);
    }
    return from == G_FLOAT ? op2(c, O_NE, s, konst(c, 0)) : op2(c, O_INE, s, konst(c, 0));
}

/* ---- expressions: the tree ---- */

static const Tok *peek(C *c) { return &c->tok[c->at < c->tok_n ? c->at : c->tok_n - 1]; }
static int is_op(C *c, int op) { const Tok *t = peek(c); return t->kind == T_OP && t->op == op; }
static int take(C *c, int op) { return is_op(c, op) ? c->at++, 1 : 0; }
static const char *tok_text(C *c, const Tok *t) {
    static char ch[8][8];
    static int turn;
    if (t->kind == T_NAME) return name_of(c, t->id);
    if (t->kind == T_END) return "the end";
    char *s = ch[turn = (turn + 1) & 7];
    if (t->kind != T_OP) return "number";
    snprintf(s, 8, "%c%c", t->op & 127, t->op > 127 && t->op < 0x4000 ? t->op >> 7 & 127 : 0);
    return s;
}
static void want(C *c, int op) {
    char why[40];
    if (take(c, op)) return;
    snprintf(why, sizeof(why), "syntax error, '%c' is missing", op & 127);
    fail(c, peek(c)->line, tok_text(c, peek(c)), why);
}
static int is_word(C *c, const char *w) { const Tok *t = peek(c); return t->kind == T_NAME && !strcmp(name_of(c, t->id), w); }
static int take_word(C *c, const char *w) { return is_word(c, w) ? c->at++, 1 : 0; }

static int find_sym(C *c, int name) {
    for (int i = c->syms_n - 1; i >= c->floor; i--) if (c->syms[i].name == name) return i;
    for (int i = (c->floor < c->globals ? c->floor : c->globals) - 1; i >= 0; i--) if (c->syms[i].name == name) return i;
    return -1;
}

static int type_named(C *c, int id, GlslType *t) {
    static const struct { const char *name; GlslType t; int only300; } NAMES[] = {
        {"void", T(G_VOID, 1), 0}, {"float", T(G_FLOAT, 1), 0}, {"int", T(G_INT, 1), 0}, {"uint", T(G_UINT, 1), 1}, {"bool", T(G_BOOL, 1), 0},
        {"vec2", T(G_FLOAT, 2), 0}, {"vec3", T(G_FLOAT, 3), 0}, {"vec4", T(G_FLOAT, 4), 0}, {"ivec2", T(G_INT, 2), 0}, {"ivec3", T(G_INT, 3), 0}, {"ivec4", T(G_INT, 4), 0},
        {"uvec2", T(G_UINT, 2), 1}, {"uvec3", T(G_UINT, 3), 1}, {"uvec4", T(G_UINT, 4), 1}, {"bvec2", T(G_BOOL, 2), 0}, {"bvec3", T(G_BOOL, 3), 0}, {"bvec4", T(G_BOOL, 4), 0},
        {"sampler2D", T(G_SAMPLER2D, 1), 0}, {"samplerCube", T(G_SAMPLERCUBE, 1), 0}, {"sampler3D", T(G_SAMPLER3D, 1), 1}, {"sampler2DArray", T(G_SAMPLER2DARRAY, 1), 1}, {"sampler2DShadow", T(G_SAMPLER2DSHADOW, 1), 1},
        {"samplerCubeShadow", T(G_SAMPLERCUBESHADOW, 1), 1}, {"sampler2DArrayShadow", T(G_SAMPLER2DARRAYSHADOW, 1), 1}, {"isampler2D", T(G_ISAMPLER2D, 1), 1}, {"isampler3D", T(G_ISAMPLER3D, 1), 1}, {"isamplerCube", T(G_ISAMPLERCUBE, 1), 1},
        {"isampler2DArray", T(G_ISAMPLER2DARRAY, 1), 1}, {"usampler2D", T(G_USAMPLER2D, 1), 1}, {"usampler3D", T(G_USAMPLER3D, 1), 1}, {"usamplerCube", T(G_USAMPLERCUBE, 1), 1}, {"usampler2DArray", T(G_USAMPLER2DARRAY, 1), 1}};
    const char *s = name_of(c, id);
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) if (!strcmp(s, NAMES[i].name) && (c->v300 || !NAMES[i].only300)) return *t = NAMES[i].t, 1;
    if (!strncmp(s, "mat", 3) && s[3] >= '2' && s[3] <= '4' && (!s[4] || (c->v300 && s[4] == 'x' && s[5] >= '2' && s[5] <= '4' && !s[6]))) {
        *t = (GlslType){G_FLOAT, (unsigned char)(s[3] - '0'), (unsigned char)((s[4] ? s[5] : s[3]) - '0'), 0, 0, 0};
        return 1;
    }
    int k = find_sym(c, id);
    if (k < 0 || c->syms[k].kind != S_TYPE) return 0;
    *t = (GlslType){G_STRUCT, 1, 1, 0, (short)c->syms[k].strukt, 0};
    return 1;
}

static Node *expression(C *c);
static Node *assignment(C *c);
static int const_int(C *c);

static Node *node(C *c, int kind, const Tok *t, Node *a, Node *b) {
    static const Tok zero = {T_FLOAT, 0, 0, 0, -1, 0};
    static Node none = {E_NUM, 0, 0, 0, NULL, NULL, NULL, NULL, &zero, {G_FLOAT, 1, 1, 0, 0, 0}};
    Node *n = get(c, sizeof(Node));
    if (!n) return &none;
    n->kind = kind, n->t = t, n->a = a, n->b = b, n->op = t->op;
    n->effects = (a && a->effects) || (b && b->effects);
    return n;
}
static Node *primary(C *c) {
    const Tok *t = peek(c);
    Node *n;
    if (++c->depth > 300) fail(c, t->line, "", "too deep");
    if (t->kind == T_INT || t->kind == T_UINT || t->kind == T_FLOAT) c->at++, n = node(c, E_NUM, t, NULL, NULL);
    else if (take(c, '(')) n = expression(c), want(c, ')');
    else if (t->kind == T_NAME) {
        GlslType ty = {0};
        c->at++;
        n = node(c, E_NAME, t, NULL, NULL);
        int sized = 0, type = type_named(c, t->id, &ty);
        if (type && is_op(c, '[')) {
            c->at++;
            sized = 1;
            if (!is_op(c, ']')) ty.array = (unsigned short)const_int(c);
            want(c, ']');
        }
        if (take(c, '(')) {
            Node *list[1024];
            int k = 0;
            n->kind = E_CALL;
            if (type) n->type = ty, n->op = 1 + sized; /* (1: a constructor, 2: of an array) */
            else n->op = 0;
            if (take_word(c, "void")) want(c, ')');
            else if (!take(c, ')')) {
                do {
                    if (k == 1024) { fail(c, t->line, "", "too many arguments"); break; }
                    list[k] = assignment(c);
                    n->effects |= list[k++]->effects;
                } while (take(c, ','));
                want(c, ')');
            }
            if (!type) for (int i = 0; i < c->funcs_n; i++) if (c->funcs[i].name == t->id) n->effects = 1;
            n->n = k;
            n->args = get(c, sizeof(Node *) * (size_t)(k + 1));
            if (n->args) memcpy(n->args, list, sizeof(Node *) * (size_t)k);
            else n->n = 0;
        } else if (type) fail(c, t->line, name_of(c, t->id), "syntax error, a type is not expected here");
    } else {
        fail(c, t->line, tok_text(c, t), "syntax error");
        n = node(c, E_NUM, t, NULL, NULL);
    }
    while (!c->bad) {
        t = peek(c);
        if (take(c, '[')) n = node(c, E_INDEX, t, n, expression(c)), want(c, ']');
        else if (take(c, '.')) {
            t = peek(c);
            if (t->kind != T_NAME) { fail(c, t->line, tok_text(c, t), "syntax error, a field is missing"); break; }
            c->at++;
            n = node(c, E_FIELD, t, n, NULL);
            if (take(c, '(')) want(c, ')'), n->op = 1; /* .length() */
            else n->op = 0;
        } else if (is_op(c, OP2('+', '+')) || is_op(c, OP2('-', '-'))) c->at++, n = node(c, E_POST, t, n, NULL), n->effects = 1;
        else break;
    }
    c->depth--;
    return n;
}
static Node *unary(C *c) {
    const Tok *t = peek(c);
    if (t->kind == T_OP && (t->op == '-' || t->op == '+' || t->op == '!' || t->op == '~' || t->op == OP2('+', '+') || t->op == OP2('-', '-'))) {
        c->at++;
        if (++c->depth > 300) fail(c, t->line, "", "too deep");
        Node *n = node(c, E_UNARY, t, unary(c), NULL);
        c->depth--;
        if (t->op > 127) n->effects = 1;
        return n;
    }
    return primary(c);
}
static int level_of(int op) {
    switch (op) {
    case '*': case '/': case '%': return 11;
    case '+': case '-': return 10;
    case OP2('<', '<'): case OP2('>', '>'): return 9;
    case '<': case '>': case OP2('<', '='): case OP2('>', '='): return 8;
    case OP2('=', '='): case OP2('!', '='): return 7;
    case '&': return 6;
    case '^': return 5;
    case '|': return 4;
    case OP2('&', '&'): return 3;
    case OP2('^', '^'): return 2;
    case OP2('|', '|'): return 1;
    }
    return 0;
}
static Node *binary(C *c, int level) {
    Node *a = unary(c);
    while (!c->bad) {
        const Tok *t = peek(c);
        int l = t->kind == T_OP ? level_of(t->op) : 0;
        if (l <= level) break;
        c->at++;
        a = node(c, E_BIN, t, a, binary(c, l));
    }
    return a;
}
static Node *assignment(C *c) {
    if (++c->depth > 300) fail(c, peek(c)->line, "", "too deep");
    Node *a = binary(c, 0);
    const Tok *t = peek(c);
    if (take(c, '?')) {
        Node *yes = expression(c);
        want(c, ':');
        Node *no = assignment(c), *n = node(c, E_COND, t, a, yes);
        n->c = no;
        n->effects |= no->effects;
        a = n;
    } else if (t->kind == T_OP) {
        switch (t->op) {
        case '=': case OP2('+', '='): case OP2('-', '='): case OP2('*', '='): case OP2('/', '='): case OP2('%', '='): case OP2('&', '='): case OP2('|', '='): case OP2('^', '='): case OP3('<', '<', '='): case OP3('>', '>', '='):
            c->at++;
            a = node(c, E_ASSIGN, t, a, assignment(c));
            a->effects = 1;
        }
    }
    c->depth--;
    return a;
}
static Node *expression(C *c) {
    Node *a = assignment(c);
    while (is_op(c, ',')) {
        const Tok *t = peek(c);
        c->at++;
        a = node(c, E_COMMA, t, a, assignment(c));
    }
    return a;
}

/* ---- expressions: instructions ---- */

static Val gen(C *c, Node *n);
static Val call(C *c, Node *n, Func *f, Val *args);
#include "glsl_builtin.h"

static Val gen_value(C *c, Node *n) { return value(c, gen(c, n)); }

static int whole_op(int op) { /* those for whole numbers */
    switch (op) {
    case '%': return O_IMOD;
    case '&': return O_AND;
    case '|': return O_OR;
    case '^': return O_XOR;
    case OP2('<', '<'): return O_SHL;
    case OP2('>', '>'): return O_SHR;
    }
    return 0;
}
static Val arithmetic(C *c, const Tok *t, int op, Val a, Val b) {
    int shift = op == OP2('<', '<') || op == OP2('>', '>');
    if (!numeric(a.t) || !numeric(b.t) || (a.t.base != b.t.base && !(shift && a.t.base != G_FLOAT && b.t.base != G_FLOAT)) || (whole_op(op) && a.t.base == G_FLOAT)) {
        fail(c, t->line, tok_text(c, t), "wrong operand types: no such operation on these");
        return nothing(c);
    }
    int real = a.t.base == G_FLOAT, sa = is_scalar(a.t), sb = is_scalar(b.t);
    int o = whole_op(op);
    if (!o) o = op == '+' ? (real ? O_ADD : O_IADD) : op == '-' ? (real ? O_SUB : O_ISUB) : op == '*' ? (real ? O_MUL : O_IMUL) : real ? O_DIV : a.t.base == G_INT ? O_IDIV : O_UDIV;
    if (a.t.base == G_UINT) o = o == O_IMOD ? O_UMOD : o == O_SHR ? O_USHR : o;
    if (op == '*' && !sa && !sb && (a.t.cols > 1 || b.t.cols > 1)) { /* sums of products */
        /* a vector on the left lies down */
        int rows = a.t.cols > 1 ? a.t.rows : 1, inner = a.t.cols > 1 ? a.t.cols : a.t.rows, cols = b.t.cols;
        if (inner != b.t.rows) return fail(c, t->line, "*", "the sizes of the matrices do not fit"), nothing(c);
        GlslType rt = a.t;
        rt.row_major = 0;
        if (a.t.cols > 1) rt.cols = (unsigned char)cols, rt.rows = (unsigned char)rows;
        else rt.cols = 1, rt.rows = (unsigned char)cols;
        Val r = val(c, rt);
        for (int x = 0; x < cols; x++)
            for (int y = 0; y < rows; y++) {
                int sum = 0;
                for (int k = 0; k < inner; k++) {
                    int p = a.t.cols > 1 ? a.s[k * rows + y] : a.s[k], q = b.s[x * inner + k];
                    if (!k) sum = op2(c, O_MUL, p, q);
                    else if (is_konst(c, p, 0) || is_konst(c, q, 0)) continue;
                    else if (is_konst(c, sum, 0)) sum = op2(c, O_MUL, p, q);
                    else sum = op3(c, O_MAD, p, q, sum);
                }
                r.s[x * rows + y] = sum;
            }
        return r;
    }
    if (!sa && !sb && (a.t.cols != b.t.cols || a.t.rows != b.t.rows)) return fail(c, t->line, tok_text(c, t), "wrong operand types: the sizes differ"), nothing(c);
    GlslType rt = sa ? b.t : a.t;
    rt.base = a.t.base, rt.row_major = 0;
    Val r = val(c, rt);
    for (int i = 0; i < rt.cols * rt.rows; i++) {
        int x = a.s[sa ? 0 : i], y = b.s[sb ? 0 : i];
        /* x / const: a product is quicker, where it is the same */
        if (o == O_DIV && c->slots[y].konst && (c->slots[y].v & 0x7FFFFF) == 0 && (c->slots[y].v >> 23 & 255) > 1 && (c->slots[y].v >> 23 & 255) < 253) r.s[i] = op2(c, O_MUL, x, op2(c, O_DIV, kf(c, 1), y));
        else r.s[i] = op2(c, o, x, y);
    }
    return r;
}
static int equal(C *c, Val a, Val b) { /* all of it */
    int n = words(c, a.t), r = 0;
    unsigned char *k = get(c, (size_t)n + 1);
    if (!k) return 1;
    bases(c, a.t, k);
    for (int i = 0; i < n; i++) {
        int e = op2(c, k[i] == G_FLOAT ? O_EQ : O_IEQ, a.s[i], b.s[i]);
        r = i ? op2(c, O_AND, r, e) : e;
    }
    return r;
}

static Val construct(C *c, Node *n, Val *args) {
    GlslType t = n->type;
    const char *name = name_of(c, n->t->id);
    if (n->op == 2) { /* an array */
        if (!t.array) t.array = (unsigned short)n->n;
        Val r = val(c, t);
        int each = one_words(c, t);
        if (n->n != t.array) return fail(c, n->t->line, name, "wrong number of elements"), nothing(c);
        for (int i = 0; i < n->n; i++) {
            if (!same(args[i].t, element(t))) return fail(c, n->t->line, name, "an element has another type"), nothing(c);
            for (int k = 0; k < each; k++) r.s[i * each + k] = args[i].s[k];
        }
        return r;
    }
    Val r = val(c, t);
    int want_n = words(c, t), have = 0;
    if (t.base == G_STRUCT) {
        Struct *s = &c->structs[t.strukt];
        if (n->n != s->n) return fail(c, n->t->line, name, "wrong number of arguments"), nothing(c);
        for (int i = 0; i < n->n; i++) {
            if (!same(args[i].t, s->f[i].t)) return fail(c, n->t->line, name, "an argument has another type than the field"), nothing(c);
            for (int k = 0; k < words(c, s->f[i].t); k++) r.s[have++] = args[i].s[k];
        }
        return r;
    }
    if (t.base == G_VOID || t.base >= G_SAMPLER2D || !n->n) return fail(c, n->t->line, name, "cannot be constructed so"), nothing(c);
    for (int i = 0; i < n->n; i++) if (args[i].t.base == G_STRUCT || args[i].t.base == G_VOID || args[i].t.base >= G_SAMPLER2D || args[i].t.array) return fail(c, n->t->line, name, "cannot be made of this"), nothing(c);
    if (n->n == 1 && t.cols > 1 && args[0].t.cols > 1) { /* a matrix of another */
        for (int x = 0; x < t.cols; x++) for (int y = 0; y < t.rows; y++) r.s[x * t.rows + y] = x < args[0].t.cols && y < args[0].t.rows ? args[0].s[x * args[0].t.rows + y] : kf(c, x == y);
        return r;
    }
    if (n->n == 1 && is_scalar(args[0].t)) {
        int s = convert(c, args[0].s[0], args[0].t.base, t.base);
        for (int i = 0; i < want_n; i++) r.s[i] = t.cols == 1 || i / t.rows == i % t.rows ? s : kf(c, 0);
        return r;
    }
    for (int i = 0; i < n->n; i++) {
        if (have >= want_n) return fail(c, n->t->line, name, "too many arguments"), nothing(c);
        for (int k = 0; k < words(c, args[i].t) && have < want_n; k++) r.s[have++] = convert(c, args[i].s[k], args[i].t.base, t.base);
    }
    if (have < want_n) return fail(c, n->t->line, name, "not enough data provided for construction"), nothing(c);
    return r;
}

static Val gen_index(C *c, Node *n) {
    Val v = gen(c, n->a), at = gen_value(c, n->b);
    if (c->bad) return nothing(c);
    if (!is_scalar(at.t) || (at.t.base != G_INT && at.t.base != G_UINT)) return fail(c, n->t->line, "[", "the index is not a whole number"), nothing(c);
    GlslType t = v.t;
    int each, count;
    if (t.array) count = t.array, t.array = 0, each = one_words(c, t);
    else if (t.cols > 1 && t.base == G_FLOAT) count = t.cols, each = t.rows, t.cols = 1, t.row_major = 0;
    else if (t.rows > 1) count = t.rows, each = 1, t.rows = 1;
    else return fail(c, n->t->line, "[", "it has no elements"), nothing(c);
    Val r = v;
    r.t = t;
    if (c->slots[at.s[0]].konst) {
        int i = (int)c->slots[at.s[0]].v;
        if (i < 0 || i >= count) return fail(c, n->t->line, "[", "index out of range"), nothing(c);
        r.s = v.s + i * each;
        return r;
    }
    if (!v.mem) { /* registers: they have to lie in a row */
        int row = 1;
        for (int i = 1; i < each * count; i++) row &= v.s[i] == v.s[0] + i;
        if (!v.dyn) row &= c->slots[v.s[0]].group == c->slots[v.s[each * count - 1]].group && c->groups[c->slots[v.s[0]].group].n >= each * count;
        if (!row) {
            if (v.dyn) v = value(c, v);
            Val copy = fresh(c, v.t, 0);
            for (int i = 0; i < each * count && !c->bad; i++) move(c, copy.s[i], v.s[i]);
            v.s = copy.s, v.dyn = 0, v.can = 0;
            r = v, r.t = t;
        }
    }
    int step = count > 1 ? v.s[each] - v.s[0] : 0;
    int i = op3(c, O_SEL, op2(c, O_ULT, at.s[0], konst(c, (unsigned)count)), at.s[0], op3(c, O_SEL, op2(c, O_ILT, at.s[0], konst(c, 0)), konst(c, 0), konst(c, (unsigned)count - 1)));
    if (step != 1) i = op2(c, O_IMUL, i, konst(c, (unsigned)step));
    r.dyn = v.dyn ? op2(c, O_IADD, v.dyn, i) : i;
    r.s = v.s;
    return r;
}

static Val gen_field(C *c, Node *n) {
    Val v = gen(c, n->a);
    const char *f = name_of(c, n->t->id);
    if (c->bad) return nothing(c);
    if (n->op == 1) {
        if (strcmp(f, "length") || !v.t.array) return fail(c, n->t->line, f, "there is no such method"), nothing(c);
        return single(c, INT1, konst(c, v.t.array));
    }
    Val r = v;
    if (v.t.array) return fail(c, n->t->line, f, "an array has no fields"), nothing(c);
    if (v.t.base == G_STRUCT) {
        Struct *s = &c->structs[v.t.strukt];
        int at = 0;
        for (int i = 0; i < s->n; i++) {
            if (s->f[i].name == n->t->id) {
                r.t = s->f[i].t;
                r.s = v.s + at;
                return r;
            }
            at += words(c, s->f[i].t);
        }
        return fail(c, n->t->line, f, "no such field in structure"), nothing(c);
    }
    static const char SETS[3][5] = {"xyzw", "rgba", "stpq"};
    int len = (int)strlen(f), set = -1, seen = 0;
    if (v.t.cols > 1 || v.t.rows == 1 || v.t.base >= G_STRUCT || len > 4) return fail(c, n->t->line, f, "field selection requires structure or vector on left hand side"), nothing(c);
    r.s = get(c, sizeof(int) * 4);
    if (!r.s) return nothing(c);
    for (int i = 0; i < len; i++) {
        int k = -1, which = -1;
        for (int q = 0; q < 3; q++) for (int j = 0; j < 4; j++) if (SETS[q][j] == f[i]) which = q, k = j;
        if (which < 0 || k >= v.t.rows || (set >= 0 && set != which)) return fail(c, n->t->line, f, "illegal vector field selection"), nothing(c);
        set = which;
        if (seen >> k & 1) r.can = 0;
        seen |= 1 << k;
        r.s[i] = v.s[k];
    }
    r.t.rows = (unsigned char)len;
    return r;
}

static int truth(C *c, Node *n) {
    Val v = gen_value(c, n);
    if (!c->bad && (!is_scalar(v.t) || v.t.base != G_BOOL)) fail(c, n->t->line, tok_text(c, n->t), "boolean expression expected");
    return c->bad ? 1 : v.s[0];
}

static Val gen(C *c, Node *n) {
    if (c->bad) return nothing(c);
    switch (n->kind) {
    case E_NUM: return single(c, n->t->kind == T_INT ? INT1 : n->t->kind == T_UINT ? UINT1 : FLOAT1, konst(c, n->t->v));
    case E_NAME: {
        int i = find_sym(c, n->t->id);
        if (i < 0 && !strcmp(name_of(c, n->t->id), "true")) return single(c, BOOL1, konst(c, ~0u));
        if (i < 0 && !strcmp(name_of(c, n->t->id), "false")) return single(c, BOOL1, konst(c, 0));
        if (i < 0 || c->syms[i].kind != S_VAR) return fail(c, n->t->line, name_of(c, n->t->id), "undeclared identifier"), nothing(c);
        Val v = c->syms[i].v;
        v.sym = i + 1;
        if (!c->vertex && c->syms[i].global) {
            const char *s = name_of(c, n->t->id);
            if (!strcmp(s, "gl_FragColor")) c->frag_color = 1;
            else if (!strcmp(s, "gl_FragData")) c->frag_data = 1;
        }
        return v;
    }
    case E_FIELD: return gen_field(c, n);
    case E_INDEX: return gen_index(c, n);
    case E_COMMA: gen(c, n->a); return gen_value(c, n->b);
    case E_CALL: {
        Val *args = get(c, sizeof(Val) * (size_t)(n->n + 1));
        if (!args) return nothing(c);
        for (int i = 0; i < n->n; i++) args[i] = n->op ? gen_value(c, n->args[i]) : gen(c, n->args[i]);
        if (c->bad) return nothing(c);
        if (n->op) return construct(c, n, args);
        int named = 0;
        for (int i = c->funcs_n - 1; i >= 0; i--) {
            Func *f = &c->funcs[i];
            if (f->name != n->t->id) continue;
            named = 1;
            if (f->n != n->n) continue;
            int fits = 1;
            for (int k = 0; k < f->n; k++) fits &= same(f->p[k].t, args[k].t);
            if (fits) return call(c, n, f, args);
        }
        Val r = builtin(c, n, args);
        if (!c->bad && !r.s) fail(c, n->t->line, name_of(c, n->t->id), named ? "no matching overloaded function found" : "no matching function found");
        return c->bad ? nothing(c) : r;
    }
    case E_UNARY: {
        Val v = n->op > 127 ? gen(c, n->a) : gen_value(c, n->a);
        if (c->bad) return v;
        if (n->op > 127) {
            if (!v.can || !numeric(v.t)) return fail(c, n->t->line, tok_text(c, n->t), "l-value required"), nothing(c);
            unsigned one = v.t.base == G_FLOAT ? 0x3F800000 : 1;
            Val k = val(c, element(v.t));
            for (int i = 0; i < v.t.cols * v.t.rows; i++) k.s[i] = konst(c, one);
            store(c, v, arithmetic(c, n->t, n->op == OP2('+', '+') ? '+' : '-', value(c, v), k));
            return v;
        }
        Val r = val(c, v.t);
        int bool1 = v.t.base == G_BOOL && is_scalar(v.t);
        if (n->op == '!' ? !bool1 : n->op == '~' ? (v.t.base != G_INT && v.t.base != G_UINT) || v.t.array : !numeric(v.t)) return fail(c, n->t->line, tok_text(c, n->t), "wrong operand type"), nothing(c);
        for (int i = 0; i < v.t.cols * v.t.rows; i++) r.s[i] = n->op == '+' ? v.s[i] : n->op != '-' ? op1(c, O_NOT, v.s[i]) : v.t.base == G_FLOAT ? op1(c, O_NEG, v.s[i]) : op2(c, O_ISUB, konst(c, 0), v.s[i]);
        return r;
    }
    case E_POST: {
        Val v = gen(c, n->a);
        if (c->bad) return v;
        if (!v.can || !numeric(v.t)) return fail(c, n->t->line, tok_text(c, n->t), "l-value required"), nothing(c);
        Val old = value(c, v), keep = val(c, v.t), k = val(c, v.t);
        for (int i = 0; i < v.t.cols * v.t.rows; i++) {
            keep.s[i] = slots_new(c, 1), move(c, keep.s[i], old.s[i]);
            k.s[i] = konst(c, v.t.base == G_FLOAT ? 0x3F800000 : 1);
        }
        store(c, v, arithmetic(c, n->t, n->op == OP2('+', '+') ? '+' : '-', keep, k));
        return keep;
    }
    case E_ASSIGN: {
        Val to = gen(c, n->a), from = gen_value(c, n->b);
        if (c->bad) return to;
        if (!to.can) return fail(c, n->t->line, tok_text(c, n->t), "l-value required (it cannot be modified)"), nothing(c);
        if (n->op != '=') {
            int op = n->op > 0x4000 ? n->op == OP3('<', '<', '=') ? OP2('<', '<') : OP2('>', '>') : n->op & 127;
            from = arithmetic(c, n->t, op, value(c, to), from);
        }
        if (!c->bad && !same(to.t, from.t)) return fail(c, n->t->line, "assign", "cannot convert between these types"), nothing(c);
        store(c, to, from);
        return to;
    }
    case E_COND: {
        int b = truth(c, n->a);
        if (c->bad) return nothing(c);
        if (n->effects && !c->slots[b].konst) { /* only one side may be done */
            int depth = c->masks_n;
            Val r = {0};
            int yes = slots_new(c, 1), no = slots_new(c, 1);
            emit(c, O_AND, yes, b, mask_now(c), 0);
            move(c, no, mask_now(c)), emit(c, O_ANDN, no, b, 0, 0);
            for (int k = 0; k < 2 && !c->bad; k++) {
                int jump = emit(c, O_JUMPZ, 0, k ? no : yes, 0, 0);
                mask_push(c, k ? no : yes, M_IF);
                Val v = gen_value(c, k ? n->c : n->b);
                if (!k) {
                    r = fresh(c, v.t, 0);
                } else if (!c->bad && !same(r.t, v.t)) fail(c, n->t->line, ":", "the two sides have different types");
                store(c, r, v);
                mask_pop(c, depth);
                label(c);
                if (jump < c->code_n) c->code[jump].c = c->code_n - 1;
            }
            r.can = 0;
            for (int i = 0; i < words(c, r.t) && !c->bad; i++) c->groups[c->slots[r.s[i]].group].keep |= 2;
            return r;
        }
        Val x = gen_value(c, n->b), y = gen_value(c, n->c);
        if (c->bad) return nothing(c);
        if (!same(x.t, y.t)) return fail(c, n->t->line, ":", "the two sides have different types"), nothing(c);
        if (c->slots[b].konst) return c->slots[b].v ? x : y;
        Val r = val(c, x.t);
        for (int i = 0; i < words(c, x.t); i++) r.s[i] = x.s[i] == y.s[i] ? x.s[i] : op3(c, O_SEL, b, x.s[i], y.s[i]);
        return r;
    }
    case E_BIN: break;
    }
    int op = n->op;
    if (op == OP2('&', '&') || op == OP2('|', '|') || op == OP2('^', '^')) {
        int a = truth(c, n->a);
        if (op != OP2('^', '^') && n->b->effects && !c->bad) { /* the right side only where it matters */
            int depth = c->masks_n, m = slots_new(c, 1), keep = slots_new(c, 1);
            move(c, keep, a);
            if (op == OP2('&', '&')) emit(c, O_AND, m, a, mask_now(c), 0);
            else move(c, m, mask_now(c)), emit(c, O_ANDN, m, a, 0, 0);
            int jump = emit(c, O_JUMPZ, 0, m, 0, 0);
            mask_push(c, m, M_IF);
            int b = truth(c, n->b);
            emit(c, O_MOVM, keep, b, m, 0);
            mask_pop(c, depth);
            label(c);
            if (jump < c->code_n) c->code[jump].c = c->code_n - 1;
            return single(c, BOOL1, keep);
        }
        int b = truth(c, n->b);
        if (c->bad) return nothing(c);
        return single(c, BOOL1, op2(c, op == OP2('&', '&') ? O_AND : op == OP2('|', '|') ? O_OR : O_XOR, a, b));
    }
    Val a = gen_value(c, n->a);
    if (n->b->effects && !c->bad) { /* the right side may change what the left one was made of */
        Val keep = val(c, a.t);
        for (int i = 0; i < words(c, a.t); i++) keep.s[i] = c->slots[a.s[i]].pre ? a.s[i] : slots_new(c, 1), move(c, keep.s[i], a.s[i]);
        a = keep;
    }
    Val b = gen_value(c, n->b);
    if (c->bad) return nothing(c);
    switch (op) {
    case OP2('=', '='): case OP2('!', '='): {
        if (!same(a.t, b.t) || a.t.base == G_VOID || has_sampler(c, a.t)) return fail(c, n->t->line, tok_text(c, n->t), "wrong operand types: no such comparison"), nothing(c);
        int e = equal(c, a, b);
        return single(c, BOOL1, op == OP2('!', '=') ? op1(c, O_NOT, e) : e);
    }
    case '<': case '>': case OP2('<', '='): case OP2('>', '='): {
        if (!is_scalar(a.t) || !same(a.t, b.t) || !numeric(a.t)) return fail(c, n->t->line, tok_text(c, n->t), "wrong operand types: no such comparison"), nothing(c);
        int swap = (op & 127) == '>', eq = op > 127, o = a.t.base == G_FLOAT ? (eq ? O_LE : O_LT) : a.t.base == G_INT ? (eq ? O_ILE : O_ILT) : eq ? O_ULE : O_ULT;
        return single(c, BOOL1, op2(c, o, swap ? b.s[0] : a.s[0], swap ? a.s[0] : b.s[0]));
    }
    }
    return arithmetic(c, n->t, op, a, b);
}

static int const_int(C *c) {
    int line = peek(c)->line;
    Val v = gen_value(c, assignment(c));
    if (c->bad) return 1;
    if (!is_scalar(v.t) || (v.t.base != G_INT && v.t.base != G_UINT) || !c->slots[v.s[0]].konst) return fail(c, line, "[]", "a constant whole number is needed"), 1;
    int n = (int)c->slots[v.s[0]].v;
    if (n < 1 || n > 65535) return fail(c, line, "[]", "the size must be from 1 to 65535"), 1;
    return n;
}

/* ---- statements ---- */

static int declare(C *c, int name, Val v, int line) {
    for (int i = c->scope; i < c->syms_n; i++) if (c->syms[i].name == name && c->syms[i].kind == S_VAR && !(c->syms[i].global == 2)) return fail(c, line, name_of(c, name), "redefinition"), -1;
    if (c->syms_n >= 8000) return fail(c, line, "", "too many names"), -1;
    c->syms[c->syms_n] = (Sym){name, S_VAR, v, 0, 0, 0};
    return c->syms_n++;
}

typedef struct { int constant, in, out, uniform, attribute, varying, flat, location, std140, row_major, any, binding; } Quals;
static int qualifiers(C *c, Quals *q) {
    memset(q, 0, sizeof(*q));
    q->location = -1;
    for (;; q->any = 1) {
        if (take_word(c, "const")) q->constant = 1;
        else if (take_word(c, "uniform")) q->uniform = 1;
        else if (!c->v300 && take_word(c, "attribute")) q->attribute = 1;
        else if (!c->v300 && take_word(c, "varying")) q->varying = 1;
        else if (take_word(c, "in")) q->in = 1;
        else if (take_word(c, "out")) q->out = 1;
        else if (take_word(c, "inout")) q->in = q->out = 1;
        else if (c->v300 && take_word(c, "flat")) q->flat = 1;
        else if (take_word(c, "highp") || take_word(c, "mediump") || take_word(c, "lowp") || take_word(c, "invariant") || (c->v300 && (take_word(c, "smooth") || take_word(c, "centroid")))) continue;
        else if (c->v300 && take_word(c, "layout")) {
            want(c, '(');
            do {
                if (take_word(c, "location")) want(c, '='), q->location = (int)peek(c)->v, c->at++;
                else if (take_word(c, "row_major")) q->row_major = 1;
                else if (take_word(c, "column_major")) q->row_major = 2;
                else if (take_word(c, "std140") || take_word(c, "shared") || take_word(c, "packed")) q->std140 = 1;
                else fail(c, peek(c)->line, tok_text(c, peek(c)), "not known in layout()");
            } while (!c->bad && take(c, ','));
            want(c, ')');
        } else return q->any;
        if (c->bad) return 0;
    }
}

static void array_size(C *c, GlslType *t, int may_be_open) {
    if (!take(c, '[')) return;
    if (t->array) fail(c, peek(c)->line, "[]", "arrays of arrays are not there");
    if (may_be_open && is_op(c, ']')) t->array = 65535;
    else t->array = (unsigned short)const_int(c);
    want(c, ']');
}
static int struct_spec(C *c, GlslType *t);
static int type_spec(C *c, GlslType *t) {
    const Tok *k = peek(c);
    if (is_word(c, "struct")) {
        if (!struct_spec(c, t)) return 0;
    } else if (k->kind != T_NAME || !type_named(c, k->id, t)) return fail(c, k->line, tok_text(c, k), "syntax error, a type is expected"), 0;
    else c->at++;
    if (c->v300) array_size(c, t, 1);
    return !c->bad;
}
static int fields(C *c, Field *f, int most, int row_major) {
    int n = 0;
    want(c, '{');
    while (!c->bad && !take(c, '}')) {
        Quals q;
        GlslType t;
        qualifiers(c, &q);
        if (!type_spec(c, &t)) break;
        int rows = q.row_major ? q.row_major == 1 : row_major;
        do {
            const Tok *k = peek(c);
            GlslType one = t;
            if (k->kind != T_NAME || n == most) { fail(c, k->line, tok_text(c, k), "syntax error, a field's name is expected"); break; }
            c->at++;
            array_size(c, &one, 0);
            if (one.cols > 1) one.row_major = (unsigned char)rows;
            for (int i = 0; i < n; i++) if (f[i].name == k->id) fail(c, k->line, name_of(c, k->id), "redefinition");
            f[n].name = k->id, f[n++].t = one;
        } while (!c->bad && take(c, ','));
        want(c, ';');
    }
    if (!c->bad && !n) fail(c, peek(c)->line, "{}", "there are no fields");
    return n;
}
static int struct_new(C *c, int name, Field *f, int n) {
    if (c->structs_n == 256) return fail(c, peek(c)->line, "struct", "too many"), 0;
    Struct *s = &c->structs[c->structs_n];
    s->name = name, s->n = n, s->words = 0;
    s->f = get(c, sizeof(Field) * (size_t)(n + 1));
    if (!s->f) return 0;
    memcpy(s->f, f, sizeof(Field) * (size_t)n);
    long long all = 0;
    for (int i = 0; i < n; i++) all += (long long)one_words(c, f[i].t) * (f[i].t.array ? f[i].t.array : 1);
    if (all > 100000) return fail(c, peek(c)->line, "struct", "too large"), 0;
    s->words = (int)all;
    return c->structs_n++;
}
static int struct_spec(C *c, GlslType *t) {
    c->at++;
    int name = -1, line = peek(c)->line;
    if (peek(c)->kind == T_NAME) name = peek(c)->id, c->at++;
    Field *mine = get(c, sizeof(Field) * 256);
    if (!mine) return 0;
    int n = fields(c, mine, 256, 0);
    if (c->bad) return 0;
    int k = struct_new(c, name, mine, n);
    *t = (GlslType){G_STRUCT, 1, 1, 0, (short)k, 0};
    if (name < 0) return !c->bad;
    for (int i = c->scope; i < c->syms_n; i++) if (c->syms[i].name == name && c->syms[i].global != 2) return fail(c, line, name_of(c, name), "redefinition"), 0;
    if (c->syms_n >= 8000) return fail(c, line, "", "too many names"), 0;
    c->syms[c->syms_n++] = (Sym){name, S_TYPE, {0}, k, 0, 0};
    return !c->bad;
}

/* After a type: names, sizes, beginnings. */
static void declaration(C *c, GlslType t, Quals *q) {
    if (is_op(c, ';')) { c->at++; return; }
    do {
        const Tok *k = peek(c);
        GlslType one = t;
        if (k->kind != T_NAME) { fail(c, k->line, tok_text(c, k), "syntax error, a name is expected"); return; }
        c->at++;
        array_size(c, &one, 1);
        if (one.base == G_VOID || one.base >= G_SAMPLER2D || (one.base == G_STRUCT && has_sampler(c, one))) { fail(c, k->line, name_of(c, k->id), "a variable cannot be of this type"); return; }
        Val from = {0};
        if (take(c, '=')) {
            from = gen_value(c, assignment(c));
            if (c->bad) return;
            if (one.array == 65535) one.array = from.t.array;
            if (!same(one, from.t)) { fail(c, k->line, name_of(c, k->id), "cannot convert the first value to the variable's type"); return; }
        } else if (q->constant || one.array == 65535) { fail(c, k->line, name_of(c, k->id), "it needs a first value"); return; }
        Val v;
        int known = from.s != NULL && q->constant;
        for (int i = 0; known && i < words(c, one); i++) known = c->slots[from.s[i]].pre;
        if (known) v = from, v.can = 0; /* (no registers of its own) */
        else {
            v = fresh(c, one, !from.s);
            if (from.s && !c->bad) for (int i = 0; i < words(c, one); i++) move(c, v.s[i], from.s[i]);
            v.can = !q->constant;
        }
        declare(c, k->id, v, k->line);
    } while (!c->bad && take(c, ','));
    want(c, ';');
}

static int starts_type(C *c) {
    static const char *const WORDS[] = {"const", "highp", "mediump", "lowp", "struct", "invariant", "in", "out", NULL};
    GlslType t;
    const Tok *k = peek(c);
    if (k->kind != T_NAME) return 0;
    for (int i = 0; WORDS[i]; i++) if (is_word(c, WORDS[i])) return 1;
    if (!type_named(c, k->id, &t)) return 0;
    const Tok *next = k + 1; /* vec3(...) is a value */
    if (next->kind == T_OP && next->op == '[') {
        int deep = 0;
        do deep += next->kind == T_OP ? (next->op == '[') - (next->op == ']') : 0; while (next++->kind != T_END && deep);
        next--;
        if (next->kind == T_OP && next->op == ']') next++;
    }
    return !(next->kind == T_OP && next->op == '(');
}

static void statement(C *c, int own_scope);

static void skip_to(C *c, int close) { /* past the bracket that belongs to one before here */
    int deep = 1, open = close == ')' ? '(' : '{';
    while (!c->bad) {
        const Tok *t = peek(c);
        if (t->kind == T_END) { fail(c, t->line, "the end", close == ')' ? "')' is missing" : "'}' is missing"); return; }
        c->at++;
        if (t->kind == T_OP) deep += (t->op == open) - (t->op == close);
        if (!deep) return;
    }
}
static void scoped(C *c, int own_scope) {
    int scope = c->scope, n = c->syms_n;
    if (own_scope) c->scope = n;
    statement(c, 0);
    if (own_scope) c->scope = scope, c->syms_n = c->bad ? c->syms_n : n;
}

static void if_statement(C *c) {
    want(c, '(');
    int b = truth(c, expression(c)), depth = c->masks_n;
    want(c, ')');
    if (c->bad) return;
    if (c->slots[b].konst) { /* only one of them is ever done */
        int yes = c->slots[b].v != 0;
        for (int k = 0; k < 2 && !c->bad; k++) {
            int n = c->code_n, loops = c->loops_n;
            c->checking += k == yes;
            scoped(c, 1);
            c->checking -= k == yes;
            if (k == yes) c->code_n = n, c->loops_n = loops;
            if (!k && !take_word(c, "else")) return;
        }
        return;
    }
    int yes = slots_new(c, 1), no = slots_new(c, 1);
    emit(c, O_AND, yes, b, mask_now(c), 0);
    move(c, no, mask_now(c)), emit(c, O_ANDN, no, b, 0, 0);
    for (int k = 0; k < 2 && !c->bad; k++) {
        int jump = emit(c, O_JUMPZ, 0, k ? no : yes, 0, 0);
        mask_push(c, k ? no : yes, M_IF);
        scoped(c, 1);
        mask_pop(c, depth);
        label(c);
        if (jump < c->code_n) c->code[jump].c = c->code_n - 1;
        if (!k && !take_word(c, "else")) return;
    }
}

static void loop_statement(C *c, int kind) { /* 'f', 'w', 'd' */
    int scope = c->scope, syms = c->syms_n, depth = c->masks_n;
    c->scope = syms;
    int cond = -1, inc = -1, end = 0;
    if (kind != 'd') want(c, '(');
    if (kind == 'f') {
        if (!take(c, ';')) {
            if (starts_type(c)) {
                Quals q;
                GlslType t;
                qualifiers(c, &q);
                if (type_spec(c, &t)) declaration(c, t, &q);
            } else gen(c, expression(c)), want(c, ';');
        }
        cond = c->at;
        while (!c->bad && !is_op(c, ';')) if (c->at++, peek(c)->kind == T_END) fail(c, peek(c)->line, "for", "';' is missing");
        c->at++;
        inc = c->at;
        skip_to(c, ')');
        end = c->at;
        c->at = cond;
    } else cond = c->at;
    if (c->bad) return;
    int live = slots_new(c, 1);
    move(c, live, mask_now(c));
    int top = c->code_n;
    label(c);
    mask_push(c, live, M_LOOP);
    int out = -1;
    if (kind != 'd' && !(kind == 'f' && is_op(c, ';'))) {
        int b;
        if (starts_type(c)) { /* while (bool b = ...) */
            Quals q;
            GlslType t;
            qualifiers(c, &q), type_spec(c, &t);
            const Tok *k = peek(c);
            c->at++;
            want(c, '=');
            Val from = gen_value(c, assignment(c)), v = fresh(c, BOOL1, 0);
            if (!c->bad && !same(from.t, BOOL1)) fail(c, k->line, "=", "boolean expression expected");
            if (c->bad) return;
            move(c, v.s[0], from.s[0]), declare(c, k->id, v, k->line);
            b = v.s[0];
        } else b = truth(c, expression(c));
        int t = slots_new(c, 1);
        emit(c, O_AND, t, live, b, 0);
        move(c, live, t);
        out = emit(c, O_JUMPZ, 0, live, 0, 0);
    }
    if (kind == 'w') want(c, ')');
    if (kind == 'f') c->at = c->bad ? c->at : end;
    int body = slots_new(c, 1);
    move(c, body, live);
    mask_push(c, body, M_BODY);
    scoped(c, kind == 'd');
    int after = c->at;
    mask_pop(c, depth + 1);
    if (c->bad) return;
    label(c);
    if (kind == 'f') {
        c->at = inc;
        if (!is_op(c, ')')) gen(c, expression(c)), want(c, ')');
        if (!c->bad) c->at = after;
    } else if (kind == 'd') {
        if (!take_word(c, "while")) { fail(c, peek(c)->line, tok_text(c, peek(c)), "syntax error, 'while' is missing"); return; }
        want(c, '(');
        int b = truth(c, expression(c)), t = slots_new(c, 1);
        want(c, ')'), want(c, ';');
        emit(c, O_AND, t, live, b, 0);
        move(c, live, t);
        out = -1;
    }
    int stop = emit(c, O_JUMPZ, 0, live, 0, 0);
    int back = emit(c, O_JUMP, 0, 0, 0, top);
    mask_pop(c, depth);
    label(c);
    if (c->bad) return;
    if (out >= 0) c->code[out].c = c->code_n - 1;
    c->code[stop].c = c->code_n - 1;
    if (c->loops_n == 4000) { fail(c, peek(c)->line, "for", "too many loops"); return; }
    c->loops[c->loops_n].from = top, c->loops[c->loops_n++].to = back;
    c->scope = scope, c->syms_n = syms;
}

static void switch_statement(C *c) {
    int scope = c->scope, syms = c->syms_n, depth = c->masks_n, line = peek(c)->line;
    want(c, '(');
    Val v = gen_value(c, expression(c));
    want(c, ')'), want(c, '{');
    if (c->bad) return;
    if (!is_scalar(v.t) || (v.t.base != G_INT && v.t.base != G_UINT)) { fail(c, line, "switch", "a whole number is needed"); return; }
    c->scope = syms;
    /* first, who goes where */
    int start = c->at, hits[256], n = 0, other = -1, some = konst(c, 0);
    for (int deep = 0; !c->bad;) {
        const Tok *t = peek(c);
        if (t->kind == T_END) { fail(c, line, "switch", "'}' is missing"); return; }
        if (t->kind == T_OP && t->op == '}' && !deep) break;
        if (t->kind == T_OP) deep += (t->op == '{') - (t->op == '}');
        if (!deep && (is_word(c, "case") || is_word(c, "default"))) {
            if (n == 256) { fail(c, line, "switch", "too many cases"); return; }
            if (take_word(c, "default")) other = n, hits[n++] = 0;
            else {
                c->at++;
                Val k = gen_value(c, assignment(c));
                if (c->bad) return;
                if (!same(k.t, v.t)) { fail(c, t->line, "case", "it has another type than the switch"); return; }
                hits[n] = op2(c, O_IEQ, v.s[0], k.s[0]);
                some = op2(c, O_OR, some, hits[n++]);
            }
            continue;
        }
        c->at++;
    }
    if (other >= 0) hits[other] = op1(c, O_NOT, some);
    for (int i = 0; i < n && !c->bad; i++) { /* (what is asked may change on the way) */
        if (c->slots[hits[i]].pre) continue;
        int keep = slots_new(c, 1);
        move(c, keep, hits[i]), hits[i] = keep;
    }
    if (c->bad) return;
    c->at = start;
    int live = slots_new(c, 1), act = slots_new(c, 1), k = 0;
    move(c, live, mask_now(c)), move(c, act, konst(c, 0));
    mask_push(c, live, M_SWITCH), mask_push(c, act, M_CASE);
    int jump = -1;
    while (!c->bad && !is_op(c, '}')) {
        if (is_word(c, "case") || is_word(c, "default")) {
            if (take_word(c, "case")) (void)assignment(c);
            else c->at++;
            want(c, ':');
            if (jump >= 0) { label(c); c->code[jump].c = c->code_n - 1; }
            int t = slots_new(c, 1);
            emit(c, O_AND, t, live, hits[k < n ? k : 0], 0), k++;
            emit(c, O_ORD, act, t, 0, 0);
            jump = emit(c, O_JUMPZ, 0, act, 0, 0);
        } else if (jump < 0) fail(c, peek(c)->line, "switch", "a statement before the first case");
        else statement(c, 1);
    }
    c->at++;
    mask_pop(c, depth);
    label(c);
    if (jump >= 0 && !c->bad) c->code[jump].c = c->code_n - 1;
    c->scope = scope, c->syms_n = syms;
}

static void statement(C *c, int own_scope) {
    const Tok *t = peek(c);
    (void)own_scope;
    if (c->bad) return;
    if (++c->depth > 200) fail(c, t->line, "{", "too deep");
    if (take(c, '{')) {
        int scope = c->scope, n = c->syms_n;
        c->scope = n;
        while (!c->bad && !take(c, '}')) {
            if (peek(c)->kind == T_END) fail(c, peek(c)->line, "the end", "syntax error, '}' is missing");
            statement(c, 1);
        }
        c->scope = scope, c->syms_n = n;
    } else if (take(c, ';')) (void)0;
    else if (take_word(c, "if")) if_statement(c);
    else if (take_word(c, "for")) loop_statement(c, 'f');
    else if (take_word(c, "while")) loop_statement(c, 'w');
    else if (take_word(c, "do")) loop_statement(c, 'd');
    else if (c->v300 && take_word(c, "switch")) switch_statement(c);
    else if (take_word(c, "return")) {
        if (!is_op(c, ';')) {
            Val v = gen_value(c, expression(c));
            if (!c->bad && (!same(v.t, c->func->t) || v.t.base == G_VOID)) fail(c, t->line, "return", "the value has another type than the function");
            if (c->bad) (void)0;
            else if (c->ret_mask) store(c, c->ret, v);
            else c->ret = v;
        } else if (c->func->t.base != G_VOID) fail(c, t->line, "return", "a value is missing");
        want(c, ';');
        if (c->ret_mask && !c->bad) {
            int i = c->masks_n - 1;
            while (i > 0 && c->masks[i].kind != M_FUNC) i--;
            leave(c, i);
        }
    } else if (is_word(c, "break") || is_word(c, "continue")) {
        int go_on = is_word(c, "continue"), i = c->masks_n - 1;
        c->at++;
        want(c, ';');
        for (; i >= 0; i--) {
            int k = c->masks[i].kind;
            if (k == M_FUNC) i = 0;
            else if (go_on ? k == M_BODY : k == M_LOOP || k == M_SWITCH) break;
        }
        if (i < 0) fail(c, t->line, go_on ? "continue" : "break", "it is not in a loop");
        else leave(c, i);
    } else if (!c->vertex && take_word(c, "discard")) {
        want(c, ';');
        emit(c, O_ORD, c->kill, mask_now(c), 0, 0);
        if (c->cur) leave(c, 0);
        emit(c, O_DEAD, 0, c->kill, 0, 0);
    } else if (take_word(c, "precision")) c->at += 2, want(c, ';');
    else if (starts_type(c)) {
        Quals q;
        GlslType ty;
        qualifiers(c, &q);
        if (type_spec(c, &ty)) declaration(c, ty, &q);
    } else gen(c, expression(c)), want(c, ';');
    c->depth--;
}

/* Reads a function's body with its parameters bound to `args`. */
static void body_of(C *c, Func *f, Val *bound) {
    int scope = c->scope, floor = c->floor, syms = c->syms_n, at = c->at, masks = c->masks_n, cur = c->cur, ret_mask = c->ret_mask;
    Func *func = c->func;
    Val ret = c->ret;
    c->floor = c->scope = c->syms_n;
    c->func = f;
    c->ret_mask = 0;
    for (int i = 0; i < f->n; i++) if (f->p[i].name >= 0) declare(c, f->p[i].name, bound[i], 0);
    c->ret = (Val){0};
    if (!f->simple || c->checking) {
        c->ret = f->t.base == G_VOID ? nothing(c) : fresh(c, f->t, 1);
        c->ret_mask = slots_new(c, 1);
        move(c, c->ret_mask, mask_now(c));
        mask_push(c, c->ret_mask, M_FUNC);
    } else if (c->masks_n) mask_push(c, c->cur, M_FUNC);
    c->at = f->body;
    f->busy = 1;
    while (!c->bad && !take(c, '}')) {
        if (peek(c)->kind == T_END) fail(c, peek(c)->line, "the end", "syntax error, '}' is missing");
        statement(c, 1);
    }
    f->busy = 0;
    if (c->checking && !c->bad) for (int i = 0, k = c->floor; i < f->n; i++) if (f->p[i].name >= 0) f->p[i].written |= c->syms[k++].written;
    Val r = c->ret;
    if (c->bad) return;
    f->returns = c->at;
    c->scope = scope, c->floor = floor, c->syms_n = syms, c->at = at, c->masks_n = masks, c->cur = cur, c->ret_mask = ret_mask, c->func = func;
    c->ret = ret;
    bound[f->n] = r;
}

static Val call(C *c, Node *n, Func *f, Val *args) {
    Val *bound = get(c, sizeof(Val) * (size_t)(f->n + 1));
    const char *name = name_of(c, f->name);
    if (!bound) return nothing(c);
    int outs = 0;
    for (int i = 0; i < f->n; i++) {
        outs |= f->p[i].out;
        if (f->p[i].out && !args[i].can) return fail(c, n->t->line, name, "an 'out' argument cannot be modified"), nothing(c);
        if (f->p[i].out && args[i].sym) c->syms[args[i].sym - 1].written = 1;
    }
    if (c->checking) { /* (functions are looked through one by one) */
        Val r = f->t.base == G_VOID ? nothing(c) : fresh(c, f->t, 0);
        r.can = 0;
        if (f->t.base == G_VOID) r.t = VOID1;
        for (int i = 0; i < f->n; i++) if (f->p[i].out) for (int k = 0; k < words(c, f->p[i].t) && !args[i].mem && !c->bad; k++) emit(c, O_MOVM, args[i].s[k], konst(c, 0), mask_now(c), 0);
        return r;
    }
    if (f->busy) return fail(c, n->t->line, name, "a function must not call itself"), nothing(c);
    if (!f->body) return fail(c, n->t->line, name, "the function has no body"), nothing(c);
    for (int i = 0; i < f->n; i++) {
        if (f->p[i].t.base >= G_SAMPLER2D || (f->p[i].t.base == G_STRUCT && has_sampler(c, f->p[i].t))) { bound[i] = args[i], bound[i].can = 0; continue; }
        Val v = f->p[i].in ? value(c, args[i]) : (Val){0};
        int direct = f->p[i].in && !f->p[i].out && !f->p[i].written;
        for (int k = 0; direct && !c->bad && k < words(c, f->p[i].t); k++) {
            const Slot *s = &c->slots[v.s[k]];
            direct = s->pre || (args[i].sym && !outs && !c->syms[args[i].sym - 1].global) || (!args[i].sym && c->groups[s->group].n == 1);
        }
        if (direct) { bound[i] = v, bound[i].can = 0, bound[i].sym = 0; continue; }
        bound[i] = fresh(c, f->p[i].t, !f->p[i].in);
        if (f->p[i].in && !c->bad) for (int k = 0; k < words(c, v.t); k++) move(c, bound[i].s[k], v.s[k]);
    }
    if (c->bad) return nothing(c);
    if (++c->depth > 150) return fail(c, n->t->line, name, "too deep"), nothing(c);
    body_of(c, f, bound);
    c->depth--;
    if (c->bad) return nothing(c);
    for (int i = 0; i < f->n; i++) if (f->p[i].out) store(c, args[i], bound[i]);
    Val r = f->t.base == G_VOID ? nothing(c) : bound[f->n];
    if (!r.s) return fail(c, n->t->line, name, "the function returns no value"), nothing(c);
    r.can = 0, r.sym = 0;
    if (f->t.base == G_VOID) r.t = VOID1;
    return r;
}

/* ---- the whole program ---- */

static void uniform_add(C *c, const char *name, GlslType t, int block, int at) {
    GlslShader *o = c->out;
    if (t.base == G_STRUCT) {
        Struct *s = &c->structs[t.strukt];
        for (int i = 0; i < (t.array ? t.array : 1) && !c->bad; i++) {
            if (block) at = up(at, 4);
            for (int k = 0; k < s->n && !c->bad; k++) {
                char more[128];
                if (t.array) snprintf(more, sizeof(more), "%s[%d].%s", name, i, name_of(c, s->f[k].name));
                else snprintf(more, sizeof(more), "%s%s%s", name, name[0] ? "." : "", name_of(c, s->f[k].name));
                if (block) at = up(at, align_of(s->f[k].t));
                uniform_add(c, more, s->f[k].t, block, at);
                at = place(c, s->f[k].t, at, block, NULL);
            }
            if (block) at = up(at, 4);
        }
        return;
    }
    if (o->uniforms_n % 64 == 0) {
        GlslUniform *more = realloc(o->uniforms, sizeof(GlslUniform) * (size_t)(o->uniforms_n + 64));
        if (!more || o->uniforms_n > 8000) { c->bad = 1; return; }
        o->uniforms = more;
    }
    GlslUniform *u = &o->uniforms[o->uniforms_n++];
    snprintf(u->name, sizeof(u->name), "%s%s", name, t.array ? "[0]" : "");
    u->t = t, u->block = block, u->at = at;
    u->column = t.cols > 1 ? (block ? 4 : t.rows) : 0;
    u->step = !t.array ? 0 : block ? up(place(c, element(t), 0, 1, NULL), 4) : t.cols * t.rows;
}

static GlslVar *interface_var(C *c, GlslVar **list, int *n, const char *name, GlslType t, int line) {
    if (*n % 32 == 0) {
        GlslVar *more = realloc(*list, sizeof(GlslVar) * (size_t)(*n + 32));
        if (!more) return c->bad = 1, NULL;
        *list = more;
    }
    if (strlen(name) > 63 || *n >= 128) return fail(c, line, name, "too long a name, or too many"), NULL;
    GlslVar *v = &(*list)[(*n)++];
    memset(v, 0, sizeof(*v));
    snprintf(v->name, sizeof(v->name), "%s", name);
    v->t = t, v->location = -1;
    return v;
}
static Val interface_val(C *c, GlslType t, int out) {
    Val v = fresh(c, t, 0);
    if (!c->bad) c->groups[c->slots[v.s[0]].group].keep = 1;
    v.can = (unsigned char)out;
    return v;
}
static Val special(C *c, const char *name, GlslType t, int out, int *reg) {
    Val v = interface_val(c, t, out);
    int k = declare(c, intern(c, name, (int)strlen(name)), v, 0);
    if (k >= 0) c->syms[k].global = 2;
    *reg = c->bad ? 0 : v.s[0];
    return v;
}
static void special_const(C *c, const char *name, int v) {
    int k = declare(c, intern(c, name, (int)strlen(name)), single(c, INT1, konst(c, (unsigned)v)), 0);
    if (k >= 0) c->syms[k].global = 2;
}

static void function(C *c, GlslType t, const Tok *name) {
    Func f = {name->id, 0, 0, 0, 0, t, get(c, sizeof(Param) * 64), 0};
    if (!f.p) return;
    if (take_word(c, "void") && !is_op(c, ')')) { fail(c, name->line, "void", "a parameter cannot be void"); return; }
    while (!c->bad && !take(c, ')')) {
        Quals q;
        Param *p = &f.p[f.n];
        if (f.n == 63) { fail(c, name->line, name_of(c, name->id), "too many parameters"); return; }
        qualifiers(c, &q);
        if (!type_spec(c, &p->t)) return;
        p->name = -1, p->out = q.out, p->in = !q.out || q.in, p->written = q.out;
        if (peek(c)->kind == T_NAME) p->name = peek(c)->id, c->at++;
        array_size(c, &p->t, 0);
        if (p->t.base == G_VOID) { fail(c, name->line, "void", "a parameter cannot be void"); return; }
        f.n++;
        if (!is_op(c, ')')) want(c, ',');
    }
    Func *mine = NULL;
    for (int i = 0; i < c->funcs_n; i++) {
        Func *g = &c->funcs[i];
        int equal_ = g->name == f.name && g->n == f.n;
        for (int k = 0; equal_ && k < f.n; k++) equal_ = same(g->p[k].t, f.p[k].t);
        if (!equal_) continue;
        if (!same(g->t, t)) { fail(c, name->line, name_of(c, name->id), "it was declared with another type before"); return; }
        mine = g;
    }
    if (!mine) {
        if (c->funcs_n == 2000) { fail(c, name->line, name_of(c, name->id), "too many functions"); return; }
        mine = &c->funcs[c->funcs_n++];
        *mine = f;
    }
    if (take(c, ';')) return;
    want(c, '{');
    if (c->bad) return;
    if (mine->body) { fail(c, name->line, name_of(c, name->id), "function already has a body"); return; }
    mine->p = f.p;
    mine->body = c->at;
    /* where does it return? */
    int deep = 1, returns = 0, last = 0;
    for (int i = c->at; i < c->tok_n && deep; i++) {
        const Tok *k = &c->tok[i];
        if (k->kind == T_OP) deep += (k->op == '{') - (k->op == '}');
        if (k->kind != T_NAME || strcmp(name_of(c, k->id), "return")) continue;
        returns++;
        int j = i;
        while (j < c->tok_n && !(c->tok[j].kind == T_OP && c->tok[j].op == ';')) j++;
        const Tok *before = &c->tok[i - 1];
        last = deep == 1 && j + 1 < c->tok_n && c->tok[j + 1].kind == T_OP && c->tok[j + 1].op == '}' && before->kind == T_OP && (before->op == ';' || before->op == '{' || before->op == '}');
    }
    mine->simple = !returns || (returns == 1 && last);
    /* read it once for its mistakes; what comes out is thrown away */
    int n = c->code_n, loops = c->loops_n;
    Val *bound = get(c, sizeof(Val) * (size_t)(mine->n + 1));
    if (!bound) return;
    c->checking++;
    for (int i = 0; i < mine->n; i++) {
        if (has_sampler(c, mine->p[i].t)) {
            bound[i] = val(c, mine->p[i].t);
            bound[i].mem = 1;
        } else bound[i] = fresh(c, mine->p[i].t, 0);
    }
    if (!returns && t.base != G_VOID) fail(c, name->line, name_of(c, name->id), "function does not return a value");
    body_of(c, mine, bound);
    c->checking--;
    c->code_n = n, c->loops_n = loops;
    if (!c->bad) c->at = mine->returns;
}

static void global(C *c) {
    Quals q;
    GlslType t;
    if (take(c, ';')) return;
    if (take_word(c, "precision")) {
        c->at += 2;
        want(c, ';');
        return;
    }
    qualifiers(c, &q);
    if (c->bad) return;
    const Tok *k = peek(c);
    if (q.any && take(c, ';')) return; /* (a default for layouts) */
    if (q.any && k->kind == T_NAME && find_sym(c, k->id) >= 0 && c->syms[find_sym(c, k->id)].kind == S_VAR && !q.uniform) { /* invariant gl_Position; */
        do c->at++; while (take(c, ','));
        want(c, ';');
        return;
    }
    if (q.uniform && k->kind == T_NAME && !type_named(c, k->id, &t) && !is_word(c, "struct")) { /* a block */
        GlslShader *o = c->out;
        c->at++;
        if (!c->v300) { fail(c, k->line, name_of(c, k->id), "syntax error, a type is expected"); return; }
        Field *f = get(c, sizeof(Field) * 256);
        if (!f) return;
        int n = fields(c, f, 256, q.row_major == 1);
        if (c->bad) return;
        int s = struct_new(c, -1, f, n), named = peek(c)->kind == T_NAME, inst = named ? peek(c)->id : -1, line = k->line;
        GlslType whole = {G_STRUCT, 1, 1, 0, (short)s, 0};
        if (named) c->at++, array_size(c, &whole, 0);
        want(c, ';');
        int times = whole.array ? whole.array : 1, first = o->blocks_n, size = up(place(c, element(whole), 0, 1, NULL), 4);
        if (c->bad) return;
        if (o->blocks_n + times > 24) { fail(c, line, name_of(c, k->id), "too many uniform blocks"); return; }
        if (!o->blocks && !(o->blocks = calloc(24, sizeof(GlslBlock)))) { c->bad = 1; return; }
        for (int i = 0; i < times; i++) {
            GlslBlock *b = &o->blocks[o->blocks_n++];
            snprintf(b->name, sizeof(b->name), "%s", name_of(c, k->id));
            b->words = size, b->array = whole.array ? i + 1 : 0, b->binding = 0;
            uniform_add(c, named ? name_of(c, k->id) : "", element(whole), first + i + 1, 0);
        }
        /* (an array of blocks: one can be named only by a constant; all are laid out behind each other) */
        Val v = val(c, whole);
        int *w = v.s;
        v.mem = first + 2;
        if (whole.array) {
            Val one = val(c, element(whole));
            int *p = one.s;
            place(c, element(whole), 0, 1, &p);
            for (int i = 0; i < times; i++) for (int j = 0; j < words(c, one.t); j++) *w++ = one.s[j] + (i << 24);
        } else place(c, whole, 0, 1, &w);
        if (named) {
            int i = declare(c, inst, v, line);
            if (i >= 0) c->syms[i].global = 1;
        } else
            for (int i = 0, at = 0; i < n && !c->bad; at += words(c, f[i].t), i++) {
                Val m = v;
                m.t = f[i].t, m.s = v.s + at;
                int j = declare(c, f[i].name, m, line);
                if (j >= 0) c->syms[j].global = 1;
            }
        return;
    }
    if (!type_spec(c, &t)) return;
    const Tok *name = peek(c);
    if (name->kind == T_NAME && name[1].kind == T_OP && name[1].op == '(') {
        c->at += 2;
        function(c, t, name);
        return;
    }
    if (!(q.uniform || q.attribute || q.varying || q.in || q.out)) {
        int n = c->syms_n;
        declaration(c, t, &q);
        for (int i = n; i < c->syms_n; i++) c->syms[i].global = 1;
        return;
    }
    if (take(c, ';')) return;
    do {
        name = peek(c);
        GlslType one = t;
        if (name->kind != T_NAME) { fail(c, name->line, tok_text(c, name), "syntax error, a name is expected"); return; }
        c->at++;
        array_size(c, &one, 0);
        if (c->bad) return;
        const char *s = name_of(c, name->id);
        Val v;
        if (one.base == G_VOID) { fail(c, name->line, s, "it cannot be void"); return; }
        if (q.uniform) {
            v = val(c, one);
            int *w = v.s, at = c->out->uniform_words;
            v.mem = 1;
            c->out->uniform_words = place(c, one, at, 0, &w);
            if (c->out->uniform_words > 60000) { fail(c, name->line, s, "too many uniforms"); return; }
            uniform_add(c, s, one, 0, at);
        } else {
            int out = c->v300 ? q.out : c->vertex && q.varying;
            if ((q.attribute && !c->vertex) || one.base == G_BOOL || one.base >= G_SAMPLER2D || one.base == G_STRUCT) { fail(c, name->line, s, "it cannot be of this kind here"); return; }
            GlslVar *g = interface_var(c, out ? &c->out->out : &c->out->in, out ? &c->out->out_n : &c->out->in_n, s, one, name->line);
            if (!g) return;
            if (out && !c->vertex) { /* colours have four numbers in any case */
                GlslType wide_ = one;
                wide_.rows = 4;
                v = interface_val(c, wide_, 1);
                for (int i = 0; i < words(c, wide_) && !c->bad; i++) move(c, v.s[i], i % 4 == 3 ? (one.base == G_FLOAT ? kf(c, 1) : konst(c, 1)) : konst(c, 0));
                for (int i = 0; i < words(c, one); i++) v.s[i] = v.s[0] + i / one.rows * 4 + i % one.rows;
                v.t = one;
            } else {
                v = interface_val(c, one, out);
                if (out && !c->bad) for (int i = 0; i < words(c, one); i++) move(c, v.s[i], konst(c, 0));
            }
            g->reg = v.s[0], g->location = q.location, g->flat = q.flat;
        }
        int i = declare(c, name->id, v, name->line);
        if (i >= 0) c->syms[i].global = 1;
        if (is_op(c, '=')) fail(c, name->line, s, "it cannot have a first value");
    } while (!c->bad && take(c, ','));
    want(c, ';');
}

/* ---- the end: fewer instructions, fewer registers ---- */

static int wide(int op) { return op == O_TEX ? 4 : 1; } /* registers it writes */

static void tidy(C *c) {
    int n = c->code_n;
    GlslIns *p = c->code;
    Slot *s = c->slots;
    for (int i = 0; i < c->slots_n; i++) s[i].uses = s[i].defs = 0;
    for (int i = 0; i < n; i++) {
        int f = OP_FLAGS[p[i].op];
        if (f & R_A) s[p[i].a].uses++;
        if (f & R_B) s[p[i].b].uses++;
        if (f & R_C) s[p[i].c].uses++;
        if (f & W_D) for (int k = 0; k < wide(p[i].op); k++) s[p[i].d + k].defs++;
        if (f & R_D) s[p[i].d].uses++;
        if (p[i].op == O_LOADD || p[i].op == O_STORED || p[i].op == O_TEX) { /* the whole group */
            Group *g = &c->groups[s[p[i].op == O_STORED ? p[i].d : p[i].a].group];
            for (int k = 0; k < g->n; k++) s[g->first + k].uses += 2, s[g->first + k].defs += 2;
        }
        if (p[i].op == O_TEX && p[i].x) s[p[i].x].uses += 2;
    }
#define SINGLE(x) (s[x].uses == 1 && s[x].defs == 1 && c->groups[s[x].group].n == 1 && !c->groups[s[x].group].keep && !s[x].pre)
    for (int i = 0; i < n; i++) {
        /* a * b + c in one */
        if ((p[i].op == O_ADD || p[i].op == O_SUB)) {
            for (int side = 0; side < (p[i].op == O_ADD ? 2 : 0); side++) {
                int m = side ? p[i].a : p[i].b, other = side ? p[i].b : p[i].a, j = i - 1;
                if (!SINGLE(m)) continue;
                while (j >= 0 && i - j < 24 && p[j].op != O_LABEL && p[j].op != O_JUMP && p[j].op != O_JUMPZ && !(OP_FLAGS[p[j].op] & W_D && p[j].d == m)) j--;
                if (j < 0 || p[j].op != O_MUL || p[j].d != m) continue;
                int clear = 1;
                for (int q = j + 1; q < i && clear; q++) if (OP_FLAGS[p[q].op] & W_D) for (int k = 0; k < wide(p[q].op); k++) clear &= p[q].d + k != p[j].a && p[q].d + k != p[j].b;
                if (!clear) continue;
                p[i] = (GlslIns){O_MAD, 0, p[i].d, p[j].a, p[j].b, other};
                p[j] = (GlslIns){O_LABEL, 1, 0, 0, 0, 0}; /* (x 1: only a hole) */
                break;
            }
        }
        /* t = ...; v = t: right into v */
        if (p[i].op == O_MOV && SINGLE(p[i].a)) {
            int t = p[i].a, v = p[i].d, j = i - 1, ok = 1;
            for (; j >= 0 && i - j < 40; j--) {
                int f = OP_FLAGS[p[j].op];
                if ((p[j].op == O_LABEL && !p[j].x) || p[j].op == O_JUMP || p[j].op == O_JUMPZ) { ok = 0; break; }
                if ((f & W_D) && p[j].d == t) break;
                if (((f & R_A) && p[j].a == v) || ((f & R_B) && p[j].b == v) || ((f & R_C) && p[j].c == v)) ok = 0;
                if (f & W_D) for (int k = 0; k < wide(p[j].op); k++) if (p[j].d + k == v) ok = 0;
                if (p[j].op == O_LOADD || p[j].op == O_STORED || p[j].op == O_TEX) ok &= s[p[j].op == O_STORED ? p[j].d : p[j].a].group != s[v].group;
                if (!ok) break;
            }
            if (ok && j >= 0 && i - j < 40 && !(OP_FLAGS[p[j].op] & R_D) && wide(p[j].op) == 1 && p[j].d == t) {
                p[j].d = v;
                p[i] = (GlslIns){O_LABEL, 1, 0, 0, 0, 0};
            }
        }
    }
#undef SINGLE
    /* what nobody reads (from the end on, some rounds) */
    for (int round = 0, gone = 1; gone && round < 12; round++) {
        gone = 0;
        for (int i = 0; i < c->slots_n; i++) s[i].uses = 0;
        for (int l = 0; l < 2; l++) {
            GlslIns *q = l ? c->pre : p;
            int count = l ? c->pre_n : n;
            for (int i = 0; i < count; i++) {
                int f = OP_FLAGS[q[i].op];
                if (f & R_A) s[q[i].a].uses++;
                if (f & R_B) s[q[i].b].uses++;
                if (f & R_C) s[q[i].c].uses++;
                if (q[i].op == O_TEX && q[i].x) s[q[i].x].uses++;
                if (q[i].op == O_LOADD || q[i].op == O_TEX) {
                    Group *g = &c->groups[s[q[i].a].group];
                    for (int k = 0; k < g->n; k++) s[g->first + k].uses++;
                }
            }
        }
        for (int l = 0; l < 2; l++) {
            GlslIns *q = l ? c->pre : p;
            int count = l ? c->pre_n : n;
            for (int i = count - 1; i >= 0; i--) {
                int f = OP_FLAGS[q[i].op], op = q[i].op;
                if (!(f & W_D) || c->groups[s[q[i].d].group].keep & 1) continue;
                int used = 0;
                for (int k = 0; k < wide(op); k++) used |= s[q[i].d + k].uses;
                if (used) continue;
                if (f & R_A && op != O_LOADD && op != O_TEX) s[q[i].a].uses--;
                if (f & R_B) s[q[i].b].uses--;
                if (f & R_C) s[q[i].c].uses--;
                q[i] = (GlslIns){O_LABEL, 1, 0, 0, 0, 0};
                gone = 1;
            }
        }
    }
    /* the holes and labels go; jumps and loops are told */
    int *to = get(c, sizeof(int) * (size_t)(n + 2)), k = 0;
    if (!to) return;
    for (int i = 0; i < n; i++) to[i] = k, k += p[i].op != O_LABEL;
    to[n] = k;
    k = 0;
    for (int i = 0; i < n; i++) {
        if (p[i].op == O_LABEL) continue;
        p[k] = p[i];
        if (p[k].op == O_JUMP || p[k].op == O_JUMPZ) p[k].c = to[p[k].c];
        k++;
    }
    for (int i = 0; i < c->loops_n; i++) c->loops[i].from = to[c->loops[i].from], c->loops[i].to = to[c->loops[i].to];
    c->code_n = k;
    k = 0;
    for (int i = 0; i < c->pre_n; i++) if (c->pre[i].op != O_LABEL) c->pre[k++] = c->pre[i];
    c->pre_n = k;
}

static void touch(C *c, int slot, int at) {
    Group *g = &c->groups[c->slots[slot].group];
    if (g->from < 0 || at < g->from) g->from = at;
    if (at > g->to) g->to = at;
}
static int by_from(const Group *const *a, const Group *const *b) { return ((*a)->from > (*b)->from) - ((*a)->from < (*b)->from); }
static void sort_groups(Group **g, int n) { /* (by heaps) */
    for (int i = n / 2 - 1, m = n; m > 1;) {
        int k;
        if (i >= 0) k = i--;
        else {
            Group *t = g[0];
            g[0] = g[--m], g[m] = t, k = 0;
        }
        for (int j; (j = 2 * k + 1) < m; k = j) {
            if (j + 1 < m && by_from((const Group *const *)&g[j], (const Group *const *)&g[j + 1]) < 0) j++;
            if (by_from((const Group *const *)&g[k], (const Group *const *)&g[j]) >= 0) break;
            Group *t = g[k];
            g[k] = g[j], g[j] = t;
        }
    }
}

static void registers(C *c) {
    GlslShader *o = c->out;
    int n = c->code_n;
    for (int i = 0; i < c->pre_n; i++) touch(c, c->pre[i].d, 0), c->groups[c->slots[c->pre[i].d].group].keep |= 1;
    for (int i = 0; i < n; i++) {
        GlslIns *p = &c->code[i];
        int f = OP_FLAGS[p->op];
        if (f & R_A) touch(c, p->a, i);
        if (f & R_B) touch(c, p->b, i);
        if (f & R_C) touch(c, p->c, i);
        if (f & (W_D | R_D)) touch(c, p->d, i);
        if (p->op == O_TEX && p->x) touch(c, p->x, i);
    }
    /* (values made ahead are read there, too) */
    for (int i = 0; i < c->pre_n; i++) {
        GlslIns *p = &c->pre[i];
        int f = OP_FLAGS[p->op];
        if (f & R_A && p->op != O_UNI) touch(c, p->a, 0);
        if (f & R_B) touch(c, p->b, 0);
        if (f & R_C) touch(c, p->c, 0);
    }
    /* what lives into a loop lives to its end (inner loops come first) */
    for (int i = 0; i < c->loops_n; i++)
        for (int g = 0; g < c->groups_n; g++) {
            Group *q = &c->groups[g];
            if (q->from >= 0 && q->from < c->loops[i].from && q->to >= c->loops[i].from && q->to < c->loops[i].to) q->to = c->loops[i].to;
            if (q->keep & 2 && q->from >= c->loops[i].from && q->from <= c->loops[i].to) q->from = c->loops[i].from;
        }
    Group **list = malloc(sizeof(Group *) * (size_t)(c->groups_n + 1));
    o->consts = malloc(sizeof(o->consts[0]) * (size_t)(o->consts_n + 1));
    if (!list || !o->consts) { free(list); c->bad = 1; return; }
    int m = 0, regs = 1, consts = 0; /* register 0: none */
    for (int i = 0; i < c->groups_n; i++) {
        Group *g = &c->groups[i];
        Slot *s = &c->slots[g->first];
        if (g->from < 0 && !(g->keep & 1)) continue;
        if (s->konst || g->keep & 1) {
            g->reg = regs, regs += g->n;
            if (s->konst) o->consts[consts].reg = g->reg, o->consts[consts++].v = s->v;
        } else list[m++] = g;
    }
    o->consts_n = consts;
    sort_groups(list, m);
    /* the first free place is taken */
    int base = regs, most = 0;
    int *until = calloc(70000, sizeof(int)); /* for each register: up to where it is in use */
    if (!until) { free(list); c->bad = 1; return; }
    for (int i = 0; i < m; i++) {
        Group *g = list[i];
        int at = 0;
        for (int run_ = 0; at + g->n < 65000; at++) {
            for (run_ = 0; run_ < g->n && until[at + run_] <= g->from; run_++) (void)0;
            if (run_ == g->n) break;
            at += run_;
        }
        if (at + g->n >= 65000) { fail(c, 0, "", "the program needs too many registers"); break; }
        g->reg = base + at;
        for (int k = 0; k < g->n; k++) until[at + k] = g->to + 1;
        if (at + g->n > most) most = at + g->n;
    }
    free(until), free(list);
    regs = base + most;
    if (regs > 65000) fail(c, 0, "", "the program needs too many registers");
    if (c->bad) return;
    o->regs = regs;
#define REG(x) (c->groups[c->slots[x].group].reg + (x) - c->groups[c->slots[x].group].first)
    for (int l = 0; l < 2; l++) {
        GlslIns *p = l ? c->pre : c->code;
        for (int i = 0; i < (l ? c->pre_n : n); i++, p++) {
            int f = OP_FLAGS[p->op];
            if (f & R_A) p->a = REG(p->a) * (GLSL_LANES / 4);
            if (f & R_B) p->b = REG(p->b) * (GLSL_LANES / 4);
            if (f & R_C) p->c = REG(p->c) * (GLSL_LANES / 4);
            if (f & (W_D | R_D)) p->d = REG(p->d) * (GLSL_LANES / 4);
            if (p->op == O_TEX && p->x) p->x = REG(p->x);
        }
    }
    for (int i = 0; i < o->in_n; i++) o->in[i].reg = REG(o->in[i].reg);
    for (int i = 0; i < o->out_n; i++) o->out[i].reg = REG(o->out[i].reg);
    int *named[] = {&o->position, &o->point_size, &o->frag_coord, &o->front, &o->point_coord, &o->depth, &o->vertex_id, &o->instance_id};
    for (int i = 0; i < 8; i++) if (*named[i]) *named[i] = REG(*named[i]);
    o->all = REG(c->all), o->kill = REG(c->kill);
}

static void compile(C *c, const char *text, int may) {
    GlslShader *o = c->out;
    preprocess(c, text, may);
    if (c->bad) return;
    slots_new(c, 1); /* 0: none */
    if (konst(c, 0) != 1) c->bad = 1;
    c->all = slots_new(c, 1), c->kill = slots_new(c, 1);
    c->groups[c->slots[c->all].group].keep = c->groups[c->slots[c->kill].group].keep = 1;
    int color = 0, data = 0, used_depth = 0;
    if (c->vertex) {
        special(c, "gl_Position", T(G_FLOAT, 4), 1, &o->position), special(c, "gl_PointSize", FLOAT1, 1, &o->point_size);
        if (c->v300) special(c, "gl_VertexID", INT1, 0, &o->vertex_id), special(c, "gl_InstanceID", INT1, 0, &o->instance_id);
        for (int i = 0; i < 4; i++) emit(c, O_MOV, o->position + i, konst(c, 0), 0, 0);
        emit(c, O_MOV, o->point_size, kf(c, 1), 0, 0);
    } else {
        special(c, "gl_FragCoord", T(G_FLOAT, 4), 0, &o->frag_coord), special(c, "gl_FrontFacing", BOOL1, 0, &o->front), special(c, "gl_PointCoord", T(G_FLOAT, 2), 0, &o->point_coord);
        special(c, c->v300 ? "gl_FragDepth" : c->uses & GLSL_FRAG_DEPTH ? "gl_FragDepthEXT" : " depth", FLOAT1, 1, &o->depth);
        used_depth = c->syms_n - 1;
        if (!c->v300) {
            GlslType many = T(G_FLOAT, 4);
            many.array = c->uses & GLSL_DRAW_BUFFERS ? 8 : 1;
            special(c, "gl_FragColor", T(G_FLOAT, 4), 1, &color), special(c, "gl_FragData", many, 1, &data);
            for (int i = 0; i < 4; i++) emit(c, O_MOV, color + i, konst(c, 0), 0, 0);
            for (int i = 0; i < 4 * many.array; i++) emit(c, O_MOV, data + i, konst(c, 0), 0, 0);
        }
    }
    static const struct { const char *name; int v, v300; } LIMITS[] = {{"gl_MaxVertexAttribs", 16, 0}, {"gl_MaxVertexUniformVectors", 1024, 0}, {"gl_MaxVaryingVectors", 30, 0}, {"gl_MaxVertexTextureImageUnits", 16, 0}, {"gl_MaxCombinedTextureImageUnits", 32, 0}, {"gl_MaxTextureImageUnits", 16, 0},
        {"gl_MaxFragmentUniformVectors", 1024, 0}, {"gl_MaxDrawBuffers", 8, 0}, {"gl_MaxVertexOutputVectors", 30, 1}, {"gl_MaxFragmentInputVectors", 30, 1}, {"gl_MinProgramTexelOffset", -8, 1}, {"gl_MaxProgramTexelOffset", 7, 1}};
    for (int i = 0; i < 12; i++) if (c->v300 || !LIMITS[i].v300) special_const(c, LIMITS[i].name, LIMITS[i].v);
    { /* gl_DepthRange: three uniforms of the renderer's */
        Field f[3] = {{intern(c, "near", 4), FLOAT1}, {intern(c, "far", 3), FLOAT1}, {intern(c, "diff", 4), FLOAT1}};
        GlslType t = {G_STRUCT, 1, 1, 0, (short)struct_new(c, -1, f, 3), 0};
        Val v = val(c, t);
        for (int i = 0; i < 3; i++) v.s[i] = i;
        v.mem = 1;
        o->uniform_words = 3;
        int k = declare(c, intern(c, "gl_DepthRange", 13), v, 0);
        if (k >= 0) c->syms[k].global = 2;
    }
    for (int i = 0; i < c->syms_n; i++) c->syms[i].global = 2;
    while (!c->bad && peek(c)->kind != T_END) {
        global(c);
        c->globals = c->syms_n;
        c->floor = 0;
    }
    if (c->bad) return;
    Func *main_ = NULL;
    int id = intern(c, "main", 4);
    for (int i = 0; i < c->funcs_n; i++) if (c->funcs[i].name == id && !c->funcs[i].n && c->funcs[i].body) main_ = &c->funcs[i];
    if (!main_ || main_->t.base != G_VOID) { fail(c, peek(c)->line, "main", "function 'main' is missing"); return; }
    for (int i = 0; i < c->funcs_n; i++) c->funcs[i].busy = 0;
    Val bound[1];
    c->frag_color = c->frag_data = 0;
    int depth_written = !c->vertex && c->syms[used_depth].written;
    body_of(c, main_, bound);
    if (c->bad) return;
    emit(c, O_END, 0, 0, 0, 0);
    int kills = 0;
    for (int i = 0; i < c->code_n; i++) kills |= c->code[i].op == O_ORD && c->code[i].d == c->kill;
    if (!c->vertex && !c->v300) {
        if (c->frag_color && c->frag_data) { fail(c, 0, "gl_FragColor", "gl_FragColor and gl_FragData cannot both be used"); return; }
        GlslType many = T(G_FLOAT, 4);
        if (c->frag_data) many.array = c->uses & GLSL_DRAW_BUFFERS ? 8 : 1;
        GlslVar *g = interface_var(c, &o->out, &o->out_n, c->frag_data ? "gl_FragData" : "gl_FragColor", many, 0);
        if (g) g->reg = c->frag_data ? data : color, g->location = 0;
    }
    if (c->bad) return;
    tidy(c);
    /* which of the inputs does it look at? */
    for (int i = 0; i < c->slots_n; i++) c->slots[i].uses = 0;
    for (int i = 0; i < c->code_n; i++) {
        GlslIns *p = &c->code[i];
        int f = OP_FLAGS[p->op];
        if (f & R_A) c->slots[p->a].uses++;
        if (f & R_B) c->slots[p->b].uses++;
        if (f & R_C) c->slots[p->c].uses++;
        if (p->op == O_LOADD) c->slots[c->groups[c->slots[p->a].group].first].uses++;
    }
    for (int i = 0; i < o->in_n; i++) for (int k = 0; k < words(c, o->in[i].t); k++) o->in[i].used |= c->slots[o->in[i].reg + k].uses != 0;
    int *inputs[] = {&o->frag_coord, &o->front, &o->point_coord, &o->vertex_id, &o->instance_id}, sizes[] = {4, 1, 2, 1, 1};
    for (int i = 0; i < 5; i++) {
        int used = 0;
        for (int k = 0; *inputs[i] && k < sizes[i]; k++) used |= c->slots[*inputs[i] + k].uses;
        if (!used) *inputs[i] = 0;
    }
    if (!depth_written) o->depth = 0;
    registers(c);
    if (!kills) o->kill = 0;
}

GlslShader *glsl_compile(const char *text, int vertex, int may) {
    C *c = calloc(1, sizeof(C));
    GlslShader *o = calloc(1, sizeof(GlslShader));
    if (!c || !o) return free(c), free(o), NULL;
    c->out = o, c->vertex = o->vertex = vertex;
    c->names = malloc(sizeof(char *) * 4096), c->hash = calloc(4096, sizeof(int));
    c->konst_hash = calloc(16384, sizeof(int)), c->load_hash = calloc(16384, sizeof(int));
    c->loads = malloc(sizeof(c->loads[0]) * 12001), c->loops = malloc(sizeof(c->loops[0]) * 4001);
    c->structs = malloc(sizeof(Struct) * 257), c->syms = malloc(sizeof(Sym) * 8001), c->funcs = malloc(sizeof(Func) * 2001);
    if (c->names && c->hash && c->konst_hash && c->load_hash && c->loads && c->loops && c->structs && c->syms && c->funcs) compile(c, text, may);
    else c->bad = 1;
    o->ok = !c->bad;
    if (o->ok) {
        o->code = c->code, o->code_n = c->code_n, o->pre = c->pre, o->pre_n = c->pre_n;
        c->code = c->pre = NULL;
        GlslIns *end = realloc(o->pre, sizeof(GlslIns) * (size_t)(o->pre_n + 1));
        if (end) o->pre = end, o->pre[o->pre_n] = (GlslIns){O_END, 0, 0, 0, 0, 0};
        else o->ok = 0;
    } else if (!o->log && (o->log = malloc(40))) snprintf(o->log, 40, "ERROR: 0:0: '' : out of memory\n");
    while (c->arena) {
        ArenaBlock *next = c->arena->next;
        free(c->arena);
        c->arena = next;
    }
    free(c->names), free(c->hash), free(c->konst_hash), free(c->load_hash), free(c->loads), free(c->loops), free(c->structs), free(c->syms), free(c->funcs);
    free(c->tok), free(c->slots), free(c->groups), free(c->code), free(c->pre), free(c);
    return o;
}

void glsl_free(GlslShader *s) {
    if (!s) return;
    free(s->log), free(s->in), free(s->out), free(s->uniforms), free(s->blocks), free(s->pre), free(s->code), free(s->consts), free(s);
}
int glsl_words(const GlslShader *s, GlslType t) { return (void)s, t.cols * t.rows * (t.array ? t.array : 1); }

void glsl_begin(const GlslShader *s, unsigned *regs, GlslRun *r) {
    V *v = (V *)regs;
    for (int i = 0; i < s->consts_n; i++) {
        unsigned x = s->consts[i].v;
        for (int k = 0; k < GLSL_LANES / 4; k++) v[s->consts[i].reg * (GLSL_LANES / 4) + k] = (V)(VU){x, x, x, x};
    }
    run(s->pre, v, r, GLSL_LANES / 4, s->vertex);
}
void glsl_run(const GlslShader *s, unsigned *regs, GlslRun *r, int lanes) {
    V *v = (V *)regs;
    int groups = (lanes + 3) / 4;
    int *all = (int *)&v[s->all * (GLSL_LANES / 4)];
    for (int i = 0; i < groups * 4; i++) all[i] = i < lanes ? -1 : 0;
    if (s->kill) memset(&v[s->kill * (GLSL_LANES / 4)], 0, GLSL_LANES * 4);
    run(s->code, v, r, groups, s->vertex);
}
