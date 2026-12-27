/* cellfile.c - spreadsheets as files (see cells.h): .csv, and .xlsx, which is
   a zip archive with XML in it (ECMA-376). Kept both ways: values, formulas,
   number formats, bold, italic, underlined, colours, borders, alignment,
   widths, joined cells, frozen rows, names, charts. What else there is in a
   file is not kept; b->lost says what. */
#include "cells.h"
#include "fileops.h"
#include "numbers.h"
#include "libc/math.h"
#include "xml.h"
#include "zipfile.h"

/* ---------------------------------------------------------------- csv */

static int all_utf8(const char *s, size_t len) {
    for (size_t i = 0; i < len;) {
        unsigned c;
        int n = utf8_get(s + i, (i64)(len - i), &c);
        if (c == 0xFFFD && n == 1) return 0;
        i += (size_t)n;
    }
    return 1;
}
/* A file of 16 bits a letter, or of an old Windows, as UTF-8. NULL: it is UTF-8. */
static char *text_as_utf8(const char *d, size_t *len) {
    const unsigned char *p = (const unsigned char *)d;
    size_t n = *len, k = 0;
    int wide = n >= 2 && p[0] == 0xFF && p[1] == 0xFE ? 1 : n >= 2 && p[0] == 0xFE && p[1] == 0xFF ? 2 : 0;
    if (!wide && all_utf8(d, n)) return NULL;
    char *out = malloc(n * 3 + 4);
    if (!out) return NULL;
    for (size_t i = wide ? 2 : 0; i + (wide ? 1 : 0) < n; i += wide ? 2 : 1) {
        unsigned c = !wide ? p[i] : wide == 1 ? p[i] | (unsigned)p[i + 1] << 8 : p[i + 1] | (unsigned)p[i] << 8;
        if (wide && c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            unsigned e = wide == 1 ? p[i + 2] | (unsigned)p[i + 3] << 8 : p[i + 3] | (unsigned)p[i + 2] << 8;
            if (e >= 0xDC00 && e < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (e - 0xDC00), i += 2;
        }
        if (c) k += (size_t)utf8_put(out + k, c);
    }
    out[k] = 0, *len = k;
    return out;
}

/* Which character is between the fields: the one that is there equally often in every line. */
static char separator_of(const char *s, size_t len) {
    static const char TRY[] = ",;\t|";
    int best = 0, points = -1;
    if (len > 4 && !strncasecmp(s, "sep=", 4)) return s[4];
    for (int t = 0; t < 4; t++) {
        int quote = 0, n = 0, first = -1, same = 0, lines = 0;
        for (size_t i = 0; i <= len && lines < 20; i++) {
            char c = i < len ? s[i] : '\n';
            if (c == '"') quote = !quote;
            else if (c == TRY[t] && !quote) n++;
            else if (c == '\n' && !quote) {
                if (i == len && !n && lines) break;
                if (first < 0) first = n;
                same += n == first && n > 0, lines++, n = 0;
            }
        }
        int p = first > 0 ? same * 100 / (lines ? lines : 1) + (first > 20 ? 20 : first) : -1;
        if (p > points) points = p, best = t;
    }
    return TRY[best];
}

Book *book_from_csv(const char *data, size_t len, const char *name) {
    Book *b = book_new();
    if (!b) return NULL;
    char *own = text_as_utf8(data, &len);
    const char *s = own ? own : data;
    if (len >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) s += 3, len -= 3;
    char between = separator_of(s, len);
    size_t i = 0, room = 0;
    char *field = NULL;
    int row = 0, col = 0;
    if (len > 4 && !strncasecmp(s, "sep=", 4)) while (i < len && s[i++] != '\n') {}
    if (name && name[0]) {
        char t[32];
        snprintf(t, sizeof(t), "%s", name);
        utf8_trim(t);
        for (char *p = t; *p; p++) if (strchr("[]:*?/\\'", *p)) *p = ' ';
        if (t[0]) snprintf(b->sheets[0].name, sizeof(b->sheets[0].name), "%s", t);
    }
    while (i < len && row < SHEET_ROWS) {
        size_t n = 0;
        int quoted = s[i] == '"', inside = quoted;
        if (quoted) i++;
        for (; i < len; i++) {
            char c = s[i];
            if (inside && c == '"') { if (i + 1 < len && s[i + 1] == '"') i++; else { inside = 0; continue; } }
            else if (!inside && (c == between || c == '\n' || (c == '\r' && (i + 1 >= len || s[i + 1] == '\n' || !quoted)))) break;
            if (n + 2 > room) { char *p = realloc(field, room = room * 2 + 256); if (!p) goto out; field = p; }
            field[n++] = c;
        }
        if (n && col < SHEET_COLS) {
            field[n] = 0;
            double v;
            const char *f;
            const char *t = field + (field[0] == '-');
            size_t digits = 0;
            while (t[digits] >= '0' && t[digits] <= '9') digits++;
            /* Numbers that are none: 00123, +49 170..., the 20 digits of an account. */
            int text = (t[0] == '0' && digits > 1) || field[0] == '+' || digits > 15 || !number_read(field, &v, &f);
            if (quoted && !text && f) text = !format_is_date(f);
            if (text) cell_set_text(b, 0, row, col, field);
            else {
                cell_set_number(b, 0, row, col, v);
                if (f) {
                    CellStyle style = {.format = (short)book_format(b, f)};
                    cell_set_style(b, 0, row, col, book_style(b, &style));
                }
            }
        }
        if (i < len && s[i] == between) { i++, col++; if (i == len) break; continue; }
        if (i < len && s[i] == '\r') i++;
        if (i < len && s[i] == '\n') i++;
        row++, col = 0;
    }
out:
    free(field), free(own);
    b->changes = 0;
    return b;
}

char *book_to_csv(const Book *b, int sheet, char between, size_t *len) {
    const Sheet *s = &b->sheets[sheet];
    XmlOut o = {0};
    char *t = malloc(40000);
    int rows = 0, cols = 0;
    if (!t) return NULL;
    for (int c = 0; c < s->cols; c++) for (int r = 0; r < s->rows; r++) { const Cell *x = cell_at(s, r, c); if (x && x->v.kind != IS_EMPTY) { if (r >= rows) rows = r + 1; if (c >= cols) cols = c + 1; } }
    xml_put(&o, "");
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            const Cell *x = cell_at(s, r, c);
            if (c) xml_put(&o, "%c", between);
            if (x && x->v.kind == IS_NUMBER && !cell_style(b, x)->format) number_general(x->v.n, 15, t);
            else cell_shown(b, x, t, 40000, NULL);
            int quote = t[0] == ' ';
            for (const char *p = t; *p; p++) if (*p == between || *p == '"' || *p == '\n' || *p == '\r') quote = 1;
            if (!quote) { xml_put(&o, "%s", t); continue; }
            xml_put(&o, "\"");
            for (char *p = t, *q; *p; p = q) {
                for (q = p; *q && *q != '"';) q++;
                char was = *q;
                *q = 0;
                xml_put(&o, "%s%s", p, was ? "\"\"" : "");
                if (was) q++;
            }
            xml_put(&o, "\"");
        }
        xml_put(&o, "\r\n");
    }
    free(t);
    if (o.failed) { free(o.s); return NULL; }
    *len = o.len;
    return o.s;
}

/* ---------------------------------------------------------------- reading xlsx */

typedef struct { const unsigned char *zip; size_t len; Book *b; char **strings; int string_count; int *styles; int style_count; unsigned theme[12]; int themes; } Load;
typedef struct { char id[40], to[200]; } Link;

static void lose(Book *b, const char *what) {
    if (strstr(b->lost, what) || strlen(b->lost) + strlen(what) + 3 > sizeof(b->lost)) return;
    snprintf(b->lost + strlen(b->lost), sizeof(b->lost) - strlen(b->lost), "%s%s", b->lost[0] ? ", " : "", what);
}

