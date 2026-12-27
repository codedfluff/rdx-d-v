/* words.c - see words.h: the document, changing it, taking back, lines and
   pages. wordfile.c knows the files. */
#include "words.h"
#include "libc/math.h"
#include "pdfout.h"

typedef struct { short font, size; int bold, italic; short before, after, spacing; unsigned ink; } KindLook;
static const KindLook KINDS[PARA_KINDS] = {
    [PARA_TEXT] = {FONT_SANS, 22, 2, 2, 0, 7, 115, 0},
    [PARA_TITLE] = {FONT_SANS, 52, 1, 2, 0, 10, 105, 0x17365D},
    [PARA_HEAD1] = {FONT_SANS, 34, 1, 2, 18, 6, 110, 0x1F4E86},
    [PARA_HEAD2] = {FONT_SANS, 27, 1, 2, 14, 5, 110, 0x1F4E86},
    [PARA_HEAD3] = {FONT_SANS, 23, 1, 2, 11, 4, 110, 0x34465C},
    [PARA_QUOTE] = {FONT_SERIF, 23, 2, 1, 4, 9, 120, 0x44546A},
    [PARA_CODE] = {FONT_MONO, 19, 2, 2, 0, 0, 110, 0x203040},
};

static float fmaxf(float a, float b) { return a > b ? a : b; }
static float fminf(float a, float b) { return a < b ? a : b; }
static char *copy_of(const char *s, size_t n) {
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n), p[n] = 0;
    return p;
}

/* ---------------------------------------------------------------- the parts */

static void para_free(Para *p) { free(p->text), free(p->looks), free(p->lines); memset(p, 0, sizeof(*p)); }
static int para_copy(Para *to, const Para *p) {
    *to = *p;
    to->lines = NULL, to->line_count = 0, to->broken_at = 0, to->room = p->len + 1;
    to->text = malloc((size_t)to->room), to->looks = malloc(sizeof(short) * (size_t)to->room);
    if (!to->text || !to->looks) { para_free(to); return -1; }
    memcpy(to->text, p->text, (size_t)p->len), to->text[p->len] = 0;
    memcpy(to->looks, p->looks, sizeof(short) * (size_t)p->len);
    return 0;
}
void words_changed(Para *p) { p->broken_at = 0; }

Para *words_para(Words *w, int at) {
    if (w->count == w->room) {
        int n = w->room * 2 + 16;
        Para *p = realloc(w->paras, sizeof(*p) * (size_t)n);
        if (!p) return NULL;
        w->paras = p, w->room = n;
    }
    Para one = {.before = -1, .after = -1, .room = 16};
    one.text = malloc(16), one.looks = malloc(16 * sizeof(short));
    if (!one.text || !one.looks) { para_free(&one); return NULL; }
    one.text[0] = 0;
    memmove(w->paras + at + 1, w->paras + at, sizeof(Para) * (size_t)(w->count - at));
    w->paras[at] = one, w->count++, w->laid_out = 0;
    return &w->paras[at];
}
static void para_remove(Words *w, int at) {
    para_free(&w->paras[at]);
    memmove(w->paras + at, w->paras + at + 1, sizeof(Para) * (size_t)(--w->count - at));
    w->laid_out = 0;
}

int words_letters(Words *w, Para *p, int at, const char *text, int len, int look) {
    if (p->len + len + 1 > p->room) {
        int n = (p->len + len) * 3 / 2 + 32;
        char *t = realloc(p->text, (size_t)n);
        if (t) p->text = t;
        unsigned short *l = t ? realloc(p->looks, sizeof(short) * (size_t)n) : NULL;
        if (!l) return -1;
        p->looks = l, p->room = n;
    }
    memmove(p->text + at + len, p->text + at, (size_t)(p->len - at + 1));
    memmove(p->looks + at + len, p->looks + at, sizeof(short) * (size_t)(p->len - at));
    memcpy(p->text + at, text, (size_t)len);
    for (int i = 0; i < len; i++) p->looks[at + i] = (unsigned short)look;
    p->len += len, w->laid_out = 0;
    words_changed(p);
    return 0;
}
static void letters_away(Words *w, Para *p, int from, int to) {
    if (from >= to) return;
    if (from == 0 && to == p->len) p->end_look = p->looks[0];
    memmove(p->text + from, p->text + to, (size_t)(p->len - to + 1));
    memmove(p->looks + from, p->looks + to, sizeof(short) * (size_t)(p->len - to));
    p->len -= to - from, w->laid_out = 0;
    words_changed(p);
}

static int table_copy(WordTable *to, const WordTable *t) {
    size_t n = (size_t)t->rows * (size_t)t->cols;
    *to = *t;
    to->span = malloc(n), to->fill = malloc(n * sizeof(unsigned));
    if (!to->span || !to->fill) { free(to->span), free(to->fill); memset(to, 0, sizeof(*to)); return -1; }
    memcpy(to->span, t->span, n), memcpy(to->fill, t->fill, n * sizeof(unsigned));
    return 0;
}
static void tables_free(WordTable *t, int n) {
    for (int i = 0; i < n; i++) free(t[i].span), free(t[i].fill);
    free(t);
}

static void steps_free(WordStep *s);
void words_free(Words *w) {
    if (!w) return;
    for (int i = 0; i < w->count; i++) para_free(&w->paras[i]);
    for (int i = 0; i < w->picture_count; i++) { free(w->pictures[i].data); if (w->pictures[i].pixels.pixels) image_free(&w->pictures[i].pixels); }
    for (int i = 0; i < w->link_count; i++) free(w->links[i]);
    tables_free(w->tables, w->table_count);
    steps_free(w->undo), steps_free(w->redo);
    free(w->paras), free(w->looks), free(w->pictures), free(w->links), free(w->lines), free(w->cells), free(w);
}
Words *words_new(void) {
    Words *w = calloc(1, sizeof(*w));
    WordLook plain = {0};
    if (!w) return NULL;
    w->page_w = 595.3f, w->page_h = 841.9f, w->left = w->right = 71, w->top = w->bottom = 71;
    words_look(w, &plain);
    if (!w->looks || !words_para(w, 0)) return words_free(w), NULL;
    return w;
}

int words_look(Words *w, const WordLook *look) {
    for (int i = w->look_count - 1; i >= 0; i--) if (!memcmp(&w->looks[i], look, sizeof(*look))) return i;
    if (w->look_count >= 65535) return 0;
    if (w->look_count % 32 == 0) {
        WordLook *l = realloc(w->looks, sizeof(*l) * (size_t)(w->look_count + 32));
        if (!l) return 0;
        w->looks = l;
    }
    memset(&w->looks[w->look_count], 0, sizeof(*look));
    w->looks[w->look_count] = *look;
    return w->look_count++;
}
WordLook words_look_at(const Words *w, WordPlace p) {
    const Para *a = &w->paras[p.para];
    WordLook l = w->looks[!a->len ? a->end_look : p.at > 0 ? a->looks[p.at - 1] : a->looks[0]];
    l.picture = 0, l.wide = l.high = 0;
    return l;
}
WordLook words_full(const Words *w, const Para *p, int look) {
    WordLook l = w->looks[look < w->look_count ? look : 0];
    const KindLook *k = &KINDS[p->kind];
    if (!l.font) l.font = (unsigned char)k->font;
    if (!l.size) l.size = k->size;
    if (!l.bold) l.bold = (unsigned char)k->bold;
    if (!l.italic) l.italic = (unsigned char)k->italic;
    if (!l.ink) l.ink = l.link ? WORD_COLOR | 0x1D5FA8 : k->ink ? WORD_COLOR | k->ink : 0;
    if (l.link && !l.underline) l.underline = 1;
    return l;
}

