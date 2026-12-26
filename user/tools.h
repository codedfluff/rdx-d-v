/* tools.h - what several of the command-line tools need. */
#pragma once
#include "rdx.h"

/* A file, or standard input, line by line. */
typedef struct {
    int fd, ended;
    char *data;
    size_t at, have, room;
} line_reader;

/* 0, or -1 if there is no such file. NULL and "-" are standard input. */
int lines_open(line_reader *r, const char *name);
/* The next line, without its newline (ended with a 0 instead; it may hold
   others). Good until the next call. 1, 2 if it is the last one and had no
   newline, or 0 at the end. */
int lines_next(line_reader *r, char **line, size_t *len);
void lines_close(line_reader *r);

/* The names in a folder, sorted, those of folders with a / at the end.
   NULL if it is no folder. Free each and the list. */
char **folder_names(const char *path, int *count);
/* a/b, malloc'd. */
char *path_join(const char *folder, const char *name);
/* Make the folders that lead to this file. */
void make_folders_for(const char *path);

unsigned crc32_of(unsigned crc, const void *data, size_t len); /* (begin with 0) */

/* Memory, or an error message and the end of the program. */
void *must(void *pointer);

/* The keyboard layouts (layouts.c). */
#define LAYOUTS_MAX 64
#define LAYOUTS_USED 8
typedef struct {
    char name[12], brief[8], title[56]; /* cz, CS, Czech */
} key_layout;
int key_layouts(key_layout *out, int max); /* all there are; returns how many */
/* Those Super+Space goes through, at most LAYOUTS_USED; *now: the one in use. */
int key_layouts_used(key_layout *out, int *now);
int key_layout_use(const char *name);