/* "../charts/chart1.xml" as seen from "xl/drawings/drawing1.xml" */
static void path_from(const char *from, const char *to, char *out, size_t max) {
    char t[256];
    if (to[0] == '/') { snprintf(out, max, "%s", to + 1); return; }
    snprintf(t, sizeof(t), "%s", from);
    char *slash = strrchr(t, '/');
    if (slash) *slash = 0;
    else t[0] = 0;
    while (!strncmp(to, "../", 3)) { to += 3; if ((slash = strrchr(t, '/'))) *slash = 0; else t[0] = 0; }
    snprintf(out, max, "%s%s%s", t, t[0] ? "/" : "", to);
}
static int links_of(Load *l, const char *part, Link *links, int max) {
    char path[300], rels[300];
    snprintf(path, sizeof(path), "%s", part);
    char *slash = strrchr(path, '/');
    if (slash) *slash = 0;
    snprintf(rels, sizeof(rels), "%s%s_rels/%s.rels", slash ? path : "", slash ? "/" : "", slash ? slash + 1 : path);
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, rels, &len, 1 << 20);
    int n = 0;
    Xml x;
    if (!d) return 0;
    xml_begin(&x, d, len);
    for (int k; n < max && (k = xml_next(&x)) != XML_END;)
        if (k == XML_OPEN && xml_is(&x, "Relationship")) {
            char to[200];
            xml_attribute(&x, "Id", links[n].id, sizeof(links[n].id)), xml_attribute(&x, "Target", to, sizeof(to));
            path_from(part, to, links[n].to, sizeof(links[n].to));
            n++;
        }
    free(d);
    return n;
}
static const char *link_to(const Link *links, int n, const char *id) {
    for (int i = 0; i < n; i++) if (!strcmp(links[i].id, id)) return links[i].to;
    return NULL;
}

/* The text in an element (all its <t>), malloc'd; reads to the element's end. */
static char *text_in(Xml *x) {
    size_t len = 0, room = 0;
    char *out = NULL;
    int depth = x->depth, inside = 0;
    for (int k; (k = xml_next(x)) != XML_END;) {
        if (k == XML_CLOSE) { if (x->depth < depth) break; if (xml_is(x, "t")) inside = 0; continue; }
        if (k == XML_OPEN) { if (xml_is(x, "rPh")) xml_skip(x); else if (xml_is(x, "t")) inside = 1; continue; }
        if (!inside) continue;
        if (len + x->text_len + 1 > room) { char *p = realloc(out, room = (len + x->text_len) * 2 + 16); if (!p) break; out = p; }
        len += xml_plain(x->text, x->text_len, out + len);
    }
    if (!out && (out = malloc(1))) out[0] = 0;
    if (!out) return NULL;
    /* _x000D_ and the like: characters XML cannot have */
    char *to = out;
    for (char *p = out; *p; p++) {
        if (p[0] == '_' && p[1] == 'x' && strlen(p) >= 7 && p[6] == '_') {
            unsigned c = 0;
            int ok = 1;
            for (int i = 2; i < 6; i++) { int d = p[i] >= '0' && p[i] <= '9' ? p[i] - '0' : (p[i] | 32) >= 'a' && (p[i] | 32) <= 'f' ? (p[i] | 32) - 'a' + 10 : -1; if (d < 0) ok = 0; c = c * 16 + (unsigned)(d & 15); }
            if (ok && c == 0x5F) { *to++ = '_', p += 6; continue; }
            if (ok && c < 32) { if (c == 10 || c == 9) *to++ = (char)c; p += 6; continue; }
        }
        *to++ = *p;
    }
    *to = 0;
    return out;
}

static void load_strings(Load *l) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, "xl/sharedStrings.xml", &len, 0);
    int room = 0;
    Xml x;
    if (!d) return;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;)
        if (k == XML_OPEN && xml_is(&x, "si")) {
            if (l->string_count == room) { char **p = realloc(l->strings, sizeof(*p) * (size_t)(room = room * 2 + 256)); if (!p) break; l->strings = p; }
            if (!(l->strings[l->string_count] = text_in(&x))) break;
            l->string_count++;
        }
    free(d);
}

static unsigned hex(const char *s) {
    unsigned v = 0;
    for (; *s; s++) v = v * 16 + (unsigned)(*s >= '0' && *s <= '9' ? *s - '0' : ((*s | 32) - 'a' + 10) & 15);
    return v;
}
static unsigned tinted(unsigned c, double tint) { /* (lighter or darker, as the file asks for) */
    unsigned out = 0;
    for (int i = 0; i < 24; i += 8) {
        double v = c >> i & 255;
        v = tint < 0 ? v * (1 + tint) : v + (255 - v) * tint;
        out |= (unsigned)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5) << i;
    }
    return out;
}
static unsigned load_color(Load *l, const Xml *x) {
    static const unsigned OLD[] = {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF,
        0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080, 0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99, 0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696, 0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};
    char t[24];
    if (xml_attribute(x, "rgb", t, sizeof(t))) return COLOR_SET | (hex(t) & 0xFFFFFF);
    int i = xml_number(x, "theme", -1);
    if (i >= 0 && i < 12) {
        static const unsigned char SWAP[] = {1, 0, 3, 2, 4, 5, 6, 7, 8, 9, 10, 11}; /* (light and dark change places) */
        int used;
        double tint = xml_attribute(x, "tint", t, sizeof(t)) ? (t[0] == '-' ? -number_from_text(t + 1, (int)strlen(t) - 1, &used) : number_from_text(t, (int)strlen(t), &used)) : 0;
        return COLOR_SET | tinted(l->theme[SWAP[i]], tint);
    }
    i = xml_number(x, "indexed", -1);
    if (i >= 8 && i < 64) return COLOR_SET | OLD[i - 8];
    return i >= 0 && i < 8 ? COLOR_SET | OLD[i] : 0;
}

static void load_theme(Load *l) {
    static const unsigned USUAL[12] = {0x000000, 0xFFFFFF, 0x44546A, 0xE7E6E6, 0x4472C4, 0xED7D31, 0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47, 0x0563C1, 0x954F72};
    static const char *const NAMES[12] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
    memcpy(l->theme, USUAL, sizeof(USUAL));
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, "xl/theme/theme1.xml", &len, 4 << 20);
    if (!d) return;
    Xml x;
    int at = -1;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k == XML_CLOSE && xml_is(&x, "clrScheme")) break;
        if (k != XML_OPEN) continue;
        char t[24];
        for (int i = 0; i < 12; i++) if (xml_is(&x, NAMES[i])) at = i;
        if (at >= 0 && ((xml_is(&x, "srgbClr") && xml_attribute(&x, "val", t, sizeof(t))) || (xml_is(&x, "sysClr") && xml_attribute(&x, "lastClr", t, sizeof(t))))) l->theme[at] = hex(t) & 0xFFFFFF;
    }
    free(d);
}

static const char *usual_format(int id) {
    static const struct { int id; const char *code; } F[] = {{1, "0"}, {2, "0.00"}, {3, "#,##0"}, {4, "#,##0.00"}, {5, "$#,##0;-$#,##0"}, {6, "$#,##0;[Red]-$#,##0"}, {7, "$#,##0.00;-$#,##0.00"}, {8, "$#,##0.00;[Red]-$#,##0.00"}, {9, "0%"}, {10, "0.00%"}, {11, "0.00E+00"}, {12, "# ?/?"}, {13, "# ?\?/?\?"},
        {14, "m/d/yyyy"}, {15, "d-mmm-yy"}, {16, "d-mmm"}, {17, "mmm-yy"}, {18, "h:mm AM/PM"}, {19, "h:mm:ss AM/PM"}, {20, "h:mm"}, {21, "h:mm:ss"}, {22, "m/d/yyyy h:mm"}, {37, "#,##0 ;(#,##0)"}, {38, "#,##0 ;[Red](#,##0)"}, {39, "#,##0.00 ;(#,##0.00)"}, {40, "#,##0.00 ;[Red](#,##0.00)"},
        {41, "#,##0 ;(#,##0);\"-\" "}, {42, "$#,##0 ;($#,##0);$\"-\" "}, {43, "#,##0.00 ;(#,##0.00);\"-\" "}, {44, "$#,##0.00 ;($#,##0.00);$\"-\" "}, {45, "mm:ss"}, {46, "[h]:mm:ss"}, {47, "mm:ss.0"}, {48, "##0.0E+0"}, {49, "@"}};
    for (size_t i = 0; i < sizeof(F) / sizeof(F[0]); i++) if (F[i].id == id) return F[i].code;
    return "General";
}

