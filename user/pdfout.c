/* pdfout.c - writing PDF files (see pdfout.h). */
#include "pdfout.h"
#include "deflate.h"
#include "inflate.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
static unsigned char *woff2_to_sfnt(const unsigned char *d, size_t len, size_t *out_len) {
    (void)d, (void)len, (void)out_len;
    return NULL;
}
#include "web/font.c"
#pragma clang diagnostic pop
#include "pdf/fonttext.c"

typedef struct { char *p; size_t len, cap; int bad; } Buf;

static void put(Buf *b, const void *data, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap * 2 + n + 256;
        char *p = b->bad ? NULL : realloc(b->p, cap);
        if (!p) {
            b->bad = 1;
            return;
        }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, data, n);
    b->len += n;
    b->p[b->len] = 0;
}
#define putf(b, ...) do { char line_[400]; int n_ = snprintf(line_, sizeof(line_), __VA_ARGS__); put(b, line_, (size_t)(n_ < 399 ? n_ : 399)); } while (0)

/* A number with up to three places (there is no %f to rely on). */
static void num(Buf *b, double v) {
    char s[40];
    if (!(v > -1e7 && v < 1e7)) v = 0;
    long long k = (long long)(v * 1000 + (v < 0 ? -0.5 : 0.5));
    int n = snprintf(s, sizeof(s), "%s%lld", k < 0 ? "-" : "", (k < 0 ? -k : k) / 1000), part = (int)((k < 0 ? -k : k) % 1000);
    if (part) {
        n += snprintf(s + n, sizeof(s) - (size_t)n, ".%03d", part);
        while (s[n - 1] == '0') n--;
    }
    s[n++] = ' ';
    put(b, s, (size_t)n);
}

/* Text for people: as it is, or in UTF-16. */
static void words(Buf *b, const char *s) {
    int plain = 1;
    for (const char *p = s; *p; p++) if (*p & 0x80 || (unsigned char)*p < 32) plain = 0;
    if (plain) {
        put(b, "(", 1);
        for (; *s; s++) {
            if (*s == '(' || *s == ')' || *s == '\\') put(b, "\\", 1);
            put(b, s, 1);
        }
        put(b, ")", 1);
        return;
    }
    put(b, "<FEFF", 5);
    while (*s) {
        unsigned c;
        s += utf8_get(s, -1, &c);
        if (c < 32) c = ' ';
        if (c >= 0x10000) putf(b, "%04X%04X", 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 0x3FF));
        else putf(b, "%04X", c);
    }
    put(b, ">", 1);
}

typedef struct { const unsigned char *d; size_t len; int cff; unsigned count; unsigned char *used; unsigned *letter; unsigned short *width; int object; } OutFont;
typedef struct { int page, depth; double top; char *title; int object; } Heading;

#define FONTS_MAX 120
struct PdfOut {
    Buf file;                   /* the objects that are done */
    size_t *at;                 /* where each is */
    int objects, room;
    char *title, *made_with;
    Buf page;                   /* the program of this page */
    double w, h;
    int *pages, page_count, page_room, tree;
    Buf xobjects, notes;        /* what this page uses */
    unsigned char alpha_used[32]; /* of all pages: each has the same list */
    int alpha_object[256];
    OutFont font[FONTS_MAX];
    int fonts;
    Heading *heading;
    int headings, heading_room;
    /* The row of letters being written. */
    int in_text, row_font;
    double row_size, row_y, row_x;
    unsigned row_color;
    unsigned fill;              /* the colour set now (0xFFFFFFFF: none yet) */
    int fill_alpha, line_alpha;
};

static int new_object(PdfOut *o) { /* only its number */
    if (o->objects + 1 >= o->room) {
        size_t *at = realloc(o->at, sizeof(size_t) * (size_t)(o->room = o->room * 2 + 64));
        if (!at) {
            o->file.bad = 1;
            o->room = 0;
            return 1;
        }
        o->at = at;
    }
    o->at[++o->objects] = 0;
    return o->objects;
}
static void begin_object(PdfOut *o, int n) {
    if (o->file.bad) return;
    o->at[n] = o->file.len;
    putf(&o->file, "%d 0 obj\n", n);
}
static void end_object(PdfOut *o) { put(&o->file, "\nendobj\n", 8); }

