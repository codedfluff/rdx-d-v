/* The shell's memory and texts that grow. (Included from sh.c.) */

/* Memory that is given back all at once: what a line was read into, or what
   a command was worked out from. */
typedef struct Chunk {
    struct Chunk *before;
    size_t used, room;
    char bytes[];
} Chunk;

typedef struct {
    Chunk *last;
} Arena;

static Arena temp; /* what one command needs while it runs */

static void out_of_memory(void) {
    printf("sh: out of memory\n");
    exit(2);
}

static void *take(Arena *a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!a->last || a->last->used + n > a->last->room) {
        size_t room = n > 8000 ? n : 8000;
        Chunk *c = malloc(sizeof(Chunk) + room + 16);
        if (!c) out_of_memory();
        c->before = a->last;
        c->used = 0;
        c->room = room;
        a->last = c;
    }
    void *p = a->last->bytes + a->last->used;
    a->last->used += n;
    memset(p, 0, n);
    return p;
}

typedef struct {
    Chunk *last;
    size_t used;
} Mark;

static Mark mark_of(Arena *a) { return (Mark){a->last, a->last ? a->last->used : 0}; }

static void back_to(Arena *a, Mark m) {
    while (a->last != m.last) {
        Chunk *c = a->last;
        a->last = c->before;
        free(c);
    }
    if (a->last) a->last->used = m.used;
}

static char *take_text(Arena *a, const char *s, size_t n) {
    char *p = take(a, n + 1);
    memcpy(p, s, n);
    return p;
}

static char *keep_text(const char *s) {
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (!p) out_of_memory();
    memcpy(p, s, n + 1);
    return p;
}

/* A text that grows. (malloc'd: text_free when done.) */
typedef struct {
    char *s;
    size_t n, room;
} Text;

static void text_add(Text *t, const char *s, size_t n) {
    if (t->n + n + 1 > t->room) {
        size_t room = t->room ? t->room * 2 : 64;
        while (room < t->n + n + 1) room *= 2;
        char *p = realloc(t->s, room);
        if (!p) out_of_memory();
        t->s = p;
        t->room = room;
    }
    memcpy(t->s + t->n, s, n);
    t->n += n;
    t->s[t->n] = 0;
}

static void text_put(Text *t, const char *s) { text_add(t, s, strlen(s)); }
static void text_char(Text *t, char c) { text_add(t, &c, 1); }

static void text_free(Text *t) {
    free(t->s);
    *t = (Text){0};
}

static void text_number(Text *t, i64 v) {
    char digits[24];
    snprintf(digits, sizeof(digits), "%lld", v);
    text_put(t, digits);
}

/* As one word that stands for exactly this: 'it'\''s'. */
static void text_quoted(Text *t, const char *s) {
    int plain = *s != 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("_-./,+@%", *p))) plain = 0;
    if (plain) {
        text_put(t, s);
        return;
    }
    text_char(t, '\'');
    for (; *s; s++) {
        if (*s == '\'') text_put(t, "'\\''");
        else text_char(t, *s);
    }
    text_char(t, '\'');
}

static int starts_with(const char *text, const char *prefix) { return strncmp(text, prefix, strlen(prefix)) == 0; }

static int ends_with(const char *text, const char *suffix) {
    size_t n = strlen(text), m = strlen(suffix);
    return n >= m && strcmp(text + n - m, suffix) == 0;
}

static int name_start(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int digit(int c) { return c >= '0' && c <= '9'; }
static int name_char(int c) { return name_start(c) || digit(c); }

/* How many characters at the start of s are a variable's name. */
static size_t name_length(const char *s) {
    size_t n = 0;
    if (name_start(s[0]))
        while (name_char(s[n])) n++;
    return n;
}
