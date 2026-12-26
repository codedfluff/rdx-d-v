/* libc.c - the parts of the usual C library that rdx.c does not have: files
   as streams, scanning, sorting, numbers, maths. RDX's own programs hardly
   need them; programs written elsewhere do, through the headers in
   user/libc. (Only what a program uses ends up in it.) */
#include "rdx.h"

int errno;

/* What went wrong last, in errno's terms. */
static void note_error(const char *path) {
    int kind = path ? file_stat(path, NULL, NULL) : 0;
    errno = kind == 1 ? 21 /* EISDIR */ : kind < 0 ? 2 /* ENOENT */ : 5 /* EIO */;
}

/* ---------------------------------------------------------------- letters */

int isdigit(int c) { return c >= '0' && c <= '9'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int isalpha(int c) { return islower(c) || isupper(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isblank(int c) { return c == ' ' || c == '\t'; }
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int isprint(int c) { return c >= 32 && c < 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

/* ---------------------------------------------------------------- strings */

size_t strnlen(const char *s, size_t max) {
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

int strcoll(const char *a, const char *b) { return strcmp(a, b); }
int strcasecmp(const char *a, const char *b) { return strncasecmp(a, b, (size_t)-1); }

size_t strspn(const char *s, const char *set) {
    size_t n = 0;
    while (s[n] && strchr(set, s[n])) n++;
    return n;
}

size_t strcspn(const char *s, const char *set) {
    size_t n = 0;
    while (s[n] && !strchr(set, s[n])) n++;
    return n;
}

char *strpbrk(const char *s, const char *set) {
    s += strcspn(s, set);
    return *s ? (char *)s : NULL;
}

char *strtok_r(char *s, const char *set, char **rest) {
    if (!s) s = *rest;
    s += strspn(s, set);
    if (!*s) {
        *rest = s;
        return NULL;
    }
    char *end = s + strcspn(s, set);
    *rest = *end ? end + 1 : end;
    *end = 0;
    return s;
}

char *strtok(char *s, const char *set) {
    static char *rest = "";
    return strtok_r(s, set, &rest);
}

char *strndup(const char *s, size_t n) {
    n = strnlen(s, n);
    char *copy = malloc(n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n);
    copy[n] = 0;
    return copy;
}

char *strdup(const char *s) { return strndup(s, (size_t)-1); }

char *strerror(int error) {
    switch (error) {
    case 0: return "no error";
    case 2: return "no such file";
    case 12: return "not enough memory";
    case 21: return "it is a folder";
    case 22: return "not a value that can be used";
    case 34: return "the number is too large";
    default: return "it could not be read or written";
    }
}

/* ---------------------------------------------------------------- numbers */

static int digit_of(int c) { return isdigit(c) ? c - '0' : isalpha(c) ? tolower(c) - 'a' + 10 : 99; }

/* The number at the start of the text, without its sign's effect. */
static u64 whole(const char *s, char **end, int base, int *negative, int *too_large) {
    const char *from = s;
    u64 v = 0;
    *negative = *too_large = 0;
    while (isspace(*s)) s++;
    if (*s == '-' || *s == '+') *negative = *s++ == '-';
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] | 32) == 'x' && digit_of(s[2]) < 16) {
        s += 2;
        base = 16;
    } else if (base == 0) {
        base = *s == '0' ? 8 : 10;
    }
    int any = 0;
    for (; digit_of(*s) < base; s++, any = 1) {
        u64 d = (u64)digit_of(*s);
        if (v > (~0ull - d) / (u64)base) *too_large = 1;
        v = v * (u64)base + d;
    }
    if (end) *end = (char *)(any ? s : from);
    return v;
}

static i64 whole_signed(const char *s, char **end, int base, i64 low, i64 high) {
    int negative, too_large;
    u64 v = whole(s, end, base, &negative, &too_large);
    if (negative ? (too_large || v > 0 - (u64)low) : (too_large || v > (u64)high)) {
        errno = 34;
        return negative ? low : high;
    }
    return negative ? (i64)(0 - v) : (i64)v;
}

static u64 whole_unsigned(const char *s, char **end, int base, u64 high) {
    int negative, too_large;
    u64 v = whole(s, end, base, &negative, &too_large);
    if (too_large || v > high) {
        errno = 34;
        return high;
    }
    return negative ? (0 - v) & high : v;
}

long strtol(const char *s, char **end, int base) { return (long)whole_signed(s, end, base, -0x7FFFFFFFll - 1, 0x7FFFFFFF); }
i64 strtoll(const char *s, char **end, int base) { return whole_signed(s, end, base, (i64)(1ull << 63), (i64)(~0ull >> 1)); }
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)whole_unsigned(s, end, base, 0xFFFFFFFF); }
u64 strtoull(const char *s, char **end, int base) { return whole_unsigned(s, end, base, ~0ull); }
long atol(const char *s) { return strtol(s, NULL, 10); }
i64 atoll(const char *s) { return strtoll(s, NULL, 10); }

