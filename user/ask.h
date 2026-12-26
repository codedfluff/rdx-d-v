/* ask.h - questions by the system itself, on a screen no other program can
   draw on or type into (display_open_above). For sudo, passwd and login. */
#pragma once
#include "accounts.h"
#include "ui.h"

typedef struct {
    display_info screen;
    canvas frame;       /* draw here, then stage_show */
    canvas before;      /* what was on the screen */
    int events;
    int x, y, buttons;  /* the pointer */
    int lit;            /* scratch for the user */
    int layout_x, layout_y; /* (stage_layout) */
} stage;

/* `above`: over the program that has the screen. 0, or -1. */
int stage_open(stage *s, int above);
void stage_show(stage *s);
/* Draw which keyboard layout is in use there, if there are several; a click
   on it changes it. Then stage_wait gives KEY_LAYOUT: draw again. */
void stage_layout(stage *s, int x, int y);
/* The next key (what KEY_... and letters are), or one of these. Waits up to
   ms (-1: for ever). */
enum { STAGE_NOTHING = 0, STAGE_CLICK = -1, STAGE_MOVED = -2, STAGE_GONE = -3 };
int stage_wait(stage *s, int ms);
void stage_close(stage *s); /* puts back what was there */

/* A box to type in. */
typedef struct {
    const char *label;
    char text[64];
} ask_field;

/* A question in a box on the dimmed screen: a title, some lines, whom it is
   about (or NULL), fields for passwords (or none). `wrong`: what was wrong
   the last time (or NULL). 1: yes, 0: no. */
int ask_box(stage *s, const char *title, const char *text, const account *who, ask_field *fields, int count, const char *yes, const char *wrong);

/* Is a graphical program running, so that a question belongs above it? (If
   not, the text console is the place to ask.) */
int screen_in_use(void);
/* A line from the terminal; with `hidden` nothing shows. 0, or -1 (Ctrl+C, the end). */
int ask_line(const char *prompt, char *out, size_t max, int hidden);
void ask_forget(void *data, size_t len); /* overwrite a password */
