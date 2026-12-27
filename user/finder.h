/* finder.h - finding files by what is in them: an index of words, kept by
   the program "indexer" in the background, and how others ask it. */
#ifndef FINDER_H
#define FINDER_H
#include "rdx.h"

/* ---- asking (the start menu, Files, search) ---- */

typedef struct {
    char kind;        /* 'n' the name has it, 'i' it is inside, 'd' a folder with that name */
    char path[400];
    char says[200];   /* the words around it ('i'), or "" */
} find_hit;

/* A connection to this user's indexer, or -1 if none runs. */
int find_connect(void);
/* Ask for files with all of these words ("in quotes": exactly so), in this
   folder and those in it (NULL: anywhere). The answer is lines, for
   find_line; the last one begins with a dot. */
int find_ask(int fd, const char *words, const char *under, int most);
/* 1: this line was a file; 0: it was the last one, with how many files are
   known and how many are still to be read; -1: neither. (Changes the line.) */
int find_line(char *line, find_hit *hit, int *known, int *left);
/* All of it at once. Returns how many were found, or -1 if there is no
   indexer or it took too long. known and left may be NULL. */
int find_files(const char *words, const char *under, find_hit *hits, int max, int timeout_ms, int *known, int *left);

/* ---- the index itself (indexer.c) ---- */

typedef struct {
    char *path, *plain;   /* plain: the name in small letters without accents */
    u64 modified;
    i64 size;
    u64 at;               /* when it was read (uptime_ms) */
    unsigned round;       /* the last look at everything that saw it */
    unsigned char gone, folder, inside; /* inside: its words are here, not only its name */
} finder_doc;

typedef struct {
    unsigned text, one;   /* where it is among the letters; its first file */
    unsigned count, room;
    unsigned *more;       /* all of them, if there are several */
} finder_word;

typedef struct {
    finder_doc *docs;
    unsigned doc_count, doc_room, gone;
    unsigned *paths, path_slots;     /* a hash table: number + 1 */
    finder_word *words;
    unsigned word_count, word_room;
    unsigned *slots, slot_count;     /* another */
    char *letters;
    unsigned letter_count, letter_room;
    u64 entries;                     /* words in files, all together */
    int full;                        /* no more words are taken in */
} finder;

typedef struct {
    unsigned doc, points;
    int by_name;
} finder_match;

void finder_free(finder *f);
long finder_find(const finder *f, const char *path);  /* its number, or -1 */
/* Take in a file (or a folder), in place of what was known of it. text: its
   contents, or NULL if only the name counts. Returns its number, or -1. */
long finder_add(finder *f, const char *path, int folder, u64 modified, i64 size, const char *text, size_t len);
void finder_remove(finder *f, const char *path);      /* with everything in it */
void finder_tidy(finder *f);                          /* lets go of what is gone, if that is much */
/* The best first; needs room for `max`. */
int finder_ask(const finder *f, const char *query, const char *under, finder_match *out, int max);
char *finder_pack(const finder *f, size_t *len);      /* as a file; to free() */
int finder_unpack(finder *f, const char *data, size_t len); /* 0, or -1: it is damaged (f is empty then) */

/* Is this text (and not a program, a picture...)? Looks at its beginning. */
int finder_is_text(const char *data, size_t len);
/* Leave out the tags of a web page, in place. Returns the new length. */
size_t finder_strip(char *text, size_t len);
/* The words around the first place that has something of the query; 0 if a
   part of it that has to be there exactly is not. */
int finder_says(const char *text, const char *query, char *out, size_t max);
int finder_exact(const char *query);                  /* does it have such parts? */
#endif
