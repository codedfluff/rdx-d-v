/* What words stand for: variables, commands, sums, file names.
   (Included from sh.c.) */

/* A word being worked out. Each character carries where it came from. */
enum { LITERAL = 'l', QUOTED = 'q', VALUE = 'v', BREAK = 'b', EMPTY = 'e' };
/* LITERAL: typed without quotes. QUOTED: means only itself. VALUE: from $x
   without quotes, so it is cut at spaces. BREAK: between "$@"s. EMPTY: there
   were quotes here, so there is a word even with nothing in it. */

typedef struct {
    Text text, mark;
    int none;   /* "$@" without arguments was in it */
} Letters;

static int expand_failed;       /* ${x?...}, a sum that makes no sense: the command does not run */
static int last_substitution;   /* exit code of the last $(...), or -1 */

static char *run_substitution(const char *source);
static i64 sum(const char *text);

static void put_letter(Letters *l, char c, char mark) {
    text_char(&l->text, c);
    text_char(&l->mark, mark);
}

static void put_letters(Letters *l, const char *s, char mark) {
    for (; *s; s++) put_letter(l, *s, mark);
}

static void letters_free(Letters *l) {
    text_free(&l->text);
    text_free(&l->mark);
}

/* ---------------------------------------------------------------- patterns */

