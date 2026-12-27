/* sums.h - working things out: sums as one writes them ("2(3+4)^2 - 10%",
   "sin(30)", "sqrt 2"), whole numbers in other bases, and units. The
   calculator, the start menu's search and the shell's calc use it. */
#pragma once
#include "rdx.h"

typedef struct Sum Sum;
typedef struct {
    double x, ans, memory;
    int degrees;                 /* sin(90) is 1 */
} SumWith;

/* Read a sum. NULL: it is none; why says what the matter is, and `at` (may
   be NULL) gets the byte where. */
Sum *sum_read(const char *text, const char **why, int *at);
void sum_free(Sum *s);
int sum_uses_x(const Sum *s);
/* What it gives; NAN where there is nothing (1/0, sqrt(-1)). */
double sum_value(const Sum *s, const SumWith *with);

/* A number as people write it, with at most `digits` (up to 15) that count. */
void sum_number(double v, char *out, size_t max, int digits);

/* Whole numbers of 8, 16, 32 or 64 bits, for programmers: + - * / % and or
   xor not << >>, numbers in `base` or as 0x..., 0o..., 0b.... 0, or -1. */
int sum_whole(const char *text, int base, int bits, i64 *out, const char **why);
/* v's lowest `bits` bits in base 2, 8, 10 (with a sign) or 16. */
void sum_in_base(i64 v, int base, int bits, char *out);

/* ---- units ---- */

typedef struct {
    int kind;                    /* of UNIT_KINDS */
    const char *names;           /* with spaces between them; first as it is written, then in full */
    double size;                 /* so many of its kind's first (temperatures: which scale) */
} Unit;
extern const Unit UNITS[];
extern const int UNIT_COUNT;
#define UNIT_KIND_COUNT 12
extern const char *const UNIT_KINDS[UNIT_KIND_COUNT];
double unit_convert(double v, const Unit *from, const Unit *to);
const Unit *unit_named(const char *word); /* any case; or NULL */
void unit_name(const Unit *u, int full, char *out, size_t max);
/* "5 km in miles": 1 and the answer, or 0. */
int unit_question(const char *text, char *out, size_t max);
/* A sum's answer as text (12 digits): 1, or 0 if the text is not one. */
int sum_question(const char *text, char *out, size_t max);