/* (Right to about 15 digits, not always to the very last bit.) */
double strtod(const char *text, char **end) {
    const char *s = text;
    double v = 0;
    int negative = 0, any = 0, places = 0;
    while (isspace(*s)) s++;
    if (*s == '-' || *s == '+') negative = *s++ == '-';
    if (!strncasecmp(s, "inf", 3)) {
        if (end) *end = (char *)s + (strncasecmp(s, "infinity", 8) ? 3 : 8);
        return negative ? -__builtin_inf() : __builtin_inf();
    }
    if (!strncasecmp(s, "nan", 3)) {
        if (end) *end = (char *)s + 3;
        return __builtin_nan("");
    }
    for (; isdigit(*s); s++, any = 1) v = v * 10 + (*s - '0');
    if (*s == '.') {
        for (s++; isdigit(*s); s++, any = 1, places--) v = v * 10 + (*s - '0');
    }
    if (any && (*s | 32) == 'e') {
        char *after;
        long e = strtol(s + 1, &after, 10);
        if (after != s + 1 && !isspace(s[1])) {
            places += e > 9999 ? 9999 : e < -9999 ? -9999 : (int)e;
            s = after;
        }
    }
    double scale = 1, ten = 10;
    for (int n = places < 0 ? -places : places; n; n >>= 1, ten *= ten)
        if (n & 1) scale *= ten;
    if (v != 0) v = places < 0 ? v / scale : v * scale;
    if (end) *end = (char *)(any ? s : text);
    return negative ? -v : v;
}

float strtof(const char *s, char **end) { return (float)strtod(s, end); }
double atof(const char *s) { return strtod(s, NULL); }
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
i64 llabs(i64 v) { return v < 0 ? -v : v; }

static u64 rand_state = 1;
void srand(unsigned seed) { rand_state = seed; }
int rand(void) {
    rand_state = rand_state * 6364136223846793005ull + 1442695040888963407ull;
    return (int)(rand_state >> 33);
}

/* ---------------------------------------------------------------- maths:
   the processor's own (x87) instructions, right to the last bit or two */

double fabs(double x) { return __builtin_fabs(x); }
double sqrt(double x) {
    __asm__("sqrtsd %1, %0" : "=x"(x) : "x"(x));
    return x;
}
double floor(double x) {
    if (!(x > -4503599627370496.0 && x < 4503599627370496.0)) return x; /* (already whole, or not a number) */
    double t = (double)(i64)x;
    return t > x ? t - 1 : t;
}
double ceil(double x) { return -floor(-x); }
double round(double x) { return x < 0 ? -floor(0.5 - x) : floor(x + 0.5); }

#define X87_1(name, code) \
    double name(double x) { \
        __asm__ volatile("fldl %0\n" code "fstpl %0\n" : "+m"(x) : : "st", "st(1)", "st(2)", "st(3)", "ax", "cc"); \
        return x; \
    }
/* (fsin and the like want |x| < 2^63: far beyond where they mean anything) */
X87_1(sin, "fsin\n")
X87_1(cos, "fcos\n")
X87_1(tan, "fptan\nfstp %%st(0)\n")
X87_1(atan, "fld1\nfpatan\n")
X87_1(log, "fldln2\nfxch\nfyl2x\n")
X87_1(log2, "fld1\nfxch\nfyl2x\n")
X87_1(log10, "fldlg2\nfxch\nfyl2x\n")

double atan2(double y, double x) {
    __asm__ volatile("fldl %0\nfldl %1\nfpatan\nfstpl %0\n" : "+m"(y) : "m"(x) : "st", "st(1)");
    return y;
}