static void load_styles(Load *l) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, "xl/styles.xml", &len, 0);
    if (!d) return;
    typedef struct { int id; short format; } Format;
    Format *formats = NULL;
    CellStyle *fonts = NULL, *fills = NULL, *borders = NULL;
    int nf = 0, nfonts = 0, nfills = 0, nborders = 0, in = 0; /* in: 1 fonts, 2 fills, 3 borders, 4 cellXfs */
    CellStyle now = {0};
    Xml x;
    char t[256];
#define GROW(list, n) ((n) % 64 ? 1 : (p = realloc(list, sizeof(*list) * (size_t)((n) + 64))) ? (list = p, 1) : 0)
    void *p;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k == XML_CLOSE) {
            if (xml_is(&x, "fonts") || xml_is(&x, "fills") || xml_is(&x, "borders") || xml_is(&x, "cellXfs")) in = 0;
            if (in == 1 && xml_is(&x, "font") && GROW(fonts, nfonts)) fonts[nfonts++] = now;
            if (in == 2 && xml_is(&x, "fill") && GROW(fills, nfills)) fills[nfills++] = now;
            if (in == 3 && xml_is(&x, "border") && GROW(borders, nborders)) borders[nborders++] = now;
            if (in == 4 && xml_is(&x, "xf") && GROW(l->styles, l->style_count)) l->styles[l->style_count++] = book_style(l->b, &now);
            continue;
        }
        if (k != XML_OPEN) continue;
        if (xml_is(&x, "numFmt") && nf < 30000 && xml_attribute(&x, "formatCode", t, sizeof(t)) && GROW(formats, nf)) formats[nf].id = xml_number(&x, "numFmtId", 0), formats[nf++].format = (short)book_format(l->b, t);
        else if (xml_is(&x, "fonts")) in = 1;
        else if (xml_is(&x, "fills")) in = 2;
        else if (xml_is(&x, "borders")) in = 3;
        else if (xml_is(&x, "cellXfs")) in = 4;
        else if (xml_is(&x, "dxfs")) xml_skip(&x);
        else if (in == 1) {
            int off = xml_attribute(&x, "val", t, sizeof(t)) && (!strcmp(t, "0") || !strcmp(t, "false") || !strcmp(t, "none"));
            if (xml_is(&x, "font")) memset(&now, 0, sizeof(now));
            if (xml_is(&x, "b")) now.bold = !off;
            if (xml_is(&x, "i")) now.italic = !off;
            if (xml_is(&x, "u")) now.underline = !off;
            if (xml_is(&x, "color")) { now.ink = load_color(l, &x); if (now.ink == COLOR_SET) now.ink = 0; }
        } else if (in == 2) {
            if (xml_is(&x, "fill")) memset(&now, 0, sizeof(now));
            if (xml_is(&x, "patternFill")) now.wrap = xml_attribute(&x, "patternType", t, sizeof(t)) && strcmp(t, "none") && strcmp(t, "gray125");
            if (xml_is(&x, "fgColor") && now.wrap) now.fill = load_color(l, &x);
        } else if (in == 3) {
            if (xml_is(&x, "border")) memset(&now, 0, sizeof(now));
            if (xml_attribute(&x, "style", t, sizeof(t)) && strcmp(t, "none")) now.edges |= xml_is(&x, "top") ? EDGE_TOP : xml_is(&x, "bottom") ? EDGE_BOTTOM : xml_is(&x, "left") || xml_is(&x, "start") ? EDGE_LEFT : xml_is(&x, "right") || xml_is(&x, "end") ? EDGE_RIGHT : 0;
        } else if (in == 4) {
            if (xml_is(&x, "xf")) {
                int font = xml_number(&x, "fontId", 0), fill = xml_number(&x, "fillId", 0), border = xml_number(&x, "borderId", 0), format = xml_number(&x, "numFmtId", 0), i;
                memset(&now, 0, sizeof(now));
                if (font >= 0 && font < nfonts) now = fonts[font];
                if (fill >= 0 && fill < nfills) now.fill = fills[fill].fill;
                if (border >= 0 && border < nborders) now.edges = borders[border].edges;
                for (i = 0; i < nf && formats[i].id != format;) i++;
                now.format = i < nf ? formats[i].format : (short)book_format(l->b, usual_format(format));
            }
            if (xml_is(&x, "alignment")) {
                if (xml_attribute(&x, "horizontal", t, sizeof(t))) now.align = !strcmp(t, "left") ? ALIGN_LEFT : !strcmp(t, "center") || !strcmp(t, "centerContinuous") ? ALIGN_MIDDLE : !strcmp(t, "right") ? ALIGN_RIGHT : 0;
                now.wrap = xml_number(&x, "wrapText", 0) != 0 || (xml_attribute(&x, "wrapText", t, sizeof(t)) && !strcmp(t, "true"));
            }
        }
    }
    free(formats), free(fonts), free(fills), free(borders), free(d);
}

/* "_xlfn.XLOOKUP(" is written for functions that came later: here they are like all others. */
static char *formula_plain(const char *text) {
    char *out = malloc(strlen(text) + 2), *to = out;
    if (!out) return NULL;
    *to++ = '=';
    for (int quote = 0; *text;) {
        if (*text == '"') quote = !quote;
        if (!quote && !strncmp(text, "_xlfn.", 6)) { text += 6; continue; }
        if (!quote && !strncmp(text, "_xlws.", 6)) { text += 6; continue; }
        *to++ = *text++;
    }
    *to = 0;
    return out;
}
static const char *const NEWER[] = {"XLOOKUP", "XMATCH", "IFS", "SWITCH", "MAXIFS", "MINIFS", "CONCAT", "TEXTJOIN", "IFNA", "ISFORMULA", "STDEV.S", "STDEV.P", "VAR.S", "VAR.P", "MODE.SNGL", "PERCENTILE.INC", "QUARTILE.INC", "RANK.EQ", "UNICHAR", "UNICODE", "DAYS", "ISOWEEKNUM", "CEILING.MATH", "FLOOR.MATH", "XOR"};
static char *formula_for_file(const char *text) {
    size_t room = strlen(text) * 3 + 16, k = 0;
    char *out = malloc(room);
    int quote = 0, braces = 0;
    if (!out) return NULL;
    if (*text == '=') text++;
    for (const char *p = text; *p;) {
        if (*p == '"') quote = !quote;
        if (!quote && *p == '{') braces++;
        if (!quote && *p == '}') braces--;
        int start = !quote && ((*p | 32) >= 'a' && (*p | 32) <= 'z') && (p == text || !((p[-1] | 32) >= 'a' && (p[-1] | 32) <= 'z') ) && (p == text || (p[-1] != '.' && p[-1] != '_' && !(p[-1] >= '0' && p[-1] <= '9')));
        size_t n = 0;
        for (size_t i = 0; start && i < sizeof(NEWER) / sizeof(NEWER[0]); i++) {
            size_t m = strlen(NEWER[i]);
            if (!strncasecmp(p, NEWER[i], m) && p[m] == '(') { memcpy(out + k, "_xlfn.", 6), k += 6, n = m; break; }
        }
        if (n) { memcpy(out + k, p, n), k += n, p += n; continue; }
        out[k++] = !quote && !braces && *p == ';' ? ',' : *p;
        p++;
    }
    out[k] = 0;
    return out;
}

static int place_read(const char *s, int *row, int *col) {
    CellArea a;
    if (!area_read(s, &a)) return 0;
    *row = a.row, *col = a.col;
    return 1;
}
static double number_of(const char *s) {
    int used;
    double n = number_from_text(s + (*s == '-'), (int)strlen(s) - (*s == '-'), &used);
    return *s == '-' ? -n : n;
}

