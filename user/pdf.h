/* pdf.h - reading PDF files: pages as pictures, their text, their links and
   table of contents. Reads what is common: deflate, LZW, fax and JPEG
   pictures, TrueType, CFF, Type 1 and drawn fonts, all kinds of colours,
   patterns, shadings, transparency, layers, and files that are locked or
   slightly broken. Not known: JPEG 2000 and JBIG2 pictures, filling in forms.

   One Pdf is used by one thread at a time (all of them share the letters'
   workshop: only one page is drawn at a time in a program). */
#pragma once
#include "rdx.h"

typedef struct Pdf Pdf;

enum { PDF_FINE = 0, PDF_LOCKED = 1, PDF_BROKEN = -1, PDF_UNKNOWN_LOCK = -2 };

/* Takes the bytes (malloc'd; they are freed with it, also if it fails).
   NULL and why; with PDF_LOCKED there is a Pdf, for pdf_unlock. */
Pdf *pdf_open(unsigned char *data, size_t len, const char *password, int *why);
int pdf_unlock(Pdf *p, const char *password); /* PDF_FINE, or what is wrong */
void pdf_close(Pdf *p);
int pdf_pages(const Pdf *p);
int pdf_is_mended(const Pdf *p); /* its table was wrong: some things may be missing */
/* How large a page is, in points (1/72 inch), the right way up. */
void pdf_page_size(Pdf *p, int page, double *w, double *h);
/* Draw the part of the page at (x, y) of its picture at this scale (pixels
   for a point): as large as the canvas, on white. */
void pdf_draw(Pdf *p, int page, double scale, int x, int y, canvas *to);
/* Let a pdf_draw in another thread end soon. (0: again as usual) */
void pdf_stop(Pdf *p, int stop);

/* A letter on a page, in points from the page's upper left corner. */
typedef struct {
    unsigned letter;        /* Unicode; U+FFFD if the file does not say */
    float x0, y0, x1, y1;   /* the box around it */
    float bx, by, ex, ey;   /* where it begins and ends on its line */
    float size;
    int before;             /* what is between it and the last one: 0 nothing, 1 a space, 2 a new line */
} PdfLetter;
typedef struct { PdfLetter *letters; int count, room; } PdfText;
void pdf_text(Pdf *p, int page, PdfText *out); /* its letters have to be freed */
/* A piece of it as UTF-8, malloc'd. */
char *pdf_text_copy(const PdfText *t, int from, int to);

typedef struct { float x0, y0, x1, y1; int page; float top; char *address; } PdfLink; /* to a page (address NULL), or an address */
int pdf_links(Pdf *p, int page, PdfLink **out); /* how many; freed with pdf_links_free */
void pdf_links_free(PdfLink *links, int count);

typedef struct { char *title; int depth, page; float top; } PdfHeading; /* page -1: it leads nowhere */
int pdf_contents(Pdf *p, PdfHeading **out);
void pdf_contents_free(PdfHeading *headings, int count);

/* "Title", "Author", "Subject", "Creator", "Producer", "CreationDate"; malloc'd, NULL if it does not say. */
char *pdf_about(Pdf *p, const char *what);
/* What the page is called ("iv", "A-3"); its number if it has no other name. */
void pdf_page_name(Pdf *p, int page, char *out, size_t max);