static int in_class(const char *name, size_t n, int c) {
    static const char *const NAMES[] = {"alpha", "digit", "alnum", "upper", "lower", "space", "blank", "punct", "xdigit", "print", "graph", "cntrl"};
    int upper = c >= 'A' && c <= 'Z', lower = c >= 'a' && c <= 'z', number = digit(c), seen = c > 32 && c < 127;
    int is[] = {upper || lower, number, upper || lower || number, upper, lower, c == ' ' || (c >= 9 && c <= 13), c == ' ' || c == '\t', seen && !(upper || lower || number),
                number || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'), c >= 32 && c < 127, seen, c < 32 || c == 127};
    if (c >= 128) { /* (letters of other alphabets) */
        unsigned code = (unsigned)c;
        is[0] = is[2] = utf8_letter(code);
        is[3] = utf8_lower(code) != code;
        is[4] = utf8_upper(code) != code;
        is[9] = is[10] = c > 0xA0;
    }
    for (int i = 0; i < 12; i++)
        if (strlen(NAMES[i]) == n && !strncmp(NAMES[i], name, n)) return is[i];
    return 0;
}

/* The [set] at p: its end, and whether c is in it. NULL: it has no end. */
static const char *match_set(const char *p, unsigned c, int *in) {
    int not = p[1] == '!' || p[1] == '^', found = 0;
    const char *q = p + 1 + not;
    for (int first = 1; first || *q != ']'; first = 0) {
        if (!*q) return NULL;
        if (q[0] == '[' && q[1] == ':') {
            const char *end = strstr(q + 2, ":]");
            if (end) {
                found |= in_class(q + 2, (size_t)(end - q - 2), (int)c);
                q = end + 2;
                continue;
            }
        }
        if (*q == '\\' && q[1]) q++;
        unsigned low, high;
        q += utf8_get(q, -1, &low);
        high = low;
        if (q[0] == '-' && q[1] && q[1] != ']') {
            q++;
            if (*q == '\\' && q[1]) q++;
            q += utf8_get(q, -1, &high);
        }
        found |= c >= low && c <= high;
    }
    *in = found != not;
    return q + 1;
}

/* Does the whole of s fit the pattern (* ? [set], \ before what means only
   itself)? */
static int matches(const char *p, const char *s) {
    const char *star = NULL, *from = NULL;
    for (;;) {
        if (*p == '*') {
            star = ++p;
            from = s;
            continue;
        }
        int ok = 0;
        const char *next = p + 1;
        unsigned c = 0;
        int size = *s ? utf8_get(s, -1, &c) : 1; /* (one step is one character) */
        if (*s) {
            if (*p == '?') ok = 1;
            else if (*p == '[') {
                const char *end = match_set(p, c, &ok);
                if (end) next = end;
                else ok = *s == '[';
            } else {
                if (*p == '\\' && p[1]) p++, next++;
                ok = *p && *p == *s;
                size = 1;
            }
            if (ok) {
                p = next;
                s += size;
                continue;
            }
        } else if (!*p) return 1;
        if (!star || !*from) return 0;
        p = star;
        from += utf8_get(from, -1, &c);
        s = from;
    }
}

/* The letters as a pattern: quoted ones mean only themselves. */
static char *to_pattern(const Letters *l, size_t from, size_t to) {
    char *p = take(&temp, 2 * (to - from) + 1), *q = p;
    for (size_t i = from; i < to; i++) {
        if (l->mark.s[i] == EMPTY || l->mark.s[i] == BREAK) continue;
        if (l->mark.s[i] == QUOTED && strchr("*?[]\\-!^", l->text.s[i])) *q++ = '\\';
        else if (l->mark.s[i] == VALUE && l->text.s[i] == '\\') *q++ = '\\';
        *q++ = l->text.s[i];
    }
    return p;
}

/* ---------------------------------------------------------------- $... */

static void expand_letters(Letters *l, const char *raw, char literal, int in_double);

/* A word inside ${...}, as text, or as a pattern. */
static char *inner(const char *raw, int pattern) {
    Letters l = {0};
    expand_letters(&l, raw, LITERAL, 0);
    char *result;
    if (pattern) {
        result = to_pattern(&l, 0, l.text.n);
    } else {
        result = take(&temp, l.text.n + 1);
        size_t n = 0;
        for (size_t i = 0; i < l.text.n; i++) {
            if (l.mark.s[i] == BREAK) result[n++] = ' ';
            else if (l.mark.s[i] != EMPTY) result[n++] = l.text.s[i];
        }
    }
    letters_free(&l);
    return result;
}

static char *number_text(i64 v) {
    char *t = take(&temp, 24);
    snprintf(t, 24, "%lld", v);
    return t;
}

static char *joined_params(const char *with, size_t n) {
    Text t = {0};
    for (int i = 0; i < param_count; i++) {
        if (i) text_add(&t, with, n);
        text_put(&t, params[i]);
    }
    char *result = take_text(&temp, t.s ? t.s : "", t.n);
    text_free(&t);
    return result;
}

/* The value of $name, $1, $?...; NULL if it is not set. */
static const char *value_of(const char *name) {
    if (digit(name[0])) {
        int n = atoi(name);
        return n == 0 ? shell_name : n <= param_count ? params[n - 1] : NULL;
    }
    switch (name[0]) {
    case '?': return number_text(last_status);
    case '#': return number_text(param_count);
    case '$': return number_text(shell_pid);
    case '!': return last_background ? number_text(last_background) : NULL;
    case '-': {
        char *t = take(&temp, 16);
        int n = 0;
        for (int i = 0; OPTIONS[i].name; i++)
            if (OPTIONS[i].letter && *OPTIONS[i].on) t[n++] = OPTIONS[i].letter;
        return t;
    }
    case '@':
    case '*': {
        const char *ifs = get_var("IFS");
        return param_count ? joined_params(ifs && name[0] == '*' ? ifs : " ", ifs && name[0] == '*' && !*ifs ? 0 : 1) : NULL;
    }
    }
    if (!strcmp(name, "RANDOM")) {
        unsigned short r;
        getrandom(&r, sizeof(r));
        return number_text(r & 32767);
    }
    return get_var(name);
}

static void put_value(Letters *l, const char *name, const char *value, int in_double) {
    if (name[0] == '@' && !name[1] && value == NULL && in_double) l->none = 1;
    if (!value) return;
    if (name[0] == '@' || (name[0] == '*' && !in_double)) {
        for (int i = 0; i < param_count; i++) {
            if (i) put_letter(l, ' ', BREAK);
            if (in_double) put_letter(l, 0 + '.', EMPTY);
            put_letters(l, params[i], in_double ? QUOTED : VALUE);
        }
        return;
    }
    put_letters(l, value, in_double ? QUOTED : VALUE);
}

/* Cut what fits the pattern off the front or the back: the shortest piece
   that does, or the longest. */
static char *cut(const char *value, const char *pattern, int back, int longest) {
    size_t n = strlen(value);
    char *copy = take_text(&temp, value, n);
    for (size_t k = 0; k <= n; k++) {
        size_t piece = longest ? n - k : k;
        if ((value[back ? n - piece : piece] & 0xC0) == 0x80) continue; /* (inside a letter) */
        if (back) {
            if (matches(pattern, value + n - piece)) {
                copy[n - piece] = 0;
                return copy;
            }
        } else {
            char kept = copy[piece];
            copy[piece] = 0;
            int fits = matches(pattern, copy);
            copy[piece] = kept;
            if (fits) return copy + piece;
        }
    }
    return copy;
}

/* ${x/pattern/new} */
static char *exchanged(const char *value, const char *pattern, const char *with, int all, int where) {
    Text t = {0};
    size_t n = strlen(value), at = 0;
    char *copy = take_text(&temp, value, n);
    int done = !*pattern;
    while (at < n || (at == 0 && n == 0)) {
        size_t length = 0;
        int fits = 0;
        if (!done && (where != '#' || at == 0))
            for (size_t k = n - at; k > 0 && !fits; k--) {
                if (where == '%' && at + k != n) break;
                if ((copy[at + k] & 0xC0) == 0x80) continue;
                char kept = copy[at + k];
                copy[at + k] = 0;
                fits = matches(pattern, copy + at);
                copy[at + k] = kept;
                length = k;
            }
        if (fits) {
            text_put(&t, with);
            at += length;
            done = !all;
        } else if (at < n) {
            do text_char(&t, value[at++]);
            while ((value[at] & 0xC0) == 0x80);
        } else break;
    }
    char *result = take_text(&temp, t.s ? t.s : "", t.n);
    text_free(&t);
    return result;
}

/* Where `c` is in s, not counting what is in quotes or brackets; or its end. */
static const char *find_plain(const char *s, char c) {
    Parser p = {.arena = &temp, .s = s, .line = 1};
    size_t at = 0;
    while (s[at] && s[at] != c) {
        if (s[at] == '\\' && s[at + 1]) at += 2;
        else if (s[at] == '\'') at = after_single(&p, at + 1);
        else if (s[at] == '"') at = after_double(&p, at + 1);
        else if (s[at] == '$') at = after_dollar(&p, at + 1);
        else if (s[at] == '`') at = after_backquote(&p, at + 1);
        else at++;
    }
    return s + at;
}

/* The inside of ${...}. */
static void expand_brace(Letters *l, const char *in, char literal, int in_double) {
    int length_of = 0;
    if (*in == '#' && in[1] && !strchr(":-=?+#%", in[1])) length_of = 1, in++;
    size_t n = name_length(in);
    if (!n && digit(*in))
        while (digit(in[n])) n++;
    if (!n && *in && strchr("@*#?$!-", *in)) n = 1;
    char *name = take_text(&temp, in, n);
    const char *op = in + n;
    if (!n || (length_of && *op)) {
        complain("${%s}: this makes no sense", in);
        expand_failed = 1;
        return;
    }
    const char *value = value_of(name);
    if (length_of) {
        if (name[0] == '@' || name[0] == '*') value = number_text(param_count);
        else {
            i64 count = 0;
            for (const char *s = value ? value : ""; *s; s++) count += (*s & 0xC0) != 0x80; /* (letters, not bytes) */
            value = number_text(count);
        }
        put_letters(l, value, in_double ? QUOTED : VALUE);
        return;
    }
    int colon = *op == ':' && op[1] && strchr("-=?+", op[1]);
    if (colon) op++;
    int missing = !value || (colon && !*value);
    switch (*op) {
    case 0:
        if (!value && option.nounset && name[0] != '@' && name[0] != '*') {
            complain("%s: not set", name);
            expand_failed = 2;
            return;
        }
        put_value(l, name, value, in_double);
        return;
    case '-':
        if (missing) expand_letters(l, op + 1, literal == LITERAL ? VALUE : literal, in_double);
        else put_value(l, name, value, in_double);
        return;
    case '+':
        if (!missing) expand_letters(l, op + 1, literal == LITERAL ? VALUE : literal, in_double);
        return;
    case '=':
        if (missing) {
            value = inner(op + 1, 0);
            if (!name_start(name[0]) || set_var(name, value) != 0) {
                expand_failed = 1;
                return;
            }
        }
        put_value(l, name, value, in_double);
        return;
    case '?':
        if (missing) {
            const char *why = inner(op + 1, 0);
            complain("%s: %s", name, *why ? why : "not set");
            expand_failed = 2;
            return;
        }
        put_value(l, name, value, in_double);
        return;
    }
    if (!value) {
        if (option.nounset) {
            complain("%s: not set", name);
            expand_failed = 2;
            return;
        }
        value = "";
    }
    char *result = NULL;
    if (*op == '#' || *op == '%') {
        int twice = op[1] == op[0];
        result = cut(value, inner(op + 1 + twice, 1), *op == '%', twice);
    } else if (*op == '/') {
        int all = op[1] == '/', where = op[1] == '#' || op[1] == '%' ? op[1] : 0;
        const char *pattern = op + 1 + (all || where), *slash = find_plain(pattern, '/');
        char *left = take_text(&temp, pattern, (size_t)(slash - pattern));
        result = exchanged(value, inner(left, 1), *slash ? inner(slash + 1, 0) : "", all, where);
    } else if (*op == ':') {
        const char *second = find_plain(op + 1, ':');
        i64 size = text_length(value, -1), from = sum(inner(take_text(&temp, op + 1, (size_t)(second - op - 1)), 0));
        i64 count = *second ? sum(inner(second + 1, 0)) : size;
        if (from < 0) from += size;
        if (from < 0) from = size;
        if (from > size) from = size;
        if (count < 0) count += size - from;
        if (count < 0) count = 0;
        if (count > size - from) count = size - from;
        unsigned code; /* (counted in characters) */
        while (from-- > 0) value += utf8_get(value, -1, &code);
        const char *stop = value;
        while (count-- > 0) stop += utf8_get(stop, -1, &code);
        result = take_text(&temp, value, (size_t)(stop - value));
    } else if ((*op == '^' || *op == ',')) {
        unsigned code;
        i64 n, first = op[1] == op[0] || !*value ? (i64)strlen(value) : utf8_get(value, -1, &code);
        char *changed = text_to_case(value, first, *op == '^', &n);
        if (!changed) return;
        result = take(&temp, (size_t)n + strlen(value + first) + 1);
        strcpy(result, changed);
        strcat(result, value + first);
        free(changed);
    } else {
        complain("${%s}: this makes no sense", in);
        expand_failed = 1;
        return;
    }
    put_letters(l, result, in_double ? QUOTED : VALUE);
}

/* \n and the like, for $'...', printf and echo -e. Puts the character and
   returns how much was read; *stop: \c. */
static size_t escape(const char *s, Text *t, int *stop) {
    static const char FROM[] = "abefnrtv\\'\"?", TO_[] = "\a\b\x1b\f\n\r\t\v\\'\"?";
    if (*s && strchr(FROM, *s)) {
        text_char(t, TO_[strchr(FROM, *s) - FROM]);
        return 1;
    }
    if (*s == 'E') {
        text_char(t, 27);
        return 1;
    }
    if (*s == 'c' && stop) {
        *stop = 1;
        return 1;
    }
    if (*s == 'x' || (*s >= '0' && *s <= '7')) {
        int hex = *s == 'x', v = 0;
        size_t n = (size_t)hex, most = hex ? 3 : *s == '0' ? 4 : 3;
        for (; n < most; n++) {
            int c = tolower(s[n]), d = digit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
            if (d >= (hex ? 16 : 8)) break;
            v = v * (hex ? 16 : 8) + d;
        }
        if (n > (size_t)hex) {
            text_char(t, (char)v);
            return n;
        }
    }
    text_char(t, '\\');
    if (!*s) return 0;
    text_char(t, *s);
    return 1;
}

/* A $ and what follows; returns the place after it. */
static const char *expand_dollar(Letters *l, const char *s, char literal, int in_double) {
    Parser p = {.arena = &temp, .s = s, .line = 1};
    char mark = in_double ? QUOTED : VALUE;
    if (s[1] == '{') {
        const char *end = s + after_dollar(&p, 1);
        expand_brace(l, take_text(&temp, s + 2, (size_t)(end - s - 3)), literal, in_double);
        return end;
    }
    if (s[1] == '(') {
        size_t end = s[2] == '(' ? after_sum(&p, 3) : 0;
        if (end) {
            Letters in = {0};
            expand_letters(&in, take_text(&temp, s + 3, end - 5), QUOTED, 1);
            i64 v = expand_failed ? 0 : sum(in.text.s ? in.text.s : "");
            letters_free(&in);
            put_letters(l, number_text(v), mark);
            return s + end;
        }
        end = after_dollar(&p, 1);
        put_letters(l, run_substitution(take_text(&temp, s + 2, end - 3)), mark);
        return s + end;
    }
    size_t n = name_length(s + 1);
    if (!n && s[1] && (digit(s[1]) || strchr("@*#?$!-", s[1]))) n = 1;
    if (!n) {
        put_letter(l, '$', in_double ? QUOTED : literal);
        return s + 1;
    }
    char *name = take_text(&temp, s + 1, n);
    const char *value = value_of(name);
    if (!value && option.nounset && name[0] != '@' && name[0] != '*') {
        complain("%s: not set", name);
        expand_failed = 2;
    }
    put_value(l, name, value, in_double);
    return s + 1 + n;
}

static const char *expand_backquote(Letters *l, const char *s, int in_double) {
    Text t = {0};
    for (s++; *s && *s != '`'; s++) {
        if (*s == '\\' && s[1] && (strchr("$`\\", s[1]) || (in_double && s[1] == '"'))) s++;
        text_char(&t, *s);
    }
    char *source = take_text(&temp, t.s ? t.s : "", t.n);
    text_free(&t);
    put_letters(l, run_substitution(source), in_double ? QUOTED : VALUE);
    return *s ? s + 1 : s;
}

static const char *home(void) {
    const char *h = get_var("HOME");
    return h && *h ? h : "/";
}

/* The letters a word stands for. in_double: it was found inside "...". */
static void expand_letters(Letters *l, const char *s, char literal, int in_double) {
    int quotes = in_double; /* 2: in quotes that began here */
    while (*s && !expand_failed) {
        char c = *s;
        if (c == '\\') {
            if (s[1] == '\n') s += 2;
            else if (quotes && !(s[1] && strchr("$`\"\\", s[1])) && !(in_double && s[1] == '}')) {
                put_letter(l, '\\', QUOTED);
                s++;
            } else if (!s[1]) {
                put_letter(l, '\\', QUOTED);
                s++;
            } else {
                put_letter(l, s[1], QUOTED);
                s += 2;
            }
        } else if (c == '\'' && !quotes) {
            put_letter(l, '.', EMPTY);
            for (s++; *s && *s != '\''; s++) put_letter(l, *s, QUOTED);
            if (*s) s++;
        } else if (c == '"' && literal != QUOTED) {
            if (in_double) { /* ("${x-"..."}": the quotes only go away) */
                s++;
                continue;
            }
            put_letter(l, '.', EMPTY);
            quotes = quotes ? 0 : 2;
            s++;
        } else if (c == '$' && s[1] == '\'' && !quotes) {
            Text t = {0};
            put_letter(l, '.', EMPTY);
            for (s += 2; *s && *s != '\'';) {
                if (*s == '\\') s += 1 + escape(s + 1, &t, NULL);
                else text_char(&t, *s++);
            }
            if (t.s) put_letters(l, t.s, QUOTED);
            text_free(&t);
            if (*s) s++;
        } else if (c == '$') {
            s = expand_dollar(l, s, literal, quotes != 0);
        } else if (c == '`') {
            s = expand_backquote(l, s, quotes != 0);
        } else {
            put_letter(l, c, quotes ? QUOTED : literal);
            s++;
        }
    }
}

/* ---------------------------------------------------------------- file names */

typedef struct {
    char **names;
    int count, room;
} Names;

static void add_name(Names *n, const char *name) {
    if (n->count == n->room) {
        n->room = n->room ? n->room * 2 : 32;
        n->names = realloc(n->names, (size_t)n->room * sizeof(char *));
        if (!n->names) out_of_memory();
    }
    n->names[n->count++] = keep_text(name);
}

static void sort_names(char **a, int n) {
    if (n < 2) return;
    char *middle = a[n / 2];
    int i = 0, j = n - 1;
    while (i <= j) {
        while (strcmp(a[i], middle) < 0) i++;
        while (strcmp(a[j], middle) > 0) j--;
        if (i <= j) {
            char *swap = a[i];
            a[i++] = a[j];
            a[j--] = swap;
        }
    }
    sort_names(a, j + 1);
    sort_names(a + i, n - i);
}

static int has_pattern(const char *s) {
    for (; *s; s++) {
        if (*s == '\\' && s[1]) s++;
        else if (*s == '*' || *s == '?' || (*s == '[' && strchr(s + 1, ']'))) return 1;
    }
    return 0;
}

static char *without_escapes(const char *s) {
    char *p = take(&temp, strlen(s) + 1), *q = p;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) s++;
        *q++ = *s;
    }
    return p;
}

