/* pdf/fonts.c - letters: the fonts a file brings along (TrueType, CFF, the
   older Type 1, and Type 3 whose letters are small drawings), the ones it
   only names (Liberation and DejaVu stand in for those), and which letter a
   byte means. Included from pdffile.c, after web/font.c. */

/* ---------------------------------------------------------------- names of letters */

static const char *names_of[5][256]; /* standard, Mac, Windows, Symbol; the last one is not used */
static const char *cff_names[CFF_STRINGS];

static void split_words(const char *text, const char **out, int max) {
    char *copy = strdup(text), *rest = NULL;
    int n = 0;
    for (char *w = copy ? strtok_r(copy, " ", &rest) : NULL; w && n < max; w = strtok_r(NULL, " ", &rest)) out[n++] = w;
    while (n < max) out[n++] = ".notdef";
}

static void names_prepare(void) {
    if (names_of[0][0]) return;
    split_words(ENC_MAC, names_of[1], 256);
    split_words(ENC_WIN, names_of[2], 256);
    split_words(ENC_SYMBOL, names_of[3], 256);
    split_words(CFF_NAMES, cff_names, CFF_STRINGS);
    split_words(ENC_STANDARD, names_of[0], 256);
}

static unsigned letter_named(const char *name) {
    int lo = 0, hi = (int)(sizeof(LETTER_NAMES) / sizeof(LETTER_NAMES[0])) - 1;
    char base[40];
    size_t n = 0;
    while (name[n] && name[n] != '.' && n < 39) base[n] = name[n], n++; /* ("a.sc", "one.oldstyle") */
    base[n] = 0;
    if (!n) return 0;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strcmp(base, LETTER_NAMES[m].name);
        if (!c) return LETTER_NAMES[m].letter;
        if (c < 0) hi = m - 1;
        else lo = m + 1;
    }
    size_t from = base[0] == 'u' && base[1] == 'n' && base[2] == 'i' ? 3 : base[0] == 'u' ? 1 : 0;
    if (from && n - from >= 4 && n - from <= 6) {
        unsigned v = 0;
        for (size_t i = from; i < n && i < from + (from == 3 ? 4 : 6); i++) {
            int h = hex_of(base[i]);
            if (h < 0) return 0;
            v = v << 4 | (unsigned)h;
        }
        return v;
    }
    if (base[0] == 'a' && n >= 2 && n <= 4 && base[1] >= '0' && base[1] <= '9') return 0; /* (ZapfDingbats has a1, a2...) */
    return 0;
}

/* ---------------------------------------------------------------- what codes mean (CMaps) */

typedef struct { unsigned lo, hi, to; int text; } Range; /* text: `to` is where a UTF-8 text begins */
typedef struct {
    struct { unsigned lo, hi; int bytes; } space[64];
    int spaces;
    Range *r;
    int n, room;
    char *text;
    int text_n, text_room;
    int two;                /* two bytes, the code is the number */
    int unicode;            /* codes are letters (UCS-2) */
} CMap;

static void cmap_add(CMap *m, unsigned lo, unsigned hi, unsigned to, int text) {
    if (m->n == m->room) {
        int more = m->room ? m->room * 2 : 64;
        Range *r = more > 4000000 ? NULL : realloc(m->r, sizeof(Range) * (size_t)more);
        if (!r) return;
        m->r = r;
        m->room = more;
    }
    m->r[m->n++] = (Range){lo, hi, to, text};
}

static unsigned code_of(const Obj *o) {
    unsigned v = 0;
    if (o->type == O_NUM) return (unsigned)o->num;
    if (o->type == O_STR) for (int i = 0; i < o->len && i < 4; i++) v = v << 8 | (unsigned char)o->s[i];
    return v;
}

static unsigned utf16_at(const Obj *o, int *i) {
    unsigned c = (unsigned)(unsigned char)o->s[*i] << 8 | (unsigned char)o->s[*i + 1];
    *i += 2;
    if (c >= 0xD800 && c < 0xDC00 && *i + 1 < o->len) {
        c = 0x10000 + ((c & 0x3FF) << 10 | ((unsigned)(unsigned char)o->s[*i] << 8 | (unsigned char)o->s[*i + 1]) % 0x400);
        *i += 2;
    }
    return c;
}

/* The letters of a string in a ToUnicode table: one, or a text. */
static unsigned cmap_letters(CMap *m, const Obj *o, int *text) {
    int i = 0;
    *text = 0;
    if (o->type == O_NUM) return (unsigned)o->num;
    if (o->type != O_STR || !o->len) return 0;
    if (o->len == 1) return (unsigned char)o->s[0];
    unsigned first = utf16_at(o, &i);
    if (i + 1 >= o->len) return first;
    if (m->text_n + o->len * 3 + 8 > m->text_room) {
        int more = (m->text_room + o->len * 3) * 2 + 256;
        char *t = realloc(m->text, (size_t)more);
        if (!t) return first;
        m->text = t;
        m->text_room = more;
    }
    unsigned at = (unsigned)m->text_n;
    for (;;) {
        m->text_n += utf8_put(m->text + m->text_n, first);
        if (i + 1 >= o->len || i > 60) break;
        first = utf16_at(o, &i);
    }
    m->text[m->text_n++] = 0;
    *text = 1;
    return at;
}

static int by_code(const void *a, const void *b) {
    const Range *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo;
}

