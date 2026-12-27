/* pdfout.h - writing PDF files: text as text (it can be found and copied in
   them), boxes, lines, pictures, links and a table of contents. Everything
   is in points (1/72 inch) from the page's upper left corner; colours are
   0xTTRRGGBB as in ui.h (TT: how transparent). (pdf.h reads PDF files.) */
#pragma once
#include "rdx.h"

typedef struct PdfOut PdfOut;

PdfOut *pdfout_new(const char *title, const char *made_with); /* NULL: no memory */
void pdfout_page(PdfOut *o, double w, double h);    /* a new page; what is drawn goes there */
int pdfout_pages(const PdfOut *o);

void pdfout_box(PdfOut *o, double x, double y, double w, double h, unsigned color);
void pdfout_line(PdfOut *o, double x0, double y0, double x1, double y1, double width, unsigned color);
/* From here on only what is in the box shows, until pdfout_unclip. */
void pdfout_clip(PdfOut *o, double x, double y, double w, double h);
void pdfout_unclip(PdfOut *o);

/* Text in RDX's own fonts, its baseline at y. Returns how wide it is. */
enum { PDFOUT_SANS = 0, PDFOUT_SERIF = 1, PDFOUT_MONO = 2, PDFOUT_BOLD = 8, PDFOUT_ITALIC = 16 };
double pdfout_text(PdfOut *o, double x, double y, const char *text, int len, int style, double size, unsigned color);
double pdfout_text_width(const char *text, int len, int style, double size);
/* How many bytes of the text fit in `room` (broken at a space, if there is one). */
int pdfout_text_break(const char *text, int len, double room, int style, double size);

/* A picture of w x h pixels, 0xRRGGBB or (alpha) 0xAARRGGBB, `stride` from row to row. */
void pdfout_picture(PdfOut *o, const unsigned *px, int stride, int w, int h, int alpha, double x, double y, double wide, double high);
/* A JPEG file as it is. 0, or -1 if it is of a kind that cannot be put in like that. */
int pdfout_jpeg(PdfOut *o, const unsigned char *data, size_t len, double x, double y, double wide, double high);

/* A place on this page that leads to an address. */
void pdfout_link(PdfOut *o, double x, double y, double w, double h, const char *address);
/* A line of the table of contents, leading here. depth: 0, 1... */
void pdfout_heading(PdfOut *o, const char *title, int depth, double y);

/* For programs with fonts of their own (the browser): the file of a TrueType
   or OpenType font, which has to stay in memory; its number, or -1. Then
   glyphs of it, by number, with the letter each stands for (0: none).
   `advance` is in thousandths of the size. */
int pdfout_font(PdfOut *o, const unsigned char *data, size_t len);
void pdfout_glyph(PdfOut *o, int font, unsigned glyph, unsigned letter, double advance, double x, double y, double size, unsigned color);

/* Write it all; 0, or -1. In any case it is gone afterwards. */
int pdfout_save(PdfOut *o, const char *path);
void pdfout_free(PdfOut *o); /* without writing */