int words_link(Words *w, const char *address) {
    if (!address || !address[0]) return 0;
    for (int i = 0; i < w->link_count; i++) if (!strcmp(w->links[i], address)) return i + 1;
    char **l = w->link_count < 32000 ? realloc(w->links, sizeof(*l) * (size_t)(w->link_count + 1)) : NULL;
    if (!l) return 0;
    w->links = l;
    if (!(l[w->link_count] = copy_of(address, strlen(address)))) return 0;
    return ++w->link_count;
}

static const char *picture_kind(const unsigned char *d, size_t len) {
    if (len > 8 && !memcmp(d, "\x89PNG", 4)) return "png";
    if (len > 3 && d[0] == 0xFF && d[1] == 0xD8) return "jpeg";
    if (len > 6 && !memcmp(d, "GIF8", 4)) return "gif";
    if (len > 2 && d[0] == 'B' && d[1] == 'M') return "bmp";
    if (len > 12 && !memcmp(d + 8, "WEBP", 4)) return "webp";
    return "png";
}
int words_picture(Words *w, const void *data, size_t len) {
    WordPicture *p = w->picture_count < 32000 ? realloc(w->pictures, sizeof(*p) * (size_t)(w->picture_count + 1)) : NULL;
    if (!p) return 0;
    w->pictures = p;
    memset(&p[w->picture_count], 0, sizeof(*p));
    if (!(p[w->picture_count].data = malloc(len + 1))) return 0;
    memcpy(p[w->picture_count].data, data, len), p[w->picture_count].len = len;
    strcpy(p[w->picture_count].kind, picture_kind(data, len));
    return ++w->picture_count;
}
const image *words_pixels(Words *w, int picture) {
    if (picture < 1 || picture > w->picture_count) return NULL;
    WordPicture *p = &w->pictures[picture - 1];
    char error[128];
    if (!p->tried) p->tried = image_decode(p->data, p->len, &p->pixels, error) == 0 ? 1 : 2;
    return p->tried == 1 ? &p->pixels : NULL;
}

int words_order(WordPlace a, WordPlace b) { return a.para != b.para ? a.para - b.para : a.at - b.at; }
int words_same_cell(const Para *a, const Para *b) { return a->table == b->table && (!a->table || (a->row == b->row && a->col == b->col)); }
WordPlace words_end(const Words *w) { return (WordPlace){w->count - 1, w->paras[w->count - 1].len}; }

/* ---------------------------------------------------------------- taking back */

/* The paragraphs from `first` on, up to `tail` before the end, are other ones now;
   these were there. A step has as many of these as changes were made far apart. */
typedef struct { Para *paras; int count, first, tail; WordTable *tables; int table_count; } Before;
struct WordStep { WordStep *next; Before *parts; int count, typing, open; WordPlace at; };

static void before_free(Before *b) {
    for (int i = 0; i < b->count; i++) para_free(&b->paras[i]);
    free(b->paras), tables_free(b->tables, b->table_count);
}
static void step_free(WordStep *s) {
    for (int i = 0; i < s->count; i++) before_free(&s->parts[i]);
    free(s->parts), free(s);
}
static void steps_free(WordStep *s) { for (WordStep *n; s; s = n) n = s->next, step_free(s); }

static int before_make(const Words *w, Before *b, int first, int tail) {
    int n = w->count - first - tail;
    memset(b, 0, sizeof(*b));
    b->first = first, b->tail = tail;
    b->paras = malloc(sizeof(Para) * (size_t)(n + 1)), b->tables = malloc(sizeof(WordTable) * (size_t)(w->table_count + 1));
    if (!b->paras || !b->tables) { free(b->paras), free(b->tables); return -1; }
    for (; b->count < n; b->count++) if (para_copy(&b->paras[b->count], &w->paras[first + b->count]) != 0) return before_free(b), -1;
    for (; b->table_count < w->table_count; b->table_count++) if (table_copy(&b->tables[b->table_count], &w->tables[b->table_count]) != 0) return before_free(b), -1;
    return 0;
}

#define WORD_STEPS 300
void words_step(Words *w, int typing) {
    WordStep *s = w->undo;
    if (s && s->open && typing && s->typing) return;
    if (s && s->open && !s->count) { s->typing = typing; return; }
    if (!(s = calloc(1, sizeof(*s)))) return;
    s->next = w->undo, s->typing = typing, s->open = 1, w->undo = s;
    int n = 0;
    for (WordStep **p = &w->undo; *p; p = &(*p)->next) if (++n > WORD_STEPS) { steps_free(*p), *p = NULL; break; }
}
/* Before the paragraphs from..to change (or some come or go there). */
static void note(Words *w, int from, int to) {
    w->changes++, w->laid_out = 0;
    steps_free(w->redo), w->redo = NULL;
    if (!w->undo || !w->undo->open) words_step(w, 0);
    WordStep *s = w->undo;
    if (!s) return;
    if (!s->count) s->at = (WordPlace){from, 0};
    if (s->count) { /* already kept? */
        const Before *b = &s->parts[s->count - 1];
        if (from >= b->first && w->count - 1 - to >= b->tail) return;
    }
    Before *p = realloc(s->parts, sizeof(*p) * (size_t)(s->count + 1));
    if (!p) return;
    s->parts = p;
    if (before_make(w, &p[s->count], from, w->count - 1 - to) == 0) s->count++;
}