static CMap *cmap_read(Pdf *p, Obj *o, int letters) {
    CMap *m = calloc(1, sizeof(CMap));
    if (!m) return NULL;
    if (o->type == O_NAME) {
        size_t n = strlen(o->s);
        m->two = 1;
        m->unicode = strstr(o->s, "UCS2") || strstr(o->s, "UTF16");
        (void)n;
        return m;
    }
    size_t n;
    unsigned char *d = stream_data(p, o, &n, NULL, NULL);
    if (!d) {
        free(m);
        return NULL;
    }
    Arena a = {0};
    Lex l = {p, &a, d, 0, n, 0, 0, 0};
    Obj *last[4] = {&NOTHING, &NOTHING, &NOTHING, &NOTHING};
    int have = 0, mode = 0; /* 1: codespace, 2: cidrange, 3: cidchar, 4: bfrange, 5: bfchar */
    for (;;) {
        size_t was = l.at;
        Obj *t = read_obj(&l, 0);
        if (!t) {
            skip_space(&l);
            if (l.at >= l.end) break;
            if (l.at <= was || is_mark(l.d[l.at])) l.at++;
            continue;
        }
        if (t->type == O_OP) {
            if (!strcmp(t->s, "begincodespacerange")) mode = 1;
            else if (!strcmp(t->s, "begincidrange")) mode = 2;
            else if (!strcmp(t->s, "begincidchar")) mode = 3;
            else if (!strcmp(t->s, "beginbfrange")) mode = 4;
            else if (!strcmp(t->s, "beginbfchar")) mode = 5;
            else if (!strncmp(t->s, "end", 3)) mode = 0;
            else if (!strcmp(t->s, "usecmap") && last[0]->type == O_NAME) m->two = 1;
            have = 0;
            continue;
        }
        if (!mode) {
            last[0] = t;
            continue;
        }
        last[have++] = t;
        if (have < (mode == 1 || mode == 3 || mode == 5 ? 2 : 3)) continue;
        have = 0;
        unsigned lo = code_of(last[0]), hi = code_of(last[1]);
        if (mode == 1) {
            if (m->spaces < 64 && last[0]->len >= 1 && last[0]->len <= 4 && last[0]->type == O_STR) m->space[m->spaces].lo = lo, m->space[m->spaces].hi = hi, m->space[m->spaces++].bytes = last[0]->len;
        } else if (mode == 2) cmap_add(m, lo, hi, code_of(last[2]), 0);
        else if (mode == 3) cmap_add(m, lo, lo, code_of(last[1]), 0);
        else {
            Obj *to = last[mode == 4 ? 2 : 1];
            int text;
            if (mode == 5) hi = lo;
            if (to->type == O_ARR) {
                for (int i = 0; i < to->len && lo + (unsigned)i <= hi; i++) {
                    unsigned v = cmap_letters(m, to->items[i], &text);
                    cmap_add(m, lo + (unsigned)i, lo + (unsigned)i, v, text);
                }
            } else {
                unsigned v = cmap_letters(m, to, &text);
                cmap_add(m, lo, text ? lo : hi, v, text);
            }
        }
    }
    arena_free(&a);
    free(d);
    (void)letters;
    qsort(m->r, (size_t)m->n, sizeof(Range), by_code);
    return m;
}

static const Range *cmap_find(const CMap *m, unsigned code) {
    int lo = 0, hi = m->n;
    while (lo < hi) { /* the last that begins at or before it */
        int mid = (lo + hi) / 2;
        if (m->r[mid].lo <= code) lo = mid + 1;
        else hi = mid;
    }
    for (int i = lo - 1; i >= 0 && i > lo - 8; i--)
        if (code <= m->r[i].hi) return &m->r[i];
    return NULL;
}

static void cmap_free(CMap *m) {
    if (m) free(m->r), free(m->text), free(m);
}

/* ---------------------------------------------------------------- Type 1 */

typedef struct { const unsigned char *d; int n; const char *name; } T1Glyph;
typedef struct {
    unsigned char *open;    /* the part that was enciphered */
    T1Glyph *glyphs, *subrs;
    int count, subr_count, skip;
    const char *names[256]; /* its own encoding */
    float m[6];
    Arena arena;
} Type1;

static void t1_decipher(unsigned char *d, size_t n, unsigned key) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = d[i];
        d[i] = (unsigned char)(c ^ key >> 8);
        key = ((c + key) * 52845 + 22719) & 0xFFFF;
    }
}

static size_t t1_word(const unsigned char *d, size_t at, size_t n, char *out, int max) { /* the next word; returns the place after it */
    int k = 0;
    while (at < n && is_space(d[at])) at++;
    if (at < n && (d[at] == '/' || is_mark(d[at]))) out[k++] = (char)d[at++];
    if (!k || out[0] == '/') while (at < n && !is_space(d[at]) && !is_mark(d[at])) {
        if (k < max - 1) out[k++] = (char)d[at];
        at++;
    }
    out[k] = 0;
    return at;
}

static size_t find_in(const unsigned char *d, size_t n, size_t from, const char *w) {
    size_t k = strlen(w);
    for (size_t i = from; i + k <= n; i++) {
        const unsigned char *q = memchr(d + i, w[0], n - k + 1 - i);
        if (!q) break;
        i = (size_t)(q - d);
        if (!memcmp(q, w, k)) return i;
    }
    return n;
}

static void t1_free(Type1 *t) {
    if (!t) return;
    free(t->open), free(t->glyphs), free(t->subrs);
    arena_free(&t->arena);
    free(t);
}