/* Names that fit `pattern`, a path; `so_far` is the part that is found. */
static void find_names(Names *out, const char *so_far, const char *pattern) {
    char part[256], path[512];
    size_t n = 0;
    while (*pattern == '/') pattern++;
    while (pattern[n] && pattern[n] != '/') n++;
    if (n == 0) {
        add_name(out, so_far);
        return;
    }
    if (n >= sizeof(part)) return;
    memcpy(part, pattern, n);
    part[n] = 0;
    const char *rest = pattern + n, *left = rest;
    while (*left == '/') left++;
    if (!has_pattern(part)) {
        snprintf(path, sizeof(path), "%s%s%s", so_far, without_escapes(part), *rest ? "/" : "");
        if (file_stat(path, NULL, NULL) < 0) return;
        if (*left) find_names(out, path, left);
        else add_name(out, path);
        return;
    }
    char here[256], name[256];
    getcwd(here, sizeof(here));
    if (*so_far && chdir(so_far) != 0) return;
    Names found = {0};
    i64 size;
    for (int i = 0; (size = file_list(i, name, sizeof(name))) != -1; i++) {
        if (name[0] == '.' && part[0] != '.') continue;
        if (!matches(part, name)) continue;
        if (*rest && size != -2 && file_stat(name, NULL, NULL) != 1) continue; /* (a link to a folder will do) */
        add_name(&found, name);
    }
    chdir(here);
    for (int i = 0; i < found.count; i++) {
        snprintf(path, sizeof(path), "%s%s%s", so_far, found.names[i], *rest ? "/" : "");
        if (*left) find_names(out, path, left);
        else add_name(out, path);
        free(found.names[i]);
    }
    free(found.names);
}