/* A stream object, packed; `dict` is what else it says about itself. */
static void put_stream(PdfOut *o, int n, const char *dict, const void *data, size_t len, int raw) {
    size_t packed = 0;
    unsigned char *z = raw ? NULL : deflate_raw(data, len, 6, &packed);
    begin_object(o, n);
    if (z) {
        unsigned a = 1, b = 0;
        const unsigned char *d = data;
        for (size_t i = 0; i < len;) {
            size_t end = i + 5000 < len ? i + 5000 : len;
            for (; i < end; i++) a += d[i], b += a;
            a %= 65521, b %= 65521;
        }
        unsigned char tail[4] = {(unsigned char)(b >> 8), (unsigned char)b, (unsigned char)(a >> 8), (unsigned char)a};
        putf(&o->file, "<<%s/Filter/FlateDecode/Length %llu>>\nstream\n", dict, (unsigned long long)packed + 6);
        put(&o->file, "\x78\x9C", 2);
        put(&o->file, z, packed);
        put(&o->file, tail, 4);
        free(z);
    } else {
        putf(&o->file, "<<%s/Length %llu>>\nstream\n", dict, (unsigned long long)len);
        put(&o->file, data, len);
    }
    put(&o->file, "\nendstream", 10);
    end_object(o);
}

static char *copy_of(const char *s) {
    size_t n = strlen(s) + 1;
    char *c = malloc(n);
    if (c) memcpy(c, s, n);
    return c;
}

PdfOut *pdfout_new(const char *title, const char *made_with) {
    PdfOut *o = calloc(1, sizeof(PdfOut));
    if (!o) return NULL;
    o->title = copy_of(title ? title : "");
    o->made_with = copy_of(made_with ? made_with : "RDX");
    put(&o->file, "%PDF-1.5\n%\xE2\xE3\xCF\xD3\n", 15);
    o->tree = new_object(o);
    return o;
}

static void end_text(PdfOut *o) {
    if (!o->in_text) return;
    put(&o->page, ">]TJ ET\n", 8);
    o->in_text = 0;
}

/* The page's resources that are the same for all: written last. */
static int shared(PdfOut *o) { return o->tree; }

static void end_page(PdfOut *o) {
    if (!o->pages || !o->page_count || o->pages[o->page_count - 1] >= 0) return;
    int program = new_object(o), page = -o->pages[o->page_count - 1];
    end_text(o);
    put_stream(o, program, "", o->page.p ? o->page.p : "", o->page.len, 0);
    begin_object(o, page);
    putf(&o->file, "<</Type/Page/Parent %d 0 R/MediaBox[0 0 ", o->tree);
    num(&o->file, o->w), num(&o->file, o->h);
    putf(&o->file, "]/Contents %d 0 R/Resources<</Font ", program);
    putf(&o->file, "%d 0 R/ExtGState %d 0 R/XObject<<", shared(o) + 1, shared(o) + 2);
    if (o->xobjects.p) put(&o->file, o->xobjects.p, o->xobjects.len);
    put(&o->file, ">>>>", 4);
    if (o->notes.len) {
        put(&o->file, "/Annots[", 8);
        put(&o->file, o->notes.p, o->notes.len);
        put(&o->file, "]", 1);
    }
    put(&o->file, ">>", 2);
    end_object(o);
    o->pages[o->page_count - 1] = page;
    o->page.len = o->xobjects.len = o->notes.len = 0;
}

void pdfout_page(PdfOut *o, double w, double h) {
    if (!o->page_count) new_object(o), new_object(o); /* (the fonts' and the transparencies' lists) */
    end_page(o);
    if (o->page_count == o->page_room) {
        int *p = realloc(o->pages, sizeof(int) * (size_t)(o->page_room = o->page_room * 2 + 16));
        if (!p) {
            o->file.bad = 1;
            return;
        }
        o->pages = p;
    }
    o->pages[o->page_count++] = -new_object(o); /* (below 0: still being written) */
    o->w = w, o->h = h;
    o->fill = 0xFFFFFFFF;
    o->fill_alpha = o->line_alpha = 0;
}
int pdfout_pages(const PdfOut *o) { return o->page_count; }

static void set_alpha(PdfOut *o, unsigned color) {
    int t = (int)(color >> 24);
    if (t == o->fill_alpha) return;
    o->alpha_used[t >> 3] |= (unsigned char)(1 << (t & 7));
    putf(&o->page, "/G%d gs ", t);
    o->fill_alpha = t;
}
static void rgb(PdfOut *o, unsigned color, const char *op) {
    for (int shift = 16; shift >= 0; shift -= 8) num(&o->page, (color >> shift & 255) / 255.0);
    put(&o->page, op, strlen(op));
}
static void set_fill(PdfOut *o, unsigned color) {
    set_alpha(o, color);
    if ((color & 0xFFFFFF) == o->fill) return;
    o->fill = color & 0xFFFFFF;
    rgb(o, color, "rg ");
}

