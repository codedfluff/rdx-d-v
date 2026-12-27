/* The prompt, and the line that is being typed. (Included from sh.c.) */

#define HISTORY_MAX 5000
#define HISTORY_KEPT 3000 /* of them when the file is made shorter */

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
    getcwd(path, sizeof(path));
    if (getenv("TERM_WINDOW")) { /* (a new tab of the terminal begins where this one is) */
        printf("\x1b]7;file://");
        for (const char *p = path; *p; p++) printf(*p == '%' ? "%%25" : "%c", *p);
        printf("\x07");
    }
    if (own_prompt()) return;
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

static int shown_cells; /* how far the screen is written after the prompt: the line, and grey words behind it */

/* Put something in at the cursor. How much of it fitted. */
static int insert_text(const char *text, int n) {
    if (length + n > LINE_MAX) return 0;
    int old_length = text_cells(line, length), old_cursor = text_cells(line, cursor);
    memmove(line + cursor + n, line + cursor, (size_t)(length - cursor + 1));
    memcpy(line + cursor, text, (size_t)n);
    cursor += n;
    length += n;
    if (cursor == length) put(text, (size_t)n); /* (typing at the end: nothing to repaint) */
    else repaint(old_length, old_cursor);
    return n;
}

/* Take out what is between two places. */
static void remove_text(int from, int to) {
    int old_length = text_cells(line, length), old_cursor = text_cells(line, cursor);
    memmove(line + from, line + to, (size_t)(length - to + 1));
    length -= to - from;
    cursor = from;
    repaint(old_length, old_cursor);
}

#include "complete.c"

/* ---------------------------------------------------------------- colours, and what may come next */

#define YELLOW_TEXT 0xF3F99D
#define PURPLE 0xFF9FF3
#define CYAN 0x9AEDFE

/* Is there such a command? What was asked before is remembered until the
   next line. */
static struct {
    char name[40];
    int known;
} asked[32];
static int asked_count;

static int is_command(const char *name) {
    static const char *const WORDS[] = {"if", "then", "else", "elif", "fi", "for", "in", "do", "done", "while", "until", "case", "esac", "{", "}", "!", NULL};
    for (int i = 0; WORDS[i]; i++)
        if (!strcmp(WORDS[i], name)) return 2;
    if (find_builtin(name) || find_function(name)) return 1;
    for (Alias *a = aliases; a; a = a->next)
        if (!strcmp(a->name, name)) return 1;
    for (int i = 0; i < asked_count; i++)
        if (!strcmp(asked[i].name, name)) return asked[i].known;
    int known = 0;
    char path[700];
    if (strchr(name, '/')) {
        snprintf(path, sizeof(path), "%s.exe", name);
        known = file_stat(name, NULL, NULL) == 0 || file_stat(path, NULL, NULL) == 0;
    } else {
        const char *dirs = get_var("PATH");
        static const char *const ENDS[] = {".exe", ".sh", "", NULL};
        for (const char *d = dirs ? dirs : "/"; *d && !known;) {
            size_t n = strcspn(d, ":");
            for (int e = 0; n && n < 300 && ENDS[e] && !known; e++) {
                snprintf(path, sizeof(path), "%.*s%s%.300s%s", (int)n, d, d[n - 1] == '/' ? "" : "/", name, ENDS[e]);
                known = file_stat(path, NULL, NULL) == 0;
            }
            d += n + (d[n] == ':');
        }
    }
    if (strlen(name) < sizeof(asked[0].name)) {
        if (asked_count == 32) asked_count = 0;
        strcpy(asked[asked_count].name, name);
        asked[asked_count++].known = known;
    }
    return known;
}

static void put_in(unsigned color, const char *text, int n) {
    if (n <= 0) return;
    screen_color(color);
    put(text, (size_t)n);
}

/* The line in its colours: commands green (red if there is none of that
   name), texts yellow, options and variables apart from the rest. */
