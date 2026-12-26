/* From text to commands. (Included from sh.c.)

   Words are kept as they were typed, quotes and all: what they stand for is
   worked out each time the command runs (expand.c). */

enum { SIMPLE, PIPELINE, AND, OR, NOT, LIST, SUBSHELL, GROUP, IF, FOR, WHILE, UNTIL, CASE, CLAUSE, FUNCTION, AS_TYPED };
enum { TO, ONTO, FROM, BOTH, SAME, HERE, HERE_WHOLE }; /* > >> < <> >&n/<&n <<< and a here-document */

typedef struct Redirect {
    int fd, kind;
    char *word;
    struct Redirect *next;
} Redirect;

typedef struct Node {
    int kind;
    int background;         /* in a LIST: & after it */
    int line;
    struct Node *a, *b, *c; /* if a then b else c; while a do b; ... */
    struct Node *next;      /* in a LIST, a PIPELINE or a CASE */
    char *name;             /* for NAME, a function's name, case WORD */
    char **words, **assigns;
    int count, assign_count; /* (count -1: for NAME without `in`) */
    Redirect *redirects;
} Node;

typedef struct Alias {
    char *name, *text;
    struct Alias *next;
} Alias;
static Alias *aliases;

enum { END, WORD, NEWLINE, OPERATOR };

typedef struct Pending {
    Redirect *redirect;
    char *end;
    int quoted, tabs;
    struct Pending *next;
} Pending;

typedef struct {
    Arena *arena;
    const char *s;     /* all of it */
    size_t at;
    int line;
    int kind;          /* the token that comes next */
    char *word;        /* a WORD, as typed */
    char op[5];
    int number;        /* 2 in 2>file; -1: none */
    size_t start;      /* where the token began */
    int have;          /* has the next token been read? */
    int inside;        /* reading $(...) only to find its end */
    int more;          /* it stopped because the text did: more may follow */
    char *problem;
    Pending *pending;
    struct {
        const char *name;
        size_t left;   /* the alias's text lasts until this much is left */
    } used[16];
    int used_count;
} Parser;

static Node *parse_list(Parser *p, const char *const *until);
static void unparse(Text *t, const Node *n);

static void wrong(Parser *p, const char *what) {
    if (p->problem) return;
    p->problem = take_text(p->arena, what, strlen(what));
}

static void ended(Parser *p, const char *what) {
    if (!p->problem) p->more = 1;
    wrong(p, what);
}

/* `at` is just after an opening quote or bracket; these return the place just
   after the closing one. */
static size_t after_double(Parser *p, size_t at);
static size_t after_dollar(Parser *p, size_t at);

static size_t after_single(Parser *p, size_t at) {
    for (; p->s[at]; at++)
        if (p->s[at] == '\'') return at + 1;
    ended(p, "a ' without its other half");
    return at;
}

static size_t after_backquote(Parser *p, size_t at) {
    for (; p->s[at]; at++) {
        if (p->s[at] == '\\' && p->s[at + 1]) at++;
        else if (p->s[at] == '`') return at + 1;
    }
    ended(p, "a ` without its other half");
    return at;
}

static size_t after_double(Parser *p, size_t at) {
    while (p->s[at]) {
        char c = p->s[at];
        if (c == '"') return at + 1;
        if (c == '\\' && p->s[at + 1]) at += 2;
        else if (c == '$') at = after_dollar(p, at + 1);
        else if (c == '`') at = after_backquote(p, at + 1);
        else at++;
    }
    ended(p, "a \" without its other half");
    return at;
}

/* ${...}: up to the } that is not quoted. */
static size_t after_brace(Parser *p, size_t at) {
    while (p->s[at]) {
        char c = p->s[at];
        if (c == '}') return at + 1;
        if (c == '\\' && p->s[at + 1]) at += 2;
        else if (c == '\'') at = after_single(p, at + 1);
        else if (c == '"') at = after_double(p, at + 1);
        else if (c == '$') at = after_dollar(p, at + 1);
        else if (c == '`') at = after_backquote(p, at + 1);
        else at++;
    }
    ended(p, "a ${ without its }");
    return at;
}

