/* pdffile.c - PDF files (see pdf.h). Its parts are in user/pdf. */
#include "pdf.h"
#include "image.h"
#include "inflate.h"
#include "tls.h"
#include "x509.h"
#include "libc/math.h"

void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
double atof(const char *s);
char *strdup(const char *s);
char *strtok_r(char *s, const char *set, char **rest);
static double fmin(double a, double b) { return a < b ? a : b; }
static double fmax(double a, double b) { return a > b ? a : b; }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
static unsigned char *woff2_to_sfnt(const unsigned char *d, size_t len, size_t *out_len) {
    (void)d, (void)len, (void)out_len;
    return NULL;
}
#include "web/font.c"
#pragma clang diagnostic pop

#include "pdf/names.h"
#include "pdf/objects.c"
#include "pdf/crypt.c"
#include "pdf/filters.c"
#include "pdf/color.c"
#include "pdf/raster.c"
#include "pdf/fonts.c"
#include "pdf/page.c"

/* ---------------------------------------------------------------- opening */

static int open_up(Pdf *p, const char *password) {
    int state = unlock(p, password);
    if (state) return state > 0 ? PDF_LOCKED : PDF_UNKNOWN_LOCK;
    if (p->mended) find_packed(p);
    find_pages(p);
    if (!p->page_count && !p->mended) { /* (the table looked right, and was not) */
        find_objects(p);
        if (unlock(p, password)) return PDF_LOCKED;
        find_packed(p);
        find_pages(p);
    }
    if (!p->trailer) p->trailer = &NOTHING;
    return p->page_count ? PDF_FINE : PDF_BROKEN;
}

Pdf *pdf_open(unsigned char *data, size_t len, const char *password, int *why) {
    Pdf *p = calloc(1, sizeof(Pdf));
    *why = PDF_BROKEN;
    if (!p || !data) {
        free(data), free(p);
        return NULL;
    }
    p->d = data;
    p->len = len;
    /* Some have a few bytes in front that do not belong to it. */
    size_t head = 0;
    while (head < 1024 && head + 5 < len && memcmp(data + head, "%PDF-", 5)) head++;
    if (head >= 1024 || head + 5 >= len) {
        pdf_close(p);
        return NULL;
    }
    if (head) memmove(data, data + head, len -= head), p->len = len;
    size_t at = len > 1100 ? len - 1100 : 0, start = len;
    for (size_t q = find_word(p, at, "startxref"); q < len; q = find_word(p, q + 1, "startxref")) start = q;
    int fine = 0;
    if (start < len) {
        size_t q = start + 9;
        while (q < len && is_space(data[q])) q++;
        long long where = whole(data, &q, len);
        fine = where > 0 && read_tables(p, where) && p->trailer && get(p, get(p, p->trailer, "Root"), "Pages")->type;
        if (!fine && p->trailer && raw_get(p->trailer, "Encrypt")->type) fine = where > 0; /* (its objects may be packed, and locked) */
    }
    if (!fine) find_objects(p);
    *why = open_up(p, password);
    if (*why == PDF_BROKEN || *why == PDF_UNKNOWN_LOCK) {
        pdf_close(p);
        return NULL;
    }
    return p;
}

int pdf_unlock(Pdf *p, const char *password) { return open_up(p, password); }

void pdf_close(Pdf *p) {
    if (!p) return;
    if (kept_of == p) kept_forget(), kept_of = NULL;
    while (p->faces) {
        Face *a = p->faces;
        p->faces = a->next;
        face_free(a);
    }
    for (int i = 0; i < 16; i++) free(p->packs[i].d), free(p->packs[i].ids), free(p->packs[i].ats);
    arena_free(&p->keep);
    free(p->pages), free(p->nodes), free(p->table), free(p->d);
    free(p);
}

int pdf_pages(const Pdf *p) { return p->page_count; }
int pdf_is_mended(const Pdf *p) { return p->mended; }
void pdf_stop(Pdf *p, int stop) { p->stop = stop; }

void pdf_page_size(Pdf *p, int page, double *w, double *h) {
    *w = 612, *h = 792;
    if (page >= 0 && page < p->page_count) page_matrix(p, p->pages[page], 1, w, h);
}

