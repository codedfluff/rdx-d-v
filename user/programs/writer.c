/* writer - a word processor: formatted text on pages, with pictures, tables,
   lists and links. Opens and saves .docx, .html and .txt, prints to .pdf.

     writer [FILE]                    the window
     writer --text FILE               prints only its text
     writer --convert FROM TO         .docx, .html, .txt; TO may be a .pdf

   Ctrl+B, I, U make text bold, slanted, underlined; Ctrl+1, 2, 3 headings,
   Ctrl+0 plain text. "- " or "1. " at the beginning of a line starts a
   list, Tab goes deeper. Ctrl+Enter begins a page, Ctrl+K makes a link
   (Ctrl and a click opens it), Ctrl+F finds, Ctrl+H replaces, Ctrl+P
   prints. Drag a picture's corner to size it, a table's line to move it. */
#include "fileops.h"
#include "gui.h"
#include "libc/math.h"
#include "oneline.h"
#include "png.h"
#include "tools.h"
#include "ui.h"
#include "words.h"

#define ROW 34
#define FOOT 26
#define SCROLL_W 12
#define GAP 18                 /* between the pages */

static gui_window *win;
static canvas *cv, view;       /* view: only where the pages are */
static int W, H, TOP, top, left_x; /* top: how far it is scrolled; TOP: where the pages begin */
static Words *doc;
static char path[PATH_ROOM], said[300];
static int saved_changes, zoom = 100;
static u64 said_at;

static WordPlace at, from;     /* the caret, and the other end of what is chosen */
static float want_x = -1;      /* where up and down try to stay */
static WordLook next_look;     /* chosen for what is typed next */
static int next_set;
static WordPlace typed_at;     /* where typing goes on, to be taken back as one */

enum { HOLD_NONE, HOLD_TEXT, HOLD_BAR, HOLD_PICTURE, HOLD_COLUMN };
static int hold, hold_at, hold_x, hold_y, mx = -1, my = -1, in_menu;
static float hold_a, hold_b;

static int finding, find_row;  /* finding: 1 only finding, 2 replacing, too; find_row: which line has the keyboard */
static oneline find_line, replace_line;

static struct { Words *part; unsigned serial; } copied; /* as it was here, with its pictures */

typedef struct { short x, y, w; int id; const char *tip; } Tool;
static Tool tools[60];
static int tool_count;
enum { T_NEW = 1, T_OPEN, T_SAVE, T_UNDO, T_REDO, T_FIND, T_PICTURE, T_TABLE, T_LINK, T_PAGE, T_PRINT, T_KIND, T_FONT, T_SIZE, T_BOLD, T_ITALIC, T_UNDERLINE, T_STRIKE, T_UP, T_DOWN,
       T_INK, T_MARK, T_PLAIN, T_LEFT, T_MIDDLE, T_RIGHT, T_BLOCK, T_DOTS, T_NUMBERS, T_OUT, T_IN, T_SPACING, T_FIND_NEXT, T_REPLACE, T_REPLACE_ALL, T_FIND_END, T_SMALLER, T_LARGER };

static void draw(void);
static void say(const char *s) { snprintf(said, sizeof(said), "%s", s), said_at = uptime_ms(); }
static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }
static int abs(int a) { return a < 0 ? -a : a; }

static float scale(void) { return 96.0f / 72 * (float)zoom / 100; }
static int px(float points) { return (int)floorf(points * scale() + 0.5f); }
static int page_h(void) { return px(doc->page_h) + GAP; }
static int page_x(void) { int w = px(doc->page_w); return w < view.width ? (view.width - w) / 2 : 12 - left_x; }
static int page_y(int page) { return GAP + page * page_h() - top; }

static int chosen(WordPlace *a, WordPlace *b) {
    int o = words_order(from, at);
    *a = o <= 0 ? from : at, *b = o <= 0 ? at : from;
    return o != 0;
}
static Para *here(void) { return &doc->paras[at.para]; }
/* The look at the caret, or of what is chosen. */
static WordLook look_now(void) {
    WordPlace a, b;
    if (next_set) return next_look;
    if (chosen(&a, &b)) {
        if (a.at < doc->paras[a.para].len) a.at++;
        return words_look_at(doc, a);
    }
    return words_look_at(doc, at);
}
static WordLook full_now(void) { WordLook l = look_now(); return words_full(doc, here(), words_look(doc, &l)); }
/* Is just one picture chosen? Its look, or NULL. */
static const WordLook *picture_now(void) {
    WordPlace a, b;
    if (!chosen(&a, &b) || a.para != b.para || b.at - a.at != 3) return NULL;
    const WordLook *l = &doc->looks[doc->paras[a.para].looks[a.at]];
    return l->picture ? l : NULL;
}

/* ---------------------------------------------------------------- moving */

static void show_caret(void) {
    const PlacedLine *l = &doc->lines[words_line_of(doc, at)];
    const WordLine *n = &doc->paras[l->para].lines[l->line];
    int y = GAP + l->page * page_h() + px(l->y), h = px(n->up + n->down), x = px(words_x_of(doc, l, at.at));
    if (y - top < 8) top = y - 8;
    if (y + h - top > view.height - 8) top = y + h - view.height + 8;
    if (top < 0) top = 0;
    if (px(doc->page_w) >= view.width) {
        if (x - left_x + 12 < 20) left_x = most(0, x - 40);
        if (x - left_x + 12 > view.width - 20) left_x = x - view.width + 60;
    } else left_x = 0;
}
static void scroll(int to) { top = most(0, least(to, GAP + doc->pages * page_h() - view.height)); }

static void go(WordPlace to, int stretch) {
    at = to;
    if (!stretch) from = at;
    next_set = 0, want_x = -1;
    show_caret();
}
static WordPlace step(WordPlace p, int way, int word) {
    const Para *a = &doc->paras[p.para];
    if (way < 0 && p.at == 0) return p.para ? (WordPlace){p.para - 1, doc->paras[p.para - 1].len} : p;
    if (way > 0 && p.at >= a->len) return p.para + 1 < doc->count ? (WordPlace){p.para + 1, 0} : p;
#define BLANK(c) ((c) == ' ' || (c) == '\t' || (c) == '\n')
    if (way < 0) {
        if (word) { while (p.at > 0 && BLANK(a->text[p.at - 1])) p.at--; while (p.at > 0 && !BLANK(a->text[p.at - 1])) p.at--; }
        else p.at = (int)utf8_prev(a->text, p.at);
    } else if (word) { while (p.at < a->len && !BLANK(a->text[p.at])) p.at++; while (p.at < a->len && BLANK(a->text[p.at])) p.at++; }
    else p.at = (int)utf8_next(a->text, a->len, p.at);
    return p;
}

/* The line nearest to a place on a page; within a table's cell only its own. */
static WordPlace place_at(int page, float x, float y) {
    words_lay_out(doc);
    page = most(0, least(page, doc->pages - 1));
    const PlacedCell *in = NULL;
    for (int i = 0; i < doc->cell_count; i++) {
        const PlacedCell *c = &doc->cells[i];
        if (c->page == page && x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h) in = c;
    }
    int best = -1;
    float best_far = 1e9f;
    for (int i = 0; i < doc->line_count; i++) {
        const PlacedLine *l = &doc->lines[i];
        const Para *p = &doc->paras[l->para];
        const WordLine *n = &p->lines[l->line];
        if (l->page != page || (in && (p->table != in->table || p->row != in->row || p->col != in->col))) continue;
        float dy = y < l->y ? l->y - y : y > l->y + n->up + n->down ? y - l->y - n->up - n->down : 0;
        float dx = x < l->x ? l->x - x : x > l->x + p->broken_at ? x - l->x - p->broken_at : 0;
        if (p->table && !in) dy += dx * 0.2f;
        if (dy < best_far) best_far = dy, best = i;
    }
    if (best < 0) return at;
    return (WordPlace){doc->lines[best].para, words_at_x(doc, &doc->lines[best], x)};
}

static void up_down(int way, int stretch) {
    int now = words_line_of(doc, at), best = -1;
    const PlacedLine *l = &doc->lines[now];
    float x = want_x >= 0 ? want_x : words_x_of(doc, l, at.at), y = (float)l->page * 10000 + l->y, best_far = 1e9f;
    for (int i = 0; i < doc->line_count; i++) {
        const PlacedLine *k = &doc->lines[i];
        const Para *p = &doc->paras[k->para];
        float far = ((float)k->page * 10000 + k->y - y) * (float)way;
        if (i == now || far <= 0.01f || ((i < now) != (way < 0) && !p->table)) continue;
        if (p->table && (x < k->x - 7 || x > k->x + p->broken_at + 7)) far += 60;
        if (far < best_far) best_far = far, best = i;
    }
    if (best < 0) go(way < 0 ? (WordPlace){0, 0} : words_end(doc), stretch);
    else go((WordPlace){doc->lines[best].para, words_at_x(doc, &doc->lines[best], x)}, stretch), want_x = x;
}

/* ---------------------------------------------------------------- changing */

static void begin(int typing) { words_step(doc, typing); }
static int delete_chosen(void) {
    WordPlace a, b;
    if (!chosen(&a, &b)) return 0;
    words_delete(doc, &a, b), at = from = a;
    return 1;
}
static void type(const char *s, int n) {
    WordLook l = look_now();
    if (words_order(at, typed_at) || words_order(at, from)) begin(0);
    begin(1);
    if (delete_chosen() && !next_set && !here()->len) l = look_now();
    if (l.link && !next_set) { /* a link ends where it ends */
        const Para *p = here();
        if (at.at >= p->len || doc->looks[p->looks[at.at]].link != l.link) l.link = 0;
    }
    int look = words_look(doc, &l);
    words_insert(doc, &at, s, n, look);
    from = at, typed_at = at, next_set = 0, want_x = -1;
    show_caret();
}