static void load_chart(Load *l, int sheet, const char *path, CellChart *c) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, path, &len, 32 << 20);
    Xml x;
    if (!d) return;
    int in_f = 0, in_title = 0, any = 0, r0 = 0, c0 = 0, r1 = 0, c1 = 0;
    c->kind = -1;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        char t[256];
        if (k == XML_OPEN) {
            if (xml_is(&x, "barChart") || xml_is(&x, "bar3DChart")) c->kind = CHART_COLUMNS;
            if (xml_is(&x, "barDir") && xml_attribute(&x, "val", t, sizeof(t)) && !strcmp(t, "bar")) c->kind = CHART_BARS;
            if (xml_is(&x, "lineChart") || xml_is(&x, "line3DChart") || xml_is(&x, "areaChart")) c->kind = CHART_LINES;
            if (xml_is(&x, "pieChart") || xml_is(&x, "pie3DChart") || xml_is(&x, "doughnutChart")) c->kind = CHART_PIE;
            if (xml_is(&x, "scatterChart") || xml_is(&x, "bubbleChart")) c->kind = CHART_POINTS;
            if (xml_is(&x, "title") && c->kind < 0) in_title = 1; /* (later ones are the axes') */
            if (xml_is(&x, "f")) in_f = 1;
        } else if (k == XML_CLOSE) {
            if (xml_is(&x, "title")) in_title = 0;
            if (xml_is(&x, "f")) in_f = 0;
        } else if ((in_f || in_title) && x.text_len < sizeof(t)) {
            t[xml_plain(x.text, x.text_len, t)] = 0;
            if (in_title) {
                size_t n = strlen(c->title);
                const char *q = t;
                while (*q == ' ' || *q == '\n' || *q == '\t' || *q == '\r') q++;
                if (*q) snprintf(c->title + n, sizeof(c->title) - n, "%s", t), utf8_trim(c->title);
            } else {
                /* all that its rows and columns come from, as one area */
                char *mark = strrchr(t, '!');
                CellArea a;
                if (mark) {
                    *mark = 0;
                    char *name = t[0] == '\'' ? t + 1 : t;
                    if (t[0] == '\'' && mark > t + 1) mark[-1] = 0;
                    if (sheet_find(l->b, name, (int)strlen(name)) != sheet) continue;
                }
                if (!area_read(mark ? mark + 1 : t, &a)) continue;
                if (!any || a.row < r0) r0 = a.row;
                if (!any || a.col < c0) c0 = a.col;
                if (!any || a.row + a.rows > r1) r1 = a.row + a.rows;
                if (!any || a.col + a.cols > c1) c1 = a.col + a.cols;
                any = 1;
            }
        }
    }
    free(d);
    c->from = (CellArea){r0, c0, r1 - r0, c1 - c0};
    if (!any || c->kind < 0) c->kind = -1;
}

static void load_drawing(Load *l, int sheet, const char *path) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, path, &len, 8 << 20);
    Link links[64];
    Xml x;
    if (!d) return;
    int n = links_of(l, path, links, 64), in = 0, what = 0, from[2] = {0}, to[2] = {0}, w = 0, h = 0;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        char t[64];
        if (k == XML_OPEN) {
            if (xml_is(&x, "twoCellAnchor") || xml_is(&x, "oneCellAnchor")) memset(from, 0, sizeof(from)), memset(to, 0, sizeof(to)), w = h = 0;
            if (xml_is(&x, "from")) in = 1;
            if (xml_is(&x, "to")) in = 2;
            if (xml_is(&x, "ext") && !w) w = xml_number(&x, "cx", 0) / 9525, h = xml_number(&x, "cy", 0) / 9525;
            if (xml_is(&x, "pic") || xml_is(&x, "sp")) lose(l->b, "pictures and shapes");
            what = xml_is(&x, "row") ? 1 : xml_is(&x, "col") ? 2 : 0;
            if (xml_is(&x, "chart") && xml_attribute(&x, "r:id", t, sizeof(t))) {
                const char *target = link_to(links, n, t);
                Sheet *s = &l->b->sheets[sheet];
                CellChart c = {.row = from[0], .col = from[1]};
                if (to[0] > from[0] && to[1] > from[1]) w = (to[1] - from[1]) * 72, h = (to[0] - from[0]) * 20;
                c.w = w < 120 ? 480 : w > 2000 ? 2000 : w, c.h = h < 80 ? 288 : h > 2000 ? 2000 : h;
                if (target) load_chart(l, sheet, target, &c);
                else c.kind = -1;
                CellChart *p = c.kind < 0 || s->chart_count >= 100 ? NULL : realloc(s->charts, sizeof(c) * (size_t)(s->chart_count + 1));
                if (p) s->charts = p, p[s->chart_count++] = c;
                else lose(l->b, "some charts");
            }
        } else if (k == XML_CLOSE) {
            if (xml_is(&x, "from") || xml_is(&x, "to")) in = 0;
            what = 0;
        } else if (in && what && x.text_len < 16) {
            t[xml_plain(x.text, x.text_len, t)] = 0;
            int v = atoi(t);
            (in == 1 ? from : to)[what - 1] = v < 0 ? 0 : v;
        }
    }
    free(d);
}

