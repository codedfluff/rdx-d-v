/* print.h - printing, the same in every program (Ctrl+P): a window that asks
   for the paper and the margins, and what is printed goes into a PDF file.
   (RDX knows no printers yet.) */
#pragma once
#include "gui.h"
#include "pdfout.h"

typedef struct {
    char path[256];                 /* the file it goes to */
    char title[128];
    double w, h;                    /* the paper, in points */
    double x, y, wide, high;        /* what is within the margins */
    int backgrounds, numbers, open; /* print backgrounds; page numbers; show it afterwards */
} PrintJob;

/* Ask. 1: go on; 0: the person gave up. `backgrounds`: offer to leave them
   out. As with gui_choose_file the program waits, and `resized` is called
   when its own window got a new size. resized NULL: ask inside `parent`
   itself (which the caller draws anew afterwards). */
int print_ask(gui_window *parent, void (*resized)(void), const char *title, int backgrounds, PrintJob *job);
/* What is at the foot of page n (from 1), if it is wanted. */
void print_foot(const PrintJob *job, PdfOut *o, int n);
/* Write the file, say if that failed, show it if wanted. 0, or -1. */
int print_finish(const PrintJob *job, PdfOut *o);

/* All of it for plain text (len -1: up to the 0) and for a picture. `jpeg`: its file, if it is one, or
   NULL. 1 if it was printed. */
int print_text(gui_window *parent, void (*resized)(void), const char *title, const char *text, i64 len, int mono);
int print_picture(gui_window *parent, void (*resized)(void), const char *title, const canvas *picture, const char *jpeg);
/* The text on pages, without asking (for a job that is filled in). */
PdfOut *print_text_pages(const PrintJob *job, const char *text, i64 len, int mono, double size);
/* A job without asking: A4 upright, usual margins. */
void print_usual(PrintJob *job, const char *title, const char *path);
