/* cells.c - see cells.h: where cells are kept, what is done with them, and
   taking it back. formula.c works things out, cellformat.c writes numbers,
   cellfile.c knows the files. */
#include "cells.h"
#include "numbers.h"
#include "libc/math.h"

#define BLOCK 256 /* rows in a piece of a column */

const char *const CELL_ERRORS[ERR_COUNT] = {"", "#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A", "#LOOP!"};

static char *copy_of(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static int same_text(const char *a, const char *b) { return !strncasecmp(a, b, strlen(a) + 1); }
static int has_any(const char *s, const char *of) {
    for (; *s; s++) if (strchr(of, *s)) return 1;
    return 0;
}

/* ---------------------------------------------------------------- where cells are */

Cell *cell_at(const Sheet *s, int row, int col) {
    if (row < 0 || col < 0 || col >= s->column_count) return NULL;
    const CellColumn *c = &s->columns[col];
    int k = row / BLOCK;
    return k < c->block_count && c->blocks[k] ? c->blocks[k][row % BLOCK] : NULL;
}

static Cell **slot_of(Sheet *s, int row, int col) {
    if (row < 0 || col < 0 || row >= SHEET_ROWS || col >= SHEET_COLS) return NULL;
    if (col >= s->column_count) {
        int n = col + 1 > s->column_count * 2 ? col + 1 : s->column_count * 2;
        CellColumn *c = realloc(s->columns, sizeof(*c) * (size_t)n);
        if (!c) return NULL;
        memset(c + s->column_count, 0, sizeof(*c) * (size_t)(n - s->column_count));
        s->columns = c, s->column_count = n;
    }
    CellColumn *c = &s->columns[col];
    int k = row / BLOCK;
    if (k >= c->block_count) {
        int n = k + 1 > c->block_count * 2 ? k + 1 : c->block_count * 2;
        Cell ***p = realloc(c->blocks, sizeof(*p) * (size_t)n);
        if (!p) return NULL;
        memset(p + c->block_count, 0, sizeof(*p) * (size_t)(n - c->block_count));
        c->blocks = p, c->block_count = n;
    }
    if (!c->blocks[k] && !(c->blocks[k] = calloc(BLOCK, sizeof(Cell *)))) return NULL;
    return &c->blocks[k][row % BLOCK];
}

static void value_empty(CellValue *v) {
    if (v->kind == IS_TEXT) free(v->text);
    memset(v, 0, sizeof(*v));
}
static void cell_empty(Cell *c) { /* (not its style) */
    value_empty(&c->v);
    free(c->typed), c->typed = NULL;
    formula_free(c->f), c->f = NULL;
    c->kept = 0;
}
static void cell_gone(Cell *c) {
    if (!c) return;
    cell_empty(c);
    free(c);
}

/* Cells whose content and style are nothing need not be there. */
static Cell *cell_make(Sheet *s, int row, int col) {
    Cell **p = slot_of(s, row, col);
    if (!p) return NULL;
    if (!*p) {
        if (!(*p = calloc(1, sizeof(Cell)))) return NULL;
        (*p)->row = row, (*p)->col = col;
        s->cells++;
        if (row >= s->rows) s->rows = row + 1;
        if (col >= s->cols) s->cols = col + 1;
    }
    return *p;
}
static void cell_drop(Sheet *s, int row, int col) {
    Cell **p = cell_at(s, row, col) ? slot_of(s, row, col) : NULL;
    if (!p) return;
    cell_gone(*p);
    *p = NULL;
    s->cells--;
}

static void sheet_empty(Sheet *s) {
    for (int c = 0; c < s->column_count; c++) {
        for (int k = 0; k < s->columns[c].block_count; k++) {
            Cell **block = s->columns[c].blocks[k];
            for (int i = 0; block && i < BLOCK; i++) cell_gone(block[i]);
            free(block);
        }
        free(s->columns[c].blocks);
    }
    free(s->columns), free(s->widths), free(s->heights), free(s->merged), free(s->charts);
    memset(s, 0, sizeof(*s));
}

/* ---------------------------------------------------------------- the book */

static void steps_free(CellStep *s);
static void insides_free(Book *b) {
    for (int i = 0; i < b->count; i++) sheet_empty(&b->sheets[i]);
    for (int i = 0; i < b->format_count; i++) free(b->formats[i]);
    for (int i = 0; i < b->name_count; i++) free(b->names[i].means);
    free(b->sheets), free(b->styles), free(b->formats), free(b->names);
}
void book_free(Book *b) {
    if (!b) return;
    steps_free(b->undo), steps_free(b->redo), steps_free(b->step);
    insides_free(b);
    free(b);
}
Book *book_new(void) {
    Book *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    CellStyle plain = {0};
    if (book_format(b, "General") != 0 || book_style(b, &plain) != 0 || sheet_add(b, "Sheet1", 0) != 0) return book_free(b), NULL;
    return b;
}

int book_format(Book *b, const char *code) {
    for (int i = 0; i < b->format_count; i++) if (!strcmp(b->formats[i], code)) return i;
    if (b->format_count >= 30000) return 0;
    char **f = realloc(b->formats, sizeof(*f) * (size_t)(b->format_count + 1));
    if (!f) return 0;
    b->formats = f;
    if (!(f[b->format_count] = copy_of(code))) return 0;
    return b->format_count++;
}
int book_style(Book *b, const CellStyle *style) {
    for (int i = 0; i < b->style_count; i++) if (!memcmp(&b->styles[i], style, sizeof(*style))) return i;
    CellStyle *s = realloc(b->styles, sizeof(*s) * (size_t)(b->style_count + 1));
    if (!s) return 0;
    b->styles = s;
    s[b->style_count] = *style;
    return b->style_count++;
}
const CellStyle *cell_style(const Book *b, const Cell *c) {
    return &b->styles[c && c->style > 0 && c->style < b->style_count ? c->style : 0];
}

int sheet_find(const Book *b, const char *name, int len) {
    for (int i = 0; i < b->count; i++)
        if ((int)strlen(b->sheets[i].name) == len && !strncasecmp(b->sheets[i].name, name, (size_t)len)) return i;
    return -1;
}

static void read_formulas(Book *b); /* every formula again: what they mean may have changed */

int sheet_add(Book *b, const char *name, int at) {
    char own[64];
    if (!name) {
        int n = b->count + 1;
        do snprintf(own, sizeof(own), "Sheet%d", n++);
        while (sheet_find(b, own, (int)strlen(own)) >= 0);
        name = own;
    }
    Sheet *s = realloc(b->sheets, sizeof(*s) * (size_t)(b->count + 1));
    if (!s) return -1;
    b->sheets = s;
    if (at < 0 || at > b->count) at = b->count;
    memmove(s + at + 1, s + at, sizeof(*s) * (size_t)(b->count - at));
    memset(&s[at], 0, sizeof(*s));
    snprintf(s[at].name, sizeof(s[at].name), "%s", name);
    utf8_trim(s[at].name);
    b->count++, b->changes++;
    if (b->count > 1) read_formulas(b);
    return at;
}
void sheet_remove(Book *b, int sheet) {
    if (b->count < 2 || sheet < 0 || sheet >= b->count) return;
    sheet_empty(&b->sheets[sheet]);
    memmove(b->sheets + sheet, b->sheets + sheet + 1, sizeof(Sheet) * (size_t)(--b->count - sheet));
    b->changes++;
    read_formulas(b);
}

void sheet_swap(Book *b, int one, int other) {
    if (one < 0 || other < 0 || one >= b->count || other >= b->count) return;
    Sheet s = b->sheets[one];
    b->sheets[one] = b->sheets[other], b->sheets[other] = s, b->changes++;
    read_formulas(b);
}

/* ---------------------------------------------------------------- taking back */

typedef struct { int sheet, row, col, style, kept, there; char *typed; CellValue v; } Saved;
struct CellStep {
    CellStep *next;
    Saved *cells;
    int count, room;
    Book *whole; /* the book as it was, or NULL */
};
static void step_free(CellStep *s) {
    for (int i = 0; i < s->count; i++) free(s->cells[i].typed), value_empty(&s->cells[i].v);
    free(s->cells);
    if (s->whole) insides_free(s->whole), free(s->whole);
    free(s);
}
static void steps_free(CellStep *s) {
    for (CellStep *next; s; s = next) next = s->next, step_free(s);
}

static CellValue value_copy(const CellValue *v) {
    CellValue n = *v;
    if (v->kind == IS_TEXT && !(n.text = copy_of(v->text ? v->text : ""))) memset(&n, 0, sizeof(n));
    return n;
}
static Saved saved_of(const Book *b, int sheet, int row, int col) {
    const Cell *c = cell_at(&b->sheets[sheet], row, col);
    Saved s = {.sheet = sheet, .row = row, .col = col};
    if (!c) return s;
    s.there = 1, s.style = c->style, s.kept = c->kept, s.typed = c->typed ? copy_of(c->typed) : NULL, s.v = value_copy(&c->v);
    return s;
}
/* Before a cell changes. */
static void note(Book *b, int sheet, int row, int col) {
    CellStep *s = b->step;
    b->changes++;
    if (!s || s->whole) return;
    if (s->count == s->room) {
        int n = s->room * 2 + 16;
        Saved *p = realloc(s->cells, sizeof(*p) * (size_t)n);
        if (!p) return;
        s->cells = p, s->room = n;
    }
    s->cells[s->count++] = saved_of(b, sheet, row, col);
}

static int insides_copy(Book *to, const Book *b) {
    memset(to, 0, sizeof(*to));
    to->from_1904 = b->from_1904;
    memcpy(to->lost, b->lost, sizeof(to->lost));
    to->sheets = calloc((size_t)b->count, sizeof(Sheet));
    to->styles = malloc(sizeof(CellStyle) * (size_t)b->style_count);
    to->formats = calloc((size_t)b->format_count, sizeof(char *));
    to->names = calloc((size_t)b->name_count + 1, sizeof(*b->names));
    if (!to->sheets || !to->styles || !to->formats || !to->names) return -1;
    memcpy(to->styles, b->styles, sizeof(CellStyle) * (size_t)b->style_count), to->style_count = b->style_count;
    for (int i = 0; i < b->format_count; i++, to->format_count++) if (!(to->formats[i] = copy_of(b->formats[i]))) return -1;
    for (int i = 0; i < b->name_count; i++, to->name_count++) {
        memcpy(to->names[i].name, b->names[i].name, sizeof(b->names[i].name));
        if (!(to->names[i].means = copy_of(b->names[i].means))) return -1;
    }
    for (int i = 0; i < b->count; i++, to->count++) {
        const Sheet *s = &b->sheets[i];
        Sheet *t = &to->sheets[i];
        *t = (Sheet){.freeze_rows = s->freeze_rows, .freeze_cols = s->freeze_cols, .hidden = s->hidden};
        memcpy(t->name, s->name, sizeof(t->name));
#define LIST(what, n) if (s->n) { if (!(t->what = malloc(sizeof(*s->what) * (size_t)s->n))) return to->count++, -1; memcpy(t->what, s->what, sizeof(*s->what) * (size_t)s->n); t->n = s->n; }
        LIST(widths, width_count) LIST(heights, height_count) LIST(merged, merged_count) LIST(charts, chart_count)
        for (int c = 0; c < s->column_count; c++)
            for (int k = 0; k < s->columns[c].block_count; k++)
                for (int r = 0; s->columns[c].blocks[k] && r < BLOCK; r++) {
                    const Cell *from = s->columns[c].blocks[k][r];
                    if (!from) continue;
                    Cell *n = cell_make(t, from->row, from->col);
                    if (!n) return to->count++, -1;
                    n->style = from->style, n->kept = from->kept, n->v = value_copy(&from->v), n->typed = from->typed ? copy_of(from->typed) : NULL;
                }
    }
    return 0;
}

#define STEPS 200
#define WHOLE_STEPS 12
static void step_close(Book *b) {
    CellStep *s = b->step;
    b->step = NULL;
    if (!s) return;
    if (!s->count && !s->whole) { free(s); return; }
    steps_free(b->redo), b->redo = NULL;
    s->next = b->undo, b->undo = s;
    int all = 0, whole = 0;
    for (CellStep **p = &b->undo; *p; p = &(*p)->next) {
        whole += (*p)->whole != NULL;
        if (++all > STEPS || whole > WHOLE_STEPS) { steps_free(*p), *p = NULL; break; }
    }
}
void book_step(Book *b, int whole) {
    step_close(b);
    if (!(b->step = calloc(1, sizeof(CellStep))) || !whole) return;
    Book *was = calloc(1, sizeof(Book));
    if (was && insides_copy(was, b) == 0) b->step->whole = was;
    else if (was) insides_free(was), free(was);
}

static void saved_put(Book *b, Saved *s) {
    if (s->sheet >= b->count) return;
    Sheet *sh = &b->sheets[s->sheet];
    if (!s->there) { cell_drop(sh, s->row, s->col); return; }
    Cell *c = cell_make(sh, s->row, s->col);
    if (!c) return;
    cell_empty(c);
    c->style = s->style, c->kept = (char)s->kept, c->typed = s->typed, c->v = s->v;
    s->typed = NULL, memset(&s->v, 0, sizeof(s->v));
    if (c->typed) c->f = formula_read(b, s->sheet, c->typed, NULL);
}

int book_undo(Book *b, int way) {
    step_close(b);
    CellStep **from = way < 0 ? &b->undo : &b->redo, **to = way < 0 ? &b->redo : &b->undo, *s = *from;
    if (!s) return 0;
    *from = s->next;
    b->changes++;
    if (s->whole) { /* the two change places */
        Book now = *b;
#define SWAP(x) b->x = s->whole->x, s->whole->x = now.x;
        SWAP(sheets) SWAP(count) SWAP(styles) SWAP(style_count) SWAP(formats) SWAP(format_count) SWAP(names) SWAP(name_count) SWAP(from_1904)
        read_formulas(b);
    } else {
        /* (the last first: a cell may be there twice) */
        for (int i = s->count - 1; i >= 0; i--) {
            Saved now = saved_of(b, s->cells[i].sheet, s->cells[i].row, s->cells[i].col);
            saved_put(b, &s->cells[i]);
            free(s->cells[i].typed), value_empty(&s->cells[i].v);
            s->cells[i] = now;
        }
        for (int i = 0, j = s->count - 1; i < j; i++, j--) { Saved x = s->cells[i]; s->cells[i] = s->cells[j], s->cells[j] = x; }
    }
    s->next = *to, *to = s;
    return 1;
}

/* ---------------------------------------------------------------- changing cells */

static void read_formulas(Book *b) {
    for (int i = 0; i < b->count; i++)
        for (int c = 0; c < b->sheets[i].column_count; c++)
            for (int k = 0; k < b->sheets[i].columns[c].block_count; k++)
                for (int r = 0; b->sheets[i].columns[c].blocks[k] && r < BLOCK; r++) {
                    Cell *cell = b->sheets[i].columns[c].blocks[k][r];
                    if (!cell || !cell->typed) continue;
                    formula_free(cell->f);
                    cell->f = formula_read(b, i, cell->typed, NULL);
                }
}

static Cell *changed_cell(Book *b, int sheet, int row, int col) {
    note(b, sheet, row, col);
    Cell *c = cell_make(&b->sheets[sheet], row, col);
    if (c) cell_empty(c);
    return c;
}
/* Nothing in it and no style: away with it. */
static void tidy(Book *b, int sheet, int row, int col) {
    Cell *c = cell_at(&b->sheets[sheet], row, col);
    if (c && !c->typed && !c->style && c->v.kind == IS_EMPTY) cell_drop(&b->sheets[sheet], row, col);
}

void cell_set_value(Book *b, int sheet, int row, int col, const CellValue *v) {
    Cell *c = changed_cell(b, sheet, row, col);
    if (c) c->v = value_copy(v);
    tidy(b, sheet, row, col);
}
void cell_set_number(Book *b, int sheet, int row, int col, double n) {
    cell_set_value(b, sheet, row, col, &(CellValue){.kind = IS_NUMBER, .n = n});
}
void cell_set_text(Book *b, int sheet, int row, int col, const char *text) {
    cell_set_value(b, sheet, row, col, &(CellValue){.kind = text[0] ? IS_TEXT : IS_EMPTY, .text = (char *)text});
}
void cell_set_formula(Book *b, int sheet, int row, int col, const char *text) {
    Cell *c = changed_cell(b, sheet, row, col);
    if (!c) return;
    c->typed = copy_of(text);
    c->f = formula_read(b, sheet, text, NULL);
    if (!c->f) c->v = (CellValue){.kind = IS_ERROR, .error = ERR_NAME};
}
void cell_set_style(Book *b, int sheet, int row, int col, int style) {
    Cell *c = cell_at(&b->sheets[sheet], row, col);
    if (c ? c->style == style : !style) return;
    note(b, sheet, row, col);
    if ((c = cell_make(&b->sheets[sheet], row, col))) c->style = style;
    tidy(b, sheet, row, col);
}

void cell_type(Book *b, int sheet, int row, int col, const char *text) {
    const char *format = NULL;
    double n;
    if (text[0] == '=' && text[1]) { cell_set_formula(b, sheet, row, col, text); return; }
    if (text[0] == '\'') { cell_set_text(b, sheet, row, col, text + 1); return; }
    if (same_text(text, "TRUE") || same_text(text, "FALSE")) {
        cell_set_value(b, sheet, row, col, &(CellValue){.kind = IS_BOOL, .n = (text[0] | 32) == 't'});
        return;
    }
    const Cell *c = cell_at(&b->sheets[sheet], row, col);
    CellStyle s = *cell_style(b, c);
    if (!strcmp(b->formats[s.format], "@") || !number_read(text, &n, &format)) { cell_set_text(b, sheet, row, col, text); return; }
    if (b->from_1904 && format && format_is_date(format) && n >= 1462) n -= 1462;
    cell_set_number(b, sheet, row, col, n);
    if (format && !s.format) {
        s.format = (short)book_format(b, format);
        cell_set_style(b, sheet, row, col, book_style(b, &s));
    }
}

void cell_typed(const Book *b, const Cell *c, char *out, size_t max) {
    out[0] = 0;
    if (!c) return;
    if (c->typed) { snprintf(out, max, "%s", c->typed); return; }
    if (c->v.kind == IS_BOOL) snprintf(out, max, "%s", c->v.n ? "TRUE" : "FALSE");
    if (c->v.kind == IS_ERROR) snprintf(out, max, "%s", CELL_ERRORS[c->v.error]);
    if (c->v.kind == IS_TEXT) {
        double n;
        const char *f;
        int looks = c->v.text[0] == '=' || c->v.text[0] == '\'' || number_read(c->v.text, &n, &f) || same_text(c->v.text, "true") || same_text(c->v.text, "false");
        snprintf(out, max, "%s%s", looks && strcmp(b->formats[cell_style(b, c)->format], "@") ? "'" : "", c->v.text);
    }
    if (c->v.kind == IS_NUMBER) {
        const char *code = b->formats[cell_style(b, c)->format];
        char t[48];
        if (format_is_date(code) && c->v.n >= 0 && c->v.n < 2958466) {
            int whole = c->v.n == (double)(i64)c->v.n;
            number_format(whole ? "yyyy-mm-dd" : c->v.n < 1 ? "h:mm:ss" : "yyyy-mm-dd h:mm:ss", &c->v, b->from_1904, out, max, NULL);
            return;
        }
        if (strchr(code, '%')) {
            number_general(c->v.n * 100, 15, t);
            snprintf(out, max, "%s%%", t);
        } else {
            number_general(c->v.n, 17, t);
            snprintf(out, max, "%s", t);
        }
    }
}

void cell_copy(Book *b, int sheet, int row, int col, int to_sheet, int to_row, int to_col) {
    if (to_row < 0 || to_col < 0 || to_row >= SHEET_ROWS || to_col >= SHEET_COLS) return;
    const Cell *c = cell_at(&b->sheets[sheet], row, col);
    Saved s = saved_of(b, sheet, row, col);
    if (!c && !cell_at(&b->sheets[to_sheet], to_row, to_col)) return;
    note(b, to_sheet, to_row, to_col);
    if (s.typed) {
        char *moved = formula_moved(s.typed, to_row - row, to_col - col);
        if (moved) free(s.typed), s.typed = moved;
    }
    s.sheet = to_sheet, s.row = to_row, s.col = to_col;
    saved_put(b, &s);
    free(s.typed), value_empty(&s.v);
}

/* ---------------------------------------------------------------- filling */

static const char *const LISTS[][13] = {
    {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"},
    {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"},
    {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"},
    {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"}};

void sheet_fill(Book *b, int sheet, CellArea a, CellArea to) {
    Sheet *s = &b->sheets[sheet];
    int down = to.rows > a.rows, n = down ? a.rows : a.cols, lines = down ? a.cols : a.rows, all = down ? to.rows : to.cols;
    int back = down ? a.row - to.row : a.col - to.col; /* (so many are before it) */
    for (int line = 0; line < lines; line++) {
#define ROW(i) (down ? a.row + (i) : a.row + line)
#define COL(i) (down ? a.col + line : a.col + (i))
        /* Numbers with the same step between them? One alone is repeated, but a date goes on by days. */
        int numbers = 1, list = -1, first = 0, suffix = 1, digits_at = 0;
        double from = 0, step = 0;
        for (int i = 0; i < n; i++) {
            const Cell *c = cell_at(s, ROW(i), COL(i));
            if (!c || c->typed || c->v.kind != IS_NUMBER) { numbers = 0; break; }
            if (i == 0) from = c->v.n;
            else if (i == 1) step = c->v.n - from;
            else if (fabs(c->v.n - from - step * i) > 1e-9 * (1 + fabs(c->v.n))) { numbers = 0; break; }
            if (n == 1) step = format_is_date(b->formats[cell_style(b, c)->format]) && c->v.n >= 1;
        }
        const Cell *c = cell_at(s, ROW(0), COL(0));
        const char *text = c && !c->typed && c->v.kind == IS_TEXT ? c->v.text : NULL;
        for (int l = 0; text && l < 4 && list < 0; l++)
            for (int i = 0; i < 12 && LISTS[l][i]; i++) if (same_text(LISTS[l][i], text)) { list = l, first = i; break; }
        int size = list < 2 ? 7 : 12;
        for (int i = 1; i < n && list >= 0; i++) {
            c = cell_at(s, ROW(i), COL(i));
            if (!c || c->typed || c->v.kind != IS_TEXT || !same_text(c->v.text, LISTS[list][(first + i) % size])) list = -1;
        }
        if (!text || n != 1 || list >= 0) suffix = 0; /* "Week 1" -> "Week 2" */
        else {
            int len = (int)strlen(text);
            for (digits_at = len; digits_at > 0 && text[digits_at - 1] >= '0' && text[digits_at - 1] <= '9';) digits_at--;
            if (digits_at == len || len - digits_at > 9 || len > 200) suffix = 0;
        }
        char start[208] = "";
        if (suffix) snprintf(start, sizeof(start), "%s", text);
        for (int k = 0; k < all; k++) {
            int i = k - back, from_i = ((i % n) + n) % n;
            if (i >= 0 && i < n) continue;
            cell_copy(b, sheet, ROW(from_i), COL(from_i), sheet, ROW(i), COL(i));
            if (numbers) cell_set_number(b, sheet, ROW(i), COL(i), from + step * i);
            else if (list >= 0) cell_set_text(b, sheet, ROW(i), COL(i), LISTS[list][(((first + i) % size) + size) % size]);
            else if (suffix) {
                char next[240];
                int number = atoi(start + digits_at) + i;
                snprintf(next, sizeof(next), "%.*s%0*d", digits_at, start, start[digits_at] == '0' ? (int)strlen(start) - digits_at : 1, number < 0 ? -number : number);
                cell_set_text(b, sheet, ROW(i), COL(i), next);
            }
        }
#undef ROW
#undef COL
    }
}

/* ---------------------------------------------------------------- rows and columns */

static int put_size(short **list, int *count, int at, int pixels) {
    if (at >= *count) {
        if (!pixels) return 0;
        int n = at + 1 > *count * 2 ? at + 1 : *count * 2;
        short *p = realloc(*list, sizeof(short) * (size_t)n);
        if (!p) return -1;
        memset(p + *count, 0, sizeof(short) * (size_t)(n - *count));
        *list = p, *count = n;
    }
    (*list)[at] = (short)(pixels < 0 ? 0 : pixels > 2000 ? 2000 : pixels);
    return 0;
}
void sheet_set_width(Sheet *s, int col, int pixels) { if (col >= 0 && col < SHEET_COLS) put_size(&s->widths, &s->width_count, col, pixels); }
void sheet_set_height(Sheet *s, int row, int pixels) { if (row >= 0 && row < SHEET_ROWS) put_size(&s->heights, &s->height_count, row, pixels); }

/* Where `at` is after the change; -1: gone. */
static int shifted(int x, int at, int count) {
    if (x < at) return x;
    if (count < 0 && x < at - count) return -1;
    return x + count;
}
void area_shift(CellArea *a, int columns, int at, int count) {
    int *from = columns ? &a->col : &a->row, *many = columns ? &a->cols : &a->rows, end = *from + *many;
    if (count >= 0) {
        if (at <= *from) *from += count;
        else if (at < end) *many += count;
        return;
    }
    int gone_end = at - count, lost = (end < gone_end ? end : gone_end) - (*from > at ? *from : at);
    if (lost > 0) *many -= lost;
    if (*from >= gone_end) *from += count;
    else if (*from > at) *from = at;
}
static void sizes_shift(short **list, int *count, int at, int many) {
    if (!*count || at >= *count) return;
    if (many < 0) {
        int from = at - many;
        for (int i = at; i < *count; i++) (*list)[i] = i - many < *count && from ? (*list)[i - many] : 0;
        return;
    }
    if (*count + many > SHEET_ROWS || put_size(list, count, *count + many - 1, 1) != 0) return;
    (*list)[*count - 1] = 0;
    for (int i = *count - 1; i >= at; i--) (*list)[i] = i - many >= at ? (*list)[i - many] : 0;
}

void sheet_shift(Book *b, int sheet, int columns, int at, int count) {
    Sheet *s = &b->sheets[sheet];
    if (!count || at < 0) return;
    Sheet was = *s;
    s->columns = NULL, s->column_count = s->cells = s->rows = s->cols = 0;
    for (int c = 0; c < was.column_count; c++) {
        for (int k = 0; k < was.columns[c].block_count; k++) {
            for (int r = 0; was.columns[c].blocks[k] && r < BLOCK; r++) {
                Cell *cell = was.columns[c].blocks[k][r], **to;
                if (!cell) continue;
                int row = columns ? cell->row : shifted(cell->row, at, count), col = columns ? shifted(cell->col, at, count) : cell->col;
                if (row < 0 || col < 0 || !(to = slot_of(s, row, col))) { cell_gone(cell); continue; }
                *to = cell, cell->row = row, cell->col = col;
                s->cells++;
                if (row >= s->rows) s->rows = row + 1;
                if (col >= s->cols) s->cols = col + 1;
            }
            free(was.columns[c].blocks[k]);
        }
        free(was.columns[c].blocks);
    }
    free(was.columns);
    if (columns) sizes_shift(&s->widths, &s->width_count, at, count);
    else sizes_shift(&s->heights, &s->height_count, at, count);
    for (int i = 0; i < s->merged_count; i++) {
        area_shift(&s->merged[i], columns, at, count);
        if (s->merged[i].rows * s->merged[i].cols < 2) s->merged[i--] = s->merged[--s->merged_count];
    }
    for (int i = 0; i < s->chart_count; i++) {
        area_shift(&s->charts[i].from, columns, at, count);
        int *corner = columns ? &s->charts[i].col : &s->charts[i].row, to = shifted(*corner, at, count);
        *corner = to < 0 ? at : to;
    }
    /* Formulas everywhere that mean cells of this sheet. */
    for (int i = 0; i < b->count; i++)
        for (int c = 0; c < b->sheets[i].column_count; c++)
            for (int k = 0; k < b->sheets[i].columns[c].block_count; k++)
                for (int r = 0; b->sheets[i].columns[c].blocks[k] && r < BLOCK; r++) {
                    Cell *cell = b->sheets[i].columns[c].blocks[k][r];
                    char *text = cell && cell->typed ? formula_shifted(b, cell->typed, i, sheet, columns, at, count) : NULL;
                    if (text) free(cell->typed), cell->typed = text;
                }
    for (int i = 0; i < b->name_count; i++) {
        char *text = formula_shifted(b, b->names[i].means, -1, sheet, columns, at, count);
        if (text) free(b->names[i].means), b->names[i].means = text;
    }
    b->changes++;
    read_formulas(b);
}

int sheet_rename(Book *b, int sheet, const char *name) {
    int there = sheet_find(b, name, (int)strlen(name));
    b->trouble[0] = 0;
    if (!name[0] || strlen(name) > 31 * 2 - 1) snprintf(b->trouble, sizeof(b->trouble), "The name has to have 1 to 31 letters.");
    else if (there >= 0 && there != sheet) snprintf(b->trouble, sizeof(b->trouble), "There is a sheet with that name.");
    else if (has_any(name, "[]:*?/\\") || name[0] == '\'') snprintf(b->trouble, sizeof(b->trouble), "A name cannot have any of [ ] : * ? / \\ in it.");
    if (b->trouble[0]) return -1;
    for (int i = 0; i < b->count; i++)
        for (int c = 0; c < b->sheets[i].column_count; c++)
            for (int k = 0; k < b->sheets[i].columns[c].block_count; k++)
                for (int r = 0; b->sheets[i].columns[c].blocks[k] && r < BLOCK; r++) {
                    Cell *cell = b->sheets[i].columns[c].blocks[k][r];
                    char *text = cell && cell->typed ? formula_renamed(cell->typed, b->sheets[sheet].name, name) : NULL;
                    if (text) free(cell->typed), cell->typed = text;
                }
    for (int i = 0; i < b->name_count; i++) {
        char *text = formula_renamed(b->names[i].means, b->sheets[sheet].name, name);
        if (text) free(b->names[i].means), b->names[i].means = text;
    }
    snprintf(b->sheets[sheet].name, sizeof(b->sheets[sheet].name), "%s", name);
    b->changes++;
    read_formulas(b);
    return 0;
}

/* ---------------------------------------------------------------- sorting, merging */

/* Numbers, then texts, then true and false, then errors; what is empty is always last. */
static int value_order(const CellValue *a, const CellValue *b, int down) {
    if (a->kind == IS_EMPTY || b->kind == IS_EMPTY) return (a->kind == IS_EMPTY) - (b->kind == IS_EMPTY);
    int o = a->kind != b->kind ? a->kind - b->kind : a->kind == IS_TEXT ? letters_order(a->text, b->text) : (a->n > b->n) - (a->n < b->n);
    return down ? -o : o;
}

void sheet_sort(Book *b, int sheet, CellArea a, int col, int down) {
    Sheet *s = &b->sheets[sheet];
    if (a.row + a.rows > s->rows) a.rows = s->rows - a.row;
    if (a.col + a.cols > s->cols) a.cols = s->cols - a.col;
    if (a.rows < 2 || a.cols < 1) return;
    int n = a.rows, *order = malloc(sizeof(int) * (size_t)n * 2), *room = order + n;
    Saved *all = calloc((size_t)n * (size_t)a.cols, sizeof(Saved));
    if (!order || !all) { free(order), free(all); return; }
    static const CellValue nothing;
    for (int i = 0; i < n; i++) order[i] = i;
    for (int size = 1; size < n; size *= 2) { /* (merging, so that equal rows stay in their order) */
        for (int at = 0; at < n; at += size * 2) {
            int i = at, mid = at + size < n ? at + size : n, j = mid, end = at + size * 2 < n ? at + size * 2 : n, k = at;
            while (i < mid || j < end) {
                const Cell *x = i < mid ? cell_at(s, a.row + order[i], col) : NULL, *y = j < end ? cell_at(s, a.row + order[j], col) : NULL;
                int left = j >= end || (i < mid && value_order(x ? &x->v : &nothing, y ? &y->v : &nothing, down) <= 0);
                room[k++] = left ? order[i++] : order[j++];
            }
        }
        memcpy(order, room, sizeof(int) * (size_t)n);
    }
    for (int i = 0; i < n; i++) for (int c = 0; c < a.cols; c++) all[i * a.cols + c] = saved_of(b, sheet, a.row + order[i], a.col + c);
    for (int i = 0; i < n; i++)
        for (int c = 0; c < a.cols; c++) {
            Saved *v = &all[i * a.cols + c];
            if (order[i] == i) { free(v->typed), value_empty(&v->v); continue; }
            note(b, sheet, a.row + i, a.col + c);
            if (v->typed) {
                char *moved = formula_moved(v->typed, i - order[i], 0);
                if (moved) free(v->typed), v->typed = moved;
            }
            v->row = a.row + i;
            saved_put(b, v);
        }
    free(all), free(order);
}

int sheet_merged(const Sheet *s, int row, int col) {
    for (int i = 0; i < s->merged_count; i++) {
        const CellArea *m = &s->merged[i];
        if (row >= m->row && row < m->row + m->rows && col >= m->col && col < m->col + m->cols) return i;
    }
    return -1;
}
void sheet_merge(Book *b, int sheet, CellArea a, int on) {
    Sheet *s = &b->sheets[sheet];
    b->changes++;
    for (int i = 0; i < s->merged_count; i++) {
        const CellArea *m = &s->merged[i];
        if (m->row < a.row + a.rows && a.row < m->row + m->rows && m->col < a.col + a.cols && a.col < m->col + m->cols) s->merged[i--] = s->merged[--s->merged_count];
    }
    if (!on || a.rows * (i64)a.cols < 2) return;
    CellArea *m = realloc(s->merged, sizeof(*m) * (size_t)(s->merged_count + 1));
    if (!m) return;
    s->merged = m, m[s->merged_count++] = a;
}

/* ---------------------------------------------------------------- names */

void column_name(int col, char out[8]) {
    char t[8];
    int n = 0;
    for (col++; col > 0 && n < 7; col = (col - 1) / 26) t[n++] = (char)('A' + (col - 1) % 26);
    for (int i = 0; i < n; i++) out[i] = t[n - 1 - i];
    out[n] = 0;
}
void cell_name(int row, int col, char out[20]) {
    char c[8];
    column_name(col, c);
    snprintf(out, 20, "%s%d", c, row + 1);
}
void area_name(CellArea a, char out[44]) {
    char x[20], y[20];
    cell_name(a.row, a.col, x), cell_name(a.row + a.rows - 1, a.col + a.cols - 1, y);
    if (a.rows == 1 && a.cols == 1) snprintf(out, 44, "%s", x);
    else snprintf(out, 44, "%s:%s", x, y);
}

void cell_shown(const Book *b, const Cell *c, char *out, size_t max, unsigned *color) {
    if (color) *color = 0;
    out[0] = 0;
    if (c) number_format(b->formats[cell_style(b, c)->format], &c->v, b->from_1904, out, max, color);
}