/* $((...)), or 0 if it is not one after all. */
static size_t after_sum(Parser *p, size_t at) {
    int depth = 0;
    for (; p->s[at]; at++) {
        if (p->s[at] == '(') depth++;
        else if (p->s[at] == ')') {
            if (depth-- == 0) return p->s[at + 1] == ')' ? at + 2 : 0;
        }
    }
    return 0;
}

static size_t after_command(Parser *p, size_t at) {
    static const char *const CLOSE[] = {")", NULL};
    Arena own = {0};
    Parser q = {.arena = &own, .s = p->s, .at = at, .line = p->line, .inside = 1};
    parse_list(&q, CLOSE);
    if (!q.problem && !(q.kind == OPERATOR && !strcmp(q.op, ")"))) ended(&q, "a $( without its )");
    if (q.problem) {
        p->more |= q.more && !p->problem;
        wrong(p, q.problem);
    }
    at = q.at;
    back_to(&own, (Mark){0});
    return at;
}

/* $'...', with \n and the like in it. */
static size_t after_escaped(Parser *p, size_t at) {
    for (; p->s[at]; at++) {
        if (p->s[at] == '\\' && p->s[at + 1]) at++;
        else if (p->s[at] == '\'') return at + 1;
    }
    ended(p, "a $' without its other half");
    return at;
}

/* `at` is just after a $. */
static size_t after_dollar(Parser *p, size_t at) {
    if (p->s[at] == '{') return after_brace(p, at + 1);
    if (p->s[at] == '(' && p->s[at + 1] == '(') {
        size_t end = after_sum(p, at + 2);
        if (end) return end;
    }
    if (p->s[at] == '(') return after_command(p, at + 1);
    return at;
}

static void read_here_documents(Parser *p) {
    for (Pending *h = p->pending; h; h = h->next) {
        Text body = {0};
        int done = 0;
        while (p->s[p->at] && !done) {
            const char *line = p->s + p->at, *end = strchr(line, '\n');
            size_t n = end ? (size_t)(end - line) : strlen(line);
            p->at += n + (end != NULL);
            p->line++;
            while (h->tabs && n && *line == '\t') line++, n--;
            if (n == strlen(h->end) && !memcmp(line, h->end, n)) {
                done = 1;
                break;
            }
            text_add(&body, line, n);
            text_char(&body, '\n');
        }
        if (!done) ended(p, "a here-document without its end");
        /* Kept as a word in quotes that stands for the same. */
        Text word = {0};
        if (h->quoted) {
            text_char(&word, '\'');
            for (size_t i = 0; i < body.n; i++) {
                if (body.s[i] == '\'') text_put(&word, "'\\''");
                else text_char(&word, body.s[i]);
            }
            text_char(&word, '\'');
        } else {
            text_char(&word, '"');
            for (size_t i = 0; i < body.n; i++) {
                if (body.s[i] == '"') text_put(&word, "\\\"");
                else if (body.s[i] == '\\' && body.s[i + 1] == '"') text_put(&word, "\\\\");
                else if (body.s[i] == '\\' && body.s[i + 1]) {
                    text_add(&word, body.s + i, 2);
                    i++;
                } else if (body.s[i] == '$') { /* (as it is: quotes in it are its own) */
                    Parser q = {.arena = p->arena, .s = body.s, .line = p->line};
                    size_t end = after_dollar(&q, i + 1);
                    text_add(&word, body.s + i, end - i);
                    i = end - 1;
                } else text_char(&word, body.s[i]);
            }
            text_char(&word, '"');
        }
        h->redirect->word = take_text(p->arena, word.s, word.n);
        text_free(&word);
        text_free(&body);
    }
    p->pending = NULL;
}

