/* cells.h - spreadsheets without a window: books with sheets of cells,
   formulas (as in other spreadsheets: =SUM(A1:B9)*2), number formats, and
   the files .xlsx and .csv. The program `sheet` shows them. Rows and columns
   count from 0 here; people see 1 and A. */
#pragma once
#include "rdx.h"

#define SHEET_ROWS 1048576
#define SHEET_COLS 16384

enum { IS_EMPTY, IS_NUMBER, IS_TEXT, IS_BOOL, IS_ERROR };
enum { ERR_NONE, ERR_NULL, ERR_DIV0, ERR_VALUE, ERR_REF, ERR_NAME, ERR_NUM, ERR_NA, ERR_LOOP, ERR_COUNT };
extern const char *const CELL_ERRORS[ERR_COUNT];

typedef struct {
    int kind, error;            /* IS_..., ERR_... */
    double n;                   /* a number (dates: days since 1899-12-30), or 0 and 1 for IS_BOOL */
    char *text;                 /* IS_TEXT: its own */
} CellValue;

enum { ALIGN_AUTO, ALIGN_LEFT, ALIGN_MIDDLE, ALIGN_RIGHT };
enum { EDGE_TOP = 1, EDGE_BOTTOM = 2, EDGE_LEFT = 4, EDGE_RIGHT = 8 };
#define COLOR_SET 0x1000000     /* or'ed to a colour that was chosen */
typedef struct {
    unsigned char bold, italic, underline, align, wrap, edges;
    short format;               /* which of the book's formats; 0: "General" */
    unsigned ink, fill;         /* 0, or COLOR_SET | 0xRRGGBB */
} CellStyle;

typedef struct Formula Formula;
typedef struct {
    int row, col, style;        /* style: which of the book's */
    char *typed;                /* the formula with its "=", or NULL */
    Formula *f;                 /* read; NULL if it cannot be */
    CellValue v;                /* what is in it, or what the formula gave */
    char state;                 /* (while working it out) */
    char kept;                  /* a formula not known here: v is what the file said */
} Cell;

typedef struct { Cell ***blocks; int block_count; } CellColumn;
typedef struct { int row, col, rows, cols; } CellArea;
enum { CHART_COLUMNS, CHART_BARS, CHART_LINES, CHART_PIE, CHART_POINTS, CHART_KINDS };
typedef struct {
    int kind;
    CellArea from;              /* names in its first row and column, if they are text */
    int row, col, w, h;         /* the cell its corner is on, and its size in pixels */
    char title[96];
} CellChart;

typedef struct {
    char name[64];
    CellColumn *columns;
    int column_count, cells;
    int rows, cols;             /* so many are in use */
    short *widths, *heights;    /* in pixels, 0: as usual */
    int width_count, height_count;
    CellArea *merged;
    int merged_count;
    CellChart *charts;
    int chart_count;
    int freeze_rows, freeze_cols; /* these do not scroll */
    int hidden;
} Sheet;

typedef struct CellStep CellStep;
typedef struct {
    Sheet *sheets;
    int count;
    CellStyle *styles;
    int style_count;
    char **formats;
    int format_count;
    struct { char name[64]; char *means; } *names;
    int name_count;
    int from_1904;              /* its dates begin in 1904 */
    char lost[200];             /* what was in the file and is not known here */
    CellStep *undo, *redo, *step; /* step: the one being made */
    int changes;                /* counts them */
    char trouble[160];          /* why something did not work */
} Book;

Book *book_new(void);           /* with one empty sheet; NULL: no memory */
void book_free(Book *b);
int sheet_add(Book *b, const char *name, int at); /* its number; name NULL: "Sheet 2" */
int sheet_find(const Book *b, const char *name, int len);
/* 0, or -1 (b->trouble says why). Formulas that mean it follow. */
int sheet_rename(Book *b, int sheet, const char *name);
void sheet_remove(Book *b, int sheet);
void sheet_swap(Book *b, int one, int other); /* they change places */

Cell *cell_at(const Sheet *s, int row, int col); /* NULL: nothing there */
/* What a person typed: a formula, a number, "50%", a date, a text (a ' before
   it: a text in any case). "" empties the cell. */
void cell_type(Book *b, int sheet, int row, int col, const char *text);
/* What to show for changing it. */
void cell_typed(const Book *b, const Cell *c, char *out, size_t max);
void cell_set_number(Book *b, int sheet, int row, int col, double n);
void cell_set_text(Book *b, int sheet, int row, int col, const char *text);
void cell_set_value(Book *b, int sheet, int row, int col, const CellValue *v);
void cell_set_formula(Book *b, int sheet, int row, int col, const char *text); /* with "=" */
void cell_set_style(Book *b, int sheet, int row, int col, int style);
int book_style(Book *b, const CellStyle *style);  /* its number */
int book_format(Book *b, const char *code);       /* "0.00", "yyyy-mm-dd"...: its number */
const CellStyle *cell_style(const Book *b, const Cell *c);

