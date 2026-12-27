/* less - look at a file (or at what comes through a pipe) screen by screen,
   forwards and backwards, and find things in it: less file, ls -l | less
   Usage: less [-N] [-S] [-F] [-i] [+LINE] [+/WORDS] [file]
     -N  number the lines   -S  long lines go on to the right, not on the next line
     -F  just print it if it fits on the screen   -i  capitals never matter when finding
   Keys: arrows, Space and b (a screen on and back), d and u (half of one), g and G (begin and end),
     a number and g (that line), / and ? (find forwards and backwards), n and N (the next, the one before),
     & (only lines with these words), left and right (with -S), h (these keys), q (leave) */
#include "pattern.h"
#include "tools.h"

static int fd;
static const char *title;
static char *data;           /* all that has been read so far */
static size_t have, room;
static size_t *start;        /* where each line begins; one more than there are lines */
static int lines, line_room, ended;
static int *kept, kept_count, filtering; /* with &: the lines that are shown */

static int cols, rows, top, top_row, left_cells; /* first line on the screen, which of its rows, how far to the right */
static int numbers, chop, any_case, if_long;
static pattern *looked_for, *filter;
static char look_text[200], note[160];
static volatile int stop;
static int found_at = -1;    /* the line that n goes on from */

#define BLUE 0x57C7FF
#define YELLOW 0xF3F99D
#define DIM 0x6C7380

static void on_stop(int number) { (void)number, stop = 1; }

/* Read some more. 0 if there is nothing. */
static int read_more(void) {
    if (ended) return 0;
    if (room - have < 65536) {
        size_t more = room ? room * 2 : 1 << 18;
        char *bigger = realloc(data, more + 1);
        if (!bigger) return ended = 1, 0;
        data = bigger, room = more;
    }
    i64 n = read(fd, data + have, 65536);
    if (n == EINTR) return !stop;
    if (n <= 0) {
        ended = 1;
        if (have && data[have - 1] != '\n') data[have++] = '\n', n = 1;
        else return 0;
    }
    for (size_t i = have - (ended ? 1 : 0), end = ended ? have : have + (size_t)n; i < end; i++) {
        if (lines + 2 > line_room) start = must(realloc(start, (size_t)(line_room = line_room * 2 + 4096) * sizeof(size_t)));
        start[0] = 0;
        if (data[i] == '\n') start[++lines] = i + 1;
    }
    if (!ended) have += (size_t)n;
    return 1;
}

static int fits(int number) { return !filter || pattern_find(filter, data + start[number], start[number + 1] - start[number] - 1, 0, (pattern_span[PATTERN_GROUPS]){{0}}); }

/* With a filter: which line of the file is the n-th that is shown? */
static int real(int n) { return filtering ? kept[n] : n; }
static int filtered_to;

/* Have at least this many lines (that are shown), if there are so many. */
static int count_to(int wanted) {
    for (;;) {
        if (filtering) {
            for (; filtered_to < lines && kept_count < wanted && !stop; filtered_to++) {
                if (!fits(filtered_to)) continue;
                if (kept_count % 4096 == 0) kept = must(realloc(kept, sizeof(int) * (size_t)(kept_count + 4096)));
                kept[kept_count++] = filtered_to;
            }
        }
        int now = filtering ? kept_count : lines;
        if (now >= wanted || stop || (!read_more() && (!filtering || filtered_to >= lines))) return now;
    }
}

/* ---------------------------------------------------------------- the lines on the screen */

typedef struct {
    int at;         /* in the line */
    int cells;      /* how wide it is */
    unsigned color; /* 0: as before */
    int bytes;
} piece;

/* The next letter of a line, or a colour. 0 at its end. */
static int next_piece(const char *s, int len, int at, int column, piece *p) {
    if (at >= len) return 0;
    unsigned char c = (unsigned char)s[at];
    p->at = at, p->color = 0, p->bytes = 1, p->cells = 1;
    if (c == 27 && at + 1 < len && s[at + 1] == '[') { /* a colour, or something that is not for us */
        int i = at + 2;
        while (i < len && (unsigned char)s[i] < '@') i++;
        p->bytes = i + 1 - at;
        p->cells = 0;
        if (i < len && s[i] == 'm') {
            if (!strncmp(s + at + 2, "38;2;", 5)) {
                unsigned rgb = 0;
                const char *n = s + at + 7;
                for (int k = 0; k < 3; k++) {
                    rgb = rgb << 8 | (atoi(n) & 255);
                    n += strspn(n, "0123456789");
                    n += *n == ';';
                }
                p->color = rgb | 0x1000000;
            } else p->color = 0x2000000;
        }
    } else if (c == '\t') p->cells = 8 - column % 8;
    else if (c < 32 || c == 127) p->cells = 2;
    else if (c >= 0x80) {
        p->bytes = (int)(utf8_next(s, len, at) - at);
        p->cells = text_cells(s + at, p->bytes);
    }
    return 1;
}