void pdfout_box(PdfOut *o, double x, double y, double w, double h, unsigned color) {
    if (color >> 24 == 255 || !(w > 0) || !(h > 0)) return;
    end_text(o);
    set_fill(o, color);
    num(&o->page, x), num(&o->page, o->h - y - h), num(&o->page, w), num(&o->page, h);
    put(&o->page, "re f\n", 5);
}
void pdfout_line(PdfOut *o, double x0, double y0, double x1, double y1, double width, unsigned color) {
    if (color >> 24 == 255) return;
    end_text(o);
    set_alpha(o, color);
    rgb(o, color, "RG ");
    num(&o->page, width), put(&o->page, "w ", 2);
    num(&o->page, x0), num(&o->page, o->h - y0), put(&o->page, "m ", 2);
    num(&o->page, x1), num(&o->page, o->h - y1), put(&o->page, "l S\n", 4);
}
void pdfout_clip(PdfOut *o, double x, double y, double w, double h) {
    end_text(o);
    put(&o->page, "q ", 2);
    num(&o->page, x), num(&o->page, o->h - y - h), num(&o->page, w > 0 ? w : 0), num(&o->page, h > 0 ? h : 0);
    put(&o->page, "re W n\n", 7);
}
void pdfout_unclip(PdfOut *o) {
    end_text(o);
    put(&o->page, "Q\n", 2);
    o->fill = 0xFFFFFFFF; /* (as it was before; said again) */
    o->fill_alpha = -1;
}

/* ---------------------------------------------------------------- letters */

static unsigned table_at(const unsigned char *d, size_t len, const char *tag, unsigned *size) {
    unsigned n = len >= 12 ? wf_u16(d + 4) : 0;
    for (unsigned i = 0; i < n && 28 + (size_t)i * 16 <= len; i++) {
        const unsigned char *t = d + 12 + i * 16;
        if (memcmp(t, tag, 4)) continue;
        unsigned at = wf_u32(t + 8), is = wf_u32(t + 12);
        if (at > len || is > len - at) return 0;
        *size = is;
        return at;
    }
    *size = 0;
    return 0;
}

int pdfout_font(PdfOut *o, const unsigned char *d, size_t len) {
    for (int i = 0; i < o->fonts; i++) if (o->font[i].d == d) return i;
    unsigned size, maxp = table_at(d, len, "maxp", &size), glyf, cff;
    if (o->fonts == FONTS_MAX || !maxp || size < 6) return -1;
    OutFont f = {d, len, 0, wf_u16(d + maxp + 4), NULL, NULL, NULL, 0};
    glyf = table_at(d, len, "glyf", &size);
    cff = table_at(d, len, "CFF ", &size);
    if (!glyf) {
        /* PostScript letters: only those whose numbers are the glyphs' own. */
        if (!cff || size < 10) return -1;
        unsigned at = cff + d[cff + 2], end = cff + size, n = at + 2 < end ? wf_u16(d + at) : 0, off = at + 2 < end ? d[at + 2] : 0, first = 0, last = 0;
        if (!n || off < 1 || off > 4 || at + 3 + (n + 1) * off > end) return -1;
        for (unsigned k = 0; k < off; k++) last = last << 8 | d[at + 3 + n * off + k];
        at += 3 + (n + 1) * off - 1 + last; /* (after the names: the font's own dictionary) */
        n = at + 2 < end ? wf_u16(d + at) : 0, off = at + 2 < end ? d[at + 2] : 0;
        if (!n || off < 1 || off > 4 || at + 3 + (n + 1) * off > end) return -1;
        for (unsigned k = 0; k < off; k++) first = first << 8 | d[at + 3 + k];
        for (unsigned k = 0; k < off; k++) last = (k ? last << 8 : 0) | d[at + 3 + off + k];
        at += 3 + (n + 1) * off - 1;
        if (last < first || at + last > end) return -1;
        for (unsigned k = at + first; k + 1 < at + last; k++) if (d[k] == 12 && d[k + 1] == 30) return -1;
        f.cff = 1;
    }
    f.used = calloc(f.count + 1, 1);
    f.letter = calloc(f.count + 1, sizeof(unsigned));
    f.width = calloc(f.count + 1, sizeof(unsigned short));
    if (!f.used || !f.letter || !f.width) {
        free(f.used), free(f.letter), free(f.width);
        return -1;
    }
    o->font[o->fonts] = f;
    return o->fonts++;
}

