/* pattern.h - regular expressions, as grep, sed and awk use them. */
#pragma once
#include "rdx.h"

typedef struct pattern pattern;

#define PATTERN_EXTENDED 1    /* + ? | ( ) { } mean something by themselves (grep -E, awk); otherwise with a \ */
#define PATTERN_ANY_CASE 2
#define PATTERN_AWK 4         /* extended, and \ also counts between [ and ] */

#define PATTERN_GROUPS 10     /* the whole match, and \1 to \9 */

typedef struct {
    i64 from, to;             /* -1, -1: that group took no part */
} pattern_span;

/* NULL if it makes no sense; *error then says why. */
pattern *pattern_new(const char *text, int flags, const char **error);
void pattern_free(pattern *p);
/* The first match in s that begins at `from` or later; of those that begin
   there, the longest. ^ fits only at 0. 1 if there is one. */
int pattern_find(pattern *p, const char *s, size_t len, size_t from, pattern_span spans[PATTERN_GROUPS]);