int words_undo(Words *w, int way, WordPlace *at) {
    WordStep **from = way < 0 ? &w->undo : &w->redo, **to = way < 0 ? &w->redo : &w->undo;
    while (*from && !(*from)->count) { WordStep *s = *from; *from = s->next, step_free(s); }
    WordStep *s = *from;
    if (!s) return 0;
    *from = s->next;
    for (int i = s->count - 1; i >= 0; i--) {
        Before *b = &s->parts[i], now;
        int n = w->count - b->first - b->tail;
        if (n < 0 || before_make(w, &now, b->first, b->tail) != 0) break;
        for (int k = 0; k < n; k++) para_free(&w->paras[b->first + k]);
        int more = b->count - n;
        if (w->count + more > w->room) {
            Para *p = realloc(w->paras, sizeof(*p) * (size_t)(w->count + more + 16));
            if (!p) { before_free(&now); break; } /* (cannot be helped: shorter it stays) */
            w->paras = p, w->room = w->count + more + 16;
        }
        memmove(w->paras + b->first + b->count, w->paras + b->first + n, sizeof(Para) * (size_t)b->tail);
        memcpy(w->paras + b->first, b->paras, sizeof(Para) * (size_t)b->count);
        w->count += more;
        tables_free(w->tables, w->table_count);
        w->tables = b->tables, w->table_count = b->table_count;
        free(b->paras);
        *b = now;
        /* where the change is: the first letter that is not the same */
        at->para = b->first, at->at = 0;
        if (b->count && n >= 0 && at->para < w->count) {
            const Para *x = &w->paras[at->para], *y = &now.paras[0];
            int same = 0, tail = 0;
            while (same < x->len && same < y->len && x->text[same] == y->text[same]) same++;
            while (tail < x->len - same && tail < y->len - same && x->text[x->len - 1 - tail] == y->text[y->len - 1 - tail]) tail++;
            at->at = x->len - tail;
            while (at->at > 0 && (x->text[at->at] & 0xC0) == 0x80) at->at--;
        }
    }
    for (int i = 0, j = s->count - 1; i < j; i++, j--) { Before x = s->parts[i]; s->parts[i] = s->parts[j], s->parts[j] = x; }
    s->open = 0, s->next = *to, *to = s;
    w->changes++, w->laid_out = 0;
    if (at->para >= w->count) *at = words_end(w);
    return 1;
}

/* ---------------------------------------------------------------- changing it */

static void split_at(Words *w, WordPlace *at) {
    Para *p = &w->paras[at->para], *n;
    if (!(n = words_para(w, at->para + 1))) return;
    p = &w->paras[at->para];
    unsigned short look = p->len ? p->looks[at->at ? at->at - 1 : 0] : p->end_look;
    char *text = n->text;
    unsigned short *looks = n->looks;
    int room = n->room;
    *n = *p;
    n->text = text, n->looks = looks, n->room = room, n->len = 0, n->lines = NULL, n->line_count = 0, n->new_page = 0, n->end_look = look;
    n->text[0] = 0;
    words_changed(n);
    if (p->len > at->at) {
        for (int i = at->at; i < p->len;) {
            int k = i;
            while (k < p->len && p->looks[k] == p->looks[i]) k++;
            words_letters(w, n, n->len, p->text + i, k - i, p->looks[i]);
            i = k;
        }
        letters_away(w, p, at->at, p->len);
        if (!p->len) p->end_look = look;
    }
    at->para++, at->at = 0;
}
void words_split(Words *w, WordPlace *at) {
    note(w, at->para, at->para);
    split_at(w, at);
}

void words_insert(Words *w, WordPlace *at, const char *text, int len, int look) {
    note(w, at->para, at->para);
    for (int i = 0; i < len;) {
        int k = i;
        while (k < len && text[k] != '\n' && text[k] != '\r' && text[k] != '\v') k++;
        if (k > i) words_letters(w, &w->paras[at->para], at->at, text + i, k - i, look), at->at += k - i;
        if (k < len && text[k] == '\v') { words_letters(w, &w->paras[at->para], at->at, "\n", 1, look), at->at++, i = k + 1; continue; }
        if (k < len) {
            split_at(w, at);
            if (text[k] == '\r' && k + 1 < len && text[k + 1] == '\n') k++;
            k++;
        }
        i = k;
    }
}

void words_put(Words *w, WordPlace *at, const Words *from) {
    int *looks = malloc(sizeof(int) * (size_t)from->look_count);
    if (!looks) return;
    note(w, at->para, at->para);
    for (int i = 0; i < from->look_count; i++) {
        WordLook l = from->looks[i];
        if (l.link) l.link = (short)words_link(w, from->links[l.link - 1]);
        if (l.picture) l.picture = (short)words_picture(w, from->pictures[l.picture - 1].data, from->pictures[l.picture - 1].len);
        looks[i] = words_look(w, &l);
    }
    int table = 0, made = 0, fresh = 1; /* fresh: the paragraph at the caret is still for what comes */
    for (int i = 0; i < from->count; i++) {
        const Para *p = &from->paras[i];
        if (p->table && !w->paras[at->para].table) { /* a table: before the caret's paragraph */
            Para one, *n;
            if (p->table != table) {
                WordTable *t = realloc(w->tables, sizeof(*t) * (size_t)(w->table_count + 1));
                if (!t) break;
                w->tables = t;
                if (table_copy(&t[w->table_count], &from->tables[p->table - 1]) != 0) break;
                if (at->at || !fresh) split_at(w, at);
                table = p->table, made = ++w->table_count, fresh = 1;
            }
            if (para_copy(&one, p) != 0 || !(n = words_para(w, at->para))) break;
            free(n->text), free(n->looks);
            one.table = made, one.end_look = 0, *n = one;
            for (int k = 0; k < n->len; k++) n->looks[k] = (unsigned short)looks[n->looks[k]];
            at->para++;
            continue;
        }
        table = 0;
        if (!fresh) split_at(w, at);
        fresh = 0;
        Para *to = &w->paras[at->para];
        /* A paragraph's own form comes along, except into the middle of another one. */
        if (from->count > 1 && (i || !to->len) && i < from->count - 1 + (to->len == 0)) to->kind = p->kind, to->align = p->align, to->list = p->list, to->level = p->level, to->indent = p->indent, to->first = p->first, to->before = p->before, to->after = p->after, to->spacing = p->spacing;
        for (int k = 0; k < p->len;) {
            int e = k;
            while (e < p->len && p->looks[e] == p->looks[k]) e++;
            words_letters(w, &w->paras[at->para], at->at, p->text + k, e - k, looks[p->looks[k]]);
            at->at += e - k, k = e;
        }
    }
    free(looks);
}

void words_delete(Words *w, WordPlace *from, WordPlace to) {
    if (words_order(*from, to) > 0) { WordPlace x = *from; *from = to, to = x; }
    if (!words_order(*from, to)) return;
    note(w, from->para, to.para);
    Para *a = &w->paras[from->para], *b = &w->paras[to.para];
    if (a == b) { letters_away(w, a, from->at, to.at); return; }
    int ta = a->table, tb = b->table, join = words_same_cell(a, b);
    letters_away(w, b, 0, to.at), letters_away(w, a, from->at, a->len);
    for (int i = to.para - 1; i > from->para; i--) {
        Para *p = &w->paras[i];
        a = &w->paras[from->para];
        /* Of tables that are only partly in it the cells stay, empty. */
        if (!p->table || (p->table != ta && p->table != tb) || words_same_cell(p, a) || words_same_cell(p, &w->paras[i - 1])) para_remove(w, i);
        else letters_away(w, p, 0, p->len);
    }
    if (!join) return;
    a = &w->paras[from->para], b = &w->paras[from->para + 1];
    if (!a->len && b->len) a->kind = b->kind, a->align = b->align, a->list = b->list, a->level = b->level, a->indent = b->indent, a->first = b->first;
    for (int i = 0; i < b->len;) {
        int k = i;
        while (k < b->len && b->looks[k] == b->looks[i]) k++;
        words_letters(w, a, a->len, b->text + i, k - i, b->looks[i]);
        i = k;
    }
    para_remove(w, from->para + 1);
}