void pdfout_glyph(PdfOut *o, int font, unsigned g, unsigned letter, double advance, double x, double y, double size, unsigned color) {
    if (font < 0 || font >= o->fonts || g >= o->font[font].count || color >> 24 == 255 || !(size > 0)) return;
    OutFont *f = &o->font[font];
    if (!f->used[g]) f->width[g] = (unsigned short)(advance < 0 ? 0 : advance > 60000 ? 60000 : advance + 0.5);
    f->used[g] = 1;
    if (!f->letter[g]) f->letter[g] = letter;
    double off = x - o->row_x;
    int goes_on = o->in_text && o->row_font == font && o->row_size == size && o->row_color == color && o->row_y == y && off > -size * 3 && off < size * 40;
    if (!goes_on) {
        end_text(o);
        set_fill(o, color);
        putf(&o->page, "BT /F%d ", font);
        num(&o->page, size), put(&o->page, "Tf ", 3);
        num(&o->page, x), num(&o->page, o->h - y);
        put(&o->page, "Td [<", 5);
        o->in_text = 1;
        o->row_font = font, o->row_size = size, o->row_color = color, o->row_y = y, o->row_x = x;
    } else if (off > size * 0.002 || off < -size * 0.002) {
        double by = -off / size * 1000;
        int whole = (int)(by < 0 ? by - 0.5 : by + 0.5);
        putf(&o->page, ">%d<", whole);
        o->row_x -= whole * size / 1000;
    }
    putf(&o->page, "%04X", g);
    o->row_x += f->width[g] * size / 1000;
}

static int face_of(int style) { return (style & 3) == PDFOUT_SERIF ? FACE_SERIF : (style & 3) == PDFOUT_MONO ? FACE_MONO : FACE_SANS; }

double pdfout_text(PdfOut *o, double x, double y, const char *text, int len, int style, double size, unsigned color) {
    if (len < 0) len = (int)strlen(text);
    return font_to_pdf(o, x, y, text, len, face_of(style), !!(style & PDFOUT_BOLD), !!(style & PDFOUT_ITALIC), size, color, NULL) - x;
}
double pdfout_text_width(const char *text, int len, int style, double size) {
    if (len < 0) len = (int)strlen(text);
    return (double)font_width64(face_of(style), !!(style & PDFOUT_BOLD), !!(style & PDFOUT_ITALIC), 64 * 64, text, len) / 4096 * size;
}
int pdfout_text_break(const char *text, int len, double room, int style, double size) {
    if (len < 0) len = (int)strlen(text);
    Font *f = font_get(face_of(style), !!(style & PDFOUT_BOLD), !!(style & PDFOUT_ITALIC));
    int space = 0, i = 0;
    double w = 0;
    while (f && i < len) {
        unsigned code, g, adv;
        int was = i;
        const Font *used = font_next_glyph(f, text, len, &i, &code, &g, &adv);
        w += (double)adv / used->units * size;
        if (code == ' ') space = i;
        else if (w > room) return space ? space : was ? was : i;
    }
    return len;
}

/* The font again with only the letters that are used: the others are there,
   but empty. */
