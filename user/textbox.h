/* textbox.h - text of several lines that is written into a window: broken
   between words, with a caret, a selection, the clipboard, taking back, and
   lines to tick off ("[ ] milk" and "[x] bread"). */
#pragma once
#include "gui.h"

typedef struct {
    int start, end;             /* bytes of the text */
    int ticks;                  /* 1: a box is before it, 2: a ticked one; 3: goes on from a line with one */
} textbox_line;

typedef struct {
    char *text;                 /* UTF-8, ends with a 0 */
    int len, room;
    int caret, mark;            /* between them is what is chosen (mark == caret: nothing) */
    int scroll;                 /* how many pixels are above the top */
    int width, height;          /* of the place it was drawn in last */
    int changed;                /* counts the changes */
    unsigned ink, faint;        /* the colours (0: the theme's) */
    /* (how it is broken into lines) */
    textbox_line *lines;
    int line_count, line_room, broken_width, broken_change;
    int goal;                   /* where up and down want to be */
    /* (for taking back) */
    struct { char *text; int caret; } *undo;
    int undo_count, undo_at;    /* undo_at: which one the text is */
    int typing;                 /* the last change was a letter, too */
} textbox;

#define TEXTBOX_LINE 18         /* how high a line is */

void textbox_set(textbox *t, const char *text); /* (forgets what could be taken back) */
void textbox_free(textbox *t);
/* A key (MSG_KEY's a and d). 0: not one for text, 1: the caret moved, 2: the text changed. */
int textbox_key(textbox *t, int key, int mods);
/* The mouse, at x, y from the box's corner. press: 1 pressed, 2 pressed
   twice, 0 moved with the button held. Gives what textbox_key does (2: a
   box was ticked). */
int textbox_mouse(textbox *t, int x, int y, int press, int mods);
void textbox_wheel(textbox *t, int steps);
/* Take back (-1) or do again (1). 1 if there was something. */
int textbox_undo(textbox *t, int way);
/* Make the chosen lines ones to tick off, or ordinary ones again. */
void textbox_make_list(textbox *t);
void textbox_draw(textbox *t, canvas *c, int x, int y, int w, int h, int focus);
int textbox_lines(textbox *t, int width); /* how many lines there are at that width */
