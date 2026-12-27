/* vlines.h - the lines iCalendar (.ics) and vCard (.vcf) files are made of:
   NAME;PARAMETER=X:VALUE, long ones folded over several. */
#pragma once
#include "rdx.h"

/* A file with its folded lines made whole again, each ending in \n
   (malloc'd; NULL if it cannot be read). */
char *vlines_read(const char *path);
char *vlines_of(const char *data, size_t len); /* the same with what is in memory */
/* The next line of it: cuts `at` up in place. NULL past the end. `raw`
   (malloc'd by the caller, or NULL) gets the line as it was. */
typedef struct { char *name, *parameters, *value; } vline;
int vline_next(char **at, vline *line, char *raw, int raw_room);
int vline_parameter(const vline *line, const char *name, char *out, int max); /* 1 if it is there */
void vline_text(const char *value, char *out, int max); /* \n \, \; \\ taken back */

/* Writing. */
typedef struct { char *text; size_t len, room; int failed; } vout;
void vout_line(vout *o, const char *name, const char *value);      /* the value as it is */
void vout_words(vout *o, const char *name, const char *value);     /* written so that vline_text gives it back; nothing if it is "" */
void vout_raw(vout *o, const char *lines);                         /* lines kept from reading */
char *vout_text(vout *o); /* what was written, to be freed; NULL if there was no memory */
/* To a file, all or nothing; frees it. 0, or -1. */
int vout_save(vout *o, const char *path);

/* Dates. */
void date_of_day(i64 day, int *year, int *month, int *date); /* the other way: day_number (worldtime.h) */
void new_uid(char out[48]);
char *more_text(char *text, const char *line); /* text (malloc'd or NULL) with a line added */