void words_set_look(Words *w, WordPlace from, WordPlace to, void (*change)(WordLook *l, int value), int value) {
    if (words_order(from, to) > 0) { WordPlace x = from; from = to, to = x; }
    note(w, from.para, to.para);
    for (int i = from.para; i <= to.para; i++) {
        Para *p = &w->paras[i];
        int a = i == from.para ? from.at : 0, b = i == to.para ? to.at : p->len, last = -1, now = 0;
        if (!p->len) {
            WordLook l = w->looks[p->end_look];
            change(&l, value), p->end_look = (unsigned short)words_look(w, &l);
        }
        for (int k = a; k < b; k++) {
            if (p->looks[k] != last) {
                WordLook l = w->looks[last = p->looks[k]];
                change(&l, value), now = words_look(w, &l);
            }
            p->looks[k] = (unsigned short)now;
        }
        words_changed(p);
    }
}
void words_set_para(Words *w, int from, int to, void (*change)(Para *p, int value), int value) {
    if (from > to) { int x = from; from = to, to = x; }
    note(w, from, to);
    for (int i = from; i <= to; i++) change(&w->paras[i], value), words_changed(&w->paras[i]);
}

/* ---------------------------------------------------------------- tables */

static int table_first(const Words *w, int table) { for (int i = 0; i < w->count; i++) if (w->paras[i].table == table) return i; return -1; }

void words_table_change(Words *w, int table) {
    int a = table_first(w, table), b = a;
    if (a < 0) return;
    while (b + 1 < w->count && w->paras[b + 1].table == table) b++;
    note(w, a, b);
    for (int i = a; i <= b; i++) words_changed(&w->paras[i]);
}

void words_table_new(Words *w, WordPlace *at, int rows, int cols) {
    if (rows < 1 || cols < 1 || cols > TABLE_COLS || rows > 2000 || w->paras[at->para].table) return;
    note(w, at->para, at->para);
    WordTable *t = realloc(w->tables, sizeof(*t) * (size_t)(w->table_count + 1)), one = {.rows = rows, .cols = cols, .lines = 1};
    if (!t) return;
    w->tables = t;
    size_t n = (size_t)rows * (size_t)cols;
    one.span = malloc(n), one.fill = calloc(n, sizeof(unsigned));
    if (!one.span || !one.fill) { free(one.span), free(one.fill); return; }
    memset(one.span, 1, n);
    for (int c = 0; c < cols; c++) one.widths[c] = (w->page_w - w->left - w->right) / (float)cols;
    t[w->table_count++] = one;
    /* After what is before the caret; a paragraph has to be behind it. */
    if (w->paras[at->para].len) split_at(w, at);
    for (int r = 0, i = at->para; r < rows; r++)
        for (int c = 0; c < cols; c++, i++) {
            Para *p = words_para(w, i);
            if (!p) return;
            p->table = w->table_count, p->row = r, p->col = c, p->after = 2, p->before = 2;
        }
    at->at = 0;
}

static int table_resize(WordTable *t, int rows, int cols, int from_row, int from_col, int more_rows, int more_cols) {
    unsigned char *span = malloc((size_t)(rows * cols) + 1);
    unsigned *fill = calloc((size_t)(rows * cols) + 1, sizeof(unsigned));
    if (!span || !fill) { free(span), free(fill); return -1; }
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            int was_r = r < from_row ? r : r - more_rows, was_c = c < from_col ? c : c - more_cols;
            if (more_rows < 0 && r >= from_row) was_r = r - more_rows;
            if (more_cols < 0 && c >= from_col) was_c = c - more_cols;
            int new_one = (more_rows > 0 && r >= from_row && r < from_row + more_rows) || (more_cols > 0 && c >= from_col && c < from_col + more_cols);
            span[r * cols + c] = new_one ? 1 : t->span[was_r * t->cols + was_c];
            if (!new_one) fill[r * cols + c] = t->fill[was_r * t->cols + was_c];
        }
    /* joined cells must not reach further than there are, and none may belong to nobody */
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols;) {
            int k = span[r * cols + c] ? span[r * cols + c] : 1;
            if (more_cols || c + k > cols) k = 1;
            for (int i = 1; i < k; i++) if (span[r * cols + c + i]) k = i;
            span[r * cols + c] = (unsigned char)k;
            for (int i = 1; i < k; i++) span[r * cols + c + i] = 0;
            c += k;
        }
    free(t->span), free(t->fill);
    t->span = span, t->fill = fill, t->rows = rows, t->cols = cols;
    return 0;
}
/* Every cell that is no part of another has a paragraph; the others have none. */
static void table_mend(Words *w, int table) {
    WordTable *t = &w->tables[table - 1];
    int i = table_first(w, table);
    if (i < 0) return;
    for (int r = 0; r < t->rows; r++)
        for (int c = 0; c < t->cols; c++) {
            if (!t->span[r * t->cols + c]) { while (i < w->count && w->paras[i].table == table && w->paras[i].row == r && w->paras[i].col == c) para_remove(w, i); continue; }
            if (i >= w->count || w->paras[i].table != table || w->paras[i].row != r || w->paras[i].col != c) {
                Para *p = words_para(w, i);
                if (!p) return;
                p->table = table, p->row = r, p->col = c, p->before = p->after = 2;
            }
            while (i < w->count && w->paras[i].table == table && w->paras[i].row == r && w->paras[i].col == c) i++;
        }
}
void words_table_row(Words *w, int table, int row, int count) {
    WordTable *t = &w->tables[table - 1];
    if (count < 0 && t->rows + count < 1) { words_table_remove(w, table); return; }
    words_table_change(w, table);
    if (table_resize(t, t->rows + count, t->cols, row, t->cols, count, 0) != 0) return;
    for (int i = table_first(w, table); i >= 0 && i < w->count && w->paras[i].table == table;) {
        Para *p = &w->paras[i];
        if (count < 0 && p->row >= row && p->row < row - count) { para_remove(w, i); continue; }
        if (p->row >= row) p->row += count;
        i++;
    }
    table_mend(w, table);
}
void words_table_col(Words *w, int table, int col, int count) {
    WordTable *t = &w->tables[table - 1];
    if (t->cols + count < 1) { words_table_remove(w, table); return; }
    if (t->cols + count > TABLE_COLS) return;
    words_table_change(w, table);
    float all = 0, now = 0;
    for (int c = 0; c < t->cols; c++) all += t->widths[c];
    if (count > 0) for (int c = t->cols - 1; c >= col; c--) t->widths[c + count] = t->widths[c];
    if (count > 0) for (int c = 0; c < count; c++) t->widths[col + c] = all / (float)t->cols;
    if (count < 0) for (int c = col; c < t->cols + count; c++) t->widths[c] = t->widths[c - count];
    if (table_resize(t, t->rows, t->cols + count, t->rows, col, 0, count) != 0) return;
    for (int c = 0; c < t->cols; c++) now += t->widths[c];
    for (int c = 0; c < t->cols; c++) t->widths[c] *= all / now;
    for (int i = table_first(w, table); i >= 0 && i < w->count && w->paras[i].table == table;) {
        Para *p = &w->paras[i];
        if (count < 0 && p->col >= col && p->col < col - count) { para_remove(w, i); continue; }
        if (p->col >= col) p->col += count;
        i++;
    }
    table_mend(w, table);
}
void words_table_remove(Words *w, int table) {
    words_table_change(w, table);
    for (int i = table_first(w, table); i >= 0 && i < w->count && w->paras[i].table == table;) para_remove(w, i);
    if (!w->count) words_para(w, 0);
}

