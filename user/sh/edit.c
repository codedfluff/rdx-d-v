/* The prompt, and the line that is being typed. (Included from sh.c.) */

#define HISTORY_MAX 200
#define MAX_CANDIDATES 200
#define NAME_MAX 255

static char *history[HISTORY_MAX];
static int history_count;

/* Write straight to the screen, after anything printf still has buffered. */
static void put(const char *text, size_t n) {
    flush();
    write(text, n);
}

/* Copy at most max-1 characters and always terminate. */
static void copy(char *dst, const char *src, size_t max) { snprintf(dst, max, "%s", src); }

static void append(char *dst, const char *src, size_t max) {
    size_t n = strlen(dst);
    if (n < max) copy(dst + n, src, max - n);
}

/* ---------------------------------------------------------------- the prompt and line editor */

/* PS1, if it is set: \\w the folder, \\W its last part, \\u who, \\h the machine,
   \\t the time, \\$ a $, \\e the start of a colour (\\[ and \\] are not needed). */
static int own_prompt(void) {
    const char *p = get_var("PS1");
    if (!p) return 0;
    char path[256], when[20];
    getcwd(path, sizeof(path));
    Text t = {0};
    for (; *p; p++) {
        if (*p != '\\' || !p[1]) {
            text_char(&t, *p);
            continue;
        }
        switch (*++p) {
        case 'w': text_put(&t, path); break;
        case 'W': text_put(&t, strcmp(path, "/") ? strrchr(path, '/') + 1 : path); break;
        case 'u': text_put(&t, get_var("USER") ? get_var("USER") : "user"); break;
        case 'h': text_put(&t, "rdx"); break;
        case 't': format_time(local_time(), when); text_put(&t, when + 11); break;
        case 'd': format_time(local_time(), when); text_add(&t, when, 10); break;
        case '$': text_char(&t, '$'); break;
        case 'n': text_char(&t, '\n'); break;
        case 'e': text_char(&t, 27); break;
        case '[': case ']': break;
        default: text_char(&t, '\\'); text_char(&t, *p);
        }
    }
    put(t.s ? t.s : "", t.n);
    text_free(&t);
    return 1;
}

static int unfinished; /* the line goes on: a quote is open, or an if without fi */

static void prompt(void) {
    char path[256];
    if (unfinished) {
        screen_color(DIM);
        printf("...> ");
        screen_color(COLOR_DEFAULT);
        return;
    }
    if (own_prompt()) return;
    getcwd(path, sizeof(path));
    screen_color(GREEN);
    printf("rdx");
    if (strcmp(path, "/") != 0) {
        screen_color(BLUE);
        printf("%s", path);
    }
    screen_color(DIM);
    printf("> ");
    screen_color(COLOR_DEFAULT);
}

/* The line being typed and where in it the cursor is. */
static char line[LINE_MAX + 1];
static int length, cursor;
static int cancelled; /* with Ctrl+C */

/* Bring the screen in line after the text changed: step back to the start
   of the input, print the new text, blank out whatever the old one had
   beyond it, and step back to where the cursor now is. (The old length and
   place of the cursor in cells of the screen, not bytes.) */
static void repaint(int old_length, int old_cursor) {
    int cells = text_cells(line, length);
    screen_left(old_cursor);
    put(line, (size_t)length);
    int extra = old_length > cells ? old_length - cells : 0;
    for (int i = 0; i < extra; i++) put(" ", 1);
    screen_left(cells + extra - text_cells(line, cursor));
}

static void replace_line(const char *text) {
    int old_length = text_cells(line, length), old_cursor = text_cells(line, cursor);
    copy(line, text, sizeof(line));
    length = cursor = (int)strlen(line);
    repaint(old_length, old_cursor);
}

/* --- Tab completion --- */

static char candidates[MAX_CANDIDATES][NAME_MAX + 2];
static int candidate_count;

static void add_candidate(const char *name, int is_dir) {
    if (candidate_count >= MAX_CANDIDATES || strlen(name) > NAME_MAX) return;
    for (int i = 0; i < candidate_count; i++) {
        if (strcmp(candidates[i], name) == 0) return;
    }
    copy(candidates[candidate_count], name, NAME_MAX + 1);
    if (is_dir) append(candidates[candidate_count], "/", NAME_MAX + 2);
    candidate_count++;
}

