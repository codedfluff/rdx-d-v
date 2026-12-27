/* wordfile.c - documents as files (see words.h): plain text, simple HTML,
   and .docx, a zip archive with XML in it (ECMA-376). What else a .docx can
   have is not kept; lost says what there was. */
#include "libc/math.h"
#include "png.h"
#include "words.h"
#include "xml.h"
#include "zipfile.h"

static void lose(Words *w, const char *what) {
    if (strstr(w->lost, what) || strlen(w->lost) + strlen(what) + 3 > sizeof(w->lost)) return;
    snprintf(w->lost + strlen(w->lost), sizeof(w->lost) - strlen(w->lost), "%s%s", w->lost[0] ? ", " : "", what);
}
static int same_word(const char *a, const char *b) { return !strncasecmp(a, b, strlen(b) + 1); }
static int has_word(const char *s, const char *part) {
    size_t n = strlen(part);
    for (; *s; s++) if (!strncasecmp(s, part, n)) return 1;
    return 0;
}
static Para *last_para(Words *w) { return &w->paras[w->count - 1]; }

/* A table whose paragraphs are the last ones, from first_para on, and what was said of its cells. */
typedef struct { int row, col, span; unsigned fill; } Spot;
static void finish_table(Words *w, int table, int first_para, const Spot *spots, int count, int rows, const float *widths, int lines) {
    int cols = 0;
    for (int i = 0; i < count; i++) if (spots[i].col + spots[i].span > cols) cols = spots[i].col + spots[i].span;
    WordTable *a = &w->tables[table - 1];
    size_t n = (size_t)(rows * cols);
    if (n) a->span = calloc(n, 1), a->fill = calloc(n, sizeof(unsigned));
    if (n && a->span && a->fill) {
        a->rows = rows, a->cols = cols, a->lines = lines;
        for (int i = 0; i < count; i++) a->span[spots[i].row * cols + spots[i].col] = (unsigned char)spots[i].span, a->fill[spots[i].row * cols + spots[i].col] = spots[i].fill;
        /* rows with fewer cells than others: the last ones are there, empty */
        for (int r = 0; r < rows; r++) for (int c = 0; c < cols;) { int k = a->span[r * cols + c]; if (!k) a->span[r * cols + c] = 1, k = 1; for (int j = 1; j < k; j++) a->span[r * cols + c + j] = 0; c += k; }
        float all = 0, room = w->page_w - w->left - w->right;
        for (int c = 0; c < cols; c++) all += widths[c];
        for (int c = 0; c < cols; c++) a->widths[c] = widths[c] > 4 ? widths[c] : all > 0 ? room / (float)cols * 0.5f : room / (float)cols;
        all = 0;
        for (int c = 0; c < cols; c++) all += a->widths[c];
        if (all > room && room > 50) for (int c = 0; c < cols; c++) a->widths[c] *= room / all;
        /* every cell needs a paragraph, in its place */
        int i = first_para;
        for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) {
            if (!a->span[r * cols + c]) continue;
            if (i >= w->count || w->paras[i].row != r || w->paras[i].col != c) {
                Para *p = words_para(w, i);
                if (!p) break;
                p->table = table, p->row = r, p->col = c;
            }
            while (i < w->count && w->paras[i].row == r && w->paras[i].col == c) i++;
        }
    } else { /* nothing in it */
        free(a->span), free(a->fill), memset(a, 0, sizeof(*a));
        for (int i = first_para; i < w->count; i++) w->paras[i].table = 0;
        w->table_count--;
    }
}

/* ---------------------------------------------------------------- text */

Words *words_from_text(const char *text, size_t len) {
    Words *w = words_new();
    if (!w) return NULL;
    char *clean = malloc(len * 3 + 1);
    size_t n = 0;
    if (!clean) return words_free(w), NULL;
    if (len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) text += 3, len -= 3;
    for (size_t i = 0; i < len;) { /* (wrong bytes and control characters are not for documents) */
        unsigned c;
        i += (size_t)utf8_get(text + i, (i64)(len - i), &c);
        if (c == '\r') { if (i < len && text[i] == '\n') continue; c = '\n'; }
        if (c == 0xFFFC || (c < 32 && c != '\n' && c != '\t')) continue;
        n += (size_t)utf8_put(clean + n, c);
    }
    if (n && clean[n - 1] == '\n') n--;
    for (size_t i = 0;;) {
        size_t k = i;
        while (k < n && clean[k] != '\n') k++;
        Para *p = last_para(w);
        if (k > i) words_letters(w, p, 0, clean + i, (int)(k - i), 0);
        if (k >= n || !words_para(w, w->count)) break;
        i = k + 1;
    }
    free(clean);
    return w;
}

static int first_byte(const Words *w, int i, WordPlace from) { (void)w; return i == from.para ? from.at : 0; }
static int last_byte(const Words *w, int i, WordPlace to) { return i == to.para ? to.at : w->paras[i].len; }

char *words_to_text(const Words *w, WordPlace from, WordPlace to, size_t *len) {
    XmlOut o = {0};
    xml_put(&o, "%s", "");
    for (int i = from.para; i <= to.para; i++) {
        const Para *p = &w->paras[i];
        int a = first_byte(w, i, from), b = last_byte(w, i, to);
        if (i > from.para) {
            const Para *q = p - 1;
            xml_put(&o, "%s", p->table && p->table == q->table && p->row == q->row && p->col != q->col ? "\t" : "\n");
        }
        if (p->list && !a) {
            char m[24];
            words_marker(p, m);
            for (int k = 0; k < p->level; k++) xml_put(&o, "  ");
            xml_put(&o, "%s ", p->list == LIST_DOTS ? "-" : m);
        }
        for (int k = a; k < b;) {
            int e = k;
            while (e < b && memcmp(p->text + e, WORD_PICTURE, 3)) e++;
            for (int at = k; at < e; at += 500) xml_put(&o, "%.*s", e - at < 500 ? e - at : 500, p->text + at);
            k = e + 3;
        }
    }
    if (o.failed) { free(o.s); return NULL; }
    *len = o.len;
    return o.s;
}

/* ---------------------------------------------------------------- html */

static void base64(XmlOut *o, const unsigned char *d, size_t n) {
    static const char C[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char t[401];
    int k = 0;
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned)d[i] << 16 | (i + 1 < n ? (unsigned)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        t[k++] = C[v >> 18], t[k++] = C[v >> 12 & 63], t[k++] = i + 1 < n ? C[v >> 6 & 63] : '=', t[k++] = i + 2 < n ? C[v & 63] : '=';
        if (k == 400) t[k] = 0, xml_put(o, "%s", t), k = 0;
    }
    t[k] = 0, xml_put(o, "%s", t);
}