static void next_token(Parser *p) {
    if (p->have) return;
    p->have = 1;
    p->number = -1;
    p->word = NULL;
    p->op[0] = 0;
    const char *s = p->s;
    for (;;) {
        if (s[p->at] == ' ' || s[p->at] == '\t' || s[p->at] == '\r') p->at++;
        else if (s[p->at] == '\\' && s[p->at + 1] == '\n') p->at += 2, p->line++;
        else if (s[p->at] == '#') while (s[p->at] && s[p->at] != '\n') p->at++;
        else break;
    }
    p->start = p->at;
    char c = s[p->at];
    if (!c) {
        p->kind = END;
        if (p->pending) ended(p, "a here-document without its end");
        return;
    }
    if (c == '\n') {
        p->at++;
        p->line++;
        p->kind = NEWLINE;
        if (p->pending) read_here_documents(p);
        return;
    }
    if (digit(c) && (s[p->at + 1] == '<' || s[p->at + 1] == '>')) {
        p->number = c - '0';
        p->at++;
    }
    static const char *const OPERATORS[] = {"<<<&", "<<<", "<<-", "&>>", "&&", "||", ";;", ";&", "|&", "<<", ">>", "<&", ">&", "<>", ">|", "&>", "&", "|", ";", "<", ">", "(", ")", NULL};
    for (int i = 0; OPERATORS[i]; i++) {
        if (!starts_with(s + p->at, OPERATORS[i])) continue;
        strcpy(p->op, OPERATORS[i]);
        p->at += strlen(OPERATORS[i]);
        p->kind = OPERATOR;
        return;
    }
    p->kind = WORD;
    while (s[p->at] && !strchr(" \t\r\n;&|<>()", s[p->at]) && !p->problem) {
        c = s[p->at];
        if (c == '\\') p->at += s[p->at + 1] ? 2 : 1;
        else if (c == '\'') p->at = after_single(p, p->at + 1);
        else if (c == '"') p->at = after_double(p, p->at + 1);
        else if (c == '$') p->at = s[p->at + 1] == '\'' ? after_escaped(p, p->at + 2) : after_dollar(p, p->at + 1);
        else if (c == '`') p->at = after_backquote(p, p->at + 1);
        else p->at++;
    }
    if (s[p->at - 1] == '\\' && !s[p->at] && (p->at < 2 || s[p->at - 2] != '\\')) ended(p, "a \\ at the end");
    for (size_t i = p->start; i < p->at; i++) p->line += s[i] == '\n';
    p->word = take_text(p->arena, s + p->start, p->at - p->start);
}

static int is_op(Parser *p, const char *op) {
    next_token(p);
    return p->kind == OPERATOR && !strcmp(p->op, op);
}

static int is_word(Parser *p, const char *word) {
    next_token(p);
    return p->kind == WORD && !strcmp(p->word, word);
}

static int take_op(Parser *p, const char *op) {
    if (!is_op(p, op)) return 0;
    p->have = 0;
    return 1;
}

static int take_word(Parser *p, const char *word) {
    if (!is_word(p, word)) return 0;
    p->have = 0;
    return 1;
}

static void unexpected(Parser *p) {
    next_token(p);
    if (p->problem) return;
    if (p->kind == END) {
        ended(p, "the end came too early");
        return;
    }
    char what[80];
    snprintf(what, sizeof(what), "did not expect %s", p->kind == NEWLINE ? "the end of the line" : p->kind == WORD ? p->word : p->op);
    wrong(p, what);
}

static void expect_word(Parser *p, const char *word) {
    if (!take_word(p, word)) unexpected(p);
}

static void skip_newlines(Parser *p) {
    while (next_token(p), p->kind == NEWLINE && !p->problem) p->have = 0;
}

static Node *new_node(Parser *p, int kind) {
    Node *n = take(p->arena, sizeof(Node));
    n->kind = kind;
    n->line = p->line;
    return n;
}

