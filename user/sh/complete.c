/* Tab: what may go on from here. (Included from edit.c.) */

#define MAX_CANDIDATES 500
#define NAME_MAX 255

typedef struct {
    char *text;  /* what is put into the line */
    char *note;  /* what it does, for options */
} Candidate;

static Candidate candidates[MAX_CANDIDATES];
static int candidate_count;

static int letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int alnum(char c) { return letter(c) || digit(c); }

static void forget_candidates(void) {
    while (candidate_count) {
        candidate_count--;
        free(candidates[candidate_count].text);
        free(candidates[candidate_count].note);
    }
}

static void add_candidate(const char *name, const char *end, const char *note) {
    if (candidate_count >= MAX_CANDIDATES) return;
    char *text = malloc(strlen(name) + strlen(end) + 1);
    if (!text) return;
    strcat(strcpy(text, name), end);
    for (int i = 0; i < candidate_count; i++) {
        if (strcmp(candidates[i].text, text)) continue;
        if (note && !candidates[i].note) candidates[i].note = keep_text(note);
        free(text);
        return;
    }
    candidates[candidate_count++] = (Candidate){text, note ? keep_text(note) : NULL};
}

enum { ANY_FILE, FOLDERS, PROGRAMS };

/* Offer the entries of `dir` whose names start with `partial`. PROGRAMS:
   those that can be run, without their endings. */
static void candidates_from(const char *dir, const char *partial, int which) {
    char here[256], name[NAME_MAX];
    getcwd(here, sizeof(here));
    if (chdir(dir) != 0) return;
    i64 size;
    for (int i = 0; (size = file_list(i, name, sizeof(name))) != -1; i++) {
        if (which == PROGRAMS) {
            if (size == -2) continue;
            if (ends_with(name, ".exe")) name[strlen(name) - 4] = 0;
            else if (ends_with(name, ".sh")) name[strlen(name) - 3] = 0;
            else continue;
        }
        if (which == FOLDERS && size != -2) continue;
        if (name[0] == '.' && !partial[0]) continue; /* (hidden ones only if asked for) */
        if (starts_with(name, partial)) add_candidate(name, size == -2 ? "/" : "", NULL);
    }
    chdir(here);
}

static void command_candidates(const char *partial) {
    for (int i = 0; BUILTINS[i].name; i++)
        if (name_start(BUILTINS[i].name[0]) && BUILTINS[i].name[0] != '_' && starts_with(BUILTINS[i].name, partial)) add_candidate(BUILTINS[i].name, "", NULL);
    for (Alias *a = aliases; a; a = a->next)
        if (starts_with(a->name, partial)) add_candidate(a->name, "", NULL);
    for (Function *f = functions; f; f = f->next)
        if (starts_with(f->name, partial)) add_candidate(f->name, "", NULL);
    char path[512]; /* and the programs in each folder of PATH */
    const char *value = get_var("PATH");
    copy(path, value ? value : "/", sizeof(path));
    for (char *dir = path; dir && *dir;) {
        char *colon = strchr(dir, ':');
        if (colon) *colon = 0;
        candidates_from(dir, partial, PROGRAMS);
        dir = colon ? colon + 1 : NULL;
    }
}

/* The page of a program in the manual (made from the comments at the top of
   the programs, by tools/genmanual.py). NULL if there is none. */
static const char *manual_page(const char *name, size_t *length) {
    static char *all;
    if (!all) {
        size_t n;
        all = file_stat("/manual.txt", NULL, NULL) == 0 ? read_all("/manual.txt", &n) : NULL;
        if (!all) return NULL;
    }
    char head[NAME_MAX + 8];
    snprintf(head, sizeof(head), "#### %s\n", name);
    const char *at = strstr(all, head);
    if (!at) return NULL;
    at += strlen(head);
    const char *end = strstr(at, "\n#### ");
    *length = end ? (size_t)(end - at) : strlen(at);
    return at;
}