static void put_font(PdfOut *o, OutFont *f, int index) {
    const unsigned char *d = f->d;
    int file = new_object(o), about = new_object(o), inner = new_object(o), names = new_object(o);
    unsigned size, head = table_at(d, f->len, "head", &size), units = head && size >= 54 ? wf_u16(d + head + 18) : 1000;
    if (!units) units = 1000;
    if (f->cff) {
        unsigned at = table_at(d, f->len, "CFF ", &size);
        put_stream(o, file, "/Subtype/CIDFontType0C", d + at, size, 0);
    } else {
        unsigned loca_size, glyf_size, loca = table_at(d, f->len, "loca", &loca_size), glyf = table_at(d, f->len, "glyf", &glyf_size);
        int wide = head && wf_u16(d + head + 50);
        unsigned have = loca_size / (wide ? 4 : 2);
#define PLACE(g) ((g) >= have ? 0 : wide ? wf_u32(d + loca + (g) * 4) : wf_u16(d + loca + (g) * 2) * 2)
        f->used[0] = 1;
        for (int again = 1, round = 0; again && round < 8; round++) { /* letters made of other letters */
            again = 0;
            for (unsigned g = 0; g < f->count; g++) {
                unsigned a = PLACE(g), b = PLACE(g + 1);
                if (!f->used[g] || b > glyf_size || b < a + 12 || !(d[glyf + a] & 0x80)) continue;
                for (unsigned p = glyf + a + 10, end = glyf + b; p + 4 <= end;) {
                    unsigned flags = wf_u16(d + p), of = wf_u16(d + p + 2);
                    if (of < f->count && !f->used[of]) f->used[of] = 1, again = 1;
                    p += 4 + (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 0x40 ? 4 : flags & 0x80 ? 8 : 0);
                    if (!(flags & 0x20)) break;
                }
            }
        }
        Buf glyphs = {0}, places = {0}, all = {0};
        for (unsigned g = 0; g <= f->count; g++) {
            unsigned char at[4];
            wf_put32(at, (unsigned)glyphs.len);
            put(&places, at, 4);
            unsigned a = PLACE(g), b = g < f->count ? PLACE(g + 1) : 0;
            if (g < f->count && f->used[g] && b > a && b <= glyf_size) {
                put(&glyphs, d + glyf + a, b - a);
                while (glyphs.len & 3) put(&glyphs, "", 1);
            }
        }
#undef PLACE
        static const char *const KEEP[] = {"cvt ", "fpgm", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "prep"};
        struct { const void *p; size_t n; int which; } t[9];
        unsigned count = 0;
        for (int i = 0; i < 9; i++) {
            unsigned at = table_at(d, f->len, KEEP[i], &size);
            t[count].which = i;
            if (i == 2) t[count].p = glyphs.p, t[count++].n = glyphs.len;
            else if (i == 6) t[count].p = places.p, t[count++].n = places.len;
            else if (at) t[count].p = d + at, t[count++].n = size;
        }
        unsigned char top[12] = {0, 1, 0, 0, 0, (unsigned char)count, 0, 128, 0, 3, (unsigned char)((count * 16 - 128) >> 8), (unsigned char)(count * 16 - 128)};
        put(&all, top, 12);
        size_t place = 12 + 16 * (size_t)count;
        for (unsigned i = 0; i < count; i++) {
            unsigned char e[16];
            unsigned sum = 0;
            const unsigned char *p = t[i].p;
            for (size_t k = 0; k < t[i].n; k++) sum += (unsigned)p[k] << (24 - 8 * (k & 3));
            memcpy(e, KEEP[t[i].which], 4);
            wf_put32(e + 4, sum), wf_put32(e + 8, (unsigned)place), wf_put32(e + 12, (unsigned)t[i].n);
            put(&all, e, 16);
            place += (t[i].n + 3) & ~(size_t)3;
        }
        for (unsigned i = 0; i < count; i++) {
            size_t from = all.len;
            put(&all, t[i].p, t[i].n);
            if (t[i].which == 3 && !all.bad) all.p[from + 50] = 0, all.p[from + 51] = 1; /* (places in four bytes) */
            while (all.len & 3) put(&all, "", 1);
        }
        if (glyphs.bad || places.bad || all.bad) o->file.bad = 1;
        char length[40];
        snprintf(length, sizeof(length), "/Length1 %llu", (unsigned long long)all.len);
        put_stream(o, file, length, all.p ? all.p : "", all.len, 0);
        free(glyphs.p), free(places.p), free(all.p);
    }
    unsigned hhea = table_at(d, f->len, "hhea", &size);
    int up = hhea && size >= 8 ? (short)wf_u16(d + hhea + 4) * 1000 / (int)units : 900, down = hhea && size >= 8 ? (short)wf_u16(d + hhea + 6) * 1000 / (int)units : -200, box[4] = {0, down, 1000, up};
    for (int i = 0; i < 4 && head; i++) box[i] = (short)wf_u16(d + head + 36 + i * 2) * 1000 / (int)units;
    begin_object(o, about);
    putf(&o->file, "<</Type/FontDescriptor/FontName/RDXAAA+F%d/Flags 4/FontBBox[%d %d %d %d]/ItalicAngle 0/Ascent %d/Descent %d/CapHeight %d/StemV 80/%s %d 0 R>>", index, box[0], box[1], box[2], box[3], up, down, up * 3 / 4,
         f->cff ? "FontFile3" : "FontFile2", file);
    end_object(o);
    begin_object(o, inner);
    putf(&o->file, "<</Type/Font/Subtype/CIDFontType%d/BaseFont/RDXAAA+F%d/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)/Supplement 0>>/FontDescriptor %d 0 R%s/DW 0/W[", f->cff ? 0 : 2, index, about, f->cff ? "" : "/CIDToGIDMap/Identity");
    for (unsigned g = 0; g < f->count; g++) {
        if (!f->used[g] || !f->width[g]) continue;
        putf(&o->file, "%u[", g);
        for (; g < f->count && f->used[g] && f->width[g]; g++) putf(&o->file, "%u ", f->width[g]);
        put(&o->file, "]", 1);
    }
    put(&o->file, "]>>", 3);
    end_object(o);
    /* Which letter each is, for finding and copying. */
    Buf map = {0};
    putf(&map, "/CIDInit/ProcSet findresource begin 12 dict begin begincmap/CMapName/RDX-UCS def/CMapType 2 def 1 begincodespacerange<0000><FFFF>endcodespacerange\n");
    unsigned left = 0, inside = 0;
    for (unsigned g = 0; g < f->count; g++) left += f->used[g] && f->letter[g];
    for (unsigned g = 0; g < f->count; g++) {
        unsigned c = f->letter[g];
        if (!f->used[g] || !c) continue;
        if (!inside) putf(&map, "%u beginbfchar\n", inside = left > 100 ? 100 : left);
        if (c >= 0x10000) putf(&map, "<%04X><%04X%04X>\n", g, 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 0x3FF));
        else putf(&map, "<%04X><%04X>\n", g, c);
        left--;
        if (!--inside) putf(&map, "endbfchar\n");
    }
    putf(&map, "endcmap end end");
    put_stream(o, names, "", map.p ? map.p : "", map.len, 0);
    free(map.p);
    f->object = new_object(o);
    begin_object(o, f->object);
    putf(&o->file, "<</Type/Font/Subtype/Type0/BaseFont/RDXAAA+F%d/Encoding/Identity-H/DescendantFonts[%d 0 R]/ToUnicode %d 0 R>>", index, inner, names);
    end_object(o);
}