static void paint_line(void) {
    int first = 1;
    for (int i = 0; i < length;) {
        int from = i;
        char c = line[i];
        if (c == ' ') {
            while (line[i] == ' ') i++;
            put_in(COLOR_DEFAULT, line + from, i - from);
            continue;
        }
        if (c == '#') {
            put_in(DIM, line + i, length - i);
            return;
        }
        if (strchr("|;&<>()", c)) {
            if (!strchr("<>", c)) first = 1;
            i++;
            put_in(CYAN, line + from, 1);
            continue;
        }
        /* A word, with texts and variables in it. */
        int plain = 1, end = i;
        char quote = 0;
        for (; line[end]; end++) {
            char d = line[end];
            if (quote) {
                if (d == '\\' && quote == '"' && line[end + 1]) end++;
                else if (d == quote) quote = 0;
                continue;
            }
            if (strchr(" |;&<>()", d)) break;
            if (d == '\'' || d == '"') quote = d, plain = 0;
            else if (d == '$' || d == '`') plain = 0;
            else if (d == '\\' && line[end + 1]) end++, plain = 0;
        }
        char word[300];
        snprintf(word, sizeof(word), "%.*s", end - from, line + from);
        unsigned color = COLOR_DEFAULT;
        int assigns = first && name_start(word[0]) && word[strspn(word, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789")] == '=';
        if (first && !assigns && plain) {
            int known = is_command(word);
            color = known == 2 ? PURPLE : known ? GREEN : RED;
            if (known != 2) first = 0;
            else if (!strcmp(word, "for") || !strcmp(word, "case") || !strcmp(word, "in")) first = 0;
        } else if (!assigns) {
            first = 0;
            if (word[0] == '-') color = BLUE;
            else if (plain && is_command(word) == 2 && !strcmp(word, "in")) color = PURPLE;
        }
        while (i < end) {
            from = i;
            if (line[i] == '\'' || line[i] == '"') {
                char q = line[i++];
                while (i < end && line[i] != q) i += line[i] == '\\' && q == '"' && i + 1 < end ? 2 : 1;
                if (i < end) i++;
                put_in(YELLOW_TEXT, line + from, i - from);
            } else if (line[i] == '$') {
                i++;
                if (i < end && line[i] == '{') while (i < end && line[i - 1] != '}') i++;
                else if (i < end && strchr("?!#$*@", line[i])) i++;
                else while (i < end && (alnum(line[i]) || line[i] == '_')) i++;
                put_in(CYAN, line + from, i - from);
            } else {
                while (i < end && !strchr("'\"$", line[i])) i += line[i] == '\\' && i + 1 < end ? 2 : 1;
                if (i > end) i = end;
                put_in(color, line + from, i - from);
            }
        }
    }
}

/* How the last command that began like this went on. */
static const char *guess(void) {
    if (!length || cursor != length) return NULL;
    for (int i = history_count - 1; i >= 0; i--)
        if (starts_with(history[i], line) && history[i][length]) return history[i] + length;
    return NULL;
}

/* Is somebody there to look at colours? (Not if the next keys are waiting.) */
static int quiet_moment(void) {
    pollfd p = {0, POLLIN, 0};
    return poll(&p, 1, 0) == 0;
}

/* Paint the line anew, with a guess in grey behind it. The cursor stays
   where it is, and nothing of this goes to the serial line. */
static void decorate(int with_guess) {
    const char *hints = get_var("SHELL_HINTS");
    if (hints && !strcmp(hints, "off")) return;
    const char *more = with_guess ? guess() : NULL;
    int at = text_cells(line, cursor), all = text_cells(line, length), grey = more ? text_cells(more, (i64)strlen(more)) : 0;
    screen_mirror(0);
    screen_left(at);
    paint_line();
    if (more) put_in(DIM, more, (int)strlen(more));
    screen_color(COLOR_DEFAULT);
    int old = shown_cells > all + grey ? shown_cells - all - grey : 0;
    for (int i = 0; i < old; i++) put(" ", 1);
    screen_left(old + grey + all - at);
    flush();
    screen_mirror(1);
    shown_cells = all + grey;
}

/* ---------------------------------------------------------------- looking for an old command (Ctrl+R) */

/* `show` takes the place of `*cells` cells behind the prompt. */
static void show_instead(const char *show, int *cells) {
    int now = text_cells(show, (i64)strlen(show));
    screen_left(*cells);
    put(show, strlen(show));
    for (int i = now; i < *cells; i++) put(" ", 1);
    if (*cells > now) screen_left(*cells - now);
    *cells = now;
}

/* Returns the key that ended it, to be used as if it had been typed. */
static int search_history(void) {
    char what[100] = "", was[LINE_MAX + 1], show[LINE_MAX + 200];
    int n = 0, at = history_count, cells, end = 0;
    strcpy(was, line);
    decorate(0);
    put(line + cursor, (size_t)(length - cursor));
    cells = text_cells(line, length);
    for (;;) {
        int fits = at < history_count;
        snprintf(show, sizeof(show), "[find: %s%s] %s", what, n && !fits ? " - nothing" : "", fits ? history[at] : was);
        show_instead(show, &cells);
        int c = getkey(), from = at;
        char typed[5];
        if (c == EINTR) continue;
        if (c == CTRL('R')) from = at - 1;
        else if (c == CTRL('S')) {
            for (from = at + 1; from < history_count && !strstr(history[from], what); from++) {}
            if (from < history_count) at = from;
            continue;
        } else if (c == 8) {
            if (n) n = (int)utf8_prev(what, n), what[n] = 0;
            from = history_count - 1;
        } else if (c < KEY_SPECIAL && key_text(c, typed) && n + 5 < (int)sizeof(what)) {
            strcat(what, typed);
            n = (int)strlen(what);
            if (from == history_count) from--;
        } else {
            end = c;
            break;
        }
        if (!n) {
            at = history_count;
            continue;
        }
        if (from >= history_count) from = history_count - 1;
        while (from >= 0 && !strstr(history[from], what)) from--;
        if (from >= 0) at = from;
        else if (c != CTRL('R')) at = history_count;
    }
    int given_up = end == KEY_ESCAPE || end == CTRL('G') || end == CTRL('C') || end < 0;
    copy(line, at < history_count && !given_up ? history[at] : was, sizeof(line));
    length = cursor = (int)strlen(line);
    show_instead(line, &cells);
    shown_cells = cells;
    return given_up && end >= 0 ? 0 : end;
}

/* ---------------------------------------------------------------- reading a line */

/* Where the word before (or behind) the cursor begins (or ends). */
static int word_left(void) {
    int at = cursor;
    while (at > 0 && line[at - 1] == ' ') at--;
    while (at > 0 && line[at - 1] != ' ') at--;
    return at;
}

/* Read one command line into `line`. Returns 0 at end of input. */
static int read_line(void) {
    if (!unfinished) tell_jobs();
    prompt();
    line[0] = 0;
    length = cursor = cancelled = shown_cells = asked_count = 0;
    int browse = history_count; /* history_count means "the line being typed" */
    char stash[LINE_MAX + 1] = "";
    for (;;) {
        int c = getkey();
        if (c == CTRL('R')) {
            c = search_history();
            browse = history_count;
            if (!c) {
                decorate(1);
                continue;
            }
        }
        char typed[5];
        int old_length = text_cells(line, length), old_cursor = text_cells(line, cursor), n;
        if (c == EINTR) continue;
        if (c < 0 || (c == 4 && length == 0)) { /* end of input, or Ctrl+D */
            line[0] = 0;
            return 0;
        }
        if (c == '\n' || c == CTRL('C')) {
            decorate(0); /* (the grey words go) */
            put(line + cursor, (size_t)(length - cursor)); /* leave the cursor after the text */
            if (c == '\n') {
                put("\n", 1);
                return 1;
            }
            put("^C\n", 3);
            line[0] = 0;
            cancelled = 1;
            return 1;
        }
        const char *more = guess();
        if (c == 8) {
            if (cursor > 0) remove_text((int)utf8_prev(line, cursor), cursor);
        } else if (c == KEY_DELETE || c == 4) {
            if (cursor < length) remove_text(cursor, (int)utf8_next(line, length, cursor));
        } else if (c == CTRL('W')) {
            remove_text(word_left(), cursor);
        } else if (c == CTRL('K')) {
            int at = cursor;
            remove_text(at, length);
        } else if (c == CTRL('U')) {
            remove_text(0, cursor);
        } else if (c == CTRL('L')) {
            screen_clear();
            prompt();
            put(line, (size_t)length);
            screen_left(old_length - old_cursor);
            shown_cells = old_length;
        } else if (c == KEY_LEFT) {
            if (cursor > 0) {
                cursor = (int)utf8_prev(line, cursor);
                screen_left(old_cursor - text_cells(line, cursor));
            }
        } else if ((c == KEY_RIGHT || c == KEY_END || c == CTRL('E') || c == CTRL('F')) && more) {
            insert_text(more, (int)strlen(more)); /* what stands there in grey */
        } else if (c == KEY_RIGHT || c == CTRL('F')) {
            int from = cursor;
            cursor = (int)utf8_next(line, length, cursor);
            put(line + from, (size_t)(cursor - from));
        } else if (c == KEY_HOME || c == CTRL('A')) {
            cursor = 0;
            repaint(old_length, old_cursor);
        } else if (c == KEY_END || c == CTRL('E')) {
            cursor = length;
            repaint(old_length, old_cursor);
        } else if (c == '\t') {
            browse = history_count;
            decorate(0);
            complete();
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
        } else if (c < KEY_SPECIAL && (n = key_text(c, typed)) != 0) {
            insert_text(typed, n);
        }
        int all = text_cells(line, length);
        if (all > shown_cells) shown_cells = all;
        if (quiet_moment()) decorate(browse == history_count);
    }
}

/* ---------------------------------------------------------------- the commands typed before */

static char history_file[256];

static void add_history(const char *text, size_t n) {
    if (history_count == HISTORY_MAX) {
        int gone = HISTORY_MAX / 10;
        for (int i = 0; i < gone; i++) free(history[i]);
        memmove(history, history + gone, sizeof(history[0]) * (size_t)(HISTORY_MAX - gone));
        history_count -= gone;
    }
    if (n > LINE_MAX) n = (size_t)utf8_prev(text, LINE_MAX + 1);
    char *one = malloc(n + 1);
    if (!one) return;
    memcpy(one, text, n);
    one[n] = 0;
    for (char *p = one; *p; p++)
        if (*p == '\n') *p = ' ';
    history[history_count++] = one;
}

/* Several shells may write to it: each adds its lines at the end. */
static void remember(const char *text) {
    if (!*text || *text == ' ' || (history_count > 0 && strcmp(history[history_count - 1], text) == 0)) return;
    add_history(text, strlen(text));
    if (!history_file[0]) return;
    int fresh = file_stat(history_file, NULL, NULL) != 0, fd = open(history_file, OPEN_APPEND);
    if (fd < 0) return;
    Text t = {0};
    text_put(&t, history[history_count - 1]);
    text_char(&t, '\n');
    fd_write(fd, t.s, t.n);
    text_free(&t);
    close(fd);
    if (fresh) file_set_mode(history_file, 0600); /* (nobody else's business) */
}

static int write_history(int from) {
    Text t = {0};
    for (int i = from; i < history_count; i++) {
        text_put(&t, history[i]);
        text_char(&t, '\n');
    }
    int result = (int)file_write(history_file, t.s ? t.s : "", t.n);
    file_set_mode(history_file, 0600);
    text_free(&t);
    return result;
}

static void load_history(void) {
    snprintf(history_file, sizeof(history_file), "%s/.history", strcmp(home(), "/") ? home() : "");
    size_t n = 0;
    char *all = file_stat(history_file, NULL, NULL) == 0 ? read_all(history_file, &n) : NULL;
    int lines = 0;
    for (char *s = all; s && s < all + n; lines++) {
        size_t length = strcspn(s, "\n");
        if (length) add_history(s, length);
        s += length + 1;
    }
    free(all);
    if (lines > HISTORY_MAX - 500) write_history(history_count > HISTORY_KEPT ? history_count - HISTORY_KEPT : 0);
}

static int do_history(char **argv, int argc) {
    if (argc > 1 && !strcmp(argv[1], "-c")) {
        while (history_count) free(history[--history_count]);
        if (history_file[0] && write_history(0) < 0) return 1;
        return 0;
    }
    int number = argc > 1 && digit(argv[1][0]);
    for (int i = number && atoi(argv[1]) < history_count ? history_count - atoi(argv[1]) : 0; i < history_count; i++)
        if (argc < 2 || number || strstr(history[i], argv[1])) say("%5d  %s\n", i + 1, history[i]);
    return 0;
}

/* !! is the command before, !12 number 12, !ls the last that began with ls.
   Changes `line`; 0 after complaining. */
static int old_command(void) {
    if (line[0] != '!' || !line[1] || strchr(" =(", line[1])) return 1;
    size_t n = strcspn(line + 1, " ");
    int at = -1;
    if (line[1] == '!') n = 1, at = history_count - 1;
    else if (digit(line[1])) at = atoi(line + 1) - 1;
    else {
        for (at = history_count - 1; at >= 0; at--)
            if (!strncmp(history[at], line + 1, n)) break;
    }
    if (at < 0 || at >= history_count) {
        complain("%s: there was no such command", line);
        return 0;
    }
    char rest[LINE_MAX + 1];
    copy(rest, line + 1 + n, sizeof(rest));
    copy(line, history[at], sizeof(line));
    append(line, rest, sizeof(line));
    printf("%s\n", line);
    return 1;
}