static int margin(void) { return numbers ? 8 : 0; }

/* How many rows it takes. */
static int height_of(int n) {
    if (chop) return 1;
    int line = real(n), len = (int)(start[line + 1] - start[line] - 1), wide = cols - margin(), tall = 1, x = 0;
    const char *s = data + start[line];
    piece p;
    for (int at = 0; next_piece(s, len, at, x, &p); at += p.bytes) {
        if (x + p.cells > wide) tall++, x = 0;
        x += p.cells;
    }
    return tall;
}

/* Print rows first... of a line, at most `most`, from this row of the screen
   on (-1: wherever the cursor is). How many that were. */
static int print_line(int n, int first, int most, int at_row) {
    int line = real(n), len = (int)(start[line + 1] - start[line] - 1), wide = cols - margin(), row = 0, x = 0, shown = 0;
    const char *s = data + start[line];
    if (len && s[len - 1] == '\r') len--;
    pattern_span hit[PATTERN_GROUPS] = {{-1, -1}};
    int has_hit = looked_for && pattern_find(looked_for, s, (size_t)len, 0, hit), lit = 0;
    unsigned color = 0;
    piece p;
    if (numbers && first == 0) {
        screen_color(DIM);
        printf("%6d  ", line + 1);
        screen_color(COLOR_DEFAULT);
    } else if (numbers) printf("%8s", "");
    for (int at = 0; next_piece(s, len, at, x, &p); at += p.bytes) {
        while (has_hit && at >= hit[0].to) has_hit = hit[0].to < len && pattern_find(looked_for, s, (size_t)len, (size_t)(hit[0].to > hit[0].from ? hit[0].to : hit[0].to + 1), hit);
        int now = has_hit && at >= hit[0].from && at < hit[0].to;
        if (p.color) color = p.color;
        if (now != lit || p.color) {
            screen_color(now ? YELLOW : color & 0x1000000 ? color & 0xFFFFFF : COLOR_DEFAULT);
            lit = now;
        }
        if (!p.cells) continue;
        if (chop) {
            if (x >= left_cells && x + p.cells - left_cells <= wide) goto show;
            x += p.cells;
            continue;
        }
        if (x + p.cells > wide) {
            int full = x == wide;
            row++;
            x = 0;
            if (row > first) {
                if (++shown == most) goto done;
                if (at_row >= 0) flush(), screen_goto(0, at_row + shown);
                else if (!full) printf("\n");
                if (numbers) printf("%8s", "");
            }
        }
        if (row >= first) {
        show:
            if (s[at] == '\t') printf("%*s", p.cells, "");
            else if ((unsigned char)s[at] < 32 || s[at] == 127) printf("^%c", s[at] ^ 64);
            else printf("%.*s", p.bytes, s + at);
        }
        x += p.cells;
    }
    shown++;
done:
    if (lit || color) screen_color(COLOR_DEFAULT);
    return shown;
}

static void draw(void) {
    screen_mirror(0);
    screen_goto(0, 0);
    int row = 0, n = top, first = top_row;
    /* (Each line's end is cleared before it is written: no flicker.) */
    while (row < rows - 1) {
        if (count_to(n + 1) <= n) {
            screen_goto(0, row);
            screen_clear_eol();
            if (row) {
                screen_color(DIM);
                printf("~");
                screen_color(COLOR_DEFAULT);
            }
            flush();
            row++;
            continue;
        }
        int tall = height_of(n) - first;
        for (int k = 0; k < tall && row + k < rows - 1; k++) {
            screen_goto(0, row + k);
            screen_clear_eol();
        }
        screen_goto(0, row);
        row += print_line(n++, first, rows - 1 - row, row);
        flush();
        first = 0;
    }
    screen_goto(0, rows - 1);
    screen_clear_eol();
    int all = filtering ? kept_count : lines, last = n < all ? n : all;
    char status[300];
    if (note[0]) snprintf(status, sizeof(status), "%s", note);
    else if (count_to(n + 1) <= n && ended) snprintf(status, sizeof(status), "%s  %d-%d of %d (end)   q leaves, h help", title, all ? top + 1 : 0, last, all);
    else if (ended) snprintf(status, sizeof(status), "%s  %d-%d of %d (%d%%)   q leaves, h help", title, top + 1, last, all, (int)((i64)last * 100 / all));
    else snprintf(status, sizeof(status), "%s  %d-%d   q leaves, h help", title, top + 1, last);
    note[0] = 0;
    screen_color(BLUE);
    printf("%.*s", (int)text_fit(status, (i64)strlen(status), cols - 1), status);
    screen_color(COLOR_DEFAULT);
    flush();
    screen_mirror(1);
}