char *words_to_html(Words *w, WordPlace from, WordPlace to, int whole, size_t *len) {
    static const char *const TAGS[PARA_KINDS] = {"p", "h1", "h1", "h2", "h3", "blockquote", "pre"};
    static const char *const FONTS[] = {"", "Arial, sans-serif", "'Times New Roman', serif", "'Courier New', monospace"};
    XmlOut o = {0};
    int list[16], depth = 0, table = 0, row = -1, col = -1;
    char part[1000];
    words_numbers(w);
    if (whole) xml_put(&o, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><style>body { font: 11pt/1.3 Arial, sans-serif; max-width: 42em; margin: 2em auto; } td { border: 1px solid #888; padding: 2pt 5pt; vertical-align: top; } table { border-collapse: collapse; } pre { white-space: pre-wrap; margin: 0; }</style></head><body>\n");
    for (int i = from.para; i <= to.para; i++) {
        const Para *p = &w->paras[i];
        int a = first_byte(w, i, from), b = last_byte(w, i, to);
#define LISTS_TO(n) while (depth > (n)) xml_put(&o, list[--depth] == LIST_DOTS ? "</ul>\n" : "</ol>\n")
        if (table && (p->table != table || p->row != row || p->col != col)) { LISTS_TO(0); xml_put(&o, "</td>"); }
        if (table && (p->table != table || p->row != row)) xml_put(&o, "</tr>\n");
        if (table && p->table != table) xml_put(&o, "</table>\n");
        if (p->table && p->table != table) { LISTS_TO(0); xml_put(&o, "<table>\n"), row = -1; }
        if (p->table && p->row != row) xml_put(&o, "<tr>"), col = -1;
        if (p->table && p->col != col) {
            const WordTable *t = &w->tables[p->table - 1];
            int cell = p->row * t->cols + p->col;
            xml_put(&o, "<td");
            if (t->span[cell] > 1) xml_put(&o, " colspan=\"%d\"", t->span[cell]);
            if (t->fill[cell]) xml_put(&o, " style=\"background:#%06x\"", t->fill[cell] & 0xFFFFFF);
            xml_put(&o, ">");
        }
        table = p->table, row = p->row, col = p->col;
        const char *tag = p->list ? "li" : TAGS[p->kind];
        if (p->list) {
            LISTS_TO(p->level + 1);
            if (depth == p->level + 1 && list[depth - 1] != p->list) LISTS_TO(p->level);
            while (depth <= p->level && depth < 16) {
                int start = p->list == LIST_NUMBERS && depth == p->level && p->number > 1;
                xml_put(&o, p->list == LIST_DOTS ? "<ul>" : start ? "<ol start=\"%d\">" : "<ol>", p->number), list[depth++] = p->list;
            }
        } else LISTS_TO(0);
        xml_put(&o, "<%s", tag);
        if (p->align) xml_put(&o, " style=\"text-align:%s\"", p->align == TEXT_MIDDLE ? "center" : p->align == TEXT_RIGHT ? "right" : "justify");
        xml_put(&o, ">");
        for (int k = a; k < b;) {
            int e = k + 1;
            while (e < b && p->looks[e] == p->looks[k]) e++;
            const WordLook *l = &w->looks[p->looks[k]];
            if (l->picture) {
                if (whole) {
                    const WordPicture *pic = &w->pictures[l->picture - 1];
                    xml_put(&o, "<img style=\"width:%dpt;height:%dpt\" src=\"data:image/%s;base64,", l->wide, l->high, pic->kind), base64(&o, pic->data, pic->len), xml_put(&o, "\">");
                }
                k += 3;
                continue;
            }
            if (l->link) xml_put(&o, "<a href=\""), xml_escaped(&o, w->links[l->link - 1]), xml_put(&o, "\">");
            if (l->bold == 1) xml_put(&o, "<b>");
            if (l->italic == 1) xml_put(&o, "<i>");
            if (l->underline) xml_put(&o, "<u>");
            if (l->strike) xml_put(&o, "<s>");
            if (l->raise) xml_put(&o, l->raise == 1 ? "<sup>" : "<sub>");
            int span = l->ink || l->mark || l->size || l->font || l->bold == 2 || l->italic == 2;
            if (span) {
                xml_put(&o, "<span style=\"");
                if (l->ink) xml_put(&o, "color:#%06x;", l->ink & 0xFFFFFF);
                if (l->mark) xml_put(&o, "background:#%06x;", l->mark & 0xFFFFFF);
                if (l->size) xml_put(&o, l->size & 1 ? "font-size:%d.5pt;" : "font-size:%dpt;", l->size / 2);
                if (l->font) xml_put(&o, "font-family:%s;", FONTS[l->font & 3]);
                if (l->bold == 2) xml_put(&o, "font-weight:normal;");
                if (l->italic == 2) xml_put(&o, "font-style:normal;");
                xml_put(&o, "\">");
            }
            for (int at = k; at < e;) {
                int n = 0;
                while (at + n < e && n < 900 && p->text[at + n] != '\n') n++;
                while (n > 1 && at + n < e && (p->text[at + n] & 0xC0) == 0x80) n--;
                memcpy(part, p->text + at, (size_t)n), part[n] = 0;
                xml_escaped(&o, part), at += n;
                if (at < e && p->text[at] == '\n') xml_put(&o, "<br>"), at++;
            }
            if (span) xml_put(&o, "</span>");
            if (l->raise) xml_put(&o, l->raise == 1 ? "</sup>" : "</sub>");
            if (l->strike) xml_put(&o, "</s>");
            if (l->underline) xml_put(&o, "</u>");
            if (l->italic == 1) xml_put(&o, "</i>");
            if (l->bold == 1) xml_put(&o, "</b>");
            if (l->link) xml_put(&o, "</a>");
            k = e;
        }
        xml_put(&o, "</%s>\n", tag);
    }
    LISTS_TO(0);
    if (table) xml_put(&o, "</td></tr></table>\n");
    if (whole) xml_put(&o, "</body></html>\n");
    if (o.failed || !o.s) { free(o.s); return NULL; }
    *len = o.len;
    return o.s;
}

static unsigned hex_color(const char *s) { /* rrggbb: with WORD_COLOR, or 0 */
    unsigned v = 0;
    for (int i = 0; i < 6; i++) {
        int d = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : (s[i] | 32) >= 'a' && (s[i] | 32) <= 'f' ? (s[i] | 32) - 'a' + 10 : -1;
        if (d < 0) return 0;
        v = v * 16 + (unsigned)d;
    }
    return WORD_COLOR | v;
}

static void drop_last(Words *w) { free(last_para(w)->text), free(last_para(w)->looks), w->count--; }
/* A new paragraph, in the same cell. */
static Para *html_para(Words *w, int in_table) {
    Para *p = words_para(w, w->count);
    if (p && in_table) p->table = p[-1].table, p->row = p[-1].row, p->col = p[-1].col, p->before = p->after = 2;
    return p;
}

Words *words_from_html(const char *html, size_t len) {
    static const char *const ALONE[] = {"br", "img", "hr", "meta", "link", "input", "col", "wbr", "source"};
    Words *w = words_new();
    if (!w) return NULL;
    struct { char tag[12]; WordLook look; } open[64];
    int depth = 0, list[16], level = 0, fresh = 1, space = 0, pre = 0; /* fresh: the last paragraph is still empty and unused */
    int tables = 0, first = 0, row = -1, col = 0, count = 0, lines = 0; /* tables: how many we are in; those within others are only text */
    Spot *spots = NULL;
    static const float WIDTHS[TABLE_COLS];
    WordLook now = {0};
    Xml x;
    char *t = malloc(len + 1);
    if (!t) return words_free(w), NULL;
    xml_begin(&x, html, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k == XML_TEXT) {
            size_t n = xml_plain(x.text, x.text_len, t), m = 0;
            for (size_t i = 0; i < n; i++) {
                if (!strncmp(t + i, "&nbsp;", 6)) { t[m++] = ' ', i += 5, space = 0; continue; }
                if ((unsigned char)t[i] == 0xC2 && (unsigned char)t[i + 1] == 0xA0) { t[m++] = ' ', i++, space = 0; continue; }
                if (!pre && (t[i] == ' ' || t[i] == '\n' || t[i] == '\t' || t[i] == '\r')) { if (!space && !(fresh && !m && !last_para(w)->len)) t[m++] = ' '; space = 1; continue; }
                if ((unsigned char)t[i] < 32 && t[i] != '\n' && t[i] != '\t') continue;
                if (!strncmp(t + i, WORD_PICTURE, 3)) { i += 2; continue; }
                t[m++] = t[i], space = 0;
            }
            if (m) words_letters(w, last_para(w), last_para(w)->len, t, (int)m, words_look(w, &now)), fresh = 0;
            continue;
        }
        char tag[12];
        int n = 0;
        for (; x.name[n] && n < 11; n++) tag[n] = (char)(x.name[n] >= 'A' && x.name[n] <= 'Z' ? x.name[n] + 32 : x.name[n]);
        tag[n] = 0;
#define IS(name) !strcmp(tag, name)
        int block = IS("p") || IS("div") || IS("li") || IS("blockquote") || IS("pre") || IS("tr") || IS("table") || IS("ul") || IS("ol") || IS("section") || IS("article") || (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2]);
        if (k == XML_OPEN) {
            if (IS("script") || IS("style") || IS("head") || IS("title")) { xml_skip(&x); continue; }
            if (IS("br")) { words_letters(w, last_para(w), last_para(w)->len, "\n", 1, words_look(w, &now)), fresh = 0, space = 1; if (x.empty) x.empty = 0; continue; }
            char a[600];
            int alone = 0;
            for (int i = 0; i < 9; i++) alone |= IS(ALONE[i]);
            if (alone) { x.empty = 0; continue; }
            if (depth < 64) snprintf(open[depth].tag, 12, "%s", tag), open[depth].look = now;
            depth++;
            if (IS("table") && !tables++) {
                WordTable *more = realloc(w->tables, sizeof(*more) * (size_t)(w->table_count + 1));
                if (!more) break;
                w->tables = more, memset(&more[w->table_count++], 0, sizeof(*more));
                if (fresh && !last_para(w)->len && w->count > 1) drop_last(w);
                first = fresh && !last_para(w)->len ? 0 : w->count, row = -1, col = count = 0, level = 0;
                lines = !xml_attribute(&x, "border", a, sizeof(a)) || a[0] != '0';
                continue;
            }
            if (tables == 1 && IS("tr")) { row += row < 4999, col = 0; continue; }
            if (tables == 1 && (IS("td") || IS("th")) && col < TABLE_COLS) {
                int only = count && fresh && !last_para(w)->len && !(w->count > 1 && words_same_cell(last_para(w), last_para(w) - 1) && w->count - 1 > first);
                if (count && fresh && !last_para(w)->len && !only) drop_last(w);
                if (row < 0) row = 0;
                if (count % 64 == 0) { Spot *more = realloc(spots, sizeof(*more) * (size_t)(count + 64)); if (!more) break; spots = more; }
                int span = xml_number(&x, "colspan", 1);
                spots[count] = (Spot){row, col, span < 1 ? 1 : span > TABLE_COLS - col ? TABLE_COLS - col : span, 0};
                if (xml_attribute(&x, "style", a, sizeof(a)) && strstr(a, "background:#")) spots[count].fill = hex_color(strstr(a, "background:#") + 12);
                if ((count || first) && !words_para(w, w->count)) break;
                Para *p = last_para(w);
                p->table = w->table_count, p->row = row, p->col = col, p->before = p->after = 2;
                col += spots[count++].span, fresh = 1, space = 0;
                if (IS("th")) now.bold = 1;
                continue;
            }
            if (block) {
                if (!fresh || last_para(w)->len) { if (!html_para(w, tables && count)) break; }
                Para *p = last_para(w);
                fresh = 1, space = 0;
                if (tag[0] == 'h' && tag[1] <= '9' && tag[1] >= '1') p->kind = (unsigned char)(tag[1] == '1' ? PARA_HEAD1 : tag[1] == '2' ? PARA_HEAD2 : PARA_HEAD3);
                if (IS("blockquote")) p->kind = PARA_QUOTE;
                if (IS("pre")) p->kind = PARA_CODE, pre++;
                if ((IS("ul") || IS("ol")) && level < 16) list[level++] = IS("ul") ? LIST_DOTS : LIST_NUMBERS;
                if (IS("li")) p->list = (unsigned char)(level ? list[level - 1] : LIST_DOTS), p->level = (unsigned char)(level > 1 ? level - 1 : 0), fresh = 0;
            }
            if (tables > 1 && (IS("td") || IS("th"))) words_letters(w, last_para(w), last_para(w)->len, "\t", 1, 0), fresh = 0, space = 1;
            if (IS("b") || IS("strong") || IS("th")) now.bold = 1;
            if (IS("i") || IS("em") || IS("cite")) now.italic = 1;
            if (IS("u") || IS("ins")) now.underline = 1;
            if (IS("s") || IS("del") || IS("strike")) now.strike = 1;
            if (IS("sup")) now.raise = 1;
            if (IS("sub")) now.raise = 2;
            if (IS("code") || IS("tt") || IS("kbd")) now.font = FONT_MONO;
            if (IS("a") && xml_attribute(&x, "href", a, sizeof(a)) && strstr(a, ":")) now.link = (short)words_link(w, a);
            if (!IS("td") && !IS("table") && !IS("tr") && xml_attribute(&x, "style", a, sizeof(a))) {
                char *p;
                if ((p = strstr(a, "font-weight:"))) p += 12 + (p[12] == ' '), now.bold = !strncmp(p, "bold", 4) || (p[0] >= '6' && p[0] <= '9') ? 1 : 2;
                if ((p = strstr(a, "font-style:"))) p += 11 + (p[11] == ' '), now.italic = !strncmp(p, "italic", 6) ? 1 : 2;
                if (strstr(a, "underline")) now.underline = 1;
                if (strstr(a, "line-through")) now.strike = 1;
                for (p = a; (p = strstr(p, "color:")); p += 6) {
                    unsigned c = 0;
                    const char *v = p + 6 + (p[6] == ' ');
                    if (*v == '#') c = hex_color(v + 1);
                    if (c && p > a && p[-1] == '-') now.mark = c;
                    else if (c) now.ink = c;
                }
                if ((p = strstr(a, "background:#"))) now.mark = hex_color(p + 12);
                if ((p = strstr(a, "font-size:"))) { double v = 0; int used = 0; while (p[10 + used] == ' ') used++; for (p += 10 + used; *p >= '0' && *p <= '9'; p++) v = v * 10 + *p - '0'; if (!strncmp(p, ".5", 2)) v += 0.5, p += 2; if (!strncmp(p, "px", 2)) v *= 0.75; if (v >= 4 && v <= 200) now.size = (short)(v * 2 + 0.5); }
                if ((p = strstr(a, "font-family:"))) now.font = strstr(p, "mono") ? FONT_MONO : strstr(p, "sans") ? FONT_SANS : strstr(p, "serif") ? FONT_SERIF : now.font;
                if (block && (p = strstr(a, "text-align:"))) p += 11 + (p[11] == ' '), last_para(w)->align = (unsigned char)(!strncmp(p, "center", 6) ? TEXT_MIDDLE : !strncmp(p, "right", 5) ? TEXT_RIGHT : !strncmp(p, "justify", 7) ? TEXT_BLOCK : 0);
            }
            continue;
        }
        /* closed: back to how it was before the nearest one of that name */
        int i = depth < 64 ? depth - 1 : 63;
        while (i >= 0 && strcmp(open[i].tag, tag)) i--;
        if (i < 0) continue;
        depth = i, now = open[i].look;
        if (IS("pre") && pre) pre--;
        if ((IS("ul") || IS("ol")) && level) level--;
        if (IS("table") && tables && !--tables) {
            if (count > 1 && fresh && !last_para(w)->len && words_same_cell(last_para(w), last_para(w) - 1)) drop_last(w);
            finish_table(w, w->table_count, count ? first : w->count, spots, count, row + 1, WIDTHS, lines);
            if (!count && !first) { fresh = 1; continue; }
            if (words_para(w, w->count)) fresh = 1, space = 0;
            continue;
        }
        if (block && !fresh) { if (html_para(w, tables && count)) fresh = 1, space = 0; }
    }
    if (tables) finish_table(w, w->table_count, count ? first : w->count, spots, count, row + 1, WIDTHS, lines);
    free(t), free(spots);
    if (w->count > 1 && !last_para(w)->len && !last_para(w)->table && !last_para(w)[-1].table) drop_last(w); /* the one that was begun for nothing */
    if (last_para(w)->table) words_para(w, w->count); /* (to write behind a table) */
    w->changes = 0;
    return w;
}