static void each_look(void (*change)(WordLook *l, int value), int value) {
    WordPlace a, b;
    if (chosen(&a, &b)) begin(0), words_set_look(doc, a, b, change, value);
    else {
        if (!next_set) next_look = look_now(), next_set = 1;
        change(&next_look, value);
        if (!here()->len) begin(0), words_set_look(doc, at, at, change, value);
    }
}
static void each_para(void (*change)(Para *p, int value), int value) {
    WordPlace a, b;
    chosen(&a, &b), begin(0);
    words_set_para(doc, a.para, b.para, change, value);
    show_caret();
}
static void set_bold(WordLook *l, int v) { l->bold = (unsigned char)v; }
static void set_italic(WordLook *l, int v) { l->italic = (unsigned char)v; }
static void set_underline(WordLook *l, int v) { l->underline = (unsigned char)v; }
static void set_strike(WordLook *l, int v) { l->strike = (unsigned char)v; }
static void set_raise(WordLook *l, int v) { l->raise = (unsigned char)v; }
static void set_font(WordLook *l, int v) { l->font = (unsigned char)v; }
static void set_size(WordLook *l, int v) { l->size = (short)v; }
static void set_ink(WordLook *l, int v) { l->ink = (unsigned)v; }
static void set_mark(WordLook *l, int v) { l->mark = (unsigned)v; }
static void set_link(WordLook *l, int v) { l->link = (short)v; }
static void set_plain(WordLook *l, int v) { WordLook k = {.picture = l->picture, .wide = l->wide, .high = l->high, .link = l->link}; (void)v, *l = k; }
static void set_wide(WordLook *l, int v) { if (l->picture) l->wide = (short)(v >> 16), l->high = (short)(v & 0xFFFF); }
static void set_kind(Para *p, int v) { p->kind = (unsigned char)v, p->before = p->after = -1, p->spacing = 0; if (v && v != PARA_QUOTE) p->list = 0; }
static void set_align(Para *p, int v) { p->align = (unsigned char)v; }
static void set_list(Para *p, int v) { p->list = (unsigned char)v, p->follow = 0; if (!v) p->level = 0; else p->indent = p->first = 0; }
static void set_level(Para *p, int v) {
    if (p->list) p->level = (unsigned char)most(0, least(8, p->level + v));
    else p->indent = (short)most(0, least(360, p->indent + v * 18));
}
static void set_spacing(Para *p, int v) { p->spacing = (short)v; }
static void set_new_page(Para *p, int v) { p->new_page = (unsigned char)v; }
static void set_follow(Para *p, int v) { p->follow = (unsigned char)v; }

static void enter(int mods) {
    begin(0), delete_chosen();
    Para *p = here();
    if (mods & MOD_SHIFT) { type("\v", 1); return; }
    if (p->list && !p->len) { words_set_para(doc, at.para, at.para, p->level ? set_level : set_list, p->level ? -1 : 0); return; }
    int heading = p->kind >= PARA_TITLE && p->kind <= PARA_HEAD3 && at.at == p->len;
    WordLook l = look_now();
    words_split(doc, &at);
    if (heading) words_set_para(doc, at.para, at.para, set_kind, PARA_TEXT), here()->end_look = 0;
    else if (!here()->len) l.link = 0, here()->end_look = (unsigned short)words_look(doc, &l);
    if ((mods & MOD_CTRL) && !here()->table) words_set_para(doc, at.para, at.para, set_new_page, 1);
    from = at, want_x = -1, typed_at = (WordPlace){-1, 0};
    show_caret();
}

static void backspace(int forward, int word) {
    Para *p = here();
    int typing = !word && !words_order(at, typed_at) && !words_order(at, from);
    if (!typing) begin(0);
    begin(1);
    if (delete_chosen()) { show_caret(); return; }
    if (!forward && at.at == 0) { /* what the paragraph has goes first */
        void (*less)(Para *, int) = p->list ? set_list : p->indent ? set_level : p->new_page ? set_new_page : NULL;
        if (less) { words_set_para(doc, at.para, at.para, less, less == set_level ? -1 : 0); return; }
    }
    WordPlace to = step(at, forward ? 1 : -1, word);
    if (to.para != at.para && !words_same_cell(&doc->paras[to.para], p)) {
        /* an empty paragraph behind or before a table can go, if another one follows */
        if (!p->len && !p->table && at.para > 0 && at.para + 1 < doc->count && !doc->paras[at.para + 1].table) {
            WordPlace a = at, b = {at.para + 1, 0};
            words_delete(doc, &a, b), at = from = a;
            if (!forward) at = from = to;
        } else if (!forward) go(to, 0);
        return;
    }
    words_delete(doc, &at, to);
    from = at, typed_at = at, want_x = -1;
    show_caret();
}

/* Text that begins a list: "- ", "* ", "1. ". */
static void maybe_list(void) {
    Para *p = here();
    int n = at.at;
    if (p->list || p->kind || n < 2 || n > 4 || p->text[n - 1] != ' ') return;
    int dots = n == 2 && (p->text[0] == '-' || p->text[0] == '*'), number = n == 3 && p->text[0] == '1' && (p->text[1] == '.' || p->text[1] == ')');
    if (!dots && !number) return;
    WordPlace a = {at.para, 0};
    begin(0), words_delete(doc, &a, at), at = from = typed_at = a;
    words_set_para(doc, at.para, at.para, set_list, dots ? LIST_DOTS : LIST_NUMBERS);
}

static void tab(int back) {
    Para *p = here();
    WordPlace a, b;
    if (p->table) { /* to the next cell; after the last one there is a new row */
        int i = at.para;
        while (i >= 0 && i < doc->count && words_same_cell(&doc->paras[i], p)) i += back ? -1 : 1;
        if (i < 0) return;
        if (i >= doc->count || doc->paras[i].table != p->table) {
            if (back) return;
            int table = p->table, rows = doc->tables[table - 1].rows;
            begin(0), words_table_row(doc, table, rows, 1);
            for (i = 0; i < doc->count && !(doc->paras[i].table == table && doc->paras[i].row == rows); i++) ;
            if (i >= doc->count) return;
        }
        go((WordPlace){i, doc->paras[i].len}, 0);
        from = (WordPlace){i, 0};
        while (from.para > 0 && words_same_cell(&doc->paras[from.para - 1], &doc->paras[i])) from.para--;
        return;
    }
    int several = chosen(&a, &b) && a.para != b.para;
    if (several || (p->list && at.at == 0) || back) each_para(set_level, back ? -1 : 1);
    else type("\t", 1);
}

/* ---------------------------------------------------------------- the clipboard */

static void copy(int cut) {
    WordPlace a, b;
    size_t n, m;
    if (!chosen(&a, &b)) return;
    const WordLook *l = picture_now();
    const image *pic = l ? words_pixels(doc, l->picture) : NULL;
    if (pic) {
        canvas c = {.pixels = pic->pixels, .width = pic->width, .height = pic->height, .stride = pic->width};
        gui_clipboard_set_picture(&c, 0, 0, c.width, c.height);
    } else {
        char *text = words_to_text(doc, a, b, &n), *html = words_to_html(doc, a, b, 0, &m);
        if (text && n > GUI_CLIPBOARD_MAX) say("That is too much for the clipboard: only the beginning is there."), n = GUI_CLIPBOARD_MAX;
        if (text && (!html || gui_clipboard_set_formatted(text, (int)n, html) != 0)) gui_clipboard_set(text, (int)n);
        free(text), free(html);
    }
    words_free(copied.part);
    copied.part = words_part(doc, a, b), copied.serial = gui_clipboard_serial();
    if (cut) begin(0), delete_chosen(), show_caret();
}

static void put_picture(const void *data, size_t len) {
    int n = words_picture(doc, data, len);
    const image *p = n ? words_pixels(doc, n) : NULL;
    if (!p || !p->width || !p->height) { say("This picture cannot be read."); return; }
    float w = (float)p->width * 0.75f, h = (float)p->height * 0.75f, most_w = here()->table && here()->broken_at > 20 ? here()->broken_at : doc->page_w - doc->left - doc->right, most_h = (doc->page_h - doc->top - doc->bottom) * 0.8f;
    if (w > most_w) h *= most_w / w, w = most_w;
    if (h > most_h) w *= most_h / h, h = most_h;
    WordLook l = {.picture = (short)n, .wide = (short)(w < 1 ? 1 : w), .high = (short)(h < 1 ? 1 : h)};
    begin(0), delete_chosen();
    words_insert(doc, &at, WORD_PICTURE, 3, words_look(doc, &l));
    from = at, show_caret();
}

static void paste(int plain) {
    canvas c;
    Words *v = NULL;
    char *html = NULL;
    if (!plain && copied.part && copied.serial == gui_clipboard_serial()) { begin(0), delete_chosen(), words_put(doc, &at, copied.part), from = at, show_caret(); return; }
    if (gui_clipboard_has_picture()) {
        if (gui_clipboard_picture(&c) != 1) return;
        size_t n;
        unsigned char *png = png_encode(c.pixels, c.width, c.height, c.stride, 0, &n);
        if (png) put_picture(png, n);
        free(png), free(c.pixels);
        return;
    }
    if (!plain && (html = gui_clipboard_html())) v = words_from_html(html, strlen(html));
    free(html);
    if (v) begin(0), delete_chosen(), words_put(doc, &at, v), words_free(v);
    else {
        char *t = malloc(GUI_CLIPBOARD_MAX + 1);
        int n = t ? gui_clipboard_get(t, GUI_CLIPBOARD_MAX + 1) : 0;
        size_t m = 0;
        if (n > 0 && (v = words_from_text(t, (size_t)n))) { /* (cleaned of what does not belong into documents) */
            free(t), t = words_to_text(v, (WordPlace){0, 0}, words_end(v), &m), words_free(v);
            WordLook l = look_now();
            l.link = 0;
            begin(0), delete_chosen();
            if (t) words_insert(doc, &at, t, (int)m, words_look(doc, &l));
        }
        free(t);
    }
    from = at, want_x = -1, next_set = 0;
    show_caret();
}

/* ---------------------------------------------------------------- finding */