void pdf_draw(Pdf *p, int page, double scale, int x, int y, canvas *to) {
    if (page < 0 || page >= p->page_count || to->width < 1 || to->height < 1) return;
    Layer l = {0, 0, to->width, to->height, to->stride == to->width ? to->pixels : malloc((size_t)to->width * (size_t)to->height * 4)};
    if (!l.px) return;
    memset(l.px, 0, (size_t)l.w * (size_t)l.h * 4);
    run_page(p, page, &l, scale, x, y, NULL);
    for (int j = 0; j < l.h; j++) for (int i = 0; i < l.w; i++) { /* and that onto the white paper */
        unsigned q = l.px[(size_t)j * (size_t)l.w + (size_t)i], a = q >> 24, w = (255 - a) * 255;
        to->pixels[(size_t)j * (size_t)to->stride + (size_t)i] = a == 255 ? q & 0xFFFFFF : !a ? 0xFFFFFF :
            (((q >> 16 & 255) * a + w + 127) / 255) << 16 | (((q >> 8 & 255) * a + w + 127) / 255) << 8 | ((q & 255) * a + w + 127) / 255;
    }
    if (l.px != to->pixels) free(l.px);
}

/* ---------------------------------------------------------------- text */

void pdf_text(Pdf *p, int page, PdfText *out) {
    memset(out, 0, sizeof(*out));
    if (page < 0 || page >= p->page_count) return;
    run_page(p, page, NULL, 1, 0, 0, out);
    /* What is not a letter goes, and what is between them is worked out. */
    int n = 0;
    PdfLetter *l = out->letters, *last = NULL;
    int space = 0;
    for (int i = 0; i < out->count; i++) {
        PdfLetter q = l[i];
        if (q.letter < 32 || q.letter == 0xAD || q.letter == 0x200B) continue;
        if (q.letter == ' ' || q.letter == 0xA0) {
            space = 1;
            continue;
        }
        q.before = 0;
        if (last) {
            float dx = last->ex - last->bx, dy = last->ey - last->by, len = (float)sqrt(dx * dx + dy * dy);
            if (len > 0) dx /= len, dy /= len;
            else dx = 1, dy = 0;
            float gx = q.bx - last->ex, gy = q.by - last->ey, along = gx * dx + gy * dy, off = gx * -dy + gy * dx, size = last->size > q.size ? last->size : q.size;
            if (off < 0) off = -off;
            if (off > size * 0.6f || along < -size * 1.5f || along > size * 12) q.before = 2;
            else if (space || along > size * 0.17f) q.before = 1;
        }
        l[n] = q;
        last = &l[n++];
        space = 0;
    }
    out->count = n;
}

char *pdf_text_copy(const PdfText *t, int from, int to) {
    if (from < 0) from = 0;
    if (to > t->count) to = t->count;
    char *s = malloc((size_t)(to > from ? to - from : 0) * 5 + 1);
    size_t n = 0;
    if (!s) return NULL;
    for (int i = from; i < to; i++) {
        if (i > from && t->letters[i].before) s[n++] = t->letters[i].before == 1 ? ' ' : '\n';
        n += (size_t)utf8_put(s + n, t->letters[i].letter);
    }
    s[n] = 0;
    return s;
}

/* A string of the file as UTF-8, malloc'd. */
static char *words_of(const Obj *o) {
    if (o->type != O_STR) return NULL;
    char *s = malloc((size_t)o->len * 3 + 4);
    size_t n = 0;
    if (!s) return NULL;
    const unsigned char *d = (const unsigned char *)o->s;
    if (o->len >= 2 && d[0] == 0xFE && d[1] == 0xFF) for (int i = 2; i + 1 < o->len;) n += (size_t)utf8_put(s + n, utf16_at(o, &i));
    else if (o->len >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) memcpy(s, d + 3, n = (size_t)o->len - 3);
    else {
        names_prepare();
        for (int i = 0; i < o->len; i++) { /* (nearly Latin-1) */
            static const unsigned short HIGH[32] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D, 0x2018,
                                                    0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x141, 0x152, 0x160, 0x178, 0x17D, 0x131, 0x142, 0x153, 0x161, 0x17E, 0};
            unsigned c = d[i] >= 0x80 && d[i] < 0xA0 ? HIGH[d[i] - 0x80] : d[i] == 0xA0 ? 0x20AC : d[i];
            if (c) n += (size_t)utf8_put(s + n, c);
        }
    }
    s[n] = 0;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 32) s[i] = ' ';
    return s;
}