/* ---------------------------------------------------------------- pictures */

static void place_picture(PdfOut *o, int object, double x, double y, double wide, double high) {
    end_text(o);
    if (o->fill_alpha) set_alpha(o, 0);
    put(&o->page, "q ", 2);
    num(&o->page, wide), put(&o->page, "0 0 ", 4), num(&o->page, high), num(&o->page, x), num(&o->page, o->h - y - high);
    putf(&o->page, "cm /X%d Do Q\n", object);
    putf(&o->xobjects, "/X%d %d 0 R", object, object);
}

void pdfout_picture(PdfOut *o, const unsigned *px, int stride, int w, int h, int alpha, double x, double y, double wide, double high) {
    if (w < 1 || h < 1 || !(wide > 0) || !(high > 0)) return;
    /* A row at a time: each byte less the one above it, or the one to its left. */
    size_t row = (size_t)w * 3 + 1;
    unsigned char *all = malloc(row * (size_t)h), *see = NULL;
    if (!all) {
        o->file.bad = 1;
        return;
    }
    int solid = 1, nothing = 1;
    for (int j = 0; alpha && j < h; j++) for (int i = 0; i < w; i++) solid &= px[(size_t)j * (size_t)stride + (size_t)i] >> 24 == 255, nothing &= px[(size_t)j * (size_t)stride + (size_t)i] >> 24 == 0;
    if (alpha && nothing) {
        free(all);
        return;
    }
    for (int j = 0; j < h; j++) {
        const unsigned *now = px + (size_t)j * (size_t)stride, *above = j ? now - stride : NULL;
        unsigned char *q = all + (size_t)j * row;
        int same_up = 0, same_left = 0;
        for (int i = 1; i < w; i++) same_up += above && now[i] == above[i], same_left += now[i] == now[i - 1];
        int up = above && same_up >= same_left;
        *q++ = up ? 2 : 1;
        for (int i = 0; i < w; i++) {
            unsigned v = now[i], base = up ? above[i] : i ? now[i - 1] : 0;
            for (int shift = 16; shift >= 0; shift -= 8) *q++ = (unsigned char)((v >> shift & 255) - (base >> shift & 255));
        }
    }
    int mask = 0;
    char dict[260];
    if (alpha && !solid && (see = malloc((size_t)w * (size_t)h))) {
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) see[(size_t)j * (size_t)w + (size_t)i] = (unsigned char)(px[(size_t)j * (size_t)stride + (size_t)i] >> 24);
        mask = new_object(o);
        snprintf(dict, sizeof(dict), "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceGray/BitsPerComponent 8", w, h);
        put_stream(o, mask, dict, see, (size_t)w * (size_t)h, 0);
        free(see);
    }
    int n = new_object(o), len = snprintf(dict, sizeof(dict), "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceRGB/BitsPerComponent 8/DecodeParms<</Predictor 15/Colors 3/Columns %d>>", w, h, w);
    if (mask) snprintf(dict + len, sizeof(dict) - (size_t)len, "/SMask %d 0 R", mask);
    put_stream(o, n, dict, all, row * (size_t)h, 0);
    free(all);
    place_picture(o, n, x, y, wide, high);
}

