/* numbers.h - real numbers and their decimal digits, exact to the last bit,
   and a few functions the processor does not have. Shared by the C library
   (strtod, printf, math.h) and the browser's JavaScript. */
#pragma once
#include "rdx.h"

/* The double nearest to digits x 10^exp (n figures '0' to '9', any number). */
double number_from_digits(const char *digits, int n, int exp);

/* Text such as -12.5e3 at the start of s: its value; *used is how many
   characters it took, 0 if there is no number. (No spaces, no "inf".) */
double number_from_text(const char *s, int len, int *used);

/* The fewest digits that read back as x (> 0), the nearest of them; at most
   17, no 0 at the end. x is 0.DIGITS x 10^(what is returned). */
int number_shortest(double x, char *digits, int *count);

/* x (>= 0) times 10^scale, rounded to a whole number: its digits (no 0 in
   front, "0" for nothing). half_up: exact halves go up, not to the even one.
   Returns how many, which is < room, or -1. */
int number_scaled(double x, int scale, int half_up, char *digits, int room);

/* x (> 0) rounded to `count` figures: as number_shortest */
int number_rounded(double x, int count, int half_up, char *digits);