char *pdf_about(Pdf *p, const char *what) {
    char *s = words_of(get(p, get(p, p->trailer ? p->trailer : &NOTHING, "Info"), what));
    if (s && !*s) free(s), s = NULL;
    return s;
}

/* ---------------------------------------------------------------- where links lead */

/* A name in a tree of names. */
static Obj *in_names(Pdf *p, Obj *node, const Obj *name, int depth) {
    if (depth > 20 || node->type != O_DICT) return &NOTHING;
    Obj *names = get(p, node, "Names"), *kids = get(p, node, "Kids");
    for (int i = 0; names->type == O_ARR && i + 1 < names->len; i += 2) {
        Obj *k = item(p, names, i);
        if (k->type == O_STR && k->len == name->len && !memcmp(k->s, name->s, (size_t)k->len)) return item(p, names, i + 1);
    }
    for (int i = 0; kids->type == O_ARR && i < kids->len; i++) {
        Obj *kid = item(p, kids, i), *ends = get(p, kid, "Limits"), *a = item(p, ends, 0), *b = item(p, ends, 1);
        if (a->type == O_STR && b->type == O_STR && (strcmp(name->s, a->s) < 0 || strcmp(name->s, b->s) > 0)) continue;
        Obj *o = in_names(p, kid, name, depth + 1);
        if (o->type) return o;
    }
    return &NOTHING;
}

static int leads_to(Pdf *p, Obj *to, float *top) {
    Obj *root = get(p, p->trailer, "Root");
    *top = 0;
    if (to->type == O_NAME) to = get(p, get(p, root, "Dests"), to->s);
    else if (to->type == O_STR) to = in_names(p, get(p, get(p, root, "Names"), "Dests"), to, 0);
    if (to->type == O_DICT) to = get(p, to, "D");
    if (to->type != O_ARR || !to->len) return -1;
    Obj *page = item(p, to, 0), *how = item(p, to, 1);
    int at = page->type == O_NUM ? integer(page, -1) : -1;
    for (int i = 0; i < p->page_count && at < 0 && page->type == O_DICT; i++) if (p->nodes[i] == page) at = i;
    if (at < 0 || at >= p->page_count) return -1;
    Obj *y = is_name(how, "XYZ") ? item(p, to, 3) : is_name(how, "FitH") || is_name(how, "FitBH") ? item(p, to, 2) : is_name(how, "FitR") ? item(p, to, 5) : &NOTHING;
    if (y->type == O_NUM) {
        double w, h;
        Mat m = page_matrix(p, p->pages[at], 1, &w, &h);
        *top = (float)fmax(0, fmin(h, m.b == 0 ? mat_y(&m, 0, y->num) : 0));
    }
    return at;
}

static int goes_to(Pdf *p, Obj *o, float *top, char **address) { /* (of a link or heading) */
    Obj *to = get(p, o, "Dest"), *act = get(p, o, "A");
    *address = NULL;
    if (to->type) return leads_to(p, to, top);
    if (is_name(get(p, act, "S"), "GoTo")) return leads_to(p, get(p, act, "D"), top);
    if (is_name(get(p, act, "S"), "URI")) *address = words_of(get(p, act, "URI"));
    return -1;
}