/* A redirection, if one comes next. */
static int parse_redirect(Parser *p, Redirect ***tail) {
    next_token(p);
    if (p->kind != OPERATOR || !strchr("<>", p->op[0] == '&' && p->op[1] == '>' ? '>' : p->op[0])) return 0;
    char op[5];
    strcpy(op, p->op);
    Redirect *r = take(p->arena, sizeof(Redirect));
    r->fd = p->number >= 0 ? p->number : op[0] == '<' ? 0 : 1;
    int document = !strcmp(op, "<<") || !strcmp(op, "<<-"), all = op[0] == '&';
    r->kind = document || !strcmp(op, "<<<&") ? HERE_WHOLE : /* (<<<& is only written by unparse) */ !strcmp(op, "<<<") ? HERE : !strcmp(op, "<>") ? BOTH : !strcmp(op, ">&") || !strcmp(op, "<&") ? SAME :
              !strcmp(op, ">>") || !strcmp(op, "&>>") ? ONTO : op[0] == '<' ? FROM : TO;
    p->have = 0;
    next_token(p);
    if (p->kind != WORD) {
        unexpected(p);
        return 0;
    }
    r->word = p->word;
    p->have = 0;
    if (!strcmp(op, ">&") && p->number < 0 && !digit(r->word[0]) && r->word[0] != '-' && r->word[0] != '$') all = 1, r->kind = TO; /* >&file */
    if (document) {
        Pending *h = take(p->arena, sizeof(Pending));
        h->redirect = r;
        h->tabs = op[2] == '-';
        h->end = take(p->arena, strlen(r->word) + 1);
        size_t n = 0;
        for (const char *w = r->word; *w; w++) {
            if (*w == '\'' || *w == '"' || *w == '\\') h->quoted = 1;
            else h->end[n++] = *w;
        }
        Pending **last = &p->pending;
        while (*last) last = &(*last)->next;
        *last = h;
    }
    **tail = r;
    *tail = &r->next;
    if (all) { /* &>file: the errors go there too */
        Redirect *two = take(p->arena, sizeof(Redirect));
        *two = (Redirect){2, SAME, take_text(p->arena, "1", 1), NULL};
        **tail = two;
        *tail = &two->next;
    }
    return 1;
}

static void add_word(Parser *p, char ***list, int *count, char *word) {
    int n = *count;
    if (n == 0 || (n >= 8 && (n & (n - 1)) == 0)) {
        char **bigger = take(p->arena, (size_t)(n < 8 ? 8 : 2 * n) * sizeof(char *));
        if (n) memcpy(bigger, *list, (size_t)n * sizeof(char *));
        *list = bigger;
    }
    (*list)[(*count)++] = word;
}

static int is_assignment(const char *word) {
    size_t n = name_length(word);
    return n && (word[n] == '=' || (word[n] == '+' && word[n + 1] == '='));
}

/* The next word is a command's name: if it is an alias, its text is put in
   its place. */
static void try_alias(Parser *p) {
    for (int tries = 0; tries < 16; tries++) {
        next_token(p);
        if (p->kind != WORD || p->inside || p->problem) return;
        size_t left = strlen(p->s + p->start);
        while (p->used_count && left <= p->used[p->used_count - 1].left) p->used_count--;
        for (int i = 0; i < p->used_count; i++)
            if (!strcmp(p->used[i].name, p->word)) return; /* (ls='ls -l' means the real one) */
        Alias *a = aliases;
        while (a && strcmp(a->name, p->word)) a = a->next;
        if (!a || p->used_count == 16) return;
        const char *rest = p->s + p->at;
        size_t n = strlen(a->text), m = strlen(rest);
        char *joined = take(p->arena, n + m + 1);
        memcpy(joined, a->text, n);
        memcpy(joined + n, rest, m);
        p->used[p->used_count].name = a->name;
        p->used[p->used_count++].left = m;
        p->s = joined;
        p->at = 0;
        p->have = 0;
    }
}

static const char *const RESERVED[] = {"do", "then", "else", "elif", "fi", "do", "done", "esac", "}", "in", NULL};

static int is_reserved(const char *word, const char *const *list) {
    for (int i = 0; list && list[i]; i++)
        if (!strcmp(list[i], word)) return 1;
    return 0;
}

static Node *parse_command(Parser *p);