/* ---------------------------------------------------------------- words into arguments */

typedef struct {
    char **words;
    int count, room;
} Words;

static void add_field(Words *w, char *word) {
    if (w->count + 1 >= w->room) {
        int room = w->room ? w->room * 2 : 16;
        char **bigger = take(&temp, (size_t)room * sizeof(char *));
        if (w->count) memcpy(bigger, w->words, (size_t)w->count * sizeof(char *));
        w->words = bigger;
        w->room = room;
    }
    w->words[w->count++] = word;
    w->words[w->count] = NULL;
}

/* One argument is done: letters from..to. */
static void finish_field(Words *w, const Letters *l, size_t from, size_t to) {
    int pattern = 0, open = 0; /* (a [ without its ] is none: the command [ is not looked for in the folder) */
    char *word = take(&temp, to - from + 1);
    size_t n = 0;
    for (size_t i = from; i < to; i++) {
        char m = l->mark.s[i];
        if (m == EMPTY) continue;
        word[n++] = l->text.s[i];
        if (m == QUOTED) continue;
        char c = word[n - 1];
        if (c == '[') open = 1;
        pattern |= c == '*' || c == '?' || (c == ']' && open);
    }
    if (pattern && !option.noglob) {
        Names found = {0};
        const char *p = to_pattern(l, from, to);
        find_names(&found, *p == '/' ? "/" : "", p);
        sort_names(found.names, found.count);
        for (int i = 0; i < found.count; i++) {
            add_field(w, take_text(&temp, found.names[i], strlen(found.names[i])));
            free(found.names[i]);
        }
        free(found.names);
        if (found.count) return;
    }
    add_field(w, word);
}