void words_table_join(Words *w, int table, int row, int col, int cols) {
    WordTable *t = &w->tables[table - 1];
    if (row < 0 || row >= t->rows || col < 0 || cols < 1 || col + cols > t->cols) return;
    words_table_change(w, table);
    unsigned char *span = t->span + row * t->cols;
    int end = col + cols;
    while (col > 0 && !span[col]) col--;
    while (end < t->cols && !span[end]) end++; /* (not half of one that is joined already) */
    if (cols == 1) for (int c = col; c < end; c++) span[c] = 1;
    else {
        for (int c = col; c < end; c++) span[c] = 0;
        span[col] = (unsigned char)(end - col);
        for (int i = table_first(w, table), one = -1; i >= 0 && i < w->count && w->paras[i].table == table; i++) {
            Para *p = &w->paras[i];
            if (p->row != row || p->col < col || p->col >= end) continue;
            p->col = col;
            if (one >= 0 && !p->len) { para_remove(w, i--); continue; }
            if (one >= 0 && !w->paras[one].len) para_remove(w, one), i--; /* (empty cells leave nothing behind) */
            one = i;
        }
    }
    table_mend(w, table);
}
void words_table_fill(Words *w, int from, int to, unsigned color) {
    if (from > to) { int x = from; from = to, to = x; }
    for (int i = from; i <= to && i < w->count; i++) {
        const Para *p = &w->paras[i];
        if (!p->table) continue;
        if (i == from || p->table != p[-1].table) words_table_change(w, p->table), p = &w->paras[i];
        w->tables[p->table - 1].fill[p->row * w->tables[p->table - 1].cols + p->col] = color;
    }
}

Words *words_part(Words *w, WordPlace from, WordPlace to) {
    Words *v = words_new();
    if (!v) return NULL;
    for (int i = from.para, table = 0, whole = 0; i <= to.para; i++) {
        const Para *p = &w->paras[i];
        int a = i == from.para ? from.at : 0, b = i == to.para ? to.at : p->len;
        Para *n = i == from.para ? v->paras : words_para(v, v->count);
        if (!n) break;
        if (p->table && p->table != table) { /* is all of it wanted? */
            int end = i;
            while (end + 1 < w->count && w->paras[end + 1].table == p->table) end++;
            whole = !a && (!i || p[-1].table != p->table) && (end < to.para || (end == to.para && to.at == w->paras[end].len));
            WordTable *t = whole ? realloc(v->tables, sizeof(*t) * (size_t)(v->table_count + 1)) : NULL;
            if (t) v->tables = t;
            if (!t || table_copy(&t[v->table_count], &w->tables[p->table - 1]) != 0) whole = 0;
            else v->table_count++;
        }
        table = p->table;
        if (p->table && whole) n->table = v->table_count, n->row = p->row, n->col = p->col;
        n->kind = p->kind, n->align = p->align, n->list = p->list, n->level = p->level, n->indent = p->indent, n->first = p->first;
        if (!p->table || whole) n->before = p->before, n->after = p->after;
        n->spacing = p->spacing;
        for (int k = a; k < b;) {
            int e = k;
            while (e < b && p->looks[e] == p->looks[k]) e++;
            WordLook l = w->looks[p->looks[k]];
            if (l.link) l.link = (short)words_link(v, w->links[l.link - 1]);
            if (l.picture) l.picture = (short)words_picture(v, w->pictures[l.picture - 1].data, w->pictures[l.picture - 1].len);
            words_letters(v, n, n->len, p->text + k, e - k, words_look(v, &l));
            k = e;
        }
    }
    return v;
}

/* ---------------------------------------------------------------- lines */

void words_font(const WordLook *l, int *style, float *size, float *rise) {
    *style = (l->font == FONT_SERIF ? PDFOUT_SERIF : l->font == FONT_MONO ? PDFOUT_MONO : PDFOUT_SANS) | (l->bold == 1 ? PDFOUT_BOLD : 0) | (l->italic == 1 ? PDFOUT_ITALIC : 0);
    *size = (float)l->size / 2, *rise = 0;
    if (l->raise) *rise = l->raise == 1 ? *size * 0.34f : *size * -0.14f, *size *= 0.65f;
}

/* How wide a piece of text is; letters of ASCII are measured once. */
static float piece_width(const char *s, int len, int style, float size) {
    static float known[32][96];
    static char measured[32];
    float all = 0;
    if (!measured[style & 31]) {
        for (int i = 0; i < 95; i++) { char c = (char)(32 + i); known[style & 31][i] = (float)pdfout_text_width(&c, 1, style, 1); }
        measured[style & 31] = 1;
    }
    for (int i = 0; i < len;) {
        if (s[i] >= 32 && s[i] < 127) { all += known[style & 31][s[i] - 32], i++; continue; }
        int k = i;
        while (k < len && (s[k] < 32 || s[k] >= 127)) k++;
        if (s[i] > 0 && s[i] < 32) { i++; continue; }
        all += (float)pdfout_text_width(s + i, k - i, style, 1), i = k;
    }
    return all * size;
}
#define TAB 35.4f
/* From byte to byte, beginning `x` right of the paragraph's edge (for tabs). */
static float width_from(const Words *w, const Para *p, int from, int to, float x) {
    float at = x;
    for (int i = from; i < to;) {
        int k = i + 1;
        while (k < to && p->looks[k] == p->looks[i] && p->text[k] != '\t') k++;
        WordLook l = words_full(w, p, p->looks[i]);
        if (p->text[i] == '\t') { at = (floorf(at / TAB + 0.01f) + 1) * TAB, i++; continue; }
        if (l.picture) { at += l.wide, i += 3; continue; }
        int style;
        float size, rise;
        words_font(&l, &style, &size, &rise);
        at += piece_width(p->text + i, k - i, style, size), i = k;
    }
    return at - x;
}
float words_width(const Words *w, const Para *p, int from, int to) { return width_from(w, p, from, to, 0); }