/* ---------------------------------------------------------------- reading docx */

typedef struct { char id[40], to[600]; int outside; } Link;
typedef struct { int align, indent, first, before, after, spacing, exact, num, level, context, new_page; } Form; /* a paragraph's; UNSET: not said */
#define UNSET (-30000)
typedef struct { char id[64], based[64], name[64]; WordLook look; Form form; char caps, hidden, is_default, paragraph; } Style;
typedef struct { int abstract, id; unsigned char dots[9]; } Numbering; /* dots: 1 dots, 2 numbers, 0 nothing */
typedef struct {
    const unsigned char *zip;
    size_t len;
    Words *w;
    Link *links;
    int link_count;
    Style *styles;
    int style_count;
    WordLook usual;
    Form usual_form;
    Numbering *abstracts, *nums;
    int abstract_count, num_count, last_num;
    /* where the reading is */
    int table, row, col, new_page, depth;
    int caps, hidden, link, fields; /* fields: in the part of a field that is not shown */
    char header[40], footer[40];
} Load;

static int links_of(Load *l, const char *part, Link **out) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, part, &len, 16 << 20);
    int n = 0;
    Xml x;
    *out = NULL;
    if (!d) return 0;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END && n < 30000;)
        if (k == XML_OPEN && xml_is(&x, "Relationship")) {
            char t[16];
            if (n % 64 == 0) { Link *p = realloc(*out, sizeof(Link) * (size_t)(n + 64)); if (!p) break; *out = p; }
            Link *a = &(*out)[n++];
            xml_attribute(&x, "Id", a->id, sizeof(a->id)), xml_attribute(&x, "Target", a->to, sizeof(a->to));
            a->outside = xml_attribute(&x, "TargetMode", t, sizeof(t)) && same_word(t, "External");
        }
    free(d);
    return n;
}
static const Link *link_of(const Link *links, int n, const char *id) {
    for (int i = 0; i < n; i++) if (!strcmp(links[i].id, id)) return &links[i];
    return NULL;
}
static unsigned char *part_of(Load *l, const char *to, size_t *len) { /* "media/image1.png", seen from word/ */
    char path[700];
    if (to[0] == '/') snprintf(path, sizeof(path), "%s", to + 1);
    else if (!strncmp(to, "../", 3)) snprintf(path, sizeof(path), "%s", to + 3);
    else snprintf(path, sizeof(path), "word/%s", to);
    return zip_get(l->zip, l->len, path, len, 100 << 20);
}

/* What is said in `more` goes over what was there. */
static void look_over(WordLook *l, const WordLook *more) {
    if (more->font) l->font = more->font;
    if (more->bold) l->bold = more->bold;
    if (more->italic) l->italic = more->italic;
    if (more->underline) l->underline = more->underline;
    if (more->strike) l->strike = more->strike;
    if (more->raise) l->raise = more->raise;
    if (more->size) l->size = more->size;
    if (more->ink) l->ink = more->ink;
    if (more->mark) l->mark = more->mark;
}
static void form_over(Form *f, const Form *more) {
    int *a = (int *)f;
    const int *b = (const int *)more;
    for (size_t i = 0; i < sizeof(Form) / sizeof(int); i++) if (b[i] != UNSET) a[i] = b[i];
}
static Form form_unset(void) {
    Form f;
    for (size_t i = 0; i < sizeof(Form) / sizeof(int); i++) ((int *)&f)[i] = UNSET;
    return f;
}

static int is_on(const Xml *x) {
    char t[12];
    return !xml_attribute(x, "val", t, sizeof(t)) || !(same_word(t, "0") || same_word(t, "false") || same_word(t, "none") || same_word(t, "off"));
}
static int font_of(const char *name) {
    static const char *const MONO[] = {"mono", "courier", "consolas", "menlo", "code", "typewriter"}, *const SERIF[] = {"times", "georgia", "cambria", "garamond", "palatino", "roman", "bookman", "century", "minion", "baskerville", "didot", "charter", "constantia"};
    for (int i = 0; i < 6; i++) if (has_word(name, MONO[i])) return FONT_MONO;
    for (int i = 0; i < 13; i++) if (has_word(name, SERIF[i])) return FONT_SERIF;
    return has_word(name, "serif") && !has_word(name, "sans") ? FONT_SERIF : FONT_SANS;
}
static short short_of(double v) { return (short)(v > 30000 ? 30000 : v < -30000 ? -30000 : v); }

