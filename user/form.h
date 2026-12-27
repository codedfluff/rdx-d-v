/* form.h - a window's fields that are written in, one line each, with Tab
   from one to the next, and a click to the place in the text. */
#pragma once
#include "gui.h"
#include "ui.h"
#include "oneline.h"

#define FORM_FIELDS 24
typedef struct {
    oneline line[FORM_FIELDS];
    int x[FORM_FIELDS], y[FORM_FIELDS], w[FORM_FIELDS]; /* where it was drawn (w 0: not now) */
    int at;                             /* the one with the keyboard, or -1 */
} form;

void form_begin(form *f);               /* before drawing: none is shown yet */
void form_field(form *f, canvas *c, int i, int x, int y, int w, const char *hint); /* 26 high */
/* A click: 1 if it was on one (that has the keyboard now). */
int form_press(form *f, int x, int y);
/* A key: 1 if it was for the form. */
int form_key(form *f, int key, int mods);
