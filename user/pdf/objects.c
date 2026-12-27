/* pdf/objects.c - what a PDF file is made of: numbers, names, lists and
   dictionaries, the table that says where each object is, and its repair
   when that table is wrong. Included from pdffile.c. */

enum { O_NULL, O_BOOL, O_NUM, O_NAME, O_STR, O_ARR, O_DICT, O_REF, O_STREAM, O_OP /* (an operator, in a page's program) */ };

typedef struct Obj Obj;
struct Obj {
    unsigned char type;
    int len;            /* bytes of a string or name, items of a list, pairs of a dictionary */
    int id, gen;        /* O_REF: which object; O_STREAM: which one it is */
    union {
        double num;
        const char *s;  /* always ended with a zero, too */
        Obj **items;    /* lists; dictionaries and streams: name, value, name, value... */
    };
    size_t at, size;    /* O_STREAM: its bytes in the file */
};

static Obj NOTHING = {O_NULL, 0, 0, 0, {0}, 0, 0};

/* Memory that is given back all at once. */
typedef struct Block Block;
struct Block { Block *next; size_t used, size; };
typedef struct { Block *first; size_t total; } Arena;

#define ARENA_MAX ((size_t)1 << 30)
static void *take(Arena *a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!a->first || a->first->size - a->first->used < n) {
#ifdef RDX_FUZZ
        size_t size = n; /* (so that every step outside of it is seen) */
#else
        size_t size = n > 60000 ? n : 65536 - 64;
#endif
        if (a->total + size > ARENA_MAX) return NULL;
        Block *b = malloc(sizeof(Block) + 16 + size);
        if (!b) return NULL;
        b->next = a->first;
        b->used = 0;
        b->size = size;
        a->total += size;
        a->first = b;
    }
    void *p = (char *)a->first + ((sizeof(Block) + 15) & ~(size_t)15) + a->first->used;
    a->first->used += n;
    memset(p, 0, n);
    return p;
}
static void arena_free(Arena *a) {
    while (a->first) {
        Block *b = a->first;
        a->first = b->next;
        free(b);
    }
    a->total = 0;
}

typedef struct {
    unsigned char kind;     /* 0: there is none; 1: in the file at `at`; 2: object `gen` of the object stream `at` */
    unsigned char busy;
    int gen;
    size_t at;
    Obj *obj;               /* once it was read */
} Entry;

typedef struct { unsigned char *d; size_t len; int count, first; int *ids; size_t *ats; int id; } Pack; /* an object stream, unpacked */

typedef struct Face Face;
struct Pdf {
    unsigned char *d;
    size_t len;
    Arena keep;
    Entry *table;
    int count;
    Obj *trailer;
    int mended;             /* the table was wrong and made anew */
    int locked, cipher;     /* cipher: 0 none, 1 RC4, 2 AES with 128 bits, 3 with 256 */
    int cipher_strings, cipher_streams, plain_metadata;
    unsigned char key[32];
    int key_len;
    Pack packs[16];         /* those used last */
    int pack_next;
    Obj **pages, **nodes;   /* with what they have from above; as they are in the file */
    int page_count;
    Face *faces;            /* fonts that were read (fonts.c) */
    const Obj *inline_o;    /* a picture from within a page's program, unpacked already */
    const unsigned char *inline_d;
    size_t inline_n;
    volatile int stop;      /* set by another thread: what is being drawn is no longer wanted */
};

#define MAX_OBJECTS 8000000

/* ---------------------------------------------------------------- reading */

typedef struct {
    Pdf *pdf;
    Arena *arena;
    const unsigned char *d;
    size_t at, end;
    int refs;               /* "5 0 R" means another object (not in a page's program) */
    int id, gen;            /* the object that is read, for its strings' cipher; 0: they are plain */
} Lex;