/* Go so many rows down (or up). */
static void move(int by) {
    for (; by > 0; by--) {
        /* Not further than until the last line is at the bottom. */
        int room_left = rows - 1 + top_row, n = top;
        while (room_left >= 0 && count_to(n + 1) > n) room_left -= height_of(n++);
        if (room_left >= 0) break;
        if (++top_row >= height_of(top)) top++, top_row = 0;
    }
    for (; by < 0; by++) {
        if (top_row) top_row--;
        else if (top) top--, top_row = height_of(top) - 1;
        else break;
    }
}

static void to_end(void) {
    int all = count_to(1 << 30);
    if (!all) return;
    top = all - 1;
    top_row = height_of(top) - 1;
    move(-(rows - 2));
}

static void to_line(int n) {
    int all = count_to(n + 1);
    top = n < all ? n : all ? all - 1 : 0;
    top_row = 0;
    move(0);
}

static pattern *make_pattern(const char *text) {
    int capitals = 0;
    for (const char *s = text; *s; s++) capitals |= *s >= 'A' && *s <= 'Z';
    const char *why = NULL;
    pattern *p = pattern_new(text, PATTERN_EXTENDED | (any_case || !capitals ? PATTERN_ANY_CASE : 0), &why);
    if (!p) snprintf(note, sizeof(note), "%s: %s", text, why ? why : "makes no sense");
    return p;
}

/* The next line with what is looked for, from `from` on. */
static void find(int from, int by) {
    if (!looked_for) {
        strcpy(note, "nothing to look for yet: / and a word");
        return;
    }
    for (int n = from; n >= 0 && !stop && count_to(n + 1) > n; n += by) {
        int line = real(n);
        pattern_span hit[PATTERN_GROUPS];
        if (!pattern_find(looked_for, data + start[line], start[line + 1] - start[line] - 1, 0, hit)) continue;
        top = n;
        top_row = 0;
        if (n > 2) move(-2); /* (with a little of what is before it) */
        found_at = n;
        return;
    }
    snprintf(note, sizeof(note), stop ? "stopped" : by > 0 ? "%s: not found below" : "%s: not found above", look_text);
}

/* Ask for a line of text at the bottom. 0 if it was given up. */
static int ask(const char *sign, char *into, int max) {
    int n = 0;
    into[0] = 0;
    for (;;) {
        screen_mirror(0);
        screen_goto(0, rows - 1);
        screen_clear_eol();
        printf("%s%s", sign, into);
        flush();
        screen_mirror(1);
        int c = console_key();
        if (c == EINTR && stop) return stop = 0;
        if (c == EINTR) continue;
        if (c == '\n') return 1;
        if (c < 0 || c == KEY_ESCAPE || (c == 8 && !n)) return 0;
        if (c == 8 || c < KEY_SPECIAL) text_edit(into, (size_t)max, &n, c);
    }
}

static void help(void) {
    static const char *const KEYS[][2] = {
        {"Up, Down, Enter", "a line up or down"}, {"Space, f, b, PgUp, PgDn", "a screen on or back"}, {"d, u", "half a screen"},
        {"g, G, Home, End", "the beginning, the end"}, {"120 and g", "line 120"}, {"Left, Right", "sideways (with -S)"},
        {"/words", "find forwards"}, {"?words", "find backwards"}, {"n, N", "the next place, the one before"},
        {"&words", "only the lines with these words; & and Enter: all again"}, {"-N, -S, -i", "numbers, long lines, capitals: on or off"}, {"Ctrl+Z", "back to the shell; fg returns"}, {"q", "leave"},
    };
    screen_mirror(0);
    screen_clear();
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
        screen_color(YELLOW);
        printf("  %-26s", KEYS[i][0]);
        screen_color(COLOR_DEFAULT);
        printf("%s\n", KEYS[i][1]);
    }
    printf("\n  (what is found can be a pattern: ^begin, end$, a.*b, one|two)\n");
    flush();
    screen_mirror(1);
    while (console_key() == EINTR && !stop) {}
}