/* "-r" where an option is explained, and not only named: what it does. */
static void option_candidates(const char *command, const char *partial) {
    const char *name = strrchr(command, '/');
    char plain[NAME_MAX];
    snprintf(plain, sizeof(plain), "%s", name ? name + 1 : command);
    if (ends_with(plain, ".exe")) plain[strlen(plain) - 4] = 0;
    size_t n;
    const char *page = manual_page(plain, &n);
    for (size_t i = 1; page && i < n; i++) {
        char before = page[i - 1];
        if (page[i] != '-' || !strchr(" \n[(|:", before)) continue;
        size_t to = i + 1;
        while (to < n && (alnum(page[to]) || page[to] == '-')) to++;
        if (to == i + 1 || to - i > 30 || (digit(page[i + 1]) && to > i + 2) || (to < n && !strchr(" \n,]|:).", page[to]))) continue;
        char option[32], note[100];
        snprintf(option, sizeof(option), "%.*s", (int)(to - i), page + i);
        i = to;
        if (!starts_with(option, partial)) continue;
        while (to < n && (page[to] == ' ' || page[to] == ':')) to++;
        size_t end = to; /* up to the next one, or the end of the line */
        while (end < n && page[end] != '\n' && !(page[end] == ' ' && page[end + 1] == ' ' && page[end + 2] != ' ' && end > to + 12) && !(page[end] == ' ' && page[end + 1] == '-' && letter(page[end + 2]))
               && !(page[end] == ' ' && page[end + 1] == ' ' && strchr("-(", page[end + 2 + strspn(page + end + 2, " ")]))) end++;
        while (end > to && strchr(" ,.;", page[end - 1])) end--;
        snprintf(note, sizeof(note), "%.*s", (int)(end - to), page + to);
        int text = letter(page[to]) || digit(page[to]) || strchr("(+\\", page[to]);
        add_candidate(option, "", text && end > to && before != '[' && before != '|' ? note : NULL);
    }
}

/* The word before the cursor: where it begins, whether a command belongs
   there, and which command it is for. */
typedef struct {
    int start, first;
    char quote;          /* it is in quotes that are still open */
    char word[LINE_MAX + 1], command[NAME_MAX];
    int number;          /* which word after the command it is */
} Place;

static void find_place(Place *p) {
    int n = 0, first = 1;
    memset(p, 0, sizeof(*p));
    p->start = 0;
    p->first = 1;
    for (int i = 0; i < cursor;) {
        char c = line[i];
        if (!p->quote && (c == ' ' || strchr("|;&(<>", c))) {
            if (p->start < i) { /* a word ends here */
                p->word[n] = 0;
                if (first && !strchr(p->word, '=')) {
                    copy(p->command, p->word, sizeof(p->command));
                    /* (these are followed by another command) */
                    first = !strcmp(p->word, "sudo") || !strcmp(p->word, "time") || !strcmp(p->word, "if") || !strcmp(p->word, "while") || !strcmp(p->word, "until") || !strcmp(p->word, "then") || !strcmp(p->word, "do") || !strcmp(p->word, "else")
                            || !strcmp(p->word, "!") || !strcmp(p->word, "{") || !strcmp(p->word, "watch") || !strcmp(p->word, "xargs") || !strcmp(p->word, "nice") || !strcmp(p->word, "exec");
                    p->number = 0;
                }
                p->number++;
            }
            if (strchr("|;&(", c)) first = 1;
            if (c == '<' || c == '>') p->number = 100; /* (a file) */
            p->start = ++i;
            n = 0;
            continue;
        }
        if (p->quote ? c == p->quote : c == '\'' || c == '"') p->quote = p->quote ? 0 : c;
        else if (c == '\\' && p->quote != '\'' && i + 1 < cursor) p->word[n++] = line[++i];
        else p->word[n++] = c;
        i++;
    }
    p->word[n] = 0;
    p->first = first && p->number != 100;
}

static int insert_text(const char *text, int n);

/* Put it into the line, in such a way that the shell takes it as it is. */
static void insert_name(const char *text, char quote) {
    char out[2 * NAME_MAX + 8];
    int n = 0;
    for (; *text && n < 2 * NAME_MAX; text++) {
        if (!quote && strchr(" \t'\"\\$&|;()<>*?[]{}`#~!", *text)) out[n++] = '\\';
        out[n++] = *text;
    }
    insert_text(out, n);
}

static int screen_columns(void) {
    int cols = 80, rows = 25;
    screen_size(&cols, &rows);
    return cols > 10 ? cols : 80;
}