static Type1 *t1_read(unsigned char *d, size_t n) {
    /* (some are wrapped into pieces with six bytes in front) */
    if (n > 6 && d[0] == 0x80) {
        size_t out = 0;
        for (size_t at = 0; at + 6 <= n && d[at] == 0x80 && d[at + 1] < 3;) {
            size_t k = d[at + 2] | (size_t)d[at + 3] << 8 | (size_t)d[at + 4] << 16 | (size_t)d[at + 5] << 24;
            at += 6;
            if (k > n - at) k = n - at;
            memmove(d + out, d + at, k);
            out += k, at += k;
        }
        n = out;
    }
    size_t e = find_in(d, n, 0, "eexec");
    if (e >= n) return NULL;
    Type1 *t = calloc(1, sizeof(Type1));
    if (!t) return NULL;
    t->skip = 4;
    static const float USUAL[6] = {0.001f, 0, 0, 0.001f, 0, 0};
    memcpy(t->m, USUAL, sizeof(USUAL));
    char w[64];
    size_t at = find_in(d, e, 0, "/FontMatrix");
    if (at < e) {
        Lex l = {NULL, &t->arena, d, at + 11, e, 0, 0, 0};
        Obj *o = read_obj(&l, 0);
        if (o && o->type == O_ARR && o->len >= 6) for (int i = 0; i < 6; i++) t->m[i] = (float)number(o->items[i], USUAL[i]);
        if (t->m[0] == 0) memcpy(t->m, USUAL, sizeof(USUAL));
    }
    at = find_in(d, e, 0, "/Encoding");
    if (at < e) {
        at = t1_word(d, at + 9, e, w, sizeof(w));
        if (!strcmp(w, "StandardEncoding")) memcpy(t->names, names_of[0], sizeof(t->names));
        else while (at < e) {
            at = t1_word(d, at, e, w, sizeof(w));
            if (!strcmp(w, "def") || !strcmp(w, "readonly")) break;
            if (strcmp(w, "dup")) continue;
            at = t1_word(d, at, e, w, sizeof(w));
            int code = strncmp(w, "8#", 2) ? atoi(w) : (w[2] - '0') * 64 + (w[3] - '0') * 8 + (w[4] - '0');
            at = t1_word(d, at, e, w, sizeof(w));
            char *name = w[0] == '/' ? take(&t->arena, strlen(w)) : NULL;
            if (name && code >= 0 && code < 256) strcpy(name, w + 1), t->names[code] = name;
        }
    }
    /* The rest is enciphered, as bytes or as their hex numbers. */
    at = e + 5;
    while (at < n && (d[at] == ' ' || d[at] == '\t' || d[at] == '\r' || d[at] == '\n')) at++;
    int hex = 1;
    for (size_t i = at; i < at + 4 && i < n; i++) hex &= hex_of(d[i]) >= 0;
    t->open = malloc(n - at + 1);
    if (!t->open) goto bad;
    size_t len = 0;
    if (hex) {
        int half = -1;
        for (size_t i = at; i < n; i++) {
            int h = hex_of(d[i]);
            if (h < 0) continue;
            if (half < 0) half = h;
            else t->open[len++] = (unsigned char)(half << 4 | h), half = -1;
        }
    } else memcpy(t->open, d + at, len = n - at);
    t1_decipher(t->open, len, 55665);
    const unsigned char *o = t->open;
    at = find_in(o, len, 0, "/lenIV");
    if (at < len) t1_word(o, at + 6, len, w, sizeof(w)), t->skip = atoi(w);
    if (t->skip < 0) t->skip = 0;
    size_t chars = find_in(o, len, 0, "/CharStrings"), subrs = find_in(o, len, 0, "/Subrs");
    if (subrs < len) {
        at = t1_word(o, subrs + 6, len, w, sizeof(w));
        t->subr_count = atoi(w);
        if (t->subr_count < 0 || t->subr_count > 65536) t->subr_count = 0;
        t->subrs = calloc((size_t)t->subr_count + 1, sizeof(T1Glyph));
        if (!t->subrs) goto bad;
        size_t stop = chars > subrs ? chars : len;
        while (at < stop) { /* dup 5 23 RD (23 bytes) NP */
            at = t1_word(o, at, stop, w, sizeof(w));
            if (!w[0]) break;
            if (strcmp(w, "dup")) {
                if (!strcmp(w, "ND") || !strcmp(w, "|-") || !strcmp(w, "def")) break;
                continue;
            }
            at = t1_word(o, at, stop, w, sizeof(w));
            int i = atoi(w);
            at = t1_word(o, at, stop, w, sizeof(w));
            int k = atoi(w);
            at = t1_word(o, at, stop, w, sizeof(w)) + 1;
            if (k < 0 || at > stop || (size_t)k > stop - at) break;
            if (i >= 0 && i < t->subr_count) t->subrs[i] = (T1Glyph){o + at, k, NULL};
            at += (size_t)k;
        }
    }
    if (chars >= len) goto bad;
    at = t1_word(o, chars + 12, len, w, sizeof(w));
    int room = 0;
    while (at < len) { /* /name 45 RD (45 bytes) ND */
        at = t1_word(o, at, len, w, sizeof(w));
        if (!w[0] || !strcmp(w, "end")) break;
        if (w[0] != '/') continue;
        char *name = take(&t->arena, strlen(w));
        if (!name) break;
        strcpy(name, w + 1);
        at = t1_word(o, at, len, w, sizeof(w));
        int k = atoi(w);
        at = t1_word(o, at, len, w, sizeof(w)) + 1;
        if (k < 0 || at > len || (size_t)k > len - at) break;
        if (t->count == room) {
            T1Glyph *g = realloc(t->glyphs, sizeof(T1Glyph) * (size_t)(room = room ? room * 2 : 128));
            if (!g) break;
            t->glyphs = g;
        }
        t->glyphs[t->count++] = (T1Glyph){o + at, k, name};
        at += (size_t)k;
    }
    if (t->count) return t;
bad:
    t1_free(t);
    return NULL;
}

static int t1_find(const Type1 *t, const char *name) {
    for (int i = 0; i < t->count; i++) if (!strcmp(t->glyphs[i].name, name)) return i;
    return -1;
}

typedef struct {
    const Type1 *t;
    CffRun pen;             /* (its way of drawing lines and curves; web/cff.c) */
    float ps[32], flex[14], width, side;
    int ps_n, flexing, flex_n, steps, done;
} T1Run;

static void t1_glyph(T1Run *r, int g, float dx, float dy);