static void load_sheet(Load *l, int sheet, const char *path) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, path, &len, 0);
    if (!d) return;
    typedef struct { char *text; int row, col; } Shared;
    Shared *shared = NULL;
    int shared_room = 0, row = -1, col = -1, style = 0;
    Book *b = l->b;
    char type = 'n', t[300], *formula = NULL, *value = NULL, *inline_text = NULL;
    Xml x;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        Sheet *s = &b->sheets[sheet];
        if (k == XML_OPEN) {
            if (xml_is(&x, "row")) {
                row = xml_number(&x, "r", row + 2) - 1, col = -1;
                if (xml_number(&x, "customHeight", 0) && xml_attribute(&x, "ht", t, sizeof(t))) sheet_set_height(s, row, (int)(number_of(t) * 4 / 3 + 0.5));
            } else if (xml_is(&x, "c")) {
                int r = row, c = col + 1;
                if (xml_attribute(&x, "r", t, sizeof(t)) && place_read(t, &r, &c)) row = r;
                col = c, style = xml_number(&x, "s", 0);
                type = 'n';
                if (xml_attribute(&x, "t", t, sizeof(t))) type = !strcmp(t, "s") ? 's' : !strcmp(t, "str") ? 't' : !strcmp(t, "inlineStr") ? 'i' : t[0];
                free(formula), free(value), free(inline_text), formula = value = inline_text = NULL;
            } else if (xml_is(&x, "f") || xml_is(&x, "v")) {
                int is_f = xml_is(&x, "f"), si = is_f ? xml_number(&x, "si", -1) : -1, depth = x.depth;
                char **to = is_f ? &formula : &value;
                size_t n = 0;
                for (int j; (j = xml_next(&x)) != XML_END && !(j == XML_CLOSE && x.depth < depth);)
                    if (j == XML_TEXT) {
                        char *p = realloc(*to, n + x.text_len + 1);
                        if (p) *to = p, n += xml_plain(x.text, x.text_len, p + n);
                    }
                if (si >= 0 && si < 1000000 && row >= 0 && col >= 0) { /* the same formula for many cells: written once */
                    if (si >= shared_room) {
                        Shared *p = realloc(shared, sizeof(*p) * (size_t)(si + 64));
                        if (p) memset(p + shared_room, 0, sizeof(*p) * (size_t)(si + 64 - shared_room)), shared = p, shared_room = si + 64;
                    }
                    if (si < shared_room && formula && formula[0]) {
                        free(shared[si].text);
                        shared[si] = (Shared){malloc(strlen(formula) + 1), row, col};
                        if (shared[si].text) strcpy(shared[si].text, formula);
                    } else if (si < shared_room && shared[si].text) {
                        free(formula);
                        if (!(formula = formula_moved(shared[si].text, row - shared[si].row, col - shared[si].col)) && (formula = malloc(strlen(shared[si].text) + 1))) strcpy(formula, shared[si].text);
                    }
                }
            } else if (xml_is(&x, "is")) free(inline_text), inline_text = text_in(&x);
            else if (xml_is(&x, "col")) {
                int from = xml_number(&x, "min", 1), to = xml_number(&x, "max", 1);
                if (xml_attribute(&x, "width", t, sizeof(t))) for (int c = from; c <= to && c <= from + 1000 && (to < SHEET_COLS || c <= 100); c++) sheet_set_width(s, c - 1, (int)(number_of(t) * 7 + 5));
            } else if (xml_is(&x, "mergeCell")) {
                CellArea a;
                if (xml_attribute(&x, "ref", t, sizeof(t)) && area_read(t, &a) && s->merged_count < 100000) sheet_merge(b, sheet, a, 1);
            } else if (xml_is(&x, "pane")) {
                char state[16];
                xml_attribute(&x, "state", state, sizeof(state));
                if (!strncmp(state, "frozen", 6)) {
                    s->freeze_cols = xml_number(&x, "xSplit", 0), s->freeze_rows = xml_number(&x, "ySplit", 0);
                    if (s->freeze_cols < 0 || s->freeze_cols > 100) s->freeze_cols = 0;
                    if (s->freeze_rows < 0 || s->freeze_rows > 100) s->freeze_rows = 0;
                }
            } else if (xml_is(&x, "drawing")) {
                Link links[32];
                int n = links_of(l, path, links, 32);
                const char *to = xml_attribute(&x, "r:id", t, sizeof(t)) ? link_to(links, n, t) : NULL;
                if (to) load_drawing(l, sheet, to);
            } else if (xml_is(&x, "conditionalFormatting")) lose(b, "colours that depend on values"), xml_skip(&x);
            else if (xml_is(&x, "dataValidations")) lose(b, "rules for what may be typed"), xml_skip(&x);
            else if (xml_is(&x, "legacyDrawing")) lose(b, "comments");
            else if (xml_is(&x, "hyperlinks")) lose(b, "links"), xml_skip(&x);
            else if (xml_is(&x, "tableParts")) lose(b, "tables' looks"), xml_skip(&x);
            else if (xml_is(&x, "autoFilter")) lose(b, "filters"), xml_skip(&x);
        } else if (k == XML_CLOSE && xml_is(&x, "c")) {
            if (row < 0 || col < 0 || row >= SHEET_ROWS || col >= SHEET_COLS) continue;
            CellValue v = {0};
            char *text = value ? value : NULL;
            if (type == 's' && text) { int i = atoi(text); if (i >= 0 && i < l->string_count) v = (CellValue){.kind = IS_TEXT, .text = l->strings[i]}; }
            else if (type == 'i' && inline_text) v = (CellValue){.kind = IS_TEXT, .text = inline_text};
            else if (type == 't' && text) v = (CellValue){.kind = IS_TEXT, .text = text};
            else if (type == 'b' && text) v = (CellValue){.kind = IS_BOOL, .n = text[0] == '1' || text[0] == 't'};
            else if (type == 'e' && text) { v = (CellValue){.kind = IS_ERROR, .error = ERR_VALUE}; for (int i = 1; i < ERR_COUNT; i++) if (!strcmp(CELL_ERRORS[i], text)) v.error = i; }
            else if (type == 'n' && text && text[0]) v = (CellValue){.kind = IS_NUMBER, .n = number_of(text)};
            if (v.kind == IS_TEXT && !v.text[0] && !formula) v = (CellValue){0};
            char *plain = formula && formula[0] ? formula_plain(formula) : NULL;
            if (plain) {
                cell_set_formula(b, sheet, row, col, plain);
                Cell *c = cell_at(&b->sheets[sheet], row, col);
                if (c && !c->f && v.kind != IS_EMPTY) { /* not known here: what the file says it gives */
                    c->kept = 1, c->v = v;
                    if (v.kind == IS_TEXT && (c->v.text = malloc(strlen(v.text) + 1))) strcpy(c->v.text, v.text);
                    else if (v.kind == IS_TEXT) c->v = (CellValue){0};
                    snprintf(b->trouble, sizeof(b->trouble), "Some formulas are not known here: they keep what they gave last.");
                }
            } else if (v.kind != IS_EMPTY) cell_set_value(b, sheet, row, col, &v);
            free(plain);
            if (style > 0 && style < l->style_count && l->styles[style]) cell_set_style(b, sheet, row, col, l->styles[style]);
            free(formula), free(value), free(inline_text), formula = value = inline_text = NULL;
        }
    }
    for (int i = 0; i < shared_room; i++) free(shared[i].text);
    free(shared), free(formula), free(value), free(inline_text), free(d);
}

Book *book_from_xlsx(const unsigned char *data, size_t len, const char **why) {
    Load l = {.zip = data, .len = len};
    size_t n;
    int files = zip_count(data, len);
    *why = "This is no spreadsheet, or it is damaged.";
    if (len > 8 && !memcmp(data, "\xD0\xCF\x11\xE0", 4)) { *why = "This is a file of the old kind (.xls) or one with a password: it cannot be read here."; return NULL; }
    if (files < 0) return NULL;
    static Link links[1024];
    char (*parts)[200] = calloc(1024, 200);
    unsigned char *d = zip_get(data, len, "xl/workbook.xml", &n, 0);
    Book *b = book_new();
    if (!d || !b || !parts) { free(d), free(parts), book_free(b); return NULL; }
    l.b = b;
    int link_count = links_of(&l, "xl/workbook.xml", links, 1024), sheets = 0;
    Xml x;
    char t[300], name[64];
    xml_begin(&x, d, n);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k != XML_OPEN) continue;
        if (xml_is(&x, "workbookPr")) b->from_1904 = xml_attribute(&x, "date1904", t, sizeof(t)) && (t[0] == '1' || t[0] == 't');
        if (xml_is(&x, "sheet") && sheets < 1024) {
            xml_attribute(&x, "name", name, sizeof(name));
            const char *to = xml_attribute(&x, "r:id", t, sizeof(t)) ? link_to(links, link_count, t) : NULL;
            if (!to || strstr(to, "chartsheet")) { lose(b, "a sheet of another kind"); continue; }
            if (!sheets) snprintf(b->sheets[0].name, sizeof(b->sheets[0].name), "%s", name);
            else if (sheet_add(b, name, sheets) < 0) break;
            b->sheets[sheets].hidden = xml_attribute(&x, "state", t, sizeof(t)) && strcmp(t, "visible");
            snprintf(parts[sheets++], 200, "%s", to);
        }
        if (xml_is(&x, "definedName") && xml_attribute(&x, "name", name, sizeof(name)) && strncmp(name, "_xlnm.", 6)) {
            int hidden = xml_number(&x, "hidden", 0);
            if (xml_next(&x) != XML_TEXT || hidden) continue;
            void *p = realloc(b->names, sizeof(*b->names) * (size_t)(b->name_count + 1));
            char *means = malloc(x.text_len + 1);
            if (!p || !means) { if (p) b->names = p; free(means); break; }
            b->names = p;
            xml_plain(x.text, x.text_len, means);
            memcpy(b->names[b->name_count].name, name, sizeof(name));
            b->names[b->name_count++].means = means;
        }
    }
    free(d);
    if (!sheets) { free(parts), book_free(b); return NULL; }
    for (int i = 0; i < files && i < 5000; i++) {
        char f[256];
        if (zip_name(data, len, i, f) != 0) break;
        if (strstr(f, "vbaProject")) lose(b, "macros");
        if (strstr(f, "pivotTable")) lose(b, "pivot tables");
    }
    load_theme(&l), load_strings(&l), load_styles(&l);
    for (int i = 0; i < sheets; i++) load_sheet(&l, i, parts[i]);
    for (int i = 0; i < l.string_count; i++) free(l.strings[i]);
    free(l.strings), free(l.styles), free(parts);
    int seen = 0;
    for (int i = 0; i < b->count; i++) seen |= !b->sheets[i].hidden;
    if (!seen) b->sheets[0].hidden = 0;
    book_work_out(b);
    b->changes = 0;
    return b;
}

/* ---------------------------------------------------------------- writing xlsx */

#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define MAIN "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
#define DOCS "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define PACK "http://schemas.openxmlformats.org/package/2006/"
#define DRAW "http://schemas.openxmlformats.org/drawingml/2006/"

static void add_part(ZipOut *z, const char *name, XmlOut *o) {
    if (o->failed) z->failed = 1;
    else zip_put(z, name, o->s, o->len);
    free(o->s);
    memset(o, 0, sizeof(*o));
}