static void show_candidates(void) {
    int cols = screen_columns(), widest = 0, notes = 0, shown = 0;
    for (int i = 0; i < candidate_count; i++) {
        int cells = text_cells(candidates[i].text, (i64)strlen(candidates[i].text));
        if (cells > widest) widest = cells;
        notes |= candidates[i].note != NULL;
    }
    int across = notes ? 1 : cols / (widest + 2);
    if (across < 1) across = 1;
    int down = (candidate_count + across - 1) / across;
    if (down > 40) down = 40;
    put(line + cursor, (size_t)(length - cursor));
    printf("\n");
    for (int row = 0; row < down; row++) {
        for (int c = 0; c < across; c++) {
            int i = c * ((candidate_count + across - 1) / across) + row;
            if (i >= candidate_count) continue;
            int cells = text_cells(candidates[i].text, (i64)strlen(candidates[i].text));
            screen_color(ends_with(candidates[i].text, "/") ? BLUE : notes ? COLOR_DEFAULT : DIM);
            printf("%s%*s", candidates[i].text, c + 1 < across || notes ? widest + 2 - cells : 0, "");
            shown++;
            if (candidates[i].note) {
                screen_color(DIM);
                int room = cols - widest - 4;
                printf("%.*s", (int)text_fit(candidates[i].note, (i64)strlen(candidates[i].note), room), candidates[i].note);
            }
        }
        printf("\n");
    }
    screen_color(DIM);
    if (shown < candidate_count) printf("... and %d more\n", candidate_count - shown);
    screen_color(COLOR_DEFAULT);
    prompt();
    put(line, (size_t)length);
    screen_left(text_cells(line, length) - text_cells(line, cursor));
    shown_cells = text_cells(line, length);
}

static void complete(void) {
    static Place p;
    find_place(&p);
    char *slash = strrchr(p.word, '/');
    const char *partial = slash ? slash + 1 : p.word;
    const char *c = p.command;
    forget_candidates();
    char *dollar = strrchr(p.word, '$');
    if (dollar && !slash && p.quote != '\'') {
        partial = dollar + 1;
        for (int b = 0; b < BUCKETS; b++)
            for (Var *v = vars[b]; v; v = v->next)
                if (v->value && name_start(v->name[0]) && starts_with(v->name, partial)) add_candidate(v->name, "", NULL);
    } else if (p.first && !slash) {
        command_candidates(partial);
    } else if (!p.first && p.word[0] == '-' && !slash) {
        option_candidates(c, p.word);
        partial = p.word;
    } else if (p.word[0] == '%' && (!strcmp(c, "fg") || !strcmp(c, "bg") || !strcmp(c, "kill") || !strcmp(c, "wait"))) {
        partial = p.word;
        for (int i = 0; i < job_count; i++) {
            char number[16];
            snprintf(number, sizeof(number), "%%%d", jobs[i].number);
            if (starts_with(number, partial)) add_candidate(number, "", jobs[i].text);
        }
    } else if (!p.first && !slash && (!strcmp(c, "man") || !strcmp(c, "which") || !strcmp(c, "type") || !strcmp(c, "command"))) {
        command_candidates(partial);
    } else {
        char dir[LINE_MAX + 1] = ".";
        if (slash) {
            size_t n = (size_t)(slash - p.word);
            if (n == 0) copy(dir, "/", sizeof(dir));
            else if (p.word[0] == '~' && (n == 1 || p.word[1] == '/')) snprintf(dir, sizeof(dir), "%s%.*s", strcmp(home(), "/") ? home() : n == 1 ? "/" : "", (int)(n - 1), p.word + 1);
            else {
                memcpy(dir, p.word, n);
                dir[n] = 0;
            }
        }
        candidates_from(dir, partial, !strcmp(c, "cd") || !strcmp(c, "rmdir") ? FOLDERS : ANY_FILE);
    }
    if (candidate_count == 0) return;

    for (int i = 1; i < candidate_count; i++) { /* in order; mostly they are already */
        Candidate one = candidates[i];
        int j = i;
        for (; j > 0 && strcmp(candidates[j - 1].text, one.text) > 0; j--) candidates[j] = candidates[j - 1];
        candidates[j] = one;
    }
    const char *any = candidates[0].text; /* what do they all start with? */
    size_t common = strlen(any), have = strlen(partial);
    for (int i = 1; i < candidate_count; i++) {
        size_t k = 0;
        while (k < common && candidates[i].text[k] == any[k]) k++;
        common = k;
    }
    while (common && common < strlen(any) && ((unsigned char)any[common] & 0xC0) == 0x80) common--; /* (whole letters) */
    if (common > have || candidate_count == 1) {
        char add[NAME_MAX + 4];
        snprintf(add, sizeof(add), "%.*s", (int)(common - have), any + have);
        insert_name(add, p.quote);
        /* A finished name gets a space after it; a folder keeps its slash,
           so that the next Tab looks inside. */
        if (candidate_count == 1 && any[strlen(any) - 1] != '/' && line[cursor] != ' ') {
            char end[3] = {p.quote ? p.quote : ' ', p.quote ? ' ' : 0, 0};
            insert_text(end, (int)strlen(end));
        }
    } else show_candidates();
    forget_candidates();
}