int pdfout_jpeg(PdfOut *o, const unsigned char *d, size_t len, double x, double y, double wide, double high) {
    int w = 0, h = 0, n = 0;
    if (len < 4 || d[0] != 0xFF || d[1] != 0xD8) return -1;
    for (size_t at = 2; at + 9 < len && d[at] == 0xFF;) {
        unsigned kind = d[at + 1], size = wf_u16(d + at + 2);
        if (kind == 0xFF) { at++; continue; }
        if (kind == 0xE1 && size > 8 && !memcmp(d + at + 4, "Exif", 4)) return -1; /* (it may have to be turned) */
        if (kind == 0xC0 || kind == 0xC1 || kind == 0xC2) {
            if (d[at + 4] != 8) return -1;
            h = (int)wf_u16(d + at + 5), w = (int)wf_u16(d + at + 7), n = d[at + 9];
            break;
        }
        if (kind == 0xDA) return -1;
        at += 2 + size;
    }
    if (w < 1 || h < 1 || (n != 1 && n != 3)) return -1;
    char dict[200];
    int object = new_object(o);
    snprintf(dict, sizeof(dict), "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/Device%s/BitsPerComponent 8/Filter/DCTDecode", w, h, n == 1 ? "Gray" : "RGB");
    put_stream(o, object, dict, d, len, 1);
    place_picture(o, object, x, y, wide, high);
    return 0;
}

/* ---------------------------------------------------------------- links, contents, the end */

void pdfout_link(PdfOut *o, double x, double y, double w, double h, const char *address) {
    int n = new_object(o);
    begin_object(o, n);
    put(&o->file, "<</Type/Annot/Subtype/Link/Border[0 0 0]/Rect[", 46);
    num(&o->file, x), num(&o->file, o->h - y - h), num(&o->file, x + w), num(&o->file, o->h - y);
    put(&o->file, "]/A<</S/URI/URI", 15);
    put(&o->file, "(", 1);
    for (const char *s = address; *s; s++) {
        if (*s == '(' || *s == ')' || *s == '\\') put(&o->file, "\\", 1);
        if ((unsigned char)*s > 32) put(&o->file, s, 1);
        else put(&o->file, "%20", 3);
    }
    put(&o->file, ")>>>>", 5);
    end_object(o);
    putf(&o->notes, "%d 0 R ", n);
}

void pdfout_heading(PdfOut *o, const char *title, int depth, double y) {
    if (o->headings == o->heading_room) {
        Heading *h = realloc(o->heading, sizeof(Heading) * (size_t)(o->heading_room = o->heading_room * 2 + 32));
        if (!h) return;
        o->heading = h;
    }
    int last = o->headings ? o->heading[o->headings - 1].depth : -1;
    o->heading[o->headings++] = (Heading){o->page_count - 1, depth > last + 1 ? last + 1 : depth < 0 ? 0 : depth, o->h - y, copy_of(title), 0};
}