static int find_next(int back) {
    int n = (int)strlen(find_line.text);
    WordPlace a, b;
    if (!n) return 0;
    chosen(&a, &b);
    WordPlace p = words_find(doc, back ? a : b, find_line.text, n, back);
    if (p.para < 0) { say("It is nowhere in this text."); return 0; }
    const Para *q = &doc->paras[p.para]; /* (letters of another case can be longer or shorter) */
    i64 k = 0, end = p.at;
    unsigned c;
    while (k < n) k += utf8_get(find_line.text + k, n - k, &c), end += utf8_get(q->text + end, q->len - end, &c);
    go((WordPlace){p.para, (int)end}, 0), from = p;
    return 1;
}
static int is_found(void) { /* is what is chosen what is looked for? */
    WordPlace a, b, p;
    if (!chosen(&a, &b) || a.para != b.para || !find_line.text[0]) return 0;
    p = words_find(doc, a, find_line.text, (int)strlen(find_line.text), 0);
    return !words_order(p, a);
}
static void replace(int all) {
    int n = (int)strlen(find_line.text), m = (int)strlen(replace_line.text), count = 0;
    if (!n) return;
    if (!all) {
        if (is_found()) {
            WordLook l = look_now();
            begin(0), delete_chosen(), words_insert(doc, &at, replace_line.text, m, words_look(doc, &l)), from = at;
        }
        find_next(0);
        return;
    }
    begin(0);
    for (WordPlace p = {0, 0}, was = p; count < 100000; was = p, count++) {
        WordPlace q = words_find(doc, p, find_line.text, n, 0);
        if (q.para < 0 || words_order(q, was) < 0) break; /* (round again) */
        const Para *a = &doc->paras[q.para];
        i64 k = 0, end = q.at;
        unsigned c;
        while (k < n) k += utf8_get(find_line.text + k, n - k, &c), end += utf8_get(a->text + end, a->len - end, &c);
        int look = a->looks[q.at];
        p = q;
        words_delete(doc, &p, (WordPlace){q.para, (int)end}), words_insert(doc, &p, replace_line.text, m, look);
        at = from = p;
    }
    char t[60];
    snprintf(t, sizeof(t), count == 1 ? "One place was changed." : "%d places were changed.", count), say(t);
    show_caret();
}

/* ---------------------------------------------------------------- drawing */

static int tool(int x, int y, int w, int id, const char *label, const char *tip, int state) {
    int lit = my >= y + 4 && my < y + ROW - 4 && mx >= x && mx < x + w;
    ui_button(cv, x, y + 4, w, ROW - 8, label, state | (lit && !(state & UI_OFF) ? UI_LIT : 0));
    if (tool_count < 60) tools[tool_count++] = (Tool){(short)x, (short)y, (short)w, id, tip};
    return x + w + 3;
}
static void bars(int x, int y, const short *widths, int on, int align) { /* small lines on a button */
    unsigned c = on ? 0xFFFFFF : UI_INK;
    for (int k = 0; k < 4; k++) ui_box(cv, align == 1 ? x + (14 - widths[k]) / 2 : align == 2 ? x + 14 - widths[k] : x, y + k * 4, widths[k], 1, 0, c, c);
}

static const char *const KIND_NAMES[PARA_KINDS] = {"Text", "Title", "Heading 1", "Heading 2", "Heading 3", "Quotation", "Code"};
static const char *const FONT_NAMES[] = {"As usual", "Sans", "Serif", "Mono"};

static void draw_tools(void) {
    WordLook l = full_now();
    const Para *p = here();
    char t[40];
    ui_toolbar(cv, 0, 0, W, 2 * ROW + 2);
    tool_count = 0;
    int x = 8, y = 1;
    x = tool(x, y, 44, T_NEW, "New", "A new, empty text (Ctrl+N)", 0);
    x = tool(x, y, 48, T_OPEN, "Open", "Open a file (Ctrl+O)", 0);
    x = tool(x, y, 46, T_SAVE, "Save", "Save (Ctrl+S; with Shift: under another name)", 0) + 7;
    x = tool(x, y, 28, T_UNDO, "\xE2\x86\xB6", "Take back (Ctrl+Z)", doc->undo ? 0 : UI_OFF);
    x = tool(x, y, 28, T_REDO, "\xE2\x86\xB7", "Do again (Ctrl+Y)", doc->redo ? 0 : UI_OFF) + 7;
    x = tool(x, y, 60, T_PICTURE, "Picture", "Put in a picture from a file", 0);
    x = tool(x, y, 62, T_TABLE, "Table \xE2\x96\xBE", "A new table, or rows and columns of this one", 0);
    x = tool(x, y, 44, T_LINK, "Link", "Make a link of what is chosen (Ctrl+K)", l.link ? UI_ON : 0) + 7;
    x = tool(x, y, 60, T_PAGE, "Page \xE2\x96\xBE", "Paper, margins, what stands at the top and the foot", 0);
    x = tool(x, y, 46, T_FIND, "Find", "Find and replace (Ctrl+F, Ctrl+H)", finding ? UI_ON : 0);
    x = tool(x, y, 46, T_PRINT, "Print", "Print into a PDF file (Ctrl+P)", 0);
    x = 8, y = ROW;
    snprintf(t, sizeof(t), "%s \xE2\x96\xBE", KIND_NAMES[p->kind]);
    x = tool(x, y, 96, T_KIND, t, "What kind of paragraph it is (Ctrl+0 to 3)", 0);
    snprintf(t, sizeof(t), "%s \xE2\x96\xBE", FONT_NAMES[l.font & 3]);
    x = tool(x, y, 64, T_FONT, t, "The font", 0);
    snprintf(t, sizeof(t), l.size & 1 ? "%d.5 \xE2\x96\xBE" : "%d \xE2\x96\xBE", l.size / 2);
    x = tool(x, y, 52, T_SIZE, t, "How large the letters are", 0) + 7;
    x = tool(x, y, 26, T_BOLD, "B", "Bold (Ctrl+B)", l.bold == 1 ? UI_ON : 0);
    x = tool(x, y, 26, T_ITALIC, "I", "Slanted (Ctrl+I)", l.italic == 1 ? UI_ON : 0);
    x = tool(x, y, 26, T_UNDERLINE, "U", "Underlined (Ctrl+U)", l.underline == 1 && !l.link ? UI_ON : 0);
    x = tool(x, y, 26, T_STRIKE, "S", "Struck out", l.strike == 1 ? UI_ON : 0);
    ui_box(cv, x - 22, y + ROW / 2, 12, 1, 0, l.strike == 1 ? 0xFFFFFF : UI_INK, l.strike == 1 ? 0xFFFFFF : UI_INK);
    x = tool(x, y, 28, T_UP, "x\xC2\xB2", "Above the line", l.raise == 1 ? UI_ON : 0);
    x = tool(x, y, 28, T_DOWN, "x\xE2\x82\x82", "Below the line", l.raise == 2 ? UI_ON : 0);
    int b = x;
    x = tool(x, y, 44, T_INK, "Text", "The colour of the letters", 0);
    ui_box(cv, b + 8, y + ROW - 11, 28, 3, 1, l.ink & 0xFFFFFF, l.ink & 0xFFFFFF), b = x;
    x = tool(x, y, 44, T_MARK, "Mark", "The colour behind them", 0);
    ui_box(cv, b + 8, y + ROW - 11, 28, 3, 1, l.mark ? l.mark & 0xFFFFFF : 0xFFE680, l.mark ? l.mark & 0xFFFFFF : 0xFFE680);
    x = tool(x, y, 26, T_PLAIN, "\xC3\x97", "Without all that: as the paragraph's kind has it (Ctrl+Space)", 0) + 7;
    static const char *const ALIGN[] = {"On the left (Ctrl+L)", "In the middle (Ctrl+E)", "On the right (Ctrl+R)", "Even on both sides (Ctrl+J)"};
    static const short UNEVEN[] = {14, 8, 14, 8}, EVEN[] = {14, 14, 14, 14};
    for (int i = 0; i < 4; i++) { b = x, x = tool(x, y, 28, T_LEFT + i, "", ALIGN[i], p->align == i ? UI_ON : 0); bars(b + 7, y + 11, i == 3 ? EVEN : UNEVEN, p->align == i, i == 3 ? 0 : i); }
    x += 7, b = x;
    x = tool(x, y, 30, T_DOTS, "", "A list", p->list == LIST_DOTS ? UI_ON : 0);
    unsigned c = p->list == LIST_DOTS ? 0xFFFFFF : UI_INK;
    for (int k = 0; k < 3; k++) ui_box(cv, b + 7, y + 10 + k * 5, 3, 3, 1, c, c), ui_box(cv, b + 13, y + 11 + k * 5, 10, 1, 0, c, c);
    x = tool(x, y, 30, T_NUMBERS, "1.", "A list with numbers", p->list == LIST_NUMBERS ? UI_ON : 0);
    x = tool(x, y, 26, T_OUT, "\xE2\x86\x90", "Less far in (Shift+Tab)", p->list ? 0 : p->indent ? 0 : UI_OFF);
    x = tool(x, y, 26, T_IN, "\xE2\x86\x92", "Further in", 0);
    x = tool(x, y, 32, T_SPACING, "\xE2\x86\x95", "How far apart the lines are", 0);
    if (finding) {
        y = 2 * ROW + 2;
        ui_box(cv, 0, y, W, ROW, 0, UI_PANEL, UI_PANEL);
        int room = W - 16 - 52 - (finding == 2 ? 78 + 50 : 0) - 34, f = finding == 2 ? room / 2 - 4 : room - 4;
        ui_field(cv, 8, y + 4, f, ROW - 8, find_line.text, find_row == 0 ? find_line.caret : -1, "Find");
        x = 8 + f + 4;
        if (finding == 2) ui_field(cv, x, y + 4, f, ROW - 8, replace_line.text, find_row == 1 ? replace_line.caret : -1, "Put in its place"), x += f + 4;
        x = tool(x, y, 49, T_FIND_NEXT, "Next", "Find the next one (Enter; with Shift: the one before)", 0);
        if (finding == 2) x = tool(x, y, 75, T_REPLACE, "Replace", "Change this one and find the next", 0), x = tool(x, y, 47, T_REPLACE_ALL, "All", "Change all of them", 0);
        tool(x, y, 28, T_FIND_END, "\xC3\x97", "Enough (Esc)", 0);
    }
}

