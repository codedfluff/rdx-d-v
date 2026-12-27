/* words.h - documents without a window: paragraphs of formatted text,
   pictures, tables, lists; laid out in lines and pages; read from and
   written to .docx. The program `writer` shows them.

   A document is a row of paragraphs. Those in a table say in which cell they
   are; every cell has at least one, and they stand in order. All measures
   are points (1/72 inch), y goes down. */
#pragma once
#include "image.h"
#include "pdfout.h"
#include "rdx.h"

enum { FONT_KIND, FONT_SANS, FONT_SERIF, FONT_MONO }; /* FONT_KIND: as the kind of paragraph has it */
typedef struct {
    unsigned char font, bold, italic; /* bold, italic: 0 as the kind has it, 1 yes, 2 no */
    unsigned char underline, strike, raise; /* raise: 1 above the line, 2 below it */
    short size;                 /* in half points; 0: as the kind has it */
    short picture, link;        /* 0, or a number of the document's from 1 */
    unsigned ink, mark;         /* 0, or WORD_COLOR | 0xRRGGBB: the text's, behind it */
    short wide, high;           /* a picture's size in points */
} WordLook;
#define WORD_COLOR 0x1000000
#define WORD_PICTURE "\xEF\xBF\xBC" /* stands in the text where a picture is */

enum { PARA_TEXT, PARA_TITLE, PARA_HEAD1, PARA_HEAD2, PARA_HEAD3, PARA_QUOTE, PARA_CODE, PARA_KINDS };
enum { TEXT_LEFT, TEXT_MIDDLE, TEXT_RIGHT, TEXT_BLOCK };
enum { LIST_NONE, LIST_DOTS, LIST_NUMBERS };
typedef struct { int start, end; float width, up, down, x; int spaces; } WordLine; /* x: from the paragraph's left edge; up, down: around the base line */
typedef struct {
    char *text;                 /* UTF-8, ends with a 0; '\n': a new line in the same paragraph */
    unsigned short *looks;      /* one for each byte: which of the document's */
    unsigned short end_look;    /* for what is written into an empty one */
    int len, room;
    unsigned char kind, align, list, level, new_page; /* new_page: begins one */
    unsigned char follow;       /* a numbered list that was interrupted goes on */
    short indent, first;        /* the left edge, and the first line further in */
    short before, after;        /* the room around it; -1: as its kind has it */
    short spacing;              /* the lines' distance in percent; 0: as its kind has it */
    int table, row, col;        /* table: 0, or a number from 1 */
    /* (how it is broken into lines) */
    WordLine *lines;
    int line_count, number;     /* number: of a LIST_NUMBERS */
    float broken_at;            /* for this width; 0: it has to be done */
} Para;

#define TABLE_COLS 32
typedef struct {
    int rows, cols, lines;      /* lines: are there any around the cells? */
    float widths[TABLE_COLS];
    unsigned char *span;        /* rows x cols: how many columns a cell is wide (0: it belongs to the one before) */
    unsigned *fill;             /* rows x cols: 0, or WORD_COLOR | 0xRRGGBB */
} WordTable;

typedef struct { unsigned char *data; size_t len; char kind[5]; image pixels; int tried; } WordPicture; /* the file as it is; pixels: once it is needed */

typedef struct { int para, line, page; float x, y; } PlacedLine;            /* y: its top */
typedef struct { int table, row, col, page; float x, y, w, h; } PlacedCell;

typedef struct WordStep WordStep;
typedef struct {
    Para *paras;
    int count, room;
    WordLook *looks;
    int look_count;
    WordTable *tables;
    int table_count;
    WordPicture *pictures;
    int picture_count;
    char **links;
    int link_count;
    float page_w, page_h, left, right, top, bottom; /* the paper, its margins */
    char header[200], footer[200];  /* a line on every page */
    int numbers;                /* page numbers */
    char lost[200];             /* what was in the file and is not known here */
    WordStep *undo, *redo;
    int changes;
    /* (the layout) */
    PlacedLine *lines;
    int line_count, line_room;
    PlacedCell *cells;
    int cell_count, cell_room, pages, laid_out;
} Words;

typedef struct { int para, at; } WordPlace; /* at: a byte of its text */

Words *words_new(void);         /* A4, one empty paragraph; NULL: no memory */
void words_free(Words *w);