static void t1_run(T1Run *r, const T1Glyph *code, int depth) {
    unsigned key = 4330;
    CffRun *c = &r->pen;
    float *s = c->s;
    int skip = r->t->skip;
#define NEXT (i < code->n ? (plain = (unsigned char)(code->d[i] ^ key >> 8), key = ((code->d[i] + key) * 52845 + 22719) & 0xFFFF, i++, plain) : 0)
    unsigned char plain = 0;
    int i = 0;
    while (skip-- > 0) (void)NEXT;
    while (i < code->n && !r->done) {
        if (++r->steps > 40000) {
            r->done = 1;
            return;
        }
        int b = NEXT;
        if (b >= 32) {
            float v;
            if (b <= 246) v = (float)(b - 139);
            else if (b <= 250) v = (float)((b - 247) * 256 + 108), v += NEXT;
            else if (b <= 254) v = (float)(-(b - 251) * 256 - 108), v -= NEXT;
            else {
                unsigned u = NEXT;
                u = u << 8 | NEXT, u = u << 8 | NEXT, u = u << 8 | NEXT;
                v = (float)(int)u;
            }
            if (c->n < 48) s[c->n++] = v;
            continue;
        }
        int n = c->n;
        for (int k = n; k < 8; k++) s[k] = 0; /* (what is missing counts as nothing) */
        switch (b) {
        case 13: /* where it begins and how wide it is */
            r->side = s[0], r->width = s[1];
            c->x += s[0];
            cff_to(c, 0, 0);
            break;
        case 9: cff_close(c); break;
        case 5: cff_line(c, s[0], s[1]); break;
        case 6: cff_line(c, s[0], 0); break;
        case 7: cff_line(c, 0, s[0]); break;
        case 8: cff_curve(c, s[0], s[1], s[2], s[3], s[4], s[5]); break;
        case 30: cff_curve(c, 0, s[0], s[1], s[2], s[3], 0); break;
        case 31: cff_curve(c, s[0], 0, s[1], s[2], 0, s[3]); break;
        case 21: case 22: case 4: {
            float dx = b == 4 ? 0 : s[0], dy = b == 21 ? s[1] : b == 4 ? s[0] : 0;
            if (r->flexing) {
                if (r->flex_n < 14) r->flex[r->flex_n++] = dx, r->flex[r->flex_n++] = dy;
            } else cff_move(c, dx, dy);
            break;
        }
        case 10: {
            if (!n || depth > 9) break;
            int k = (int)s[--c->n];
            if (k >= 0 && k < r->t->subr_count && r->t->subrs[k].d) t1_run(r, &r->t->subrs[k], depth + 1);
            continue;
        }
        case 11: return;
        case 14:
            cff_close(c);
            r->done = 1;
            break;
        case 12:
            b = NEXT;
            if (b == 7) r->side = s[0], r->width = s[2], c->x += s[0], c->y += s[1], cff_to(c, 0, 0);
            else if (b == 12) { /* division */
                if (n >= 2) s[n - 2] = s[n - 1] != 0 ? s[n - 2] / s[n - 1] : 0, c->n--;
                continue;
            } else if (b == 6) { /* two letters on top of each other */
                int code1 = (int)s[3] & 255, code2 = (int)s[4] & 255;
                float dx = r->side - s[0] + s[1], dy = s[2];
                c->n = 0;
                if (depth < 5) {
                    int one = t1_find(r->t, names_of[0][code1]), two = t1_find(r->t, names_of[0][code2]);
                    float width = r->width;
                    if (one >= 0) t1_glyph(r, one, 0, 0);
                    if (two >= 0) t1_glyph(r, two, dx, dy);
                    r->width = width;
                }
                r->done = 1;
            } else if (b == 16) { /* the few standard subroutines */
                if (n < 2) break;
                int which = (int)s[n - 1], count = (int)s[n - 2];
                if (count < 0 || count > n - 2) count = n - 2;
                c->n = n - 2 - count;
                r->ps_n = 0;
                if (which == 1) r->flexing = 1, r->flex_n = 0;
                else if (which == 0 && r->flexing) {
                    float *f = r->flex;
                    r->flexing = 0;
                    if (r->flex_n == 14) {
                        cff_curve(c, f[0] + f[2], f[1] + f[3], f[4], f[5], f[6], f[7]);
                        cff_curve(c, f[8], f[9], f[10], f[11], f[12], f[13]);
                    }
                    r->ps[r->ps_n++] = c->y, r->ps[r->ps_n++] = c->x;
                } else if (which == 3) r->ps[r->ps_n++] = 3;
                else if (which != 2) for (int k = 0; k < count && k < 30; k++) r->ps[r->ps_n++] = s[n - 3 - k];
                continue;
            } else if (b == 17) {
                float v = r->ps_n > 0 ? r->ps[--r->ps_n] : 0;
                if (c->n < 48) s[c->n++] = v;
                continue;
            }
            break;
        }
        c->n = 0;
    }
#undef NEXT
}

static void t1_glyph(T1Run *r, int g, float dx, float dy) {
    CffRun *c = &r->pen;
    c->x = dx, c->y = dy;
    c->n = 0, c->started = 0;
    r->done = r->flexing = r->ps_n = 0;
    if (g >= 0 && g < r->t->count) t1_run(r, &r->t->glyphs[g], 0);
    cff_close(c);
}

/* A letter's outline as lines (font_line), and how wide it is. */
static float t1_outline(const Type1 *t, int g, const float m[6]) {
    static T1Run r;
    memset(&r, 0, sizeof(r));
    r.t = t;
    r.pen.m = m;
    t1_glyph(&r, g, 0, 0);
    return r.width;
}

/* ---------------------------------------------------------------- faces */

enum { F_NOTHING, F_OUTLINES /* TrueType or CFF, by glyph */, F_TYPE1, F_DRAWN /* Type 3 */, F_STAND_IN };

struct Face {
    Face *next;
    const Obj *dict;
    int kind, composite, down;  /* down: written from top to bottom */
    unsigned char *data;
    Font f;                     /* F_OUTLINES */
    Type1 *t1;
    float unit;                 /* one of the font's units, of its size */
    float widths[256], usual;   /* of 1000 */
    struct { int cid; float w; } *cid_widths;
    int cid_width_count;
    unsigned glyph[256];
    unsigned letters[256];
    CMap *codes, *unicode;
    unsigned short *cid_glyph;  /* CIDs' glyphs */
    int cid_glyphs;
    unsigned short *by_cid;     /* (from a CFF font with CIDs of its own) */
    int by_cids;
    int face, bold, italic;     /* F_STAND_IN */
    int symbols;                /* 1 Symbol, 2 ZapfDingbats */
    float m[6];                 /* F_DRAWN */
    Obj *procs[256], *resources;
    char base[64];
};

/* The place of a character in one of a TrueType font's tables. */
static unsigned sub_glyph(const Font *f, unsigned at, unsigned code) {
    if (!at) return 0;
    int format = (int)ft_u16(f, at);
    if (format == 0) return code < 256 ? ft_u8(f, at + 6 + code) : 0;
    if (format == 6) {
        unsigned first = ft_u16(f, at + 6), count = ft_u16(f, at + 8);
        return code >= first && code - first < count ? ft_u16(f, at + 10 + (code - first) * 2) : 0;
    }
    if (format != 4 && format != 12) return 0;
    Font g = *f;
    g.cmap = at;
    g.cmap_format = format;
    return ft_glyph_index(&g, code);
}

typedef struct { unsigned unicode, symbol, mac; } SubTables;