double fmod(double x, double y) {
    __asm__ volatile("fldl %1\nfldl %0\n1: fprem\nfnstsw %%ax\ntestw $0x400, %%ax\njnz 1b\nfstp %%st(1)\nfstpl %0\n" : "+m"(x) : "m"(y) : "st", "st(1)", "ax", "cc");
    return x;
}

/* 2^st(0), leaving it there: the whole part and the rest by themselves. */
#define TWO_TO "fld %%st(0)\nfrndint\nfsubr %%st(0), %%st(1)\nfxch\nf2xm1\nfld1\nfaddp\nfscale\nfstp %%st(1)\n"

double exp(double x) {
    if (x > 710) return __builtin_inf();
    if (x < -746) return 0;
    if (x != x) return x;
    __asm__ volatile("fldl2e\nfldl %0\nfmulp\n" TWO_TO "fstpl %0\n" : "+m"(x) : : "st", "st(1)", "st(2)");
    return x;
}

double pow(double x, double y) {
    if (y == 0 || x == 1) return 1;
    if (x != x || y != y) return __builtin_nan("");
    int odd = floor(y) == y && fabs(y) < 9007199254740992.0 && fmod(y, 2) != 0;
    if (x == 0) return y > 0 ? (odd ? x : 0) : __builtin_inf();
    if (x < 0 && floor(y) != y) return __builtin_nan("");
    double v = fabs(x), size = log2(v) * y;
    if (size > 1025) v = __builtin_inf();
    else if (size < -1080) v = 0;
    else __asm__ volatile("fldl %1\nfldl %0\nfyl2x\n" TWO_TO "fstpl %0\n" : "+m"(v) : "m"(y) : "st", "st(1)", "st(2)");
    return x < 0 && odd ? -v : v;
}

double asin(double x) { return atan2(x, sqrt((1 - x) * (1 + x))); }
double acos(double x) { return atan2(sqrt((1 - x) * (1 + x)), x); }

/* ---------------------------------------------------------------- sorting */