int pdf_links(Pdf *p, int page, PdfLink **out) {
    *out = NULL;
    if (page < 0 || page >= p->page_count) return 0;
    Obj *notes = get(p, p->pages[page], "Annots");
    int n = 0, max = notes->type == O_ARR ? notes->len < 20000 ? notes->len : 20000 : 0;
    PdfLink *l = max ? calloc((size_t)max, sizeof(PdfLink)) : NULL;
    double w, h;
    Mat m = page_matrix(p, p->pages[page], 1, &w, &h);
    for (int i = 0; l && i < max; i++) {
        Obj *a = item(p, notes, i), *box = get(p, a, "Rect");
        if (!is_name(get(p, a, "Subtype"), "Link") || box->type != O_ARR) continue;
        PdfLink k = {0};
        k.page = goes_to(p, a, &k.top, &k.address);
        if (k.page < 0 && !k.address) continue;
        double x0 = num_at(p, box, 0, 0), y0 = num_at(p, box, 1, 0), x1 = num_at(p, box, 2, 0), y1 = num_at(p, box, 3, 0);
        double ax = mat_x(&m, x0, y0), ay = mat_y(&m, x0, y0), bx = mat_x(&m, x1, y1), by = mat_y(&m, x1, y1);
        k.x0 = (float)fmin(ax, bx), k.x1 = (float)fmax(ax, bx), k.y0 = (float)fmin(ay, by), k.y1 = (float)fmax(ay, by);
        l[n++] = k;
    }
    if (!n) free(l), l = NULL;
    *out = l;
    return n;
}
void pdf_links_free(PdfLink *l, int n) {
    for (int i = 0; i < n; i++) free(l[i].address);
    free(l);
}

typedef struct { PdfHeading *h; int n, room, seen; } Headings;
static void add_headings(Pdf *p, Obj *o, int depth, Headings *all) {
    for (; o->type == O_DICT && depth < 20 && all->seen++ < 20000; o = get(p, o, "Next")) {
        if (all->n == all->room) {
            PdfHeading *h = realloc(all->h, sizeof(PdfHeading) * (size_t)(all->room = all->room ? all->room * 2 : 64));
            if (!h) return;
            all->h = h;
        }
        PdfHeading h = {words_of(get(p, o, "Title")), depth, -1, 0};
        char *address;
        h.page = goes_to(p, o, &h.top, &address);
        free(address);
        if (h.title) all->h[all->n++] = h;
        add_headings(p, get(p, o, "First"), depth + 1, all);
    }
}
int pdf_contents(Pdf *p, PdfHeading **out) {
    Headings all = {0};
    add_headings(p, get(p, get(p, get(p, p->trailer, "Root"), "Outlines"), "First"), 0, &all);
    *out = all.h;
    return all.n;
}
void pdf_contents_free(PdfHeading *h, int n) {
    for (int i = 0; i < n; i++) free(h[i].title);
    free(h);
}

/* The names of pages: ranges, each with a style and where it begins. */
static Obj *label_for(Pdf *p, Obj *node, int page, int *from, int depth) {
    Obj *nums = get(p, node, "Nums"), *kids = get(p, node, "Kids"), *best = &NOTHING;
    for (int i = 0; nums->type == O_ARR && i + 1 < nums->len; i += 2) {
        int at = integer(item(p, nums, i), 0);
        if (at <= page && at >= *from) *from = at, best = item(p, nums, i + 1);
    }
    for (int i = 0; depth < 10 && kids->type == O_ARR && i < kids->len && i < 5000; i++) {
        Obj *o = label_for(p, item(p, kids, i), page, from, depth + 1);
        if (o->type) best = o;
    }
    return best;
}
void pdf_page_name(Pdf *p, int page, char *out, size_t max) {
    int from = 0;
    Obj *l = label_for(p, get(p, get(p, p->trailer, "Root"), "PageLabels"), page, &from, 0), *style = get(p, l, "S");
    if (l->type != O_DICT) {
        snprintf(out, max, "%d", page + 1);
        return;
    }
    char *front = words_of(get(p, l, "P")), text[64] = "";
    int n = page - from + int_of(p, l, "St", 1);
    if (is_name(style, "D")) snprintf(text, sizeof(text), "%d", n);
    else if (is_name(style, "R") || is_name(style, "r")) {
        static const int V[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
        static const char *const W[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
        if (n > 0 && n < 4000) for (int i = 0; i < 13; i++) while (n >= V[i]) strcat(text, W[i]), n -= V[i];
        if (style->s[0] == 'R') for (char *c = text; *c; c++) *c = (char)(*c - 32);
    } else if (is_name(style, "A") || is_name(style, "a")) {
        int k = n > 0 ? (n - 1) / 26 + 1 : 0, c = style->s[0] + (n > 0 ? (n - 1) % 26 : 0);
        for (int i = 0; i < k && i < 60; i++) text[i] = (char)c, text[i + 1] = 0;
    }
    snprintf(out, max, "%s%s", front ? front : "", text);
    free(front);
    if (!*out) snprintf(out, max, "%d", page + 1);
}
