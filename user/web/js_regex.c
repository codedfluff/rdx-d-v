/* web/js_regex.c - regular expressions, as JavaScript defines them, and the
   Unicode tables they share with the string methods. Part of the browser.

   A pattern is parsed into a small tree, the tree is turned into code
   (ints), and the code is run over the text with a stack of its own for
   backtracking, so neither long texts nor nested groups use the C stack.
   Texts are read a UTF-16 unit at a time (strings that are all ASCII from
   their bytes); with the u or v flag, a surrogate pair counts as one. */

typedef struct { unsigned start, count, step; int diff; } UniRun;
typedef struct { unsigned from; const char *to; } UniText;
typedef struct { unsigned a, b, to; } UniPair;
typedef struct { unsigned start, count, rank; } UniMark;
#include "unicode.inc"

#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ---------------------------------------------------------------- Unicode */

static unsigned uni_map(const UniRun *t, int n, unsigned c) {
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (t[mid].start <= c) lo = mid;
        else hi = mid - 1;
    }
    if (c < t[lo].start) return c;
    unsigned off = c - t[lo].start;
    if (off % t[lo].step || off / t[lo].step >= t[lo].count) return c;
    return (unsigned)((int)c + t[lo].diff);
}

static unsigned uni_upper(unsigned c) {
    if (c < 128) return c >= 'a' && c <= 'z' ? c - 32 : c;
    return uni_map(UNI_UPPER, COUNT_OF(UNI_UPPER), c);
}
static unsigned uni_lower(unsigned c) {
    if (c < 128) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    return uni_map(UNI_LOWER, COUNT_OF(UNI_LOWER), c);
}

/* What a character is compared as when case is ignored: without the u
   flag its upper case, with it one character that stands for all the
   cases of it (the one with the lowest code). */
static unsigned rx_canon(unsigned c, int unicode) {
    if (c < 128) return c >= 'a' && c <= 'z' ? c - 32 : c;
    if (unicode) return uni_map(UNI_FOLD, COUNT_OF(UNI_FOLD), c);
    unsigned u = uni_map(UNI_UPPER, COUNT_OF(UNI_UPPER), c);
    return u < 128 ? c : u;
}

static const UniText *uni_text(const UniText *t, int n, unsigned c) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (t[mid].from == c) return &t[mid];
        if (t[mid].from < c) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

/* What scripts count as white space. */
static int is_js_space(unsigned c) {
    return c == ' ' || (c >= 9 && c <= 13) || c == 0xA0 || c == 0xFEFF || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 ||
           c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

/* ---------------------------------------------------------------- sets of characters */

typedef struct { unsigned lo, hi; } URange;
typedef struct {
    URange *r;
    int n, cap;
} CSet;

#define UNI_LAST 0x10FFFFu

static void cset_add(CSet *s, unsigned lo, unsigned hi) {
    if (s->n && lo <= s->r[s->n - 1].hi + 1 && lo >= s->r[s->n - 1].lo) { /* (mostly in order) */
        if (hi > s->r[s->n - 1].hi) s->r[s->n - 1].hi = hi;
        return;
    }
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        URange *r = realloc(s->r, sizeof(URange) * (size_t)cap);
        if (!r) return;
        s->r = r;
        s->cap = cap;
    }
    s->r[s->n].lo = lo;
    s->r[s->n++].hi = hi;
}

static void cset_tidy(CSet *s) {
    int sorted = 1;
    for (int i = 1; i < s->n && sorted; i++) sorted = s->r[i].lo > s->r[i - 1].hi + 1;
    if (sorted || s->n < 2) return;
    for (int gap = s->n / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < s->n; i++) {
            URange x = s->r[i];
            int k = i;
            for (; k >= gap && s->r[k - gap].lo > x.lo; k -= gap) s->r[k] = s->r[k - gap];
            s->r[k] = x;
        }
    }
    int k = 0;
    for (int i = 1; i < s->n; i++) {
        if (s->r[i].lo <= s->r[k].hi + 1) {
            if (s->r[i].hi > s->r[k].hi) s->r[k].hi = s->r[i].hi;
        } else {
            s->r[++k] = s->r[i];
        }
    }
    s->n = k + 1;
}

static void cset_join(CSet *s, const CSet *t) {
    for (int i = 0; i < t->n; i++) cset_add(s, t->r[i].lo, t->r[i].hi);
}

static void cset_invert(CSet *s) {
    cset_tidy(s);
    CSet out = {0};
    unsigned next = 0;
    int end = 0;
    for (int i = 0; i < s->n; i++) {
        if (s->r[i].lo > next) cset_add(&out, next, s->r[i].lo - 1);
        if (s->r[i].hi >= UNI_LAST) end = 1;
        next = s->r[i].hi + 1;
    }
    if (!end) cset_add(&out, next, UNI_LAST);
    free(s->r);
    *s = out;
}

static void cset_keep(CSet *s, CSet *t) { /* s = s and t */
    cset_tidy(s);
    cset_tidy(t);
    CSet out = {0};
    int i = 0, j = 0;
    while (i < s->n && j < t->n) {
        unsigned lo = s->r[i].lo > t->r[j].lo ? s->r[i].lo : t->r[j].lo, hi = s->r[i].hi < t->r[j].hi ? s->r[i].hi : t->r[j].hi;
        if (lo <= hi) cset_add(&out, lo, hi);
        if (s->r[i].hi < t->r[j].hi) i++;
        else j++;
    }
    free(s->r);
    *s = out;
}

static int cset_has(const CSet *s, unsigned c) {
    int lo = 0, hi = s->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (c < s->r[mid].lo) hi = mid - 1;
        else if (c > s->r[mid].hi) lo = mid + 1;
        else return 1;
    }
    return 0;
}

/* Add what the characters of a set are compared as when case is ignored
   (only: leave out those that stand for nothing themselves). */
static void cset_canon(CSet *s, int unicode, int only) {
    cset_tidy(s);
    const UniRun *t = unicode ? UNI_FOLD : UNI_UPPER;
    int n = unicode ? COUNT_OF(UNI_FOLD) : COUNT_OF(UNI_UPPER);
    CSet extra = {0}, gone = {0};
    for (int i = 0; i < s->n; i++) {
        for (int k = 0; k < n; k++) {
            unsigned last = t[k].start + (t[k].count - 1) * t[k].step;
            if (last < s->r[i].lo) continue;
            if (t[k].start > s->r[i].hi) break;
            unsigned c = t[k].start;
            if (c < s->r[i].lo) c += (s->r[i].lo - c + t[k].step - 1) / t[k].step * t[k].step;
            for (; c <= last && c <= s->r[i].hi; c += t[k].step) {
                unsigned d = rx_canon(c, unicode);
                if (d == c) continue;
                cset_add(&extra, d, d);
                cset_add(&gone, c, c);
            }
        }
    }
    if (only && gone.n) {
        cset_invert(&gone);
        cset_keep(s, &gone);
    }
    cset_join(s, &extra);
    cset_tidy(s);
    free(extra.r);
    free(gone.r);
}