static void put_headings(PdfOut *o, int top) {
    for (int i = 0; i < o->headings; i++) o->heading[i].object = new_object(o);
    int count = 0;
    for (int i = 0; i < o->headings; i++) {
        Heading *h = &o->heading[i];
        int parent = top, before = 0, after = 0, first = 0, last = 0, inside = 0;
        for (int k = i - 1; k >= 0 && o->heading[k].depth >= h->depth; k--) if (o->heading[k].depth == h->depth) { before = o->heading[k].object; break; }
        for (int k = i - 1; k >= 0; k--) if (o->heading[k].depth < h->depth) { parent = o->heading[k].object; break; }
        int k = i + 1;
        for (; k < o->headings && o->heading[k].depth > h->depth; k++) {
            if (o->heading[k].depth == h->depth + 1) last = o->heading[k].object, first = first ? first : last;
            inside++;
        }
        if (k < o->headings && o->heading[k].depth == h->depth) after = o->heading[k].object;
        begin_object(o, h->object);
        put(&o->file, "<</Title", 8);
        words(&o->file, h->title ? h->title : "");
        putf(&o->file, "/Parent %d 0 R/Dest[%d 0 R/XYZ 0 ", parent, o->pages[h->page]);
        num(&o->file, h->top), put(&o->file, "0]", 2);
        if (before) putf(&o->file, "/Prev %d 0 R", before);
        if (after) putf(&o->file, "/Next %d 0 R", after);
        if (first) putf(&o->file, "/First %d 0 R/Last %d 0 R/Count %d", first, last, inside);
        put(&o->file, ">>", 2);
        end_object(o);
        count++;
    }
    int first = o->heading[0].object, last = first;
    for (int i = 0; i < o->headings; i++) if (!o->heading[i].depth) last = o->heading[i].object;
    begin_object(o, top);
    putf(&o->file, "<</Type/Outlines/First %d 0 R/Last %d 0 R/Count %d>>", first, last, count);
    end_object(o);
}

void pdfout_free(PdfOut *o) {
    if (!o) return;
    for (int i = 0; i < o->fonts; i++) free(o->font[i].used), free(o->font[i].letter), free(o->font[i].width);
    for (int i = 0; i < o->headings; i++) free(o->heading[i].title);
    free(o->heading), free(o->file.p), free(o->page.p), free(o->xobjects.p), free(o->notes.p);
    free(o->at), free(o->pages), free(o->title), free(o->made_with), free(o);
}

int pdfout_save(PdfOut *o, const char *path) {
    if (!o->page_count) pdfout_page(o, 595, 842);
    end_page(o);
    int fonts = o->tree + 1, states = o->tree + 2, about = new_object(o), root = new_object(o), top = o->headings ? new_object(o) : 0;
    for (int i = 0; i < o->fonts; i++) put_font(o, &o->font[i], i);
    begin_object(o, fonts);
    put(&o->file, "<<", 2);
    for (int i = 0; i < o->fonts; i++) putf(&o->file, "/F%d %d 0 R", i, o->font[i].object);
    put(&o->file, ">>", 2);
    end_object(o);
    begin_object(o, states);
    put(&o->file, "<<", 2);
    o->alpha_used[0] |= 1;
    for (int t = 0; t < 256; t++) {
        if (!(o->alpha_used[t >> 3] >> (t & 7) & 1)) continue;
        putf(&o->file, "/G%d<</ca ", t);
        num(&o->file, (255 - t) / 255.0), put(&o->file, "/CA ", 4), num(&o->file, (255 - t) / 255.0), put(&o->file, ">>", 2);
    }
    put(&o->file, ">>", 2);
    end_object(o);
    begin_object(o, o->tree);
    putf(&o->file, "<</Type/Pages/Count %d/Kids[", o->page_count);
    for (int i = 0; i < o->page_count; i++) putf(&o->file, "%d 0 R ", o->pages[i]);
    put(&o->file, "]>>", 3);
    end_object(o);
    if (top) put_headings(o, top);
    begin_object(o, about);
    put(&o->file, "<<", 2);
    if (o->title && o->title[0]) put(&o->file, "/Title", 6), words(&o->file, o->title);
    put(&o->file, "/Creator", 8), words(&o->file, o->made_with ? o->made_with : "RDX"), put(&o->file, "/Producer(RDX)>>", 16);
    end_object(o);
    begin_object(o, root);
    putf(&o->file, "<</Type/Catalog/Pages %d 0 R", o->tree);
    if (top) putf(&o->file, "/Outlines %d 0 R/PageMode/UseOutlines", top);
    put(&o->file, ">>", 2);
    end_object(o);
    size_t start = o->file.len;
    if (!o->file.bad) {
        putf(&o->file, "xref\n0 %d\n0000000000 65535 f \n", o->objects + 1);
        for (int i = 1; i <= o->objects; i++) putf(&o->file, "%010llu 00000 n \n", (unsigned long long)o->at[i]);
        putf(&o->file, "trailer\n<</Size %d/Root %d 0 R/Info %d 0 R>>\nstartxref\n%llu\n%%%%EOF\n", o->objects + 1, root, about, (unsigned long long)start);
    }
    int result = o->file.bad || file_write(path, o->file.p, o->file.len) != 0 ? -1 : 0;
    pdfout_free(o);
    return result;
}
