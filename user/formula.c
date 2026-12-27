/* formula.c - reading formulas and working them out (see cells.h).

   Reading makes a tree of nodes. Working out goes from cell to cell as they
   are needed; a cell that needs itself gives #LOOP!. Long chains (each cell
   adds to the one above) do not go deeper than DEEP: then the cell that is
   needed is worked out first, and the ones before it again. */
#include "cells.h"
#include "numbers.h"
#include "libc/math.h"

#define DEEP 600

/* ---------------------------------------------------------------- references in the text */

enum { REF_CELL, REF_RANGE, REF_COLS, REF_ROWS };
typedef struct {
    int kind, has_sheet, a[4];  /* a: row, column, row, column */
    int fixed[4];               /* the $ */
    char sheet[64];
} Ref;

static int word_char(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '.' || (c & 0x80); }

/* "$AB" or "$12": how long, 0 if it is none */
static int part_read(const char *s, int letters, int *value, int *fixed) {
    int i = 0, n = 0, v = 0;
    if ((*fixed = s[0] == '$') != 0) i++;
    if (letters) {
        for (; (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z'); i++) if (++n > 3) return 0; else v = v * 26 + (s[i] | 32) - 'a' + 1;
        if (!n || v > SHEET_COLS) return 0;
    } else {
        for (; s[i] >= '0' && s[i] <= '9'; i++) if (++n > 7) return 0; else v = v * 10 + s[i] - '0';
        if (!v || v > SHEET_ROWS) return 0;
    }
    *value = v - 1;
    return i;
}
static int corner_read(const char *s, Ref *r, int k) {
    int n = part_read(s, 1, &r->a[k + 1], &r->fixed[k + 1]), m = n ? part_read(s + n, 0, &r->a[k], &r->fixed[k]) : 0;
    return m ? n + m : 0;
}

/* The name of a sheet with its "!": how long. */
static int sheet_read(const char *s, char out[64]) {
    int n = 0, i = 0;
    if (s[0] == '\'') {
        for (i = 1; s[i]; i++) {
            if (s[i] == '\'' && s[++i] != '\'') break;
            if (n < 63) out[n++] = s[i];
        }
        if (s[i] != '!' || i < 3) return 0;
    } else {
        for (; word_char(s[i]); i++) if (n < 63) out[n++] = s[i];
        if (s[i] != '!' || !n) return 0;
    }
    out[n] = 0;
    return i + 1;
}

static int ref_read(const char *s, Ref *r) {
    int at, n;
    memset(r, 0, sizeof(*r));
    at = sheet_read(s, r->sheet), r->has_sheet = at > 0;
    if ((n = corner_read(s + at, r, 0)) > 0) {
        at += n;
        r->kind = REF_CELL, r->a[2] = r->a[0], r->a[3] = r->a[1];
        if (s[at] == ':' && (n = corner_read(s + at + 1, r, 2)) > 0) r->kind = REF_RANGE, at += 1 + n;
    } else {
        int columns = 1;
        n = part_read(s + at, 1, &r->a[1], &r->fixed[1]);
        if (!n) columns = 0, n = part_read(s + at, 0, &r->a[0], &r->fixed[0]);
        if (!n || s[at + n] != ':') return 0;
        at += n + 1;
        if (!(n = part_read(s + at, columns, &r->a[3 - !columns], &r->fixed[3 - !columns]))) return 0;
        at += n;
        r->kind = columns ? REF_COLS : REF_ROWS;
        if (columns) r->a[0] = 0, r->a[2] = SHEET_ROWS - 1;
        else r->a[1] = 0, r->a[3] = SHEET_COLS - 1;
    }
    return word_char(s[at]) || s[at] == '(' || s[at] == '!' ? 0 : at;
}

static void ref_order(Ref *r) {
    for (int k = 0; k < 2; k++)
        if (r->a[k] > r->a[k + 2]) {
            int x = r->a[k], f = r->fixed[k];
            r->a[k] = r->a[k + 2], r->a[k + 2] = x, r->fixed[k] = r->fixed[k + 2], r->fixed[k + 2] = f;
        }
}

int area_read(const char *text, CellArea *out) {
    Ref r;
    int n = ref_read(text, &r);
    if (!n || r.has_sheet) return 0;
    ref_order(&r);
    *out = (CellArea){r.a[0], r.a[1], r.a[2] - r.a[0] + 1, r.a[3] - r.a[1] + 1};
    return n;
}

static int ref_write(char *out, size_t max, const Ref *r) {
    int n = 0;
    char c0[8], c1[8];
    if (r->has_sheet) {
        int plain = !(r->sheet[0] >= '0' && r->sheet[0] <= '9');
        CellArea x;
        for (const char *p = r->sheet; *p; p++) if (!word_char(*p) || *p == '.') plain = 0;
        if (area_read(r->sheet, &x)) plain = 0;
        if (!plain) out[n++] = '\'';
        for (const char *p = r->sheet; *p; p++) { out[n++] = *p; if (*p == '\'') out[n++] = *p; }
        if (!plain) out[n++] = '\'';
        out[n++] = '!';
    }
    column_name(r->a[1], c0), column_name(r->a[3], c1);
#define DOLLAR(i) (r->fixed[i] ? "$" : "")
    if (r->kind == REF_COLS) n += snprintf(out + n, max - (size_t)n, "%s%s:%s%s", DOLLAR(1), c0, DOLLAR(3), c1);
    else if (r->kind == REF_ROWS) n += snprintf(out + n, max - (size_t)n, "%s%d:%s%d", DOLLAR(0), r->a[0] + 1, DOLLAR(2), r->a[2] + 1);
    else {
        n += snprintf(out + n, max - (size_t)n, "%s%s%s%d", DOLLAR(1), c0, DOLLAR(0), r->a[0] + 1);
        if (r->kind == REF_RANGE) n += snprintf(out + n, max - (size_t)n, ":%s%s%s%d", DOLLAR(3), c1, DOLLAR(2), r->a[2] + 1);
    }
    return n;
}

/* The formula with its references changed: `change` says 0 (as it was), 1, or
   -1 (what it meant is gone). NULL if nothing changed. */
static char *rewrite(const char *text, int (*change)(Ref *r, void *arg), void *arg) {
    size_t len = strlen(text), room = len + 200, n = 0;
    char *out = malloc(room);
    int any = 0;
    for (size_t i = 0; out && text[i];) {
        if (n + 200 > room) {
            char *p = realloc(out, room = room * 2 + 200);
            if (!p) { free(out); return NULL; }
            out = p;
        }
        Ref r;
        int before = i > 0 && (word_char(text[i - 1]) || text[i - 1] == '$' || text[i - 1] == ']'), k = before ? 0 : ref_read(text + i, &r), how = k ? change(&r, arg) : 0;
        if (k) {
            if (how > 0) n += (size_t)ref_write(out + n, room - n, &r);
            else if (how < 0) memcpy(out + n, "#REF!", 5), n += 5;
            else {
                if (n + (size_t)k + 200 > room) { char *p = realloc(out, room += (size_t)k + 200); if (!p) { free(out); return NULL; } out = p; }
                memcpy(out + n, text + i, (size_t)k), n += (size_t)k;
            }
            any |= how != 0, i += (size_t)k;
        } else if (text[i] == '"' || text[i] == '\'') {
            char q = text[i];
            do { if (n + 2 > room) { char *p = realloc(out, room *= 2); if (!p) { free(out); return NULL; } out = p; } out[n++] = text[i++]; } while (text[i] && text[i] != q);
            if (text[i]) out[n++] = text[i++];
        } else out[n++] = text[i++];
    }
    if (!out || !any) { free(out); return NULL; }
    out[n] = 0;
    return out;
}

static int change_move(Ref *r, void *arg) {
    const int *by = arg;
    int any = 0;
    for (int i = 0; i < 4; i++) {
        if ((r->kind == REF_COLS && !(i & 1)) || (r->kind == REF_ROWS && i & 1) || r->fixed[i]) continue;
        r->a[i] += by[i & 1];
        if (r->a[i] < 0 || r->a[i] >= (i & 1 ? SHEET_COLS : SHEET_ROWS)) return -1;
        any |= by[i & 1] != 0;
    }
    ref_order(r);
    return any;
}
char *formula_moved(const char *text, int rows, int cols) {
    int by[2] = {rows, cols};
    return rewrite(text, change_move, by);
}

typedef struct { const Book *b; int own, sheet, columns, at, count; const char *old, *now; } Change;
static int change_shift(Ref *r, void *arg) {
    const Change *c = arg;
    int on = r->has_sheet ? sheet_find(c->b, r->sheet, (int)strlen(r->sheet)) : c->own;
    if (on != c->sheet || (r->kind == REF_COLS && !c->columns) || (r->kind == REF_ROWS && c->columns)) return 0;
    ref_order(r);
    CellArea a = {r->a[0], r->a[1], r->a[2] - r->a[0] + 1, r->a[3] - r->a[1] + 1}, was = a;
    area_shift(&a, c->columns, c->at, c->count);
    if (a.rows <= 0 || a.cols <= 0) return -1;
    if (!memcmp(&a, &was, sizeof(a))) return 0;
    r->a[0] = a.row, r->a[1] = a.col, r->a[2] = a.row + a.rows - 1, r->a[3] = a.col + a.cols - 1;
    if (r->a[2] >= SHEET_ROWS) r->a[2] = SHEET_ROWS - 1;
    if (r->a[3] >= SHEET_COLS) r->a[3] = SHEET_COLS - 1;
    return r->a[0] >= SHEET_ROWS || r->a[1] >= SHEET_COLS ? -1 : 1;
}
char *formula_shifted(const Book *b, const char *text, int own, int sheet, int columns, int at, int count) {
    Change c = {.b = b, .own = own, .sheet = sheet, .columns = columns, .at = at, .count = count};
    return rewrite(text, change_shift, &c);
}
static int change_name(Ref *r, void *arg) {
    const Change *c = arg;
    if (!r->has_sheet || strlen(r->sheet) != strlen(c->old) || strncasecmp(r->sheet, c->old, strlen(c->old))) return 0;
    snprintf(r->sheet, sizeof(r->sheet), "%s", c->now);
    return 1;
}
char *formula_renamed(const char *text, const char *old, const char *now) {
    Change c = {.old = old, .now = now};
    return rewrite(text, change_name, &c);
}

/* ---------------------------------------------------------------- the functions there are */

enum { AREA = 1 /* takes areas as they are */, LAZY = 2 /* looks at its arguments itself */, ERRORS = 4 /* errors are for it */ };
#define FUNCTIONS(F) \
    F(SUM, "SUM", 1, 255, AREA, "numbers...|all added up") \
    F(AVERAGE, "AVERAGE", 1, 255, AREA, "numbers...|their average") \
    F(COUNT, "COUNT", 1, 255, AREA, "values...|how many are numbers") \
    F(COUNTA, "COUNTA", 1, 255, AREA, "values...|how many are not empty") \
    F(COUNTBLANK, "COUNTBLANK", 1, 1, AREA, "area|how many are empty") \
    F(MIN, "MIN", 1, 255, AREA, "numbers...|the smallest") \
    F(MAX, "MAX", 1, 255, AREA, "numbers...|the largest") \
    F(PRODUCT, "PRODUCT", 1, 255, AREA, "numbers...|all multiplied") \
    F(SUMSQ, "SUMSQ", 1, 255, AREA, "numbers...|the sum of their squares") \
    F(MEDIAN, "MEDIAN", 1, 255, AREA, "numbers...|the one in the middle") \
    F(MODE, "MODE", 1, 255, AREA, "numbers...|the most frequent one") \
    F(MODESNGL, "MODE.SNGL", 1, 255, AREA, "numbers...|the most frequent one") \
    F(STDEV, "STDEV", 1, 255, AREA, "numbers...|standard deviation of a sample") \
    F(STDEVS, "STDEV.S", 1, 255, AREA, "numbers...|standard deviation of a sample") \
    F(STDEVP, "STDEVP", 1, 255, AREA, "numbers...|standard deviation of all") \
    F(STDEVDP, "STDEV.P", 1, 255, AREA, "numbers...|standard deviation of all") \
    F(VAR, "VAR", 1, 255, AREA, "numbers...|variance of a sample") \
    F(VARS, "VAR.S", 1, 255, AREA, "numbers...|variance of a sample") \
    F(VARP, "VARP", 1, 255, AREA, "numbers...|variance of all") \
    F(VARDP, "VAR.P", 1, 255, AREA, "numbers...|variance of all") \
    F(GEOMEAN, "GEOMEAN", 1, 255, AREA, "numbers...|geometric mean") \
    F(LARGE, "LARGE", 2, 2, AREA, "area, n|the n-th largest") \
    F(SMALL, "SMALL", 2, 2, AREA, "area, n|the n-th smallest") \
    F(RANK, "RANK", 2, 3, AREA, "number, area, upwards|which place it has") \
    F(RANKEQ, "RANK.EQ", 2, 3, AREA, "number, area, upwards|which place it has") \
    F(PERCENTILE, "PERCENTILE", 2, 2, AREA, "area, share|below which that share (0 to 1) lies") \
    F(PERCENTILEINC, "PERCENTILE.INC", 2, 2, AREA, "area, share|below which that share (0 to 1) lies") \
    F(QUARTILE, "QUARTILE", 2, 2, AREA, "area, quarter|0 to 4: smallest to largest") \
    F(QUARTILEINC, "QUARTILE.INC", 2, 2, AREA, "area, quarter|0 to 4: smallest to largest") \
    F(CORREL, "CORREL", 2, 2, AREA, "area, area|how much they go together (-1 to 1)") \
    F(SLOPE, "SLOPE", 2, 2, AREA, "ys, xs|how steep the line through the points is") \
    F(INTERCEPT, "INTERCEPT", 2, 2, AREA, "ys, xs|where that line is at x = 0") \
    F(FORECAST, "FORECAST", 3, 3, AREA, "x, ys, xs|where that line is at x") \
    F(SUMIF, "SUMIF", 2, 3, AREA, "area, condition, sum area|sum where it holds: \">5\", \"a*\"") \
    F(SUMIFS, "SUMIFS", 3, 255, AREA, "sum area, area, condition...|sum where all hold") \
    F(COUNTIF, "COUNTIF", 2, 2, AREA, "area, condition|how many fulfil it: \">5\", \"a*\"") \
    F(COUNTIFS, "COUNTIFS", 2, 254, AREA, "area, condition...|how many fulfil all") \
    F(AVERAGEIF, "AVERAGEIF", 2, 3, AREA, "area, condition, area|average where it holds") \
    F(AVERAGEIFS, "AVERAGEIFS", 3, 255, AREA, "area, area, condition...|average where all hold") \
    F(MINIFS, "MINIFS", 3, 255, AREA, "area, area, condition...|smallest where all hold") \
    F(MAXIFS, "MAXIFS", 3, 255, AREA, "area, area, condition...|largest where all hold") \
    F(SUMPRODUCT, "SUMPRODUCT", 1, 255, AREA, "areas...|multiplied side by side, then added up") \
    F(SUBTOTAL, "SUBTOTAL", 2, 255, AREA, "which, areas...|9: sum, 1: average, 2: count, 4: max, 5: min") \
    F(IF, "IF", 1, 3, LAZY, "condition, then, otherwise|one of the two") \
    F(IFS, "IFS", 2, 254, LAZY, "condition, value...|the first whose condition holds") \
    F(SWITCH, "SWITCH", 3, 255, LAZY, "value, case, result..., otherwise|the result of the case it is") \
    F(CHOOSE, "CHOOSE", 2, 255, LAZY, "n, values...|the n-th of them") \
    F(IFERROR, "IFERROR", 2, 2, LAZY, "value, otherwise|the other one if the first is an error") \
    F(IFNA, "IFNA", 2, 2, LAZY, "value, otherwise|the other one if the first is #N/A") \
    F(AND, "AND", 1, 255, AREA, "conditions...|do all hold?") \
    F(OR, "OR", 1, 255, AREA, "conditions...|does one hold?") \
    F(XOR, "XOR", 1, 255, AREA, "conditions...|does an odd number hold?") \
    F(NOT, "NOT", 1, 1, 0, "condition|the opposite") \
    F(TRUEF, "TRUE", 0, 0, 0, "|TRUE") \
    F(FALSEF, "FALSE", 0, 0, 0, "|FALSE") \
    F(NA, "NA", 0, 0, 0, "|the error #N/A") \
    F(ISBLANK, "ISBLANK", 1, 1, ERRORS, "value|is it empty?") \
    F(ISNUMBER, "ISNUMBER", 1, 1, ERRORS, "value|is it a number?") \
    F(ISTEXT, "ISTEXT", 1, 1, ERRORS, "value|is it a text?") \
    F(ISNONTEXT, "ISNONTEXT", 1, 1, ERRORS, "value|is it no text?") \
    F(ISLOGICAL, "ISLOGICAL", 1, 1, ERRORS, "value|is it TRUE or FALSE?") \
    F(ISERROR, "ISERROR", 1, 1, ERRORS, "value|is it an error?") \
    F(ISERR, "ISERR", 1, 1, ERRORS, "value|is it an error other than #N/A?") \
    F(ISNA, "ISNA", 1, 1, ERRORS, "value|is it #N/A?") \
    F(ISEVEN, "ISEVEN", 1, 1, 0, "number|is it even?") \
    F(ISODD, "ISODD", 1, 1, 0, "number|is it odd?") \
    F(ISFORMULA, "ISFORMULA", 1, 1, AREA, "cell|is there a formula in it?") \
    F(N, "N", 1, 1, 0, "value|as a number") \
    F(T, "T", 1, 1, 0, "value|the text, if it is one") \
    F(TYPE, "TYPE", 1, 1, ERRORS, "value|1 number, 2 text, 4 condition, 16 error") \
    F(ABS, "ABS", 1, 1, 0, "number|without its sign") \
    F(SIGN, "SIGN", 1, 1, 0, "number|-1, 0 or 1") \
    F(INT, "INT", 1, 1, 0, "number|rounded down to a whole one") \
    F(TRUNC, "TRUNC", 1, 2, 0, "number, digits|cut off") \
    F(ROUND, "ROUND", 1, 2, 0, "number, digits|rounded") \
    F(ROUNDUP, "ROUNDUP", 1, 2, 0, "number, digits|rounded away from 0") \
    F(ROUNDDOWN, "ROUNDDOWN", 1, 2, 0, "number, digits|rounded towards 0") \
    F(MROUND, "MROUND", 2, 2, 0, "number, step|to the nearest multiple") \
    F(CEILING, "CEILING", 1, 2, 0, "number, step|up to the next multiple") \
    F(CEILINGMATH, "CEILING.MATH", 1, 2, 0, "number, step|up to the next multiple") \
    F(FLOOR, "FLOOR", 1, 2, 0, "number, step|down to the next multiple") \
    F(FLOORMATH, "FLOOR.MATH", 1, 2, 0, "number, step|down to the next multiple") \
    F(EVEN, "EVEN", 1, 1, 0, "number|up to the next even one") \
    F(ODD, "ODD", 1, 1, 0, "number|up to the next odd one") \
    F(MOD, "MOD", 2, 2, 0, "number, divisor|what is left over") \
    F(QUOTIENT, "QUOTIENT", 2, 2, 0, "number, divisor|how many times it fits") \
    F(POWER, "POWER", 2, 2, 0, "number, power|number ^ power") \
    F(SQRT, "SQRT", 1, 1, 0, "number|square root") \
    F(EXP, "EXP", 1, 1, 0, "number|e ^ number") \
    F(LN, "LN", 1, 1, 0, "number|natural logarithm") \
    F(LOG, "LOG", 1, 2, 0, "number, base|logarithm (base 10)") \
    F(LOG10, "LOG10", 1, 1, 0, "number|logarithm to base 10") \
    F(PI, "PI", 0, 0, 0, "|3.14159...") \
    F(SIN, "SIN", 1, 1, 0, "angle|sine (the angle in radians)") \
    F(COS, "COS", 1, 1, 0, "angle|cosine (the angle in radians)") \
    F(TAN, "TAN", 1, 1, 0, "angle|tangent (the angle in radians)") \
    F(ASIN, "ASIN", 1, 1, 0, "number|the angle with that sine") \
    F(ACOS, "ACOS", 1, 1, 0, "number|the angle with that cosine") \
    F(ATAN, "ATAN", 1, 1, 0, "number|the angle with that tangent") \
    F(ATAN2, "ATAN2", 2, 2, 0, "x, y|the angle of a point") \
    F(SINH, "SINH", 1, 1, 0, "number|hyperbolic sine") \
    F(COSH, "COSH", 1, 1, 0, "number|hyperbolic cosine") \
    F(TANH, "TANH", 1, 1, 0, "number|hyperbolic tangent") \
    F(RADIANS, "RADIANS", 1, 1, 0, "degrees|as radians") \
    F(DEGREES, "DEGREES", 1, 1, 0, "radians|as degrees") \
    F(FACT, "FACT", 1, 1, 0, "n|1 x 2 x ... x n") \
    F(COMBIN, "COMBIN", 2, 2, 0, "n, k|ways to take k of n") \
    F(PERMUT, "PERMUT", 2, 2, 0, "n, k|ways to take k of n in a row") \
    F(GCD, "GCD", 1, 255, AREA, "numbers...|greatest common divisor") \
    F(LCM, "LCM", 1, 255, AREA, "numbers...|least common multiple") \
    F(RAND, "RAND", 0, 0, 0, "|any number from 0 to 1") \
    F(RANDBETWEEN, "RANDBETWEEN", 2, 2, 0, "from, to|any whole number between") \
    F(LEN, "LEN", 1, 1, 0, "text|how many letters it has") \
    F(LEFT, "LEFT", 1, 2, 0, "text, n|its first n letters") \
    F(RIGHT, "RIGHT", 1, 2, 0, "text, n|its last n letters") \
    F(MID, "MID", 3, 3, 0, "text, from, n|n letters out of it") \
    F(UPPER, "UPPER", 1, 1, 0, "text|in capitals") \
    F(LOWER, "LOWER", 1, 1, 0, "text|in small letters") \
    F(PROPER, "PROPER", 1, 1, 0, "text|every word with a capital") \
    F(TRIM, "TRIM", 1, 1, 0, "text|without spaces too many") \
    F(CLEAN, "CLEAN", 1, 1, 0, "text|without line ends and the like") \
    F(CONCATENATE, "CONCATENATE", 1, 255, AREA, "texts...|joined") \
    F(CONCAT, "CONCAT", 1, 255, AREA, "texts...|joined") \
    F(TEXTJOIN, "TEXTJOIN", 3, 255, AREA, "between, leave out empty, texts...|joined") \
    F(FIND, "FIND", 2, 3, 0, "what, text, from|where it is") \
    F(SEARCH, "SEARCH", 2, 3, 0, "what, text, from|where it is; a = A, * and ?") \
    F(SUBSTITUTE, "SUBSTITUTE", 3, 4, 0, "text, old, new, which|put in its place") \
    F(REPLACE, "REPLACE", 4, 4, 0, "text, from, n, new|n letters exchanged") \
    F(REPT, "REPT", 2, 2, 0, "text, n|n times") \
    F(EXACT, "EXACT", 2, 2, 0, "text, text|are they the same to the letter?") \
    F(CHAR, "CHAR", 1, 1, 0, "code|that character") \
    F(UNICHAR, "UNICHAR", 1, 1, 0, "code|that character") \
    F(CODE, "CODE", 1, 1, 0, "text|the first character's code") \
    F(UNICODEF, "UNICODE", 1, 1, 0, "text|the first character's code") \
    F(VALUE, "VALUE", 1, 1, 0, "text|as a number") \
    F(TEXT, "TEXT", 2, 2, 0, "value, format|\"0.00\", \"#,##0\", \"yyyy-mm-dd\"...") \
    F(FIXED, "FIXED", 1, 3, 0, "number, digits, no commas|as text") \
    F(VLOOKUP, "VLOOKUP", 3, 4, AREA, "value, area, column, nearly|from the row that begins with it (FALSE: exactly)") \
    F(HLOOKUP, "HLOOKUP", 3, 4, AREA, "value, area, row, nearly|from the column that begins with it") \
    F(LOOKUP, "LOOKUP", 2, 3, AREA, "value, sorted area, results|the result beside it") \
    F(XLOOKUP, "XLOOKUP", 3, 6, AREA, "value, area, results, if none, how|the result beside it") \
    F(MATCH, "MATCH", 2, 3, AREA, "value, area, how|its place (0: exactly)") \
    F(XMATCH, "XMATCH", 2, 4, AREA, "value, area, how|its place") \
    F(INDEX, "INDEX", 2, 3, AREA, "area, row, column|what is there") \
    F(ROW, "ROW", 0, 1, AREA, "cell|its row's number") \
    F(COLUMN, "COLUMN", 0, 1, AREA, "cell|its column's number") \
    F(ROWS, "ROWS", 1, 1, AREA, "area|how many rows") \
    F(COLUMNS, "COLUMNS", 1, 1, AREA, "area|how many columns") \
    F(INDIRECT, "INDIRECT", 1, 2, 0, "text|the cell with that name") \
    F(OFFSET, "OFFSET", 3, 5, AREA, "cell, rows, columns, height, width|an area beside it") \
    F(ADDRESS, "ADDRESS", 2, 4, 0, "row, column, how|a cell's name") \
    F(TODAY, "TODAY", 0, 0, 0, "|today's date") \
    F(NOW, "NOW", 0, 0, 0, "|date and time") \
    F(DATE, "DATE", 3, 3, 0, "year, month, day|that date") \
    F(TIME, "TIME", 3, 3, 0, "hours, minutes, seconds|that time") \
    F(YEAR, "YEAR", 1, 1, 0, "date|its year") \
    F(MONTH, "MONTH", 1, 1, 0, "date|its month") \
    F(DAY, "DAY", 1, 1, 0, "date|its day") \
    F(HOUR, "HOUR", 1, 1, 0, "time|its hour") \
    F(MINUTE, "MINUTE", 1, 1, 0, "time|its minute") \
    F(SECOND, "SECOND", 1, 1, 0, "time|its second") \
    F(WEEKDAY, "WEEKDAY", 1, 2, 0, "date, how|1 Sunday; how 2: 1 Monday") \
    F(WEEKNUM, "WEEKNUM", 1, 2, 0, "date, how|which week of the year") \
    F(ISOWEEKNUM, "ISOWEEKNUM", 1, 1, 0, "date|the calendar week") \
    F(DATEVALUE, "DATEVALUE", 1, 1, 0, "text|as a date") \
    F(TIMEVALUE, "TIMEVALUE", 1, 1, 0, "text|as a time") \
    F(EDATE, "EDATE", 2, 2, 0, "date, months|so many months later") \
    F(EOMONTH, "EOMONTH", 2, 2, 0, "date, months|the last day of that month") \
    F(DAYS, "DAYS", 2, 2, 0, "end, start|days between") \
    F(DATEDIF, "DATEDIF", 3, 3, 0, "start, end, unit|\"y\", \"m\", \"d\", \"ym\", \"yd\" or \"md\"") \
    F(NETWORKDAYS, "NETWORKDAYS", 2, 3, AREA, "start, end, holidays|Mondays to Fridays between") \
    F(WORKDAY, "WORKDAY", 2, 3, AREA, "start, days, holidays|so many working days later") \
    F(PMT, "PMT", 3, 5, 0, "rate, periods, loan, rest, at start|what to pay each time") \
    F(FV, "FV", 3, 5, 0, "rate, periods, payment, start, at start|what it grows to") \
    F(PV, "PV", 3, 5, 0, "rate, periods, payment, end, at start|what it is worth now") \
    F(NPER, "NPER", 3, 5, 0, "rate, payment, start, end, at start|how many periods") \
    F(RATE, "RATE", 3, 6, 0, "periods, payment, start, end, at start|the interest rate") \
    F(IPMT, "IPMT", 4, 6, 0, "rate, period, periods, loan|the interest in one payment") \
    F(PPMT, "PPMT", 4, 6, 0, "rate, period, periods, loan|what one payment pays back") \
    F(NPV, "NPV", 2, 255, AREA, "rate, payments...|what they are worth now") \
    F(IRR, "IRR", 1, 2, AREA, "payments|the rate at which they are worth nothing") \
    F(DEC2BIN, "DEC2BIN", 1, 2, 0, "number, digits|in base 2") \
    F(DEC2HEX, "DEC2HEX", 1, 2, 0, "number, digits|in base 16") \
    F(DEC2OCT, "DEC2OCT", 1, 2, 0, "number, digits|in base 8") \
    F(BIN2DEC, "BIN2DEC", 1, 1, 0, "text|from base 2") \
    F(HEX2DEC, "HEX2DEC", 1, 1, 0, "text|from base 16") \
    F(OCT2DEC, "OCT2DEC", 1, 1, 0, "text|from base 8")

#define F(id, name, least, most, flags, says) FN_##id,
enum { FUNCTIONS(F) FN_ALL };
#undef F
#define F(id, name, least, most, flags, says) {name, least, most, flags, says},
static const struct { const char *name; int least, most, flags; const char *says; } FN[] = {FUNCTIONS(F)};
#undef F

int formula_function(int i, const char **name, const char **says) {
    if (i < 0 || i >= FN_ALL) return 0;
    *name = FN[i].name, *says = FN[i].says;
    return 1;
}

/* ---------------------------------------------------------------- reading */

enum { N_NUMBER, N_TEXT, N_BOOL, N_ERROR, N_NOTHING, N_REF, N_FN, N_OP, N_MINUS, N_PLUS, N_PERCENT, N_ARRAY };
enum { OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_POW, OP_JOIN, OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE };
typedef struct {
    unsigned char kind, op, fixed;
    short fn;
    int a, b, next, up;         /* operands; arguments: a is the first, next the one after, b how many */
    union { double n; int text; struct { int sheet, r0, c0, r1, c1; }; };
} Node;
struct Formula { Node *n; int count, room, root; char *text; int text_len, text_room; };

typedef struct { Formula *f; const Book *b; const char *s, *why; int sheet, depth, names; } Reader;

static int bad(Reader *r, const char *why) {
    if (!r->why) r->why = why;
    return -1;
}
static int node(Reader *r, int kind) {
    Formula *f = r->f;
    if (f->count == f->room) {
        int n = f->room * 2 + 8;
        Node *p = realloc(f->n, sizeof(*p) * (size_t)n);
        if (!p) return bad(r, "There is not enough memory.");
        f->n = p, f->room = n;
    }
    f->n[f->count] = (Node){.kind = (unsigned char)kind, .a = -1, .b = -1, .next = -1, .up = -1};
    return f->count++;
}
static int text_add(Reader *r, const char *s, int len) {
    Formula *f = r->f;
    if (f->text_len + len + 1 > f->text_room) {
        int n = f->text_room * 2 + len + 32;
        char *p = realloc(f->text, (size_t)n);
        if (!p) return bad(r, "There is not enough memory.");
        f->text = p, f->text_room = n;
    }
    memcpy(f->text + f->text_len, s, (size_t)len);
    f->text[f->text_len + len] = 0;
    f->text_len += len + 1;
    return f->text_len - len - 1;
}
static void spaces(Reader *r) { while (*r->s == ' ' || *r->s == '\n' || *r->s == '\t' || *r->s == '\r') r->s++; }

static int read_op(Reader *r, int level);

static int read_text(Reader *r) {
    const char *from = ++r->s;
    while (*r->s && (*r->s != '"' || *++r->s == '"')) r->s++;
    if (r->s[-1] != '"' || r->s == from) return bad(r, "A \" is missing at the end of a text.");
    int len = (int)(r->s - 1 - from), at = text_add(r, from, len), k = at, n = node(r, N_TEXT);
    if (at < 0 || n < 0) return -1;
    char *t = r->f->text;
    for (int i = at; i < at + len; i++) { t[k++] = t[i]; if (t[i] == '"') i++; }
    t[k] = 0;
    r->f->n[n].text = at;
    return n;
}

static int read_one(Reader *r) {
    spaces(r);
    const char *s = r->s;
    Ref ref;
    int n, used;
    if (*s == '(') {
        r->s++;
        n = read_op(r, 0);
        spaces(r);
        if (n < 0) return -1;
        if (*r->s != ')') return bad(r, "A ) is missing.");
        r->s++;
        return n;
    }
    if (*s == '"') return read_text(r);
    if (*s == '#') {
        for (int e = 1; e < ERR_COUNT; e++)
            if (!strncasecmp(s, CELL_ERRORS[e], strlen(CELL_ERRORS[e]))) {
                r->s += strlen(CELL_ERRORS[e]);
                if ((n = node(r, N_ERROR)) >= 0) r->f->n[n].a = e;
                return n;
            }
        return bad(r, "There is no such error.");
    }
    if (*s == '{') {
        int rows = 1, cols = 0, width = 0, last = -1, all = node(r, N_ARRAY);
        if (all < 0) return -1;
        r->s++;
        for (;;) {
            spaces(r);
            int minus = *r->s == '-' ? (r->s++, 1) : 0;
            n = *r->s == '{' || *r->s == '(' ? -1 : read_one(r);
            if (n < 0) return bad(r, "Only numbers and texts can be in { }.");
            Node *x = &r->f->n[n];
            if (x->kind > N_ERROR || (minus && x->kind != N_NUMBER)) return bad(r, "Only numbers and texts can be in { }.");
            if (minus) x->n = -x->n;
            if (last < 0) r->f->n[all].a = n;
            else r->f->n[last].next = n;
            last = n, cols++;
            spaces(r);
            if (*r->s == ',') { r->s++; continue; }
            if (width && cols != width) return bad(r, "The rows in { } are not equally long.");
            width = cols, cols = 0;
            if (*r->s == ';') { r->s++, rows++; continue; }
            if (*r->s != '}') return bad(r, "A } is missing.");
            r->s++;
            r->f->n[all].b = rows, r->f->n[all].up = width;
            return all;
        }
    }
    if ((used = ref_read(s, &ref)) > 0) {
        r->s += used;
        ref_order(&ref);
        int on = ref.has_sheet ? sheet_find(r->b, ref.sheet, (int)strlen(ref.sheet)) : r->sheet;
        if ((n = node(r, on < 0 ? N_ERROR : N_REF)) < 0) return -1;
        Node *x = &r->f->n[n];
        if (on < 0) x->a = ERR_REF;
        else x->sheet = on, x->r0 = ref.a[0], x->c0 = ref.a[1], x->r1 = ref.a[2], x->c1 = ref.a[3];
        return n;
    }
    double v = number_from_text(s, (int)strlen(s), &used);
    if (used > 0 && *s != '-' && *s != '+') {
        r->s += used;
        if ((n = node(r, N_NUMBER)) >= 0) r->f->n[n].n = v;
        return n;
    }
    char sheet[64];
    if ((used = sheet_read(s, sheet)) > 0 && s[used] == '#') { r->s += used; return read_one(r); } /* Sheet1!#REF! */
    int len = 0;
    while (word_char(s[len])) len++;
    if (!len) return bad(r, *s ? "Something is missing, or a sign is where none can be." : "The formula is not finished.");
    if (s[len] == '(') {
        const char *name = s;
        int fn = -1, count = 0, last = -1;
        if (len > 6 && !strncasecmp(name, "_xlfn.", 6)) name += 6, len -= 6; /* (how files write newer functions) */
        for (int i = 0; i < FN_ALL; i++) if ((int)strlen(FN[i].name) == len && !strncasecmp(FN[i].name, name, (size_t)len)) { fn = i; break; }
        if (fn < 0) return bad(r, "There is no such function.");
        r->s = name + len + 1;
        if ((n = node(r, N_FN)) < 0) return -1;
        spaces(r);
        if (*r->s == ')') r->s++;
        else for (;;) {
            spaces(r);
            int arg = *r->s == ',' || *r->s == ';' || *r->s == ')' ? node(r, N_NOTHING) : read_op(r, 0);
            if (arg < 0) return -1;
            if (last < 0) r->f->n[n].a = arg;
            else r->f->n[last].next = arg;
            last = arg, count++;
            spaces(r);
            if (*r->s == ')') { r->s++; break; }
            if (*r->s != ',' && *r->s != ';') return bad(r, "A ) is missing after a function.");
            r->s++;
        }
        if (count < FN[fn].least) return bad(r, "The function needs more values.");
        if (count > FN[fn].most) return bad(r, "Those are too many values for the function.");
        r->f->n[n].fn = (short)fn, r->f->n[n].b = count;
        return n;
    }
    if ((len == 4 && !strncasecmp(s, "TRUE", 4)) || (len == 5 && !strncasecmp(s, "FALSE", 5))) {
        r->s += len;
        if ((n = node(r, N_BOOL)) >= 0) r->f->n[n].n = len == 4;
        return n;
    }
    for (int i = 0; i < r->b->name_count; i++)
        if ((int)strlen(r->b->names[i].name) == len && !strncasecmp(r->b->names[i].name, s, (size_t)len)) {
            if (r->names > 8) return bad(r, "A name means itself.");
            const char *after = s + len;
            r->s = r->b->names[i].means, r->names++;
            if (*r->s == '=') r->s++;
            n = read_op(r, 0);
            spaces(r);
            if (n >= 0 && *r->s) n = bad(r, "What a name means cannot be read.");
            r->s = after, r->names--;
            return n;
        }
    return bad(r, "There is no such name. (Texts belong in \"quotes\".)");
}

/* From weak to strong: comparing, &, + -, * /, ^, the sign, %. */
static int read_op(Reader *r, int level) {
    if (++r->depth > 200) { r->depth--; return bad(r, "The formula has too many brackets."); }
    int n;
    if (level == 5) {
        spaces(r);
        if (*r->s == '-' || *r->s == '+') {
            int kind = *r->s++ == '-' ? N_MINUS : N_PLUS, a = read_op(r, 5);
            if ((n = a < 0 ? -1 : node(r, kind)) >= 0) r->f->n[n].a = a;
        } else {
            n = read_one(r);
            for (spaces(r); n >= 0 && *r->s == '%'; spaces(r)) {
                int p = node(r, N_PERCENT);
                if (p >= 0) r->f->n[p].a = n;
                n = p, r->s++;
            }
        }
        r->depth--;
        return n;
    }
    n = read_op(r, level + 1);
    while (n >= 0) {
        spaces(r);
        char c = *r->s;
        int op = -1, len = 1;
        if (level == 0 && c == '<') op = r->s[1] == '>' ? (len = 2, OP_NE) : r->s[1] == '=' ? (len = 2, OP_LE) : OP_LT;
        if (level == 0 && c == '>') op = r->s[1] == '=' ? (len = 2, OP_GE) : OP_GT;
        if (level == 0 && c == '=') op = OP_EQ;
        if (level == 1 && c == '&') op = OP_JOIN;
        if (level == 2 && (c == '+' || c == '-')) op = c == '+' ? OP_ADD : OP_SUB;
        if (level == 3 && (c == '*' || c == '/')) op = c == '*' ? OP_MUL : OP_DIV;
        if (level == 4 && c == '^') op = OP_POW;
        if (op < 0) break;
        r->s += len;
        int right = read_op(r, level + 1), o = right < 0 ? -1 : node(r, N_OP);
        if (o >= 0) r->f->n[o].op = (unsigned char)op, r->f->n[o].a = n, r->f->n[o].b = right, r->f->n[n].up = o;
        n = o;
    }
    r->depth--;
    return n;
}

Formula *formula_read(const Book *b, int sheet, const char *text, const char **why) {
    Formula *f = calloc(1, sizeof(*f));
    if (!f) return NULL;
    Reader r = {.f = f, .b = b, .sheet = sheet, .s = text + (*text == '=')};
    f->root = read_op(&r, 0);
    spaces(&r);
    if (f->root >= 0 && *r.s) f->root = bad(&r, *r.s == ')' ? "There is a ) too many." : "Something is where nothing can be.");
    if (f->root < 0) {
        if (why) *why = r.why;
        formula_free(f);
        return NULL;
    }
    return f;
}
void formula_free(Formula *f) {
    if (!f) return;
    free(f->n), free(f->text), free(f);
}

/* ---------------------------------------------------------------- values while working out */

enum { IS_AREA = 10, IS_ARRAY = 11 };
typedef struct V {
    unsigned char kind, error;
    double n;
    const char *s;
    union { struct { int sheet, r0, c0, r1, c1; }; struct { struct V *items; int rows, cols; }; };
} V;

/* Memory for them, given back all at once. */
typedef struct Piece { struct Piece *before; size_t used, room; } Piece;
static Piece *piece;
static size_t piece_total;
static int no_memory;
static void *take(size_t n) {
    static double nothing[8];
    n = (n + 15) & ~(size_t)15;
    if (!piece || piece->room - piece->used < n) {
        size_t room = n > 65536 ? n : 65536;
        Piece *p = room > (size_t)512 << 20 ? NULL : malloc(sizeof(Piece) + 16 + room);
        if (!p) { no_memory = 1; return n <= sizeof(nothing) ? nothing : NULL; }
        p->before = piece, p->used = 0, p->room = room, piece = p, piece_total += room;
    }
    void *at = (char *)piece + ((sizeof(Piece) + 15) & ~(size_t)15) + piece->used;
    piece->used += n;
    return at;
}
typedef struct { Piece *p; size_t used; } Mark;
static Mark mark(void) { return (Mark){piece, piece ? piece->used : 0}; }
static void release(Mark m) {
    while (piece != m.p) { Piece *p = piece; piece = p->before, piece_total -= p->room, free(p); }
    if (piece) piece->used = m.used;
}

static Book *book;
static int own_sheet, own_row, own_col, arrays, depth, looped;
static Cell *later;

static V num(double n) { return n != n || isinf(n) ? (V){.kind = IS_ERROR, .error = ERR_NUM} : (V){.kind = IS_NUMBER, .n = n}; }
static V yes(int on) { return (V){.kind = IS_BOOL, .n = on != 0}; }
static V wrong(int e) { return (V){.kind = IS_ERROR, .error = (unsigned char)e}; }
static V text_of(const char *s) { return (V){.kind = IS_TEXT, .s = s}; }
static char *room_for(size_t len) {
    char *p = take(len + 1);
    if (p) p[0] = 0;
    return p;
}
static V copied(const char *s, size_t len) {
    char *p = room_for(len);
    if (!p) return wrong(ERR_VALUE);
    memcpy(p, s, len), p[len] = 0;
    return text_of(p);
}

static int wanted_sheet; /* the one the cell is on that cell_ready gets */
static void cell_ready(Cell *c);
static V cell_value(int sheet, int row, int col) {
    Cell *c = sheet < book->count ? cell_at(&book->sheets[sheet], row, col) : NULL;
    if (!c) return (V){0};
    if (c->f && c->state != 2 /* DONE */) wanted_sheet = sheet, cell_ready(c);
    return (V){.kind = (unsigned char)c->v.kind, .error = (unsigned char)c->v.error, .n = c->v.n, .s = c->v.text};
}

static void size_of(const V *v, int *rows, int *cols) {
    *rows = *cols = 1;
    if (v->kind == IS_AREA) *rows = v->r1 - v->r0 + 1, *cols = v->c1 - v->c0 + 1;
    if (v->kind == IS_ARRAY) *rows = v->rows, *cols = v->cols;
}
/* Only as far as there is something. */
static void size_used(const V *v, int *rows, int *cols) {
    size_of(v, rows, cols);
    if (v->kind != IS_AREA) return;
    const Sheet *s = &book->sheets[v->sheet];
    if (*rows > s->rows - v->r0) *rows = s->rows - v->r0;
    if (*cols > s->cols - v->c0) *cols = s->cols - v->c0;
    if (*rows < 1) *rows = 1;
    if (*cols < 1) *cols = 1;
}
static V at(const V *v, int row, int col) {
    if (v->kind == IS_AREA) return row > v->r1 - v->r0 || col > v->c1 - v->c0 ? wrong(ERR_NA) : cell_value(v->sheet, v->r0 + row, v->c0 + col);
    if (v->kind == IS_ARRAY) {
        if (v->rows == 1) row = 0;
        if (v->cols == 1) col = 0;
        return row < v->rows && col < v->cols ? v->items[row * v->cols + col] : wrong(ERR_NA);
    }
    return *v;
}
static int many(const V *v) { return v->kind == IS_ARRAY || (v->kind == IS_AREA && (v->r0 != v->r1 || v->c0 != v->c1)); }
/* One value: of an area the cell in the same row or column. */
static V single(V v) {
    if (v.kind == IS_ARRAY) return at(&v, 0, 0);
    if (v.kind != IS_AREA) return v;
    if (!many(&v)) return cell_value(v.sheet, v.r0, v.c0);
    if (v.c0 == v.c1 && own_row >= v.r0 && own_row <= v.r1) return cell_value(v.sheet, own_row, v.c0);
    if (v.r0 == v.r1 && own_col >= v.c0 && own_col <= v.c1) return cell_value(v.sheet, v.r0, own_col);
    return wrong(ERR_VALUE);
}

/* As a number; the error if it is none. */
static int number(V v, double *n) {
    const char *f;
    *n = 0;
    if (v.kind == IS_AREA || v.kind == IS_ARRAY) v = single(v);
    if (v.kind == IS_ERROR) return v.error;
    if (v.kind == IS_TEXT) return number_read(v.s, n, &f) ? 0 : ERR_VALUE;
    *n = v.n;
    return 0;
}
static const char *as_text(V v) {
    if (v.kind == IS_TEXT) return v.s;
    if (v.kind == IS_BOOL) return v.n ? "TRUE" : "FALSE";
    if (v.kind == IS_ERROR) return CELL_ERRORS[v.error];
    if (v.kind != IS_NUMBER) return "";
    char *p = room_for(40);
    if (p) number_general(v.n, 15, p);
    return p ? p : "";
}

/* As people compare: a = A; numbers a hair apart (0.1 + 0.2 and 0.3) are the same. */
int letters_order(const char *a, const char *b) {
    for (;;) {
        unsigned x = (unsigned char)*a, y = (unsigned char)*b;
        if (!x || !y) return (x != 0) - (y != 0);
        if ((x | y) < 0x80) a++, b++;
        else a += utf8_get(a, (i64)strlen(a), &x), b += utf8_get(b, (i64)strlen(b), &y);
        x = x < 0x80 ? (x >= 'A' && x <= 'Z' ? x + 32 : x) : utf8_lower(x), y = y < 0x80 ? (y >= 'A' && y <= 'Z' ? y + 32 : y) : utf8_lower(y);
        if (x != y) return x < y ? -1 : 1;
    }
}
static int near(double a, double b) { return a == b || fabs(a - b) <= fabs(a) * 3.5e-15; }
static int order(V a, V b) {
    if (a.kind == IS_EMPTY) a = b.kind == IS_TEXT ? text_of("") : (V){.kind = b.kind == IS_BOOL ? IS_BOOL : IS_NUMBER};
    if (b.kind == IS_EMPTY) b = a.kind == IS_TEXT ? text_of("") : (V){.kind = a.kind == IS_BOOL ? IS_BOOL : IS_NUMBER};
    if (a.kind != b.kind) return a.kind < b.kind ? -1 : 1;
    if (a.kind == IS_TEXT) return letters_order(a.s, b.s);
    return near(a.n, b.n) ? 0 : a.n < b.n ? -1 : 1;
}

static V operate(int op, V a, V b) {
    double x, y;
    int e;
    if (a.kind == IS_ERROR) return a;
    if (b.kind == IS_ERROR) return b;
    if (op >= OP_EQ) {
        int o = order(a, b);
        return yes(op == OP_EQ ? !o : op == OP_NE ? o : op == OP_LT ? o < 0 : op == OP_GT ? o > 0 : op == OP_LE ? o <= 0 : o >= 0);
    }
    if (op == OP_JOIN) {
        const char *s = as_text(a), *t = as_text(b);
        size_t n = strlen(s), m = strlen(t);
        char *p = n + m > 32767 ? NULL : room_for(n + m);
        if (!p) return wrong(ERR_VALUE);
        memcpy(p, s, n), memcpy(p + n, t, m + 1);
        return text_of(p);
    }
    if ((e = number(a, &x)) || (e = number(b, &y))) return wrong(e);
    if (op == OP_ADD || op == OP_SUB) {
        double r = op == OP_ADD ? x + y : x - y;
        return num(fabs(r) <= fabs(x) * 3.5e-15 && r != x ? 0 : r); /* (1.1 - 1 - 0.1 is 0) */
    }
    if (op == OP_MUL) return num(x * y);
    if (op == OP_DIV) return y == 0 ? wrong(ERR_DIV0) : num(x / y);
    if (x == 0 && y == 0) return wrong(ERR_NUM);
    if (x == 0 && y < 0) return wrong(ERR_DIV0);
    return num(pow(x, y));
}

static V array_new(int rows, int cols) {
    if ((i64)rows * cols > 4000000) return wrong(ERR_NUM);
    V v = {.kind = IS_ARRAY};
    v.items = take(sizeof(V) * (size_t)rows * (size_t)cols), v.rows = rows, v.cols = cols;
    return v.items ? v : wrong(ERR_NUM);
}
static V call(int fn, V *arg, int count);
/* Do it for each element: op >= 0 with two values, or a function. */
static V each(int op, int fn, V *arg, int count) {
    int rows = 1, cols = 1;
    for (int i = 0; i < count; i++) {
        int r, c;
        size_used(&arg[i], &r, &c);
        if (r > rows) rows = r;
        if (c > cols) cols = c;
    }
    V out = array_new(rows, cols);
    if (out.kind == IS_ERROR) return out;
    V *one = take(sizeof(V) * (size_t)count);
    for (int r = 0; r < rows && !later && !no_memory; r++)
        for (int c = 0; c < cols; c++) {
            for (int i = 0; i < count; i++) {
                int full_r, full_c;
                size_of(&arg[i], &full_r, &full_c);
                one[i] = at(&arg[i], full_r == 1 ? 0 : r, full_c == 1 ? 0 : c);
            }
            out.items[r * cols + c] = op >= 0 ? operate(op, one[0], one[1]) : call(fn, one, count);
        }
    if (later || no_memory) return wrong(ERR_NUM);
    return out;
}

static V work(const Formula *f, int n);
static V lazy(const Formula *f, const Node *x);

static V simple(const Formula *f, int n) { /* everything but operators */
    const Node *x = &f->n[n];
    V v, *arg;
    double d;
    int e;
    switch (x->kind) {
    case N_NUMBER: return (V){.kind = IS_NUMBER, .n = x->n};
    case N_TEXT: return text_of(f->text + x->text);
    case N_BOOL: return yes(x->n != 0);
    case N_ERROR: return wrong(x->a);
    case N_REF:
        v = (V){.kind = IS_AREA};
        v.sheet = x->sheet, v.r0 = x->r0, v.c0 = x->c0, v.r1 = x->r1, v.c1 = x->c1;
        return v;
    case N_PLUS: return work(f, x->a);
    case N_MINUS:
    case N_PERCENT:
        v = work(f, x->a);
        if (arrays && many(&v)) {
            V two[2] = {v, num(x->kind == N_MINUS ? -1 : 100)};
            return each(x->kind == N_MINUS ? OP_MUL : OP_DIV, 0, two, 2);
        }
        if ((e = number(v, &d))) return wrong(e);
        return num(x->kind == N_MINUS ? -d : d / 100);
    case N_ARRAY:
        v = array_new(x->b, x->up);
        if (v.kind == IS_ARRAY) for (int i = x->a, k = 0; i >= 0; i = f->n[i].next) v.items[k++] = simple(f, i);
        return v;
    case N_FN: {
        int flags = FN[x->fn].flags, was = arrays, some = 0, k = 0;
        if (flags & LAZY) return lazy(f, x);
        arg = take(sizeof(V) * (size_t)(x->b + 1));
        if (!arg) return wrong(ERR_NUM);
        if (flags & AREA) arrays = 1;
        for (int i = x->a; i >= 0; i = f->n[i].next, k++) {
            arg[k] = work(f, i);
            if (!(flags & AREA)) {
                if (arrays && many(&arg[k])) some = 1;
                else arg[k] = single(arg[k]);
            }
        }
        arrays = was;
        if (later) return wrong(ERR_NUM);
        return some ? each(-1, x->fn, arg, x->b) : call(x->fn, arg, x->b);
    }
    default: return (V){0};
    }
}

static V work(const Formula *f, int n) {
    if (later) return wrong(ERR_NUM);
    if (f->n[n].kind != N_OP) {
        depth++;
        V v = simple(f, n);
        depth--;
        return v;
    }
    /* a + b + c + ...: down to the first, and up again */
    int low = n;
    while (f->n[low].kind == N_OP) low = f->n[low].a;
    depth++;
    V a = simple(f, low);
    for (int o = f->n[low].up;; o = f->n[o].up) {
        V two[2] = {a, work(f, f->n[o].b)};
        if (arrays && (many(&two[0]) || many(&two[1]))) a = each(f->n[o].op, 0, two, 2);
        else {
            V left = single(two[0]);
            a = operate(f->n[o].op, left, single(two[1]));
        }
        if (o == n) break;
    }
    depth--;
    return a;
}

/* ---------------------------------------------------------------- functions that look at only some of their arguments */

static int holds(V v, int *on) { /* the error, or 0 */
    v = single(v);
    if (v.kind == IS_TEXT) {
        if (!letters_order(v.s, "true") || !letters_order(v.s, "false")) { *on = (v.s[0] | 32) == 't'; return 0; }
        return ERR_VALUE;
    }
    if (v.kind == IS_ERROR) return v.error;
    *on = v.n != 0;
    return 0;
}

static V lazy(const Formula *f, const Node *x) {
    int arg = x->a, on = 0, e;
#define NEXT(i) f->n[i].next
    V v = work(f, arg);
    if (later) return v;
    switch (x->fn) {
    case FN_IF: {
        int then = NEXT(arg), other = then >= 0 ? NEXT(then) : -1;
        if (arrays && many(&v)) {
            V three[3] = {v, then >= 0 ? work(f, then) : yes(1), other >= 0 ? work(f, other) : yes(0)};
            return each(-1, FN_IF, three, 3);
        }
        if ((e = holds(v, &on))) return wrong(e);
        if (on) v = then < 0 ? yes(1) : work(f, then);
        else v = other < 0 ? yes(0) : work(f, other);
        return v.kind == IS_EMPTY ? num(0) : v;
    }
    case FN_IFS:
        for (; arg >= 0; arg = NEXT(arg), v = arg >= 0 ? work(f, arg) : v) {
            if ((e = holds(v, &on))) return wrong(e);
            if ((arg = NEXT(arg)) < 0) return wrong(ERR_NA);
            if (on) return work(f, arg);
        }
        return wrong(ERR_NA);
    case FN_SWITCH:
        v = single(v);
        if (v.kind == IS_ERROR) return v;
        for (arg = NEXT(arg); arg >= 0; arg = NEXT(arg)) {
            int result = NEXT(arg);
            if (result < 0) return work(f, arg);
            V c = single(work(f, arg));
            if (c.kind != IS_ERROR && !order(v, c)) return work(f, result);
            arg = result;
        }
        return wrong(ERR_NA);
    case FN_CHOOSE: {
        double k;
        if ((e = number(v, &k))) return wrong(e);
        for (int i = (int)k; i > 0 && arg >= 0; i--) arg = NEXT(arg);
        return k < 1 || arg < 0 ? wrong(ERR_VALUE) : work(f, arg);
    }
    default: /* IFERROR, IFNA */
        if (arrays && many(&v)) {
            V two[2] = {v, work(f, NEXT(arg))};
            return each(-1, x->fn, two, 2);
        }
        if (!many(&v)) v = single(v);
        if (later || v.kind != IS_ERROR || (x->fn == FN_IFNA && v.error != ERR_NA)) return v;
        return work(f, NEXT(arg));
    }
}

/* ---------------------------------------------------------------- helpers of the functions */

/* Every value of the arguments, one after the other. */
typedef struct { const V *arg; int count, i, r, c, rows, cols, inside; } Walk;
static int walk(Walk *w, V *out) {
    while (!later) {
        if (w->i >= w->count) return 0;
        const V *a = &w->arg[w->i];
        if (!w->rows) size_used(a, &w->rows, &w->cols), w->r = w->c = 0;
        if (w->r >= w->rows) { w->rows = 0, w->i++; continue; }
        w->inside = a->kind == IS_AREA || a->kind == IS_ARRAY;
        *out = at(a, w->r, w->c);
        if (++w->c >= w->cols) w->c = 0, w->r++;
        return 1;
    }
    return 0;
}

/* The numbers among the arguments: texts and conditions in cells do not count. */
static double *numbers_of(const V *arg, int count, int *n, int *error) {
    Walk w = {.arg = arg, .count = count};
    V v;
    int room = 0;
    *n = 0, *error = 0;
    for (int i = 0; i < count; i++) { int r, c; size_used(&arg[i], &r, &c), room += r * c; }
    double *out = take(sizeof(double) * (size_t)(room + 1));
    if (!out) { *error = ERR_NUM; return NULL; }
    while (walk(&w, &v)) {
        if (v.kind == IS_ERROR) { *error = v.error; return out; }
        if (v.kind == IS_NUMBER) out[(*n)++] = v.n;
        else if (!w.inside && v.kind != IS_EMPTY) {
            if ((*error = number(v, &out[*n]))) return out;
            (*n)++;
        }
    }
    return out;
}
static void sort_numbers(double *d, int n) { /* (heap: no worst case) */
    for (int start = n / 2 - 1, end = n; end > 1;) {
        if (start >= 0) start--;
        else { double x = d[0]; d[0] = d[--end], d[end] = x; }
        for (int i = start + 1;;) {
            int k = i * 2 + 1;
            if (k >= end) break;
            if (k + 1 < end && d[k + 1] > d[k]) k++;
            if (d[i] >= d[k]) break;
            double x = d[i];
            d[i] = d[k], d[k] = x, i = k;
        }
    }
}
/* Added so that small ones are not lost beside large ones. */
static double sum_of(const double *d, int n) {
    double s = 0, lost = 0;
    for (int i = 0; i < n; i++) {
        double t = s + d[i];
        lost += fabs(s) >= fabs(d[i]) ? s - t + d[i] : d[i] - t + s;
        s = t;
    }
    return s + (lost == lost ? lost : 0);
}

/* a* and b? and ~* (a = A). `begin`: it need only begin so. */
static int like(const char *p, const char *s, int begin) {
    const char *star = NULL, *back = NULL;
    for (;;) {
        unsigned x = 0, y = 0;
        if (*p == '*') { star = ++p, back = s; continue; }
        if (!*p && begin) return 1;
        int any = *p == '?', i = 0, k = *s ? utf8_get(s, (i64)strlen(s), &y) : 0;
        if (*p == '~' && (p[1] == '*' || p[1] == '?' || p[1] == '~')) p++, i = 1;
        int m = *p ? utf8_get(p, (i64)strlen(p), &x) : 0;
        if (!m && !k) return 1;
        if (m && k && (any || utf8_lower(x) == utf8_lower(y))) { p += m, s += k; continue; }
        if (i) p--;
        if (!star || !*back) return 0;
        unsigned z;
        back += utf8_get(back, (i64)strlen(back), &z);
        p = star, s = back;
    }
}

/* A condition such as ">5", "<>x", "a*", 7. */
typedef struct { int op, wild; V v; } Condition;
static Condition condition_of(V v) {
    Condition c = {OP_EQ, 0, single(v)};
    if (c.v.kind == IS_EMPTY) c.v = num(0);
    if (c.v.kind != IS_TEXT) return c;
    const char *s = c.v.s, *f;
    double n;
    if (s[0] == '<') c.op = s[1] == '>' ? OP_NE : s[1] == '=' ? OP_LE : OP_LT;
    else if (s[0] == '>') c.op = s[1] == '=' ? OP_GE : OP_GT;
    s += c.op == OP_EQ ? s[0] == '=' : c.op == OP_LT || c.op == OP_GT ? 1 : 2;
    if (!*s) c.v = (V){0};
    else if (number_read(s, &n, &f)) c.v = num(n);
    else if (!letters_order(s, "true") || !letters_order(s, "false")) c.v = yes((s[0] | 32) == 't');
    else c.v = text_of(s), c.wild = (c.op == OP_EQ || c.op == OP_NE) && (strchr(s, '*') || strchr(s, '?') || strchr(s, '~'));
    return c;
}
static int fulfils(const Condition *c, V v) {
    if (c->v.kind == IS_EMPTY) { /* "=": empty, "<>": not empty */
        int empty = v.kind == IS_EMPTY;
        return c->op == OP_EQ ? empty || (v.kind == IS_TEXT && !v.s[0]) : c->op == OP_NE && !empty;
    }
    if (c->v.kind == IS_ERROR) return v.kind == IS_ERROR && v.error == c->v.error;
    double n;
    const char *f;
    if (v.kind == IS_TEXT && c->v.kind == IS_NUMBER && c->op == OP_EQ && number_read(v.s, &n, &f)) v = num(n);
    if (v.kind != c->v.kind) return c->op == OP_NE;
    if (c->wild) return like(c->v.s, v.s, 0) == (c->op == OP_EQ);
    return operate(c->op, v, c->v).n != 0;
}

/* SUMIFS and the like: the values where all conditions hold. which: SUM, COUNT, AVERAGE, MIN, MAX */
static V where(int which, const V *of, const V *pairs, int count) {
    int rows = 1, cols = 1, n = 0;
    double sum = 0, lost = 0, least = 0, most = 0;
    Condition *c = take(sizeof(*c) * (size_t)(count / 2 + 1));
    int full_r, full_c;
    size_of(&pairs[0], &full_r, &full_c);
    for (int i = 0; i + 1 < count; i += 2) {
        int r, k;
        if (pairs[i].kind != IS_AREA && pairs[i].kind != IS_ARRAY) return pairs[i].kind == IS_ERROR ? pairs[i] : wrong(ERR_VALUE);
        size_of(&pairs[i], &r, &k);
        if (r != full_r || k != full_c) return wrong(ERR_VALUE);
        size_used(&pairs[i], &r, &k);
        if (r > rows) rows = r;
        if (k > cols) cols = k;
        c[i / 2] = condition_of(pairs[i + 1]);
        /* (an empty cell can fulfil it: then the sum's area counts, too) */
        if (of) { size_used(of, &r, &k); if (r > rows && r <= full_r) rows = r; if (k > cols && k <= full_c) cols = k; }
    }
    V whole;
    if (of && of->kind == IS_AREA) { /* (it begins there and is as large as the others) */
        whole = *of, whole.r1 = whole.r0 + full_r - 1, whole.c1 = whole.c0 + full_c - 1, of = &whole;
    }
    for (int r = 0; r < rows && !later; r++)
        for (int k = 0; k < cols; k++) {
            int ok = 1;
            for (int i = 0; ok && i + 1 < count; i += 2) ok = fulfils(&c[i / 2], at(&pairs[i], r, k));
            if (!ok) continue;
            if (which == FN_COUNT) { n++; continue; }
            V v = at(of, r, k);
            if (v.kind == IS_ERROR) return v;
            if (v.kind != IS_NUMBER) continue;
            double t = sum + v.n;
            lost += fabs(sum) >= fabs(v.n) ? sum - t + v.n : v.n - t + sum;
            sum = t;
            if (!n || v.n < least) least = v.n;
            if (!n || v.n > most) most = v.n;
            n++;
        }
    if (which == FN_COUNT) {
        /* What lies beyond what is used is empty, and may count. */
        double beyond = (double)full_r * full_c - (double)rows * cols;
        int ok = 1;
        for (int i = 0; ok && i + 1 < count; i += 2) ok = fulfils(&c[i / 2], (V){0});
        return num(n + (ok ? beyond : 0));
    }
    if (which == FN_AVERAGE) return n ? num((sum + lost) / n) : wrong(ERR_DIV0);
    return num(which == FN_SUM ? sum + lost : which == FN_MIN ? least : most);
}

/* Where a value is in a row or column. how: 0 exactly (with * and ?), 1 the
   last that is not larger, -1 the last that is not smaller; 2 and -2: exactly,
   or the nearest smaller (-2) or larger (2) one, in any order. -1: nowhere. */
static int find_in(V what, const V *area, int how, int across) {
    int rows, cols, best = -1;
    V near_one = {0};
    size_used(area, &rows, &cols);
    int n = across ? cols : rows, wild = !how && what.kind == IS_TEXT && (strchr(what.s, '*') || strchr(what.s, '?') || strchr(what.s, '~'));
    if (what.kind == IS_EMPTY) what = num(0);
    if (how == 1) { /* sorted: halving */
        int low = 0, high = n;
        while (low < high && !later) {
            int mid = (low + high) / 2, k = mid;
            V v = {0};
            for (; k < high; k++) { v = across ? at(area, 0, k) : at(area, k, 0); if (v.kind == what.kind) break; }
            if (k == high) { high = mid; continue; }
            if (order(v, what) <= 0) best = k, low = k + 1;
            else high = mid;
        }
        return best;
    }
    for (int i = 0; i < n && !later; i++) {
        V v = across ? at(area, 0, i) : at(area, i, 0);
        if (v.kind != what.kind) continue;
        if (wild) { if (like(what.s, v.s, 0)) return i; continue; }
        if (v.kind == IS_NUMBER && !how) { if (near(v.n, what.n)) return i; continue; }
        int o = order(v, what);
        if (!o && how != -1) return i;
        if (how == -1) { if (o < 0) break; best = i; }
        if ((how == -2 && o < 0 && (best < 0 || order(v, near_one) > 0)) || (how == 2 && o > 0 && (best < 0 || order(v, near_one) < 0))) best = i, near_one = v;
    }
    return best;
}

static int letters(const char *s) {
    int n = 0;
    for (; *s; s++) n += (*s & 0xC0) != 0x80;
    return n;
}
static const char *letter(const char *s, int n) { /* the n-th, from 0 */
    while (*s && n > 0) { s++; if ((*s & 0xC0) != 0x80) n--; }
    return s;
}

static double rounded(double x, int digits, int how) { /* how: 0 nearest, 1 away from 0, -1 towards 0 */
    if (x == 0 || digits > 20) return x;
    char d[24], t[64];
    double p = pow(10, fabs((double)digits)), y = digits >= 0 ? fabs(x) * p : fabs(x) / p;
    if (y >= 1e15) return x;
    double whole = floor(y);
    if (near(y, whole + 1)) whole += 1; /* (0.29 * 100 is 28.999999999999996) */
    else if (how == 0 ? y - whole >= 0.5 - y * 3.5e-15 : how > 0 && !near(y, whole)) whole += 1;
    /* the double nearest to that decimal number */
    int n = 0;
    snprintf(t, sizeof(t), "%lld", (long long)whole);
    while (t[n] && n < 20) d[n] = t[n], n++;
    double r = number_from_digits(d, n, -digits);
    return x < 0 ? -r : r;
}

static double grown(double rate, double periods) { return pow(1 + rate, periods); }
/* start * g + payment * (1 + rate * early) * (g - 1) / rate + end = 0 */
static double balance(double rate, double n, double pay, double start, double end, int early) {
    if (rate == 0) return start + pay * n + end;
    double g = grown(rate, n);
    return start * g + pay * (1 + rate * early) * (g - 1) / rate + end;
}
static double payment(double rate, double n, double start, double end, int early) {
    if (rate == 0) return -(start + end) / n;
    double g = grown(rate, n);
    return -(start * g + end) * rate / ((g - 1) * (1 + rate * early));
}

static double now_serial(void) { return 25569 + (double)local_time() / 86400 - (book->from_1904 ? 1462 : 0); }
static V date_of(double serial) { return num(serial - (book->from_1904 ? 1462 : 0)); }
static int free_day(double day, const double *holidays, int count) {
    int w;
    serial_date(day, NULL, NULL, NULL, &w);
    if (w == 0 || w == 6) return 1;
    for (int i = 0; i < count; i++) if (floor(holidays[i]) == day) return 1;
    return 0;
}

static double any_number(void) {
    u64 r;
    getrandom(&r, sizeof(r));
    return (double)(r >> 11) / 9007199254740992.0;
}

static V joined(const V *arg, int count, const char *between, int leave_out) {
    size_t len = 0, gap = strlen(between), room = 256;
    char *out = room_for(room);
    int any = 0;
    Walk w = {.arg = arg, .count = count};
    V v;
    while (walk(&w, &v)) {
        if (v.kind == IS_ERROR) return v;
        const char *s = as_text(v);
        size_t n = strlen(s);
        if (leave_out && !n) continue;
        if (len + n + gap > 32767) return wrong(ERR_VALUE);
        if (len + n + gap + 1 > room) {
            char *more = room_for(room = (len + n + gap) * 2 + 1);
            if (!more || !out) return wrong(ERR_VALUE);
            memcpy(more, out, len), out = more;
        }
        if (any && gap) memcpy(out + len, between, gap), len += gap;
        memcpy(out + len, s, n), len += n, any = 1;
    }
    out[len] = 0;
    return text_of(out);
}

static V to_base(double x, int base, double digits) {
    static const char D[] = "0123456789ABCDEF";
    int bits = base == 2 ? 10 : base == 8 ? 30 : 40, n = 0;
    double limit = (double)(1ull << (bits - 1));
    char t[48];
    x = trunc(x);
    if (x < -limit || x >= limit) return wrong(ERR_NUM);
    u64 v = x < 0 ? (u64)((i64)x + (i64)(1ull << bits)) : (u64)x;
    do t[47 - n++] = D[v % (u64)base];
    while (v /= (u64)base);
    if (digits > 10 || (digits > 0 && n > digits && x >= 0)) return wrong(ERR_NUM);
    while (n < digits && x >= 0) t[47 - n++] = '0';
    return copied(t + 48 - n, (size_t)n);
}
static V from_base(const char *s, int base) {
    double v = 0;
    int n = 0;
    for (; *s; s++, n++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : (*s | 32) >= 'a' && (*s | 32) <= 'f' ? (*s | 32) - 'a' + 10 : 99;
        if (d >= base) return wrong(ERR_NUM);
        v = v * base + d;
    }
    if (n > 10) return wrong(ERR_NUM);
    double all = pow(base, 10);
    return num(v >= all / 2 ? v - all : v);
}

/* ---------------------------------------------------------------- the functions */

static V aggregate(int fn, const V *arg, int count) {
    int n, e;
    double *d, x = 0, mean;
    if (fn == FN_COUNT || fn == FN_COUNTA) {
        Walk w = {.arg = arg, .count = count};
        V v;
        for (n = 0; walk(&w, &v);) {
            const char *f;
            if (fn == FN_COUNTA) n += v.kind != IS_EMPTY;
            else n += v.kind == IS_NUMBER || (!w.inside && (v.kind == IS_BOOL || (v.kind == IS_TEXT && number_read(v.s, &x, &f))));
        }
        return num(n);
    }
    d = numbers_of(arg, count, &n, &e);
    if (e) return wrong(e);
    switch (fn) {
    case FN_SUM: return num(sum_of(d, n));
    case FN_AVERAGE: return n ? num(sum_of(d, n) / n) : wrong(ERR_DIV0);
    case FN_MIN:
    case FN_MAX:
        for (int i = 0; i < n; i++) if (!i || (fn == FN_MIN ? d[i] < x : d[i] > x)) x = d[i];
        return num(x);
    case FN_PRODUCT:
        for (x = n > 0; n > 0;) x *= d[--n];
        return num(x);
    case FN_SUMSQ:
        for (int i = 0; i < n; i++) d[i] *= d[i];
        return num(sum_of(d, n));
    case FN_MEDIAN:
        if (!n) return wrong(ERR_NUM);
        sort_numbers(d, n);
        return num(n & 1 ? d[n / 2] : (d[n / 2 - 1] + d[n / 2]) / 2);
    case FN_GEOMEAN:
        for (int i = 0; i < n; i++) { if (d[i] <= 0) return wrong(ERR_NUM); d[i] = log(d[i]); }
        return n ? num(exp(sum_of(d, n) / n)) : wrong(ERR_NUM);
    case FN_MODE:
    case FN_MODESNGL: {
        double *s = take(sizeof(double) * (size_t)(n + 1));
        if (!s) return wrong(ERR_NUM);
        memcpy(s, d, sizeof(double) * (size_t)n);
        sort_numbers(s, n);
        int best = 1;
        for (int i = 0, k; i < n; i = k) { for (k = i; k < n && s[k] == s[i];) k++; if (k - i > best) best = k - i; }
        if (best < 2) return wrong(ERR_NA);
        for (int i = 0; i < n; i++) { /* the first of them, as they stand */
            int low = 0, high = n;
            while (low < high) { int m = (low + high) / 2; if (s[m] < d[i]) low = m + 1; else high = m; }
            if (low + best <= n && s[low + best - 1] == d[i]) return num(d[i]);
        }
        return wrong(ERR_NA);
    }
    default: { /* the variances */
        int all = fn == FN_STDEVP || fn == FN_STDEVDP || fn == FN_VARP || fn == FN_VARDP, root = fn == FN_STDEV || fn == FN_STDEVS || fn == FN_STDEVP || fn == FN_STDEVDP;
        if (n < 2 - all) return wrong(ERR_DIV0);
        mean = sum_of(d, n) / n;
        for (int i = 0; i < n; i++) d[i] = (d[i] - mean) * (d[i] - mean);
        x = sum_of(d, n) / (n - !all);
        return num(root ? sqrt(x) : x);
    }
    }
}

static V line_through(int fn, const V *ys, const V *xs, double at_x) {
    int r, c, r2, c2, n = 0;
    double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
    size_of(ys, &r, &c), size_of(xs, &r2, &c2);
    if (r * (i64)c != r2 * (i64)c2) return wrong(ERR_NA);
    size_used(ys, &r2, &c2);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < r2; i++)
            for (int k = 0; k < c2; k++) {
                V y = at(ys, i, k), x = at(xs, i, k);
                if (y.kind == IS_ERROR) return y;
                if (x.kind == IS_ERROR) return x;
                if (y.kind != IS_NUMBER || x.kind != IS_NUMBER) continue;
                if (!pass) sx += x.n, sy += y.n, n++;
                else xx += (x.n - sx / n) * (x.n - sx / n), yy += (y.n - sy / n) * (y.n - sy / n), xy += (x.n - sx / n) * (y.n - sy / n);
            }
    if (n < 1 || xx == 0 || (fn == FN_CORREL && yy == 0)) return wrong(ERR_DIV0);
    if (fn == FN_CORREL) return num(xy / sqrt(xx * yy));
    if (fn == FN_SLOPE) return num(xy / xx);
    return num(sy / n + (at_x - sx / n) * xy / xx);
}

static V look_up(int fn, V *arg, int count) {
    V what = single(arg[0]), *area = &arg[1], got;
    double k = 0, near_ok = 1;
    int rows, cols, e, i, across;
    if (what.kind == IS_ERROR) return what;
    if (area->kind == IS_ERROR) return *area;
    size_of(area, &rows, &cols);
    switch (fn) {
    case FN_VLOOKUP:
    case FN_HLOOKUP:
        across = fn == FN_HLOOKUP;
        if ((e = number(arg[2], &k)) || (count > 3 && (e = number(arg[3], &near_ok)))) return wrong(e);
        if (count > 3 && single(arg[3]).kind == IS_EMPTY) near_ok = 0;
        if (k < 1) return wrong(ERR_VALUE);
        if (k > (across ? rows : cols)) return wrong(ERR_REF);
        i = find_in(what, area, near_ok != 0, across);
        if (i < 0) return wrong(ERR_NA);
        got = across ? at(area, (int)k - 1, i) : at(area, i, (int)k - 1);
        return got.kind == IS_EMPTY ? num(0) : got;
    case FN_LOOKUP:
        across = cols > rows;
        i = find_in(what, area, 1, across);
        if (i < 0) return wrong(ERR_NA);
        if (count < 3) return across ? at(area, rows - 1, i) : at(area, i, cols - 1);
        size_of(&arg[2], &rows, &cols);
        return cols > rows ? at(&arg[2], 0, i) : at(&arg[2], i, 0);
    case FN_MATCH:
    case FN_XMATCH:
        k = fn == FN_MATCH;
        if (count > 2 && (e = number(arg[2], &k))) return wrong(e);
        if (rows > 1 && cols > 1) return wrong(ERR_NA);
        if (fn == FN_XMATCH) k = k == 2 ? 0 : k * 2;
        i = find_in(what, area, k > 1 ? 2 : k < -1 ? -2 : (int)k, cols > rows);
        return i < 0 ? wrong(ERR_NA) : num(i + 1);
    default: /* XLOOKUP */
        if (count > 4 && arg[4].kind != IS_EMPTY && (e = number(arg[4], &k))) return wrong(e);
        across = cols > rows;
        i = find_in(what, area, k == 1 ? 2 : k == -1 ? -2 : 0, across);
        if (i < 0) return count > 3 && arg[3].kind != IS_EMPTY ? arg[3] : wrong(ERR_NA);
        got = arg[2];
        if (got.kind != IS_AREA) return across ? at(&got, 0, i) : at(&got, i, 0);
        if (across) got.c0 += i, got.c1 = got.c0;
        else got.r0 += i, got.r1 = got.r0;
        return got;
    }
}

static V call_area(int fn, V *arg, int count) {
    int rows, cols, e, n;
    double x = 0, y = 0, *d;
    V v;
    switch (fn) {
    case FN_COUNTBLANK: {
        if (arg[0].kind != IS_AREA) return wrong(ERR_VALUE);
        size_of(&arg[0], &rows, &cols);
        x = (double)rows * cols;
        Walk w = {.arg = arg, .count = 1};
        while (walk(&w, &v)) x -= v.kind != IS_EMPTY && !(v.kind == IS_TEXT && !v.s[0]);
        return num(x);
    }
    case FN_LARGE:
    case FN_SMALL:
    case FN_PERCENTILE:
    case FN_PERCENTILEINC:
    case FN_QUARTILE:
    case FN_QUARTILEINC:
        d = numbers_of(arg, 1, &n, &e);
        if (e || (e = number(arg[1], &x))) return wrong(e);
        if (!n) return wrong(ERR_NUM);
        sort_numbers(d, n);
        if (fn == FN_LARGE || fn == FN_SMALL) {
            x = ceil(x);
            return x < 1 || x > n ? wrong(ERR_NUM) : num(d[fn == FN_SMALL ? (int)x - 1 : n - (int)x]);
        }
        if (fn == FN_QUARTILE || fn == FN_QUARTILEINC) x = trunc(x) / 4;
        if (x < 0 || x > 1) return wrong(ERR_NUM);
        y = x * (n - 1), e = (int)y;
        return num(e + 1 < n ? d[e] + (y - e) * (d[e + 1] - d[e]) : d[n - 1]);
    case FN_RANK:
    case FN_RANKEQ: {
        int place = 1, there = 0;
        if ((e = number(arg[0], &x)) || (count > 2 && (e = number(arg[2], &y)))) return wrong(e);
        d = numbers_of(arg + 1, 1, &n, &e);
        if (e) return wrong(e);
        for (int i = 0; i < n; i++) place += y ? d[i] < x : d[i] > x, there |= d[i] == x;
        return there ? num(place) : wrong(ERR_NA);
    }
    case FN_CORREL:
    case FN_SLOPE: return line_through(fn, &arg[0], &arg[1], 0);
    case FN_INTERCEPT: return line_through(fn, &arg[0], &arg[1], 0);
    case FN_FORECAST: return (e = number(arg[0], &x)) ? wrong(e) : line_through(fn, &arg[1], &arg[2], x);
    case FN_SUMIF: return where(FN_SUM, count > 2 ? &arg[2] : &arg[0], arg, 2);
    case FN_AVERAGEIF: return where(FN_AVERAGE, count > 2 ? &arg[2] : &arg[0], arg, 2);
    case FN_COUNTIF:
    case FN_COUNTIFS: return count & 1 ? wrong(ERR_VALUE) : where(FN_COUNT, NULL, arg, count);
    case FN_SUMIFS:
    case FN_AVERAGEIFS:
    case FN_MINIFS:
    case FN_MAXIFS:
        if (!(count & 1)) return wrong(ERR_VALUE);
        return where(fn == FN_SUMIFS ? FN_SUM : fn == FN_AVERAGEIFS ? FN_AVERAGE : fn == FN_MINIFS ? FN_MIN : FN_MAX, arg, arg + 1, count - 1);
    case FN_SUMPRODUCT: {
        int r, c, used_r = 1, used_c = 1;
        size_of(&arg[0], &rows, &cols);
        for (int i = 0; i < count; i++) {
            size_of(&arg[i], &r, &c);
            if (r != rows || c != cols) { /* (areas may have been cut to what is used, others not) */
                if (arg[0].kind == IS_AREA && arg[i].kind == IS_AREA) return wrong(ERR_VALUE);
            }
            size_used(&arg[i], &r, &c);
            if (r > used_r) used_r = r;
            if (c > used_c) used_c = c;
        }
        for (int i = 0; i < used_r && !later; i++)
            for (int k = 0; k < used_c; k++) {
                double p = 1;
                for (int a = 0; a < count; a++) {
                    v = at(&arg[a], i, k);
                    if (v.kind == IS_ERROR && (i < rows && k < cols)) return v;
                    p *= v.kind == IS_NUMBER ? v.n : 0;
                }
                double t = x + p;
                y += fabs(x) >= fabs(p) ? x - t + p : p - t + x;
                x = t;
            }
        return num(x + y);
    }
    case FN_SUBTOTAL: {
        static const short WHICH[] = {FN_AVERAGE, FN_COUNT, FN_COUNTA, FN_MAX, FN_MIN, FN_PRODUCT, FN_STDEV, FN_STDEVP, FN_SUM, FN_VAR, FN_VARP};
        if ((e = number(arg[0], &x))) return wrong(e);
        if (x > 100) x -= 100;
        return x < 1 || x >= 12 ? wrong(ERR_VALUE) : aggregate(WHICH[(int)x - 1], arg + 1, count - 1);
    }
    case FN_AND:
    case FN_OR:
    case FN_XOR: {
        Walk w = {.arg = arg, .count = count};
        int any = 0, on = 0, all = 1, one = 0, odd = 0;
        while (walk(&w, &v)) {
            if (v.kind == IS_EMPTY || (w.inside && v.kind == IS_TEXT)) continue;
            if ((e = holds(v, &on))) return wrong(e);
            any = 1, all &= on, one |= on, odd ^= on;
        }
        return any ? yes(fn == FN_AND ? all : fn == FN_OR ? one : odd) : wrong(ERR_VALUE);
    }
    case FN_ISFORMULA: {
        const Cell *c = arg[0].kind == IS_AREA ? cell_at(&book->sheets[arg[0].sheet], arg[0].r0, arg[0].c0) : NULL;
        return yes(c && c->typed);
    }
    case FN_GCD:
    case FN_LCM:
        d = numbers_of(arg, count, &n, &e);
        if (e) return wrong(e);
        x = fn == FN_LCM;
        for (int i = 0; i < n; i++) {
            y = trunc(d[i]);
            if (y < 0 || y > 9e15) return wrong(ERR_NUM);
            double a = x, b = y;
            while (b) { double t = fmod(a, b); a = b, b = t; }
            x = fn == FN_GCD ? a : a ? x / a * y : 0;
        }
        return num(x);
    case FN_CONCATENATE:
    case FN_CONCAT: return joined(arg, count, "", 0);
    case FN_TEXTJOIN:
        v = single(arg[0]);
        if (v.kind == IS_ERROR) return v;
        if ((e = holds(arg[1], &n))) return wrong(e);
        return joined(arg + 2, count - 2, as_text(v), n);
    case FN_VLOOKUP: case FN_HLOOKUP: case FN_LOOKUP: case FN_XLOOKUP: case FN_MATCH: case FN_XMATCH: return look_up(fn, arg, count);
    case FN_INDEX:
        if (arg[0].kind == IS_ERROR) return arg[0];
        size_of(&arg[0], &rows, &cols);
        if ((e = number(arg[1], &x)) || (count > 2 && (e = number(arg[2], &y)))) return wrong(e);
        if (count < 3 && rows == 1) y = x, x = 1; /* (along a single row) */
        else if (count < 3) y = cols == 1 ? 1 : 0;
        x = trunc(x), y = trunc(y);
        if (x < 0 || y < 0) return wrong(ERR_VALUE);
        if (x > rows || y > cols) return wrong(ERR_REF);
        if (arg[0].kind != IS_AREA) return at(&arg[0], x ? (int)x - 1 : 0, y ? (int)y - 1 : 0);
        v = arg[0];
        if (x) v.r0 += (int)x - 1, v.r1 = v.r0;
        if (y) v.c0 += (int)y - 1, v.c1 = v.c0;
        return v;
    case FN_ROW: return count && arg[0].kind != IS_AREA ? wrong(ERR_VALUE) : num(count ? arg[0].r0 + 1 : own_row + 1);
    case FN_COLUMN: return count && arg[0].kind != IS_AREA ? wrong(ERR_VALUE) : num(count ? arg[0].c0 + 1 : own_col + 1);
    case FN_ROWS:
    case FN_COLUMNS:
        size_of(&arg[0], &rows, &cols);
        return arg[0].kind == IS_ERROR ? arg[0] : num(fn == FN_ROWS ? rows : cols);
    case FN_OFFSET: {
        double h, w;
        if (arg[0].kind != IS_AREA) return wrong(ERR_VALUE);
        size_of(&arg[0], &rows, &cols);
        h = rows, w = cols;
        if ((e = number(arg[1], &x)) || (e = number(arg[2], &y)) || (count > 3 && arg[3].kind != IS_EMPTY && (e = number(arg[3], &h))) || (count > 4 && arg[4].kind != IS_EMPTY && (e = number(arg[4], &w)))) return wrong(e);
        x += arg[0].r0, y += arg[0].c0;
        if (h < 1 || w < 1 || x < 0 || y < 0 || x + h > SHEET_ROWS || y + w > SHEET_COLS) return wrong(ERR_REF);
        v = arg[0], v.r0 = (int)x, v.c0 = (int)y, v.r1 = v.r0 + (int)h - 1, v.c1 = v.c0 + (int)w - 1;
        return v;
    }
    case FN_NETWORKDAYS:
    case FN_WORKDAY: {
        double *holidays = numbers_of(arg + 2, count - 2, &n, &e), base = book->from_1904 ? 1462 : 0;
        if (e || (e = number(arg[0], &x)) || (e = number(arg[1], &y))) return wrong(e);
        for (int i = 0; i < n; i++) holidays[i] += base;
        x = floor(x) + base;
        if (x < 0 || x > 2958465 || fabs(y) > 2958465) return wrong(ERR_NUM);
        if (fn == FN_WORKDAY) {
            for (double left = trunc(y), way = left < 0 ? -1 : 1; left != 0;) {
                x += way;
                if (x < 0 || x > 2958465) return wrong(ERR_NUM);
                if (!free_day(x, holidays, n)) left -= way;
            }
            return date_of(x);
        }
        y = floor(y) + base;
        double from = x < y ? x : y, to = x < y ? y : x, days = 0;
        for (; from <= to; from++) days += !free_day(from, holidays, n);
        return num(x <= y ? days : -days);
    }
    case FN_NPV:
        if ((e = number(arg[0], &x))) return wrong(e);
        d = numbers_of(arg + 1, count - 1, &n, &e);
        if (e) return wrong(e);
        for (int i = 0; i < n; i++) y += d[i] / grown(x, i + 1);
        return num(y);
    case FN_IRR: {
        d = numbers_of(arg, 1, &n, &e);
        if (e) return wrong(e);
        /* Where the value goes through 0: looked for from the usual rates outwards, then halved. */
        static const double TRY[] = {0, 0.05, 0.1, 0.2, 0.4, 0.8, 1.6, 5, 20, 100};
        static const double DOWN[] = {0, -0.05, -0.1, -0.2, -0.4, -0.6, -0.8, -0.9, -0.99, -0.9999};
        for (int way = 0; way < 2; way++) {
            const double *t = way ? DOWN : TRY;
            double before = 0;
            for (int i = 0; i < 10; i++) {
                double value = 0;
                for (int k = n - 1; k >= 0; k--) value = value / (1 + t[i]) + d[k];
                if (i && (value > 0) != (before > 0)) {
                    double low = t[i - 1], high = t[i];
                    for (int step = 0; step < 200; step++) {
                        double mid = (low + high) / 2, m = 0;
                        for (int k = n - 1; k >= 0; k--) m = m / (1 + mid) + d[k];
                        if ((m > 0) == (before > 0)) low = mid;
                        else high = mid;
                    }
                    return num((low + high) / 2);
                }
                before = value;
            }
        }
        return wrong(ERR_NUM);
    }
    default: return aggregate(fn, arg, count);
    }
}

static V call(int fn, V *arg, int count) {
    int e = 0;
    if (FN[fn].flags & AREA) return call_area(fn, arg, count);
    double x[6] = {0};
    V a = count ? arg[0] : (V){0};
    if (fn == FN_IF) { /* (for each element of an array) */
        int on = 0;
        if ((e = holds(a, &on))) return wrong(e);
        return on ? arg[1] : arg[2];
    }
    if (fn == FN_IFERROR || fn == FN_IFNA) return a.kind == IS_ERROR && (fn == FN_IFERROR || a.error == ERR_NA) ? arg[1] : a;
    if (!(FN[fn].flags & ERRORS)) for (int i = 0; i < count; i++) if (arg[i].kind == IS_ERROR) return arg[i];
#define X(i) if (count > (i) && (e = number(arg[i], &x[i]))) return wrong(e);
#define ALL for (int i_ = 0; i_ < count && i_ < 6; i_++) if ((e = number(arg[i_], &x[i_]))) return wrong(e);
    switch (fn) {
    case FN_NOT: { int on = 0; return (e = holds(a, &on)) ? wrong(e) : yes(!on); }
    case FN_TRUEF: return yes(1);
    case FN_FALSEF: return yes(0);
    case FN_NA: return wrong(ERR_NA);
    case FN_ISBLANK: return yes(a.kind == IS_EMPTY);
    case FN_ISNUMBER: return yes(a.kind == IS_NUMBER);
    case FN_ISTEXT: return yes(a.kind == IS_TEXT);
    case FN_ISNONTEXT: return yes(a.kind != IS_TEXT);
    case FN_ISLOGICAL: return yes(a.kind == IS_BOOL);
    case FN_ISERROR: return yes(a.kind == IS_ERROR);
    case FN_ISERR: return yes(a.kind == IS_ERROR && a.error != ERR_NA);
    case FN_ISNA: return yes(a.kind == IS_ERROR && a.error == ERR_NA);
    case FN_TYPE: return num(a.kind == IS_TEXT ? 2 : a.kind == IS_BOOL ? 4 : a.kind == IS_ERROR ? 16 : 1);
    case FN_N: return num(a.kind == IS_TEXT ? 0 : a.n);
    case FN_T: return a.kind == IS_TEXT ? a : text_of("");
    case FN_PI: return num(M_PI);
    case FN_RAND: return num(any_number());
    case FN_TODAY: return num(floor(now_serial()));
    case FN_NOW: return num(now_serial());

    /* texts */
    case FN_LEN: return num(letters(as_text(a)));
    case FN_LEFT:
    case FN_RIGHT: {
        const char *s = as_text(a);
        x[1] = 1;
        X(1)
        if (x[1] < 0) return wrong(ERR_VALUE);
        int all = letters(s), n = x[1] > all ? all : (int)x[1];
        if (fn == FN_RIGHT) return text_of(letter(s, all - n));
        return copied(s, (size_t)(letter(s, n) - s));
    }
    case FN_MID: {
        const char *s = as_text(a);
        X(1) X(2)
        if (x[1] < 1 || x[2] < 0) return wrong(ERR_VALUE);
        s = letter(s, x[1] > 40000 ? 40000 : (int)x[1] - 1);
        return copied(s, (size_t)(letter(s, x[2] > 40000 ? 40000 : (int)x[2]) - s));
    }
    case FN_UPPER:
    case FN_LOWER:
    case FN_PROPER: {
        const char *s = as_text(a);
        i64 len = (i64)strlen(s);
        char *out = room_for((size_t)len * 2 + 8);
        int inside = 0, k = 0;
        if (!out) return wrong(ERR_VALUE);
        for (i64 i = 0; i < len;) {
            unsigned c;
            i += utf8_get(s + i, len - i, &c);
            int is = utf8_letter(c) && !(c >= '0' && c <= '9');
            k += utf8_put(out + k, fn == FN_UPPER || (fn == FN_PROPER && !inside) ? utf8_upper(c) : utf8_lower(c));
            inside = is;
        }
        out[k] = 0;
        return text_of(out);
    }
    case FN_TRIM:
    case FN_CLEAN: {
        const char *s = as_text(a);
        char *out = room_for(strlen(s));
        size_t k = 0;
        if (!out) return wrong(ERR_VALUE);
        for (; *s; s++) {
            if (fn == FN_CLEAN ? (unsigned char)*s < 32 : *s == ' ' && (!k || out[k - 1] == ' ')) continue;
            out[k++] = *s;
        }
        if (fn == FN_TRIM && k && out[k - 1] == ' ') k--;
        out[k] = 0;
        return text_of(out);
    }
    case FN_FIND:
    case FN_SEARCH: {
        const char *what = as_text(a), *s = as_text(arg[1]);
        x[2] = 1;
        X(2)
        int all = letters(s);
        if (x[2] < 1 || x[2] > all + 1) return wrong(ERR_VALUE);
        int from = (int)x[2] - 1;
        const char *p = letter(s, from);
        size_t len = strlen(what);
        for (;; from++) {
            if (fn == FN_FIND ? !strncmp(p, what, len) : like(what, p, 1)) return num(from + 1);
            if (!*p) return wrong(ERR_VALUE);
            p = letter(p, 1);
        }
    }
    case FN_SUBSTITUTE: {
        const char *s = as_text(a), *old = as_text(arg[1]), *now = as_text(arg[2]);
        X(3)
        if (count > 3 && x[3] < 1) return wrong(ERR_VALUE);
        size_t n = strlen(old), m = strlen(now), times = 0, len = strlen(s);
        if (!n) return a;
        for (const char *p = s; *p;) if (!strncmp(p, old, n)) times++, p += n; else p++;
        if (len + times * m > 1000000) return wrong(ERR_VALUE);
        char *out = room_for(len + times * m), *to = out;
        if (!out) return wrong(ERR_VALUE);
        times = 0;
        while (*s) {
            if (!strncmp(s, old, n) && (++times, count < 4 || times == (size_t)x[3])) memcpy(to, now, m), to += m, s += n;
            else if (!strncmp(s, old, n)) memcpy(to, s, n), to += n, s += n;
            else *to++ = *s++;
        }
        *to = 0;
        return to - out > 32767 ? wrong(ERR_VALUE) : text_of(out);
    }
    case FN_REPLACE: {
        const char *s = as_text(a), *now = as_text(arg[3]);
        X(1) X(2)
        if (x[1] < 1 || x[2] < 0) return wrong(ERR_VALUE);
        const char *from = letter(s, x[1] > 40000 ? 40000 : (int)x[1] - 1), *to = letter(from, x[2] > 40000 ? 40000 : (int)x[2]);
        V three[3] = {copied(s, (size_t)(from - s)), text_of(now), text_of(to)};
        return joined(three, 3, "", 0);
    }
    case FN_REPT: {
        const char *s = as_text(a);
        size_t n = strlen(s);
        X(1)
        if (x[1] < 0 || (double)n * floor(x[1]) > 32767) return wrong(ERR_VALUE);
        int times = n ? (int)x[1] : 0;
        char *out = room_for(n * (size_t)times);
        if (!out) return wrong(ERR_VALUE);
        for (int i = 0; i < times; i++) memcpy(out + n * (size_t)i, s, n);
        out[n * (size_t)times] = 0;
        return text_of(out);
    }
    case FN_EXACT: return yes(!strcmp(as_text(a), as_text(arg[1])));
    case FN_CHAR:
    case FN_UNICHAR: {
        char t[8];
        X(0)
        if (x[0] < 1 || x[0] > (fn == FN_CHAR ? 255 : 0x10FFFF) || (x[0] >= 0xD800 && x[0] < 0xE000)) return wrong(ERR_VALUE);
        return copied(t, (size_t)utf8_put(t, (unsigned)x[0]));
    }
    case FN_CODE:
    case FN_UNICODEF: {
        const char *s = as_text(a);
        unsigned c = 0;
        if (!*s) return wrong(ERR_VALUE);
        utf8_get(s, (i64)strlen(s), &c);
        return num(c);
    }
    case FN_VALUE:
    case FN_DATEVALUE:
    case FN_TIMEVALUE: {
        const char *f;
        if (a.kind != IS_TEXT) { if (fn != FN_VALUE) return wrong(ERR_VALUE); X(0) return num(x[0]); }
        if (!number_read(a.s, &x[0], &f) || (fn != FN_VALUE && (!f || !format_is_date(f)))) return wrong(ERR_VALUE);
        if (fn == FN_TIMEVALUE) return num(x[0] - floor(x[0]));
        return fn == FN_DATEVALUE ? date_of(floor(x[0])) : num(x[0]);
    }
    case FN_TEXT: {
        CellValue v = {.kind = a.kind, .n = a.n, .text = (char *)a.s};
        const char *f = as_text(arg[1]);
        double n;
        const char *is;
        if (a.kind == IS_EMPTY) v.kind = IS_NUMBER;
        if (a.kind == IS_TEXT && number_read(a.s, &n, &is)) v.kind = IS_NUMBER, v.n = n;
        char *out = room_for(400);
        if (!out) return wrong(ERR_VALUE);
        number_format(f, &v, book->from_1904, out, 400, NULL);
        return text_of(out);
    }
    case FN_FIXED: {
        x[1] = 2;
        ALL
        if (x[1] > 30 || x[1] < -30) return wrong(ERR_VALUE);
        char f[64], *out = room_for(200);
        int digits = x[1] > 0 ? (int)x[1] : 0;
        snprintf(f, sizeof(f), "%s0%s%.*s", x[2] ? "" : "#,##", digits ? "." : "", digits, "000000000000000000000000000000");
        CellValue v = {.kind = IS_NUMBER, .n = rounded(x[0], (int)x[1], 0)};
        if (!out) return wrong(ERR_VALUE);
        number_format(f, &v, 0, out, 200, NULL);
        return text_of(out);
    }
    case FN_DATEDIF: {
        int y0, m0, d0, y1, m1, d1;
        X(0) X(1)
        const char *u = as_text(arg[2]);
        double off = book->from_1904 ? 1462 : 0;
        x[0] = floor(x[0]) + off, x[1] = floor(x[1]) + off;
        if (x[0] > x[1] || x[0] < 0) return wrong(ERR_NUM);
        serial_date(x[0], &y0, &m0, &d0, NULL), serial_date(x[1], &y1, &m1, &d1, NULL);
        int months = (y1 - y0) * 12 + m1 - m0 - (d1 < d0);
        if (!letters_order(u, "d")) return num(x[1] - x[0]);
        if (!letters_order(u, "m")) return num(months);
        if (!letters_order(u, "y")) return num(months / 12);
        if (!letters_order(u, "ym")) return num(months % 12);
        if (!letters_order(u, "yd")) return num(x[1] - date_serial(y0 + months / 12, m0, d0));
        if (!letters_order(u, "md")) return num(d1 >= d0 ? d1 - d0 : x[1] - date_serial(y1, m1 - 1, d0));
        return wrong(ERR_NUM);
    }
    case FN_BIN2DEC: return from_base(as_text(a), 2);
    case FN_OCT2DEC: return from_base(as_text(a), 8);
    case FN_HEX2DEC: return from_base(as_text(a), 16);
    case FN_INDIRECT: {
        Ref r;
        const char *s = as_text(a);
        int n = ref_read(s, &r), on = own_sheet;
        if (!n || s[n]) return wrong(ERR_REF);
        ref_order(&r);
        if (r.has_sheet && (on = sheet_find(book, r.sheet, (int)strlen(r.sheet))) < 0) return wrong(ERR_REF);
        V v = {.kind = IS_AREA};
        v.sheet = on, v.r0 = r.a[0], v.c0 = r.a[1], v.r1 = r.a[2], v.c1 = r.a[3];
        return v;
    }
    default: break;
    }

    /* numbers */
    ALL
    double off = book->from_1904 ? 1462 : 0;
    int year, month, day, week;
    switch (fn) {
    case FN_ISEVEN: return yes(fmod(trunc(x[0]), 2) == 0);
    case FN_ISODD: return yes(fmod(trunc(x[0]), 2) != 0);
    case FN_ABS: return num(fabs(x[0]));
    case FN_SIGN: return num((x[0] > 0) - (x[0] < 0));
    case FN_INT: return num(near(x[0], round(x[0])) ? round(x[0]) : floor(x[0]));
    case FN_ROUND: return fabs(x[1]) > 300 ? num(x[1] > 0 ? x[0] : 0) : num(rounded(x[0], (int)x[1], 0));
    case FN_ROUNDUP: return fabs(x[1]) > 300 ? wrong(ERR_NUM) : num(rounded(x[0], (int)x[1], 1));
    case FN_TRUNC:
    case FN_ROUNDDOWN: return fabs(x[1]) > 300 ? num(x[1] > 0 ? x[0] : 0) : num(rounded(x[0], (int)x[1], -1));
    case FN_MROUND: return x[1] == 0 ? num(0) : x[0] * x[1] < 0 ? wrong(ERR_NUM) : num(rounded(x[0] / x[1], 0, 0) * x[1]);
    case FN_CEILING:
    case FN_CEILINGMATH:
    case FN_FLOOR:
    case FN_FLOORMATH: {
        double step = count > 1 ? x[1] : 1, q;
        int up = fn == FN_CEILING || fn == FN_CEILINGMATH;
        if (step == 0) return up || x[0] == 0 ? num(0) : wrong(ERR_DIV0);
        if (fn == FN_CEILINGMATH || fn == FN_FLOORMATH) step = fabs(step);
        if (x[0] > 0 && step < 0) return wrong(ERR_NUM);
        q = x[0] / step;
        if (near(q, round(q))) return num(round(q) * step);
        return num((up ? ceil(q) : floor(q)) * step);
    }
    case FN_EVEN:
    case FN_ODD: {
        double v = ceil(fabs(x[0])), odd = fmod(v, 2);
        if (fn == FN_EVEN ? odd != 0 : odd == 0) v++;
        return num(x[0] < 0 ? -v : v);
    }
    case FN_MOD: {
        if (x[1] == 0) return wrong(ERR_DIV0);
        double r = fmod(x[0], x[1]);
        if (r && (r < 0) != (x[1] < 0)) r += x[1];
        return num(r);
    }
    case FN_QUOTIENT: return x[1] == 0 ? wrong(ERR_DIV0) : num(trunc(x[0] / x[1]));
    case FN_POWER: return operate(OP_POW, num(x[0]), num(x[1]));
    case FN_SQRT: return x[0] < 0 ? wrong(ERR_NUM) : num(sqrt(x[0]));
    case FN_EXP: return num(exp(x[0]));
    case FN_LN: return x[0] <= 0 ? wrong(ERR_NUM) : num(log(x[0]));
    case FN_LOG10: return x[0] <= 0 ? wrong(ERR_NUM) : num(log10(x[0]));
    case FN_LOG:
        if (x[0] <= 0 || (count > 1 && x[1] <= 0)) return wrong(ERR_NUM);
        if (count < 2 || x[1] == 10) return num(log10(x[0]));
        return x[1] == 1 ? wrong(ERR_DIV0) : x[1] == 2 ? num(log2(x[0])) : num(log(x[0]) / log(x[1]));
    case FN_SIN: return num(sin(x[0]));
    case FN_COS: return num(cos(x[0]));
    case FN_TAN: return num(tan(x[0]));
    case FN_ASIN: return num(asin(x[0]));
    case FN_ACOS: return num(acos(x[0]));
    case FN_ATAN: return num(atan(x[0]));
    case FN_ATAN2: return x[0] == 0 && x[1] == 0 ? wrong(ERR_DIV0) : num(atan2(x[1], x[0]));
    case FN_SINH: return num(sinh(x[0]));
    case FN_COSH: return num(cosh(x[0]));
    case FN_TANH: return num(tanh(x[0]));
    case FN_RADIANS: return num(x[0] * M_PI / 180);
    case FN_DEGREES: return num(x[0] * 180 / M_PI);
    case FN_FACT: {
        double r = 1;
        if (x[0] < 0 || x[0] > 170) return wrong(ERR_NUM);
        for (int i = 2; i <= (int)x[0]; i++) r *= i;
        return num(r);
    }
    case FN_COMBIN:
    case FN_PERMUT: {
        double n = trunc(x[0]), k = trunc(x[1]), r = 1;
        if (n < 0 || k < 0 || k > n) return wrong(ERR_NUM);
        if (fn == FN_COMBIN && k > n / 2) k = n - k;
        for (double i = 1; i <= k && !isinf(r); i++) r = fn == FN_COMBIN ? r * (n - k + i) / i : r * (n - i + 1);
        return num(fn == FN_COMBIN && r < 9e15 ? round(r) : r);
    }
    case FN_RANDBETWEEN: {
        double low = ceil(x[0]), high = floor(x[1]);
        return low > high ? wrong(ERR_NUM) : num(low + floor(any_number() * (high - low + 1)));
    }
    case FN_ADDRESS: {
        Ref r = {.kind = REF_CELL};
        int how = count > 2 ? (int)x[2] : 1;
        char t[60];
        if (x[0] < 1 || x[1] < 1 || x[0] > SHEET_ROWS || x[1] > SHEET_COLS || how < 1 || how > 4) return wrong(ERR_VALUE);
        r.a[0] = (int)x[0] - 1, r.a[1] = (int)x[1] - 1, r.fixed[0] = how < 3, r.fixed[1] = how & 1;
        return copied(t, (size_t)ref_write(t, sizeof(t), &r));
    }
    case FN_DATE:
        if (x[0] < 0 || x[0] > 9999 || fabs(x[1]) > 120000 || fabs(x[2]) > 4000000) return wrong(ERR_NUM);
        x[0] = date_serial((int)x[0] + (x[0] < 1900 ? 1900 : 0), (int)floor(x[1]), (int)floor(x[2]));
        return x[0] < 0 || x[0] > 2958465 ? wrong(ERR_NUM) : date_of(x[0]);
    case FN_TIME:
        x[0] = (trunc(x[0]) * 3600 + trunc(x[1]) * 60 + trunc(x[2])) / 86400;
        return x[0] < 0 ? wrong(ERR_NUM) : num(x[0] - floor(x[0]));
    case FN_HOUR:
    case FN_MINUTE:
    case FN_SECOND: {
        if (x[0] < 0) return wrong(ERR_NUM);
        i64 s = (i64)floor((x[0] - floor(x[0])) * 86400 + 0.5) % 86400;
        return num((double)(fn == FN_HOUR ? s / 3600 : fn == FN_MINUTE ? s / 60 % 60 : s % 60));
    }
    case FN_DAYS: return num(floor(x[0]) - floor(x[1]));
    case FN_YEAR: case FN_MONTH: case FN_DAY: case FN_WEEKDAY: case FN_WEEKNUM: case FN_ISOWEEKNUM: case FN_EDATE: case FN_EOMONTH: {
        double d = floor(x[0]) + off;
        if (d < 0 || d > 2958465) return wrong(ERR_NUM);
        serial_date(d, &year, &month, &day, &week);
        if (fn == FN_YEAR) return num(year);
        if (fn == FN_MONTH) return num(month);
        if (fn == FN_DAY) return num(day);
        if (fn == FN_WEEKDAY) {
            int how = count > 1 ? (int)x[1] : 1;
            if (how == 1 || how == 17) return num(week + 1);
            if (how == 3) return num((week + 6) % 7);
            if (how == 2) how = 11;
            return how < 11 || how > 16 ? wrong(ERR_NUM) : num((week - (how - 10) + 7) % 7 + 1);
        }
        if (fn == FN_ISOWEEKNUM || (fn == FN_WEEKNUM && x[1] == 21)) {
            double thursday = d - (week + 6) % 7 + 3;
            serial_date(thursday, &year, NULL, NULL, NULL);
            return num(floor((thursday - date_serial(year, 1, 1)) / 7) + 1);
        }
        if (fn == FN_WEEKNUM) {
            int how = count > 1 ? (int)x[1] : 1, first, start = how == 1 || how == 17 ? 0 : how == 2 ? 1 : how - 10;
            if (start < 0 || start > 6) return wrong(ERR_NUM);
            double jan = date_serial(year, 1, 1);
            serial_date(jan, NULL, NULL, NULL, &first);
            return num(floor((d - jan + (first - start + 7) % 7) / 7) + 1);
        }
        if (fabs(x[1]) > 120000) return wrong(ERR_NUM);
        int m = month + (int)trunc(x[1]);
        double end = date_serial(year, m + 1, 0), r = fn == FN_EOMONTH ? end : date_serial(year, m, 1) + day - 1;
        return r < 0 || end > 2958465 ? wrong(ERR_NUM) : date_of(r > end ? end : r);
    }
    case FN_PMT: return x[1] == 0 ? wrong(ERR_NUM) : num(payment(x[0], x[1], x[2], x[3], x[4] != 0));
    case FN_FV: return num(-balance(x[0], x[1], x[2], x[3], 0, x[4] != 0));
    case FN_PV: return x[0] == 0 ? num(-(x[3] + x[2] * x[1])) : num(-(x[3] + x[2] * (1 + x[0] * (x[4] != 0)) * (grown(x[0], x[1]) - 1) / x[0]) / grown(x[0], x[1]));
    case FN_NPER: {
        if (x[0] == 0) return x[1] == 0 ? wrong(ERR_NUM) : num(-(x[2] + x[3]) / x[1]);
        double p = x[1] * (1 + x[0] * (x[4] != 0)) / x[0];
        return num(log((p - x[3]) / (p + x[2])) / log(1 + x[0]));
    }
    case FN_IPMT:
    case FN_PPMT: {
        int early = x[5] != 0;
        if (x[1] < 1 || x[1] > x[2]) return wrong(ERR_NUM);
        double pay = payment(x[0], x[2], x[3], x[4], early), interest = early && x[1] == 1 ? 0 : balance(x[0], x[1] - 1 - early, pay, x[3], 0, early) * -x[0];
        if (early && x[1] > 1) interest = (balance(x[0], x[1] - 2, pay, x[3], 0, 1) + pay) * -x[0];
        return num(fn == FN_IPMT ? interest : pay - interest);
    }
    case FN_RATE: {
        double r = count > 5 ? x[5] : 0.1;
        for (int i = 0; i < 100; i++) {
            double h = 1e-7, v = balance(r, x[0], x[1], x[2], x[3], x[4] != 0), slope = (balance(r + h, x[0], x[1], x[2], x[3], x[4] != 0) - balance(r - h, x[0], x[1], x[2], x[3], x[4] != 0)) / (2 * h);
            double next = r - v / slope;
            if (next != next || next <= -1) next = (r - 1) / 2;
            if (fabs(next - r) < 1e-13 * (1 + fabs(r))) return num(next);
            r = next;
        }
        return fabs(balance(r, x[0], x[1], x[2], x[3], x[4] != 0)) < 1e-6 ? num(r) : wrong(ERR_NUM);
    }
    case FN_DEC2BIN: return to_base(x[0], 2, x[1]);
    case FN_DEC2OCT: return to_base(x[0], 8, x[1]);
    case FN_DEC2HEX: return to_base(x[0], 16, x[1]);
    default: return wrong(ERR_NAME);
    }
}

/* ---------------------------------------------------------------- from cell to cell */

enum { DIRTY, BUSY, DONE };

static void result_put(CellValue *to, V v) {
    if (to->kind == IS_TEXT) free(to->text);
    *to = (CellValue){.kind = v.kind, .error = v.error, .n = v.n};
    if (v.kind == IS_EMPTY) to->kind = IS_NUMBER; /* (=A1 of an empty cell is 0) */
    if (v.kind == IS_TEXT) {
        size_t n = strlen(v.s) + 1;
        if ((to->text = malloc(n))) memcpy(to->text, v.s, n);
        else *to = (CellValue){.kind = IS_ERROR, .error = ERR_VALUE};
    }
}

static void cell_work(Cell *c, int sheet) {
    int was[5] = {own_sheet, own_row, own_col, arrays, depth};
    own_sheet = sheet, own_row = c->row, own_col = c->col, arrays = 0;
    c->state = BUSY;
    Mark m = mark();
    V v = single(work(c->f, c->f->root));
    if (no_memory) v = wrong(ERR_NUM), no_memory = 0;
    if (later) c->state = DIRTY;
    else result_put(&c->v, v), c->state = DONE;
    release(m);
    own_sheet = was[0], own_row = was[1], own_col = was[2], arrays = was[3], depth = was[4];
}
static int later_sheet;
static void cell_ready(Cell *c) {
    if (c->state == DONE || later) return;
    if (c->state == BUSY) {
        looped = 1;
        if (c->v.kind == IS_TEXT) free(c->v.text);
        c->v = (CellValue){.kind = IS_ERROR, .error = ERR_LOOP};
        return;
    }
    if (depth > DEEP) { later = c, later_sheet = wanted_sheet; return; }
    cell_work(c, wanted_sheet);
}

void book_work_out(Book *b) {
    book = b, later = NULL, depth = 0, looped = 0;
#define EACH_CELL for (int s = 0; s < b->count; s++) for (int c = 0; c < b->sheets[s].column_count; c++) for (int k = 0; k < b->sheets[s].columns[c].block_count; k++) \
        for (int r = 0; b->sheets[s].columns[c].blocks[k] && r < 256; r++)
    EACH_CELL {
        Cell *cell = b->sheets[s].columns[c].blocks[k][r];
        if (cell) cell->state = cell->f ? DIRTY : DONE;
    }
    typedef struct { Cell *c; int sheet; } Waiting;
    Waiting *stack = NULL;
    int count = 0, room = 0;
    EACH_CELL {
        Cell *cell = b->sheets[s].columns[c].blocks[k][r];
        if (!cell || !cell->f || cell->state == DONE) continue;
        Waiting now = {cell, s};
        for (;;) {
            later = NULL, depth = 0;
            cell_work(now.c, now.sheet);
            if (!later) {
                if (!count) break;
                now = stack[--count];
                continue;
            }
            if (count == room) {
                Waiting *p = realloc(stack, sizeof(*p) * (size_t)(room = room * 2 + 64));
                if (!p) { later = NULL, count = 0; break; }
                stack = p;
            }
            now.c->state = BUSY; /* (it waits: who comes back to it goes round in circles) */
            stack[count++] = now;
            now = (Waiting){later, later_sheet};
        }
    }
    later = NULL;
    free(stack);
    release((Mark){0});
}

void formula_value(Book *b, int sheet, int row, int col, const char *text, CellValue *v) {
    memset(v, 0, sizeof(*v));
    const char *why = NULL;
    Cell c = {.row = row, .col = col, .f = formula_read(b, sheet, text, &why)};
    if (!c.f) { *v = (CellValue){.kind = IS_ERROR, .error = ERR_NAME}; return; }
    book = b, later = NULL, depth = -100000; /* (all others are done already) */
    cell_work(&c, sheet);
    later = NULL, depth = 0;
    *v = c.v;
    formula_free(c.f);
    release((Mark){0});
}