/* Open a font file whatever of it is missing. */
static int outlines_open(Font *f, SubTables *t) {
    memset(t, 0, sizeof(*t));
    if (f->len < 12) return 0;
    unsigned start = ft_u32(f, 0) == 0x74746366 ? ft_u32(f, 12) : 0, tables = ft_u16(f, start + 4), head = 0, hhea = 0, maxp = 0, cmap = 0;
    for (unsigned i = 0; i < tables && i < 100; i++) {
        unsigned rec = start + 12 + i * 16, tag = ft_u32(f, rec), off = ft_u32(f, rec + 8);
        if (off >= f->len) continue;
        if (tag == 0x68656164) head = off;
        else if (tag == 0x68686561) hhea = off;
        else if (tag == 0x6D617870) maxp = off;
        else if (tag == 0x636D6170) cmap = off;
        else if (tag == 0x6C6F6361) f->loca = off;
        else if (tag == 0x676C7966) f->glyf = off;
        else if (tag == 0x686D7478) f->hmtx = off;
        else if (tag == 0x43464620) f->cff = off;
    }
    if (f->loca && f->glyf) f->cff = 0;
    else if (!f->cff || !cff_parse(f)) return 0;
    f->units = head ? (int)ft_u16(f, head + 18) : 1000;
    if (f->units < 16 || f->units > 16384) f->units = f->cff ? 1000 : 2048;
    f->long_loca = head && ft_s16(f, head + 50) != 0;
    f->num_hmetrics = hhea && f->hmtx ? (int)ft_u16(f, hhea + 34) : 0;
    f->num_glyphs = f->cff ? (int)ft_u16(f, f->cff_chars) : maxp ? (int)ft_u16(f, maxp + 4) : 65535;
    for (unsigned i = 0, n = cmap ? ft_u16(f, cmap + 2) : 0; i < n && i < 100; i++) {
        unsigned rec = cmap + 4 + i * 8, platform = ft_u16(f, rec), encoding = ft_u16(f, rec + 2), at = cmap + ft_u32(f, rec + 4);
        if (at >= f->len) continue;
        if (platform == 3 && encoding == 0) t->symbol = at;
        else if (platform == 1 && encoding == 0) t->mac = at;
        else if (platform == 0 || platform == 3) {
            if (!t->unicode || ft_u16(f, at) == 12) t->unicode = at;
        }
    }
    return 1;
}

/* One number of a CFF dictionary, with a fraction. */
static float cff_real(const Font *f, CffPart dict, int wanted, float otherwise) {
    float first = otherwise;
    int n = 0;
    for (unsigned p = dict.at; p < dict.end;) {
        int b = (int)ft_u8(f, p++);
        if (b <= 21) {
            if (b == 12) b = 1200 + (int)ft_u8(f, p++);
            if (b == wanted) return n ? first : otherwise;
            n = 0;
            continue;
        }
        float v = 0;
        if (b == 28) v = (float)ft_s16(f, p), p += 2;
        else if (b == 29) v = (float)(int)ft_u32(f, p), p += 4;
        else if (b == 30) {
            char text[40];
            int k = 0;
            for (int end = 0; !end && p < dict.end;) {
                int two = (int)ft_u8(f, p++);
                for (int h = 4; h >= 0 && !end; h -= 4) {
                    int d = two >> h & 15;
                    if (d == 15) end = 1;
                    else if (k < 36) {
                        if (d < 10) text[k++] = (char)('0' + d);
                        else if (d == 10) text[k++] = '.';
                        else if (d == 11) text[k++] = 'e';
                        else if (d == 12) text[k++] = 'e', text[k++] = '-';
                        else if (d == 14) text[k++] = '-';
                    }
                }
            }
            text[k] = 0;
            v = (float)atof(text);
        } else if (b >= 32 && b <= 246) v = (float)(b - 139);
        else if (b >= 247 && b <= 250) v = (float)((b - 247) * 256 + (int)ft_u8(f, p++) + 108);
        else if (b >= 251 && b <= 254) v = (float)(-(b - 251) * 256 - (int)ft_u8(f, p++) - 108);
        if (!n++) first = v;
    }
    return otherwise;
}

typedef struct { unsigned short *sid; int count, cids; unsigned strings; } Charset;

/* A CFF font on its own (not in an OpenType file), with four bytes in front. */
static int cff_open(Font *f, Charset *set, float *unit) {
    f->cff = 4;
    if (!cff_parse(f)) return 0;
    unsigned names = f->cff + ft_u8(f, f->cff + 2), tops = cff_after(f, names), strings = cff_after(f, tops);
    CffPart top = cff_entry(f, tops, 0);
    int v[2] = {0, 0};
    f->units = 1000;
    f->num_glyphs = (int)ft_u16(f, f->cff_chars);
    *unit = cff_real(f, top, 1207, 0.001f);
    if (!(*unit > 1e-6f && *unit < 1)) *unit = 0.001f;
    set->strings = strings;
    set->cids = cff_find(f, top, 1230, v) >= 2;
    if (set->cids && *unit == 0.001f) { /* (these may have it with each part) */
        float u = cff_real(f, cff_entry(f, f->cff_dicts, 0), 1207, 0.001f);
        if (u > 1e-6f && u < 1) *unit = u;
    }
    set->count = f->num_glyphs;
    set->sid = calloc((size_t)f->num_glyphs + 1, sizeof(short));
    if (!set->sid) return 0;
    v[0] = 0;
    cff_find(f, top, 15, v);
    if (v[0] <= 2) for (int g = 0; g < f->num_glyphs; g++) set->sid[g] = (unsigned short)g; /* (the standard one; the two for experts are not known) */
    else {
        unsigned at = f->cff + (unsigned)v[0], format = ft_u8(f, at++);
        for (int g = 1; g < f->num_glyphs && at < f->len;) {
            unsigned first = ft_u16(f, at), more = 0;
            at += 2;
            if (format == 1) more = ft_u8(f, at++);
            else if (format == 2) more = ft_u16(f, at), at += 2;
            for (unsigned k = 0; k <= more && g < f->num_glyphs; k++) set->sid[g++] = (unsigned short)(first + k);
        }
    }
    return 1;
}

static int sid_is(const Font *f, const Charset *set, unsigned sid, const char *name) {
    if (sid < CFF_STRINGS) return !strcmp(cff_names[sid], name);
    CffPart s = cff_entry(f, set->strings, sid - CFF_STRINGS);
    size_t n = strlen(name);
    return s.at && s.end - s.at == n && !memcmp(f->d + s.at, name, n);
}

static unsigned cff_glyph_named(const Font *f, const Charset *set, const char *name) {
    if (name) for (int g = 0; g < set->count; g++) if (sid_is(f, set, set->sid[g], name)) return (unsigned)g;
    return 0;
}