static float left_of(const Para *p) { return p->indent + (p->list ? 18.0f * (float)(p->level + 1) : 0) + (p->kind == PARA_QUOTE ? 24 : 0); }

float words_marker_x(const Para *p) { return left_of(p) - 15; }

static void add_line(Para *p, int *room, WordLine l) {
    if (p->line_count == *room) {
        WordLine *n = realloc(p->lines, sizeof(*n) * (size_t)(*room = *room * 2 + 4));
        if (!n) return;
        p->lines = n;
    }
    p->lines[p->line_count++] = l;
}

/* How high a line has to be, for what is in it. */
static void line_height(const Words *w, const Para *p, WordLine *l) {
    int spacing = p->spacing ? p->spacing : KINDS[p->kind].spacing;
    float up = 0, down = 0, picture = 0;
    int from = l->start, to = l->end > l->start ? l->end : l->start + 1;
    for (int i = from; i < to; i++) {
        if (i > from && i < p->len && p->looks[i] == p->looks[i - 1]) continue;
        WordLook k = words_full(w, p, i < p->len ? p->looks[i] : p->len ? p->looks[p->len - 1] : p->end_look);
        if (k.picture) { if (k.high > picture) picture = k.high; continue; }
        float size = (float)k.size / 2;
        up = fmaxf(up, size * 0.905f), down = fmaxf(down, size * 0.212f);
    }
    float more = (up + down) * (float)(spacing - 100) / 100;
    l->up = up + more * 0.8f, l->down = down + more * 0.2f;
    if (picture > l->up) l->up = picture;
}

static void break_lines(Words *w, Para *p, float width) {
    int room = p->line_count;
    float left = left_of(p), space = width - left - (p->kind == PARA_QUOTE ? 24 : 0);
    if (space < 12) space = 12;
    p->line_count = 0;
    for (int at = 0;;) {
        float first = at == 0 ? p->first : 0, x = first;
        int i = at, fits = at, spaces = 0, spaces_fit = 0, end = 0;
        float fits_w = 0;
        /* word by word: a word and the spaces behind it, which may stand out */
        while (i < p->len && p->text[i] != '\n') {
            int k = i, e;
            while (k < p->len && p->text[k] != ' ' && p->text[k] != '\n' && p->text[k] != '\t') {
                int was = k;
                k = (int)utf8_next(p->text, p->len, k);
                if (p->text[was] == '-' && k < p->len && p->text[k] != ' ' && was > i) break;
                if (!memcmp(p->text + was, WORD_PICTURE, 3)) break;
            }
            float word = width_from(w, p, i, k, left + x);
            if (x + word > space + 0.01f && i > at) break;
            if (x + word > space + 0.01f) { /* one word longer than a line: as many letters as fit */
                for (k = i; k < p->len;) {
                    int n = (int)utf8_next(p->text, p->len, k);
                    if (k > i && x + width_from(w, p, i, n, left + x) > space) break;
                    k = n;
                    if (p->text[k] == ' ' || p->text[k] == '\n' || p->text[k] == '\t') break;
                }
                x += width_from(w, p, i, k, left + x);
                fits = k, fits_w = x, spaces_fit = spaces, i = k;
                break;
            }
            x += word, fits_w = x, spaces_fit = spaces;
            for (e = k; e < p->len && (p->text[e] == ' ' || p->text[e] == '\t');) {
                if (p->text[e] == '\t') { x += width_from(w, p, k, e + 1, left + x), k = e + 1, spaces = 0; }
                else spaces++;
                e++;
            }
            x += width_from(w, p, k, e, left + x);
            i = fits = e;
        }
        end = i >= p->len || p->text[i] == '\n';
        WordLine l = {.start = at, .end = fits, .width = fits_w - first, .spaces = end ? 0 : spaces_fit};
        float rest = space - fits_w;
        l.x = left + first + (p->align == TEXT_MIDDLE ? rest / 2 : p->align == TEXT_RIGHT ? rest : 0);
        line_height(w, p, &l);
        add_line(p, &room, l);
        if (fits >= p->len) break;
        at = fits;
        if (p->text[at] == '\n' && ++at >= p->len) { /* (an empty line at the end) */
            WordLine last = {.start = at, .end = at, .x = left};
            line_height(w, p, &last), add_line(p, &room, last);
            break;
        }
    }
    p->broken_at = width;
}
float words_line_gap(const Words *w, const Para *p, const WordLine *l) {
    (void)w;
    if (p->align != TEXT_BLOCK || !l->spaces) return 0;
    float space = p->broken_at - left_of(p) - (p->kind == PARA_QUOTE ? 24 : 0) - (l->start == 0 ? p->first : 0);
    return space > l->width ? (space - l->width) / (float)l->spaces : 0;
}

void words_marker(const Para *p, char out[24]) {
    static const char *const DOTS[] = {"\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA"};
    if (p->list == LIST_DOTS) { strcpy(out, DOTS[p->level % 3]); return; }
    if (p->list != LIST_NUMBERS) { out[0] = 0; return; }
    if (p->level % 3 == 1 && p->number <= 26) snprintf(out, 24, "%c)", 'a' + p->number - 1);
    else snprintf(out, 24, p->level % 3 == 2 ? "(%d)" : "%d.", p->number);
}
void words_numbers(Words *w) {
    int at[16] = {0}, broken = 0;
    for (int i = 0; i < w->count; i++) {
        Para *p = &w->paras[i];
        int l = p->level & 15;
        if (i && !words_same_cell(p, p - 1)) broken = 1;
        if (!p->list) { broken = 1, p->number = 0; continue; }
        if (broken && !p->follow) memset(at, 0, sizeof(at));
        broken = 0;
        for (int k = l + 1; k < 16; k++) at[k] = 0;
        p->number = p->list == LIST_NUMBERS ? ++at[l] : (at[l] = 0);
    }
}

/* ---------------------------------------------------------------- pages */

static void place_line(Words *w, int para, int line, int page, float x, float y) {
    if (w->line_count == w->line_room) {
        PlacedLine *p = realloc(w->lines, sizeof(*p) * (size_t)(w->line_room * 2 + 64));
        if (!p) return;
        w->lines = p, w->line_room = w->line_room * 2 + 64;
    }
    w->lines[w->line_count++] = (PlacedLine){para, line, page, x, y};
}
static PlacedCell *place_cell(Words *w, PlacedCell c) {
    if (w->cell_count == w->cell_room) {
        PlacedCell *p = realloc(w->cells, sizeof(*p) * (size_t)(w->cell_room * 2 + 32));
        if (!p) return NULL;
        w->cells = p, w->cell_room = w->cell_room * 2 + 32;
    }
    w->cells[w->cell_count] = c;
    return &w->cells[w->cell_count++];
}

#define CELL_PAD 5.4f
static float before_of(const Para *p) { return p->before < 0 ? KINDS[p->kind].before : p->before; }
static float after_of(const Para *p) { return p->after >= 0 ? p->after : p->list ? 3 : KINDS[p->kind].after; }