/* \p{name} or \p{name=value}: 1 if there is such a property */
static int uni_property(CSet *s, const char *name, int nlen, const char *value, int vlen) {
    char kinds[3] = "gb";
    const char *want = name;
    int wlen = nlen;
    if (value) {
#define NAME_IS(t) (nlen == (int)sizeof(t) - 1 && !memcmp(name, t, sizeof(t) - 1))
        if (NAME_IS("General_Category") || NAME_IS("gc")) strcpy(kinds, "g");
        else if (NAME_IS("Script") || NAME_IS("sc")) strcpy(kinds, "s");
        else if (NAME_IS("Script_Extensions") || NAME_IS("scx")) strcpy(kinds, "x");
        else return 0;
#undef NAME_IS
        want = value;
        wlen = vlen;
    }
    if (!wlen) return 0;
    for (int i = 0; i < COUNT_OF(UNI_PROPS); i++) {
        if (UNI_PROPS[i].kind != kinds[0] && UNI_PROPS[i].kind != kinds[1]) continue;
        const char *p = UNI_PROPS[i].names;
        while (*p) {
            const char *e = p;
            while (*e && *e != '|') e++;
            if (e - p == wlen && !memcmp(p, want, (size_t)wlen)) {
                const unsigned char *b = UNI_BYTES + UNI_PROPS[i].at;
                unsigned at = 0;
                for (int k = 0; k < UNI_PROPS[i].count; k++) {
                    unsigned v[2];
                    for (int j = 0; j < 2; j++) {
                        unsigned x = 0, shift = 0;
                        do x |= (unsigned)(*b & 127) << shift, shift += 7;
                        while (*b++ & 128);
                        v[j] = x;
                    }
                    at += v[0];
                    cset_add(s, at, at + v[1]);
                    at += v[1] + 1;
                }
                return 1;
            }
            p = *e ? e + 1 : e;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- the tree */

enum { RN_EMPTY, RN_CHAR, RN_ANY, RN_SET, RN_SEQ, RN_ALT, RN_GROUP, RN_LOOK, RN_BACKREF, RN_START, RN_END, RN_WORDB, RN_REPEAT };
enum { RF_ICASE = 1, RF_MULTI = 2, RF_DOTALL = 4 };

typedef struct RNode {
    unsigned char type, flags, negate, behind, greedy;
    unsigned ch;
    int group;           /* RN_GROUP: its number; RN_BACKREF: the group, or -1 for a name */
    int min, max;        /* RN_REPEAT */
    int cap_from, cap_to; /* RN_REPEAT: the groups inside */
    const char *name;    /* RN_BACKREF, RN_GROUP */
    CSet set;
    struct RNode *list, *next; /* the parts of a sequence or the alternatives */
    struct RNode *all;   /* every node, to free */
} RNode;

typedef struct {
    unsigned char low[32]; /* characters below 256 */
    CSet set;
} RSet;

typedef struct Regex {
    int refs;
    unsigned hash;
    char *source; /* pattern, 0, flags */
    int source_len;
    int groups;     /* how many, besides the whole match */
    char **names;   /* their names (1..groups) */
    int named;
    int icase, multiline, dotall, global, sticky, unicode, sets_mode, indices;
    int *code;
    int ncode, capcode;
    RSet *sets;
    int nsets;
    int nregs;      /* captures, then loop counters */
    unsigned char first[33]; /* what a match can start with (bit per character below 256; [32]: any above) */
    int use_first;
} Regex;

typedef struct {
    const unsigned *p; /* the pattern: code points with u, units without */
    int pos, len;
    Regex *re;
    const char *error;
    int unicode, sets, named, total; /* total: groups in the whole pattern */
    int flags;  /* RF_*: what holds here (modifiers change it) */
    int groups, depth;
    RNode *nodes;
    char **names;
    int count_names;
} RParse;

static RNode *rx_node(RParse *P, int type) {
    RNode *n = malloc(sizeof(RNode));
    if (!n) {
        P->error = "out of memory";
        return NULL;
    }
    memset(n, 0, sizeof(*n));
    n->type = (unsigned char)type;
    n->flags = (unsigned char)P->flags;
    n->all = P->nodes;
    P->nodes = n;
    return n;
}

static int rx_fail(RParse *P, const char *why) {
    if (!P->error) P->error = why;
    return -1;
}

static int rx_peek(RParse *P, int ahead) { return P->pos + ahead < P->len ? (int)P->p[P->pos + ahead] : -1; }
static int rx_hex(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static int rx_is_syntax(int c) { return c > 0 && c < 128 && strchr("^$\\.*+?()[]{}|/", c) != NULL; }

/* n hex digits at the position (+ahead), or -1 */
static int rx_hexes(RParse *P, int ahead, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        int d = rx_hex(rx_peek(P, ahead + i));
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

/* \u, after the u: the character, or -1 (nothing read) */
static int rx_unicode_escape(RParse *P, int braces) {
    if (braces && rx_peek(P, 0) == '{') {
        int k = 1, v = 0;
        while (rx_hex(rx_peek(P, k)) >= 0) {
            v = v * 16 + rx_hex(rx_peek(P, k++));
            if (v > 0x10FFFF) return -1;
        }
        if (k == 1 || rx_peek(P, k) != '}') return -1;
        P->pos += k + 1;
        return v;
    }
    int v = rx_hexes(P, 0, 4);
    if (v < 0) return -1;
    P->pos += 4;
    if (braces && v >= 0xD800 && v < 0xDC00 && rx_peek(P, 0) == '\\' && rx_peek(P, 1) == 'u') {
        int lo = rx_hexes(P, 2, 4);
        if (lo >= 0xDC00 && lo < 0xE000) {
            P->pos += 6;
            v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
        }
    }
    return v;
}

/* An escape standing for one character, after the backslash. */
static int rx_char_escape(RParse *P, int in_class) {
    int c = rx_peek(P, 0);
    if (c < 0) return rx_fail(P, "\\ at end of pattern");
    P->pos++;
    switch (c) {
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case 'f': return '\f';
    case 'v': return '\v';
    case 'c': {
        int l = rx_peek(P, 0);
        if ((l >= 'a' && l <= 'z') || (l >= 'A' && l <= 'Z') || (in_class && !P->unicode && ((l >= '0' && l <= '9') || l == '_'))) {
            P->pos++;
            return l & 31;
        }
        if (P->unicode) return rx_fail(P, "Invalid unicode escape");
        P->pos--; /* a backslash, then c */
        return '\\';
    }
    case 'x': {
        int v = rx_hexes(P, 0, 2);
        if (v >= 0) {
            P->pos += 2;
            return v;
        }
        return P->unicode ? rx_fail(P, "Invalid escape") : 'x';
    }
    case 'u': {
        int v = rx_unicode_escape(P, P->unicode);
        if (v >= 0) return v;
        return P->unicode ? rx_fail(P, "Invalid Unicode escape") : 'u';
    }
    }
    if (c >= '0' && c <= '9') {
        int next = rx_peek(P, 0);
        if (P->unicode) {
            if (c == '0' && !(next >= '0' && next <= '9')) return 0;
            return rx_fail(P, in_class ? "Invalid class escape" : "Invalid decimal escape");
        }
        if (c >= '8') return c;
        int v = c - '0'; /* octal, as of old */
        if (next >= '0' && next <= '7') {
            v = v * 8 + (next - '0');
            P->pos++;
            next = rx_peek(P, 0);
            if (c <= '3' && next >= '0' && next <= '7') {
                v = v * 8 + (next - '0');
                P->pos++;
            }
        }
        return v;
    }
    if (P->unicode && !rx_is_syntax(c) && !(in_class && c == '-')) {
        if (!(P->sets && in_class && c < 128 && strchr("&-!#%,:;<=>@`~", c))) return rx_fail(P, "Invalid escape");
    }
    if (!P->unicode && c == 'k' && P->named) return rx_fail(P, "Invalid named reference");
    return c;
}

static void rx_word_set(RParse *P, CSet *s) {
    cset_add(s, '0', '9');
    cset_add(s, 'A', 'Z');
    cset_add(s, '_', '_');
    cset_add(s, 'a', 'z');
    if (P->unicode && (P->flags & RF_ICASE)) {
        cset_add(s, 0x17F, 0x17F);
        cset_add(s, 0x212A, 0x212A);
    }
}

/* With the v flag and case ignored, a set holds only what characters are
   compared as, so that taking one from another comes out right. */
static void rx_leaf(RParse *P, CSet *s) {
    if (P->sets && (P->flags & RF_ICASE)) cset_canon(s, 1, 1);
    else cset_tidy(s);
}

static void rx_invert(RParse *P, CSet *s) {
    cset_invert(s);
    if (P->sets && (P->flags & RF_ICASE)) cset_canon(s, 1, 1);
}

/* \d \D \w \W \s \S \p{...} \P{...}: after the backslash; adds to the set. 0 if it is none of them. */
static int rx_class_escape(RParse *P, CSet *out) {
    int c = rx_peek(P, 0);
    CSet s = {0};
    if (c == 'd' || c == 'D') {
        cset_add(&s, '0', '9');
    } else if (c == 'w' || c == 'W') {
        rx_word_set(P, &s);
    } else if (c == 's' || c == 'S') {
        static const unsigned short sp[] = {9, 13, 32, 32, 0xA0, 0xA0, 0x1680, 0x1680, 0x2000, 0x200A, 0x2028, 0x2029, 0x202F, 0x202F, 0x205F, 0x205F, 0x3000, 0x3000, 0xFEFF, 0xFEFF};
        for (int i = 0; i < COUNT_OF(sp); i += 2) cset_add(&s, sp[i], sp[i + 1]);
    } else if ((c == 'p' || c == 'P') && P->unicode) {
        char text[64];
        int k = 2, n = 0, eq = -1;
        if (rx_peek(P, 1) != '{') return rx_fail(P, "Invalid property name");
        while (rx_peek(P, k) >= 0 && rx_peek(P, k) != '}' && n < 63) {
            int ch = rx_peek(P, k++);
            if (ch == '=' && eq < 0) eq = n;
            text[n++] = ch < 128 ? (char)ch : '?';
        }
        if (rx_peek(P, k) != '}' || !uni_property(&s, text, eq < 0 ? n : eq, eq < 0 ? NULL : text + eq + 1, n - eq - 1)) {
            free(s.r);
            return rx_fail(P, "Invalid property name");
        }
        P->pos += k;
    } else {
        return 0;
    }
    P->pos++;
    rx_leaf(P, &s);
    if (c == 'D' || c == 'W' || c == 'S' || c == 'P') rx_invert(P, &s);
    cset_join(out, &s);
    free(s.r);
    return 1;
}

/* One character of a class, or a set like \d (gives -2, and adds it). */
static int rx_class_atom(RParse *P, CSet *out) {
    int c = rx_peek(P, 0);
    if (c != '\\') {
        P->pos++;
        return c;
    }
    P->pos++;
    int e = rx_peek(P, 0);
    if (e < 0) return rx_fail(P, "\\ at end of pattern");
    if (e == 'b') {
        P->pos++;
        return '\b';
    }
    int set = rx_class_escape(P, out);
    if (set) return set < 0 ? -1 : -2;
    return rx_char_escape(P, 1);
}

/* [...] without the v flag, after the [ (and ^) */
static void rx_class(RParse *P, CSet *s) {
    while (!P->error) {
        int c = rx_peek(P, 0);
        if (c < 0) {
            rx_fail(P, "Unterminated character class");
            return;
        }
        if (c == ']') {
            P->pos++;
            return;
        }
        int lo = rx_class_atom(P, s);
        if (lo == -1) return;
        if (rx_peek(P, 0) == '-' && rx_peek(P, 1) >= 0 && rx_peek(P, 1) != ']') {
            P->pos++;
            int hi = rx_class_atom(P, s);
            if (hi == -1) return;
            if (lo == -2 || hi == -2) {
                if (P->unicode) {
                    rx_fail(P, "Invalid character class");
                    return;
                }
                if (lo >= 0) cset_add(s, (unsigned)lo, (unsigned)lo);
                cset_add(s, '-', '-');
                if (hi >= 0) cset_add(s, (unsigned)hi, (unsigned)hi);
                continue;
            }
            if (lo > hi) {
                rx_fail(P, "Range out of order in character class");
                return;
            }
            cset_add(s, (unsigned)lo, (unsigned)hi);
            continue;
        }
        if (lo >= 0) cset_add(s, (unsigned)lo, (unsigned)lo);
    }
}

/* The v flag's classes: sets within sets, && and --, and \q{abc|d} for
   strings of more than one character (kept as sequence nodes). */
typedef struct {
    CSet set;
    RNode *strings; /* RN_SEQ nodes, through next */
} VSet;

static void vset_class(RParse *P, VSet *out);

static int rx_same_string(RNode *a, RNode *b) {
    RNode *x = a->list, *y = b->list;
    for (; x && y; x = x->next, y = y->next)
        if (x->ch != y->ch) return 0;
    return !x && !y;
}

/* keep (or drop) the strings of a that are in b */
static void vset_strings(VSet *a, VSet *b, int keep) {
    RNode **at = &a->strings;
    while (*at) {
        int found = 0;
        for (RNode *s = b->strings; s && !found; s = s->next) found = rx_same_string(*at, s);
        if (found == keep) at = &(*at)->next;
        else *at = (*at)->next;
    }
}

static void vset_join(VSet *a, VSet *b) {
    cset_join(&a->set, &b->set);
    while (b->strings) {
        RNode *s = b->strings;
        b->strings = s->next;
        s->next = a->strings;
        a->strings = s;
    }
    free(b->set.r);
}

static int vset_reserved(RParse *P) { /* a character that cannot stand alone here */
    int c = rx_peek(P, 0);
    if (c < 0) return 1;
    if (c < 128 && strchr("()[]{}/-|", c)) return 1;
    return c < 128 && rx_peek(P, 1) == c && strchr("&!#$%*+,.:;<=>?@^`~", c) != NULL;
}

/* One operand: a character (returned), or -2 and the set in *v. */
static int vset_operand(RParse *P, VSet *v) {
    int c = rx_peek(P, 0);
    if (c == '[') {
        P->pos++;
        vset_class(P, v);
        return P->error ? -1 : -2;
    }
    if (c == '\\') {
        int e = rx_peek(P, 1);
        if (e == 'q') {
            if (rx_peek(P, 2) != '{') return rx_fail(P, "Invalid escape");
            P->pos += 3;
            for (;;) {
                RNode *seq = rx_node(P, RN_SEQ), **tail = seq ? &seq->list : NULL;
                int n = 0;
                unsigned only = 0;
                if (!seq) return -1;
                while (rx_peek(P, 0) >= 0 && rx_peek(P, 0) != '|' && rx_peek(P, 0) != '}') {
                    int ch;
                    if (rx_peek(P, 0) == '\\') {
                        P->pos++;
                        if (rx_peek(P, 0) == 'b') {
                            P->pos++;
                            ch = '\b';
                        } else {
                            ch = rx_char_escape(P, 1);
                        }
                        if (ch < 0) return -1;
                    } else {
                        if (vset_reserved(P)) return rx_fail(P, "Invalid character in character class");
                        ch = rx_peek(P, 0);
                        P->pos++;
                    }
                    RNode *one = rx_node(P, RN_CHAR);
                    if (!one) return -1;
                    one->ch = only = (unsigned)ch;
                    *tail = one;
                    tail = &one->next;
                    n++;
                }
                if (n == 1) {
                    cset_add(&v->set, only, only);
                } else {
                    seq->next = v->strings;
                    v->strings = seq;
                }
                if (rx_peek(P, 0) < 0) return rx_fail(P, "Invalid escape");
                P->pos++;
                if (P->p[P->pos - 1] == '}') break;
            }
            rx_leaf(P, &v->set);
            return -2;
        }
        P->pos++;
        if (e == 'b') {
            P->pos++;
            return '\b';
        }
        int set = rx_class_escape(P, &v->set);
        if (set) return set < 0 ? -1 : -2;
        return rx_char_escape(P, 1);
    }
    if (vset_reserved(P)) return rx_fail(P, c < 0 ? "Unterminated character class" : "Invalid character in character class");
    P->pos++;
    return c;
}

static void vset_class(RParse *P, VSet *out) {
    int negate = 0, op = 0, items = 0;
    if (++P->depth > 200) {
        rx_fail(P, "Regular expression too large");
        return;
    }
    if (rx_peek(P, 0) == '^') {
        negate = 1;
        P->pos++;
    }
    while (!P->error) {
        int c = rx_peek(P, 0);
        if (c < 0) {
            rx_fail(P, "Unterminated character class");
            break;
        }
        if (c == ']') {
            P->pos++;
            break;
        }
        int two = rx_peek(P, 1) == c && (c == '&' || c == '-') ? c : 0;
        if (items && two) {
            if ((items > 1 && op != two) || (op && op != two)) {
                rx_fail(P, "Invalid set operation in character class");
                break;
            }
            op = two;
            P->pos += 2;
            if (op == '&' && rx_peek(P, 0) == '&') {
                rx_fail(P, "Invalid set operation in character class");
                break;
            }
        } else if (op) {
            rx_fail(P, "Invalid set operation in character class");
            break;
        }
        VSet v = {0};
        int lo = vset_operand(P, &v);
        if (lo == -1) {
            free(v.set.r);
            break;
        }
        if (lo >= 0) {
            int hi = lo;
            if (!op && rx_peek(P, 0) == '-' && rx_peek(P, 1) != '-') {
                P->pos++;
                hi = vset_operand(P, &v);
                if (hi < lo) {
                    rx_fail(P, hi == -2 ? "Invalid character class" : "Range out of order in character class");
                    free(v.set.r);
                    break;
                }
                items++; /* (a range cannot be an operand of && or --) */
            }
            cset_add(&v.set, (unsigned)lo, (unsigned)hi);
            rx_leaf(P, &v.set);
        }
        cset_tidy(&v.set);
        if (!op) {
            vset_join(out, &v);
        } else if (op == '&') {
            cset_keep(&out->set, &v.set);
            vset_strings(out, &v, 1);
            free(v.set.r);
        } else {
            cset_invert(&v.set);
            cset_keep(&out->set, &v.set);
            vset_strings(out, &v, 0);
            free(v.set.r);
        }
        items++;
    }
    cset_tidy(&out->set);
    if (negate) {
        if (out->strings) rx_fail(P, "Negated character class may contain strings");
        rx_invert(P, &out->set);
    }
    P->depth--;
}

static RNode *rx_disjunction(RParse *P);

static int rx_name_char(int c, int start) {
    if (c == '$' || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return 1;
    if (c < 128) return !start && c >= '0' && c <= '9';
    if (!start && (c == 0x200C || c == 0x200D)) return 1;
    static CSet id[2];
    if (!id[start].n) uni_property(&id[start], start ? "ID_Start" : "ID_Continue", start ? 8 : 11, NULL, 0);
    return cset_has(&id[start], (unsigned)c);
}

/* A group's name, after the <: kept for good, as UTF-8 */
static const char *rx_group_name(RParse *P) {
    Buf b = {0};
    for (int first = 1;; first = 0) {
        int c = rx_peek(P, 0);
        if (c < 0) break;
        P->pos++;
        if (c == '>') {
            if (first) break;
            return buf_done_kept(&b);
        }
        if (c == '\\') {
            if (rx_peek(P, 0) != 'u') break;
            P->pos++;
            c = rx_unicode_escape(P, 1);
            if (c < 0) break;
        } else if (c >= 0xD800 && c < 0xDC00 && rx_peek(P, 0) >= 0xDC00 && rx_peek(P, 0) < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (rx_peek(P, 0) - 0xDC00);
            P->pos++;
        }
        if (!rx_name_char(c, first)) break;
        put_utf8(&b, (unsigned)c);
    }
    free(b.p);
    rx_fail(P, "Invalid capture group name");
    return NULL;
}

/* {n}, {n,}, {n,m} at the position: 1 and the position moved past it */
static int rx_braces(RParse *P, int *min, int *max) {
    int k = 1, digits = 0;
    double a = 0, b = 0;
    while (rx_peek(P, k) >= '0' && rx_peek(P, k) <= '9') a = a * 10 + (rx_peek(P, k++) - '0'), digits++;
    if (!digits) return 0;
    b = a;
    if (rx_peek(P, k) == ',') {
        k++;
        b = 1e30;
        if (rx_peek(P, k) >= '0' && rx_peek(P, k) <= '9') {
            b = 0;
            while (rx_peek(P, k) >= '0' && rx_peek(P, k) <= '9') b = b * 10 + (rx_peek(P, k++) - '0');
        }
    }
    if (rx_peek(P, k) != '}') return 0;
    if (a > b) {
        rx_fail(P, "numbers out of order in {} quantifier");
        return 0;
    }
    *min = a > 1e9 ? 1000000000 : (int)a;
    *max = b > 1e9 ? 1 << 30 : (int)b;
    P->pos += k + 1;
    return 1;
}

static RNode *rx_set_node(RParse *P, CSet s) {
    RNode *n = rx_node(P, RN_SET);
    if (n) n->set = s;
    else free(s.r);
    return n;
}

static RNode *rx_char_node(RParse *P, unsigned c) {
    RNode *n = rx_node(P, RN_CHAR);
    if (n) n->ch = c;
    return n;
}

static RNode *rx_atom(RParse *P, int *quantifiable) {
    int c = rx_peek(P, 0);
    RNode *n;
    *quantifiable = 1;
    switch (c) {
    case '^': case '$':
        P->pos++;
        *quantifiable = 0;
        return rx_node(P, c == '^' ? RN_START : RN_END);
    case '.':
        P->pos++;
        return rx_node(P, RN_ANY);
    case '(': {
        P->pos++;
        int saved = P->flags;
        if (rx_peek(P, 0) == '?') {
            int k = rx_peek(P, 1), k2 = rx_peek(P, 2);
            if (k == '=' || k == '!' || (k == '<' && (k2 == '=' || k2 == '!'))) {
                n = rx_node(P, RN_LOOK);
                if (!n) return NULL;
                n->behind = k == '<';
                n->negate = k == '!' || (k == '<' && k2 == '!');
                P->pos += n->behind ? 3 : 2;
                *quantifiable = !n->behind && !P->unicode;
                int from = P->groups;
                n->list = rx_disjunction(P);
                n->cap_from = from + 1;
                n->cap_to = P->groups;
            } else if (k == '<') {
                P->pos += 2;
                const char *name = rx_group_name(P);
                if (!name) return NULL;
                n = rx_node(P, RN_GROUP);
                if (!n) return NULL;
                n->name = name;
                n->group = ++P->groups;
                if (P->names && P->groups <= P->total) P->names[P->groups] = (char *)name;
                P->count_names++;
                n->list = rx_disjunction(P);
            } else { /* (?: or (?ims-ims: */
                int on = 0, off = 0, *to = &on, any = 0;
                P->pos++;
                for (;; P->pos++) {
                    int f = rx_peek(P, 0);
                    if (f == ':') break;
                    int bit = f == 'i' ? RF_ICASE : f == 'm' ? RF_MULTI : f == 's' ? RF_DOTALL : 0;
                    if (f == '-' && to == &on) {
                        to = &off;
                    } else if (!bit || ((on | off) & bit)) {
                        rx_fail(P, "Invalid group");
                        return NULL;
                    } else {
                        *to |= bit;
                        any = 1;
                    }
                }
                if (to == &off && !any) {
                    rx_fail(P, "Invalid flag group");
                    return NULL;
                }
                P->pos++;
                P->flags = (P->flags | on) & ~off;
                n = rx_disjunction(P);
            }
        } else {
            n = rx_node(P, RN_GROUP);
            if (!n) return NULL;
            n->group = ++P->groups;
            n->list = rx_disjunction(P);
        }
        P->flags = saved;
        if (P->error) return NULL;
        if (rx_peek(P, 0) != ')') {
            rx_fail(P, "Unterminated group");
            return NULL;
        }
        P->pos++;
        return n;
    }
    case '[': {
        P->pos++;
        if (P->sets) {
            VSet v = {0};
            vset_class(P, &v);
            n = rx_set_node(P, v.set);
            if (!n || P->error || !v.strings) return P->error ? NULL : n;
            /* longest first, then the single characters, then the empty one */
            RNode *alt = rx_node(P, RN_ALT), *sorted = NULL, *empty = NULL;
            if (!alt) return NULL;
            while (v.strings) {
                RNode *s = v.strings, **at = &sorted;
                v.strings = s->next;
                int len = 0;
                for (RNode *x = s->list; x; x = x->next) len++;
                if (!len) {
                    s->next = NULL;
                    empty = s;
                    continue;
                }
                s->min = len;
                while (*at && (*at)->min >= len) at = &(*at)->next;
                s->next = *at;
                *at = s;
            }
            RNode **at = &sorted;
            while (*at) at = &(*at)->next;
            *at = n;
            n->next = empty;
            alt->list = sorted;
            return alt;
        }
        int negate = rx_peek(P, 0) == '^';
        if (negate) P->pos++;
        CSet s = {0};
        rx_class(P, &s);
        n = rx_set_node(P, s);
        if (!n || P->error) return NULL;
        if (P->flags & RF_ICASE) cset_canon(&n->set, P->unicode, 0);
        else cset_tidy(&n->set);
        if (negate) cset_invert(&n->set);
        return n;
    }
    case '\\': {
        P->pos++;
        int e = rx_peek(P, 0);
        if (e < 0) {
            rx_fail(P, "\\ at end of pattern");
            return NULL;
        }
        if (e == 'b' || e == 'B') {
            P->pos++;
            n = rx_node(P, RN_WORDB);
            if (n) n->negate = e == 'B';
            *quantifiable = 0;
            return n;
        }
        if (e >= '1' && e <= '9') {
            double v = 0;
            int k = 0;
            while (rx_peek(P, k) >= '0' && rx_peek(P, k) <= '9') v = v * 10 + (rx_peek(P, k++) - '0');
            if (v <= P->total) {
                P->pos += k;
                n = rx_node(P, RN_BACKREF);
                if (n) n->group = (int)v;
                return n;
            }
            if (P->unicode) {
                rx_fail(P, "Invalid escape");
                return NULL;
            }
        }
        if (e == 'k' && (P->unicode || P->named)) {
            P->pos++;
            if (rx_peek(P, 0) != '<') {
                rx_fail(P, "Invalid named reference");
                return NULL;
            }
            P->pos++;
            const char *name = rx_group_name(P);
            n = name ? rx_node(P, RN_BACKREF) : NULL;
            if (!n) return NULL;
            n->group = -1;
            n->name = name;
            return n;
        }
        CSet s = {0};
        int set = rx_class_escape(P, &s);
        if (set) {
            n = rx_set_node(P, s);
            if (n && (P->flags & RF_ICASE) && !P->sets) cset_canon(&n->set, P->unicode, 0);
            else if (n) cset_tidy(&n->set);
            return set < 0 ? NULL : n;
        }
        int v = rx_char_escape(P, 0);
        return v < 0 ? NULL : rx_char_node(P, (unsigned)v);
    }
    case '*': case '+': case '?':
        rx_fail(P, "Nothing to repeat");
        return NULL;
    case '{': {
        int a, b, at = P->pos;
        if (P->unicode || rx_braces(P, &a, &b)) {
            P->pos = at;
            rx_fail(P, "Nothing to repeat");
            return NULL;
        }
        break;
    }
    case '}': case ']':
        if (P->unicode) {
            rx_fail(P, "Lone quantifier brackets");
            return NULL;
        }
        break;
    }
    P->pos++;
    return rx_char_node(P, (unsigned)c);
}

static RNode *rx_sequence(RParse *P) {
    RNode *seq = rx_node(P, RN_SEQ);
    if (!seq) return NULL;
    RNode **tail = &seq->list;
    while (!P->error && rx_peek(P, 0) >= 0 && rx_peek(P, 0) != '|' && rx_peek(P, 0) != ')') {
        int from = P->groups, quantifiable;
        RNode *n = rx_atom(P, &quantifiable);
        if (!n || P->error) return NULL;
        int q = rx_peek(P, 0), min = -1, max = 1 << 30;
        if (q == '*') min = 0, P->pos++;
        else if (q == '+') min = 1, P->pos++;
        else if (q == '?') min = 0, max = 1, P->pos++;
        else if (q == '{' && !rx_braces(P, &min, &max)) {
            min = -1;
            if (P->unicode) rx_fail(P, "Incomplete quantifier");
            if (P->error) return NULL;
        }
        if (min >= 0) {
            if (!quantifiable) {
                rx_fail(P, "Nothing to repeat");
                return NULL;
            }
            RNode *r = rx_node(P, RN_REPEAT);
            if (!r) return NULL;
            r->min = min;
            r->max = max;
            r->greedy = 1;
            if (rx_peek(P, 0) == '?') {
                r->greedy = 0;
                P->pos++;
            }
            r->cap_from = from + 1;
            r->cap_to = P->groups;
            r->list = n;
            n = r;
        }
        *tail = n;
        tail = &n->next;
    }
    return seq;
}

static RNode *rx_disjunction(RParse *P) {
    if (++P->depth > 1000) {
        rx_fail(P, "Regular expression too large");
        return NULL;
    }
    RNode *first = rx_sequence(P), *alt = NULL, **tail = NULL;
    while (!P->error && first && rx_peek(P, 0) == '|') {
        P->pos++;
        if (!alt) {
            alt = rx_node(P, RN_ALT);
            if (!alt) return NULL;
            alt->list = first;
            tail = &first->next;
        }
        RNode *s = rx_sequence(P);
        if (!s) return NULL;
        *tail = s;
        tail = &s->next;
    }
    P->depth--;
    return alt ? alt : first;
}

/* The same name twice is allowed only in different alternatives. Collects
   the names below n into list; 0 if a name clashes. */
static int rx_check_names(RNode *n, const char **list, int *count) {
    if (!n) return 1;
    if (n->type == RN_ALT) {
        int start = *count;
        const char **mine = malloc(sizeof(char *) * 512);
        int total = 0, ok = mine != NULL;
        for (RNode *a = n->list; a && ok; a = a->next) {
            int k = start;
            ok = rx_check_names(a, list, &k);
            for (int i = start; i < k && total < 512; i++) mine[total++] = list[i];
        }
        for (int i = 0; i < total && start + i < 512; i++) list[start + i] = mine[i];
        *count = start + total < 512 ? start + total : 512;
        free(mine);
        return ok;
    }
    if (n->type == RN_GROUP && n->name) {
        for (int i = 0; i < *count; i++)
            if (!strcmp(list[i], n->name)) return 0;
        if (*count < 512) list[(*count)++] = n->name;
    }
    if (n->type == RN_SEQ || n->type == RN_GROUP || n->type == RN_REPEAT || n->type == RN_LOOK)
        for (RNode *a = n->list; a; a = a->next)
            if (!rx_check_names(a, list, count)) return 0;
    return 1;
}

/* ---------------------------------------------------------------- the code */

enum {
    RO_CHAR, RO_CHARI, RO_ANY, RO_ALL, RO_SET, RO_SETI,       /* one character: op, argument */
    RO_BCHAR, RO_BCHARI, RO_BANY, RO_BALL, RO_BSET, RO_BSETI, /* the one before */
    RO_JMP, RO_SPLIT, RO_SPLIT2, RO_SAVE, RO_CLEAR, RO_SETREG, RO_MARK, RO_ENDLOOP, RO_RUN, RO_LAZY,
    RO_LOOK, RO_MATCH, RO_BACKREF, RO_START, RO_END, RO_WORDB
};

static void rx_emit(Regex *re, int v) {
    if (re->ncode == re->capcode) {
        int cap = re->capcode ? re->capcode * 2 : 64;
        int *c = realloc(re->code, sizeof(int) * (size_t)cap);
        if (!c) return;
        re->code = c;
        re->capcode = cap;
    }
    re->code[re->ncode++] = v;
}

static int rx_add_set(Regex *re, CSet *s) {
    if (!(re->nsets & 7)) {
        RSet *t = realloc(re->sets, sizeof(RSet) * (size_t)(re->nsets + 8));
        if (!t) return 0;
        re->sets = t;
    }
    RSet *r = &re->sets[re->nsets];
    memset(r, 0, sizeof(*r));
    r->set = *s;
    memset(s, 0, sizeof(*s)); /* (it is the code's now) */
    for (int i = 0; i < r->set.n && r->set.r[i].lo < 256; i++)
        for (unsigned c = r->set.r[i].lo; c <= r->set.r[i].hi && c < 256; c++) r->low[c >> 3] |= (unsigned char)(1 << (c & 7));
    return re->nsets++;
}

/* the op and argument matching one character: 0 if the node is not that */
static int rx_single(Regex *re, RNode *n, int *op, int *arg) {
    while ((n->type == RN_SEQ || n->type == RN_ALT) && n->list && !n->list->next) n = n->list;
    int icase = n->flags & RF_ICASE;
    switch (n->type) {
    case RN_CHAR: {
        if (icase) { /* (only letters need the slower comparison) */
            unsigned c = rx_canon(n->ch, re->unicode);
            int alone = c == n->ch;
            for (unsigned k = 0; alone && k < 128; k++) alone = k == c || rx_canon(k, re->unicode) != c;
            *op = alone && n->ch < 128 ? RO_CHAR : RO_CHARI;
            *arg = (int)c;
        } else {
            *op = RO_CHAR;
            *arg = (int)n->ch;
        }
        return 1;
    }
    case RN_ANY:
        *op = n->flags & RF_DOTALL ? RO_ALL : RO_ANY;
        *arg = 0;
        return 1;
    case RN_SET:
        *op = icase ? RO_SETI : RO_SET;
        if (!n->min) { /* (once, however often it is asked) */
            n->group = rx_add_set(re, &n->set);
            n->min = 1;
        }
        *arg = n->group;
        return 1;
    }
    return 0;
}

static int rx_can_be_empty(RNode *n) {
    switch (n->type) {
    case RN_CHAR: case RN_ANY: case RN_SET: return 0;
    case RN_SEQ:
        for (RNode *a = n->list; a; a = a->next)
            if (!rx_can_be_empty(a)) return 0;
        return 1;
    case RN_ALT:
        for (RNode *a = n->list; a; a = a->next)
            if (rx_can_be_empty(a)) return 1;
        return 0;
    case RN_GROUP: return rx_can_be_empty(n->list);
    case RN_REPEAT: return n->min == 0 || rx_can_be_empty(n->list);
    }
    return 1;
}

static void rx_compile(RParse *P, RNode *n, int back);

static void rx_compile_reversed(RParse *P, RNode *n) { /* a sequence read backwards */
    if (!n) return;
    RNode *parts[64];
    int k = 0;
    RNode *a = n;
    while (a && k < 64) parts[k++] = a, a = a->next;
    if (a) rx_compile_reversed(P, a);
    while (k) rx_compile(P, parts[--k], 1);
}

static void rx_compile(RParse *P, RNode *n, int back) {
    Regex *re = P->re;
    int op, arg;
    if (!n || re->ncode > 4000000) return;
    if (rx_single(re, n, &op, &arg)) {
        rx_emit(re, op + (back ? RO_BCHAR : 0));
        rx_emit(re, arg);
        return;
    }
    switch (n->type) {
    case RN_SEQ:
        if (back) rx_compile_reversed(P, n->list);
        else for (RNode *a = n->list; a; a = a->next) rx_compile(P, a, 0);
        return;
    case RN_ALT: {
        int ends = -1; /* jumps to the end, chained through their addresses */
        for (RNode *a = n->list; a; a = a->next) {
            int split = re->ncode;
            if (a->next) {
                rx_emit(re, RO_SPLIT);
                rx_emit(re, 0);
            }
            rx_compile(P, a, back);
            if (a->next) {
                rx_emit(re, RO_JMP);
                rx_emit(re, ends);
                ends = re->ncode - 1;
                re->code[split + 1] = re->ncode;
            }
        }
        while (ends >= 0) {
            int next = re->code[ends];
            re->code[ends] = re->ncode;
            ends = next;
        }
        return;
    }
    case RN_GROUP:
        rx_emit(re, RO_SAVE);
        rx_emit(re, 2 * n->group + (back ? 1 : 0));
        rx_compile(P, n->list, back);
        rx_emit(re, RO_SAVE);
        rx_emit(re, 2 * n->group + (back ? 0 : 1));
        return;
    case RN_LOOK: {
        int at = re->ncode;
        rx_emit(re, RO_LOOK);
        rx_emit(re, n->negate);
        rx_emit(re, 0);
        rx_compile(P, n->list, n->behind);
        rx_emit(re, RO_MATCH);
        re->code[at + 2] = re->ncode;
        return;
    }
    case RN_BACKREF: {
        int at = re->ncode, count = 0;
        rx_emit(re, RO_BACKREF);
        rx_emit(re, (n->flags & RF_ICASE ? 1 : 0) | (back ? 2 : 0));
        rx_emit(re, 0);
        if (n->group >= 0) {
            rx_emit(re, n->group);
            count = 1;
        } else {
            for (int g = 1; g <= P->groups; g++) {
                if (!P->names[g] || strcmp(P->names[g], n->name)) continue;
                rx_emit(re, g);
                count++;
            }
            if (!count) rx_fail(P, "Invalid named capture referenced");
        }
        re->code[at + 2] = count;
        return;
    }
    case RN_START: case RN_END:
        rx_emit(re, n->type == RN_START ? RO_START : RO_END);
        rx_emit(re, n->flags & RF_MULTI ? 1 : 0);
        return;
    case RN_WORDB:
        rx_emit(re, RO_WORDB);
        rx_emit(re, n->negate | (re->unicode && (n->flags & RF_ICASE) ? 2 : 0));
        return;
    case RN_REPEAT: {
        if (n->max == 0) return;
        if (!back && n->cap_to < n->cap_from && rx_single(re, n->list, &op, &arg)) { /* one character, repeated */
            rx_emit(re, n->greedy ? RO_RUN : RO_LAZY);
            rx_emit(re, n->min);
            rx_emit(re, n->max);
            rx_emit(re, op);
            rx_emit(re, arg);
            return;
        }
        int empty = rx_can_be_empty(n->list), mark = -1, split = -1, count = -1;
        if (empty) mark = re->nregs++;
        if (n->max != 1) {
            count = re->nregs++;
            rx_emit(re, RO_SETREG);
            rx_emit(re, count);
            rx_emit(re, 0);
        }
        if (n->min == 0) {
            split = re->ncode;
            rx_emit(re, n->greedy ? RO_SPLIT : RO_SPLIT2);
            rx_emit(re, 0);
        }
        int top = re->ncode;
        if (n->cap_to >= n->cap_from) {
            rx_emit(re, RO_CLEAR);
            rx_emit(re, n->cap_from);
            rx_emit(re, n->cap_to);
        }
        if (empty) {
            rx_emit(re, RO_MARK);
            rx_emit(re, mark);
        }
        rx_compile(P, n->list, back);
        rx_emit(re, RO_ENDLOOP); /* (also for one time at most: an empty turn does not count) */
        rx_emit(re, top);
        rx_emit(re, count);
        rx_emit(re, n->min);
        rx_emit(re, n->max);
        rx_emit(re, n->greedy);
        rx_emit(re, mark);
        if (split >= 0) re->code[split + 1] = re->ncode;
        return;
    }
    }
}

/* What can a match start with? Sets the bits; 1 if it can be nothing. */
static int rx_first(Regex *re, RNode *n, int *any) {
    switch (n->type) {
    case RN_CHAR:
        if (n->flags & RF_ICASE) {
            unsigned c = rx_canon(n->ch, re->unicode);
            for (unsigned k = 0; k < 256; k++)
                if (rx_canon(k, re->unicode) == c) re->first[k >> 3] |= (unsigned char)(1 << (k & 7));
            re->first[32] = 1;
        } else if (n->ch < 256) {
            re->first[n->ch >> 3] |= (unsigned char)(1 << (n->ch & 7));
        } else {
            re->first[32] = 1;
        }
        return 0;
    case RN_SET: {
        RSet *s = n->min ? &re->sets[n->group] : NULL;
        CSet *set = s ? &s->set : &n->set;
        for (unsigned k = 0; k < 256; k++)
            if (cset_has(set, n->flags & RF_ICASE ? rx_canon(k, re->unicode) : k)) re->first[k >> 3] |= (unsigned char)(1 << (k & 7));
        if ((set->n && set->r[set->n - 1].hi > 255) || (n->flags & RF_ICASE)) re->first[32] = 1;
        return 0;
    }
    case RN_SEQ:
        for (RNode *a = n->list; a; a = a->next)
            if (!rx_first(re, a, any)) return 0;
        return 1;
    case RN_ALT: {
        int empty = 0;
        for (RNode *a = n->list; a; a = a->next) empty |= rx_first(re, a, any);
        return empty;
    }
    case RN_GROUP: return rx_first(re, n->list, any);
    case RN_REPEAT: return rx_first(re, n->list, any) || n->min == 0;
    case RN_START: case RN_END: case RN_WORDB: case RN_LOOK: return 1;
    }
    *any = 1;
    return 0;
}

static void regex_free(Regex *re) {
    if (!re || --re->refs > 0) return;
    for (int i = 0; i < re->nsets; i++) free(re->sets[i].set.r);
    free(re->sets);
    free(re->code);
    if (re->names)
        for (int i = 1; i <= re->groups; i++) free(re->names[i]);
    free(re->names);
    free(re->source);
    free(re);
}

/* The compiled ones are kept a while: a literal in a loop, or the same
   pattern made again, need not be compiled again. */
#define REGEX_KEPT 512
#ifndef REGEX_STEPS /* (tools/fuzz has it smaller) */
#define REGEX_STEPS 40000000
#endif
static Regex *regex_kept[REGEX_KEPT];

static Regex *regex_compile(JsStr *pattern, JsStr *flags, const char **error) {
    unsigned hash = str_hash(pattern->s, pattern->len) * 31 + str_hash(flags->s, flags->len);
    Regex *re = regex_kept[hash % REGEX_KEPT];
    if (re && re->hash == hash && re->source_len == pattern->len + flags->len && !memcmp(re->source, pattern->s, (size_t)pattern->len) &&
        !memcmp(re->source + pattern->len, flags->s, (size_t)flags->len)) {
        re->refs++;
        return re;
    }
    re = malloc(sizeof(Regex));
    if (!re) {
        *error = "out of memory";
        return NULL;
    }
    memset(re, 0, sizeof(*re));
    re->refs = 1;
    const char *bad = "Invalid flags";
    for (int i = 0; i < flags->len; i++) {
        int *f = flags->s[i] == 'i' ? &re->icase : flags->s[i] == 'm' ? &re->multiline : flags->s[i] == 's' ? &re->dotall :
                 flags->s[i] == 'g' ? &re->global : flags->s[i] == 'y' ? &re->sticky : flags->s[i] == 'u' ? &re->unicode :
                 flags->s[i] == 'v' ? &re->sets_mode : flags->s[i] == 'd' ? &re->indices : NULL;
        if (!f || *f) {
            *error = bad;
            free(re);
            return NULL;
        }
        *f = 1;
    }
    if (re->unicode && re->sets_mode) {
        *error = bad;
        free(re);
        return NULL;
    }
    if (re->sets_mode) re->unicode = 1;
    /* the pattern as units or code points */
    unsigned *p = malloc(sizeof(unsigned) * (size_t)(pattern->len + 1));
    if (!p) {
        *error = "out of memory";
        free(re);
        return NULL;
    }
    int n = 0;
    for (int i = 0; i < pattern->len;) {
        unsigned c;
        i += js_utf8_next(pattern->s + i, pattern->len - i, &c);
        if (c > 0xFFFF && !re->unicode) {
            p[n++] = 0xD800 + ((c - 0x10000) >> 10);
            c = 0xDC00 + ((c - 0x10000) & 0x3FF);
        }
        p[n++] = c;
    }
    RParse P;
    memset(&P, 0, sizeof(P));
    P.p = p;
    P.len = n;
    P.re = re;
    P.unicode = re->unicode;
    P.sets = re->sets_mode;
    P.flags = (re->icase ? RF_ICASE : 0) | (re->multiline ? RF_MULTI : 0) | (re->dotall ? RF_DOTALL : 0);
    for (int i = 0, in_class = 0; i < n; i++) { /* how many groups there are, and whether any is named */
        if (p[i] == '\\') i++;
        else if (p[i] == '[') in_class = P.sets ? in_class + 1 : 1;
        else if (p[i] == ']' && in_class) in_class--;
        else if (p[i] == '(' && !in_class) {
            if (i + 1 >= n || p[i + 1] != '?') P.total++;
            else if (i + 3 < n && p[i + 2] == '<' && p[i + 3] != '=' && p[i + 3] != '!') P.total++, P.named = 1;
        }
    }
    P.names = malloc(sizeof(char *) * (size_t)(P.total + 2));
    if (!P.names) P.error = "out of memory";
    else memset(P.names, 0, sizeof(char *) * (size_t)(P.total + 2));
    RNode *root = P.error ? NULL : rx_disjunction(&P);
    if (!P.error && P.pos < n) P.error = "Unmatched ')'";
    if (!P.error && P.count_names > 1) {
        const char **list = malloc(sizeof(char *) * 512);
        int count = 0;
        if (list && !rx_check_names(root, list, &count)) P.error = "Duplicate capture group name";
        free(list);
    }
    re->groups = P.groups;
    if (!P.error) {
        re->nregs = 2 * (P.groups + 1);
        rx_compile(&P, root, 0);
        rx_emit(re, RO_MATCH);
        int any = 0;
        re->use_first = !rx_first(re, root, &any) && !any;
        if (!re->code) P.error = "out of memory";
    }
    if (P.names && P.named) {
        re->names = P.names;
        re->named = 1;
        for (int i = 1; i <= P.groups; i++) { /* (the tree's names go with it) */
            if (!P.names[i]) continue;
            char *copy = malloc(strlen(P.names[i]) + 1);
            if (copy) strcpy(copy, P.names[i]);
            P.names[i] = copy;
        }
    } else {
        free(P.names);
    }
    while (P.nodes) {
        RNode *next = P.nodes->all;
        free(P.nodes->set.r);
        if (P.nodes->type == RN_GROUP || P.nodes->type == RN_BACKREF) free((char *)P.nodes->name);
        free(P.nodes);
        P.nodes = next;
    }
    free(p);
    if (P.error) {
        *error = P.error;
        regex_free(re);
        return NULL;
    }
    re->hash = hash;
    re->source_len = pattern->len + flags->len;
    re->source = malloc((size_t)re->source_len + 1);
    if (re->source) {
        memcpy(re->source, pattern->s, (size_t)pattern->len);
        memcpy(re->source + pattern->len, flags->s, (size_t)flags->len);
        regex_free(regex_kept[hash % REGEX_KEPT]);
        regex_kept[hash % REGEX_KEPT] = re;
        re->refs++;
    }
    return re;
}

/* ---------------------------------------------------------------- matching */

typedef struct {
    const Regex *re;
    const unsigned char *b;   /* the text: bytes, when all of it is ASCII */
    const unsigned short *w;  /* or units */
    int len;
    int *regs;
    int *stack;    /* entries of three: pc (or ~register), position (or old value), extra */
    int sp, cap;
    int looks;     /* inside this many lookaheads */
    long budget;
} Matcher;

static Matcher M;

static int rx_word_char(unsigned c, int fold) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (fold && (c == 0x17F || c == 0x212A));
}

static int rx_grow(void) {
    int cap = M.cap ? M.cap * 2 : 3 * 512;
    int *s = cap > 120000000 ? NULL : realloc(M.stack, sizeof(int) * (size_t)cap);
    if (!s) {
        M.budget = -1;
        return 0;
    }
    M.stack = s;
    M.cap = cap;
    return 1;
}

static inline int rx_push(int a, int b, int c) {
    if (M.sp + 3 > M.cap && !rx_grow()) return 0;
    int *s = M.stack + M.sp;
    s[0] = a;
    s[1] = b;
    s[2] = c;
    M.sp += 3;
    return 1;
}

static inline void rx_set_reg(int r, int v) {
    if (M.sp || M.looks) rx_push(~r, M.regs[r], 0);
    M.regs[r] = v;
}

static inline int rx_in_set(int index, unsigned c) {
    const RSet *s = &M.re->sets[index];
    return c < 256 ? s->low[c >> 3] >> (c & 7) & 1 : cset_has(&s->set, c);
}

static inline int rx_one(int op, int arg, unsigned c, int unicode) {
    switch (op) {
    case RO_CHAR: return c == (unsigned)arg;
    case RO_CHARI: return rx_canon(c, unicode) == (unsigned)arg;
    case RO_ANY: return c != '\n' && c != '\r' && c != 0x2028 && c != 0x2029;
    case RO_ALL: return 1;
    case RO_SET: return rx_in_set(arg, c);
    case RO_SETI: return rx_in_set(arg, rx_canon(c, unicode));
    }
    return 0;
}

static int rx_run_bytes(int pc, int i);
static int rx_run_units(int pc, int i);

/* Run the code from pc at position i: where the match ends, or -1. */
__attribute__((always_inline)) static inline int rx_run(int pc, int i, const int wide) {
    const int *code = M.re->code;
    const int len = M.len, uni = wide && M.re->unicode, unicode = M.re->unicode;
    const unsigned char *b = M.b;
    const unsigned short *w = M.w;
    const int base = M.sp;
#define UNIT(k) (wide ? (unsigned)w[k] : (unsigned)b[k])
#define READ(c) do { \
        c = UNIT(i); i++; \
        if (uni && c >= 0xD800 && c < 0xDC00 && i < len && w[i] >= 0xDC00 && w[i] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (w[i++] - 0xDC00u); \
    } while (0)
#define READ_BACK(c) do { \
        i--; c = UNIT(i); \
        if (uni && c >= 0xDC00 && c < 0xE000 && i > 0 && w[i - 1] >= 0xD800 && w[i - 1] < 0xDC00) c = 0x10000 + ((w[--i] - 0xD800u) << 10) + (c - 0xDC00); \
    } while (0)
    for (;;) {
        unsigned c;
        int op = code[pc];
        switch (op) {
        case RO_CHAR:
            if (i >= len) goto fail;
            READ(c);
            if (c != (unsigned)code[pc + 1]) goto fail;
            pc += 2;
            continue;
        case RO_CHARI: case RO_ANY: case RO_ALL: case RO_SET: case RO_SETI:
            if (i >= len) goto fail;
            READ(c);
            if (!rx_one(op, code[pc + 1], c, unicode)) goto fail;
            pc += 2;
            continue;
        case RO_BCHAR: case RO_BCHARI: case RO_BANY: case RO_BALL: case RO_BSET: case RO_BSETI:
            if (i <= 0) goto fail;
            READ_BACK(c);
            if (!rx_one(op - RO_BCHAR, code[pc + 1], c, unicode)) goto fail;
            pc += 2;
            continue;
        case RO_JMP: pc = code[pc + 1]; continue;
        case RO_SPLIT:
            if (!rx_push(code[pc + 1], i, -1)) return -1;
            pc += 2;
            continue;
        case RO_SPLIT2:
            if (!rx_push(pc + 2, i, -1)) return -1;
            pc = code[pc + 1];
            continue;
        case RO_SAVE:
            rx_set_reg(code[pc + 1], i);
            pc += 2;
            continue;
        case RO_CLEAR:
            for (int g = 2 * code[pc + 1]; g <= 2 * code[pc + 2] + 1; g++)
                if (M.regs[g] >= 0) rx_set_reg(g, -1);
            pc += 3;
            continue;
        case RO_SETREG:
            rx_set_reg(code[pc + 1], code[pc + 2]);
            pc += 3;
            continue;
        case RO_MARK:
            rx_set_reg(code[pc + 1], i);
            pc += 2;
            continue;
        case RO_ENDLOOP: { /* top, counter, min, max, greedy, mark */
            int top = code[pc + 1], counter = code[pc + 2], min = code[pc + 3], max = code[pc + 4], mark = code[pc + 6];
            int n = counter >= 0 ? M.regs[counter] + 1 : 1;
            if (mark >= 0 && n > min && M.regs[mark] == i) goto fail;
            if (counter >= 0) rx_set_reg(counter, n);
            if (n < min) {
                pc = top;
            } else if (n >= max) {
                pc += 7;
            } else if (code[pc + 5]) {
                if (!rx_push(pc + 7, i, -1)) return -1;
                pc = top;
            } else {
                if (!rx_push(top, i, -1)) return -1;
                pc += 7;
            }
            continue;
        }
        case RO_RUN: { /* min, max, op, argument: as many as there are */
            int min = code[pc + 1], max = code[pc + 2], one = code[pc + 3], arg = code[pc + 4], n = 0, least = i;
            pc += 5;
            while (n < max && i < len) {
                int at = i;
                READ(c);
                if (!rx_one(one, arg, c, unicode)) {
                    i = at;
                    break;
                }
                if (++n == min) least = i;
            }
            if (n < min) goto fail;
            if (i > least && !rx_push(pc, i, least)) return -1;
            continue;
        }
        case RO_LAZY: { /* as few as will do: the stack keeps where the next may be */
            int min = code[pc + 1], max = code[pc + 2], one = code[pc + 3], arg = code[pc + 4], n = 0;
            while (n < min) {
                if (i >= len) goto fail;
                READ(c);
                if (!rx_one(one, arg, c, unicode)) goto fail;
                n++;
            }
            if (n < max && !rx_push(pc, i, -2 - n)) return -1;
            pc += 5;
            continue;
        }
        case RO_LOOK: {
            int negate = code[pc + 1], mark = M.sp;
            M.looks++;
            int r = wide ? rx_run_units(pc + 3, i) : rx_run_bytes(pc + 3, i);
            M.looks--;
            if (M.budget < 0) return -1;
            if (r >= 0 && negate) { /* undo what it did */
                while (M.sp > mark) {
                    M.sp -= 3;
                    if (M.stack[M.sp] < 0) M.regs[~M.stack[M.sp]] = M.stack[M.sp + 1];
                }
                goto fail;
            }
            if (r >= 0) { /* it is not tried again in another way: keep only what undoes it */
                int to = mark;
                for (int k = mark; k < M.sp; k += 3) {
                    if (M.stack[k] >= 0) continue;
                    M.stack[to] = M.stack[k];
                    M.stack[to + 1] = M.stack[k + 1];
                    to += 3;
                }
                M.sp = to;
            } else if (!negate) {
                goto fail;
            }
            pc = code[pc + 2];
            continue;
        }
        case RO_MATCH: return i;
        case RO_BACKREF: {
            int flags = code[pc + 1], count = code[pc + 2], s = -1, e = -1;
            for (int k = 0; k < count && s < 0; k++) {
                s = M.regs[2 * code[pc + 3 + k]];
                e = M.regs[2 * code[pc + 3 + k] + 1];
                if (e < 0) s = -1;
            }
            pc += 3 + count;
            if (s < 0) continue;
            int n = e - s;
            if (flags & 2 ? i - n < 0 : i + n > len) goto fail;
            int at = flags & 2 ? i - n : i;
            for (int k = 0; k < n; k++) {
                unsigned x = UNIT(s + k), y = UNIT(at + k);
                if (x == y) continue;
                if (!(flags & 1)) goto fail;
                if (uni && x >= 0xD800 && x < 0xDC00 && k + 1 < n) {
                    x = 0x10000 + ((x - 0xD800) << 10) + (w[s + k + 1] - 0xDC00u);
                    y = 0x10000 + ((y - 0xD800) << 10) + (w[at + k + 1] - 0xDC00u);
                    k++;
                } else if (uni && x >= 0xDC00 && x < 0xE000 && k) { /* (the first halves were the same) */
                    x = 0x10000 + ((w[s + k - 1] - 0xD800u) << 10) + (x - 0xDC00);
                    y = 0x10000 + ((w[at + k - 1] - 0xD800u) << 10) + (y - 0xDC00);
                }
                if (rx_canon(x, unicode) != rx_canon(y, unicode)) goto fail;
            }
            i = flags & 2 ? i - n : i + n;
            continue;
        }
#define LINE_END(c) ((c) == '\n' || (c) == '\r' || (c) == 0x2028 || (c) == 0x2029)
        case RO_START:
            if (i != 0 && !(code[pc + 1] && LINE_END(UNIT(i - 1)))) goto fail;
            pc += 2;
            continue;
        case RO_END:
            if (i != len && !(code[pc + 1] && LINE_END(UNIT(i)))) goto fail;
            pc += 2;
            continue;
        case RO_WORDB: {
            int f = code[pc + 1], x = i > 0 && rx_word_char(UNIT(i - 1), f & 2), y = i < len && rx_word_char(UNIT(i), f & 2);
            if ((x != y) == (f & 1)) goto fail;
            pc += 2;
            continue;
        }
        }
    fail:
        for (;;) {
            if (M.sp <= base) return -1;
            M.sp -= 3;
            int *s = M.stack + M.sp;
            if (s[0] < 0) {
                M.regs[~s[0]] = s[1];
                continue;
            }
            if (--M.budget < 0) return -1;
            pc = s[0];
            i = s[1];
            if (s[2] >= 0) { /* a run: give one back */
                int least = s[2];
                READ_BACK(c);
                int next = code[pc] == RO_CHAR && code[pc + 1] < 0xD800 ? code[pc + 1] : -1;
                while (i > least && next >= 0 && UNIT(i) != (unsigned)next) READ_BACK(c); /* (go straight to where it can go on) */
                if (i < least) i = least;
                if (i > least) {
                    s[1] = i;
                    M.sp += 3;
                }
            } else if (s[2] <= -2) { /* a lazy run: take one more */
                int n = -2 - s[2];
                if (i >= len) continue;
                READ(c);
                if (!rx_one(code[pc + 3], code[pc + 4], c, unicode)) continue;
                if (n + 1 < code[pc + 2]) {
                    s[1] = i;
                    s[2] = -2 - (n + 1);
                    M.sp += 3;
                }
                pc += 5;
            }
            break;
        }
    }
#undef UNIT
#undef READ
#undef READ_BACK
#undef LINE_END
}

static int rx_run_bytes(int pc, int i) { return rx_run(pc, i, 0); }
static int rx_run_units(int pc, int i) { return rx_run(pc, i, 1); }

/* The last successful match, for the old RegExp.$1 ... $9, lastMatch,
   leftContext, rightContext, input. */
static JsStr *legacy_text; /* (a root for the collector) */
static int legacy_caps[20], legacy_groups;

/* Find a match at or after `start` (sticky: only there). Fills caps, which
   must have room for 2 * (groups + 1): the whole match first. 1 if found. */
static int regex_exec(const Regex *re, JsStr *s, int start, int sticky, int *caps) {
    int small[64], *regs = re->nregs <= 64 ? small : malloc(sizeof(int) * (size_t)re->nregs);
    if (!regs) return 0;
    M.re = re;
    M.len = str_units(s);
    M.w = str_is_ascii(s) ? NULL : str_wide(s);
    M.b = (const unsigned char *)s->s;
    M.regs = regs;
    M.sp = M.looks = 0;
    M.budget = REGEX_STEPS;
    int wide = M.w != NULL, found = 0;
    if (wide && re->unicode && start > 0 && start < M.len && M.w[start] >= 0xDC00 && M.w[start] < 0xE000 && M.w[start - 1] >= 0xD800 && M.w[start - 1] < 0xDC00)
        start--; /* (the middle of a pair) */
    for (int i = start; i <= M.len; i++) {
        if (re->use_first) {
            if (wide) {
                while (i < M.len && !(M.w[i] < 256 ? re->first[M.w[i] >> 3] >> (M.w[i] & 7) & 1 : re->first[32]) && !sticky) i++;
            } else {
                while (i < M.len && !(re->first[M.b[i] >> 3] >> (M.b[i] & 7) & 1) && !sticky) i++;
            }
            if (i >= M.len) break;
        }
        for (int r = 0; r < re->nregs; r++) regs[r] = -1;
        M.sp = 0;
        int end = wide ? rx_run_units(0, i) : rx_run_bytes(0, i);
        if (M.budget < 0) break;
        if (end >= 0) {
            regs[0] = i;
            regs[1] = end;
            found = 1;
            break;
        }
        if (sticky) break;
        if (wide && re->unicode && i + 1 < M.len && M.w[i] >= 0xD800 && M.w[i] < 0xDC00 && M.w[i + 1] >= 0xDC00 && M.w[i + 1] < 0xE000) i++;
    }
    if (found) {
        for (int g = 0; g <= re->groups; g++) {
            int a = regs[2 * g], b = regs[2 * g + 1];
            caps[2 * g] = b < 0 ? -1 : a;
            caps[2 * g + 1] = a < 0 ? -1 : b;
        }
        legacy_text = s;
        legacy_groups = re->groups < 9 ? re->groups : 9;
        for (int i = 0; i < 20; i++) legacy_caps[i] = i < 2 * (legacy_groups + 1) ? caps[i] : -1;
    }
    if (regs != small) free(regs);
    if (M.cap > 3 << 18) { /* (a lot was needed: do not keep it) */
        free(M.stack);
        M.stack = NULL;
        M.cap = 0;
    }
    return found;
}