/* The glyphs a CFF font has for the 256 codes by itself. */
static void cff_codes(const Font *f, const Charset *set, unsigned out[256]) {
    unsigned tops = cff_after(f, f->cff + ft_u8(f, f->cff + 2));
    int v[2] = {0, 0};
    cff_find(f, cff_entry(f, tops, 0), 16, v);
    memset(out, 0, sizeof(unsigned) * 256);
    if (v[0] <= 1) {
        for (int c = 0; c < 256; c++) if (strcmp(names_of[0][c], ".notdef")) out[c] = cff_glyph_named(f, set, names_of[0][c]);
        return;
    }
    unsigned at = f->cff + (unsigned)v[0], format = ft_u8(f, at++), count = ft_u8(f, at++), g = 1;
    for (unsigned i = 0; i < count; i++) {
        unsigned first = ft_u8(f, at++), more = (format & 127) == 1 ? ft_u8(f, at++) : 0;
        for (unsigned k = 0; k <= more && first + k < 256; k++) out[first + k] = g++;
    }
    if (format & 128) for (unsigned i = 0, n = ft_u8(f, at++); i < n; i++, at += 3) {
        unsigned code = ft_u8(f, at), sid = ft_u16(f, at + 1);
        for (int k = 0; k < set->count; k++) if (set->sid[k] == sid) out[code] = (unsigned)k;
    }
}

static int contains(const char *s, const char *part) {
    size_t n = strlen(part);
    for (; *s; s++) if (!strncasecmp(s, part, n)) return 1;
    return 0;
}

/* Which of RDX's own fonts comes nearest to one that is only named. */
static void stand_in(Face *a, int flags) {
    const char *b = a->base;
    a->kind = F_STAND_IN;
    a->bold = contains(b, "bold") || contains(b, "black") || contains(b, "heavy") || contains(b, "demi") || (flags >> 18 & 1);
    a->italic = contains(b, "italic") || contains(b, "oblique") || (flags >> 6 & 1);
    if (!strncasecmp(b, "Symbol", 6)) a->symbols = 1;
    else if (contains(b, "dingbats")) a->symbols = 2;
    if (contains(b, "courier") || contains(b, "mono") || contains(b, "consol") || (flags & 1)) a->face = FACE_MONO;
    else if (contains(b, "times") || contains(b, "serif") || contains(b, "georgia") || contains(b, "garamond") || contains(b, "roman") || contains(b, "palatino") || contains(b, "book") || contains(b, "cambria"))
        a->face = contains(b, "sans") ? FACE_SANS : FACE_SERIF;
    else if (contains(b, "helvetica") || contains(b, "arial") || contains(b, "sans")) a->face = FACE_SANS;
    else a->face = flags & 2 ? FACE_SERIF : FACE_SANS;
    if (a->symbols) a->bold = a->italic = 0, a->face = FACE_WIDE;
}

static void face_free(Face *a) {
    free(a->data), free(a->cid_widths), free(a->cid_glyph), free(a->by_cid);
    t1_free(a->t1);
    cmap_free(a->codes), cmap_free(a->unicode);
    free(a);
}

static unsigned char *with_front(unsigned char *d, size_t *n) { /* (four bytes in front) */
    unsigned char *r = d ? malloc(*n + 5) : NULL;
    if (r) memset(r, 0, 4), memcpy(r + 4, d, *n + 1), *n += 4;
    free(d);
    return r;
}

static int by_first(const void *x, const void *y) { return *(const int *)x < *(const int *)y ? -1 : *(const int *)x > *(const int *)y; }

static void read_widths(Pdf *p, Face *a, Obj *w) { /* [ 12 [500 600] 20 30 700 ] */
    int room = 0;
    for (int i = 0; w->type == O_ARR && i + 1 < w->len;) {
        int first = integer(item(p, w, i), 0), last;
        Obj *next = item(p, w, i + 1);
        if (next->type == O_ARR) last = first + next->len - 1, i += 2;
        else last = integer(next, 0), i += 3;
        if (first < 0 || last - first > 65535 || a->cid_width_count > 200000) continue;
        for (int c = first; c <= last; c++) {
            if (a->cid_width_count == room) {
                void *more = realloc(a->cid_widths, sizeof(a->cid_widths[0]) * (size_t)(room = room ? room * 2 : 256));
                if (!more) return;
                a->cid_widths = more;
            }
            a->cid_widths[a->cid_width_count].cid = c;
            a->cid_widths[a->cid_width_count++].w = (float)(next->type == O_ARR ? num_at(p, next, c - first, 0) : num_at(p, w, i - 1, 0));
        }
    }
    /* in order, for finding them (they usually are) */
    int sorted = 1;
    for (int i = 1; i < a->cid_width_count; i++) sorted &= a->cid_widths[i - 1].cid <= a->cid_widths[i].cid;
    if (!sorted) {
        qsort(a->cid_widths, (size_t)a->cid_width_count, sizeof(a->cid_widths[0]), by_first);
    }
}