static unsigned blend(unsigned a, unsigned b, int part) { /* part of 256: how much of b */
    unsigned r = 0;
    for (int s = 0; s < 24; s += 8) r |= (((a >> s & 255) * (unsigned)(256 - part) + (b >> s & 255) * (unsigned)part) >> 8) << s;
    return r;
}
static void shade(int x, int y, int w, int h, unsigned color, int part) {
    canvas *c = &view;
    for (int j = most(0, y); j < least(c->height, y + h); j++) for (int i = most(0, x); i < least(c->width, x + w); i++) c->pixels[(size_t)j * (size_t)c->stride + (size_t)i] = blend(c->pixels[(size_t)j * (size_t)c->stride + (size_t)i], color, part);
}

static void middle_line(const char *t, int x, int y) { /* at the top and the foot */
    float w = (float)pdfout_text_width(t, -1, PDFOUT_SANS, 9);
    ui_letters(&view, x + px((doc->page_w - w) / 2), y, t, (int)strlen(t), PDFOUT_SANS, (int)(9 * scale() * 64), 0x505860);
}

static void draw_text_line(const PlacedLine *l, int x0, int y0) {
    const Para *p = &doc->paras[l->para];
    const WordLine *n = &p->lines[l->line];
    float z = scale();
    int y = y0 + px(l->y), h = px(l->y + n->up + n->down) - px(l->y);
    WordRun r;
    if (y > view.height || y + h < 0) return;
    if (!l->line && p->list) {
        char t[24];
        WordLook k = words_full(doc, p, p->len ? p->looks[0] : p->end_look);
        int style;
        float size, rise;
        words_font(&k, &style, &size, &rise), words_marker(p, t);
        ui_letters(&view, x0 + px(l->x + words_marker_x(p)), y0 + px(l->y + n->up), t, (int)strlen(t), style & 7, (int)((float)k.size / 2 * z * 64), k.ink & 0xFFFFFF);
    }
    for (int i = 0; words_run(doc, l, &i, &r);) {
        int x = x0 + px(r.x), w = px(r.x + r.wide) - px(r.x), base = y0 + px(r.y), line = most(1, (int)(r.size * 0.065f * z + 0.5f));
        unsigned ink = r.look.ink & 0xFFFFFF;
        if (r.look.picture) {
            const image *pic = words_pixels(doc, r.look.picture);
            int high = px(r.look.high);
            if (pic) image_draw(&view, pic, x, base - high, w, high);
            else ui_box(&view, x, base - high, w, high, 0, 0xE1E5EA, 0xE1E5EA);
            continue;
        }
        if (r.look.mark) ui_box(&view, x, base - px(r.size * 0.905f), w, px(r.size * 1.117f), 0, r.look.mark & 0xFFFFFF, r.look.mark & 0xFFFFFF);
        if (r.len) ui_letters(&view, x, base, r.text, r.len, r.style, (int)(r.size * z * 64), ink);
        if (r.look.underline == 1) ui_box(&view, x, base + most(1, px(r.size * 0.1f)), w, line, 0, ink, ink);
        if (r.look.strike == 1) ui_box(&view, x, base - px(r.size * 0.28f), w, line, 0, ink, ink);
    }
    /* what is chosen */
    WordPlace a, b;
    if (!chosen(&a, &b) || l->para < a.para || l->para > b.para) return;
    int s = l->para == a.para ? most(a.at, n->start) : n->start, e = l->para == b.para ? least(b.at, n->end) : n->end;
    int more = l->para < b.para && l->line == p->line_count - 1; /* (the end of a paragraph is chosen, too) */
    if (s > e || (s == e && !more) || (l->para == b.para && b.at < n->start)) return;
    int xa = px(words_x_of(doc, l, s)), xb = px(words_x_of(doc, l, e)) + (more ? 5 : 0);
    if (xb > xa) shade(x0 + xa, y, xb - xa, h, 0x2F80E0, 88);
}

static void draw_pages(void) {
    int x0 = page_x(), pw = px(doc->page_w), ph = px(doc->page_h);
    char t[240];
    unsigned desk = ui_theme(0xC3CEDB);
    ui_box(&view, 0, 0, view.width, view.height, 0, desk, desk);
    for (int page = most(0, (top - GAP) / page_h()); page < doc->pages && page_y(page) < view.height; page++) {
        int y0 = page_y(page);
        ui_shadow(&view, x0, y0, pw, ph, 5, 70);
        ui_box(&view, x0, y0, pw, ph, 0, 0xFFFFFF, 0xFFFFFF);
        if (doc->header[0]) middle_line(doc->header, x0, y0 + px(doc->top / 2 + 3));
        words_foot(doc, page, t, sizeof(t));
        if (t[0]) middle_line(t, x0, y0 + px(doc->page_h - doc->bottom / 2 + 3));
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < doc->cell_count; i++) {
                const PlacedCell *c = &doc->cells[i];
                const WordTable *a = &doc->tables[c->table - 1];
                if (c->page != page) continue;
                int x = x0 + px(c->x), y = y0 + px(c->y), w = px(c->x + c->w) - px(c->x), h = px(c->y + c->h) - px(c->y);
                unsigned fill = a->fill[c->row * a->cols + c->col], line = a->lines ? 0x808080 : 0xD8DEE6; /* (without lines: a hint where they are) */
                if (y > view.height || y + h < 0) continue;
                if (!pass) { if (fill) ui_box(&view, x, y, w, h, 0, fill & 0xFFFFFF, fill & 0xFFFFFF); }
                else ui_frame(&view, x, y, w + 1, h + 1, 0, line);
            }
        for (int i = 0; i < doc->line_count; i++) if (doc->lines[i].page == page) draw_text_line(&doc->lines[i], x0, y0);
    }
    const WordLook *l = picture_now();
    const PlacedLine *k = &doc->lines[words_line_of(doc, at)];
    const WordLine *n = &doc->paras[k->para].lines[k->line];
    int y = page_y(k->page) + px(k->y + n->up);
    if (l) {
        int x = x0 + px(words_x_of(doc, k, from.at < at.at ? from.at : at.at)), w = px(l->wide), h = px(l->high);
        ui_frame(&view, x - 1, y - h - 1, w + 2, h + 2, 0, 0x2F80E0);
        ui_box(&view, x + w - 5, y - 5, 9, 9, 1, 0x2F80E0, 0x2F80E0);
    } else {
        WordLook f = full_now();
        float size = (float)f.size / 2;
        int x = x0 + px(words_x_of(doc, k, at.at)), up = px(size * 0.9f), down = px(size * 0.22f);
        ui_box(&view, x, y - up, zoom > 150 ? 2 : 1, up + down, 0, 0, 0);
    }
}

static void draw(void) {
    static int counted = -1, count, letters;
    static const Words *counted_in;
    cv = &win->pixels, W = win->width, H = win->height;
    TOP = 2 * ROW + 2 + (finding ? ROW : 0);
    gui_pointer(win, 0, TOP, W - SCROLL_W, H - TOP - FOOT, POINT_TEXT);
    view = *cv, view.pixels += (size_t)TOP * (size_t)cv->stride, view.width = W - SCROLL_W, view.height = most(1, H - TOP - FOOT);
    words_lay_out(doc);
    scroll(top);
    draw_pages();
    draw_tools();
    ui_scrollbar(cv, W - SCROLL_W, TOP, SCROLL_W, view.height, top, view.height, GAP + doc->pages * page_h());
    int fy = H - FOOT;
    char t[400], title[GUI_TEXT];
    ui_box(cv, 0, fy, W, FOOT, 0, UI_PANEL, UI_PANEL), ui_box(cv, 0, fy, W, 1, 0, UI_RULE, UI_RULE);
    if (counted != doc->changes || counted_in != doc) counted = doc->changes, counted_in = doc, count = words_count(doc, &letters);
    if (said[0] && uptime_ms() - said_at < 6000) snprintf(t, sizeof(t), "%s", said);
    else snprintf(t, sizeof(t), "Page %d of %d    %d word%s, %d letter%s", doc->lines[words_line_of(doc, at)].page + 1, doc->pages, count, count == 1 ? "" : "s", letters, letters == 1 ? "" : "s");
    ui_text_fit(cv, 12, fy + 5, W - 160, t, UI_SIZE, 0, UI_FAINT);
    snprintf(t, sizeof(t), "%d%%", zoom);
    ui_button(cv, W - 126, fy + 3, 24, 20, "-", my >= fy && mx >= W - 126 && mx < W - 102 ? UI_LIT : 0);
    ui_text(cv, W - 70 - ui_text_width(t, UI_SIZE, 0) / 2, fy + 5, t, UI_SIZE, 0, UI_INK);
    ui_button(cv, W - 36, fy + 3, 24, 20, "+", my >= fy && mx >= W - 36 && mx < W - 12 ? UI_LIT : 0);
    if (hold == HOLD_NONE && !in_menu) for (int i = 0; i < tool_count; i++) if (mx >= tools[i].x && mx < tools[i].x + tools[i].w && my >= tools[i].y + 4 && my < tools[i].y + ROW - 4) ui_tip(cv, mx, my, tools[i].tip);
    const char *name = strrchr(path, '/');
    snprintf(title, sizeof(title), "%s%s - Writer", doc->changes != saved_changes ? "*" : "", path[0] ? name ? name + 1 : path : "Untitled");
    if (strcmp(title, win->title)) gui_set_title(win, title);
    gui_unsaved(win, doc->changes != saved_changes);
    gui_update(win, 0, 0, W, H);
}

/* ---------------------------------------------------------------- files */

static void resized(void) { draw(); }