/* A list that must have something in it, up to one of these words. */
static Node *parse_body(Parser *p, const char *const *until) {
    Node *n = parse_list(p, until);
    if (!n) unexpected(p);
    return n;
}

static Node *parse_do(Parser *p) {
    static const char *const DONE[] = {"done", NULL};
    expect_word(p, "do");
    Node *body = parse_body(p, DONE);
    expect_word(p, "done");
    return body;
}

static Node *parse_if(Parser *p) {
    static const char *const THEN[] = {"then", NULL}, *const ELSE[] = {"elif", "else", "fi", NULL}, *const FI[] = {"fi", NULL};
    Node *n = new_node(p, IF);
    n->a = parse_body(p, THEN);
    expect_word(p, "then");
    n->b = parse_body(p, ELSE);
    if (take_word(p, "elif")) {
        n->c = parse_if(p); /* (it takes the fi) */
        return n;
    }
    if (take_word(p, "else")) n->c = parse_body(p, FI);
    expect_word(p, "fi");
    return n;
}

static Node *parse_for(Parser *p) {
    Node *n = new_node(p, FOR);
    next_token(p);
    if (p->kind != WORD || name_length(p->word) != strlen(p->word)) {
        unexpected(p);
        return n;
    }
    n->name = p->word;
    p->have = 0;
    n->count = -1;
    if (!take_op(p, ";")) {
        skip_newlines(p);
        if (take_word(p, "in")) {
            n->count = 0;
            while (next_token(p), p->kind == WORD && !p->problem) {
                add_word(p, &n->words, &n->count, p->word);
                p->have = 0;
            }
            if (!take_op(p, ";") && p->kind != NEWLINE) unexpected(p);
        }
    }
    skip_newlines(p);
    n->b = parse_do(p);
    return n;
}

static Node *parse_case(Parser *p) {
    static const char *const ESAC[] = {"esac", ";;", ";&", NULL};
    Node *n = new_node(p, CASE), **tail = &n->a;
    next_token(p);
    if (p->kind != WORD) {
        unexpected(p);
        return n;
    }
    n->name = p->word;
    p->have = 0;
    skip_newlines(p);
    expect_word(p, "in");
    skip_newlines(p);
    while (!p->problem && !take_word(p, "esac")) {
        Node *clause = new_node(p, CLAUSE);
        take_op(p, "(");
        do {
            next_token(p);
            if (p->kind != WORD) {
                unexpected(p);
                return n;
            }
            add_word(p, &clause->words, &clause->count, p->word);
            p->have = 0;
        } while (take_op(p, "|"));
        if (!take_op(p, ")")) unexpected(p);
        clause->a = parse_list(p, ESAC);
        *tail = clause;
        tail = &clause->next;
        if (take_op(p, ";&")) clause->background = 1; /* (goes on into the next one) */
        else if (!take_op(p, ";;") && !is_word(p, "esac")) unexpected(p);
        skip_newlines(p);
    }
    return n;
}

static Node *parse_function(Parser *p, char *name) {
    Node *n = new_node(p, FUNCTION);
    n->name = name;
    skip_newlines(p);
    n->a = parse_command(p);
    if (n->a && n->a->kind == SIMPLE && !p->problem) wrong(p, "a function needs { } around what it does");
    return n;
}