/* <w:rPr>: to its end. 1: a style was named (style gets it). */
static void read_look(Xml *x, WordLook *l, char style[64], int *caps, int *hidden) {
    static const struct { const char *name; unsigned c; } MARKS[] = {{"yellow", 0xFFFF00}, {"green", 0x00FF00}, {"cyan", 0x00FFFF}, {"magenta", 0xFF00FF}, {"blue", 0x0000FF}, {"red", 0xFF0000}, {"darkBlue", 0x000080}, {"darkCyan", 0x008080}, {"darkGreen", 0x008000}, {"darkMagenta", 0x800080}, {"darkRed", 0x800000}, {"darkYellow", 0x808000}, {"darkGray", 0x808080}, {"lightGray", 0xC0C0C0}, {"black", 0x000000}};
    int depth = x->depth;
    char t[80];
    for (int k; (k = xml_next(x)) != XML_END;) {
        if (k == XML_CLOSE && x->depth < depth) return;
        if (k != XML_OPEN) continue;
        if (xml_is(x, "rStyle") && style) xml_attribute(x, "val", style, 64);
        else if (xml_is(x, "b")) l->bold = is_on(x) ? 1 : 2;
        else if (xml_is(x, "i")) l->italic = is_on(x) ? 1 : 2;
        else if (xml_is(x, "u")) l->underline = is_on(x) ? 1 : 2;
        else if (xml_is(x, "strike") || xml_is(x, "dstrike")) l->strike = is_on(x) ? 1 : 2;
        else if (xml_is(x, "caps")) *caps = is_on(x);
        else if (xml_is(x, "vanish")) *hidden = is_on(x);
        else if (xml_is(x, "sz") && xml_attribute(x, "val", t, sizeof(t))) { int v = atoi(t); if (v > 0 && v < 1300) l->size = (short)v; }
        else if (xml_is(x, "color") && xml_attribute(x, "val", t, sizeof(t))) l->ink = hex_color(t);
        else if (xml_is(x, "highlight") && xml_attribute(x, "val", t, sizeof(t))) { for (int i = 0; i < 15; i++) if (same_word(t, MARKS[i].name)) l->mark = WORD_COLOR | MARKS[i].c; }
        else if (xml_is(x, "shd") && xml_attribute(x, "fill", t, sizeof(t))) { if (!l->mark && hex_color(t) != (WORD_COLOR | 0xFFFFFF)) l->mark = hex_color(t); }
        else if (xml_is(x, "vertAlign") && xml_attribute(x, "val", t, sizeof(t))) l->raise = same_word(t, "superscript") ? 1 : same_word(t, "subscript") ? 2 : 3;
        else if (xml_is(x, "rFonts")) {
            if (xml_attribute(x, "ascii", t, sizeof(t)) || xml_attribute(x, "hAnsi", t, sizeof(t))) l->font = (unsigned char)font_of(t);
            else if (xml_attribute(x, "asciiTheme", t, sizeof(t))) l->font = FONT_SANS; /* (themes of today have fonts without serifs) */
        }
    }
}
/* <w:pPr>: to its end. */
static void read_form(Xml *x, Form *f, char style[64], WordLook *end_look, Load *load) {
    int depth = x->depth, none = 0;
    char t[80];
    for (int k; (k = xml_next(x)) != XML_END;) {
        if (k == XML_CLOSE && x->depth < depth) return;
        if (k != XML_OPEN) continue;
        if (xml_is(x, "pStyle") && style) xml_attribute(x, "val", style, 64);
        else if (xml_is(x, "jc") && xml_attribute(x, "val", t, sizeof(t))) f->align = same_word(t, "center") ? TEXT_MIDDLE : same_word(t, "right") || same_word(t, "end") ? TEXT_RIGHT : same_word(t, "both") || same_word(t, "distribute") ? TEXT_BLOCK : TEXT_LEFT;
        else if (xml_is(x, "ind")) {
            int left = xml_number(x, "left", xml_number(x, "start", UNSET)), first = xml_number(x, "firstLine", UNSET), hang = xml_number(x, "hanging", UNSET);
            if (left != UNSET) f->indent = left / 20;
            if (first != UNSET) f->first = first / 20;
            if (hang != UNSET) f->first = -hang / 20;
        } else if (xml_is(x, "spacing")) {
            int before = xml_number(x, "before", UNSET), after = xml_number(x, "after", UNSET), line = xml_number(x, "line", UNSET);
            if (before != UNSET) f->before = before / 20;
            if (after != UNSET) f->after = after / 20;
            if (line != UNSET && line > 0) { f->exact = xml_attribute(x, "lineRule", t, sizeof(t)) && !same_word(t, "auto"); f->spacing = line; }
        } else if (xml_is(x, "numId")) f->num = xml_number(x, "val", 0);
        else if (xml_is(x, "ilvl")) f->level = xml_number(x, "val", 0);
        else if (xml_is(x, "outlineLvl")) { /* (kinds go by the style's name) */ }
        else if (xml_is(x, "contextualSpacing")) f->context = is_on(x);
        else if (xml_is(x, "pageBreakBefore")) f->new_page = is_on(x);
        else if (xml_is(x, "rPr")) { if (end_look) read_look(x, end_look, NULL, &none, &none); else xml_skip(x); }
        else if (xml_is(x, "sectPr")) { if (load) lose(load->w, "several page formats"); xml_skip(x); }
        else if (xml_is(x, "tabs")) xml_skip(x);
    }
}

static void load_styles(Load *l) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, "word/styles.xml", &len, 0);
    l->usual = (WordLook){.font = FONT_SERIF, .size = 20};
    l->usual_form = (Form){.level = UNSET, .num = UNSET, .after = 0, .spacing = 240};
    if (!d) return;
    Xml x;
    Style *s = NULL;
    int in_defaults = 0, none;
    char t[16];
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k == XML_CLOSE && xml_is(&x, "docDefaults")) in_defaults = 0;
        if (k == XML_CLOSE && xml_is(&x, "style")) s = NULL;
        if (k != XML_OPEN) continue;
        if (xml_is(&x, "docDefaults")) in_defaults = 1;
        else if (xml_is(&x, "latentStyles")) xml_skip(&x);
        else if (xml_is(&x, "style")) {
            if (l->style_count % 64 == 0) { Style *p = realloc(l->styles, sizeof(*p) * (size_t)(l->style_count + 64)); if (!p) break; l->styles = p; }
            s = &l->styles[l->style_count++];
            memset(s, 0, sizeof(*s)), s->form = form_unset();
            xml_attribute(&x, "styleId", s->id, sizeof(s->id));
            s->paragraph = xml_attribute(&x, "type", t, sizeof(t)) && same_word(t, "paragraph");
            s->is_default = xml_attribute(&x, "default", t, sizeof(t)) && t[0] != '0' && t[0] != 'f';
        } else if (xml_is(&x, "name") && s) xml_attribute(&x, "val", s->name, sizeof(s->name));
        else if (xml_is(&x, "basedOn") && s) xml_attribute(&x, "val", s->based, sizeof(s->based));
        else if (xml_is(&x, "rPr")) {
            int caps = 0, hidden = 0;
            WordLook look = {0};
            read_look(&x, &look, NULL, &caps, &hidden);
            if (in_defaults) look_over(&l->usual, &look);
            else if (s) s->look = look, s->caps = (char)caps, s->hidden = (char)hidden;
        } else if (xml_is(&x, "pPr")) {
            Form f = form_unset();
            read_form(&x, &f, NULL, NULL, NULL);
            if (in_defaults) form_over(&l->usual_form, &f);
            else if (s) s->form = f;
        } else if (xml_is(&x, "tblStylePr")) xml_skip(&x);
    }
    (void)none;
    free(d);
}
static const Style *style_of(const Load *l, const char *id) {
    for (int i = 0; id[0] && i < l->style_count; i++) if (!strcmp(l->styles[i].id, id)) return &l->styles[i];
    return NULL;
}
/* All a style says, with what it is based on. */
static void style_over(const Load *l, const Style *s, WordLook *look, Form *form, int *caps) {
    const Style *chain[12];
    int n = 0;
    for (; s && n < 12; s = style_of(l, s->based)) chain[n++] = s;
    while (n-- > 0) {
        look_over(look, &chain[n]->look);
        if (form) form_over(form, &chain[n]->form);
        if (caps && chain[n]->caps) *caps = 1;
    }
}
static int kind_of_style(const Load *l, const Style *s) {
    for (int n = 0; s && n < 12; s = style_of(l, s->based), n++) {
        if (has_word(s->name, "heading 1") || same_word(s->id, "Heading1")) return PARA_HEAD1;
        if (has_word(s->name, "heading 2") || same_word(s->id, "Heading2")) return PARA_HEAD2;
        if (!strncasecmp(s->name, "heading ", 8)) return PARA_HEAD3;
        if (same_word(s->name, "title")) return PARA_TITLE;
        if (has_word(s->name, "quote")) return PARA_QUOTE;
        if (has_word(s->name, "preformatted") || same_word(s->name, "code") || has_word(s->name, "source code") || same_word(s->name, "plain text")) return PARA_CODE;
    }
    return PARA_TEXT;
}

static void load_numbering(Load *l) {
    size_t len;
    unsigned char *d = zip_get(l->zip, l->len, "word/numbering.xml", &len, 0);
    if (!d) return;
    Xml x;
    Numbering *n = NULL;
    int level = 0;
    char t[32];
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k != XML_OPEN) continue;
        int abstract = xml_is(&x, "abstractNum");
        if (abstract || xml_is(&x, "num")) {
            Numbering **list = abstract ? &l->abstracts : &l->nums;
            int *count = abstract ? &l->abstract_count : &l->num_count;
            if (*count % 64 == 0) { Numbering *p = realloc(*list, sizeof(*p) * (size_t)(*count + 64)); if (!p) break; *list = p; }
            n = &(*list)[(*count)++];
            memset(n, 0, sizeof(*n));
            n->id = xml_number(&x, abstract ? "abstractNumId" : "numId", 0);
        } else if (xml_is(&x, "abstractNumId") && n) n->abstract = xml_number(&x, "val", 0);
        else if (xml_is(&x, "lvl")) level = xml_number(&x, "ilvl", 0);
        else if (xml_is(&x, "numFmt") && n && level >= 0 && level < 9 && xml_attribute(&x, "val", t, sizeof(t))) n->dots[level] = same_word(t, "none") ? 0 : same_word(t, "bullet") ? 1 : 2;
    }
    free(d);
}
static int list_kind(const Load *l, int num, int level) {
    if (num <= 0 || level < 0 || level > 8) return LIST_NONE;
    for (int i = 0; i < l->num_count; i++)
        if (l->nums[i].id == num) {
            if (l->nums[i].dots[level]) return l->nums[i].dots[level];
            for (int k = 0; k < l->abstract_count; k++) if (l->abstracts[k].id == l->nums[i].abstract) return l->abstracts[k].dots[level];
        }
    return LIST_NONE;
}