static void save_styles(ZipOut *z, const Book *b) {
    XmlOut o = {0};
    xml_put(&o, HEAD "<styleSheet xmlns=\"" MAIN "\"><numFmts count=\"%d\">", b->format_count);
    for (int i = 0; i < b->format_count; i++) xml_put(&o, "<numFmt numFmtId=\"%d\" formatCode=\"", 164 + i), xml_escaped(&o, b->formats[i]), xml_put(&o, "\"/>");
    xml_put(&o, "</numFmts><fonts count=\"%d\">", b->style_count);
    for (int i = 0; i < b->style_count; i++) {
        const CellStyle *s = &b->styles[i];
        xml_put(&o, "<font>%s%s%s<sz val=\"11\"/>", s->bold ? "<b/>" : "", s->italic ? "<i/>" : "", s->underline ? "<u/>" : "");
        if (s->ink) xml_put(&o, "<color rgb=\"FF%06X\"/>", s->ink & 0xFFFFFF);
        xml_put(&o, "<name val=\"Calibri\"/><family val=\"2\"/></font>");
    }
    xml_put(&o, "</fonts><fills count=\"%d\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>", b->style_count + 2);
    for (int i = 0; i < b->style_count; i++)
        if (b->styles[i].fill) xml_put(&o, "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF%06X\"/><bgColor indexed=\"64\"/></patternFill></fill>", b->styles[i].fill & 0xFFFFFF);
        else xml_put(&o, "<fill><patternFill patternType=\"none\"/></fill>");
    xml_put(&o, "</fills><borders count=\"16\">");
    for (int i = 0; i < 16; i++) {
        static const struct { int bit; const char *name; } E[] = {{EDGE_LEFT, "left"}, {EDGE_RIGHT, "right"}, {EDGE_TOP, "top"}, {EDGE_BOTTOM, "bottom"}};
        xml_put(&o, "<border>");
        for (int k = 0; k < 4; k++) xml_put(&o, i & E[k].bit ? "<%s style=\"thin\"><color auto=\"1\"/></%s>" : "<%s/>", E[k].name, E[k].name);
        xml_put(&o, "<diagonal/></border>");
    }
    xml_put(&o, "</borders><cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"%d\">", b->style_count);
    for (int i = 0; i < b->style_count; i++) {
        const CellStyle *s = &b->styles[i];
        static const char *const A[] = {"", " horizontal=\"left\"", " horizontal=\"center\"", " horizontal=\"right\""};
        xml_put(&o, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"%d\" xfId=\"0\" applyNumberFormat=\"1\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\" applyAlignment=\"1\">", s->format ? 164 + s->format : 0, i, s->fill ? i + 2 : 0, s->edges & 15);
        if (s->align || s->wrap) xml_put(&o, "<alignment%s%s/>", A[s->align & 3], s->wrap ? " wrapText=\"1\"" : "");
        xml_put(&o, "</xf>");
    }
    xml_put(&o, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>");
    add_part(z, "xl/styles.xml", &o);
}

static void put_ref(XmlOut *o, const Sheet *s, int r0, int c0, int r1, int c1) {
    char a[8], b[8], name[160];
    int k = 0;
    for (const char *p = s->name; *p; p++) { name[k++] = *p; if (*p == '\'') name[k++] = *p; }
    name[k] = 0;
    column_name(c0, a), column_name(c1, b);
    xml_put(o, "'"), xml_escaped(o, name), xml_put(o, "'!$%s$%d", a, r0 + 1);
    if (r0 != r1 || c0 != c1) xml_put(o, ":$%s$%d", b, r1 + 1);
}

/* The chart's names and numbers, also as they are now, for programs that only show them. */
static void save_chart(ZipOut *z, const Book *b, const Sheet *s, const CellChart *c, const char *name) {
    XmlOut o = {0};
    ChartData d;
    char t[300];
    if (chart_data(b, s, c, &d) != 0) memset(&d, 0, sizeof(d));
    static const char *const OPEN[] = {"<c:barChart><c:barDir val=\"col\"/><c:grouping val=\"clustered\"/><c:varyColors val=\"0\"/>", "<c:barChart><c:barDir val=\"bar\"/><c:grouping val=\"clustered\"/><c:varyColors val=\"0\"/>",
        "<c:lineChart><c:grouping val=\"standard\"/><c:varyColors val=\"0\"/>", "<c:pieChart><c:varyColors val=\"1\"/>", "<c:scatterChart><c:scatterStyle val=\"lineMarker\"/><c:varyColors val=\"0\"/>"};
    xml_put(&o, HEAD "<c:chartSpace xmlns:c=\"" DRAW "chart\" xmlns:a=\"" DRAW "main\" xmlns:r=\"" DOCS "\"><c:chart>");
    if (c->title[0]) xml_put(&o, "<c:title><c:tx><c:rich><a:bodyPr/><a:p><a:r><a:rPr lang=\"en-US\"/><a:t>"), xml_escaped(&o, c->title), xml_put(&o, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
    xml_put(&o, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/>%s", !c->title[0], OPEN[c->kind]);
    int points = c->kind == CHART_POINTS;
    for (int i = 0; i < d.series; i++) {
        int line = d.first + i;
        xml_put(&o, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", i, i);
        if (d.named) {
            xml_put(&o, "<c:tx><c:strRef><c:f>");
            if (d.by_rows) put_ref(&o, s, line, c->from.col, line, c->from.col);
            else put_ref(&o, s, c->from.row, line, c->from.row, line);
            xml_put(&o, "</c:f></c:strRef></c:tx>");
        }
        if (points) xml_put(&o, "<c:spPr><a:ln w=\"19050\"><a:noFill/></a:ln></c:spPr>");
        for (int part = !d.labelled; part < 2; part++) {
            const char *tag = part ? (points ? "yVal" : "val") : (points ? "xVal" : "cat");
            int from = part ? line : d.by_rows ? c->from.row : c->from.col, text = !part && !points;
            xml_put(&o, "<c:%s><c:%s><c:f>", tag, text ? "strRef" : "numRef");
            if (d.by_rows) put_ref(&o, s, from, d.start, from, d.start + d.count - 1);
            else put_ref(&o, s, d.start, from, d.start + d.count - 1, from);
            xml_put(&o, "</c:f><c:%s><c:ptCount val=\"%d\"/>", text ? "strCache" : "numCache", d.count);
            for (int k = 0; k < d.count; k++) {
                const Cell *cell = d.by_rows ? cell_at(s, from, d.start + k) : cell_at(s, d.start + k, from);
                if (!cell || (!text && cell->v.kind != IS_NUMBER)) continue;
                if (text) cell_shown(b, cell, t, sizeof(t), NULL);
                else number_general(cell->v.n, 17, t);
                xml_put(&o, "<c:pt idx=\"%d\"><c:v>", k), xml_escaped(&o, t), xml_put(&o, "</c:v></c:pt>");
            }
            xml_put(&o, "</c:%s></c:%s></c:%s>", text ? "strCache" : "numCache", text ? "strRef" : "numRef", tag);
        }
        xml_put(&o, "</c:ser>");
    }
    if (c->kind == CHART_LINES) xml_put(&o, "<c:marker val=\"1\"/>");
    if (c->kind == CHART_PIE) xml_put(&o, "</c:pieChart>");
    else {
        static const char *const CLOSE[] = {"</c:barChart>", "</c:barChart>", "</c:lineChart>", "", "</c:scatterChart>"};
        int lying = c->kind == CHART_BARS;
        xml_put(&o, "<c:axId val=\"111\"/><c:axId val=\"222\"/>%s", CLOSE[c->kind]);
        xml_put(&o, "<c:%s><c:axId val=\"111\"/><c:scaling><c:orientation val=\"%s\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/><c:crossAx val=\"222\"/></c:%s>", points ? "valAx" : "catAx", lying ? "maxMin" : "minMax", lying ? "l" : "b", points ? "valAx" : "catAx");
        xml_put(&o, "<c:valAx><c:axId val=\"222\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/><c:majorGridlines/><c:crossAx val=\"111\"/></c:valAx>", lying ? "b" : "l");
    }
    xml_put(&o, "</c:plotArea>%s<c:plotVisOnly val=\"1\"/></c:chart></c:chartSpace>", d.series > 1 || c->kind == CHART_PIE ? "<c:legend><c:legendPos val=\"r\"/><c:overlay val=\"0\"/></c:legend>" : "");
    chart_data_free(&d);
    add_part(z, name, &o);
}

static void save_sheet(ZipOut *z, Book *b, int i, const char *name, int first_chart) {
    const Sheet *s = &b->sheets[i];
    XmlOut o = {0};
    char t[48], cell[20];
    xml_put(&o, HEAD "<worksheet xmlns=\"" MAIN "\" xmlns:r=\"" DOCS "\"><sheetViews><sheetView workbookViewId=\"0\"");
    if (s->freeze_rows || s->freeze_cols) {
        cell_name(s->freeze_rows, s->freeze_cols, cell);
        xml_put(&o, "><pane");
        if (s->freeze_cols) xml_put(&o, " xSplit=\"%d\"", s->freeze_cols);
        if (s->freeze_rows) xml_put(&o, " ySplit=\"%d\"", s->freeze_rows);
        xml_put(&o, " topLeftCell=\"%s\" activePane=\"%s\" state=\"frozen\"/></sheetView></sheetViews>", cell, s->freeze_rows && s->freeze_cols ? "bottomRight" : s->freeze_rows ? "bottomLeft" : "topRight");
    } else xml_put(&o, "/></sheetViews>");
    xml_put(&o, "<sheetFormatPr defaultRowHeight=\"15\"/>");
    int any = 0;
    for (int c = 0; c < s->width_count; c++)
        if (s->widths[c]) {
            number_general((s->widths[c] - 5) / 7.0 > 0.1 ? (s->widths[c] - 5) / 7.0 : 0.1, 6, t);
            xml_put(&o, "%s<col min=\"%d\" max=\"%d\" width=\"%s\" customWidth=\"1\"/>", any++ ? "" : "<cols>", c + 1, c + 1, t);
        }
    xml_put(&o, "%s<sheetData>", any ? "</cols>" : "");
    for (int r = 0; r < s->rows || r < s->height_count; r++) {
        int open = 0, height = r < s->height_count ? s->heights[r] : 0;
        if (height) xml_put(&o, "<row r=\"%d\" ht=\"%d.%s\" customHeight=\"1\">", r + 1, height * 3 / 4, (const char *[]){"0", "75", "5", "25"}[height & 3]), open = 1;
        for (int c = 0; c < s->cols; c++) {
            const Cell *x = cell_at(s, r, c);
            if (!x) continue;
            if (!open) xml_put(&o, "<row r=\"%d\">", r + 1), open = 1;
            cell_name(r, c, cell);
            xml_put(&o, "<c r=\"%s\"", cell);
            if (x->style) xml_put(&o, " s=\"%d\"", x->style);
            const CellValue *v = &x->v;
            if (v->kind == IS_EMPTY && !x->typed) { xml_put(&o, "/>"); continue; }
            char *f = x->typed ? formula_for_file(x->typed) : NULL;
            xml_put(&o, v->kind == IS_TEXT ? f ? " t=\"str\">" : " t=\"inlineStr\">" : v->kind == IS_BOOL ? " t=\"b\">" : v->kind == IS_ERROR ? " t=\"e\">" : ">");
            if (f) xml_put(&o, "<f>"), xml_escaped(&o, f), xml_put(&o, "</f>"), free(f);
            if (v->kind == IS_TEXT) xml_put(&o, x->typed ? "<v>" : "<is><t xml:space=\"preserve\">"), xml_escaped(&o, v->text), xml_put(&o, x->typed ? "</v>" : "</t></is>");
            else if (v->kind == IS_NUMBER) number_general(v->n, 17, t), xml_put(&o, "<v>%s</v>", t);
            else if (v->kind == IS_BOOL) xml_put(&o, "<v>%d</v>", v->n != 0);
            else if (v->kind == IS_ERROR) xml_put(&o, "<v>%s</v>", v->error == ERR_LOOP ? "#NUM!" : CELL_ERRORS[v->error]);
            xml_put(&o, "</c>");
        }
        if (open) xml_put(&o, "</row>");
    }
    xml_put(&o, "</sheetData>");
    if (s->merged_count) {
        xml_put(&o, "<mergeCells count=\"%d\">", s->merged_count);
        for (int k = 0; k < s->merged_count; k++) { char a[44]; area_name(s->merged[k], a); xml_put(&o, "<mergeCell ref=\"%s\"/>", a); }
        xml_put(&o, "</mergeCells>");
    }
    if (s->chart_count) xml_put(&o, "<drawing r:id=\"rId1\"/>");
    xml_put(&o, "</worksheet>");
    add_part(z, name, &o);
    if (!s->chart_count) return;
    char part[80];
    snprintf(part, sizeof(part), "xl/worksheets/_rels/sheet%d.xml.rels", i + 1);
    xml_put(&o, HEAD "<Relationships xmlns=\"" PACK "relationships\"><Relationship Id=\"rId1\" Type=\"" DOCS "/drawing\" Target=\"../drawings/drawing%d.xml\"/></Relationships>", i + 1);
    add_part(z, part, &o);
    xml_put(&o, HEAD "<xdr:wsDr xmlns:xdr=\"" DRAW "spreadsheetDrawing\" xmlns:a=\"" DRAW "main\">");
    for (int k = 0; k < s->chart_count; k++) {
        const CellChart *c = &s->charts[k];
        xml_put(&o, "<xdr:oneCellAnchor><xdr:from><xdr:col>%d</xdr:col><xdr:colOff>0</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>0</xdr:rowOff></xdr:from><xdr:ext cx=\"%d\" cy=\"%d\"/>", c->col, c->row, c->w * 9525, c->h * 9525);
        xml_put(&o, "<xdr:graphicFrame macro=\"\"><xdr:nvGraphicFramePr><xdr:cNvPr id=\"%d\" name=\"Chart %d\"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/></xdr:xfrm>", k + 2, k + 1);
        xml_put(&o, "<a:graphic><a:graphicData uri=\"" DRAW "chart\"><c:chart xmlns:c=\"" DRAW "chart\" xmlns:r=\"" DOCS "\" r:id=\"rId%d\"/></a:graphicData></a:graphic></xdr:graphicFrame><xdr:clientData/></xdr:oneCellAnchor>", k + 1);
    }
    xml_put(&o, "</xdr:wsDr>");
    snprintf(part, sizeof(part), "xl/drawings/drawing%d.xml", i + 1);
    add_part(z, part, &o);
    xml_put(&o, HEAD "<Relationships xmlns=\"" PACK "relationships\">");
    for (int k = 0; k < s->chart_count; k++) xml_put(&o, "<Relationship Id=\"rId%d\" Type=\"" DOCS "/chart\" Target=\"../charts/chart%d.xml\"/>", k + 1, first_chart + k);
    xml_put(&o, "</Relationships>");
    snprintf(part, sizeof(part), "xl/drawings/_rels/drawing%d.xml.rels", i + 1);
    add_part(z, part, &o);
    for (int k = 0; k < s->chart_count; k++) snprintf(part, sizeof(part), "xl/charts/chart%d.xml", first_chart + k), save_chart(z, b, s, &s->charts[k], part);
}

unsigned char *book_to_xlsx(Book *b, size_t *len) {
    ZipOut z = {0};
    XmlOut o = {0};
    char part[80];
    int charts = 0;
#define TYPE "application/vnd.openxmlformats-officedocument."
    xml_put(&o, HEAD "<Types xmlns=\"" PACK "content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"" TYPE "spreadsheetml.sheet.main+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"" TYPE "spreadsheetml.styles+xml\"/>");
    for (int i = 0; i < b->count; i++) {
        xml_put(&o, "<Override PartName=\"/xl/worksheets/sheet%d.xml\" ContentType=\"" TYPE "spreadsheetml.worksheet+xml\"/>", i + 1);
        if (b->sheets[i].chart_count) xml_put(&o, "<Override PartName=\"/xl/drawings/drawing%d.xml\" ContentType=\"" TYPE "drawing+xml\"/>", i + 1);
        for (int k = 0; k < b->sheets[i].chart_count; k++) xml_put(&o, "<Override PartName=\"/xl/charts/chart%d.xml\" ContentType=\"" TYPE "drawingml.chart+xml\"/>", ++charts);
    }
    xml_put(&o, "</Types>");
    add_part(&z, "[Content_Types].xml", &o);
    xml_put(&o, HEAD "<Relationships xmlns=\"" PACK "relationships\"><Relationship Id=\"rId1\" Type=\"" DOCS "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
    add_part(&z, "_rels/.rels", &o);
    xml_put(&o, HEAD "<workbook xmlns=\"" MAIN "\" xmlns:r=\"" DOCS "\"><workbookPr%s/><sheets>", b->from_1904 ? " date1904=\"1\"" : "");
    for (int i = 0; i < b->count; i++) xml_put(&o, "<sheet name=\""), xml_escaped(&o, b->sheets[i].name), xml_put(&o, "\" sheetId=\"%d\"%s r:id=\"rId%d\"/>", i + 1, b->sheets[i].hidden ? " state=\"hidden\"" : "", i + 1);
    xml_put(&o, "</sheets>%s", b->name_count ? "<definedNames>" : "");
    for (int i = 0; i < b->name_count; i++) xml_put(&o, "<definedName name=\""), xml_escaped(&o, b->names[i].name), xml_put(&o, "\">"), xml_escaped(&o, b->names[i].means + (b->names[i].means[0] == '=')), xml_put(&o, "</definedName>");
    xml_put(&o, "%s<calcPr calcId=\"0\" fullCalcOnLoad=\"1\"/></workbook>", b->name_count ? "</definedNames>" : "");
    add_part(&z, "xl/workbook.xml", &o);
    xml_put(&o, HEAD "<Relationships xmlns=\"" PACK "relationships\">");
    for (int i = 0; i < b->count; i++) xml_put(&o, "<Relationship Id=\"rId%d\" Type=\"" DOCS "/worksheet\" Target=\"worksheets/sheet%d.xml\"/>", i + 1, i + 1);
    xml_put(&o, "<Relationship Id=\"rId%d\" Type=\"" DOCS "/styles\" Target=\"styles.xml\"/></Relationships>", b->count + 1);
    add_part(&z, "xl/_rels/workbook.xml.rels", &o);
    save_styles(&z, b);
    charts = 1;
    for (int i = 0; i < b->count; i++) {
        snprintf(part, sizeof(part), "xl/worksheets/sheet%d.xml", i + 1);
        save_sheet(&z, b, i, part, charts);
        charts += b->sheets[i].chart_count;
    }
    return zip_done(&z, len);
}

/* ---------------------------------------------------------------- charts: what is in them */

int chart_data(const Book *b, const Sheet *s, const CellChart *c, ChartData *d) {
    CellArea a = c->from;
    memset(d, 0, sizeof(*d));
    if (a.row + a.rows > s->rows) a.rows = s->rows - a.row;
    if (a.col + a.cols > s->cols) a.cols = s->cols - a.col;
    if (a.rows < 1 || a.cols < 1) return -1;
    /* Names above and beside the numbers? What is a text or empty there is none. */
    int top = a.rows > 1, left = a.cols > 1, texts = 0, numbers = 0;
    for (int i = left; i < a.cols; i++) { const Cell *x = cell_at(s, a.row, a.col + i); if (x && x->v.kind == IS_NUMBER && !format_is_date(b->formats[cell_style(b, x)->format])) top = 0; }
    for (int i = top; i < a.rows; i++) {
        const Cell *x = cell_at(s, a.row + i, a.col);
        if (!x || x->v.kind == IS_EMPTY) continue;
        if (x->v.kind == IS_NUMBER && !format_is_date(b->formats[cell_style(b, x)->format])) numbers++;
        else texts++;
    }
    if (numbers && !texts && c->kind != CHART_POINTS) {
        /* A first column of numbers under an empty corner, or years: names all the same. */
        const Cell *corner = cell_at(s, a.row, a.col);
        int years = 1;
        for (int i = top; i < a.rows; i++) { const Cell *x = cell_at(s, a.row + i, a.col); if (x && (x->v.kind != IS_NUMBER || x->v.n < 1900 || x->v.n > 2100 || x->v.n != floor(x->v.n))) years = 0; }
        left = left && ((top && (!corner || corner->v.kind == IS_EMPTY)) || years);
    } else if (c->kind == CHART_POINTS) left = a.cols > 1;
    int rows = a.rows - top, cols = a.cols - left;
    d->by_rows = c->kind == CHART_POINTS ? 0 : cols > rows;
    d->series = d->by_rows ? rows : cols, d->count = d->by_rows ? cols : rows;
    d->first = d->by_rows ? a.row + top : a.col + left, d->start = d->by_rows ? a.col + left : a.row + top;
    d->named = d->by_rows ? left : top, d->labelled = d->by_rows ? top : left;
    if (d->series > 40) d->series = 40;
    if (c->kind == CHART_PIE && d->series > 1) d->series = 1;
    if (d->count > 100000) d->count = 100000;
    if (d->series < 1 || d->count < 1) return -1;
    d->values = malloc(sizeof(double) * (size_t)d->series * (size_t)d->count);
    if (!d->values) return -1;
    int any = 0;
    for (int i = 0; i < d->series; i++)
        for (int k = 0; k < d->count; k++) {
            const Cell *x = d->by_rows ? cell_at(s, d->first + i, d->start + k) : cell_at(s, d->start + k, d->first + i);
            int is = x && x->v.kind == IS_NUMBER;
            d->values[i * d->count + k] = is ? x->v.n : NAN;
            any |= is;
        }
    return any ? 0 : (chart_data_free(d), -1);
}
void chart_data_free(ChartData *d) { free(d->values), d->values = NULL; }
const Cell *chart_name(const Sheet *s, const CellChart *c, const ChartData *d, int series) {
    return !d->named ? NULL : d->by_rows ? cell_at(s, d->first + series, c->from.col) : cell_at(s, c->from.row, d->first + series);
}
const Cell *chart_label(const Sheet *s, const CellChart *c, const ChartData *d, int k) {
    return !d->labelled ? NULL : d->by_rows ? cell_at(s, c->from.row, d->start + k) : cell_at(s, d->start + k, c->from.col);
}

/* ---------------------------------------------------------------- by name */

static int ends(const char *path, const char *with) {
    size_t n = strlen(path), m = strlen(with);
    return n >= m && !strncasecmp(path + n - m, with, m + 1);
}

Book *book_open(const char *path, const char **why) {
    i64 size;
    *why = last_error();
    if (file_stat(path, &size, NULL) != 0) { *why = "There is no such file."; return NULL; }
    unsigned char *d = size < 0 || size > (i64)512 << 20 ? NULL : malloc((size_t)size + 1);
    if (!d) { *why = "The file is too large."; return NULL; }
    if (file_read(path, d, (size_t)size) != size) { free(d), *why = last_error(); return NULL; }
    d[size] = 0;
    Book *b;
    if ((size > 4 && (!memcmp(d, "PK", 2) || !memcmp(d, "\xD0\xCF\x11\xE0", 4))) || ends(path, ".xlsx") || ends(path, ".xlsm")) b = book_from_xlsx(d, (size_t)size, why);
    else {
        char name[64];
        const char *slash = strrchr(path, '/');
        snprintf(name, sizeof(name), "%s", slash ? slash + 1 : path);
        char *dot = strrchr(name, '.');
        if (dot && dot > name) *dot = 0;
        *why = "There is not enough memory.";
        b = book_from_csv((const char *)d, (size_t)size, name);
    }
    free(d);
    return b;
}

int book_save(Book *b, const char *path, int sheet) {
    size_t len = 0;
    int text = ends(path, ".csv") || ends(path, ".tsv") || ends(path, ".txt");
    void *d = text ? (void *)book_to_csv(b, sheet, ends(path, ".csv") ? ',' : '\t', &len) : (void *)book_to_xlsx(b, &len);
    b->trouble[0] = 0;
    if (!d) snprintf(b->trouble, sizeof(b->trouble), "There is not enough memory.");
    else if (file_put(path, d, len) != 0) snprintf(b->trouble, sizeof(b->trouble), "%s", last_error());
    free(d);
    return b->trouble[0] ? -1 : 0;
}