int words_look(Words *w, const WordLook *look);        /* its number */
WordLook words_look_at(const Words *w, WordPlace p);   /* of the letter before (what is written there gets it) */
/* Everything said: no "as the kind has it" left. */
WordLook words_full(const Words *w, const Para *p, int look);
int words_link(Words *w, const char *address);
int words_picture(Words *w, const void *data, size_t len); /* a file's bytes, copied: its number, or 0 */
const image *words_pixels(Words *w, int picture);       /* NULL: it cannot be read */

int words_order(WordPlace a, WordPlace b);              /* < 0: a is before b */
int words_same_cell(const Para *a, const Para *b);
/* Changing it. All of them can be taken back; `at` moves behind what was put in. */
void words_insert(Words *w, WordPlace *at, const char *text, int len, int look); /* '\n' begins a paragraph, '\v' only a line */
void words_put(Words *w, WordPlace *at, const Words *from);  /* a whole document (into a cell its tables go as paragraphs) */
void words_delete(Words *w, WordPlace *from, WordPlace to);
void words_split(Words *w, WordPlace *at);              /* a new paragraph from here */
/* Change the looks between two places, or the paragraphs there. */
void words_set_look(Words *w, WordPlace from, WordPlace to, void (*change)(WordLook *l, int value), int value);
void words_set_para(Words *w, int from, int to, void (*change)(Para *p, int value), int value); /* to: the last one */
void words_table_new(Words *w, WordPlace *at, int rows, int cols);
void words_table_row(Words *w, int table, int row, int count);     /* rows come before `row`, or (count -1) it goes */
void words_table_col(Words *w, int table, int col, int count);
void words_table_remove(Words *w, int table);
void words_table_join(Words *w, int table, int row, int col, int cols); /* cells of a row become one; cols 1: it is taken apart */
void words_table_fill(Words *w, int from, int to, unsigned color); /* the cells these paragraphs are in */
Words *words_part(Words *w, WordPlace from, WordPlace to); /* a copy; tables that are not wholly in it become paragraphs */
void words_table_change(Words *w, int table);           /* before one's own changes of a table */
/* A step: from here on until the next one all is taken back together. typing:
   goes on with the last one if that was typing, too. */
void words_step(Words *w, int typing);
int words_undo(Words *w, int way, WordPlace *at);       /* -1 back, 1 again; at: where it was */

/* Lines and pages. Does only what changed. */
void words_lay_out(Words *w);
int words_line_of(Words *w, WordPlace p);               /* the placed line it is in */
float words_x_of(Words *w, const PlacedLine *l, int at); /* a byte's place across the page */
int words_at_x(Words *w, const PlacedLine *l, float x); /* the byte nearest to it */
float words_width(const Words *w, const Para *p, int from, int to); /* letters without the spread of a block */
void words_marker(const Para *p, char out[24]);         /* "3." or a dot */
float words_marker_x(const Para *p);                    /* where it stands, from the paragraph's edge */
float words_line_gap(const Words *w, const Para *p, const WordLine *l); /* what is spread to each space of a block */
void words_font(const WordLook *full, int *style, float *size, float *rise); /* PDFOUT_..., size, how far above the line */
/* A line in pieces that look the same. *at: 0 for the first one (it is moved on). x, y (the base line)
   from the page's corner; len 0: a tab. 0: there are no more. */
typedef struct { const char *text; int at, len, style; float x, y, wide, size; WordLook look; } WordRun;
int words_run(Words *w, const PlacedLine *l, int *at, WordRun *r);
void words_print(Words *w, PdfOut *o);                  /* all pages */
void words_foot(const Words *w, int page, char *out, size_t max); /* what stands at its foot */
int words_count(const Words *w, int *letters);          /* how many words */
WordPlace words_find(const Words *w, WordPlace from, const char *what, int len, int back); /* para -1: nowhere */

/* Files. */
Words *words_from_text(const char *text, size_t len);
Words *words_from_html(const char *html, size_t len);   /* simple HTML, as on the clipboard */
Words *words_from_docx(const unsigned char *data, size_t len, const char **why);
char *words_to_text(const Words *w, WordPlace from, WordPlace to, size_t *len);
char *words_to_html(Words *w, WordPlace from, WordPlace to, int whole, size_t *len); /* whole: a page of its own, with the pictures in it */
unsigned char *words_to_docx(Words *w, size_t *len);
Words *words_open(const char *path, const char **why);
WordPlace words_end(const Words *w);

/* ---- inside the library ---- */
Para *words_para(Words *w, int at);                     /* a new, empty one there */
void words_changed(Para *p);
int words_letters(Words *w, Para *p, int at, const char *text, int len, int look); /* into a paragraph, with no step */
void words_numbers(Words *w);
