/* notes.h - the notes: text files in ~/Notes, one each, that the Notes
   program writes and the desktop shows as sticky notes. How each looks and
   whether it is on the desktop is in ~/Notes/.looks. */
#pragma once
#include "gui.h"

#define NOTES_FOLDER home_path("Notes")
#define NOTES_LOOKS home_path("Notes/.looks")
#define NOTES_NEW "New note" /* what a file is called until its note has a first line */
#define NOTES_MOST 400
#define NOTES_COLORS 6

typedef struct {
    char name[100];             /* of the file, without .txt */
    u64 modified;
    i64 size;
    int color, on, x, y, w, h;  /* on: on the desktop, there */
} note_look;

/* All of them, the one written to last first (at most `max`); how many. */
int notes_list(note_look *list, int max);
void notes_path(const char *name, char out[256]);
char *notes_read(const char *name);              /* malloc'd; NULL if there is none */
int notes_write(const char *name, const char *text); /* 0, or -1 */
/* Keep how one looks (put = 0: forget it, the note is gone). */
int notes_look_keep(const note_look *look, int put);
/* A new one: makes the file and its name. 0, or -1. */
int notes_new(note_look *look);
/* A note that has no name of its own yet gets its first line's. 1: it has a new one now. */
int notes_name(note_look *look, const char *text);
/* The first line with words in it, without a box, for lists. Returns what comes after it. */
const char *notes_title(const char *text, char *out, int max);
unsigned notes_color(int color, int part);       /* part 0: the paper, 1: its bar, 2: the edge */
const char *notes_color_name(int color);
#define NOTES_INK 0x3A3320                       /* what is written on it */
#define NOTES_FAINT 0x8A8060