/* Offer the entries of `dir` whose names start with `partial`. With
   `programs`, only .exe files, offered without the ending. */
static void candidates_from(const char *dir, const char *partial, int programs) {
    char here[256], name[NAME_MAX];
    getcwd(here, sizeof(here));
    if (chdir(dir) != 0) return;
    i64 size;
    for (int i = 0; (size = file_list(i, name, sizeof(name))) != -1; i++) {
        if (programs) {
            if (size == -2 || !ends_with(name, ".exe")) continue;
            name[strlen(name) - 4] = 0;
        }
        if (starts_with(name, partial)) add_candidate(name, size == -2);
    }
    chdir(here);
}

/* Complete the word at the end of the line: a command's name where a
   command begins, a file or directory name anywhere else. */
static void complete(void) {
    int word_start = length;
    while (word_start > 0 && !strchr(" ;|&(<>", line[word_start - 1])) word_start--;
    int before = word_start;
    while (before > 0 && line[before - 1] == ' ') before--;
    int first = before == 0 || strchr(";|&(", line[before - 1]) != NULL;
    char *word = line + word_start;
    char *slash = NULL;
    for (char *p = word; *p; p++) {
        if (*p == '/') slash = p;
    }
    const char *partial = slash ? slash + 1 : word;
    candidate_count = 0;

    if (first && !slash) {
        for (int i = 0; BUILTINS[i].name; i++) {
            if (name_start(BUILTINS[i].name[0]) && BUILTINS[i].name[0] != '_' && starts_with(BUILTINS[i].name, partial)) add_candidate(BUILTINS[i].name, 0);
        }
        for (Alias *a = aliases; a; a = a->next)
            if (starts_with(a->name, partial)) add_candidate(a->name, 0);
        for (Function *f = functions; f; f = f->next)
            if (starts_with(f->name, partial)) add_candidate(f->name, 0);
        /* Programs: the .exe files in each folder of PATH. */
        char path[512];
        const char *value = get_var("PATH");
        copy(path, value ? value : "/", sizeof(path));
        for (char *dir = path; dir && *dir;) {
            char *colon = dir;
            while (*colon && *colon != ':') colon++;
            char *next = *colon ? colon + 1 : NULL;
            *colon = 0;
            candidates_from(dir, partial, 1);
            dir = next;
        }
    } else {
        char dir[LINE_MAX + 1] = ".";
        if (slash) {
            size_t n = (size_t)(slash - word);
            if (n == 0) {
                copy(dir, "/", sizeof(dir));
            } else {
                memcpy(dir, word, n);
                dir[n] = 0;
            }
        }
        candidates_from(dir, partial, 0);
    }
    if (candidate_count == 0) return;

    /* Sort them (there are few) and find what they all start with. */
    for (int i = 1; i < candidate_count; i++) {
        for (int j = i; j > 0 && strcmp(candidates[j - 1], candidates[j]) > 0; j--) {
            char swap[NAME_MAX + 2];
            strcpy(swap, candidates[j]);
            strcpy(candidates[j], candidates[j - 1]);
            strcpy(candidates[j - 1], swap);
        }
    }
    size_t common = strlen(candidates[0]);
    for (int i = 1; i < candidate_count; i++) {
        size_t k = 0;
        while (k < common && candidates[i][k] == candidates[0][k]) k++;
        common = k;
    }
    while (common && ((unsigned char)candidates[0][common] & 0xC0) == 0x80) common--; /* (whole letters) */

    size_t have = strlen(partial);
    if (common > have) {
        char add[NAME_MAX + 4];
        memcpy(add, candidates[0] + have, common - have);
        add[common - have] = 0;
        /* A completed file name gets a space after it; a directory keeps
           its slash so the next Tab looks inside. */
        if (candidate_count == 1 && !ends_with(candidates[0], "/")) append(add, " ", sizeof(add));
        if (length + (int)strlen(add) <= LINE_MAX) {
            append(line, add, sizeof(line));
            put(add, strlen(add));
            length = cursor = (int)strlen(line);
        }
    } else if (candidate_count > 1) {
        /* Nothing more in common: show the choices and redraw the line. */
        printf("\n");
        screen_color(DIM);
        for (int i = 0; i < candidate_count; i++) printf("%s  ", candidates[i]);
        screen_color(COLOR_DEFAULT);
        printf("\n");
        prompt();
        put(line, (size_t)length);
    }
}