static void split_fields(Words *w, const Letters *l) {
    const char *ifs = get_var("IFS");
    if (!ifs) ifs = " \t\n";
    size_t from = 0, n = l->text.n;
    int have = 0, after_space = 0; /* after_space: a field ended at a space, and a , may still belong to that end */
    int only_empty = 1;
    for (size_t i = 0; i < n; i++) {
        char m = l->mark.s[i], c = l->text.s[i];
        if (m == BREAK) {
            if (have) finish_field(w, l, from, i); /* (an empty one in quotes has its EMPTY) */
            from = i + 1;
            have = after_space = only_empty = 0;
            continue;
        }
        if (m == VALUE && strchr(ifs, c)) {
            int space = c == ' ' || c == '\t' || c == '\n';
            if (have || (!space && !after_space)) {
                finish_field(w, l, from, i);
                after_space = space;
            } else if (!space) {
                after_space = 0;
            }
            have = 0;
            from = i + 1;
            continue;
        }
        if (!have) from = i;
        if (m != EMPTY) only_empty = 0;
        have = 1;
        after_space = 0;
    }
    if (have && !(only_empty && l->none)) finish_field(w, l, from, n);
}

/* a{b,c}d and {1..5}: the words it makes, or 0 if there is nothing of the
   kind in it. */