static Face *face_read(Pdf *p, Obj *dict) {
    for (Face *a = p->faces; a; a = a->next) if (a->dict == dict) return a;
    names_prepare();
    Face *a = calloc(1, sizeof(Face));
    if (!a) return NULL;
    a->dict = dict;
    a->next = p->faces;
    p->faces = a;
    a->unit = 0.001f;
    Obj *type = get(p, dict, "Subtype"), *kid = dict, *base = get(p, dict, "BaseFont");
    if (is_name(type, "Type0")) {
        a->composite = 1;
        kid = item(p, get(p, dict, "DescendantFonts"), 0);
        if (get(p, kid, "BaseFont")->type) base = get(p, kid, "BaseFont");
        a->usual = (float)num_of(p, kid, "DW", 1000);
        read_widths(p, a, get(p, kid, "W"));
        Obj *encoding = get(p, dict, "Encoding");
        a->codes = cmap_read(p, encoding, 0);
        if (encoding->type == O_NAME) {
            size_t n = strlen(encoding->s);
            a->down = n > 1 && encoding->s[n - 1] == 'V' && encoding->s[n - 2] == '-';
        }
    }
    Obj *about = get(p, kid, "FontDescriptor"), *to = get(p, dict, "ToUnicode");
    int flags = int_of(p, about, "Flags", 0);
    if (to->type == O_STREAM) a->unicode = cmap_read(p, to, 1);
    if (base->type == O_NAME) {
        const char *s = base->s;
        if (strlen(s) > 7 && s[6] == '+') s += 7;
        snprintf(a->base, sizeof(a->base), "%s", s);
    }
    /* What each of the 256 codes is called. */
    const char *names[256] = {0};
    int named = 0; /* the file says which encoding it is */
    Obj *encoding = get(p, dict, "Encoding"), *start = encoding->type == O_NAME ? encoding : get(p, encoding, "BaseEncoding");
    int which = is_name(start, "WinAnsiEncoding") ? 2 : is_name(start, "MacRomanEncoding") ? 1 : is_name(start, "StandardEncoding") ? 0 : -1;
    if (!a->composite) {
        named = which >= 0;
        if (which >= 0) memcpy(names, names_of[which], sizeof(names));
        else if (!(flags & 4) || (encoding->type == O_DICT && is_name(type, "TrueType"))) memcpy(names, names_of[0], sizeof(names));
        Obj *widths = get(p, dict, "Widths");
        int first = int_of(p, dict, "FirstChar", 0);
        a->usual = (float)num_of(p, about, "MissingWidth", 0);
        for (int c = 0; c < 256; c++) a->widths[c] = widths->type != O_ARR ? -1 : c - first >= 0 && c - first < widths->len ? (float)num_at(p, widths, c - first, 0) : a->usual;
    }
    Obj *differences = get(p, encoding, "Differences");
    int from_differences[256] = {0};
    for (int i = 0, code = 0; differences->type == O_ARR && i < differences->len; i++) {
        Obj *o = item(p, differences, i);
        if (o->type == O_NUM) code = integer(o, 0);
        else if (o->type == O_NAME && code >= 0 && code < 256) from_differences[code] = 1, names[code++] = o->s;
    }
    if (is_name(type, "Type3")) {
        Obj *m = get(p, dict, "FontMatrix"), *procs = get(p, dict, "CharProcs");
        a->kind = F_DRAWN;
        for (int i = 0; i < 6; i++) a->m[i] = (float)num_at(p, m, i, i == 0 || i == 3 ? 0.001 : 0);
        a->resources = get(p, dict, "Resources");
        for (int c = 0; c < 256; c++) {
            if (!names[c]) continue;
            a->procs[c] = get(p, procs, names[c]);
            a->letters[c] = letter_named(names[c]);
        }
        return a;
    }
    /* The font itself. */
    static const char *const FILES[] = {"FontFile2", "FontFile3", "FontFile"};
    Charset set = {0};
    SubTables sub = {0};
    size_t n = 0;
    for (int i = 0; i < 3 && a->kind == F_NOTHING; i++) {
        Obj *file = get(p, about, FILES[i]);
        if (file->type != O_STREAM) continue;
        unsigned char *d = stream_data(p, file, &n, NULL, NULL);
        if (!d || n < 8) {
            free(d);
            continue;
        }
        unsigned magic = wf_u32(d);
        if (magic == 0x00010000 || magic == 0x74727565 || magic == 0x4F54544F || magic == 0x74746366) {
            a->data = d, a->f.d = d, a->f.len = n;
            if (outlines_open(&a->f, &sub)) a->kind = F_OUTLINES, a->unit = 1.0f / (float)a->f.units;
            if (a->kind && a->f.cff && a->composite && magic == 0x4F54544F) { /* (its CFF part may have CIDs) */
                CffPart top = cff_entry(&a->f, cff_after(&a->f, a->f.cff + ft_u8(&a->f, a->f.cff + 2)), 0);
                (void)top;
            }
        } else if (d[0] == '%' || d[0] == 0x80) {
            a->t1 = t1_read(d, n);
            free(d);
            if (a->t1) a->kind = F_TYPE1, a->unit = a->t1->m[0];
        } else if (d[0] <= 2 && d[2] < 32) {
            d = with_front(d, &n);
            a->data = d, a->f.d = d, a->f.len = d ? n : 0;
            if (d && cff_open(&a->f, &set, &a->unit)) a->kind = F_OUTLINES;
        } else free(d);
        if (!a->kind) {
            if (a->data) free(a->data), a->data = NULL;
            free(set.sid);
            memset(&set, 0, sizeof(set));
            memset(&a->f, 0, sizeof(a->f));
        }
    }
    if (!a->kind) stand_in(a, flags);
    if (a->composite) {
        Obj *map = get(p, kid, "CIDToGIDMap");
        if (map->type == O_STREAM) {
            unsigned char *d = stream_data(p, map, &n, NULL, NULL);
            a->cid_glyph = d ? malloc(n + 2) : NULL;
            a->cid_glyphs = a->cid_glyph ? (int)(n / 2) : 0;
            for (int i = 0; i < a->cid_glyphs; i++) a->cid_glyph[i] = (unsigned short)(d[i * 2] << 8 | d[i * 2 + 1]);
            free(d);
        }
        if (set.cids && set.sid) {
            int most = 0;
            for (int g = 0; g < set.count; g++) if (set.sid[g] > most) most = set.sid[g];
            a->by_cid = calloc((size_t)most + 1, sizeof(short));
            a->by_cids = a->by_cid ? most + 1 : 0;
            for (int g = 0; g < set.count && a->by_cid; g++) a->by_cid[set.sid[g]] = (unsigned short)g;
        }
        free(set.sid);
        return a;
    }
    /* Which glyph each code is, and which letter. */
    unsigned own[256] = {0};
    if (set.sid) cff_codes(&a->f, &set, own);
    int symbolic = (flags & 4) && !(flags & 32);
    for (int c = 0; c < 256; c++) {
        const char *name = names[c];
        if (a->symbols == 1 && (!name || which < 0) && !from_differences[c]) name = names_of[3][c];
        unsigned letter = a->symbols == 2 && !from_differences[c] ? DINGBATS[c] : name ? letter_named(name) : 0, g = 0;
        if (a->kind == F_TYPE1) {
            const char *mine = !named && !from_differences[c] && a->t1->names[c] ? a->t1->names[c] : name;
            int k = mine ? t1_find(a->t1, mine) : -1;
            g = (unsigned)(k + 1); /* (0: none) */
            if (mine) letter = letter_named(mine);
        } else if (a->kind == F_OUTLINES && set.sid) {
            if ((named || from_differences[c]) && name) g = cff_glyph_named(&a->f, &set, name);
            if (!g && !from_differences[c]) {
                g = own[c];
                if (g && !named && set.sid[g] < CFF_STRINGS) letter = letter_named(cff_names[set.sid[g]]);
            }
        } else if (a->kind == F_OUTLINES) {
            if ((!symbolic || from_differences[c]) && letter && sub.unicode) g = sub_glyph(&a->f, sub.unicode, letter);
            if (!g && sub.symbol) {
                g = sub_glyph(&a->f, sub.symbol, (unsigned)c);
                for (unsigned page = 0xF000; !g && page <= 0xF200; page += 0x100) g = sub_glyph(&a->f, sub.symbol, page + (unsigned)c);
            }
            if (!g && sub.mac) {
                if (!symbolic && name) for (int k = 0; k < 256 && !g; k++) if (!strcmp(names_of[1][k], name)) g = sub_glyph(&a->f, sub.mac, (unsigned)k);
                if (!g) g = sub_glyph(&a->f, sub.mac, (unsigned)c);
            }
            if (!g && sub.unicode) g = sub_glyph(&a->f, sub.unicode, letter ? letter : (unsigned)c);
            if (!g && !sub.unicode && !sub.symbol && !sub.mac) g = (unsigned)c;
        }
        a->glyph[c] = g;
        a->letters[c] = letter;
    }
    free(set.sid);
    return a;
}

