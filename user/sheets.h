/* sheets.h - a question that slides down inside the window it is about, and
   the window to choose a font in. */
#pragma once
#include "gui.h"
#include "oneline.h"

/* Ask something in `win` itself, which is darkened and waits: `text` (lines
   end at \n; the first one is bold if there are more), a line to fill in
   (NULL: none), and up to four answers, the first being what Enter means.
   Returns the number of the answer, or -1 for Escape. An answer can also be
   given by its first letter, if there is nothing to fill in. `draw` is called
   to draw the window anew if it got another size meanwhile (gui_resized is
   done). The window must have asked for gui_want_hover to light the buttons. */
int gui_sheet(gui_window *win, void (*draw)(void), const char *text, const char *const *answers, int count, oneline *line);

/* The same, but what is typed shows as stars. */
int gui_sheet_hidden(gui_window *win, void (*draw)(void), const char *text, const char *const *answers, int count, oneline *line);

typedef struct {
    int face;         /* 0 as usual, 1 Sans, 2 Serif, 3 Mono */
    int size;         /* in half points */
    int bold, italic;
} gui_font;
/* 1: *font is the new one; 0: given up. parent, resized: as for
   gui_choose_file. */
int gui_choose_font(gui_window *parent, void (*resized)(void), gui_font *font);
