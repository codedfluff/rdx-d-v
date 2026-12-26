/* pattern.c - regular expressions, as grep, sed and awk use them.

   A pattern becomes a small program. It is run by following all the ways it
   could go at once, one character at a time, so that no pattern and no text
   can make it take for ever. The text is UTF-8: a character is one step,
   however many bytes it has. Only with \1 in the pattern that does not
   work, and the ways are tried one after the other. */
#include "pattern.h"

enum { CHAR, ANY, SET, SPLIT, JUMP, SAVE, BEGIN, END, WORD_BEGIN, WORD_END, WORD_EDGE, NO_EDGE, SAME, MARK, MOVED, DONE };

typedef struct {
    int op, x, y;             /* SPLIT: x is the way to prefer */
} Step;

/* Which characters fit. Those below 128 are worked out beforehand. */
typedef struct {
    unsigned char bits[16];
    int (*ranges)[2], count;  /* the others: from, to */
    int not, letters, capitals, smalls, any_case;
} Set;

/* A byte that is not part of a UTF-8 character: this and the byte. */
#define RAW_BYTE 0x110000

struct pattern {
    Step *steps;
    int count, room;
    Set *sets;
    int set_count;
    int groups, marks, any_case, uses_same;
    unsigned char first[32];  /* bytes a match can begin with */
    int first_known;
    /* for running */
    int *seen, stamp;
    struct Ways *ways[2];
};

enum { N_EMPTY, N_CHAR, N_ANY, N_SET, N_JOIN, N_EITHER, N_REPEAT, N_GROUP, N_AT, N_SAME };

typedef struct Node {
    int kind, value, low, high;
    struct Node *a, *b;
} Node;

typedef struct {
    const char *s;
    int extended, depth, node_count, node_room;
    const char *error;
    pattern *p;
    Node **nodes;
} Reader;

static int alpha_or_digit(int c) { return c == '_' || (c < RAW_BYTE && utf8_letter((unsigned)c)); }
static void set_bit(unsigned char *set, int c) { set[c >> 3] |= (unsigned char)(1 << (c & 7)); }
static int has_bit(const unsigned char *set, int c) { return set[c >> 3] >> (c & 7) & 1; }

static void set_add(Set *set, int from, int to) {
    for (int c = from; c <= to && c < 128; c++) set_bit(set->bits, c);
    if (to < 128) return;
    set->ranges = realloc(set->ranges, (size_t)(set->count + 1) * sizeof(set->ranges[0]));
    set->ranges[set->count][0] = from;
    set->ranges[set->count++][1] = to;
}

static int in_ranges(const Set *set, int c) {
    for (int i = 0; i < set->count; i++)
        if (c >= set->ranges[i][0] && c <= set->ranges[i][1]) return 1;
    return 0;
}

static int set_has(const Set *set, int c) {
    if (c < 128) return has_bit(set->bits, c);
    if (c >= RAW_BYTE) return set->not;
    int low = (int)utf8_lower((unsigned)c), up = (int)utf8_upper((unsigned)c);
    int in = in_ranges(set, c) || (set->any_case && (in_ranges(set, low) || in_ranges(set, up) || (low < 128 && has_bit(set->bits, low) != set->not))) ||
             (set->letters && utf8_letter((unsigned)c)) || (set->capitals && (low != c || (set->any_case && up != c))) || (set->smalls && (up != c || (set->any_case && low != c)));
    return in != set->not;
}

/* The character at a place of the text, and its bytes. */
static inline int code_at(const char *s, size_t len, size_t at, int *size) {
    unsigned code = (unsigned char)s[at];
    *size = 1;
    if (code < 0x80) return (int)code;
    *size = utf8_get(s + at, (i64)(len - at), &code);
    return *size == 1 ? RAW_BYTE | (unsigned char)s[at] : (int)code;
}

/* ... and before it. */
static int code_before(const char *s, size_t len, size_t at) {
    int size;
    size_t from = at - 1;
    while (from > 0 && at - from < 4 && ((unsigned char)s[from] & 0xC0) == 0x80) from--;
    int c = code_at(s, len, from, &size);
    return from + (size_t)size == at ? c : RAW_BYTE | (unsigned char)s[at - 1];
}

/* The next character of the pattern. */
static int take(const char **s) {
    int size, c = code_at(*s, strlen(*s) < 4 ? strlen(*s) : 4, 0, &size);
    *s += size;
    return c;
}