/* A small window with a question and up to three answers, or a line to fill in. */
static int question(const char *title, const char *what, const char *const *answers, int count, oneline *line) {
    gui_window *w = gui_window_new(420, line ? 134 : 124, title);
    if (!w) return -1;
    gui_want_hover(w);
    int x = -1, y = -1, picked = -2, down = 0;
    while (picked == -2) {
        canvas *c = &w->pixels;
        ui_box(c, 0, 0, w->width, w->height, 0, UI_PANEL, UI_PANEL);
        ui_paragraph(c, 18, 16, w->width - 36, what, UI_SIZE, UI_INK);
        if (line) ui_field(c, 18, 44, w->width - 36, 28, line->text, line->caret, "");
        int bx = w->width - 14, left[4];
        for (int i = count - 1; i >= 0; i--) {
            int bw = ui_text_width(answers[i], UI_SIZE, 0) + 34;
            left[i] = bx -= bw;
            ui_button(c, bx, w->height - 42, bw - 8, 28, answers[i], (i == 0 ? UI_ON : 0) | (y >= w->height - 42 && y < w->height - 14 && x >= bx && x < bx + bw - 8 ? UI_LIT : 0));
        }
        gui_update(w, 0, 0, w->width, w->height);
        gui_message m;
        if (gui_next(&m, -1) < 0) break;
        if (m.window != w->id) { if (m.type == MSG_RESIZED && m.window == win->id) gui_resized(win, &m), draw(); if (m.type == MSG_CLOSE) gui_raise(w); continue; }
        if (m.type == MSG_CLOSE) picked = -1;
        if (m.type == MSG_KEY && m.a == KEY_ESCAPE) picked = -1;
        else if (m.type == MSG_KEY && (m.a == '\n' || m.a == '\r')) picked = 0;
        else if (m.type == MSG_KEY && line) oneline_key(line, m.a, m.d);
        if (m.type == MSG_MOUSE) {
            x = m.a, y = m.b;
            if ((m.c & MOUSE_LEFT) && !down && y >= w->height - 42 && y < w->height - 14) for (int i = 0; i < count; i++) if (x >= left[i] && x < left[i] + ui_text_width(answers[i], UI_SIZE, 0) + 26) picked = i;
            down = m.c & MOUSE_LEFT;
        }
    }
    gui_window_close(w);
    return picked < 0 ? -1 : picked;
}

static int ends(const char *s, const char *with) {
    size_t n = strlen(s), m = strlen(with);
    return n >= m && !strncasecmp(s + n - m, with, m + 1);
}
/* 0, or -1. */
static int write_doc(Words *w, const char *to) {
    size_t n = 0;
    char *d;
    if (ends(to, ".pdf")) {
        PdfOut *o = pdfout_new(path_name(to), "RDX Writer");
        if (!o) return -1;
        words_print(w, o);
        return pdfout_save(o, to);
    }
    if (ends(to, ".html") || ends(to, ".htm")) d = words_to_html(w, (WordPlace){0, 0}, words_end(w), 1, &n);
    else if (ends(to, ".docx")) d = (char *)words_to_docx(w, &n);
    else {
        d = words_to_text(w, (WordPlace){0, 0}, words_end(w), &n);
        char *more = d ? realloc(d, n + 2) : NULL;
        if (more) d = more, d[n++] = '\n';
    }
    int bad = !d || file_put(to, d, n) != 0;
    free(d);
    return bad ? -1 : 0;
}

static int save(int other_name) {
    char to[PATH_ROOM], t[500];
    snprintf(to, sizeof(to), "%s", path);
    if (other_name || !path[0]) {
        if (!path[0]) snprintf(to, sizeof(to), "%s/Text.docx", home_path("Documents"));
        if (!gui_choose_file(win, resized, 1, " .docx .html .txt", to, sizeof(to))) return 0;
    }
    if (!ends(to, ".docx") && strcmp(to, path)) {
        static const char *const A[] = {"Save it like this", "Give up"};
        if (question("Writer", ends(to, ".html") || ends(to, ".htm") ? "A web page keeps the text, its looks and the pictures, but not the pages: no paper, margins, header or footer." : "A .txt file holds only the letters: no fonts, colours, pictures or tables.", A, 2, NULL) != 0) return 0;
    }
    if (ends(to, ".docx") && doc->lost[0] && !strcmp(to, path)) {
        static const char *const A[] = {"Save as another file", "Save all the same", "Give up"};
        snprintf(t, sizeof(t), "The file has something RDX does not know and cannot keep: %s. Save under another name?", doc->lost);
        int k = question("Writer", t, A, 3, NULL);
        if (k == 0) { doc->lost[0] = 0; return save(1); }
        if (k != 1) return 0;
    }
    if (write_doc(doc, to) != 0) { snprintf(t, sizeof(t), "It could not be saved: %s", last_error()), say(t); return 0; }
    snprintf(path, sizeof(path), "%s", to);
    doc->lost[0] = 0, saved_changes = doc->changes;
    begin(0);
    gui_recent_add(path), gui_session(path);
    snprintf(t, sizeof(t), "Saved: %s", path), say(t);
    return 1;
}

static int may_leave(void) {
    if (doc->changes == saved_changes) return 1;
    static const char *const A[] = {"Save", "Do not save", "Give up"};
    char t[360];
    snprintf(t, sizeof(t), "Save the changes to %s?", path[0] ? path_name(path) : "this new text");
    int k = question("Writer", t, A, 3, NULL);
    return k == 0 ? save(0) : k == 1;
}

static void take(Words *w, const char *name) {
    words_free(doc);
    doc = w, at = from = (WordPlace){0, 0}, typed_at = (WordPlace){-1, 0}, top = left_x = 0, next_set = 0, want_x = -1;
    snprintf(path, sizeof(path), "%s", name ? name : "");
    saved_changes = doc->changes;
}
static int open_file(const char *name) {
    const char *why = NULL;
    char t[400];
    Words *w = words_open(name, &why);
    if (!w) { snprintf(t, sizeof(t), "%s: %s", path_name(name), why), say(t); return 0; }
    take(w, name), said[0] = 0;
    if (w->lost[0]) snprintf(t, sizeof(t), "Not shown here: %s", w->lost), say(t);
    gui_recent_add(name), gui_session(name);
    return 1;
}
static int is_picture(const char *name) { return ends(name, ".png") || ends(name, ".jpg") || ends(name, ".jpeg") || ends(name, ".gif") || ends(name, ".bmp") || ends(name, ".webp"); }
static void picture_file(const char *name) {
    i64 size;
    unsigned char *d = file_stat(name, &size, NULL) == 0 && size > 0 && size < 100 << 20 ? malloc((size_t)size) : NULL;
    if (d && file_read(name, d, (size_t)size) == size && image_sniff(d, (size_t)size)) put_picture(d, (size_t)size);
    else say("This picture cannot be read.");
    free(d);
}

static void print(void) {
    char to[PATH_ROOM], t[500], name[120];
    snprintf(name, sizeof(name), "%s", path[0] ? path_name(path) : "Text");
    utf8_trim(name);
    char *dot = strrchr(name, '.');
    if (dot && dot > name) *dot = 0;
    snprintf(to, sizeof(to), "%s/%s.pdf", home_path("Documents"), name);
    if (!gui_choose_file(win, resized, 1, " .pdf", to, sizeof(to))) return;
    if (write_doc(doc, to) != 0) snprintf(t, sizeof(t), "It could not be written: %s", last_error());
    else snprintf(t, sizeof(t), "Printed: %s", to), gui_open(to);
    say(t);
}

/* ---------------------------------------------------------------- menus */

typedef struct { const char *name; unsigned color; } Color;
static const Color MARKS[] = {{"Yellow", 0xFFF06A}, {"Orange", 0xFBCB9A}, {"Red", 0xF6B1AC}, {"Green", 0xBDE6B0}, {"Blue", 0xB6D5F6}, {"Purple", 0xD9C8F0}, {"Grey", 0xDDE2E8}, {"Black", 0x000000}};
static const Color INKS[] = {{"Black", 0x000000}, {"Red", 0xC02A20}, {"Orange", 0xC76A12}, {"Green", 0x2C7A36}, {"Blue", 0x1D5FA8}, {"Purple", 0x6A3FA0}, {"Grey", 0x66768C}, {"White", 0xFFFFFF}};
static int color_menu(int x, int y, const Color *c, const char *none) {
    static unsigned own = 0x1D5FA8;
    gui_menu_item items[12] = {{.label = none}, {0}};
    for (int i = 0; i < 8; i++) items[i + 2] = (gui_menu_item){.label = c[i].name};
    items[11] = (gui_menu_item){.label = "Another colour..."};
    int k = gui_menu(win, x, y, items, 12);
    if (k == 11) return gui_choose_color(win, resized, c == MARKS ? "The colour behind the text" : "The colour of the text", &own, 0) ? (int)(WORD_COLOR | (own & 0xFFFFFF)) : -1;
    return k < 0 ? -1 : k == 0 ? 0 : (int)(WORD_COLOR | c[k - 2].color);
}

static int ask_line_for(const char *title, const char *what, const char *now, oneline *line) {
    static const char *const A[] = {"Use it", "Give up"};
    oneline_set(line, now);
    return question(title, what, A, 2, line) == 0;
}

static void size_menu(int x, int y) {
    static const char *const S[] = {"8", "9", "10", "11", "12", "14", "16", "18", "20", "24", "28", "36", "48", "72", "Another one..."};
    gui_menu_item items[15];
    for (int i = 0; i < 15; i++) items[i] = (gui_menu_item){.label = S[i]};
    int k = gui_menu(win, x, y, items, 15);
    oneline line;
    char now[20];
    snprintf(now, sizeof(now), "%d", full_now().size / 2);
    if (k == 14) {
        if (!ask_line_for("Writer", "How large, in points (4 to 400)", now, &line)) return;
        int v = atoi(line.text) * 2 + (strstr(line.text, ".5") || strstr(line.text, ",5"));
        if (v >= 8 && v <= 800) each_look(set_size, v);
    } else if (k >= 0) each_look(set_size, atoi(S[k]) * 2);
}
static void step_size(int way) {
    static const short S[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72, 96, 144};
    int now = full_now().size, i = 0;
    if (way > 0) { while (i < 15 && S[i] * 2 <= now) i++; }
    else { i = 15; while (i > 0 && S[i] * 2 >= now) i--; }
    each_look(set_size, S[i] * 2);
}

