/* oneline.h - a line of text that is typed into a box (ui_field draws it). */
#pragma once
#include "gui.h"

typedef struct {
    char text[260];
    int caret; /* a byte in it */
} oneline;

void oneline_set(oneline *o, const char *text);
/* A key (MSG_KEY's a and d): letters, arrows, Home, End, Backspace, Delete,
   Ctrl+V, Ctrl+C, Ctrl+U. 1 if it was one for the box. */
int oneline_key(oneline *o, int key, int mods);
/* A click, that many pixels right of the text's beginning. */
void oneline_click(oneline *o, int x);