static int is_space(int c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
static int is_mark(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
static int hex_of(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static void skip_space(Lex *l) {
    while (l->at < l->end) {
        int c = l->d[l->at];
        if (c == '%') while (l->at < l->end && l->d[l->at] != '\n' && l->d[l->at] != '\r') l->at++;
        else if (is_space(c)) l->at++;
        else break;
    }
}

static Obj *new_obj(Lex *l, int type) {
    Obj *o = take(l->arena, sizeof(Obj));
    if (!o) return &NOTHING;
    o->type = (unsigned char)type;
    return o;
}

static void decipher(Pdf *p, int id, int gen, int cipher, const unsigned char *in, size_t n, unsigned char *out, size_t *out_n);

/* A whole number at `at`, or -1. */
static long long whole(const unsigned char *d, size_t *at, size_t end) {
    size_t i = *at;
    long long v = 0;
    while (i < end && d[i] >= '0' && d[i] <= '9' && i - *at < 15) v = v * 10 + d[i++] - '0';
    if (i == *at) return -1;
    *at = i;
    return v;
}

static Obj *read_number(Lex *l) {
    double v = 0, unit = 1;
    int minus = 0, point = 0;
    while (l->at < l->end) {
        int c = l->d[l->at];
        if (c == '-') { if (!v && !point) minus = 1; else { while (l->at < l->end && !is_space(l->d[l->at]) && !is_mark(l->d[l->at])) l->at++; break; } }
        else if (c == '.') { if (point) break; point = 1; }
        else if (c >= '0' && c <= '9') {
            if (point) unit /= 10, v += (c - '0') * unit;
            else if (v < 1e30) v = v * 10 + (c - '0');
        } else if (c != '+') break;
        l->at++;
    }
    Obj *o = new_obj(l, O_NUM);
    if (o != &NOTHING) o->num = minus ? -v : v;
    return o;
}

static Obj *read_string(Lex *l) {
    int hex = l->d[l->at] == '<', depth = 1;
    size_t from = ++l->at, n = 0;
    /* At most as long as it is in the file. */
    size_t i = from;
    if (hex) while (i < l->end && l->d[i] != '>') i++;
    else for (; i < l->end; i++) {
        if (l->d[i] == '\\') i++;
        else if (l->d[i] == '(') depth++;
        else if (l->d[i] == ')' && !--depth) break;
    }
    if (i > l->end) i = l->end;
    unsigned char *out = take(l->arena, i - from + 2);
    Obj *o = new_obj(l, O_STR);
    if (!out || o == &NOTHING) {
        l->at = l->end;
        return &NOTHING;
    }
    if (hex) {
        int half = -1;
        for (size_t k = from; k < i; k++) {
            int h = hex_of(l->d[k]);
            if (h < 0) continue;
            if (half < 0) half = h;
            else out[n++] = (unsigned char)(half << 4 | h), half = -1;
        }
        if (half >= 0) out[n++] = (unsigned char)(half << 4);
    } else for (size_t k = from; k < i; k++) {
        int c = l->d[k];
        if (c == '\r') {
            if (k + 1 < i && l->d[k + 1] == '\n') k++;
            c = '\n';
        } else if (c == '\\' && k + 1 < i) {
            c = l->d[++k];
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c == 'b') c = '\b';
            else if (c == 'f') c = '\f';
            else if (c >= '0' && c <= '7') {
                int v = c - '0';
                for (int e = 0; e < 2 && k + 1 < i && l->d[k + 1] >= '0' && l->d[k + 1] <= '7'; e++) v = v * 8 + l->d[++k] - '0';
                c = v & 255;
            } else if (c == '\n' || c == '\r') {
                if (c == '\r' && k + 1 < i && l->d[k + 1] == '\n') k++;
                continue;
            }
        }
        out[n++] = (unsigned char)c;
    }
    l->at = i < l->end ? i + 1 : l->end;
    if (l->id && l->pdf->cipher_strings) decipher(l->pdf, l->id, l->gen, l->pdf->cipher_strings, out, n, out, &n);
    out[n] = 0;
    o->s = (const char *)out;
    o->len = (int)n;
    return o;
}

static Obj *read_name(Lex *l) {
    size_t from = ++l->at;
    while (l->at < l->end && !is_space(l->d[l->at]) && !is_mark(l->d[l->at])) l->at++;
    char *out = take(l->arena, l->at - from + 1);
    Obj *o = new_obj(l, O_NAME);
    if (!out || o == &NOTHING) return &NOTHING;
    int n = 0;
    for (size_t k = from; k < l->at; k++) {
        if (l->d[k] == '#' && k + 2 < l->at + 1 && k + 2 < l->end && hex_of(l->d[k + 1]) >= 0 && hex_of(l->d[k + 2]) >= 0) {
            out[n++] = (char)(hex_of(l->d[k + 1]) << 4 | hex_of(l->d[k + 2]));
            k += 2;
        } else out[n++] = (char)l->d[k];
    }
    o->s = out;
    o->len = n;
    return o;
}

/* The next thing; NULL at the end, or where a list or dictionary closes. */
static Obj *read_obj(Lex *l, int depth) {
    skip_space(l);
    if (l->at >= l->end) return NULL;
    int c = l->d[l->at];
    if (c == '(' || (c == '<' && !(l->at + 1 < l->end && l->d[l->at + 1] == '<'))) return read_string(l);
    if (c == '/') return read_name(l);
    if (c == '[' || c == '<') {
        Obj **items = NULL;
        int n = 0, room = 0, is_dict = c == '<';
        l->at += is_dict ? 2 : 1;
        for (;;) {
            Obj *o = depth > 60 ? NULL : read_obj(l, depth + 1);
            if (!o) {
                skip_space(l);
                if (l->at >= l->end) break;
                int e = l->d[l->at];
                if (is_dict && e == '>') { l->at += l->at + 1 < l->end && l->d[l->at + 1] == '>' ? 2 : 1; break; }
                if (!is_dict && e == ']') { l->at++; break; }
                if (is_dict && e != ']' && e != ')' && e != '}' && e != '{') break;
                l->at++; /* (does not belong here) */
                if (depth > 60) break;
                continue;
            }
            if (o->type == O_OP) { /* (the end was forgotten) */
                if (!strcmp(o->s, "endobj") || !strcmp(o->s, "stream")) { l->at -= (size_t)o->len; break; }
                continue;
            }
            if (n == room) {
                int more = room ? room * 2 : 8;
                Obj **bigger = take(l->arena, sizeof(Obj *) * (size_t)more);
                if (!bigger) break;
                if (n) memcpy(bigger, items, sizeof(Obj *) * (size_t)n);
                items = bigger;
                room = more;
            }
            if (is_dict && !(n & 1) && o->type != O_NAME) continue; /* (a value without a name) */
            items[n++] = o;
        }
        Obj *o = new_obj(l, is_dict ? O_DICT : O_ARR);
        if (o == &NOTHING) return o;
        o->items = items;
        o->len = is_dict ? n / 2 : n;
        return o;
    }
    if (c == ']' || c == '>' || c == ')' || c == '}' || c == '{') return NULL;
    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
        if (l->refs && c >= '0' && c <= '9') {
            size_t at = l->at;
            long long id = whole(l->d, &at, l->end), gen;
            if (at < l->end && is_space(l->d[at])) {
                while (at < l->end && is_space(l->d[at])) at++;
                gen = whole(l->d, &at, l->end);
                if (gen >= 0 && at < l->end && is_space(l->d[at])) {
                    while (at < l->end && is_space(l->d[at])) at++;
                    if (at < l->end && l->d[at] == 'R' && (at + 1 >= l->end || is_space(l->d[at + 1]) || is_mark(l->d[at + 1]))) {
                        Obj *o = new_obj(l, O_REF);
                        l->at = at + 1;
                        if (o == &NOTHING) return o;
                        o->id = id > MAX_OBJECTS ? 0 : (int)id;
                        o->gen = gen > 65535 ? 0 : (int)gen;
                        return o;
                    }
                }
            }
        }
        size_t before = l->at;
        Obj *o = read_number(l);
        if (l->at == before) l->at++;
        return o;
    }
    size_t from = l->at;
    while (l->at < l->end && !is_space(l->d[l->at]) && !is_mark(l->d[l->at])) l->at++;
    size_t n = l->at - from;
    const char *w = (const char *)l->d + from;
    if (n == 4 && !memcmp(w, "null", 4)) return &NOTHING;
    int yes = n == 4 && !memcmp(w, "true", 4), no = n == 5 && !memcmp(w, "false", 5);
    Obj *o = new_obj(l, yes || no ? O_BOOL : O_OP);
    if (o == &NOTHING) return o;
    if (yes || no) {
        o->num = yes;
        return o;
    }
    char *s = take(l->arena, n + 1);
    if (!s) return &NOTHING;
    memcpy(s, w, n);
    o->s = s;
    o->len = (int)n;
    return o;
}

/* ---------------------------------------------------------------- looking things up */

static Obj *load(Pdf *p, int id);

static Obj *follow(Pdf *p, Obj *o) {
    for (int i = 0; o && o->type == O_REF; i++) {
        if (i > 20) return &NOTHING;
        o = load(p, o->id);
    }
    return o ? o : &NOTHING;
}
static Obj *raw_get(const Obj *dict, const char *name) { /* (a reference stays one) */
    if (dict->type != O_DICT && dict->type != O_STREAM) return &NOTHING;
    for (int i = 0; i < dict->len; i++)
        if (!strcmp(dict->items[i * 2]->s, name)) return dict->items[i * 2 + 1];
    return &NOTHING;
}
static Obj *get(Pdf *p, const Obj *dict, const char *name) { return follow(p, raw_get(dict, name)); }
static Obj *get2(Pdf *p, const Obj *dict, const char *name, const char *brief) { /* (inline pictures shorten their names) */
    Obj *o = get(p, dict, name);
    return o->type ? o : get(p, dict, brief);
}
static Obj *item(Pdf *p, const Obj *list, int i) { return list->type == O_ARR && i >= 0 && i < list->len ? follow(p, list->items[i]) : &NOTHING; }
static double number(const Obj *o, double otherwise) { return o->type == O_NUM ? o->num : otherwise; }
static int integer(const Obj *o, int otherwise) {
    if (o->type != O_NUM) return otherwise;
    return o->num > 2e9 ? 2000000000 : o->num < -2e9 ? -2000000000 : (int)o->num;
}
static double num_at(Pdf *p, const Obj *list, int i, double otherwise) { return number(item(p, list, i), otherwise); }
static double num_of(Pdf *p, const Obj *dict, const char *name, double otherwise) { return number(get(p, dict, name), otherwise); }
static int int_of(Pdf *p, const Obj *dict, const char *name, int otherwise) { return integer(get(p, dict, name), otherwise); }
static int is_name(const Obj *o, const char *name) { return o->type == O_NAME && !strcmp(o->s, name); }
static int is_true(const Obj *o) { return o->type == O_BOOL && o->num != 0; }
static int is_dict(const Obj *o) { return o->type == O_DICT || o->type == O_STREAM; }

/* ---------------------------------------------------------------- objects from the file */

static int begins(const Pdf *p, size_t at, const char *word) {
    size_t n = strlen(word);
    return at <= p->len && p->len - at >= n && !memcmp(p->d + at, word, n);
}

static size_t find_word(const Pdf *p, size_t from, const char *word) { /* p->len: not there */
    size_t n = strlen(word);
    while (from + n <= p->len) {
        const unsigned char *q = memchr(p->d + from, word[0], p->len - n + 1 - from);
        if (!q) break;
        if (!memcmp(q, word, n)) return (size_t)(q - p->d);
        from = (size_t)(q - p->d) + 1;
    }
    return p->len;
}

/* The object at a place in the file: "12 0 obj ...". NULL if there is another
   or none. */
static Obj *read_at(Pdf *p, size_t at, int wanted, int plain) {
    Lex l = {p, &p->keep, p->d, at, p->len, 1, 0, 0};
    skip_space(&l);
    long long id = whole(l.d, &l.at, l.end);
    skip_space(&l);
    long long gen = whole(l.d, &l.at, l.end);
    skip_space(&l);
    if (id < 0 || gen < 0 || (wanted >= 0 && id != wanted) || !begins(p, l.at, "obj")) return NULL;
    l.at += 3;
    l.id = plain ? 0 : (int)id;
    l.gen = (int)gen;
    Obj *o = read_obj(&l, 0);
    if (!o || o->type == O_OP) return &NOTHING;
    if (o->type != O_DICT) return o;
    skip_space(&l);
    if (!begins(p, l.at, "stream")) return o;
    size_t from = l.at + 6;
    if (from < p->len && p->d[from] == '\r') from++;
    if (from < p->len && p->d[from] == '\n') from++;
    /* As long as it says, if it ends there; else to where it does. */
    Obj *length = raw_get(o, "Length");
    if (length->type == O_REF && length->id == (int)id) length = &NOTHING;
    double said = number(follow(p, length), -1);
    size_t size = 0;
    int right = 0;
    if (said >= 0 && said <= (double)(p->len - from)) {
        size = (size_t)said;
        size_t e = from + size;
        while (e < p->len && is_space(p->d[e]) && e < from + size + 4) e++;
        right = begins(p, e, "endstream") || begins(p, e, "endobj");
    }
    if (!right) {
        size_t e = find_word(p, from, "endstream");
        if (e >= p->len) e = find_word(p, from, "endobj");
        size = e - from;
        if (size && p->d[from + size - 1] == '\n') size--;
        if (size && p->d[from + size - 1] == '\r') size--;
    }
    o->type = O_STREAM;
    o->at = from;
    o->size = size;
    o->id = (int)id;
    o->gen = (int)gen;
    return o;
}

static unsigned char *stream_data(Pdf *p, const Obj *o, size_t *len, const Obj **picture, const Obj **picture_how);

/* An object stream: many small objects, packed together. */
static Pack *pack_of(Pdf *p, int id) {
    for (int i = 0; i < 16; i++)
        if (p->packs[i].d && p->packs[i].id == id) return &p->packs[i];
    Obj *o = load(p, id);
    if (o->type != O_STREAM) return NULL;
    Pack k = {0};
    k.id = id;
    k.count = int_of(p, o, "N", 0);
    k.first = int_of(p, o, "First", 0);
    if (k.count <= 0 || k.count > 1000000 || k.first < 0) return NULL;
    k.d = stream_data(p, o, &k.len, NULL, NULL);
    k.ids = calloc((size_t)k.count, sizeof(int));
    k.ats = calloc((size_t)k.count, sizeof(size_t));
    if (!k.d || !k.ids || !k.ats || (size_t)k.first > k.len) {
        free(k.d), free(k.ids), free(k.ats);
        return NULL;
    }
    Lex l = {p, &p->keep, k.d, 0, (size_t)k.first, 0, 0, 0};
    for (int i = 0; i < k.count; i++) {
        skip_space(&l);
        long long n = whole(l.d, &l.at, l.end);
        skip_space(&l);
        long long at = whole(l.d, &l.at, l.end);
        if (n < 0 || at < 0) {
            k.count = i;
            break;
        }
        k.ids[i] = n > MAX_OBJECTS ? 0 : (int)n;
        k.ats[i] = (size_t)k.first + (size_t)at;
    }
    Pack *slot = &p->packs[p->pack_next];
    p->pack_next = (p->pack_next + 1) % 16;
    free(slot->d), free(slot->ids), free(slot->ats);
    *slot = k;
    return slot;
}

static Obj *load(Pdf *p, int id) {
    if (id <= 0 || id >= p->count) return &NOTHING;
    Entry *e = &p->table[id];
    if (e->obj) return e->obj;
    if (!e->kind || e->busy) return &NOTHING;
    e->busy = 1;
    Obj *o = NULL;
    if (e->kind == 1) o = read_at(p, e->at, id, 0);
    else {
        Pack *k = e->at < (size_t)p->count && p->table[e->at].kind == 1 ? pack_of(p, (int)e->at) : NULL;
        int i = e->gen;
        if (k && !(i < k->count && k->ids[i] == id)) for (i = 0; i < k->count && k->ids[i] != id; i++) {}
        if (k && i < k->count) {
            Lex l = {p, &p->keep, k->d, k->ats[i], k->len, 1, 0, 0};
            o = l.at < l.end ? read_obj(&l, 0) : NULL;
            if (o && o->type == O_OP) o = NULL;
        }
    }
    e = &p->table[id];
    e->busy = 0;
    return e->obj = o ? o : &NOTHING;
}

/* ---------------------------------------------------------------- the table */

static int table_room(Pdf *p, long long n) {
    if (n > MAX_OBJECTS) return 0;
    if (n <= p->count) return 1;
    long long room = n + n / 4 + 64;
    Entry *t = realloc(p->table, sizeof(Entry) * (size_t)room);
    if (!t) return 0;
    memset(t + p->count, 0, sizeof(Entry) * (size_t)(room - p->count));
    p->table = t;
    p->count = (int)room;
    return 1;
}

static void trailer_add(Pdf *p, Obj *dict) { /* (the newest one is read first; older ones add what it lacks) */
    if (!is_dict(dict)) return;
    if (!p->trailer) {
        p->trailer = dict;
        return;
    }
    static const char *const WANTED[] = {"Root", "Info", "Encrypt", "ID"};
    for (int i = 0; i < 4; i++) {
        if (raw_get(p->trailer, WANTED[i])->type) continue;
        Obj *v = raw_get(dict, WANTED[i]);
        if (!v->type) continue;
        Obj *n = take(&p->keep, sizeof(Obj)), *name = take(&p->keep, sizeof(Obj)), **items = take(&p->keep, sizeof(Obj *) * (size_t)(p->trailer->len * 2 + 2));
        if (!n || !name || !items) return;
        if (p->trailer->len) memcpy(items, p->trailer->items, sizeof(Obj *) * (size_t)p->trailer->len * 2);
        name->type = O_NAME;
        name->s = WANTED[i];
        items[p->trailer->len * 2] = name;
        items[p->trailer->len * 2 + 1] = v;
        n->type = O_DICT;
        n->len = p->trailer->len + 1;
        n->items = items;
        p->trailer = n;
    }
}

/* A table as a stream: rows of numbers, some bytes each. */
static int table_stream(Pdf *p, Obj *o) {
    size_t n;
    int w[3], size = int_of(p, o, "Size", 0);
    Obj *widths = get(p, o, "W"), *index = get(p, o, "Index");
    for (int i = 0; i < 3; i++) {
        w[i] = integer(item(p, widths, i), 0);
        if (w[i] < 0 || w[i] > 8) return 0;
    }
    int row = w[0] + w[1] + w[2];
    if (!row) return 0;
    unsigned char *d = stream_data(p, o, &n, NULL, NULL);
    if (!d) return 0;
    size_t at = 0;
    int pieces = index->type == O_ARR ? index->len / 2 : 1;
    for (int k = 0; k < pieces; k++) {
        long long first = index->type == O_ARR ? integer(item(p, index, k * 2), 0) : 0, count = index->type == O_ARR ? integer(item(p, index, k * 2 + 1), 0) : size;
        for (long long i = 0; i < count && at + (size_t)row <= n && first >= 0; i++) {
            unsigned long long v[3] = {1, 0, 0};
            for (int f = 0; f < 3; f++) {
                if (w[f]) v[f] = 0;
                for (int b = 0; b < w[f]; b++) v[f] = v[f] << 8 | d[at++];
            }
            if (!table_room(p, first + i + 1)) break;
            Entry *e = &p->table[first + i];
            if (e->kind || e->gen < 0) continue; /* (a newer table said it) */
            if (v[0] == 1 && v[1] < p->len) e->kind = 1, e->at = (size_t)v[1], e->gen = (int)(v[2] & 0xFFFF);
            else if (v[0] == 2 && v[1] < MAX_OBJECTS) e->kind = 2, e->at = (size_t)v[1], e->gen = (int)(v[2] & 0xFFFFFF);
            else if (v[0] == 0) e->gen = -1;
        }
    }
    free(d);
    return 1;
}

/* One table and those before it. 0 if anything about it is wrong. */
static int read_tables(Pdf *p, long long at) {
    long long seen[200];
    int n = 0;
    while (at >= 0) {
        for (int i = 0; i < n; i++)
            if (seen[i] == at) return 1;
        if (n >= 200 || (size_t)at >= p->len) return 0;
        seen[n++] = at;
        Lex l = {p, &p->keep, p->d, (size_t)at, p->len, 1, 0, 0};
        skip_space(&l);
        Obj *dict;
        if (begins(p, l.at, "xref")) {
            l.at += 4;
            for (;;) {
                skip_space(&l);
                long long first = whole(l.d, &l.at, l.end);
                if (first < 0) break;
                skip_space(&l);
                long long count = whole(l.d, &l.at, l.end);
                if (count < 0) return 0;
                for (long long i = 0; i < count; i++) {
                    skip_space(&l);
                    long long where = whole(l.d, &l.at, l.end);
                    skip_space(&l);
                    long long gen = whole(l.d, &l.at, l.end);
                    skip_space(&l);
                    if (where < 0 || gen < 0 || l.at >= l.end) return 0;
                    int c = l.d[l.at++];
                    if ((c != 'n' && c != 'f') || !table_room(p, first + i + 1)) return 0;
                    Entry *e = &p->table[first + i];
                    if (e->kind || e->gen < 0) continue;
                    if (c == 'n' && where > 0 && (size_t)where < p->len) e->kind = 1, e->at = (size_t)where, e->gen = (int)(gen & 0xFFFF);
                    else e->gen = -1;
                }
            }
            if (!begins(p, l.at, "trailer")) return 0;
            l.at += 7;
            dict = read_obj(&l, 0);
            if (!dict || dict->type != O_DICT) return 0;
            trailer_add(p, dict);
            Obj *also = raw_get(dict, "XRefStm");
            if (also->type == O_NUM && also->num > 0 && also->num < (double)p->len) {
                Obj *o = read_at(p, (size_t)also->num, -1, 1);
                if (o && o->type == O_STREAM) table_stream(p, o);
            }
        } else {
            dict = read_at(p, l.at, -1, 1);
            if (!dict || dict->type != O_STREAM || !table_stream(p, dict)) return 0;
            trailer_add(p, dict);
        }
        Obj *before = raw_get(dict, "Prev");
        at = before->type == O_NUM && before->num >= 0 && before->num < 1e15 ? (long long)before->num : -1;
    }
    return 1;
}

/* Without a table that can be used: go through the file and see what is where. */
static void find_objects(Pdf *p) {
    for (int i = 0; i < p->count; i++) memset(&p->table[i], 0, sizeof(Entry));
    for (int i = 0; i < 16; i++) free(p->packs[i].d), free(p->packs[i].ids), free(p->packs[i].ats);
    memset(p->packs, 0, sizeof(p->packs));
    p->trailer = NULL;
    p->mended = 1;
    Obj *last = NULL;
    for (size_t at = 0; at < p->len;) {
        int c = p->d[at];
        int fresh = at == 0 || is_space(p->d[at - 1]) || is_mark(p->d[at - 1]) || (at > 5 && !memcmp(p->d + at - 6, "endobj", 6));
        if (fresh && c >= '0' && c <= '9') {
            size_t q = at;
            long long id = whole(p->d, &q, p->len);
            size_t after = q;
            while (q < p->len && is_space(p->d[q])) q++;
            long long gen = q > after ? whole(p->d, &q, p->len) : -1;
            size_t then = q;
            while (q < p->len && is_space(p->d[q])) q++;
            if (id > 0 && gen >= 0 && q > then && begins(p, q, "obj") && table_room(p, id + 1)) {
                Entry *e = &p->table[id];
                e->kind = 1;
                e->at = at;
                e->gen = (int)(gen & 0xFFFF);
                at = q + 3;
                continue;
            }
            at = after;
            continue;
        }
        if (fresh && c == 't' && begins(p, at, "trailer")) {
            Lex l = {p, &p->keep, p->d, at + 7, p->len, 1, 0, 0};
            Obj *o = read_obj(&l, 0);
            if (o && o->type == O_DICT && raw_get(o, "Root")->type) last = o;
        }
        at++;
    }
    if (last) trailer_add(p, last);
    /* What is packed, and what the streams with tables say. */
    int known = p->count;
    for (int id = 1; id < known; id++) {
        if (p->table[id].kind != 1) continue;
        Obj *o = read_at(p, p->table[id].at, id, 1);
        if (!o) {
            p->table[id].kind = 0;
            continue;
        }
        if (!is_dict(o)) continue;
        Obj *type = raw_get(o, "Type");
        if (is_name(type, "XRef")) trailer_add(p, o);
        else if (is_name(type, "Catalog") && !last) {
            Obj *t = take(&p->keep, sizeof(Obj)), *r = take(&p->keep, sizeof(Obj)), *name = take(&p->keep, sizeof(Obj)), **items = take(&p->keep, sizeof(Obj *) * 2);
            if (!t || !r || !name || !items) return;
            r->type = O_REF, r->id = id;
            name->type = O_NAME, name->s = "Root";
            items[0] = name, items[1] = r;
            t->type = O_DICT, t->len = 1, t->items = items;
            trailer_add(p, t);
        }
    }
}

/* (after the cipher is known: they are locked like everything else) */
static void find_packed(Pdf *p) {
    int known = p->count;
    for (int id = 1; id < known; id++) {
        if (p->table[id].kind != 1) continue;
        Obj *o = load(p, id);
        if (o->type != O_STREAM || !is_name(raw_get(o, "Type"), "ObjStm")) continue;
        Pack *k = pack_of(p, id);
        for (int i = 0; k && i < k->count; i++) {
            if (k->ids[i] <= 0 || !table_room(p, k->ids[i] + 1)) continue;
            Entry *e = &p->table[k->ids[i]];
            if (e->kind == 1) continue;
            e->kind = 2;
            e->at = (size_t)id;
            e->gen = i;
            e->obj = NULL;
        }
    }
}

/* ---------------------------------------------------------------- pages */

static const char *const INHERITED[] = {"Resources", "MediaBox", "CropBox", "Rotate"};

static void add_pages(Pdf *p, Obj *node, Obj *from[4], int depth, int *room) {
    if (depth > 60 || !is_dict(node) || node->gen == -77) return;
    Obj *mine[4];
    for (int i = 0; i < 4; i++) {
        Obj *o = raw_get(node, INHERITED[i]);
        mine[i] = o->type ? o : from[i];
    }
    Obj *kids = get(p, node, "Kids");
    if (kids->type == O_ARR && !is_name(get(p, node, "Type"), "Page")) {
        int was = node->gen;
        node->gen = -77; /* (a tree that goes round in circles) */
        for (int i = 0; i < kids->len && p->page_count < 200000; i++) add_pages(p, item(p, kids, i), mine, depth + 1, room);
        node->gen = was;
        return;
    }
    if (p->page_count == *room) {
        int more = *room ? *room * 2 : 64;
        Obj **bigger = realloc(p->pages, sizeof(Obj *) * (size_t)more);
        if (!bigger) return;
        p->pages = bigger;
        bigger = realloc(p->nodes, sizeof(Obj *) * (size_t)more);
        if (!bigger) return;
        p->nodes = bigger;
        *room = more;
    }
    /* The page with all that it has from above. */
    Obj *page = take(&p->keep, sizeof(Obj)), **items = take(&p->keep, sizeof(Obj *) * (size_t)(node->len + 4) * 2);
    if (!page || !items) return;
    int n = node->len;
    if (n) memcpy(items, node->items, sizeof(Obj *) * (size_t)n * 2);
    for (int i = 0; i < 4; i++) {
        if (!mine[i] || raw_get(node, INHERITED[i])->type) continue;
        Obj *name = take(&p->keep, sizeof(Obj));
        if (!name) return;
        name->type = O_NAME;
        name->s = INHERITED[i];
        items[n * 2] = name;
        items[n++ * 2 + 1] = mine[i];
    }
    page->type = O_DICT;
    page->len = n;
    page->items = items;
    p->nodes[p->page_count] = node;
    p->pages[p->page_count++] = page;
}

static void find_pages(Pdf *p) {
    Obj *none[4] = {NULL, NULL, NULL, NULL};
    int room = 0;
    free(p->pages);
    p->pages = NULL;
    p->page_count = 0;
    add_pages(p, get(p, get(p, p->trailer ? p->trailer : &NOTHING, "Root"), "Pages"), none, 0, &room);
    if (p->page_count && !(p->page_count == 1 && !get(p, p->pages[0], "MediaBox")->type && !get(p, p->pages[0], "Contents")->type)) return;
    p->page_count = 0;
    if (!p->mended) return;
    for (int i = 1; i < p->count; i++) { /* (the tree is lost: the pages by their numbers) */
        Obj *o = load(p, i);
        if (o->type == O_DICT && is_name(get(p, o, "Type"), "Page")) add_pages(p, o, none, 0, &room);
    }
}