static int expand_braces(const char *raw, Words *out) {
    const char *open = raw;
    for (;;) {
        open = find_plain(open, '{');
        if (!*open) return 0;
        const char *p = open + 1, *close = NULL;
        const char *commas[64];
        int count = 0, depth = 0;
        while (*p) {
            const char *a = find_plain(p, ','), *b = find_plain(p, '}'), *c = find_plain(p, '{');
            const char *next = a < b ? a : b;
            if (c < next) next = c;
            if (!*next) break;
            if (*next == '{') depth++;
            else if (*next == '}') {
                if (depth-- == 0) {
                    close = next;
                    break;
                }
            } else if (depth == 0 && count < 63) commas[count++] = next;
            p = next + 1;
        }
        if (close) {
            size_t before = (size_t)(open - raw);
            Names parts = {0};
            if (count) {
                commas[count] = close;
                const char *from = open + 1;
                for (int i = 0; i <= count; i++) {
                    add_name(&parts, take_text(&temp, from, (size_t)(commas[i] - from)));
                    from = commas[i] + 1;
                }
            } else {
                char *in = take_text(&temp, open + 1, (size_t)(close - open - 1)), *dots = strstr(in, "..");
                if (dots) {
                    *dots = 0;
                    char *to = dots + 2, *step = strstr(to, "..");
                    if (step) *step = 0, step += 2;
                    i64 by = step ? atoi(step) : 1;
                    if (by < 0) by = -by;
                    if (by == 0) by = 1;
                    int letters = strlen(in) == 1 && strlen(to) == 1 && !digit(*in) && !digit(*to);
                    int numbers = (digit(*in) || *in == '-') && (digit(*to) || *to == '-');
                    if (letters || numbers) {
                        i64 a = letters ? *in : atoi(in), b = letters ? *to : atoi(to);
                        int wide = numbers && ((in[0] == '0' && in[1]) || (to[0] == '0' && to[1])) ? (int)(strlen(in) > strlen(to) ? strlen(in) : strlen(to)) : 0;
                        for (i64 v = a, k = 0; (a <= b ? v <= b : v >= b) && k < 100000; v += a <= b ? by : -by, k++) {
                            char text[40];
                            if (letters) snprintf(text, sizeof(text), "%c", (int)v);
                            else snprintf(text, sizeof(text), "%0*lld", wide, v);
                            add_name(&parts, text);
                        }
                    }
                }
            }
            if (parts.count) {
                for (int i = 0; i < parts.count; i++) {
                    Text t = {0};
                    text_add(&t, raw, before);
                    text_put(&t, parts.names[i]);
                    text_put(&t, close + 1);
                    char *word = take_text(&temp, t.s, t.n);
                    text_free(&t);
                    if (!expand_braces(word, out)) add_field(out, word);
                    free(parts.names[i]);
                }
                free(parts.names);
                return 1;
            }
        }
        open++;
    }
}

/* ~ or ~/x at the start of a word (in an assignment also after a :). */
static const char *put_tilde(Letters *l, const char *raw) {
    if (*raw != '~' || (raw[1] && raw[1] != '/' && raw[1] != ':')) return raw;
    const char *h = home();
    if (!(raw[1] == '/' && !strcmp(h, "/"))) put_letters(l, h, QUOTED);
    return raw + 1;
}

static void expand_word(Words *w, const char *raw) {
    Letters l = {0};
    raw = put_tilde(&l, raw);
    expand_letters(&l, raw, LITERAL, 0);
    if (!expand_failed) split_fields(w, &l);
    letters_free(&l);
}

static Words expand_words(char **raws, int count) {
    Words w = {0};
    add_field(&w, NULL);
    w.count = 0;
    for (int i = 0; i < count && !expand_failed; i++) {
        Words several = {0};
        if (strchr(raws[i], '{') && expand_braces(raws[i], &several)) {
            for (int k = 0; k < several.count; k++) expand_word(&w, several.words[k]);
        } else {
            expand_word(&w, raws[i]);
        }
    }
    return w;
}