/* Read one command line into `line`. Returns 0 at end of input. */
static int read_line(void) {
    if (!unfinished) tell_jobs();
    prompt();
    line[0] = 0;
    length = cursor = cancelled = 0;
    int browse = history_count; /* history_count means "the line being typed" */
    char stash[LINE_MAX + 1] = "";
    for (;;) {
        int c = getkey();
        char typed[5];
        int old_length = text_cells(line, length), old_cursor = text_cells(line, cursor), n;
        if (c == EINTR) continue;
        if (c < 0 || (c == 4 && length == 0)) { /* end of input, or Ctrl+D */
            line[0] = 0;
            return 0;
        }
        if (c == '\n') {
            put(line + cursor, (size_t)(length - cursor)); /* leave the cursor after the text */
            put("\n", 1);
            return 1;
        } else if (c == 8) {
            if (cursor > 0) {
                int to = (int)utf8_prev(line, cursor);
                memmove(line + to, line + cursor, (size_t)(length - cursor + 1));
                length -= cursor - to;
                cursor = to;
                repaint(old_length, old_cursor);
            }
        } else if (c == KEY_DELETE) {
            if (cursor < length) {
                int to = (int)utf8_next(line, length, cursor);
                memmove(line + cursor, line + to, (size_t)(length - to + 1));
                length -= to - cursor;
                repaint(old_length, old_cursor);
            }
        } else if (c == KEY_LEFT) {
            if (cursor > 0) {
                cursor = (int)utf8_prev(line, cursor);
                screen_left(old_cursor - text_cells(line, cursor));
            }
        } else if (c == KEY_RIGHT) {
            int from = cursor;
            cursor = (int)utf8_next(line, length, cursor);
            put(line + from, (size_t)(cursor - from));
        } else if (c == KEY_HOME || c == CTRL('A')) {
            cursor = 0;
            repaint(old_length, old_cursor);
        } else if (c == KEY_END || c == CTRL('E')) {
            cursor = length;
            repaint(old_length, old_cursor);
        } else if (c == CTRL('U')) {
            replace_line("");
        } else if (c == '\t') {
            if (cursor == length) { /* completion works on the last word */
                browse = history_count;
                complete();
            }
        } else if (c == CTRL('C')) {
            put(line + cursor, (size_t)(length - cursor));
            put("^C\n", 3);
            line[0] = 0;
            cancelled = 1;
            return 1;
        } else if (c == KEY_UP) {
            if (browse > 0) {
                if (browse == history_count) strcpy(stash, line);
                replace_line(history[--browse]);
            }
        } else if (c == KEY_DOWN) {
            if (browse < history_count) {
                browse++;
                replace_line(browse == history_count ? stash : history[browse]);
            }
        } else if ((n = key_text(c, typed)) != 0 && length + n <= LINE_MAX) {
            memmove(line + cursor + n, line + cursor, (size_t)(length - cursor + 1));
            memcpy(line + cursor, typed, (size_t)n);
            cursor += n;
            length += n;
            if (cursor == length) put(typed, (size_t)n); /* typing at the end: nothing to repaint */
            else repaint(old_length, old_cursor);
        }
    }
}

static void remember(const char *text) {
    if (!*text || (history_count > 0 && strcmp(history[history_count - 1], text) == 0)) return;
    if (history_count == HISTORY_MAX) {
        free(history[0]);
        memmove(history, history + 1, sizeof(history[0]) * (HISTORY_MAX - 1));
        history_count--;
    }
    history[history_count] = keep_text(text);
    if (strlen(text) > LINE_MAX) history[history_count][LINE_MAX] = 0;
    for (char *p = history[history_count]; *p; p++)
        if (*p == '\n') *p = ' ';
    history_count++;
}