/* A table from paragraph i on; gives the paragraph behind it. */
static int place_table(Words *w, int i, int *page, float *y) {
    int table = w->paras[i].table;
    WordTable *t = &w->tables[table - 1];
    float bottom = w->page_h - w->bottom;
    while (i < w->count && w->paras[i].table == table) {
        int row = w->paras[i].row, end = i;
        float high = 0;
        for (int k = i; k < w->count && w->paras[k].table == table && w->paras[k].row == row;) { /* how high is it? */
            int col = w->paras[k].col;
            float width = 0, h = 0;
            for (int c = col; c < t->cols && c < col + (t->span[row * t->cols + col] ? t->span[row * t->cols + col] : 1); c++) width += t->widths[c];
            width = fmaxf(width - 2 * CELL_PAD, 12);
            for (; k < w->count && w->paras[k].table == table && w->paras[k].row == row && w->paras[k].col == col; k++) {
                Para *p = &w->paras[k];
                if (p->broken_at != width) break_lines(w, p, width);
                h += before_of(p) + after_of(p);
                for (int l = 0; l < p->line_count; l++) h += p->lines[l].up + p->lines[l].down;
            }
            high = fmaxf(high, h), end = k;
        }
        if (*y + high > bottom && *y > w->top + 0.5f) ++*page, *y = w->top;
        /* One higher than a page goes on over several: its cells are cut at the same height. */
        int first_page = *page, last_page = *page;
        float x = w->left, end_y = *y + high;
        int k = i;
        for (int c = 0; c < t->cols; c++) {
            int span = t->span[row * t->cols + c];
            float width = 0;
            if (!span) continue;
            for (int n = c; n < c + span && n < t->cols; n++) width += t->widths[n];
            float cy = *y;
            int at_page = first_page, from_cell = w->cell_count;
            place_cell(w, (PlacedCell){table, row, c, at_page, x, *y, width, fminf(high, bottom - *y)});
            for (; k < end && w->paras[k].col == c; k++) {
                Para *p = &w->paras[k];
                cy += before_of(p);
                for (int l = 0; l < p->line_count; l++) {
                    float h = p->lines[l].up + p->lines[l].down;
                    if (cy + h > bottom + 0.5f && cy > w->top + 0.5f && high > bottom - w->top) {
                        w->cells[w->cell_count - 1].h = bottom - w->cells[w->cell_count - 1].y;
                        at_page++, cy = w->top;
                        place_cell(w, (PlacedCell){table, row, c, at_page, x, w->top, width, 0});
                    }
                    place_line(w, k, l, at_page, x + CELL_PAD, cy);
                    cy += h;
                }
                cy += after_of(p);
            }
            if (at_page > last_page) last_page = at_page, end_y = cy;
            else if (at_page == last_page && at_page > first_page) end_y = fmaxf(end_y, cy);
            (void)from_cell;
            x += width;
        }
        if (last_page > first_page)
            for (int n = 0; n < w->cell_count; n++) { PlacedCell *c = &w->cells[n]; if (c->table == table && c->row == row && c->page > first_page) c->h = (c->page == last_page ? end_y : bottom) - c->y; }
        *page = last_page, *y = end_y, i = end;
    }
    *y += 6;
    return i;
}

void words_lay_out(Words *w) {
    if (w->laid_out) return;
    float width = w->page_w - w->left - w->right, bottom = w->page_h - w->bottom, y = w->top;
    int page = 0;
    words_numbers(w);
    w->line_count = w->cell_count = 0;
    for (int i = 0; i < w->count;) {
        Para *p = &w->paras[i];
        if (p->table) { i = place_table(w, i, &page, &y); continue; }
        if (p->broken_at != width) break_lines(w, p, width);
        if (p->new_page && w->line_count) page++, y = w->top;
        else if (y > w->top + 0.5f) y += before_of(p);
        /* A heading does not stay alone at the end of a page. */
        if (p->kind >= PARA_TITLE && p->kind <= PARA_HEAD3 && y > w->top + 0.5f) {
            float all = 32;
            for (int l = 0; l < p->line_count; l++) all += p->lines[l].up + p->lines[l].down;
            if (y + all > bottom) page++, y = w->top;
        }
        for (int l = 0; l < p->line_count; l++) {
            float h = p->lines[l].up + p->lines[l].down;
            /* nor does a single line of a paragraph, here or there */
            int alone = p->line_count > 2 && ((l == 0 && y + h + p->lines[1].up + p->lines[1].down > bottom) || (l == p->line_count - 2 && y + h + p->lines[l + 1].up + p->lines[l + 1].down > bottom));
            if ((y + h > bottom + 0.5f || alone) && y > w->top + 0.5f) page++, y = w->top;
            place_line(w, i, l, page, w->left, y);
            y += h;
        }
        y += after_of(p), i++;
    }
    w->pages = page + 1, w->laid_out = 1;
}

int words_line_of(Words *w, WordPlace at) {
    words_lay_out(w);
    int low = 0, high = w->line_count - 1; /* (paragraphs and lines stand in order) */
    while (low < high) {
        int mid = (low + high + 1) / 2;
        const PlacedLine *l = &w->lines[mid];
        if (l->para > at.para || (l->para == at.para && w->paras[l->para].lines[l->line].start > at.at)) high = mid - 1;
        else low = mid;
    }
    return low;
}
float words_x_of(Words *w, const PlacedLine *l, int at) {
    const Para *p = &w->paras[l->para];
    const WordLine *n = &p->lines[l->line];
    float gap = words_line_gap(w, p, n), x = n->x + width_from(w, p, n->start, at, n->x);
    if (gap > 0) {
        int from = n->start;
        for (int i = n->end - 1; i > from; i--) if (p->text[i] == '\t') { from = i + 1; break; }
        for (int i = from; i < at && i < n->end; i++) if (p->text[i] == ' ') x += gap;
    }
    return l->x + x;
}
int words_at_x(Words *w, const PlacedLine *l, float x) {
    const Para *p = &w->paras[l->para];
    const WordLine *n = &p->lines[l->line];
    int end = n->end, at = n->start;
    if (l->line + 1 < p->line_count && end > n->start && p->text[end - 1] == ' ') end--; /* (what stands behind it would be the next line's beginning) */
    float before = words_x_of(w, l, at);
    while (at < end) {
        int next = (int)utf8_next(p->text, p->len, at);
        float after = words_x_of(w, l, next);
        if (x < (before + after) / 2) break;
        at = next, before = after;
    }
    return at < end ? at : end;
}

/* ---------------------------------------------------------------- to be drawn */