static void link_question(void) {
    WordPlace a, b;
    oneline line;
    WordLook l = look_now();
    int some = chosen(&a, &b);
    if (!some && l.link) { /* the one the caret is in, as a whole */
        const Para *p = here();
        a = b = at;
        while (a.at > 0 && doc->looks[p->looks[a.at - 1]].link == l.link) a.at--;
        while (b.at < p->len && doc->looks[p->looks[b.at]].link == l.link) b.at++;
        some = 1;
    }
    if (!ask_line_for("Link", "The address it leads to (empty: no link)", l.link ? doc->links[l.link - 1] : "https://", &line)) return;
    int n = strcmp(line.text, "https://") ? words_link(doc, line.text) : 0;
    begin(0);
    if (some) words_set_look(doc, a, b, set_link, n);
    else if (n) {
        WordLook k = l;
        k.link = (short)n;
        words_insert(doc, &at, line.text, (int)strlen(line.text), words_look(doc, &k)), from = at;
    }
}
static void open_link(int link) {
    char command[700];
    const char *a = doc->links[link - 1];
    if (strncasecmp(a, "http://", 7) && strncasecmp(a, "https://", 8)) { say("Only links to web pages can be opened."); return; }
    for (const char *s = a; *s; s++) if ((unsigned char)*s <= ' ' || *s == '"') return;
    snprintf(command, sizeof(command), "browser %s", a);
    gui_launch(command);
}

static void after_table(int table, int row, int col) { /* the caret into a cell of it, or near where it was */
    for (int i = 0; i < doc->count; i++) if (doc->paras[i].table == table && doc->paras[i].row == row && doc->paras[i].col <= col && (i + 1 >= doc->count || !words_same_cell(&doc->paras[i], &doc->paras[i + 1])) && (doc->paras[i].col == col || i + 1 >= doc->count || doc->paras[i + 1].row != row || doc->paras[i + 1].col > col)) { go((WordPlace){i, doc->paras[i].len}, 0); return; }
    if (at.para >= doc->count) at.para = doc->count - 1;
    go((WordPlace){at.para, least(at.at, here()->len)}, 0);
}
static void table_menu(int x, int y) {
    const Para *p = here();
    if (!p->table) {
        static const struct { const char *name; int rows, cols; } T[] = {{"2 x 2", 2, 2}, {"3 rows, 2 columns", 3, 2}, {"3 x 3", 3, 3}, {"4 rows, 3 columns", 4, 3}, {"5 rows, 4 columns", 5, 4}, {"Another size...", 0, 0}};
        gui_menu_item items[6];
        for (int i = 0; i < 6; i++) items[i] = (gui_menu_item){.label = T[i].name};
        int k = gui_menu(win, x, y, items, 6), rows, cols;
        if (k < 0) return;
        rows = T[k].rows, cols = T[k].cols;
        if (!rows) {
            oneline line;
            if (!ask_line_for("Table", "Rows x columns (up to 500 x 32)", "10 x 5", &line)) return;
            const char *s = line.text;
            rows = atoi(s);
            while (*s >= '0' && *s <= '9') s++;
            while (*s && !(*s >= '0' && *s <= '9')) s++;
            cols = atoi(s);
            if (rows < 1 || rows > 500 || cols < 1 || cols > TABLE_COLS) { say("That is no size for a table."); return; }
        }
        begin(0), from = at;
        words_table_new(doc, &at, rows, cols), from = at, show_caret();
        return;
    }
    WordPlace a, b;
    chosen(&a, &b);
    const Para *pa = &doc->paras[a.para], *pb = &doc->paras[b.para];
    int table = p->table, row = p->row, col = p->col, join = pa->table == table && pb->table == table && pa->row == pb->row && pa->col != pb->col, apart = doc->tables[table - 1].span[row * doc->tables[table - 1].cols + col] > 1;
    gui_menu_item items[] = {{.label = "Row above"}, {.label = "Row below"}, {.label = "Column on the left"}, {.label = "Column on the right"}, {0}, {.label = "Join the chosen cells", .off = !join}, {.label = "Take the cell apart", .off = !apart}, {.label = "Colour of the cells..."},
        {.label = doc->tables[table - 1].lines ? "Without lines" : "With lines"}, {0}, {.label = "Remove this row"}, {.label = "Remove this column"}, {.label = "Remove the table"}};
    int k = gui_menu(win, x, y, items, 13);
    if (k < 0) return;
    if (k == 7) {
        int c = color_menu(x, y, MARKS, "None");
        if (c >= 0) begin(0), words_table_fill(doc, a.para, b.para, (unsigned)c);
        return;
    }
    begin(0);
    if (k == 0) words_table_row(doc, table, row, 1), after_table(table, row, col);
    if (k == 1) words_table_row(doc, table, row + 1, 1), after_table(table, row + 1, col);
    if (k == 2) words_table_col(doc, table, col, 1), after_table(table, row, col);
    if (k == 3) words_table_col(doc, table, col + 1, 1), after_table(table, row, col + 1);
    if (k == 5) words_table_join(doc, table, row, least(pa->col, pb->col), abs(pa->col - pb->col) + 1), after_table(table, row, col);
    if (k == 6) words_table_join(doc, table, row, col, 1), after_table(table, row, col);
    if (k == 8) words_table_change(doc, table), doc->tables[table - 1].lines ^= 1;
    if (k == 10) words_table_row(doc, table, row, -1), after_table(table, most(0, row - 1), col);
    if (k == 11) words_table_col(doc, table, col, -1), after_table(table, row, most(0, col - 1));
    if (k == 12) words_table_remove(doc, table), after_table(-1, 0, 0);
}

static void page_menu(int x, int y) {
    static const struct { const char *name; float w, h; } P[] = {{"A4", 595.3f, 841.9f}, {"Letter", 612, 792}, {"A5", 419.5f, 595.3f}, {"A3", 841.9f, 1190.6f}};
    static const struct { const char *name; float m; } M[] = {{"Narrow margins", 36}, {"Usual margins", 71}, {"Wide margins", 100}};
    char names[7][40];
    gui_menu_item items[15] = {{0}};
    int wide = doc->page_w > doc->page_h;
    for (int i = 0; i < 4; i++) snprintf(names[i], 40, "%s%s", fabsf((wide ? doc->page_h : doc->page_w) - P[i].w) < 2 ? "\xE2\x9C\x93 " : "", P[i].name), items[i].label = names[i];
    items[5].label = wide ? "Upright" : "Sideways";
    for (int i = 0; i < 3; i++) snprintf(names[4 + i], 40, "%s%s", fabsf(doc->left - M[i].m) < 2 ? "\xE2\x9C\x93 " : "", M[i].name), items[7 + i].label = names[4 + i];
    items[11].label = "Line at the top...", items[12].label = "Line at the foot...", items[13].label = doc->numbers ? "No page numbers" : "Page numbers", items[14].label = "New page here", items[14].keys = "Ctrl+Enter";
    int k = gui_menu(win, x, y, items, 15);
    oneline line;
    if (k < 0) return;
    if (k < 4) doc->page_w = wide ? P[k].h : P[k].w, doc->page_h = wide ? P[k].w : P[k].h;
    if (k == 5) { float t = doc->page_w; doc->page_w = doc->page_h, doc->page_h = t; }
    if (k >= 7 && k < 10) doc->left = doc->right = doc->top = doc->bottom = M[k - 7].m;
    if (k == 11 && ask_line_for("Writer", "What stands at the top of every page", doc->header, &line)) snprintf(doc->header, sizeof(doc->header), "%s", line.text), utf8_trim(doc->header);
    if (k == 12 && ask_line_for("Writer", "What stands at the foot of every page", doc->footer, &line)) snprintf(doc->footer, sizeof(doc->footer), "%s", line.text), utf8_trim(doc->footer);
    if (k == 13) doc->numbers ^= 1;
    if (k == 14) { enter(MOD_CTRL); return; }
    doc->changes++, doc->laid_out = 0; /* (this is not taken back with Ctrl+Z) */
    show_caret();
}