static Node *parse_command(Parser *p) {
    static const char *const CLOSE[] = {")", NULL}, *const BRACE[] = {"}", NULL}, *const DO[] = {"do", NULL};
    try_alias(p);
    Node *n = NULL;
    if (p->problem) return NULL;
    if (take_op(p, "(")) {
        n = new_node(p, SUBSHELL);
        n->a = parse_body(p, CLOSE);
        if (!take_op(p, ")")) unexpected(p);
    } else if (take_word(p, "{")) {
        n = new_node(p, GROUP);
        n->a = parse_body(p, BRACE);
        expect_word(p, "}");
    } else if (take_word(p, "if")) {
        n = parse_if(p);
    } else if (is_word(p, "while") || is_word(p, "until")) {
        n = new_node(p, p->word[0] == 'w' ? WHILE : UNTIL);
        p->have = 0;
        n->a = parse_body(p, DO);
        n->b = parse_do(p);
    } else if (take_word(p, "for")) {
        n = parse_for(p);
    } else if (take_word(p, "case")) {
        n = parse_case(p);
    } else if (take_word(p, "function")) {
        next_token(p);
        if (p->kind != WORD) {
            unexpected(p);
            return NULL;
        }
        char *name = p->word;
        p->have = 0;
        if (take_op(p, "(") && !take_op(p, ")")) unexpected(p);
        return parse_function(p, name);
    }
    if (n) {
        Redirect **tail = &n->redirects;
        while (parse_redirect(p, &tail) && !p->problem) {}
        return n;
    }

    n = new_node(p, SIMPLE);
    Redirect **tail = &n->redirects;
    for (int first = 1; !p->problem;) {
        if (first) try_alias(p);
        if (parse_redirect(p, &tail)) continue;
        if (p->problem || p->kind != WORD) break;
        if (first && is_assignment(p->word)) {
            add_word(p, &n->assigns, &n->assign_count, p->word);
            p->have = 0;
            continue;
        }
        if (first && is_reserved(p->word, RESERVED)) break;
        if (first && !n->assign_count && !strcmp(p->word, "write") && (p->s[p->at] == ' ' || p->s[p->at] == '\t') && !p->inside) {
            /* (write takes its text as it is, C programs too) */
            n->kind = AS_TYPED;
            const char *end = strchr(p->s + p->at, '\n');
            size_t to = end ? (size_t)(end - p->s) : strlen(p->s);
            n->name = take_text(p->arena, p->s + p->start, to - p->start);
            p->at = to;
            p->have = 0;
            return n;
        }
        add_word(p, &n->words, &n->count, p->word);
        p->have = 0;
        if (first && is_op(p, "(")) {
            p->have = 0;
            if (!take_op(p, ")")) unexpected(p);
            return parse_function(p, n->words[0]);
        }
        first = 0;
    }
    if (!n->count && !n->assign_count && !n->redirects) {
        unexpected(p);
        return NULL;
    }
    return n;
}

static Node *parse_pipeline(Parser *p) {
    int not = 0;
    while (take_word(p, "!")) not = !not;
    Node *n = parse_command(p);
    if (!p->problem && (is_op(p, "|") || is_op(p, "|&"))) {
        Node *whole = new_node(p, PIPELINE), **tail = &whole->a;
        for (;;) {
            *tail = n;
            tail = &n->next;
            whole->count++;
            int errors = is_op(p, "|&");
            if (!errors && !is_op(p, "|")) break;
            p->have = 0;
            if (errors) {
                Redirect **last = &n->redirects;
                while (*last) last = &(*last)->next;
                *last = take(p->arena, sizeof(Redirect));
                **last = (Redirect){2, SAME, take_text(p->arena, "1", 1), NULL};
            }
            skip_newlines(p);
            n = parse_command(p);
            if (p->problem) return NULL;
        }
        n = whole;
    }
    if (not) {
        Node *whole = new_node(p, NOT);
        whole->a = n;
        n = whole;
    }
    return n;
}

static Node *parse_and_or(Parser *p) {
    Node *n = parse_pipeline(p);
    while (!p->problem && (is_op(p, "&&") || is_op(p, "||"))) {
        Node *both = new_node(p, p->op[0] == '&' ? AND : OR);
        p->have = 0;
        skip_newlines(p);
        both->a = n;
        both->b = parse_pipeline(p);
        n = both;
    }
    return n;
}

/* Commands up to one of these words or operators, or the end. NULL: there
   were none. */