typedef struct {
    unsigned code, letter;      /* letter: for reading the text; 0: not known */
    const char *text;           /* several letters */
    float width;                /* of the font's size */
    unsigned glyph;
    int space;                  /* the byte 32 on its own: word spacing counts */
} Sign;

/* The next sign of a string. */
static int next_sign(const Face *a, const Obj *s, int *at, Sign *out) {
    memset(out, 0, sizeof(*out));
    if (*at >= s->len) return 0;
    unsigned c = (unsigned char)s->s[(*at)++];
    if (!a->composite) {
        out->code = c;
        out->letter = a->letters[c];
        out->glyph = a->glyph[c];
        out->width = a->widths[c] < 0 ? -1 : a->widths[c] / 1000;
        out->space = c == 32;
    } else {
        const CMap *m = a->codes;
        int bytes = 1, known = 0;
        if (!m || (m->two && !m->spaces)) {
            if (*at < s->len) c = c << 8 | (unsigned char)s->s[(*at)++], bytes = 2;
        } else for (;;) {
            for (int i = 0; i < m->spaces && !known; i++) {
                if (m->space[i].bytes != bytes) continue;
                known = 1; /* (each of the bytes has to be in its range) */
                for (int b = 0; b < bytes; b++) {
                    unsigned v = c >> 8 * b & 255;
                    if (v < (m->space[i].lo >> 8 * b & 255) || v > (m->space[i].hi >> 8 * b & 255)) known = 0;
                }
            }
            if (known || bytes == 4 || *at >= s->len) break;
            c = c << 8 | (unsigned char)s->s[(*at)++];
            bytes++;
        }
        const Range *r = m ? cmap_find(m, c) : NULL;
        unsigned cid = r ? r->to + (c - r->lo) : !m || m->two ? c : 0;
        if (cid > 65535) cid = 0;
        out->code = c;
        out->space = bytes == 1 && c == 32;
        if (m && m->unicode) out->letter = c;
        out->glyph = a->cid_glyph ? (int)cid < a->cid_glyphs ? a->cid_glyph[cid] : 0 : a->by_cid ? (int)cid < a->by_cids ? a->by_cid[cid] : 0 : cid;
        out->width = a->usual / 1000;
        int lo = 0, hi = a->cid_width_count - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (a->cid_widths[mid].cid == (int)cid) {
                out->width = a->cid_widths[mid].w / 1000;
                break;
            }
            if (a->cid_widths[mid].cid < (int)cid) lo = mid + 1;
            else hi = mid - 1;
        }
    }
    const Range *u = a->unicode ? cmap_find(a->unicode, out->code) : NULL;
    if (u && u->text) out->text = a->unicode->text + u->to;
    else if (u && u->to + (out->code - u->lo)) out->letter = u->to + (out->code - u->lo);
    if (a->kind == F_STAND_IN || out->width < 0) { /* the width there really is */
        const Font *f = font_get(a->face, a->bold, a->italic), *used = f;
        unsigned g = 0, wide = 0, letter = out->letter;
        if (out->text) {
            int i = 0;
            letter = font_next_char(out->text, (int)strlen(out->text), &i);
        }
        if (f && letter) used = font_char(f, letter, &g, &wide);
        if (a->kind == F_STAND_IN) out->glyph = letter;
        if (out->width < 0) out->width = used ? (float)wide / (float)used->units : 0;
    }
    return 1;
}

/* A sign's outline into font_segs: m takes the text's space (one unit is the
   font's size) to pixels. */
static void sign_outline(const Face *a, const Sign *s, const Mat *m) {
    font_seg_count = 0;
    float to[6] = {(float)m->a, (float)m->b, (float)m->c, (float)m->d, (float)m->e, (float)m->f};
    if (a->kind == F_STAND_IN) {
        const Font *f = font_get(a->face, a->bold, a->italic);
        unsigned g = 0, wide = 0;
        if (!f || !s->glyph) return;
        f = font_char(f, s->glyph, &g, &wide);
        float k = 1 / (float)f->units, squeeze = 1, is = (float)wide * k;
        if (is > 0 && s->width > 0 && s->width / is > 0.4f && s->width / is < 2.5f && a->face != FACE_MONO) squeeze = s->width / is;
        for (int i = 0; i < 4; i++) to[i] *= k;
        to[0] *= squeeze, to[1] *= squeeze;
        font_outline(f, g, to, 0);
    } else if (a->kind == F_OUTLINES) {
        for (int i = 0; i < 4; i++) to[i] *= a->unit;
        font_outline(&a->f, s->glyph, to, 0);
    } else if (a->kind == F_TYPE1 && s->glyph) {
        const float *q = a->t1->m;
        float n[6] = {q[0] * to[0] + q[1] * to[2], q[0] * to[1] + q[1] * to[3], q[2] * to[0] + q[3] * to[2], q[2] * to[1] + q[3] * to[3], q[4] * to[0] + q[5] * to[2] + to[4], q[4] * to[1] + q[5] * to[3] + to[5]};
        t1_outline(a->t1, (int)s->glyph - 1, n);
    }
}