static void tool_does(int id, int x, int y) {
    WordLook l = full_now();
    const Para *p = here();
    switch (id) {
    case T_NEW: if (may_leave()) { Words *w = words_new(); if (w) take(w, NULL); } break;
    case T_OPEN: {
        char name[PATH_ROOM];
        snprintf(name, sizeof(name), "%s", path);
        if (may_leave() && gui_choose_file(win, resized, 0, " .docx .html .htm .txt .md", name, sizeof(name))) open_file(name);
        break;
    }
    case T_SAVE: save(0); break;
    case T_UNDO: case T_REDO: { WordPlace to = at; if (words_undo(doc, id == T_UNDO ? -1 : 1, &to)) typed_at = (WordPlace){-1, 0}, go(to, 0); break; }
    case T_FIND: finding = finding ? 0 : 2, find_row = 0; break;
    case T_FIND_END: finding = 0; break;
    case T_FIND_NEXT: find_next(0); break;
    case T_REPLACE: replace(0); break;
    case T_REPLACE_ALL: replace(1); break;
    case T_PICTURE: {
        char name[PATH_ROOM] = "";
        if (gui_choose_file(win, resized, 0, " .png .jpg .jpeg .gif .bmp .webp", name, sizeof(name))) picture_file(name);
        break;
    }
    case T_TABLE: table_menu(x, y); break;
    case T_LINK: link_question(); break;
    case T_PAGE: page_menu(x, y); break;
    case T_PRINT: print(); break;
    case T_KIND: {
        static const char *const KEYS[PARA_KINDS] = {"Ctrl+0", NULL, "Ctrl+1", "Ctrl+2", "Ctrl+3", NULL, NULL};
        gui_menu_item items[PARA_KINDS];
        for (int i = 0; i < PARA_KINDS; i++) items[i] = (gui_menu_item){.label = KIND_NAMES[i], .keys = KEYS[i]};
        int k = gui_menu(win, x, y, items, PARA_KINDS);
        if (k >= 0) each_para(set_kind, k);
        break;
    }
    case T_FONT: {
        gui_menu_item items[4];
        for (int i = 0; i < 4; i++) items[i] = (gui_menu_item){.label = FONT_NAMES[i]};
        int k = gui_menu(win, x, y, items, 4);
        if (k >= 0) each_look(set_font, k);
        break;
    }
    case T_SIZE: size_menu(x, y); break;
    case T_SMALLER: step_size(-1); break;
    case T_LARGER: step_size(1); break;
    case T_BOLD: each_look(set_bold, l.bold == 1 ? 2 : 1); break;
    case T_ITALIC: each_look(set_italic, l.italic == 1 ? 2 : 1); break;
    case T_UNDERLINE: each_look(set_underline, l.underline != 1); break;
    case T_STRIKE: each_look(set_strike, l.strike != 1); break;
    case T_UP: each_look(set_raise, l.raise == 1 ? 0 : 1); break;
    case T_DOWN: each_look(set_raise, l.raise == 2 ? 0 : 2); break;
    case T_INK: { int c = color_menu(x, y, INKS, "As usual"); if (c >= 0) each_look(set_ink, c); break; }
    case T_MARK: { int c = color_menu(x, y, MARKS, "None"); if (c >= 0) each_look(set_mark, c); break; }
    case T_PLAIN: each_look(set_plain, 0); break;
    case T_LEFT: case T_MIDDLE: case T_RIGHT: case T_BLOCK: each_para(set_align, id - T_LEFT); break;
    case T_DOTS: each_para(set_list, p->list == LIST_DOTS ? 0 : LIST_DOTS); break;
    case T_NUMBERS: each_para(set_list, p->list == LIST_NUMBERS ? 0 : LIST_NUMBERS); break;
    case T_OUT: each_para(set_level, -1); break;
    case T_IN: each_para(set_level, 1); break;
    case T_SPACING: {
        static const short S[] = {0, 104, 120, 156, 208};
        static const gui_menu_item items[] = {{.label = "As usual"}, {.label = "Close"}, {.label = "1.15 lines"}, {.label = "1.5 lines"}, {.label = "2 lines"}};
        int k = gui_menu(win, x, y, items, 5);
        if (k >= 0) each_para(set_spacing, S[k]);
        break;
    }
    default: break;
    }
}
static void do_tool(int id, int x, int y) {
    in_menu = 1, draw(), in_menu = 0; /* (without its tip: a menu may open there) */
    tool_does(id, x, y);
}