/* What is not as the paragraph's kind has it anyway. */
static WordLook own_look(const Words *w, const Para *p, WordLook l) {
    Para plain = {.kind = p->kind};
    WordLook k = words_full(w, &plain, 0);
    if (l.underline == 2) l.underline = 0;
    if (l.strike == 2) l.strike = 0;
    if (l.raise == 3) l.raise = 0;
    if (!l.bold) l.bold = 2;
    if (!l.italic) l.italic = 2;
    if (l.bold == k.bold) l.bold = 0;
    if (l.italic == k.italic) l.italic = 0;
    if (l.font == k.font) l.font = 0;
    if (l.size == k.size) l.size = 0;
    if (l.ink == (WORD_COLOR | 0) && !k.ink) l.ink = 0;
    if (l.ink == k.ink) l.ink = 0;
    else if (!l.ink && k.ink) l.ink = WORD_COLOR; /* black, where the kind has a colour */
    return l;
}

static Para *new_para(Load *l) {
    Words *w = l->w;
    Para *p = last_para(w);
    if (p->number != -1) p = words_para(w, w->count); /* (-1: the first one is not used yet) */
    if (!p) return last_para(w);
    p->number = 0;
    if (l->table) p->table = l->table, p->row = l->row, p->col = l->col;
    if (l->new_page) p->new_page = 1, l->new_page = 0;
    return p;
}

static void load_picture(Load *l, const char *id, double wide, double high) {
    const Link *a = link_of(l->links, l->link_count, id);
    size_t len;
    if (!a || a->outside) { lose(l->w, "pictures from elsewhere"); return; }
    unsigned char *d = part_of(l, a->to, &len);
    if (!d || !image_sniff(d, len)) { free(d), lose(l->w, "pictures of kinds not known here"); return; }
    int n = words_picture(l->w, d, len);
    free(d);
    if (!n) return;
    if (wide < 1 || high < 1) { const image *p = words_pixels(l->w, n); wide = p ? p->width * 0.75 : 100, high = p ? p->height * 0.75 : 100; }
    double most = l->w->page_w - l->w->left - l->w->right, tall = l->w->page_h - l->w->top - l->w->bottom - 10;
    if (wide > most && most > 10) high *= most / wide, wide = most;
    if (high > tall && tall > 10) wide *= tall / high, high = tall;
    WordLook k = {.picture = (short)n, .wide = (short)(wide < 1 ? 1 : wide), .high = (short)(high < 1 ? 1 : high), .link = (short)l->link};
    Para *p = last_para(l->w);
    words_letters(l->w, p, p->len, WORD_PICTURE, 3, words_look(l->w, &k));
}

static void load_run(Load *l, Xml *x, WordLook look, int caps) {
    int depth = x->depth, hidden = 0;
    Words *w = l->w;
    double wide = 0, high = 0;
    char t[600];
    for (int k; (k = xml_next(x)) != XML_END;) {
        if (k == XML_CLOSE && x->depth < depth) return;
        if (k != XML_OPEN) continue;
        Para *p = last_para(w);
#define LOOK() ({ WordLook own_ = own_look(w, p, look); own_.link = (short)l->link; if (l->link) own_.ink = 0, own_.underline = 0; words_look(w, &own_); })
        if (xml_is(x, "rPr")) {
            char style[64] = "";
            WordLook direct = {0};
            int own_caps = -1;
            read_look(x, &direct, style, &own_caps, &hidden);
            if (style[0]) style_over(l, style_of(l, style), &look, NULL, &caps);
            look_over(&look, &direct);
            if (own_caps >= 0) caps = own_caps;
        } else if (xml_is(x, "t") || xml_is(x, "delText")) {
            int inner = x->depth, is = xml_is(x, "t");
            for (int j; (j = xml_next(x)) != XML_END && !(j == XML_CLOSE && x->depth < inner);) {
                if (j != XML_TEXT || !is || hidden || l->fields) continue;
                char *s = malloc(x->text_len * 2 + 4);
                if (!s) return;
                size_t n = xml_plain(x->text, x->text_len, s), m = 0;
                for (size_t i = 0; i < n; i++) { if ((unsigned char)s[i] < 32 && s[i] != '\t') s[i] = ' '; if (memcmp(s + i, WORD_PICTURE, n - i < 3 ? 1 : 3) || n - i < 3) s[m++] = s[i]; else i += 2; }
                if (caps) {
                    char *up = malloc(m * 2 + 8);
                    size_t to = 0;
                    for (size_t i = 0; up && i < m;) { unsigned c; i += (size_t)utf8_get(s + i, (i64)(m - i), &c), to += (size_t)utf8_put(up + to, utf8_upper(c)); }
                    if (up) free(s), s = up, m = to;
                }
                words_letters(w, p, p->len, s, (int)m, LOOK());
                free(s);
            }
        } else if (xml_is(x, "tab") || xml_is(x, "ptab")) { if (!hidden && !l->fields) words_letters(w, p, p->len, "\t", 1, LOOK()); }
        else if (xml_is(x, "br")) {
            if (xml_attribute(x, "type", t, sizeof(t)) && same_word(t, "page")) {
                if (l->table) continue;
                /* What follows is a paragraph of its own on the next page. */
                Para was = *p;
                l->new_page = 1;
                p = new_para(l);
                p->kind = was.kind, p->align = was.align, p->indent = was.indent, p->before = was.before, p->after = was.after, p->spacing = was.spacing, p->end_look = was.end_look;
            } else words_letters(w, p, p->len, "\n", 1, LOOK());
        } else if (xml_is(x, "cr")) words_letters(w, p, p->len, "\n", 1, LOOK());
        else if (xml_is(x, "noBreakHyphen")) words_letters(w, p, p->len, "-", 1, LOOK());
        else if (xml_is(x, "sym")) words_letters(w, p, p->len, "\xE2\x80\xA2", 3, LOOK());
        else if (xml_is(x, "fldChar") && xml_attribute(x, "fldCharType", t, sizeof(t))) l->fields = same_word(t, "begin");
        else if (xml_is(x, "instrText")) xml_skip(x);
        else if (xml_is(x, "footnoteReference") || xml_is(x, "endnoteReference")) lose(w, "footnotes");
        else if (xml_is(x, "commentReference")) lose(w, "comments");
        else if (xml_is(x, "Fallback")) xml_skip(x);
        else if (xml_is(x, "txbxContent")) lose(w, "text boxes"), xml_skip(x);
        else if (xml_is(x, "chart") || xml_is(x, "relIds")) lose(w, "charts and diagrams");
        else if (xml_is(x, "extent")) {
            wide = xml_attribute(x, "cx", t, sizeof(t)) ? atoi(t) / 12700.0 : 0, high = xml_attribute(x, "cy", t, sizeof(t)) ? atoi(t) / 12700.0 : 0;
        } else if (xml_is(x, "blip") && (xml_attribute(x, "r:embed", t, sizeof(t)) || xml_attribute(x, "embed", t, sizeof(t)))) load_picture(l, t, wide, high);
        else if (xml_is(x, "imagedata") && (xml_attribute(x, "r:id", t, sizeof(t)))) load_picture(l, t, 0, 0);
    }
}

static void load_para(Load *l, Xml *x) {
    int depth = x->depth, caps = 0, formed = 0, first = l->w->count - (last_para(l->w)->number == -1);
    Words *w = l->w;
    Para *p = new_para(l);
    WordLook look = l->usual, end = {0};
    Form form = l->usual_form;
    char style[64] = "", t[600];
    l->link = 0;
    for (int k; (k = xml_next(x)) != XML_END;) {
        if (k == XML_CLOSE && x->depth < depth) break;
        if (k == XML_CLOSE && xml_is(x, "hyperlink")) l->link = 0;
        if (k != XML_OPEN) continue;
        if (xml_is(x, "pPr")) {
            Form direct = form_unset();
            read_form(x, &direct, style, &end, l);
            const Style *s = style_of(l, style);
            for (int i = 0; !s && i < l->style_count; i++) if (l->styles[i].is_default && l->styles[i].paragraph) s = &l->styles[i];
            p->kind = (unsigned char)kind_of_style(l, s);
            style_over(l, s, &look, &form, &caps);
            form_over(&form, &direct), formed = 1;
        } else if (!formed && (xml_is(x, "r") || xml_is(x, "hyperlink"))) {
            for (int i = 0; i < l->style_count; i++) if (l->styles[i].is_default && l->styles[i].paragraph) style_over(l, &l->styles[i], &look, &form, &caps);
            formed = 1;
        }
        if (xml_is(x, "r")) load_run(l, x, look, caps);
        else if (xml_is(x, "hyperlink")) {
            const Link *a = xml_attribute(x, "r:id", t, sizeof(t)) ? link_of(l->links, l->link_count, t) : NULL;
            l->link = a && a->outside ? words_link(w, a->to) : 0;
        } else if (xml_is(x, "del") || xml_is(x, "moveFrom") || xml_is(x, "Fallback")) { if (!x->empty) xml_skip(x); }
        else if (xml_is(x, "oMath")) lose(w, "the look of formulas");
    }
    l->link = 0;
    /* The form is for all of them, if a page began in between. */
    for (int i = first < 0 ? 0 : first; i < w->count; i++) {
        p = &w->paras[i];
        look_over(&look, &end);
        WordLook own = own_look(w, p, look);
        if (!p->len) p->end_look = (unsigned short)words_look(w, &own);
        if (form.align != UNSET) p->align = (unsigned char)form.align;
        if (form.new_page == 1 && i == first && w->count > 1 && !p->table) p->new_page = 1;
        int kind = form.num != UNSET ? list_kind(l, form.num, form.level == UNSET ? 0 : form.level) : 0;
        if (kind) {
            p->list = (unsigned char)kind, p->level = (unsigned char)(form.level == UNSET ? 0 : form.level > 8 ? 8 : form.level);
            if (kind == LIST_NUMBERS) p->follow = l->last_num == form.num, l->last_num = form.num;
        } else {
            if (form.indent != UNSET) p->indent = short_of(form.indent < 0 ? 0 : form.indent > 400 ? 400 : form.indent);
            if (form.first != UNSET) p->first = short_of(form.first > 200 ? 200 : form.first < -p->indent ? -p->indent : form.first);
            if (p->kind == PARA_QUOTE) p->indent = p->first = 0;
        }
        p->before = short_of(form.before == UNSET ? 0 : form.before), p->after = short_of(form.after == UNSET ? 0 : form.after);
        if (form.context == 1 && kind) { /* (no room between the points of a list, but behind the last one) */
            p->before = 0;
            if (i && p[-1].list && words_same_cell(p, p - 1)) p[-1].after = 0;
        }
        if (p->before < 0) p->before = 0;
        if (p->after < 0) p->after = 0;
        if (form.spacing != UNSET && form.spacing) {
            double percent = form.exact == 1 ? form.spacing * 5.0 / ((look.size ? look.size : 22) / 2.0 * 1.117) : form.spacing * 104.0 / 240; /* (a 20th of a point, or a 240th of a line) */
            p->spacing = short_of(percent < 50 ? 50 : percent > 500 ? 500 : percent + 0.5);
        }
    }
}