static Node *node(Reader *r, int kind, int value, Node *a, Node *b) {
    if (r->node_count == r->node_room) {
        r->node_room = r->node_room ? 2 * r->node_room : 64;
        r->nodes = realloc(r->nodes, (size_t)r->node_room * sizeof(Node *));
    }
    Node *n = calloc(1, sizeof(Node));
    *n = (Node){kind, value, 0, 0, a, b};
    return r->nodes[r->node_count++] = n;
}

static int new_set(pattern *p) {
    p->sets = realloc(p->sets, (size_t)(p->set_count + 1) * sizeof(Set));
    memset(&p->sets[p->set_count], 0, sizeof(Set));
    p->sets[p->set_count].any_case = p->any_case;
    return p->set_count++;
}

static int in_class(const char *name, size_t n, int c) {
    static const char *const NAMES[] = {"alpha", "digit", "alnum", "upper", "lower", "space", "blank", "punct", "print", "graph", "cntrl", "xdigit"};
    int letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'), number = c >= '0' && c <= '9';
    int is[] = {letter, number, letter || number, c >= 'A' && c <= 'Z', c >= 'a' && c <= 'z', c == ' ' || (c >= 9 && c <= 13), c == ' ' || c == 9,
                c > 32 && c < 127 && !letter && !number, c >= 32 && c < 127, c > 32 && c < 127, c < 32 || c == 127, number || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')};
    for (int i = 0; i < 12; i++)
        if (strlen(NAMES[i]) == n && !memcmp(NAMES[i], name, n)) return is[i];
    return -1;
}

static int read_set(Reader *r) { /* (after the [) */
    int index = new_set(r->p), not = 0;
    Set *set = &r->p->sets[index];
    if (*r->s == '^') not = 1, r->s++;
    for (int first = 1; *r->s && (first || *r->s != ']'); first = 0) {
        if (r->s[0] == '[' && r->s[1] == ':') {
            const char *name = r->s + 2, *end = strstr(name, ":]");
            if (end) {
                for (int c = 0; c < 128; c++) {
                    int in = in_class(name, (size_t)(end - name), c);
                    if (in < 0) r->error = "no such [:class:]";
                    if (in > 0) set_add(set, c, c);
                }
                if (!strncmp(name, "alpha", 5) || !strncmp(name, "alnum", 5)) set->letters = 1;
                if (!strncmp(name, "upper", 5)) set->capitals = 1;
                if (!strncmp(name, "lower", 5)) set->smalls = 1;
                if (!strncmp(name, "print", 5) || !strncmp(name, "graph", 5)) set_add(set, 0xA1, 0x10FFFF);
                r->s = end + 2;
                continue;
            }
        }
        int from = take(&r->s);
        if (from == '\\' && r->extended == 2 && *r->s) { /* (awk: \ also counts in here) */
            from = take(&r->s);
            if (from == 'n') from = '\n';
            if (from == 't') from = '\t';
        } else if (from == '\\' && (*r->s == 'n' || *r->s == 't')) from = *r->s++ == 'n' ? '\n' : '\t';
        int to = from;
        if (r->s[0] == '-' && r->s[1] && r->s[1] != ']') {
            r->s++;
            to = take(&r->s);
        }
        if (from <= to) set_add(set, from, to);
    }
    if (*r->s == ']') r->s++;
    else r->error = "a [ without its ]";
    if (r->p->any_case)
        for (int c = 'a'; c <= 'z'; c++)
            if (has_bit(set->bits, c) || has_bit(set->bits, c - 32)) set_add(set, c, c), set_add(set, c - 32, c - 32);
    set->not = not;
    if (not)
        for (int i = 0; i < 16; i++) set->bits[i] = (unsigned char)~set->bits[i];
    return index;
}

static Node *read_either(Reader *r);

/* Is this operator here (with a \ in front in basic patterns)? */
static int at_operator(Reader *r, char c) {
    if (r->extended) return *r->s == c;
    return r->s[0] == '\\' && r->s[1] == c;
}
static void skip_operator(Reader *r) { r->s += r->extended ? 1 : 2; }

static Node *read_one(Reader *r, int at_begin) {
    if (at_operator(r, '(')) {
        skip_operator(r);
        int number = ++r->p->groups;
        if (++r->depth > 500) r->error = "too many ( inside each other";
        Node *inside = read_either(r);
        r->depth--;
        if (at_operator(r, ')')) skip_operator(r);
        else if (!r->error) r->error = "a ( without its )";
        return node(r, N_GROUP, number, inside, NULL);
    }
    int c = take(&r->s);
    if (c == '.') return node(r, N_ANY, 0, NULL, NULL);
    if (c == '[') return node(r, N_SET, read_set(r), NULL, NULL);
    if (c == '^' && (r->extended || at_begin)) return node(r, N_AT, BEGIN, NULL, NULL);
    if (c == '$' && (r->extended || !*r->s || at_operator(r, ')') || at_operator(r, '|'))) return node(r, N_AT, END, NULL, NULL);
    if (c == '\\') {
        if (!*r->s) {
            r->error = "a \\ at the end";
            return node(r, N_EMPTY, 0, NULL, NULL);
        }
        c = take(&r->s);
        if (c == '<') return node(r, N_AT, WORD_BEGIN, NULL, NULL);
        if (c == '>') return node(r, N_AT, WORD_END, NULL, NULL);
        if (c == 'b' && r->extended != 2) return node(r, N_AT, WORD_EDGE, NULL, NULL);
        if (c == 'B') return node(r, N_AT, NO_EDGE, NULL, NULL);
        if (c >= '1' && c <= '9' && r->extended != 2) {
            r->p->uses_same = 1;
            if (c - '0' > r->p->groups) r->error = "\\1 before its group";
            return node(r, N_SAME, c - '0', NULL, NULL);
        }
        if (c == 'w' || c == 'W' || c == 's' || c == 'S') {
            int index = new_set(r->p);
            Set *set = &r->p->sets[index];
            for (int k = 0; k < 128; k++) {
                int in = c == 'w' || c == 'W' ? alpha_or_digit(k) : k == ' ' || (k >= 9 && k <= 13);
                if (in == (c == 'w' || c == 's')) set_add(set, k, k);
            }
            set->letters = c == 'w' || c == 'W';
            set->not = c == 'W' || c == 'S';
            return node(r, N_SET, index, NULL, NULL);
        }
        if (c == 'n') c = '\n';
        else if (c == 't') c = '\t';
        else if (c == 'r') c = '\r';
        else if (c == 'f') c = '\f';
    }
    if (r->p->any_case && c < RAW_BYTE) {
        int low = (int)utf8_lower((unsigned)c), up = (int)utf8_upper((unsigned)c);
        if (low != up) {
            int index = new_set(r->p);
            set_add(&r->p->sets[index], low, low);
            set_add(&r->p->sets[index], up, up);
            return node(r, N_SET, index, NULL, NULL);
        }
    }
    return node(r, N_CHAR, c, NULL, NULL);
}

/* {2}, {2,} or {2,5}: is that what stands here? */
static int read_counts(Reader *r, int *low, int *high) {
    const char *s = r->s + (r->extended ? 1 : 2);
    if (*s < '0' || *s > '9') return 0;
    for (*low = 0; *s >= '0' && *s <= '9'; s++) *low = *low > 1000 ? *low : *low * 10 + (*s - '0'); /* (over 500 is refused below) */
    *high = *low;
    if (*s == ',') {
        s++;
        *high = -1;
        if (*s >= '0' && *s <= '9')
            for (*high = 0; *s >= '0' && *s <= '9'; s++) *high = *high > 1000 ? *high : *high * 10 + (*s - '0');
    }
    if (!r->extended && *s++ != '\\') return 0;
    if (*s != '}') return 0;
    r->s = s + 1;
    if (*low > 500 || *high > 500 || (*high >= 0 && *high < *low)) r->error = "these numbers in { } do not work";
    return 1;
}

static Node *read_join(Reader *r) {
    Node *all = NULL;
    while (*r->s && !r->error && !at_operator(r, '|') && !(at_operator(r, ')') && (r->depth || !r->extended))) {
        int star_is_plain = !all || (all->kind == N_AT && all->value == BEGIN && !r->extended);
        Node *one;
        if (*r->s == '*' && star_is_plain) {
            r->s++;
            one = node(r, N_CHAR, '*', NULL, NULL);
        } else one = read_one(r, !all);
        for (;;) {
            int low, high;
            if (*r->s == '*') r->s++, low = 0, high = -1;
            else if (at_operator(r, '+')) skip_operator(r), low = 1, high = -1;
            else if (at_operator(r, '?')) skip_operator(r), low = 0, high = 1;
            else if (at_operator(r, '{') && read_counts(r, &low, &high)) ;
            else break;
            one = node(r, N_REPEAT, 0, one, NULL);
            one->low = low;
            one->high = high;
        }
        all = all ? node(r, N_JOIN, 0, all, one) : one;
    }
    if (!r->depth && at_operator(r, ')') && !r->extended) r->error = "a ) without its (";
    return all ? all : node(r, N_EMPTY, 0, NULL, NULL);
}

static Node *read_either(Reader *r) {
    Node *all = read_join(r);
    while (at_operator(r, '|') && !r->error) {
        skip_operator(r);
        all = node(r, N_EITHER, 0, all, read_join(r));
    }
    return all;
}

static int emit(pattern *p, int op, int x, int y) {
    if (p->count == p->room) {
        p->room = p->room ? 2 * p->room : 64;
        p->steps = realloc(p->steps, (size_t)p->room * sizeof(Step));
    }
    p->steps[p->count] = (Step){op, x, y};
    return p->count++;
}

static void write_node(pattern *p, Node *n) {
    if (p->count > 60000) return;
    int a, b;
    switch (n->kind) {
    case N_CHAR: emit(p, CHAR, n->value, 0); break;
    case N_ANY: emit(p, ANY, 0, 0); break;
    case N_SET: emit(p, SET, n->value, 0); break;
    case N_AT: emit(p, n->value, 0, 0); break;
    case N_SAME: emit(p, SAME, n->value, 0); break;
    case N_JOIN:
        write_node(p, n->a);
        write_node(p, n->b);
        break;
    case N_GROUP:
        if (n->value < PATTERN_GROUPS) emit(p, SAVE, 2 * n->value, 0);
        write_node(p, n->a);
        if (n->value < PATTERN_GROUPS) emit(p, SAVE, 2 * n->value + 1, 0);
        break;
    case N_EITHER:
        a = emit(p, SPLIT, 0, 0);
        p->steps[a].x = p->count;
        write_node(p, n->a);
        b = emit(p, JUMP, 0, 0);
        p->steps[a].y = p->count;
        write_node(p, n->b);
        p->steps[b].x = p->count;
        break;
    case N_REPEAT:
        for (int i = 0; i < n->low; i++) write_node(p, n->a);
        if (n->high < 0) {
            int mark = p->marks++;
            a = emit(p, SPLIT, 0, 0);
            p->steps[a].x = p->count;
            emit(p, MARK, mark, 0);
            write_node(p, n->a);
            emit(p, MOVED, mark, 0); /* (a round that took nothing ends it) */
            emit(p, JUMP, a, 0);
            p->steps[a].y = p->count;
        } else {
            int first = -1; /* the splits are chained, to point them all at the end */
            for (int i = n->low; i < n->high; i++) {
                a = emit(p, SPLIT, 0, first);
                p->steps[a].x = p->count;
                first = a;
                write_node(p, n->a);
            }
            while (first >= 0) {
                a = p->steps[first].y;
                p->steps[first].y = p->count;
                first = a;
            }
        }
        break;
    }
}

/* What a match can begin with; 0 if it can be empty or begins with a \1. */
static int find_first(pattern *p, int at, unsigned char *seen) {
    for (;;) {
        if (seen[at]) return 1;
        seen[at] = 1;
        Step s = p->steps[at];
        switch (s.op) {
        case CHAR: {
            char bytes[4] = {(char)s.x};
            if (s.x < RAW_BYTE) utf8_put(bytes, (unsigned)s.x);
            set_bit(p->first, (unsigned char)bytes[0]);
            return 1;
        }
        case ANY: memset(p->first, 255, sizeof(p->first)); return 1;
        case SET:
            for (int i = 0; i < 16; i++) p->first[i] |= p->sets[s.x].bits[i], p->first[16 + i] = 255;
            return 1;
        case DONE: case SAME: return 0;
        case JUMP: at = s.x; break;
        case SPLIT:
            if (!find_first(p, s.x, seen)) return 0;
            at = s.y;
            break;
        default: at++;
        }
    }
}

typedef struct Ways {
    int count;
    int *at;
    i64 *saved;
} Ways;

void pattern_free(pattern *p) {
    if (!p) return;
    for (int i = 0; i < 2; i++)
        if (p->ways[i]) {
            free(p->ways[i]->at);
            free(p->ways[i]->saved);
            free(p->ways[i]);
        }
    free(p->steps);
    for (int i = 0; i < p->set_count; i++) free(p->sets[i].ranges);
    free(p->sets);
    free(p->seen);
    free(p);
}

#define SAVED (2 * PATTERN_GROUPS)

pattern *pattern_new(const char *text, int flags, const char **error) {
    pattern *p = calloc(1, sizeof(pattern));
    p->any_case = (flags & PATTERN_ANY_CASE) != 0;
    Reader r = {text, flags & PATTERN_AWK ? 2 : flags & PATTERN_EXTENDED, 0, 0, 0, NULL, p, NULL};
    Node *all = read_either(&r);
    if (!r.error && *r.s) r.error = "a ) without its (";
    if (!r.error) {
        emit(p, SAVE, 0, 0);
        write_node(p, all);
        emit(p, SAVE, 1, 0);
        emit(p, DONE, 0, 0);
        if (p->count > 60000) r.error = "it is too large";
    }
    for (int i = 0; i < r.node_count; i++) free(r.nodes[i]);
    free(r.nodes);
    if (r.error) {
        if (error) *error = r.error;
        pattern_free(p);
        return NULL;
    }
    unsigned char *seen = calloc(1, (size_t)p->count);
    p->first_known = find_first(p, 0, seen);
    free(seen);
    p->seen = calloc((size_t)p->count, sizeof(int));
    for (int i = 0; i < 2; i++) {
        p->ways[i] = calloc(1, sizeof(Ways));
        p->ways[i]->at = malloc((size_t)p->count * sizeof(int));
        p->ways[i]->saved = malloc((size_t)p->count * SAVED * sizeof(i64));
    }
    return p;
}

/* Do ^, $, \<... fit here? */
static int fits_at(int op, const char *s, size_t len, size_t at) {
    int size;
    if (op == BEGIN) return at == 0;
    if (op == END) return at == len;
    int before = at > 0 && alpha_or_digit(code_before(s, len, at)), after = at < len && alpha_or_digit(code_at(s, len, at, &size));
    switch (op) {
    case WORD_BEGIN: return !before && after;
    case WORD_END: return before && !after;
    case WORD_EDGE: return before != after;
    default: return before == after;
    }
}

static void add_way(pattern *p, Ways *w, int at, i64 *saved, const char *s, size_t len, size_t pos) {
    for (;;) {
        if (p->seen[at] == p->stamp) return;
        p->seen[at] = p->stamp;
        Step step = p->steps[at];
        switch (step.op) {
        case JUMP: at = step.x; continue;
        case MARK: case MOVED: at++; continue;
        case SPLIT:
            add_way(p, w, step.x, saved, s, len, pos);
            at = step.y;
            continue;
        case SAVE: {
            i64 old = saved[step.x];
            saved[step.x] = (i64)pos;
            add_way(p, w, at + 1, saved, s, len, pos);
            saved[step.x] = old;
            return;
        }
        case CHAR: case ANY: case SET: case DONE:
            w->at[w->count] = at;
            memcpy(w->saved + w->count++ * SAVED, saved, SAVED * sizeof(i64));
            return;
        default:
            if (!fits_at(step.op, s, len, pos)) return;
            at++;
        }
    }
}

static int run_all_ways(pattern *p, const char *s, size_t len, size_t from, i64 *best) {
    Ways *now = p->ways[0], *next = p->ways[1];
    i64 saved[SAVED];
    memset(saved, 255, sizeof(saved));
    int found = 0;
    now->count = 0;
    p->stamp++;
    add_way(p, now, 0, saved, s, len, from);
    int size = 1;
    for (size_t pos = from; now->count; pos += (size_t)size) {
        int c = pos < len ? code_at(s, len, pos, &size) : -1;
        next->count = 0;
        p->stamp++;
        for (int i = 0; i < now->count; i++) {
            Step step = p->steps[now->at[i]];
            i64 *its = now->saved + i * SAVED;
            if (step.op == DONE) {
                if (!found || its[1] > best[1]) memcpy(best, its, sizeof(saved));
                found = 1;
                continue;
            }
            if (pos >= len) continue;
            if (step.op == ANY || (step.op == CHAR ? c == step.x : set_has(&p->sets[step.x], c))) add_way(p, next, now->at[i] + 1, its, s, len, pos + (size_t)size);
        }
        Ways *t = now;
        now = next;
        next = t;
    }
    return found;
}

/* One way after the other, for patterns with \1. */
typedef struct {
    int at, slot;             /* slot >= 0: not a way to try, but a value to put back */
    i64 pos;
} Later;

static int run_each_way(pattern *p, const char *s, size_t len, size_t from, i64 *best, i64 *left) {
    size_t room = 256, n = 0;
    Later *stack = malloc(room * sizeof(Later));
    i64 *saved = malloc((size_t)(SAVED + p->marks) * sizeof(i64));
    for (int i = 0; i < SAVED + p->marks; i++) saved[i] = -1;
    int found = 0, at = 0;
    size_t pos = from;
    for (; *left > 0; --*left) {
        if (n + 4 > room) stack = realloc(stack, (room *= 2) * sizeof(Later));
        Step step = p->steps[at];
        int ok = 1;
        switch (step.op) {
        case CHAR: case ANY: case SET: {
            int size = 1, c = pos < len ? code_at(s, len, pos, &size) : -1;
            ok = c >= 0 && (step.op == ANY || (step.op == CHAR ? c == step.x : set_has(&p->sets[step.x], c)));
            pos += (size_t)size, at++;
            break;
        }
        case JUMP: at = step.x; break;
        case SPLIT:
            stack[n++] = (Later){step.y, -1, (i64)pos};
            at = step.x;
            break;
        case SAVE: case MARK: {
            int slot = step.op == SAVE ? step.x : SAVED + step.x;
            stack[n++] = (Later){0, slot, saved[slot]};
            saved[slot] = (i64)pos;
            at++;
            break;
        }
        case MOVED: ok = saved[SAVED + step.x] != (i64)pos; at++; break;
        case SAME: {
            i64 a = saved[2 * step.x], b = saved[2 * step.x + 1];
            ok = a >= 0 && b >= a && pos + (size_t)(b - a) <= len && !memcmp(s + a, s + pos, (size_t)(b - a));
            if (ok) pos += (size_t)(b - a);
            at++;
            break;
        }
        case DONE:
            if (!found || saved[1] > best[1]) memcpy(best, saved, SAVED * sizeof(i64));
            found = 1;
            ok = 0;
            break;
        default: ok = fits_at(step.op, s, len, pos); at++;
        }
        if (ok) continue;
        while (n && stack[n - 1].slot >= 0) n--, saved[stack[n].slot] = stack[n].pos;
        if (!n) break;
        n--;
        at = stack[n].at;
        pos = (size_t)stack[n].pos;
    }
    free(stack);
    free(saved);
    return found;
}

int pattern_find(pattern *p, const char *s, size_t len, size_t from, pattern_span spans[PATTERN_GROUPS]) {
    i64 best[SAVED], left = 3000000 + 64 * (i64)(len - from); /* steps, for all places to begin at together */
    int size = 1;
    if (from > 0 && from < len && ((unsigned char)s[from] & 0xC0) == 0x80) { /* (not from inside a character) */
        size_t a = from - 1;
        while (a > 0 && from - a < 3 && ((unsigned char)s[a] & 0xC0) == 0x80) a--;
        code_at(s, len, a, &size);
        if (a + (size_t)size > from) from = a + (size_t)size;
    }
    for (; from <= len; from += (size_t)size) {
        size = 1;
        if (p->first_known) {
            for (; from < len && !has_bit(p->first, (unsigned char)s[from]); from += (size_t)size) code_at(s, len, from, &size);
            size = 1;
            if (from >= len) return 0;
        }
        if (p->uses_same ? run_each_way(p, s, len, from, best, &left) : run_all_ways(p, s, len, from, best)) {
            for (int i = 0; spans && i < PATTERN_GROUPS; i++) {
                spans[i] = (pattern_span){best[2 * i], best[2 * i + 1]};
                if (spans[i].from < 0 || spans[i].to < 0) spans[i] = (pattern_span){-1, -1};
            }
            return 1;
        }
        if (from < len) code_at(s, len, from, &size);
        if (left <= 0 || p->steps[1].op == BEGIN) return 0; /* (it can only fit at the start) */
    }
    return 0;
}