/* A heap sort: no extra memory, and no order it is slow for. */
static void swap_items(char *a, char *b, size_t size) {
    while (size--) {
        char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

static void sink(char *base, size_t at, size_t count, size_t size, int (*compare)(const void *, const void *)) {
    for (;;) {
        size_t child = 2 * at + 1;
        if (child >= count) return;
        if (child + 1 < count && compare(base + child * size, base + (child + 1) * size) < 0) child++;
        if (compare(base + at * size, base + child * size) >= 0) return;
        swap_items(base + at * size, base + child * size, size);
        at = child;
    }
}

void qsort(void *data, size_t count, size_t size, int (*compare)(const void *, const void *)) {
    char *base = data;
    for (size_t i = count / 2; i-- > 0;) sink(base, i, count, size, compare);
    for (size_t left = count; left > 1; left--) {
        swap_items(base, base + (left - 1) * size, size);
        sink(base, 0, left - 1, size, compare);
    }
}

void *bsearch(const void *key, const void *data, size_t count, size_t size, int (*compare)(const void *, const void *)) {
    const char *base = data;
    while (count) {
        const char *middle = base + count / 2 * size;
        int c = compare(key, middle);
        if (!c) return (void *)middle;
        if (c > 0) {
            base = middle + size;
            count -= count / 2 + 1;
        } else {
            count /= 2;
        }
    }
    return NULL;
}

/* ---------------------------------------------------------------- files */

#define F_BUFFER 4096
enum { F_READ = 1, F_WRITE = 2, F_END = 4, F_BAD = 8, F_CONSOLE = 16 };

typedef struct rdx_file {
    int fd, flags;
    int back;       /* a character put back, -1 if none */
    int have, at;   /* reading: bytes in the buffer, and the next one; writing: have = bytes not written yet */
    int writing;    /* what the buffer is for now */
    struct rdx_file *next;
    unsigned char buffer[F_BUFFER];
} FILE;

static FILE std_files[3] = {{0, F_READ, -1, 0, 0, 0, NULL, {0}}, {1, F_WRITE | F_CONSOLE, -1, 0, 0, 0, NULL, {0}}, {2, F_WRITE, -1, 0, 0, 0, NULL, {0}}};
FILE *const rdx_stdin = &std_files[0], *const rdx_stdout = &std_files[1], *const rdx_stderr = &std_files[2];

static FILE *open_files;
static mutex_t files_lock;
static void (*at_exit[32])(void);
static int at_exits;

int fflush(FILE *f);

static void leave(void) {
    while (at_exits) at_exit[--at_exits]();
    fflush(NULL);
}

int atexit(void (*function)(void)) {
    if (at_exits == 32) return -1;
    exit_first = leave;
    at_exit[at_exits++] = function;
    return 0;
}

void abort(void) {
    flush();
    __builtin_trap();
}

void rdx_assert_failed(const char *what, const char *file, int line) {
    flush();
    char text[200];
    fd_write(2, text, (size_t)snprintf(text, sizeof(text), "%s:%d: this should be true: %s\n", file, line, what));
    abort();
}

static int put_out(FILE *f) {
    if (!f->writing || !f->have) return 0;
    int n = f->have;
    f->have = 0;
    if (fd_write(f->fd, f->buffer, (size_t)n) == n) return 0;
    f->flags |= F_BAD;
    errno = 28; /* ENOSPC: the usual reason */
    return -1;
}

int fflush(FILE *f) {
    if (f == rdx_stdout) {
        flush();
        return 0;
    }
    if (f) return put_out(f);
    int bad = 0;
    flush();
    mutex_lock(&files_lock);
    for (f = open_files; f; f = f->next) bad |= put_out(f);
    mutex_unlock(&files_lock);
    return bad;
}

FILE *fopen(const char *path, const char *mode) {
    int both = strchr(mode, '+') != NULL, how, flags = both ? F_READ | F_WRITE : mode[0] == 'r' ? F_READ : F_WRITE;
    if (mode[0] == 'r') how = both ? OPEN_CHANGE : OPEN_READ;
    else if (mode[0] == 'w') how = both ? OPEN_CHANGE : OPEN_WRITE;
    else if (mode[0] == 'a') how = both ? OPEN_CHANGE : OPEN_APPEND;
    else {
        errno = 22;
        return NULL;
    }
    int kind = file_stat(path, NULL, NULL);
    if (kind == 1 || (kind < 0 && mode[0] == 'r')) {
        errno = kind == 1 ? 21 : 2;
        return NULL;
    }
    if (kind < 0 && how == OPEN_CHANGE && file_write(path, "", 0) < 0) return NULL;
    FILE *f = calloc(1, sizeof(FILE));
    if (!f) {
        errno = 12;
        return NULL;
    }
    f->fd = open(path, how);
    f->flags = flags;
    f->back = -1;
    if (f->fd < 0) {
        note_error(path);
        free(f);
        return NULL;
    }
    if (both && mode[0] == 'w') file_truncate(f->fd, 0);
    if (both && mode[0] == 'a') file_seek(f->fd, 0, SEEK_END);
    mutex_lock(&files_lock);
    f->next = open_files;
    open_files = f;
    exit_first = leave;
    mutex_unlock(&files_lock);
    return f;
}

int fclose(FILE *f) {
    int bad = fflush(f);
    if (f >= std_files && f < std_files + 3) return bad;
    mutex_lock(&files_lock);
    for (FILE **p = &open_files; *p; p = &(*p)->next) {
        if (*p == f) {
            *p = f->next;
            break;
        }
    }
    mutex_unlock(&files_lock);
    if (close(f->fd) < 0) bad = -1;
    free(f);
    return bad;
}

FILE *freopen(const char *path, const char *mode, FILE *f) {
    FILE *new = path ? fopen(path, mode) : NULL;
    if (!new) return NULL;
    put_out(f);
    if (f->fd > 2) close(f->fd);
    f->fd = new->fd;
    f->flags = new->flags;
    f->back = -1;
    f->have = f->at = f->writing = 0;
    mutex_lock(&files_lock);
    for (FILE **p = &open_files; *p; p = &(*p)->next) {
        if (*p == new) {
            *p = new->next;
            break;
        }
    }
    int known = 0;
    for (FILE *o = open_files; o; o = o->next) known |= o == f;
    if (!known) {
        f->next = open_files;
        open_files = f;
    }
    mutex_unlock(&files_lock);
    free(new);
    return f;
}

/* Get the buffer ready for reading, or for writing. */
static int turn(FILE *f, int writing) {
    if (f->writing == writing) return 0;
    if (f->writing) {
        if (put_out(f)) return -1;
    } else if (f->at < f->have || f->back >= 0) { /* read ahead: go back to where the program thinks it is */
        file_seek(f->fd, -(i64)(f->have - f->at) - (f->back >= 0), SEEK_CUR);
    }
    f->have = f->at = 0;
    f->back = -1;
    f->writing = writing;
    return 0;
}

size_t fread(void *to, size_t size, size_t count, FILE *f) {
    size_t want = size * count, got = 0;
    unsigned char *out = to;
    if (!want || !(f->flags & F_READ) || turn(f, 0)) return 0;
    if (f->back >= 0) {
        out[got++] = (unsigned char)f->back;
        f->back = -1;
    }
    while (got < want) {
        if (f->at < f->have) {
            size_t n = (size_t)(f->have - f->at);
            if (n > want - got) n = want - got;
            memcpy(out + got, f->buffer + f->at, n);
            f->at += (int)n;
            got += n;
            continue;
        }
        int direct = want - got >= F_BUFFER; /* (large pieces go straight to where they should be) */
        i64 n = read(f->fd, direct ? out + got : f->buffer, direct ? want - got : F_BUFFER);
        if (n <= 0) {
            f->flags |= n < 0 ? F_BAD : F_END;
            if (n < 0) errno = 5;
            break;
        }
        if (direct) {
            got += (size_t)n;
        } else {
            f->have = (int)n;
            f->at = 0;
        }
    }
    return got / size;
}

size_t fwrite(const void *from, size_t size, size_t count, FILE *f) {
    size_t want = size * count, done = 0;
    const unsigned char *in = from;
    if (!want || !(f->flags & F_WRITE)) return 0;
    if (f == rdx_stdout && (f->flags & F_CONSOLE)) { /* (printf's own buffer, so that all stays in order) */
        while (done < want) putchar(in[done++]);
        return count;
    }
    if (turn(f, 1)) return 0;
    while (done < want) {
        if (!f->have && want - done >= F_BUFFER) {
            if (fd_write(f->fd, in + done, want - done) < 0) {
                f->flags |= F_BAD;
                errno = 28;
                return done / size;
            }
            break;
        }
        size_t n = (size_t)(F_BUFFER - f->have);
        if (n > want - done) n = want - done;
        memcpy(f->buffer + f->have, in + done, n);
        f->have += (int)n;
        done += n;
        if (f->have == F_BUFFER && put_out(f)) return 0;
    }
    if (f == rdx_stderr) put_out(f);
    return count;
}

int fseeko(FILE *f, i64 offset, int from) {
    if (f->writing) {
        if (put_out(f)) return -1;
    } else if (from == SEEK_CUR) {
        offset -= (f->have - f->at) + (f->back >= 0);
    }
    f->have = f->at = 0;
    f->back = -1;
    if (file_seek(f->fd, offset, from) < 0) {
        errno = 22;
        return -1;
    }
    f->flags &= ~F_END;
    return 0;
}

i64 ftello(FILE *f) {
    i64 at = file_seek(f->fd, 0, SEEK_CUR);
    if (at < 0) return -1;
    return f->writing ? at + f->have : at - (f->have - f->at) - (f->back >= 0);
}

int fseek(FILE *f, long offset, int from) { return fseeko(f, offset, from); }
long ftell(FILE *f) { return (long)ftello(f); }
void rewind(FILE *f) {
    fseeko(f, 0, SEEK_SET);
    f->flags &= ~F_BAD;
}

int fgetc(FILE *f) {
    unsigned char c;
    if (!f->writing && f->back < 0 && f->at < f->have) return f->buffer[f->at++];
    return fread(&c, 1, 1, f) == 1 ? c : -1;
}
int getc(FILE *f) { return fgetc(f); }

int ungetc(int c, FILE *f) {
    if (c < 0 || f->writing) return -1;
    if (f->back < 0) f->back = c & 255;
    else return -1;
    f->flags &= ~F_END;
    return c;
}

char *fgets(char *to, int size, FILE *f) {
    int n = 0, c = 0;
    while (n < size - 1 && c != '\n' && (c = fgetc(f)) >= 0) to[n++] = (char)c;
    if (size > 0) to[n] = 0;
    return n ? to : NULL;
}

int fputc(int c, FILE *f) {
    unsigned char b = (unsigned char)c;
    return fwrite(&b, 1, 1, f) == 1 ? b : -1;
}
int putc(int c, FILE *f) { return fputc(c, f); }
int fputs(const char *text, FILE *f) {
    size_t n = strlen(text);
    return fwrite(text, 1, n, f) == n ? 0 : -1;
}
int feof(FILE *f) { return f->flags & F_END; }
int ferror(FILE *f) { return f->flags & F_BAD; }
void clearerr(FILE *f) { f->flags &= ~(F_END | F_BAD); }
int fileno(FILE *f) { return f->fd; }
int setvbuf(FILE *f, char *buffer, int how, size_t size) {
    (void)f, (void)buffer, (void)how, (void)size;
    return 0;
}
void setbuf(FILE *f, char *buffer) { setvbuf(f, buffer, 0, 0); }

int remove(const char *path) {
    int ok = file_stat(path, NULL, NULL) == 1 ? rmdir(path) : file_delete(path);
    if (ok < 0) note_error(path);
    return ok < 0 ? -1 : 0;
}
int unlink(const char *path) { return remove(path); }
int rename(const char *from, const char *to) {
    if (file_replace(from, to) >= 0) return 0;
    note_error(from);
    return -1;
}
int access(const char *path, int mode) {
    (void)mode;
    if (file_stat(path, NULL, NULL) >= 0) return 0;
    errno = 2;
    return -1;
}

/* ---------------------------------------------------------------- printing */

int vfprintf(FILE *f, const char *format, va_list ap) {
    if (f == rdx_stdout && (f->flags & F_CONSOLE)) return vprintf(format, ap);
    char small[256], *text = small;
    va_list again;
    va_copy(again, ap);
    int n = vsnprintf(small, sizeof(small), format, ap);
    if (n >= (int)sizeof(small)) {
        text = malloc((size_t)n + 1);
        if (text) vsnprintf(text, (size_t)n + 1, format, again);
    }
    va_end(again);
    if (!text) return -1;
    int ok = fwrite(text, 1, (size_t)n, f) == (size_t)n;
    if (text != small) free(text);
    return ok ? n : -1;
}

int fprintf(FILE *f, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    int n = vfprintf(f, format, ap);
    va_end(ap);
    return n;
}

int vsprintf(char *to, const char *format, va_list ap) { return vsnprintf(to, 0x7FFFFFFF, format, ap); }

int sprintf(char *to, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    int n = vsprintf(to, format, ap);
    va_end(ap);
    return n;
}

void perror(const char *text) { fprintf(rdx_stderr, "%s: %s\n", text, strerror(errno)); }

/* ---------------------------------------------------------------- scanning */

typedef struct {
    const char *text; /* or, if NULL, */
    FILE *f;
    int read;
} Source;

static int next_char(Source *s) {
    int c = s->text ? (unsigned char)*s->text : fgetc(s->f);
    if (s->text && !c) return -1;
    if (s->text) s->text++;
    if (c >= 0) s->read++;
    return c;
}

static void put_back(Source *s, int c) {
    if (c < 0) return;
    s->read--;
    if (s->text) s->text--;
    else ungetc(c, s->f);
}

static void store(va_list *ap, int size, u64 v) {
    void *p = va_arg(*ap, void *);
    if (size == 1) *(char *)p = (char)v;
    else if (size == 2) *(short *)p = (short)v;
    else if (size == 8) *(u64 *)p = v;
    else *(int *)p = (int)v;
}

static int scan(Source *s, const char *f, va_list *ap) {
    int done = 0, c;
    for (; *f; f++) {
        if (isspace(*f)) {
            while (isspace(c = next_char(s))) {}
            put_back(s, c);
            continue;
        }
        if (*f != '%') {
            c = next_char(s);
            if (c == (unsigned char)*f) continue;
            put_back(s, c);
            return c < 0 && !done ? -1 : done;
        }
        int keep = 1, width = 0, size = 4;
        if (*++f == '*') keep = 0, f++;
        while (isdigit(*f)) width = width * 10 + (*f++ - '0');
        for (;; f++) {
            if (*f == 'h') size = size == 2 ? 1 : 2;
            else if (*f == 'l') size = size == 5 ? 8 : 5; /* (a long has 32 bits here) */
            else if (*f == 'z' || *f == 'j' || *f == 't') size = 8;
            else break;
        }
        if (*f == 'n') {
            store(ap, size, (u64)s->read);
            continue;
        }
        if (*f != 'c' && *f != '[') {
            while (isspace(c = next_char(s))) {}
            put_back(s, c);
        }
        if (*f == 'c' || *f == 's' || *f == '[') {
            unsigned char in[256];
            memset(in, *f == 'c', sizeof(in));
            if (*f == 's')
                for (int i = 1; i < 256; i++) in[i] = !isspace(i);
            if (*f == '[') {
                int not = *++f == '^';
                if (not) f++;
                for (int first = 1; *f && (*f != ']' || first); f++, first = 0) {
                    if (f[1] == '-' && f[2] && f[2] != ']') {
                        for (int i = (unsigned char)*f; i <= (unsigned char)f[2]; i++) in[i] = 1;
                        f += 2;
                    } else {
                        in[(unsigned char)*f] = 1;
                    }
                }
                if (not)
                    for (int i = 0; i < 256; i++) in[i] = !in[i];
                if (!*f) return done;
            }
            char *to = keep ? va_arg(*ap, char *) : NULL;
            int n = 0, most = width ? width : *f == 'c' ? 1 : 0x7FFFFFFF;
            c = 0;
            while (n < most && (c = next_char(s)) >= 0) {
                if (!in[c]) {
                    put_back(s, c);
                    break;
                }
                if (to) to[n] = (char)c;
                n++;
            }
            if (!n || (*f == 'c' && n < most)) return c < 0 && !done ? -1 : done;
            if (to && *f != 'c') to[n] = 0;
            done += keep;
            continue;
        }
        if (*f == '%') {
            c = next_char(s);
            if (c == '%') continue;
            put_back(s, c);
            return done;
        }
        /* A number: the longest piece that could be one. */
        int real = strchr("aefgAEFG", *f) != NULL, base = *f == 'x' || *f == 'X' || *f == 'p' ? 16 : *f == 'o' ? 8 : *f == 'i' ? 0 : 10;
        char piece[64];
        int n = 0, most = width && width < 63 ? width : 63;
        c = 0;
        while (n < most && (c = next_char(s)) >= 0) {
            int ok;
            char before = n ? piece[n - 1] : 0;
            int start = !n || (n == 1 && (before == '-' || before == '+'));
            if (c == '-' || c == '+') ok = !n || (real && (before | 32) == 'e');
            else if (real) ok = isdigit(c) || (c == '.' && !memchr(piece, '.', (size_t)n)) || ((c | 32) == 'e' && !start);
            else if ((c | 32) == 'x') ok = (base == 0 || base == 16) && before == '0' && (n == 1 || (n == 2 && !isdigit(piece[0])));
            else {
                int b = base;
                if (!b) b = memchr(piece, 'x', (size_t)n) || memchr(piece, 'X', (size_t)n) ? 16 : 10;
                ok = digit_of(c) < b;
            }
            if (!ok) {
                put_back(s, c);
                break;
            }
            piece[n++] = (char)c;
        }
        piece[n] = 0;
        char *end;
        if (real) {
            double v = strtod(piece, &end);
            if (end == piece) return c < 0 && !n && !done ? -1 : done;
            if (keep) {
                void *p = va_arg(*ap, void *);
                if (size == 4) *(float *)p = (float)v;
                else *(double *)p = v;
            }
        } else {
            u64 v = piece[0] == '-' ? (u64)strtoll(piece, &end, base) : strtoull(piece, &end, base);
            if (end == piece) return c < 0 && !n && !done ? -1 : done;
            if (keep) store(ap, *f == 'p' ? 8 : size, v);
        }
        done += keep;
    }
    return done;
}

int vsscanf(const char *from, const char *format, va_list ap) {
    Source s = {from, NULL, 0};
    va_list copy;
    va_copy(copy, ap);
    int n = scan(&s, format, &copy);
    va_end(copy);
    return n;
}

int sscanf(const char *from, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    int n = vsscanf(from, format, ap);
    va_end(ap);
    return n;
}

int fscanf(FILE *f, const char *format, ...) {
    Source s = {NULL, f, 0};
    va_list ap;
    va_start(ap, format);
    int n = scan(&s, format, &ap);
    va_end(ap);
    return n;
}

/* ---------------------------------------------------------------- time */

i64 time(i64 *out) {
    i64 t = (i64)time_now();
    if (out) *out = t;
    return t;
}
long clock(void) { return (long)uptime_ms(); }
unsigned sleep(unsigned seconds) {
    sleep_ms((u64)seconds * 1000);
    return 0;
}
int usleep(unsigned microseconds) {
    sleep_until_us(time_us() + microseconds);
    return 0;
}