static void load_table(Load *l, Xml *x) {
    Words *w = l->w;
    Spot *spots = NULL;
    int depth = x->depth, count = 0, grid = 0, lines = 0, was_table = l->table, was_row = l->row, was_col = l->col, first_para;
    float widths[TABLE_COLS] = {0};
    char t[80];
    if (was_table || l->depth > 0) { /* one inside another: its text goes into the cell */
        lose(w, "tables within tables");
        return;
    }
    WordTable *tables = realloc(w->tables, sizeof(*tables) * (size_t)(w->table_count + 1));
    if (!tables) { xml_skip(x); return; }
    w->tables = tables;
    memset(&tables[w->table_count++], 0, sizeof(*tables));
    l->table = w->table_count, l->row = -1, l->col = 0, l->depth++;
    first_para = last_para(w)->number == -1 ? w->count - 1 : w->count;
    int span = 1, filled = 0; /* filled: how many paragraphs there were when the cell began */
    for (int k; (k = xml_next(x)) != XML_END;) {
        if (k == XML_CLOSE) {
            if (x->depth < depth) break;
            if (xml_is(x, "tc") && count) {
                if (w->count == filled && last_para(w)->number != -1 && l->row >= 0) new_para(l);
                else if (last_para(w)->number == -1) new_para(l);
                l->col += spots[count - 1].span;
            }
            continue;
        }
        if (k != XML_OPEN) continue;
        if (xml_is(x, "gridCol") && grid < TABLE_COLS) widths[grid++] = (float)xml_number(x, "w", 0) / 20;
        else if (xml_is(x, "tblStyle") && xml_attribute(x, "val", t, sizeof(t))) lines |= has_word(t, "grid") || has_word(t, "list") || has_word(t, "table");
        else if (xml_is(x, "tblBorders")) {
            int inner = x->depth;
            lines = 0;
            for (int j; (j = xml_next(x)) != XML_END && !(j == XML_CLOSE && x->depth < inner);) if (j == XML_OPEN && xml_attribute(x, "val", t, sizeof(t)) && !same_word(t, "none") && !same_word(t, "nil")) lines = 1;
        } else if (xml_is(x, "tr")) l->row++, l->col = 0;
        else if (xml_is(x, "tc")) {
            if (l->row < 0) l->row = 0;
            if (l->col >= TABLE_COLS || l->row >= 5000) { xml_skip(x); lose(w, "columns beyond the 32nd"); continue; }
            if (count % 64 == 0) { Spot *p = realloc(spots, sizeof(*p) * (size_t)(count + 64)); if (!p) break; spots = p; }
            spots[count++] = (Spot){l->row, l->col, 1, 0}, span = 1, filled = w->count;
        } else if (xml_is(x, "gridSpan") && count) {
            span = xml_number(x, "val", 1), spots[count - 1].span = span < 1 ? 1 : l->col + span > TABLE_COLS ? TABLE_COLS - l->col : span;
        } else if (xml_is(x, "shd") && count && xml_attribute(x, "fill", t, sizeof(t))) { unsigned c = hex_color(t); if (c != (WORD_COLOR | 0xFFFFFF)) spots[count - 1].fill = c; }
        else if (xml_is(x, "p")) load_para(l, x);
        else if (xml_is(x, "tbl")) load_table(l, x);
        else if (xml_is(x, "del")) xml_skip(x);
    }
    finish_table(w, l->table, first_para, spots, count, l->row + 1, widths, lines);
    free(spots);
    l->table = was_table, l->row = was_row, l->col = was_col, l->depth--;
}

/* The text of a header or footer, on one line. */
static void load_line(Load *l, const char *id, char out[200], int *numbers) {
    const Link *a = link_of(l->links, l->link_count, id);
    size_t len, n = 0;
    unsigned char *d = a ? part_of(l, a->to, &len) : NULL;
    if (!d) return;
    Xml x;
    int in = 0, field = 0;
    xml_begin(&x, d, len);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        char t[80];
        if (k == XML_OPEN) {
            in = xml_is(&x, "t") ? 1 : xml_is(&x, "instrText") ? 2 : 0;
            if (xml_is(&x, "fldSimple") && xml_attribute(&x, "instr", t, sizeof(t)) && has_word(t, "PAGE")) *numbers = 1, xml_skip(&x);
            if (xml_is(&x, "fldChar") && xml_attribute(&x, "fldCharType", t, sizeof(t))) field = !same_word(t, "end");
            if (xml_is(&x, "p") && n && n < 198) out[n++] = ' ';
            if (xml_is(&x, "drawing") || xml_is(&x, "pict")) lose(l->w, "pictures at the top or foot of pages"), xml_skip(&x);
            if (xml_is(&x, "Fallback")) xml_skip(&x);
        } else if (k == XML_CLOSE) in = 0;
        else if (in == 2) { char *s = malloc(x.text_len + 1); if (s) { xml_plain(x.text, x.text_len, s); if (has_word(s, "PAGE")) *numbers = 1; free(s); } }
        else if (in == 1 && !field) {
            char *s = malloc(x.text_len + 1);
            if (!s) break;
            xml_plain(x.text, x.text_len, s);
            n += (size_t)snprintf(out + n, 200 - n, "%s", s);
            if (n > 199) n = 199;
            free(s);
        }
    }
    out[n] = 0;
    while (n && out[n - 1] == ' ') out[--n] = 0;
    utf8_trim(out);
    free(d);
}

Words *words_from_docx(const unsigned char *data, size_t len, const char **why) {
    Load l = {.zip = data, .len = len, .last_num = -1};
    size_t n;
    *why = "This is no document, or it is damaged.";
    if (len > 8 && !memcmp(data, "\xD0\xCF\x11\xE0", 4)) { *why = "This is a file of the old kind (.doc) or one with a password: it cannot be read here."; return NULL; }
    unsigned char *d = zip_get(data, len, "word/document.xml", &n, 0);
    Words *w = d ? words_new() : NULL;
    if (!w) { free(d); return NULL; }
    l.w = w;
    w->paras[0].number = -1; /* (not used yet) */
    l.link_count = links_of(&l, "word/_rels/document.xml.rels", &l.links);
    load_styles(&l), load_numbering(&l);
    Xml x;
    char t[40], kind[16];
    /* the paper first: tables and pictures are made to fit it */
    xml_begin(&x, d, n);
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k != XML_OPEN) continue;
        if (xml_is(&x, "pgSz")) {
            float pw = (float)xml_number(&x, "w", 0) / 20, ph = (float)xml_number(&x, "h", 0) / 20;
            if (pw >= 100 && pw < 3000 && ph >= 100 && ph < 3000) w->page_w = pw, w->page_h = ph;
        } else if (xml_is(&x, "pgMar")) {
            w->left = (float)xml_number(&x, "left", 1440) / 20, w->right = (float)xml_number(&x, "right", 1440) / 20, w->top = fabsf((float)xml_number(&x, "top", 1440) / 20), w->bottom = fabsf((float)xml_number(&x, "bottom", 1440) / 20);
        } else if (xml_is(&x, "cols") && xml_number(&x, "num", 1) > 1) lose(w, "columns");
        else if ((xml_is(&x, "headerReference") || xml_is(&x, "footerReference")) && xml_attribute(&x, "type", kind, sizeof(kind)) && same_word(kind, "default")) xml_attribute(&x, "r:id", xml_is(&x, "headerReference") ? l.header : l.footer, sizeof(l.header));
    }
    if (w->left < 0 || w->right < 0 || w->left + w->right > w->page_w - 72) w->left = w->right = 36;
    if (w->top + w->bottom > w->page_h - 72) w->top = w->bottom = 36;
    xml_begin(&x, d, n);
    int body = 0;
    for (int k; (k = xml_next(&x)) != XML_END;) {
        if (k != XML_OPEN) continue;
        if (xml_is(&x, "body")) body = 1;
        if (!body) continue;
        if (xml_is(&x, "p")) load_para(&l, &x);
        else if (xml_is(&x, "tbl")) load_table(&l, &x);
        else if (xml_is(&x, "sectPr") || xml_is(&x, "sdtPr") || xml_is(&x, "del")) xml_skip(&x);
    }
    if (l.header[0]) load_line(&l, l.header, w->header, &w->numbers);
    if (l.footer[0]) load_line(&l, l.footer, w->footer, &w->numbers);
    if (w->paras[0].number == -1) w->paras[0].number = 0;
    if (last_para(w)->table) words_para(w, w->count); /* (to write behind a table) */
    (void)t;
    free(d), free(l.links), free(l.styles), free(l.abstracts), free(l.nums);
    w->changes = 0, w->laid_out = 0;
    return w;
}

/* ---------------------------------------------------------------- writing docx */