int words_run(Words *w, const PlacedLine *l, int *at, WordRun *r) {
    const Para *p = &w->paras[l->para];
    const WordLine *n = &p->lines[l->line];
    int i = *at > n->start ? *at : n->start, k, spread = words_line_gap(w, p, n) > 0;
    float rise;
    if (i >= n->end) return 0;
    r->look = words_full(w, p, p->looks[i]), r->text = p->text + i, r->at = i;
    words_font(&r->look, &r->style, &r->size, &rise);
    if (r->look.picture) k = i + 3, r->len = 3;
    else if (p->text[i] == '\t') k = i + 1, r->len = 0;
    else {
        for (k = i + 1; k < n->end && p->looks[k] == p->looks[i] && p->text[k] != '\t'; k++) if (spread && p->text[k - 1] == ' ') break;
        r->len = k - i;
    }
    if (k > n->end) k = n->end;
    r->x = words_x_of(w, l, i), r->wide = words_x_of(w, l, k) - r->x, r->y = l->y + n->up - rise;
    *at = k;
    return 1;
}

void words_foot(const Words *w, int page, char *out, size_t max) {
    if (w->numbers) snprintf(out, max, "%s%s%d", w->footer, w->footer[0] ? " " : "", page + 1);
    else snprintf(out, max, "%s", w->footer);
}

void words_print(Words *w, PdfOut *o) {
    char t[240];
    words_lay_out(w);
    for (int page = 0; page < w->pages; page++) {
        pdfout_page(o, w->page_w, w->page_h);
        if (w->header[0]) pdfout_text(o, (w->page_w - pdfout_text_width(w->header, -1, PDFOUT_SANS, 9)) / 2, w->top / 2 + 3, w->header, -1, PDFOUT_SANS, 9, 0x505860);
        words_foot(w, page, t, sizeof(t));
        if (t[0]) pdfout_text(o, (w->page_w - pdfout_text_width(t, -1, PDFOUT_SANS, 9)) / 2, w->page_h - w->bottom / 2 + 3, t, -1, PDFOUT_SANS, 9, 0x505860);
        for (int i = 0; i < w->cell_count; i++) {
            const PlacedCell *c = &w->cells[i];
            const WordTable *a = &w->tables[c->table - 1];
            unsigned fill = a->fill[c->row * a->cols + c->col];
            if (c->page != page) continue;
            if (fill) pdfout_box(o, c->x, c->y, c->w, c->h, fill & 0xFFFFFF);
        }
        for (int i = 0; i < w->cell_count; i++) {
            const PlacedCell *c = &w->cells[i];
            if (c->page != page || !w->tables[c->table - 1].lines) continue;
            pdfout_line(o, c->x, c->y, c->x + c->w, c->y, 0.5, 0x808080), pdfout_line(o, c->x, c->y + c->h, c->x + c->w, c->y + c->h, 0.5, 0x808080);
            pdfout_line(o, c->x, c->y, c->x, c->y + c->h, 0.5, 0x808080), pdfout_line(o, c->x + c->w, c->y, c->x + c->w, c->y + c->h, 0.5, 0x808080);
        }
        for (int i = 0; i < w->line_count; i++) {
            const PlacedLine *l = &w->lines[i];
            const Para *p = &w->paras[l->para];
            const WordLine *n = &p->lines[l->line];
            WordRun r;
            if (l->page != page) continue;
            if (!l->line && p->kind >= PARA_TITLE && p->kind <= PARA_HEAD3 && p->len) {
                for (int k = 0, j = 0; j < 200 && (t[j] = p->text[k]); k++) if (t[j] == '\n' || t[j] == '\t') t[j++] = ' '; else j++;
                t[p->len < 200 ? p->len : 200] = 0, utf8_trim(t);
                pdfout_heading(o, t, p->kind <= PARA_HEAD1 ? 0 : p->kind - PARA_HEAD1, l->y);
            }
            if (!l->line && p->list) {
                WordLook k = words_full(w, p, p->len ? p->looks[0] : p->end_look);
                int style;
                float size, rise;
                words_font(&k, &style, &size, &rise), words_marker(p, t);
                pdfout_text(o, l->x + words_marker_x(p), l->y + n->up, t, -1, style & 7, (float)k.size / 2, k.ink & 0xFFFFFF);
            }
            for (int at = 0; words_run(w, l, &at, &r);) {
                if (r.look.picture) {
                    const WordPicture *pic = &w->pictures[r.look.picture - 1];
                    const image *px;
                    double y = r.y - r.look.high;
                    if (strcmp(pic->kind, "jpeg") || pdfout_jpeg(o, pic->data, pic->len, r.x, y, r.look.wide, r.look.high) != 0)
                        if ((px = words_pixels(w, r.look.picture))) pdfout_picture(o, px->pixels, px->width, px->width, px->height, 1, r.x, y, r.look.wide, r.look.high);
                } else {
                    float up = r.size * 0.905f, line = r.size * 0.06f;
                    unsigned ink = r.look.ink & 0xFFFFFF;
                    if (r.look.mark) pdfout_box(o, r.x, r.y - up, r.wide, r.size * 1.117f, r.look.mark & 0xFFFFFF);
                    if (r.len) pdfout_text(o, r.x, r.y, r.text, r.len, r.style, r.size, ink);
                    if (r.look.underline == 1) pdfout_box(o, r.x, r.y + r.size * 0.1f, r.wide, line, ink);
                    if (r.look.strike == 1) pdfout_box(o, r.x, r.y - r.size * 0.28f, r.wide, line, ink);
                }
                if (r.look.link) pdfout_link(o, r.x, l->y, r.wide, n->up + n->down, w->links[r.look.link - 1]);
            }
        }
    }
}

int words_count(const Words *w, int *letters) {
    int words = 0, n = 0;
    for (int i = 0; i < w->count; i++) {
        int in = 0;
        for (const char *p = w->paras[i].text; *p; p++) {
            if ((*p & 0xC0) != 0x80) n++;
            int space = *p == ' ' || *p == '\t' || *p == '\n';
            if (!space && !in) words++;
            in = !space;
        }
    }
    if (letters) *letters = n;
    return words;
}

static unsigned low_at(const char *s, i64 len, i64 *at) { unsigned c = 0; *at += utf8_get(s + *at, len - *at, &c); return utf8_lower(c); }
WordPlace words_find(const Words *w, WordPlace from, const char *what, int len, int back) {
    int step = back ? -1 : 1;
    if (len < 1) return (WordPlace){-1, 0};
    for (int n = 0; n <= w->count; n++) {
        int i = ((from.para + step * n) % w->count + w->count) % w->count;
        const Para *p = &w->paras[i];
        int best = -1;
        for (int at = 0; at < p->len; at = (int)utf8_next(p->text, p->len, at)) {
            if (n == 0 && (back ? at >= from.at : at < from.at)) continue;
            i64 a = at, b = 0;
            while (b < len && a < p->len && low_at(p->text, p->len, &a) == low_at(what, len, &b)) if (b >= len) { best = at; break; }
            if (best == at && !back) return (WordPlace){i, at};
        }
        if (best >= 0) return (WordPlace){i, best};
    }
    return (WordPlace){-1, 0};
}