/* Work out every formula. After changes; nothing does it by itself. */
void book_work_out(Book *b);

/* What a cell shows. color (may be NULL) gets COLOR_SET | a colour if the format has one. */
void cell_shown(const Book *b, const Cell *c, char *out, size_t max, unsigned *color);

/* Rows and columns come and go; formulas go along. count < 0: remove. */
void sheet_shift(Book *b, int sheet, int columns, int at, int count);
/* The rows of an area in the order of one of its columns. */
void sheet_sort(Book *b, int sheet, CellArea area, int col, int down);
void sheet_set_width(Sheet *s, int col, int pixels);
void sheet_set_height(Sheet *s, int row, int pixels);
int sheet_merged(const Sheet *s, int row, int col); /* which merged area, or -1 */
void sheet_merge(Book *b, int sheet, CellArea area, int on);
/* Copy cells to another place, formulas moved along. */
void cell_copy(Book *b, int sheet, int row, int col, int to_sheet, int to_row, int to_col);
/* Go on with what the area has in `to`, which holds it: 1, 2 -> 3, 4, 5; Monday, Tuesday; formulas. */
void sheet_fill(Book *b, int sheet, CellArea area, CellArea to);

/* Taking back. A step holds everything until the next book_step. whole: the
   book itself changes (sheets, rows inserted), not only cells. */
void book_step(Book *b, int whole);
int book_undo(Book *b, int way); /* -1 back, 1 again; 1 if there was something */

/* ---- names ---- */
void column_name(int col, char out[8]);         /* "AB" */
void cell_name(int row, int col, char out[20]); /* "AB12" */
/* Reads "B2", "$B$2:C9", "A:C", "3:5"; its length, or 0. */
int area_read(const char *text, CellArea *out);
void area_name(CellArea a, char out[44]);

/* ---- formulas ---- */
/* The same formula, moved by so many rows and columns ($ stays). malloc'd. */
char *formula_moved(const char *text, int rows, int cols);
Formula *formula_read(const Book *b, int sheet, const char *text, const char **why);
void formula_free(Formula *f);
/* Work out one that belongs to no cell. v->text is malloc'd. */
void formula_value(Book *b, int sheet, int row, int col, const char *text, CellValue *v);
int formula_function(int i, const char **name, const char **says); /* the ones there are; 0 past the end */

/* ---- numbers and dates as text ---- */
void number_general(double n, int digits, char *out);              /* as short as can be; out: 40 bytes */
void number_format(const char *code, const CellValue *v, int from_1904, char *out, size_t max, unsigned *color);
int format_is_date(const char *code);
/* A number as people write it (1,234.5  50%  $3  2026-12-31  14:30). 1, and
   format gets the code that shows it so (NULL: none in particular). */
int number_read(const char *text, double *n, const char **format);
double date_serial(int year, int month, int day);                  /* months beyond 12 are fine */
void serial_date(double n, int *year, int *month, int *day, int *weekday /* 0 Sunday */);

/* ---- charts ---- */
/* What a chart shows: `series` rows of `count` numbers (NAN: none there). */
typedef struct {
    int series, count, by_rows; /* by_rows: a series is a row, not a column */
    int first, start;           /* the row or column of the first series; where its numbers begin */
    int named, labelled;        /* do the series, the places along it have names? */
    double *values;
} ChartData;
int chart_data(const Book *b, const Sheet *s, const CellChart *c, ChartData *d); /* 0, or -1: nothing to show */
void chart_data_free(ChartData *d);
const Cell *chart_name(const Sheet *s, const CellChart *c, const ChartData *d, int series);
const Cell *chart_label(const Sheet *s, const CellChart *c, const ChartData *d, int k);

/* ---- files ---- */
Book *book_from_csv(const char *data, size_t len, const char *name);
char *book_to_csv(const Book *b, int sheet, char between, size_t *len);
Book *book_from_xlsx(const unsigned char *data, size_t len, const char **why);
unsigned char *book_to_xlsx(Book *b, size_t *len);
/* By the file's name. NULL and why. */
Book *book_open(const char *path, const char **why);
int book_save(Book *b, const char *path, int sheet); /* 0, or -1 (b->trouble) */

/* ---- inside the library ---- */
/* The formula after rows or columns came or went on a sheet, or a sheet got
   another name; NULL: it stays as it is. */
char *formula_shifted(const Book *b, const char *text, int own, int sheet, int columns, int at, int count);
char *formula_renamed(const char *text, const char *old, const char *now);
void area_shift(CellArea *a, int columns, int at, int count); /* rows or cols <= 0: it is gone */
int letters_order(const char *a, const char *b); /* -1, 0, 1; a = A */