static void text_menu(int x, int y) {
    WordPlace a, b;
    int some = chosen(&a, &b), link = look_now().link;
    gui_menu_item items[] = {{.label = "Cut", .keys = "Ctrl+X", .off = !some}, {.label = "Copy", .keys = "Ctrl+C", .off = !some}, {.label = "Paste", .keys = "Ctrl+V"}, {.label = "Paste only the text", .keys = "Ctrl+Shift+V"}, {0},
        {.label = link ? "Change the link..." : "Link...", .keys = "Ctrl+K"}, {.label = "Open the link", .off = !link}, {.label = "Go on with the numbers above", .off = here()->list != LIST_NUMBERS || here()->follow}, {0}, {.label = "Choose all", .keys = "Ctrl+A"}, {.label = here()->table ? "Table..." : "New table..."}};
    switch (gui_menu(win, x, y, items, 11)) {
    case 0: copy(1); break;
    case 1: copy(0); break;
    case 2: paste(0); break;
    case 3: paste(1); break;
    case 5: link_question(); break;
    case 6: open_link(link); break;
    case 7: { /* the first of this list */
        int i = at.para;
        while (i > 0 && doc->paras[i - 1].list && words_same_cell(&doc->paras[i - 1], &doc->paras[i])) i--;
        begin(0), words_set_para(doc, i, i, set_follow, 1);
        break;
    }
    case 9: from = (WordPlace){0, 0}, at = words_end(doc); break;
    case 10: table_menu(x, y); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- keys */

static void set_zoom(int z) {
    float middle = (float)(top + view.height / 2) / scale();
    zoom = most(30, least(400, z));
    scroll((int)(middle * scale()) - view.height / 2);
}

static void key(int k, int mods) {
    int shift = mods & MOD_SHIFT, ctrl = mods & MOD_CTRL, alt = mods & MOD_ALT;
    if (ctrl && k == 6) { finding = finding ? finding : 1, find_row = 0, oneline_set(&find_line, find_line.text); return; }
    if (ctrl && k == 8) { finding = 2, find_row = 0; return; }
    if (finding && !(ctrl && (k == 19 || k == 26 || k == 25))) {
        if (k == KEY_ESCAPE) finding = 0;
        else if (k == '\t' && finding == 2) find_row ^= 1;
        else if (k == '\n' || k == '\r') { if (find_row) replace(0); else find_next(shift != 0); }
        else oneline_key(find_row ? &replace_line : &find_line, k, mods);
        return;
    }
    WordPlace a, b;
    int some = chosen(&a, &b), now;
    const PlacedLine *l;
    switch (k) {
    case KEY_LEFT: go(some && !shift ? a : step(at, -1, ctrl != 0), shift); return;
    case KEY_RIGHT: go(some && !shift ? b : step(at, 1, ctrl != 0), shift); return;
    case KEY_UP: up_down(-1, shift); return;
    case KEY_DOWN: up_down(1, shift); return;
    case KEY_HOME: case KEY_END:
        if (ctrl) { go(k == KEY_HOME ? (WordPlace){0, 0} : words_end(doc), shift); return; }
        now = words_line_of(doc, at), l = &doc->lines[now];
        go((WordPlace){l->para, k == KEY_HOME ? doc->paras[l->para].lines[l->line].start : words_at_x(doc, l, 1e6f)}, shift);
        return;
    case KEY_PAGE_UP: case KEY_PAGE_DOWN: {
        l = &doc->lines[words_line_of(doc, at)];
        float x = words_x_of(doc, l, at.at);
        int y = l->page * page_h() + px(l->y) + (k == KEY_PAGE_UP ? -1 : 1) * (view.height - 40), page = y < 0 ? 0 : y / page_h();
        if (y < 0) go((WordPlace){0, 0}, shift);
        else if (page >= doc->pages) go(words_end(doc), shift);
        else scroll(top + (k == KEY_PAGE_UP ? -1 : 1) * (view.height - 40)), go(place_at(page, x, (float)(y - page * page_h()) / scale()), shift), want_x = x;
        return;
    }
    case KEY_DELETE: backspace(1, ctrl != 0); return;
    case KEY_ESCAPE: from = at; return;
    case KEY_F1 + 2: find_next(shift != 0); return;
    default: break;
    }
    if (k == 127 || (k == '\b' && !ctrl)) backspace(0, ctrl != 0);
    else if (k == '\n' || k == '\r') enter(mods);
    else if (k == '\t') tab(shift != 0);
    else if (ctrl) switch (k) {
        case 1: from = (WordPlace){0, 0}, at = words_end(doc); break;
        case 2: tool_does(T_BOLD, 0, 0); break;
        case 3: copy(0); break;
        case 5: tool_does(T_MIDDLE, 0, 0); break;
        case 9: tool_does(T_ITALIC, 0, 0); break;
        case 11: link_question(); break;
        case 12: tool_does(T_LEFT, 0, 0); break;
        case 14: tool_does(T_NEW, 0, 0); break;
        case 15: tool_does(T_OPEN, 0, 0); break;
        case 16: print(); break;
        case 18: tool_does(T_RIGHT, 0, 0); break;
        case 19: save(shift != 0); break;
        case 21: tool_does(T_UNDERLINE, 0, 0); break;
        case 22: paste(shift != 0); break;
        case 24: copy(1); break;
        case 25: tool_does(T_REDO, 0, 0); break;
        case 26: tool_does(shift ? T_REDO : T_UNDO, 0, 0); break;
        case ' ': tool_does(T_PLAIN, 0, 0); break;
        case '0': each_para(set_kind, PARA_TEXT); break;
        case '1': case '2': case '3': each_para(set_kind, PARA_HEAD1 + k - '1'); break;
        case '+': case '=': set_zoom(zoom + 10); break;
        case '-': set_zoom(zoom - 10); break;
        case '.': case '>': step_size(1); break;
        case ',': case '<': step_size(-1); break;
        default: break;
        }
    else if (k == 22) paste(0);
    else if (k == 10) enter(0);
    else if (k >= ' ' && k < KEY_SPECIAL && !alt) {
        char t[5];
        type(t, utf8_put(t, (unsigned)k));
        if (k == ' ') maybe_list();
    }
}

/* ---------------------------------------------------------------- the mouse */

static WordPlace under(int x, int y, int *page_, float *px_, float *py_) {
    int vy = y - TOP + top - GAP, page = vy < 0 ? 0 : vy / page_h();
    float fx = (float)(x - page_x()) / scale(), fy = (float)(vy - page * page_h()) / scale();
    if (page_) *page_ = page, *px_ = fx, *py_ = fy;
    return place_at(page, fx, fy);
}
/* Is there a picture, or the corner of the one that is chosen? */
static int picture_at(int page, float x, float y, WordPlace *p) {
    WordRun r;
    for (int i = 0; i < doc->line_count; i++) {
        const PlacedLine *l = &doc->lines[i];
        const WordLine *n = &doc->paras[l->para].lines[l->line];
        if (l->page != page || y < l->y - 4 || y > l->y + n->up + n->down + 4) continue;
        for (int k = 0; words_run(doc, l, &k, &r);)
            if (r.look.picture && x >= r.x && x < r.x + r.wide + 4 && y >= r.y - r.look.high && y < r.y + 4) { *p = (WordPlace){l->para, r.at}; return x > r.x + r.wide - 6 && y > r.y - 6 ? 2 : 1; }
    }
    return 0;
}

static void press(int x, int y, int times, int mods) {
    hold = HOLD_NONE;
    if (y < TOP) {
        for (int i = 0; i < tool_count; i++) if (x >= tools[i].x && x < tools[i].x + tools[i].w && y >= tools[i].y + 3 && y < tools[i].y + ROW - 3) { do_tool(tools[i].id, tools[i].x, tools[i].y + ROW - 4); return; }
        if (finding && y >= 2 * ROW + 2) {
            int f = finding == 2 ? (W - 16 - 52 - 128 - 34) / 2 : W;
            find_row = x > 8 + f;
            oneline_click(find_row ? &replace_line : &find_line, x - (find_row ? 8 + f : 8) - 8);
        }
        return;
    }
    if (y >= H - FOOT) {
        if (x >= W - 126 && x < W - 102) set_zoom(zoom - 10);
        else if (x >= W - 36 && x < W - 12) set_zoom(zoom + 10);
        else if (x >= W - 102 && x < W - 36) set_zoom(100);
        return;
    }
    if (x >= W - SCROLL_W) { hold = HOLD_BAR, hold_y = y, hold_at = top; return; }
    int page;
    float fx, fy;
    WordPlace p = under(x, y, &page, &fx, &fy), q;
    /* a column's line? */
    for (int i = 0; i < doc->cell_count && times == 1; i++) {
        const PlacedCell *c = &doc->cells[i];
        if (c->page != page || fy < c->y || fy >= c->y + c->h || fabsf(fx - c->x - c->w) * scale() > 4) continue;
        const WordTable *t = &doc->tables[c->table - 1];
        int col = c->col + most(1, t->span[c->row * t->cols + c->col]) - 1;
        begin(0), words_table_change(doc, c->table);
        hold = HOLD_COLUMN, hold_at = c->table * 100 + col, hold_x = x, hold_a = t->widths[col], hold_b = col + 1 < t->cols ? t->widths[col + 1] : 0;
        return;
    }
    int pic = picture_at(page, fx, fy, &q);
    if (pic) {
        int is = !words_order(q, from) && at.para == q.para && at.at == q.at + 3;
        const WordLook *l = &doc->looks[doc->paras[q.para].looks[q.at]];
        if (is && pic == 2) { hold = HOLD_PICTURE, hold_x = x, hold_y = y, hold_a = l->wide, hold_b = l->high, begin(0); return; }
        go((WordPlace){q.para, q.at + 3}, 0), from = q;
        return;
    }
    if (mods & MOD_CTRL) {
        const Para *a = &doc->paras[p.para];
        int link = p.at < a->len ? doc->looks[a->looks[p.at]].link : 0;
        if (link) { open_link(link); return; }
    }
    if (times == 2) {
        const Para *a = &doc->paras[p.para];
        from = at = p;
#define LETTER(c) (((c) | 32) >= 'a' && ((c) | 32) <= 'z') || ((c) >= '0' && (c) <= '9') || ((c) & 0x80) || (c) == '\''
        while (from.at > 0 && (LETTER(a->text[from.at - 1]))) from.at--;
        while (at.at < a->len && (LETTER(a->text[at.at]))) at.at++;
        next_set = 0;
        return;
    }
    if (times == 3) { from = (WordPlace){p.para, 0}, at = (WordPlace){p.para, doc->paras[p.para].len}; return; }
    int was = top;
    go(p, mods & MOD_SHIFT);
    top = was; /* (what one clicks does not jump) */
    hold = HOLD_TEXT;
}

static void drag(int x, int y) {
    if (hold == HOLD_TEXT) {
        if (y < TOP) scroll(top - 30);
        if (y >= H - FOOT) scroll(top + 30);
        at = under(x, most(TOP, least(y, H - FOOT - 1)), NULL, NULL, NULL), next_set = 0;
    } else if (hold == HOLD_BAR) scroll(hold_at + (int)((i64)(y - hold_y) * (GAP + doc->pages * page_h()) / most(1, view.height)));
    else if (hold == HOLD_PICTURE) {
        float w = hold_a + (float)(x - hold_x) / scale(), k = (float)(y - hold_y) / scale() * hold_a / (hold_b < 1 ? 1 : hold_b), most_w = doc->page_w - doc->left - doc->right, most_h = doc->page_h - doc->top - doc->bottom - 12;
        if (hold_a + k > w) w = hold_a + k;
        if (w > most_w) w = most_w;
        if (w * hold_b / hold_a > most_h) w = most_h * hold_a / hold_b;
        if (w < 8) w = 8;
        float h = w * hold_b / hold_a;
        WordPlace a, b;
        chosen(&a, &b), words_set_look(doc, a, b, set_wide, (int)w << 16 | (h < 1 ? 1 : (int)h));
    } else if (hold == HOLD_COLUMN) {
        WordTable *t = &doc->tables[hold_at / 100 - 1];
        int col = hold_at % 100;
        float by = (float)(x - hold_x) / scale(), all = 0;
        if (by < 20 - hold_a) by = 20 - hold_a;
        if (hold_b > 0 && by > hold_b - 20) by = hold_b - 20;
        for (int c = 0; c < t->cols; c++) all += c == col ? hold_a : t->widths[c];
        if (hold_b <= 0 && all + by > doc->page_w - doc->left - 10) by = doc->page_w - doc->left - 10 - all;
        t->widths[col] = hold_a + by;
        if (hold_b > 0) t->widths[col + 1] = hold_b - by;
        doc->laid_out = 0;
    }
}

/* ---------------------------------------------------------------- without a window */

static int in_terminal(int argc, char **argv) {
    const char *why = NULL;
    int text = !strcmp(argv[1], "--text");
    if ((!text && strcmp(argv[1], "--convert")) || argc < (text ? 3 : 4)) {
        eprintf("usage: writer [FILE], writer --text FILE, writer --convert FROM TO\n");
        return 2;
    }
    Words *w = words_open(argv[2], &why);
    if (!w) { eprintf("writer: %s: %s\n", argv[2], why); return 1; }
    if (text) {
        size_t n;
        words_numbers(w);
        char *t = words_to_text(w, (WordPlace){0, 0}, words_end(w), &n);
        if (t) fd_write(1, t, n), printf("\n");
        return !t;
    }
    if (w->lost[0]) eprintf("writer: not kept: %s\n", w->lost);
    if (write_doc(w, argv[3]) != 0) { eprintf("writer: %s: %s\n", argv[3], last_error()); return 1; }
    return 0;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (argc > 1 && argv[1][0] == '-') return in_terminal(argc, argv);
    win = gui_window_new_resizable(900, 680, "Writer");
    if (!win) { eprintf("writer: the desktop is not running\n"); return 1; }
    gui_want_hover(win), gui_want_files(win, "Open here");
    Words *w = words_new();
    if (!w) return 1;
    take(w, NULL);
    draw();
    if (argc > 1) {
        char whole[PATH_ROOM], folder[PATH_ROOM];
        if (argv[1][0] == '/') snprintf(whole, sizeof(whole), "%s", argv[1]);
        else getcwd(folder, sizeof(folder)), snprintf(whole, sizeof(whole), "%s/%s", strcmp(folder, "/") ? folder : "", argv[1]);
        if (!open_file(whole) && file_stat(whole, NULL, NULL) < 0) snprintf(path, sizeof(path), "%s", whole), say("A new file.");
        draw();
    }
    int buttons = 0, last_x = 0, last_y = 0, times = 0;
    u64 last = 0;
    gui_message m;
    for (;;) {
        int got = gui_next(&m, said[0] ? 1000 : -1);
        if (got < 0) break;
        if (!got) { if (uptime_ms() - said_at >= 6000) said[0] = 0, draw(); continue; }
        if (m.type == MSG_CLOSE) { if (may_leave()) break; gui_stay(win); }
        else if (m.type == MSG_RESIZED) gui_resized(win, &m);
        else if (m.type == MSG_KEY) key(m.a, m.d);
        else if (m.type == MSG_WHEEL) { if (m.d & MOD_CTRL) set_zoom(zoom - m.c * 10); else scroll(top + m.c * 48); }
        else if (m.type == MSG_DROP) {
            char name[PATH_ROOM];
            if (gui_dropped_file(name, sizeof(name)) != 0) continue;
            if (is_picture(name)) go(under(m.a, m.b, NULL, NULL, NULL), 0), picture_file(name);
            else if (may_leave()) open_file(name);
        } else if (m.type == MSG_MOUSE) {
            int left = m.c & ~buttons & MOUSE_LEFT, right = m.c & ~buttons & MOUSE_RIGHT, were = mx, wy = my;
            mx = m.a, my = m.b, buttons = m.c;
            if (left) {
                times = uptime_ms() - last < 400 && abs(mx - last_x) < 4 && abs(my - last_y) < 4 && times < 3 ? times + 1 : 1;
                last = uptime_ms(), last_x = mx, last_y = my;
                press(mx, my, times, m.d);
            } else if (right) {
                if (my >= TOP && my < H - FOOT) {
                    WordPlace a, b, p = under(mx, my, NULL, NULL, NULL);
                    if (!chosen(&a, &b) || words_order(p, a) < 0 || words_order(p, b) > 0) { int was = top; go(p, 0), top = was; }
                    draw(), text_menu(mx, my);
                }
                buttons = 0;
            } else if (hold && (m.c & MOUSE_LEFT)) drag(mx, my);
            else if (hold) hold = HOLD_NONE;
            else if (were == mx && wy == my) continue;
            else if (my >= TOP && wy >= TOP && my < H - FOOT && wy < H - FOOT) continue;
        } else if (m.type != MSG_THEME && m.type != MSG_FOCUS) continue;
        if (!gui_waiting()) draw();
    }
    return 0;
}