/* A word that stays one word: the value in x=..., a file after >, the word
   after case. */
static char *expand_one(const char *raw, int assignment) {
    Letters l = {0};
    raw = put_tilde(&l, raw);
    if (assignment) {
        for (const char *next; *(next = find_plain(raw, ':')) && next[1] == '~';) {
            expand_letters(&l, take_text(&temp, raw, (size_t)(next + 1 - raw)), LITERAL, 0);
            raw = put_tilde(&l, next + 1);
            if (raw == next + 1) break;
        }
    }
    expand_letters(&l, raw, LITERAL, 0);
    char *word = take(&temp, l.text.n + 1);
    size_t n = 0;
    for (size_t i = 0; i < l.text.n; i++) {
        if (l.mark.s[i] == EMPTY) continue;
        word[n++] = l.text.s[i];
    }
    letters_free(&l);
    return word;
}

static char *expand_pattern(const char *raw) {
    Letters l = {0};
    raw = put_tilde(&l, raw);
    expand_letters(&l, raw, LITERAL, 0);
    char *p = to_pattern(&l, 0, l.text.n);
    letters_free(&l);
    return p;
}

/* ---------------------------------------------------------------- sums: $((...)) */

typedef struct {
    const char *s;
    int skip;     /* the side of && || ?: that does not count */
    int failed;
} Sum;

static i64 sum_comma(Sum *e);
static i64 sum_assign(Sum *e);

static void sum_space(Sum *e) {
    while (*e->s == ' ' || *e->s == '\t' || *e->s == '\n' || *e->s == '\r') e->s++;
}

static void sum_wrong(Sum *e, const char *why) {
    if (!e->failed) complain("%s in a sum", why);
    e->failed = 1;
}

static int sum_op(Sum *e, const char *op) {
    sum_space(e);
    if (!starts_with(e->s, op)) return 0;
    e->s += strlen(op);
    return 1;
}

static i64 sum_variable(Sum *e, const char *name) {
    const char *value = value_of(name);
    if (!value || !*value) {
        if (!value && option.nounset && !e->skip) {
            complain("%s: not set", name);
            e->failed = 1;
            expand_failed = 2;
        }
        return 0;
    }
    static int depth;
    if (depth > 20) {
        sum_wrong(e, "a variable that leads to itself");
        return 0;
    }
    depth++;
    Sum inside = {.s = value, .skip = e->skip};
    i64 v = sum_comma(&inside);
    sum_space(&inside);
    if (*inside.s) sum_wrong(&inside, "something that is not a number");
    e->failed |= inside.failed;
    depth--;
    return v;
}

static void sum_store(Sum *e, const char *name, i64 v) {
    if (!e->skip && !e->failed && set_var(name, number_text(v)) != 0) e->failed = 1;
}

static i64 sum_value(Sum *e) {
    sum_space(e);
    if (sum_op(e, "(")) {
        i64 v = sum_comma(e);
        if (!sum_op(e, ")")) sum_wrong(e, "a ( without its )");
        return v;
    }
    if (starts_with(e->s, "++") || starts_with(e->s, "--")) {
        int by = *e->s == '+' ? 1 : -1;
        const char *after = e->s + 2;
        while (*after == ' ') after++;
        size_t n = name_length(after);
        if (n) {
            char *name = take_text(&temp, after, n);
            e->s = after + n;
            i64 v = sum_variable(e, name) + by;
            sum_store(e, name, v);
            return v;
        }
    }
    if (sum_op(e, "-")) return (i64)(0 - (u64)sum_value(e));
    if (sum_op(e, "+")) return sum_value(e);
    if (sum_op(e, "~")) return ~sum_value(e);
    if (*e->s == '!' && e->s[1] != '=') {
        e->s++;
        return !sum_value(e);
    }
    if (digit(*e->s)) {
        int base = 10;
        u64 v = 0;
        if (*e->s == '0') {
            base = 8;
            if (e->s[1] == 'x' || e->s[1] == 'X') base = 16, e->s += 2;
        }
        for (;; e->s++) {
            int c = tolower(*e->s), d = digit(c) ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : 99;
            if (d >= base) {
                if (*e->s == '#' && base == 10 && v >= 2 && v <= 36) { /* 2#1011 */
                    base = (int)v;
                    v = 0;
                    continue;
                }
                break;
            }
            v = v * (u64)base + (u64)d;
        }
        if (name_char(*e->s)) sum_wrong(e, "something that is not a number");
        return (i64)v;
    }
    size_t n = name_length(e->s);
    if (n) {
        char *name = take_text(&temp, e->s, n);
        e->s += n;
        i64 v = sum_variable(e, name);
        sum_space(e);
        if (starts_with(e->s, "++") || starts_with(e->s, "--")) {
            sum_store(e, name, v + (*e->s == '+' ? 1 : -1));
            e->s += 2;
        }
        return v;
    }
    sum_wrong(e, *e->s ? "something unexpected" : "a number missing");
    return 0;
}