int main(int argc, char **argv) {
    const char *name = NULL, *first = NULL;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '+') first = argv[i] + 1;
        else if (argv[i][0] == '-' && argv[i][1]) {
            for (const char *o = argv[i] + 1; *o; o++) {
                if (*o == 'N') numbers = 1;
                else if (*o == 'S') chop = 1;
                else if (*o == 'F') if_long = 1;
                else if (*o == 'i' || *o == 'I') any_case = 1;
                else if (!strchr("RXrX", *o)) {
                    eprintf("less: there is no option -%c\n", *o);
                    return 1;
                }
            }
        } else name = argv[i];
    }
    if (!name && isatty(0)) {
        eprintf("usage: less [-N] [-S] [-F] [-i] [+LINE] [+/WORDS] [file]\n");
        return 1;
    }
    fd = name && strcmp(name, "-") ? open(name, OPEN_READ) : 0;
    if (fd < 0) {
        eprintf("less: %s: %s\n", name, last_error());
        return 1;
    }
    title = name ? name : "(pipe)";
    start = must(calloc(4096, sizeof(size_t)));
    line_room = 4096;
    screen_size(&cols, &rows);
    if (!isatty(1)) { /* only one more in a pipeline */
        while (read_more() || !ended) {
            fd_write(1, data, have);
            have = 0, lines = 0;
        }
        return 0;
    }
    while (fd && have < 4 << 20 && read_more()) {} /* (to say how long it is; a pipe may take its time) */
    if (if_long) {
        int tall = 0, n = 0;
        while (tall < rows - 1 && count_to(n + 1) > n) tall += height_of(n++);
        if (tall < rows - 1) {
            for (int i = 0; i < n; i++) {
                print_line(i, 0, 1 << 30, -1);
                printf("\n");
            }
            return 0;
        }
    }
    signal(SIGINT, on_stop);
    signal(SIGTSTP, SIG_IGN); /* (Ctrl+Z comes as a key) */
    if (first && first[0] == '/' && first[1]) {
        snprintf(look_text, sizeof(look_text), "%s", first + 1);
        looked_for = make_pattern(look_text);
        if (looked_for) find(0, 1);
    } else if (first) to_line(atoi(first) - 1 > 0 ? atoi(first) - 1 : 0);

    int number = 0, has_number = 0, backwards = 0;
    for (;;) {
        screen_size(&cols, &rows);
        draw();
        stop = 0;
        int c = console_key(), page = rows - 2 > 1 ? rows - 2 : 1, times = has_number ? number : 1;
        if (c == EINTR) continue;
        if (c < 0 || c == 'q' || c == 'Q' || c == KEY_ESCAPE) break;
        if (c >= '0' && c <= '9') {
            number = number * 10 + c - '0';
            if (number > 100000000) number = 0;
            has_number = 1;
            snprintf(note, sizeof(note), ":%d", number);
            continue;
        }
        char text[200];
        if (c == KEY_DOWN || c == '\n' || c == 'j') move(times);
        else if (c == KEY_UP || c == 'k' || c == 'y') move(-times);
        else if (c == ' ' || c == 'f' || c == KEY_PAGE_DOWN) move(page);
        else if (c == 'b' || c == KEY_PAGE_UP) move(-page);
        else if (c == 'd') move(rows / 2);
        else if (c == 'u') move(-rows / 2);
        else if (c == 'g' || c == '<' || c == KEY_HOME || (c == 'G' && has_number)) to_line(has_number && number ? number - 1 : 0);
        else if (c == 'G' || c == '>' || c == KEY_END) to_end();
        else if (c == KEY_RIGHT && chop) left_cells += cols / 2;
        else if (c == KEY_LEFT && chop) left_cells = left_cells > cols / 2 ? left_cells - cols / 2 : 0;
        else if (c == 'h' || c == 'H') help();
        else if (c == '/' || c == '?') {
            backwards = c == '?';
            if (ask(backwards ? "?" : "/", text, sizeof(text))) {
                if (text[0]) {
                    pattern *p = make_pattern(text);
                    if (p) {
                        pattern_free(looked_for);
                        looked_for = p;
                        strcpy(look_text, text);
                    }
                    if (p) find(backwards ? top - 1 : top, backwards ? -1 : 1);
                } else find(found_at >= 0 ? found_at + (backwards ? -1 : 1) : top, backwards ? -1 : 1);
            }
        } else if (c == 'n' || c == 'N') {
            int by = (c == 'n') == !backwards ? 1 : -1;
            find((found_at >= 0 ? found_at : top) + by, by);
        } else if (c == '&') {
            if (ask("&", text, sizeof(text))) {
                pattern *p = text[0] ? make_pattern(text) : NULL;
                if (p || !text[0]) {
                    pattern_free(filter);
                    filter = p;
                    filtering = p != NULL;
                    kept_count = filtered_to = top = top_row = 0;
                    found_at = -1;
                }
            }
        } else if (c == '-') {
            int o = console_key();
            if (o == 'N') numbers = !numbers;
            else if (o == 'S') chop = !chop, top_row = left_cells = 0;
            else if (o == 'i' || o == 'I') any_case = !any_case;
        } else if (c == ('Z' & 31)) {
            screen_goto(0, rows - 1);
            screen_clear_eol();
            job_stop();
        } else if (c == ('L' & 31)) screen_clear();
        number = has_number = 0;
    }
    screen_goto(0, rows - 1);
    screen_clear_eol();
    flush();
    return 0;
}