static Node *parse_list(Parser *p, const char *const *until) {
    Node *first = NULL, **tail = &first;
    for (;;) {
        skip_newlines(p);
        if (p->problem || p->kind == END) break;
        if (is_reserved(p->kind == WORD ? p->word : p->op, until)) break;
        Node *n = parse_and_or(p);
        if (p->problem) return NULL;
        if (n->next || n->background) { /* (never shared, but be sure) */
            Node *box = new_node(p, GROUP);
            box->a = n;
            n = box;
        }
        *tail = n;
        tail = &n->next;
        if (take_op(p, "&")) n->background = 1;
        else if (!take_op(p, ";") && p->kind != NEWLINE && p->kind != END && !is_reserved(p->kind == WORD ? p->word : p->op, until)) {
            unexpected(p);
            return NULL;
        }
    }
    if (!first) return NULL;
    Node *list = new_node(p, LIST);
    list->a = first;
    return list;
}

/* ---------------------------------------------------------------- and back to text */

static void unparse_words(Text *t, char **words, int count) {
    for (int i = 0; i < count; i++) {
        text_put(t, words[i]);
        text_char(t, ' ');
    }
}

static void unparse_all(Text *t, const Node *n) {
    for (; n; n = n->next) {
        unparse(t, n);
        text_put(t, n->background ? "&\n" : "\n");
    }
}

/* A command as text that means the same: for another shell to run, or to
   keep a function. */
static void unparse(Text *t, const Node *n) {
    if (!n) return;
    switch (n->kind) {
    case SIMPLE:
        unparse_words(t, n->assigns, n->assign_count);
        unparse_words(t, n->words, n->count);
        break;
    case AS_TYPED:
        text_put(t, n->name);
        text_char(t, '\n');
        break;
    case PIPELINE:
        for (const Node *c = n->a; c; c = c->next) {
            unparse(t, c);
            if (c->next) text_put(t, " | ");
        }
        break;
    case AND:
    case OR:
        unparse(t, n->a);
        text_put(t, n->kind == AND ? " && " : " || ");
        unparse(t, n->b);
        break;
    case NOT:
        text_put(t, "! ");
        unparse(t, n->a);
        break;
    case LIST:
        unparse_all(t, n->a);
        break;
    case SUBSHELL:
        text_put(t, "( ");
        unparse(t, n->a);
        text_put(t, ")");
        break;
    case GROUP:
        text_put(t, "{ ");
        unparse(t, n->a);
        text_put(t, "\n}");
        break;
    case IF:
        text_put(t, "if ");
        unparse(t, n->a);
        text_put(t, "then ");
        unparse(t, n->b);
        if (n->c) {
            text_put(t, "else ");
            unparse(t, n->c);
            text_char(t, '\n');
        }
        text_put(t, "fi");
        break;
    case FOR:
        text_put(t, "for ");
        text_put(t, n->name);
        if (n->count >= 0) {
            text_put(t, " in ");
            unparse_words(t, n->words, n->count);
        }
        text_put(t, "\ndo ");
        unparse(t, n->b);
        text_put(t, "done");
        break;
    case WHILE:
    case UNTIL:
        text_put(t, n->kind == WHILE ? "while " : "until ");
        unparse(t, n->a);
        text_put(t, "do ");
        unparse(t, n->b);
        text_put(t, "done");
        break;
    case CASE:
        text_put(t, "case ");
        text_put(t, n->name);
        text_put(t, " in\n");
        for (const Node *c = n->a; c; c = c->next) {
            text_put(t, "(");
            for (int i = 0; i < c->count; i++) {
                if (i) text_put(t, " | ");
                text_put(t, c->words[i]);
            }
            text_put(t, ") ");
            unparse(t, c->a);
            text_put(t, c->background ? ";&\n" : ";;\n");
        }
        text_put(t, "esac");
        break;
    case FUNCTION:
        text_put(t, n->name);
        text_put(t, "() ");
        unparse(t, n->a);
        break;
    }
    for (const Redirect *r = n->redirects; r; r = r->next) {
        static const char *const SIGNS[] = {">", ">>", "<", "<>", ">&", "<<<", "<<<&"};
        text_char(t, ' ');
        text_number(t, r->fd);
        text_put(t, SIGNS[r->kind]);
        text_put(t, r->word);
        text_char(t, ' ');
    }
}