static i64 sum_power(Sum *e) {
    i64 v = sum_value(e);
    if (!sum_op(e, "**")) return v;
    i64 by = sum_power(e);
    u64 r = 1, b = (u64)v;
    if (by < 0) sum_wrong(e, "a power below 0");
    for (; by > 0; by >>= 1, b *= b)
        if (by & 1) r *= b;
    return (i64)r;
}

static const struct {
    const char *op;
    int level;
} BINARY[] = {{"||", 1}, {"&&", 2}, {"|", 3}, {"^", 4}, {"&", 5}, {"==", 6}, {"!=", 6}, {"<=", 7}, {">=", 7}, {"<<", 8}, {">>", 8}, {"<", 7}, {">", 7},
              {"+", 9}, {"-", 9}, {"*", 10}, {"/", 10}, {"%", 10}};

static i64 sum_binary(Sum *e, int level) {
    i64 a = sum_power(e);
    for (;;) {
        sum_space(e);
        int k = 0, count = (int)(sizeof(BINARY) / sizeof(BINARY[0]));
        while (k < count && !starts_with(e->s, BINARY[k].op)) k++;
        if (k == count || BINARY[k].level < level || e->failed) return a;
        const char *op = BINARY[k].op;
        size_t n = strlen(op);
        if (e->s[n] == '=' && level > 0 && BINARY[k].level != 6 && BINARY[k].level != 7 && BINARY[k].level > 2) return a; /* (x += 1) */
        e->s += n;
        int skip = e->skip;
        if ((op[0] == '|' && op[1] == '|' && a) || (op[0] == '&' && op[1] == '&' && !a)) e->skip = 1;
        i64 b = sum_binary(e, BINARY[k].level + 1);
        e->skip = skip;
        u64 x = (u64)a, y = (u64)b;
        if ((*op == '/' || *op == '%') && b == 0) {
            if (!e->skip) sum_wrong(e, "a division by zero");
            b = 1;
        }
        switch (*op) {
        case '|': a = op[1] ? a || b : a | b; break;
        case '&': a = op[1] ? a && b : a & b; break;
        case '^': a ^= b; break;
        case '=': a = a == b; break;
        case '!': a = a != b; break;
        case '<': a = op[1] == '=' ? a <= b : op[1] ? (i64)(x << (y & 63)) : a < b; break;
        case '>': a = op[1] == '=' ? a >= b : op[1] ? a >> (y & 63) : a > b; break;
        case '+': a = (i64)(x + y); break;
        case '-': a = (i64)(x - y); break;
        case '*': a = (i64)(x * y); break;
        case '/': a = b == -1 ? (i64)(0 - x) : a / b; break;
        case '%': a = b == -1 ? 0 : a % b; break;
        }
    }
}

static i64 sum_choice(Sum *e) {
    i64 v = sum_binary(e, 1);
    if (!sum_op(e, "?")) return v;
    int skip = e->skip;
    e->skip = skip || !v;
    i64 a = sum_assign(e);
    if (!sum_op(e, ":")) sum_wrong(e, "a ? without its :");
    e->skip = skip || v;
    i64 b = sum_choice(e);
    e->skip = skip;
    return v ? a : b;
}

static i64 sum_assign(Sum *e) {
    static const char *const OPS[] = {"=", "+=", "-=", "*=", "/=", "%=", "<<=", ">>=", "&=", "|=", "^=", NULL};
    sum_space(e);
    size_t n = name_length(e->s);
    if (n) {
        const char *after = e->s + n;
        while (*after == ' ' || *after == '\t') after++;
        for (int i = 0; OPS[i]; i++) {
            size_t k = strlen(OPS[i]);
            if (strncmp(after, OPS[i], k) || (i == 0 && after[1] == '=')) continue;
            char *name = take_text(&temp, e->s, n);
            e->s = after + k;
            i64 b = sum_assign(e);
            if (i) {
                i64 a = sum_variable(e, name);
                if ((i == 4 || i == 5) && b == 0) {
                    if (!e->skip) sum_wrong(e, "a division by zero");
                    b = 1;
                }
                i64 r[] = {b, (i64)((u64)a + (u64)b), (i64)((u64)a - (u64)b), (i64)((u64)a * (u64)b), b == -1 ? (i64)(0 - (u64)a) : a / (b ? b : 1), b == -1 ? 0 : a % (b ? b : 1),
                           (i64)((u64)a << (b & 63)), a >> (b & 63), a & b, a | b, a ^ b};
                b = r[i];
            }
            sum_store(e, name, b);
            return b;
        }
    }
    return sum_choice(e);
}

static i64 sum_comma(Sum *e) {
    i64 v = sum_assign(e);
    while (sum_op(e, ",")) v = sum_assign(e);
    return v;
}

static i64 sum(const char *text) {
    Sum e = {.s = text};
    sum_space(&e);
    if (!*e.s) return 0;
    i64 v = sum_comma(&e);
    sum_space(&e);
    if (*e.s && !e.failed) sum_wrong(&e, "something unexpected");
    if (e.failed && !expand_failed) expand_failed = 1;
    return v;
}