#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define SPACES "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
#define DOCS "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define PACK "http://schemas.openxmlformats.org/package/2006/"
#define DRAW "http://schemas.openxmlformats.org/drawingml/2006/"
static const char *const KIND_ID[PARA_KINDS] = {"Normal", "Title", "Heading1", "Heading2", "Heading3", "Quote", "Code"};
static const char *const KIND_NAME[PARA_KINDS] = {"Normal", "Title", "heading 1", "heading 2", "heading 3", "Quote", "Code"};
static const char *const FONT_NAME[] = {"", "Arial", "Times New Roman", "Courier New"};

static void add_part(ZipOut *z, const char *name, XmlOut *o) {
    if (o->failed) z->failed = 1;
    else zip_put(z, name, o->s, o->len);
    free(o->s);
    memset(o, 0, sizeof(*o));
}
static void put_look(XmlOut *o, const WordLook *l, const char *extra) {
    if (!extra[0] && !l->font && !l->bold && !l->italic && !l->underline && !l->strike && !l->raise && !l->size && !l->ink && !l->mark && !l->link) return;
    xml_put(o, "<w:rPr>%s", extra);
    if (l->font) xml_put(o, "<w:rFonts w:ascii=\"%s\" w:hAnsi=\"%s\" w:cs=\"%s\"/>", FONT_NAME[l->font & 3], FONT_NAME[l->font & 3], FONT_NAME[l->font & 3]);
    if (l->bold) xml_put(o, l->bold == 1 ? "<w:b/>" : "<w:b w:val=\"0\"/>");
    if (l->italic) xml_put(o, l->italic == 1 ? "<w:i/>" : "<w:i w:val=\"0\"/>");
    if (l->strike) xml_put(o, "<w:strike/>");
    if (l->ink) xml_put(o, "<w:color w:val=\"%06X\"/>", l->ink & 0xFFFFFF);
    if (l->size) xml_put(o, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", l->size, l->size);
    if (l->underline) xml_put(o, "<w:u w:val=\"single\"/>");
    if (l->mark) xml_put(o, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", l->mark & 0xFFFFFF);
    if (l->raise) xml_put(o, "<w:vertAlign w:val=\"%s\"/>", l->raise == 1 ? "superscript" : "subscript");
    xml_put(o, "</w:rPr>");
}

static void save_styles(ZipOut *z, const Words *w) {
    XmlOut o = {0};
    xml_put(&o, HEAD "<w:styles " SPACES "><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Arial\" w:hAnsi=\"Arial\" w:cs=\"Arial\" w:eastAsia=\"Arial\"/><w:sz w:val=\"22\"/><w:szCs w:val=\"22\"/></w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after=\"140\" w:line=\"265\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults>");
    static const short FORM[PARA_KINDS][3] = {{0, 7, 115}, {0, 10, 105}, {18, 6, 110}, {14, 5, 110}, {11, 4, 110}, {4, 9, 120}, {0, 0, 110}};
    for (int k = 0; k < PARA_KINDS; k++) {
        Para p = {.kind = (unsigned char)k};
        WordLook l = words_full(w, &p, 0);
        xml_put(&o, "<w:style w:type=\"paragraph\"%s w:styleId=\"%s\"><w:name w:val=\"%s\"/>%s%s<w:qFormat/><w:pPr>", k ? "" : " w:default=\"1\"", KIND_ID[k], KIND_NAME[k], k ? "<w:basedOn w:val=\"Normal\"/>" : "", k > PARA_TITLE && k <= PARA_HEAD3 ? "<w:next w:val=\"Normal\"/>" : "");
        if (k >= PARA_TITLE && k <= PARA_HEAD3) xml_put(&o, "<w:keepNext/>");
        xml_put(&o, "<w:spacing w:before=\"%d\" w:after=\"%d\" w:line=\"%d\" w:lineRule=\"auto\"/>", FORM[k][0] * 20, FORM[k][1] * 20, (int)(FORM[k][2] * 240 / 104.0 + 0.5));
        if (k == PARA_QUOTE) xml_put(&o, "<w:ind w:left=\"480\" w:right=\"480\"/>");
        if (k >= PARA_HEAD1 && k <= PARA_HEAD3) xml_put(&o, "<w:outlineLvl w:val=\"%d\"/>", k - PARA_HEAD1);
        xml_put(&o, "</w:pPr>");
        if (l.bold == 2) l.bold = 0;
        if (l.italic == 2) l.italic = 0;
        put_look(&o, &l, ""), xml_put(&o, "</w:style>");
    }
    xml_put(&o, "<w:style w:type=\"character\" w:styleId=\"Hyperlink\"><w:name w:val=\"Hyperlink\"/><w:rPr><w:color w:val=\"1D5FA8\"/><w:u w:val=\"single\"/></w:rPr></w:style>");
    xml_put(&o, "<w:style w:type=\"table\" w:default=\"1\" w:styleId=\"TableNormal\"><w:name w:val=\"Normal Table\"/><w:tblPr><w:tblInd w:w=\"0\" w:type=\"dxa\"/><w:tblCellMar><w:left w:w=\"108\" w:type=\"dxa\"/><w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr></w:style></w:styles>");
    add_part(z, "word/styles.xml", &o);
}

static void put_para(XmlOut *o, Words *w, const Para *p, int num, int *drawing) {
    char marker[24], t[1000];
    (void)marker;
    xml_put(o, "<w:p>");
    int plain = !p->kind && !p->list && !p->new_page && !p->indent && !p->first && p->before < 0 && p->after < 0 && !p->spacing && !p->align && (p->len || !p->end_look);
    if (!plain) {
        xml_put(o, "<w:pPr>");
        if (p->kind) xml_put(o, "<w:pStyle w:val=\"%s\"/>", KIND_ID[p->kind]);
        if (p->new_page) xml_put(o, "<w:pageBreakBefore/>");
        if (p->list) xml_put(o, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>", p->level, num);
        int after = p->after < 0 && p->list ? 3 : p->after;
        if (p->before >= 0 || after >= 0 || p->spacing) {
            xml_put(o, "<w:spacing");
            if (p->before >= 0) xml_put(o, " w:before=\"%d\"", p->before * 20);
            if (after >= 0) xml_put(o, " w:after=\"%d\"", after * 20);
            if (p->spacing) xml_put(o, " w:line=\"%d\" w:lineRule=\"auto\"", (int)(p->spacing * 240 / 104.0 + 0.5));
            xml_put(o, "/>");
        }
        if (!p->list && (p->indent || p->first)) xml_put(o, p->first < 0 ? "<w:ind w:left=\"%d\" w:hanging=\"%d\"/>" : "<w:ind w:left=\"%d\" w:firstLine=\"%d\"/>", p->indent * 20, (p->first < 0 ? -p->first : p->first) * 20);
        if (p->align) xml_put(o, "<w:jc w:val=\"%s\"/>", p->align == TEXT_MIDDLE ? "center" : p->align == TEXT_RIGHT ? "right" : "both");
        if (!p->len && p->end_look) { WordLook l = w->looks[p->end_look]; l.link = 0; put_look(o, &l, ""); }
        xml_put(o, "</w:pPr>");
    }
    int link = 0;
    for (int k = 0; k < p->len;) {
        int e = k + 1;
        while (e < p->len && p->looks[e] == p->looks[k]) e++;
        const WordLook *l = &w->looks[p->looks[k]];
        if (l->link != link) {
            if (link) xml_put(o, "</w:hyperlink>");
            if ((link = l->link)) xml_put(o, "<w:hyperlink r:id=\"rIdL%d\">", link);
        }
        if (l->picture) {
            int n = ++*drawing;
            xml_put(o, "<w:r><w:drawing><wp:inline xmlns:wp=\"" DRAW "wordprocessingDrawing\" distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"%d\" cy=\"%d\"/><wp:docPr id=\"%d\" name=\"Picture %d\"/>", l->wide * 12700, l->high * 12700, n, n);
            xml_put(o, "<a:graphic xmlns:a=\"" DRAW "main\"><a:graphicData uri=\"" DRAW "picture\"><pic:pic xmlns:pic=\"" DRAW "picture\"><pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"Picture %d\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"rIdP%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>", n, n, l->picture);
            xml_put(o, "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>", l->wide * 12700, l->high * 12700);
            k += 3;
            continue;
        }
        xml_put(o, "<w:r>"), put_look(o, l, l->link ? "<w:rStyle w:val=\"Hyperlink\"/>" : "");
        for (int at = k; at < e;) {
            if (p->text[at] == '\t') { xml_put(o, "<w:tab/>"), at++; continue; }
            if (p->text[at] == '\n') { xml_put(o, "<w:br/>"), at++; continue; }
            int n = 0;
            while (at + n < e && n < 900 && p->text[at + n] != '\n' && p->text[at + n] != '\t') n++;
            while (n > 1 && at + n < e && (p->text[at + n] & 0xC0) == 0x80) n--;
            memcpy(t, p->text + at, (size_t)n), t[n] = 0, at += n;
            xml_put(o, "<w:t xml:space=\"preserve\">"), xml_escaped(o, t), xml_put(o, "</w:t>");
        }
        xml_put(o, "</w:r>"), k = e;
    }
    if (link) xml_put(o, "</w:hyperlink>");
    xml_put(o, "</w:p>");
}

unsigned char *words_to_docx(Words *w, size_t *len) {
    ZipOut z = {0};
    XmlOut o = {0};
    int drawing = 0, num = 1; /* list 1: the dots; from 2 on each numbered list its own */
    unsigned *used = calloc((size_t)w->picture_count + 1, sizeof(unsigned));
    char name[80];
    if (!used) return NULL;
    for (int i = 0; i < w->count; i++) for (int k = 0; k < w->paras[i].len; k++) { int n = w->looks[w->paras[i].looks[k]].picture; if (n) used[n] = 1; }
#define TYPE "application/vnd.openxmlformats-officedocument.wordprocessingml."
    xml_put(&o, HEAD "<Types xmlns=\"" PACK "content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/><Default Extension=\"gif\" ContentType=\"image/gif\"/><Default Extension=\"bmp\" ContentType=\"image/bmp\"/>");
    xml_put(&o, "<Override PartName=\"/word/document.xml\" ContentType=\"" TYPE "document.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"" TYPE "styles+xml\"/><Override PartName=\"/word/numbering.xml\" ContentType=\"" TYPE "numbering+xml\"/><Override PartName=\"/word/header1.xml\" ContentType=\"" TYPE "header+xml\"/><Override PartName=\"/word/footer1.xml\" ContentType=\"" TYPE "footer+xml\"/></Types>");
    add_part(&z, "[Content_Types].xml", &o);
    xml_put(&o, HEAD "<Relationships xmlns=\"" PACK "relationships\"><Relationship Id=\"rId1\" Type=\"" DOCS "/officeDocument\" Target=\"word/document.xml\"/></Relationships>");
    add_part(&z, "_rels/.rels", &o);
    /* the text */
    xml_put(&o, HEAD "<w:document " SPACES "><w:body>");
    int table = 0, row = -1, col = -1, broken = 1;
    for (int i = 0; i < w->count; i++) {
        const Para *p = &w->paras[i];
        const WordTable *a = p->table ? &w->tables[p->table - 1] : NULL;
        if (table && (p->table != table || p->row != row || p->col != col)) xml_put(&o, "</w:tc>");
        if (table && (p->table != table || p->row != row)) xml_put(&o, "</w:tr>");
        if (table && p->table != table) { xml_put(&o, "</w:tbl>"); if (p->table) xml_put(&o, "<w:p/>"); }
        if (a && p->table != table) {
            xml_put(&o, "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>");
            static const char *const E[] = {"top", "left", "bottom", "right", "insideH", "insideV"};
            xml_put(&o, "<w:tblBorders>");
            for (int k = 0; k < 6; k++) xml_put(&o, a->lines ? "<w:%s w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"808080\"/>" : "<w:%s w:val=\"nil\"/>", E[k]);
            xml_put(&o, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/></w:tblPr><w:tblGrid>");
            for (int c = 0; c < a->cols; c++) xml_put(&o, "<w:gridCol w:w=\"%d\"/>", (int)(a->widths[c] * 20 + 0.5f));
            xml_put(&o, "</w:tblGrid>"), row = -1;
        }
        if (a && p->row != row) xml_put(&o, "<w:tr>"), col = -1;
        if (a && p->col != col) {
            int cell = p->row * a->cols + p->col;
            float wide = 0;
            for (int c = 0; c < a->span[cell]; c++) wide += a->widths[p->col + c];
            xml_put(&o, "<w:tc><w:tcPr><w:tcW w:w=\"%d\" w:type=\"dxa\"/>", (int)(wide * 20 + 0.5f));
            if (a->span[cell] > 1) xml_put(&o, "<w:gridSpan w:val=\"%d\"/>", a->span[cell]);
            if (a->fill[cell]) xml_put(&o, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", a->fill[cell] & 0xFFFFFF);
            xml_put(&o, "</w:tcPr>");
        }
        table = p->table, row = p->row, col = p->col;
        if (i && !words_same_cell(p, p - 1)) broken = 1;
        if (p->list == LIST_NUMBERS && (num == 1 || (broken && !p->follow))) num++;
        broken = !p->list;
        put_para(&o, w, p, p->list == LIST_DOTS ? 1 : num, &drawing);
    }
    if (table) xml_put(&o, "</w:tc></w:tr></w:tbl><w:p/>");
    xml_put(&o, "<w:sectPr><w:headerReference w:type=\"default\" r:id=\"rIdH\"/><w:footerReference w:type=\"default\" r:id=\"rIdF\"/><w:pgSz w:w=\"%d\" w:h=\"%d\"%s/><w:pgMar w:top=\"%d\" w:right=\"%d\" w:bottom=\"%d\" w:left=\"%d\" w:header=\"560\" w:footer=\"560\" w:gutter=\"0\"/></w:sectPr></w:body></w:document>",
            (int)(w->page_w * 20 + 0.5f), (int)(w->page_h * 20 + 0.5f), w->page_w > w->page_h ? " w:orient=\"landscape\"" : "", (int)(w->top * 20), (int)(w->right * 20), (int)(w->bottom * 20), (int)(w->left * 20));
    add_part(&z, "word/document.xml", &o);
    /* what it refers to */
    xml_put(&o, HEAD "<Relationships xmlns=\"" PACK "relationships\"><Relationship Id=\"rIdS\" Type=\"" DOCS "/styles\" Target=\"styles.xml\"/><Relationship Id=\"rIdN\" Type=\"" DOCS "/numbering\" Target=\"numbering.xml\"/><Relationship Id=\"rIdH\" Type=\"" DOCS "/header\" Target=\"header1.xml\"/><Relationship Id=\"rIdF\" Type=\"" DOCS "/footer\" Target=\"footer1.xml\"/>");
    for (int i = 0; i < w->link_count; i++) xml_put(&o, "<Relationship Id=\"rIdL%d\" Type=\"" DOCS "/hyperlink\" TargetMode=\"External\" Target=\"", i + 1), xml_escaped(&o, w->links[i]), xml_put(&o, "\"/>");
    for (int i = 1; i <= w->picture_count; i++) if (used[i]) xml_put(&o, "<Relationship Id=\"rIdP%d\" Type=\"" DOCS "/image\" Target=\"media/image%d.%s\"/>", i, i, !strcmp(w->pictures[i - 1].kind, "webp") ? "png" : w->pictures[i - 1].kind);
    xml_put(&o, "</Relationships>");
    add_part(&z, "word/_rels/document.xml.rels", &o);
    save_styles(&z, w);
    xml_put(&o, HEAD "<w:numbering " SPACES ">");
    for (int a = 0; a < 2; a++) {
        xml_put(&o, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"hybridMultilevel\"/>", a);
        for (int l = 0; l < 9; l++) {
            static const char *const DOTS[] = {"\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA"}, *const FORMATS[] = {"decimal", "lowerLetter", "decimal"}, *const TEXTS[] = {"%%%d.", "%%%d)", "(%%%d)"};
            xml_put(&o, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"1\"/><w:numFmt w:val=\"%s\"/><w:lvlText w:val=\"", l, a ? FORMATS[l % 3] : "bullet");
            if (a) xml_put(&o, TEXTS[l % 3], l + 1);
            else xml_put(&o, "%s", DOTS[l % 3]);
            xml_put(&o, "\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:hanging=\"360\"/></w:pPr></w:lvl>", 360 * (l + 1));
        }
        xml_put(&o, "</w:abstractNum>");
    }
    xml_put(&o, "<w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>");
    for (int i = 2; i <= num; i++) xml_put(&o, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"1\"/><w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"1\"/></w:lvlOverride></w:num>", i);
    xml_put(&o, "</w:numbering>");
    add_part(&z, "word/numbering.xml", &o);
    xml_put(&o, HEAD "<w:hdr " SPACES "><w:p><w:pPr><w:jc w:val=\"center\"/></w:pPr><w:r><w:t xml:space=\"preserve\">"), xml_escaped(&o, w->header), xml_put(&o, "</w:t></w:r></w:p></w:hdr>");
    add_part(&z, "word/header1.xml", &o);
    xml_put(&o, HEAD "<w:ftr " SPACES "><w:p><w:pPr><w:jc w:val=\"center\"/></w:pPr><w:r><w:t xml:space=\"preserve\">"), xml_escaped(&o, w->footer), xml_put(&o, "%s</w:t></w:r>%s</w:p></w:ftr>", w->footer[0] && w->numbers ? " " : "", w->numbers ? "<w:fldSimple w:instr=\" PAGE \"><w:r><w:t>1</w:t></w:r></w:fldSimple>" : "");
    add_part(&z, "word/footer1.xml", &o);
    for (int i = 1; i <= w->picture_count; i++) {
        if (!used[i]) continue;
        const WordPicture *p = &w->pictures[i - 1];
        const image *pixels;
        size_t n;
        unsigned char *png = NULL;
        if (!strcmp(p->kind, "webp") && (pixels = words_pixels(w, i)) && (png = png_encode(pixels->pixels, pixels->width, pixels->height, pixels->width, 1, &n))) snprintf(name, sizeof(name), "word/media/image%d.png", i), zip_put(&z, name, png, n), free(png);
        else snprintf(name, sizeof(name), "word/media/image%d.%s", i, !strcmp(p->kind, "webp") ? "png" : p->kind), zip_put(&z, name, p->data, p->len);
    }
    free(used);
    return zip_done(&z, len);
}

/* ---------------------------------------------------------------- by name */

static int ends(const char *path, const char *with) {
    size_t n = strlen(path), m = strlen(with);
    return n >= m && !strncasecmp(path + n - m, with, m + 1);
}
Words *words_open(const char *path, const char **why) {
    i64 size;
    if (file_stat(path, &size, NULL) != 0) { *why = "There is no such file."; return NULL; }
    unsigned char *d = size < 0 || size > (i64)300 << 20 ? NULL : malloc((size_t)size + 1);
    if (!d) { *why = "The file is too large."; return NULL; }
    if (file_read(path, d, (size_t)size) != size) { free(d), *why = last_error(); return NULL; }
    d[size] = 0;
    *why = "There is not enough memory.";
    Words *w = ends(path, ".docx") || (size > 4 && (!memcmp(d, "PK\3\4", 4) || !memcmp(d, "\xD0\xCF\x11\xE0", 4))) ? words_from_docx(d, (size_t)size, why)
             : ends(path, ".html") || ends(path, ".htm") ? words_from_html((const char *)d, (size_t)size) : words_from_text((const char *)d, (size_t)size);
    free(d);
    return w;
}
