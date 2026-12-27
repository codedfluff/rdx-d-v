/* What a terminal shows: a grid of characters, the lines that went off its
   top, and the escape sequences that change it. Nothing here knows about
   windows, so tools/fuzz can try it with any bytes at all.
   (Included from terminal.c.)

   Programs of RDX and those of other systems expect slightly different
   things. Unless "ESC [ ? 7700 h" says otherwise (what ssh sends), it is as
   on the RDX console: \n goes to the beginning of the line too, \b wipes
   out, tabs are 4 wide, going left goes on in the line above; and keys like
   the arrows are sent as one byte (see terminal.c). */

#define MAX_COLS 500
#define MAX_ROWS 300
#ifdef RDX_FUZZ
#define HISTORY 40
#else
#define HISTORY 10000
#endif

#define BG 0x0B0E14
#define FG 0xD0D4DC

/* In the top byte of a cell's fg. */
#define S_BOLD 0x01000000u
#define S_DIM 0x02000000u
#define S_ITALIC 0x04000000u
#define S_UNDER 0x08000000u
#define S_INVERSE 0x10000000u
#define S_HIDDEN 0x20000000u
#define S_STRIKE 0x40000000u
/* In that of its bg: there is one, and which link this is part of. */
#define B_SET 0x01000000u
#define B_LINK 25
#define LINKS 127

typedef struct {
    unsigned ch; /* a character, or HALF */
    unsigned fg, bg;
    unsigned short mark[2]; /* accents that go on it */
} Cell;

#define HALF 1 /* the right half of the wide character before it */

typedef struct {
    Cell *cells;
    int len;     /* how many there are (on the screen: always all) */
    int wrapped; /* the line goes on in the next row */
} Row;

typedef struct {
    int x, y;
    unsigned fg, bg;
    int charset;
} Place;

typedef struct Screen {
    int cols, rows;
    Row *grid;              /* the rows shown: main or other */
    Row main[MAX_ROWS], other[MAX_ROWS];
    int on_other;           /* a full-screen program has one of its own */
    Row *history;           /* a ring */
    int history_count, history_next;
    i64 gone;               /* lines that fell out of it: every line keeps its number */

    int cx, cy, top, bottom; /* the rows from top to bottom scroll */
    unsigned fg, bg;
    int charset, charsets[2]; /* '0': lines and corners in place of letters */
    Place saved, saved_main;
    unsigned char tabs[MAX_COLS];

    int strict, no_wrap, insert, origin, hidden, app_keys, paste_marks, mouse, mouse_sgr, tell_focus, cursor_shape;
    unsigned last;          /* the last character, for "again" */

    int state, count, params[32];
    unsigned char sub[32];  /* this one came after a : */
    char prefix, middle;
    char text[2048];        /* of ESC ] ... */
    int text_len;
    char part[4];           /* bytes of a character that is not complete */
    int part_len;

    char *link[LINKS];      /* addresses given with ESC ] 8 */
    int next_link, link_now;

    unsigned char dirty[MAX_ROWS];
    int all_dirty;
    int bell;
    char title[200], folder[300];
    int new_title, new_folder;
    char answer[512];       /* what the program asked for */
    int answer_len;
} Screen;

static Cell blank_of(const Screen *s) { return (Cell){' ', FG, s->bg & 0x01FFFFFF, {0, 0}}; }

static void clear_cells(const Screen *s, Row *row, int from, int to) {
    Cell blank = blank_of(s);
    for (int c = from; c < to; c++) row->cells[c] = blank;
}

static void *need(void *p) {
    if (p) return p;
    eprintf("terminal: out of memory\n");
    exit(1);
}

static void new_row(const Screen *s, Row *row, int cols) {
    row->cells = need(malloc(sizeof(Cell) * (size_t)cols));
    row->len = cols;
    row->wrapped = 0;
    clear_cells(s, row, 0, cols);
}

static void touch_all(Screen *s) { s->all_dirty = 1; }

static void default_tabs(Screen *s) {
    for (int i = 0; i < MAX_COLS; i++) s->tabs[i] = i % (s->strict ? 8 : 4) == 0;
}

/* Everything but the letters on it as it was in the beginning. */
static void reset_modes(Screen *s) {
    s->top = 0;
    s->bottom = s->rows - 1;
    s->fg = FG;
    s->bg = 0;
    s->charset = 0;
    s->charsets[0] = s->charsets[1] = 'B';
    s->no_wrap = s->insert = s->origin = s->hidden = s->app_keys = s->paste_marks = s->mouse = s->mouse_sgr = s->tell_focus = s->cursor_shape = 0;
    s->link_now = 0;
    default_tabs(s);
}

static void screen_init(Screen *s, int cols, int rows) {
    memset(s, 0, sizeof(*s));
    s->cols = cols;
    s->rows = rows;
    s->grid = s->main;
    s->history = need(calloc(HISTORY, sizeof(Row)));
    reset_modes(s);
    for (int r = 0; r < rows; r++) new_row(s, &s->main[r], cols), new_row(s, &s->other[r], cols);
    touch_all(s);
}

static void screen_free(Screen *s) {
    for (int r = 0; r < s->rows; r++) free(s->main[r].cells), free(s->other[r].cells);
    for (int i = 0; i < HISTORY; i++) free(s->history[i].cells);
    for (int i = 0; i < LINKS; i++) free(s->link[i]);
    free(s->history);
    memset(s, 0, sizeof(*s));
}

/* ---------------------------------------------------------------- lines and their numbers */

static i64 first_line(const Screen *s) { return s->gone; }
static i64 screen_line(const Screen *s) { return s->gone + s->history_count; } /* of the first row shown */
static i64 end_line(const Screen *s) { return screen_line(s) + s->rows; }

static const Row *line_at(const Screen *s, i64 n) {
    if (n < first_line(s) || n >= end_line(s)) return NULL;
    if (n >= screen_line(s)) return &s->grid[n - screen_line(s)];
    int back = (int)(screen_line(s) - n);
    return &s->history[(s->history_next - back + HISTORY) % HISTORY];
}

/* How much of it is not blank. */
static int used_cells(const Row *row) {
    int n = row->len;
    while (n && (row->cells[n - 1].ch == ' ' || !row->cells[n - 1].ch) && !(row->cells[n - 1].bg & B_SET) && !(row->cells[n - 1].fg & (S_UNDER | S_INVERSE | S_STRIKE))) n--;
    return n;
}

static void drop_history(Screen *s) {
    for (int i = 0; i < HISTORY; i++) free(s->history[i].cells), s->history[i].cells = NULL;
    s->gone += s->history_count;
    s->history_count = s->history_next = 0;
    touch_all(s);
}

static void keep_row(Screen *s, const Row *row) {
    Row *to = &s->history[s->history_next];
    free(to->cells);
    to->len = row->wrapped ? row->len : used_cells(row);
    to->wrapped = row->wrapped;
    to->cells = need(malloc(sizeof(Cell) * (size_t)(to->len ? to->len : 1)));
    memcpy(to->cells, row->cells, sizeof(Cell) * (size_t)to->len);
    s->history_next = (s->history_next + 1) % HISTORY;
    if (s->history_count < HISTORY) s->history_count++;
    else s->gone++;
}

/* ---------------------------------------------------------------- moving rows */

static void touch_rows(Screen *s, int from, int to) {
    for (int r = from; r <= to; r++) s->dirty[r] = 1;
}

static void scroll_up(Screen *s, int top, int bottom, int by) {
    if (by > bottom - top + 1) by = bottom - top + 1;
    for (int i = 0; i < by; i++) {
        if (top == 0 && !s->on_other) keep_row(s, &s->grid[0]);
        Row first = s->grid[top];
        memmove(&s->grid[top], &s->grid[top + 1], sizeof(Row) * (size_t)(bottom - top));
        first.wrapped = 0;
        clear_cells(s, &first, 0, s->cols);
        s->grid[bottom] = first;
    }
    if (top == 0 && bottom == s->rows - 1) touch_all(s);
    else touch_rows(s, top, bottom);
}

static void scroll_down(Screen *s, int top, int bottom, int by) {
    if (by > bottom - top + 1) by = bottom - top + 1;
    for (int i = 0; i < by; i++) {
        Row last = s->grid[bottom];
        memmove(&s->grid[top + 1], &s->grid[top], sizeof(Row) * (size_t)(bottom - top));
        last.wrapped = 0;
        clear_cells(s, &last, 0, s->cols);
        s->grid[top] = last;
    }
    touch_rows(s, top, bottom);
}

static void line_down(Screen *s) {
    if (s->cy == s->bottom) scroll_up(s, s->top, s->bottom, 1);
    else if (s->cy < s->rows - 1) s->cy++;
}

static void line_up(Screen *s) {
    if (s->cy == s->top) scroll_down(s, s->top, s->bottom, 1);
    else if (s->cy > 0) s->cy--;
}

/* ---------------------------------------------------------------- writing */

/* Change a cell of the cursor's row; of a wide character that loses one
   half, the other goes too. */
static void set_cell(Screen *s, int c, Cell to) {
    Cell *row = s->grid[s->cy].cells;
    if (row[c].ch == HALF && to.ch != HALF && c) row[c - 1] = blank_of(s);
    if (c + 1 < s->cols && row[c + 1].ch == HALF) row[c + 1] = blank_of(s);
    row[c] = to;
}

/* The line-drawing letters of ESC ( 0, from ` to ~. */
static const unsigned short DRAWN[] = {0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0xB0, 0xB1, 0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C, 0x23BA,
                                       0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534, 0x252C, 0x2502, 0x2264, 0x2265, 0x3C0, 0x2260, 0xA3, 0xB7};

static void put_character(Screen *s, unsigned code) {
    if (code >= '`' && code <= '~' && s->charsets[s->charset] == '0') code = DRAWN[code - '`'];
    int width = utf8_cells(code);
    if (!width) { /* an accent: onto the letter before */
        int c = (s->cx < s->cols ? s->cx : s->cols) - 1;
        Cell *row = s->grid[s->cy].cells;
        if (c > 0 && row[c].ch == HALF) c--;
        if (c < 0 || code > 0xFFFF || (code >= 0x200B && code <= 0x200F) || (code >= 0xFE00 && code <= 0xFE0F)) return;
        unsigned short *mark = row[c].mark;
        if (!mark[0]) mark[0] = (unsigned short)code;
        else if (!mark[1]) mark[1] = (unsigned short)code;
        s->dirty[s->cy] = 1;
        return;
    }
    if (width > s->cols) return;
    if (s->cx + width > s->cols) {
        if (s->no_wrap) s->cx = s->cols - width;
        else {
            s->grid[s->cy].wrapped = 1;
            s->dirty[s->cy] = 1;
            s->cx = 0;
            line_down(s);
        }
    }
    s->last = code;
    Cell *row = s->grid[s->cy].cells;
    if (s->insert) {
        memmove(row + s->cx + width, row + s->cx, sizeof(Cell) * (size_t)(s->cols - s->cx - width));
        if (row[s->cols - 1].ch != HALF && utf8_cells(row[s->cols - 1].ch) == 2) row[s->cols - 1] = blank_of(s); /* (its other half fell off) */
    }
    unsigned bg = s->bg | (unsigned)s->link_now << B_LINK;
    set_cell(s, s->cx, (Cell){code, s->fg, bg, {0, 0}});
    if (width == 2) {
        set_cell(s, s->cx + 1, blank_of(s)); /* (what was there goes, with its other half) */
        s->grid[s->cy].cells[s->cx + 1] = (Cell){HALF, s->fg, bg, {0, 0}};
        s->grid[s->cy].cells[s->cx] = (Cell){code, s->fg, bg, {0, 0}};
    }
    s->cx += width;
    if (s->cx == s->cols) s->grid[s->cy].wrapped = 0; /* (until something follows) */
    s->dirty[s->cy] = 1;
}

static void wipe(Screen *s, int row, int from, int to) {
    Row *r = &s->grid[row];
    if (from >= to) return;
    if (from > 0 && r->cells[from].ch == HALF) from--;
    if (to < s->cols && r->cells[to].ch == HALF) to++;
    clear_cells(s, r, from, to);
    if (to == s->cols) r->wrapped = 0;
    s->dirty[row] = 1;
}

/* ---------------------------------------------------------------- the other screen */

static void save_place(Screen *s, Place *p) { *p = (Place){s->cx, s->cy, s->fg, s->bg, s->charset}; }

static void keep_inside(Screen *s) {
    if (s->cx > s->cols) s->cx = s->cols;
    if (s->cy > s->rows - 1) s->cy = s->rows - 1;
    if (s->cx < 0) s->cx = 0;
    if (s->cy < 0) s->cy = 0;
}

static void restore_place(Screen *s, const Place *p) {
    s->cx = p->x, s->cy = p->y;
    s->fg = p->fg ? p->fg : FG, s->bg = p->bg;
    s->charset = p->charset;
    keep_inside(s);
}

static void use_other(Screen *s, int on) {
    if (on == s->on_other) return;
    if (on) save_place(s, &s->saved_main);
    s->on_other = on;
    s->grid = on ? s->other : s->main;
    if (on) {
        for (int r = 0; r < s->rows; r++) clear_cells(s, &s->other[r], 0, s->cols), s->other[r].wrapped = 0;
    } else restore_place(s, &s->saved_main);
    s->top = 0;
    s->bottom = s->rows - 1;
    touch_all(s);
}

static void full_reset(Screen *s) {
    use_other(s, 0);
    s->strict = 0;
    reset_modes(s);
    for (int r = 0; r < s->rows; r++) clear_cells(s, &s->grid[r], 0, s->cols), s->grid[r].wrapped = 0;
    s->cx = s->cy = 0;
    touch_all(s);
}

/* ---------------------------------------------------------------- escape sequences */

static const unsigned ANSI[16] = {0x2E3440, 0xFF5C57, 0x5AF78E, 0xF3F99D, 0x57C7FF, 0xFF6AC1, 0x9AEDFE, 0xD0D4DC,
                                  0x6C7380, 0xFF8A85, 0x8CFFB0, 0xFAFFC8, 0x8FDBFF, 0xFF9CD8, 0xC6F7FF, 0xFFFFFF};

static unsigned color_256(int n) {
    n &= 255;
    if (n < 16) return ANSI[n];
    if (n >= 232) return (unsigned)(8 + (n - 232) * 10) * 0x10101u;
    n -= 16;
    int r = n / 36, g = n / 6 % 6, b = n % 6;
    return (unsigned)(r ? 55 + 40 * r : 0) << 16 | (unsigned)(g ? 55 + 40 * g : 0) << 8 | (unsigned)(b ? 55 + 40 * b : 0);
}

static int param(const Screen *s, int i, int none) { return i < s->count && s->params[i] > 0 ? s->params[i] : none; }

/* 38 or 48 and what follows: 5;N or 2;R;G;B, also with : between them. Moves
   *i to the last number used. 0 if it is no colour. */
static int color_of(const Screen *s, int *i, unsigned *color) {
    int at = *i + 1, subs = 0;
    if (at >= s->count) return 0;
    while (at + subs < s->count && s->sub[at + subs]) subs++;
    int kind = s->params[at], result = 0;
    if (kind == 5) {
        if (at + 1 < s->count) *color = color_256(s->params[at + 1]), result = 1;
        *i = at + 1;
    } else if (kind == 2) {
        int from = at + 1 + (subs >= 5); /* (2:SPACE:R:G:B) */
        if (from + 2 < s->count) *color = (unsigned)(s->params[from] & 255) << 16 | (unsigned)(s->params[from + 1] & 255) << 8 | (unsigned)(s->params[from + 2] & 255), result = 1;
        *i = from + 2;
    } else *i = at;
    if (subs) *i = at + subs - 1;
    return result;
}

static void set_look(Screen *s) {
    static const unsigned ON[10] = {0, S_BOLD, S_DIM, S_ITALIC, S_UNDER, 0, 0, S_INVERSE, S_HIDDEN, S_STRIKE};
    if (!s->count) s->count = 1, s->params[0] = 0;
    for (int i = 0; i < s->count; i++) {
        int p = s->params[i];
        unsigned style = s->fg & 0xFF000000u, color;
        if (p == 0) s->fg = FG, s->bg = 0;
        else if (p < 10) {
            if (p == 4 && i + 1 < s->count && s->sub[i + 1]) { /* (4:3 is a wave; a line will do) */
                if (s->params[++i]) s->fg |= S_UNDER;
                else s->fg &= ~S_UNDER;
            } else s->fg |= ON[p];
        } else if (p == 21) s->fg |= S_UNDER;
        else if (p == 22) s->fg &= ~(S_BOLD | S_DIM);
        else if (p == 23) s->fg &= ~S_ITALIC;
        else if (p == 24) s->fg &= ~S_UNDER;
        else if (p == 27) s->fg &= ~S_INVERSE;
        else if (p == 28) s->fg &= ~S_HIDDEN;
        else if (p == 29) s->fg &= ~S_STRIKE;
        else if (p >= 30 && p <= 37) s->fg = style | ANSI[p - 30];
        else if (p >= 90 && p <= 97) s->fg = style | ANSI[p - 90 + 8];
        else if (p == 39) s->fg = style | FG;
        else if (p >= 40 && p <= 47) s->bg = B_SET | ANSI[p - 40];
        else if (p >= 100 && p <= 107) s->bg = B_SET | ANSI[p - 100 + 8];
        else if (p == 49) s->bg = 0;
        else if (p == 38 && color_of(s, &i, &color)) s->fg = style | color;
        else if (p == 48 && color_of(s, &i, &color)) s->bg = B_SET | color;
        else if (p == 58) color_of(s, &i, &color); /* (the underline's own) */
    }
}

static void reply(Screen *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int room = (int)sizeof(s->answer) - s->answer_len, n = vsnprintf(s->answer + s->answer_len, (size_t)room, fmt, ap);
    va_end(ap);
    if (n > 0 && n < room) s->answer_len += n;
}

static void set_mode(Screen *s, int on) {
    for (int i = 0; i < s->count; i++) {
        int p = s->params[i];
        if (!s->prefix) {
            if (p == 4) s->insert = on;
            continue;
        }
        if (s->prefix != '?') continue;
        switch (p) {
        case 1: s->app_keys = on; break;
        case 6: s->origin = on; s->cx = 0; s->cy = on ? s->top : 0; break;
        case 7: s->no_wrap = !on; break;
        case 25: s->hidden = !on; s->dirty[s->cy] = 1; break;
        case 9: case 1000: case 1002: case 1003: s->mouse = on ? p : 0; break;
        case 1004: s->tell_focus = on; break;
        case 1006: s->mouse_sgr = on; break;
        case 47: case 1047: case 1049: use_other(s, on); break;
        case 1048:
            if (on) save_place(s, &s->saved);
            else restore_place(s, &s->saved);
            break;
        case 2004: s->paste_marks = on; break;
        case 7700: s->strict = on; default_tabs(s); break;
        }
    }
}

static void go_to(Screen *s, int row, int col) {
    int top = s->origin ? s->top : 0, bottom = s->origin ? s->bottom : s->rows - 1;
    row = row < 1 ? 1 : row > MAX_ROWS ? MAX_ROWS : row;
    s->cy = top + row - 1 > bottom ? bottom : top + row - 1;
    s->cx = col < 1 ? 0 : col > s->cols ? s->cols - 1 : col - 1;
}

static void control_sequence(Screen *s, char last) {
    int n = param(s, 0, 1), was = s->cy;
    if (n > 10000) n = 10000;
    if (s->middle) {
        if (s->middle == ' ' && last == 'q') s->cursor_shape = s->count ? s->params[0] : 0;
        else if (s->middle == '!' && last == 'p') reset_modes(s);
        else if (s->middle == '$' && last == 'p' && s->prefix == '?') reply(s, "\x1b[?%d;0$y", param(s, 0, 0)); /* (not known) */
        s->dirty[s->cy] = 1;
        return;
    }
    if (s->prefix && !strchr("hlcnJK", last)) return;
    switch (last) {
    case 'A': case 'F':
        s->cy = s->cy - n < (s->cy >= s->top ? s->top : 0) ? (s->cy >= s->top ? s->top : 0) : s->cy - n;
        if (last == 'F') s->cx = 0;
        break;
    case 'B': case 'E': case 'e': {
        int most = s->cy <= s->bottom ? s->bottom : s->rows - 1;
        s->cy = s->cy + n > most ? most : s->cy + n;
        if (last == 'E') s->cx = 0;
        break;
    }
    case 'C': case 'a': s->cx = s->cx + n >= s->cols ? s->cols - 1 : s->cx + n; break;
    case 'D':
        if (s->strict) {
            if (s->cx >= s->cols) s->cx = s->cols - 1;
            s->cx = s->cx > n ? s->cx - n : 0;
            break;
        }
        while (n--) {
            if (s->cx > 0) s->cx--;
            else if (s->cy > 0) s->cy--, s->cx = s->cols - 1;
        }
        break;
    case 'G': case '`': s->cx = n > s->cols ? s->cols - 1 : n - 1; break;
    case 'd': go_to(s, n, s->cx + 1); break;
    case 'H': case 'f': go_to(s, n, param(s, 1, 1)); break;
    case 'J': {
        int what = param(s, 0, 0);
        if (what == 0) {
            wipe(s, s->cy, s->cx < s->cols ? s->cx : s->cols, s->cols);
            for (int r = s->cy + 1; r < s->rows; r++) wipe(s, r, 0, s->cols);
        } else if (what == 1) {
            for (int r = 0; r < s->cy; r++) wipe(s, r, 0, s->cols);
            wipe(s, s->cy, 0, s->cx < s->cols ? s->cx + 1 : s->cols);
        } else if (what == 2) {
            for (int r = 0; r < s->rows; r++) wipe(s, r, 0, s->cols);
        } else if (what == 3) drop_history(s);
        break;
    }
    case 'K': {
        int what = param(s, 0, 0);
        wipe(s, s->cy, what ? 0 : s->cx < s->cols ? s->cx : s->cols, what == 1 && s->cx < s->cols ? s->cx + 1 : s->cols);
        break;
    }
    case 'L': case 'M':
        if (s->cy < s->top || s->cy > s->bottom) break;
        if (last == 'L') scroll_down(s, s->cy, s->bottom, n);
        else {
            int history = s->on_other; /* (these lines are deleted, not scrolled away) */
            s->on_other = 1;
            scroll_up(s, s->cy, s->bottom, n);
            s->on_other = history;
        }
        s->cx = 0;
        break;
    case 'P': case '@': case 'X': {
        if (s->cx >= s->cols) s->cx = s->cols - 1;
        Cell *row = s->grid[s->cy].cells;
        int rest = s->cols - s->cx;
        if (n > rest) n = rest;
        if (row[s->cx].ch == HALF) row[s->cx - 1] = blank_of(s), row[s->cx] = blank_of(s);
        if (last == 'P') {
            if (s->cx + n < s->cols && row[s->cx + n].ch == HALF) row[s->cx + n] = blank_of(s);
            memmove(row + s->cx, row + s->cx + n, sizeof(Cell) * (size_t)(rest - n));
            clear_cells(s, &s->grid[s->cy], s->cols - n, s->cols);
        } else if (last == '@') {
            memmove(row + s->cx + n, row + s->cx, sizeof(Cell) * (size_t)(rest - n));
            clear_cells(s, &s->grid[s->cy], s->cx, s->cx + n);
            if (row[s->cols - 1].ch != HALF && utf8_cells(row[s->cols - 1].ch) == 2) row[s->cols - 1] = blank_of(s);
        } else wipe(s, s->cy, s->cx, s->cx + n);
        break;
    }
    case 'S': scroll_up(s, s->top, s->bottom, n); break;
    case 'T': if (s->count < 2) scroll_down(s, s->top, s->bottom, n); break;
    case 'I': while (n-- && s->cx < s->cols - 1) do s->cx++; while (s->cx < s->cols - 1 && !s->tabs[s->cx]); break;
    case 'Z': while (n-- && s->cx > 0) do s->cx--; while (s->cx > 0 && (s->cx >= s->cols || !s->tabs[s->cx])); break;
    case 'b': if (s->last) for (int most = s->cols * s->rows; n-- && most--;) put_character(s, s->last); break;
    case 'g':
        if (param(s, 0, 0) == 3) memset(s->tabs, 0, sizeof(s->tabs));
        else if (s->cx < s->cols) s->tabs[s->cx] = 0;
        break;
    case 'r': {
        int top = param(s, 0, 1), bottom = param(s, 1, s->rows);
        if (bottom > s->rows) bottom = s->rows;
        if (top >= bottom) break;
        s->top = top - 1;
        s->bottom = bottom - 1;
        go_to(s, 1, 1);
        break;
    }
    case 's': save_place(s, &s->saved); break;
    case 'u': restore_place(s, &s->saved); break;
    case 'm': set_look(s); break;
    case 'h': set_mode(s, 1); break;
    case 'l': set_mode(s, 0); break;
    case 'c':
        if (s->prefix == '>') reply(s, "\x1b[>0;10;1c");
        else if (!s->prefix) reply(s, "\x1b[?62;22c");
        break;
    case 'n':
        if (param(s, 0, 0) == 5) reply(s, "\x1b[0n");
        else if (param(s, 0, 0) == 6) reply(s, "\x1b[%d;%dR", s->cy + 1 - (s->origin ? s->top : 0), (s->cx < s->cols ? s->cx : s->cols - 1) + 1);
        break;
    case 't': if (param(s, 0, 0) == 18) reply(s, "\x1b[8;%d;%dt", s->rows, s->cols); break;
    }
    s->dirty[was] = s->dirty[s->cy] = 1;
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* ESC ] number ; text: the title, the folder, links, colours. */
static void system_command(Screen *s) {
    s->text[s->text_len] = 0;
    int number = atoi(s->text);
    char *rest = strchr(s->text, ';');
    if (!rest) return;
    rest++;
    if (number == 0 || number == 2) {
        int k = 0;
        for (; *rest && k < (int)sizeof(s->title) - 1; rest++)
            if ((unsigned char)*rest >= ' ') s->title[k++] = *rest;
        s->title[k] = 0;
        utf8_trim(s->title);
        s->new_title = 1;
    } else if (number == 7 && !strncmp(rest, "file://", 7)) {
        const char *p = strchr(rest + 7, '/');
        int k = 0;
        for (; p && *p && k < (int)sizeof(s->folder) - 1; p++) {
            if (*p == '%' && hex_digit(p[1]) >= 0 && hex_digit(p[2]) >= 0) s->folder[k++] = (char)(hex_digit(p[1]) * 16 + hex_digit(p[2])), p += 2;
            else s->folder[k++] = *p;
        }
        s->folder[k] = 0;
        s->new_folder = 1;
    } else if (number == 8) {
        char *address = strchr(rest, ';');
        s->link_now = 0;
        if (!address || !address[1]) return;
        address++;
        for (int i = 0; i < LINKS; i++)
            if (s->link[i] && !strcmp(s->link[i], address)) s->link_now = i + 1;
        if (s->link_now) return;
        int i = s->next_link;
        s->next_link = (i + 1) % LINKS; /* (after 127 of them the oldest text gets a new address: no more fit) */
        free(s->link[i]);
        s->link[i] = need(malloc(strlen(address) + 1));
        strcpy(s->link[i], address);
        s->link_now = i + 1;
    } else if ((number == 10 || number == 11) && !strcmp(rest, "?")) {
        unsigned c = number == 10 ? FG : BG;
        reply(s, "\x1b]%d;rgb:%02x%02x/%02x%02x/%02x%02x\x1b\\", number, c >> 16 & 255, c >> 16 & 255, c >> 8 & 255, c >> 8 & 255, c & 255, c & 255);
    }
}

enum { PLAIN, ESCAPE, CONTROL, COMMAND, COMMAND_END, SKIP, SKIP_END, SET_0, SET_1, SKIP_ONE };

static void put_plain(Screen *s, unsigned char b);

/* Bytes from 0x80 up, until they are a character. */
static void put_utf8(Screen *s, unsigned char b) {
    s->part[s->part_len++] = (char)b;
    while (s->part_len) {
        unsigned code;
        unsigned char lead = (unsigned char)s->part[0];
        int want = lead < 0xC2 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : lead < 0xF5 ? 4 : 1, k = 1;
        while (k < s->part_len && ((unsigned char)s->part[k] & 0xC0) == 0x80) k++;
        if (s->part_len < want && k == s->part_len) return; /* (not all of it yet) */
        int n = (int)utf8_get(s->part, s->part_len, &code);
        s->part_len -= n;
        memmove(s->part, s->part + n, (size_t)s->part_len);
        if (code >= 0xA0) put_character(s, code);
        else if (code < 0x80) { /* (an ordinary one cut the one before short: it is the last) */
            s->part_len = 0;
            put_plain(s, (unsigned char)code);
        }
    }
}

static void put_plain(Screen *s, unsigned char b) {
    switch (b) {
    case 0x1B: s->state = ESCAPE; return;
    case '\n': case 11: case 12:
        s->dirty[s->cy] = 1;
        if (!s->strict) s->cx = 0;
        line_down(s);
        break;
    case '\r': s->cx = 0; break;
    case 7: s->bell = 1; return;
    case 8:
        if (s->strict) {
            if (s->cx >= s->cols) s->cx = s->cols - 1;
            if (s->cx > 0) s->cx--;
        } else if (s->cx > 0) {
            s->cx--;
            set_cell(s, s->cx, blank_of(s));
        }
        break;
    case '\t':
        if (s->strict) {
            do s->cx++;
            while (s->cx < s->cols - 1 && !s->tabs[s->cx]);
            if (s->cx > s->cols - 1) s->cx = s->cols - 1;
        } else {
            do put_character(s, ' ');
            while (s->cx % 4 && s->cx < s->cols);
        }
        break;
    case 14: s->charset = 1; return;
    case 15: s->charset = 0; return;
    default:
        if (b < 32 || b == 127) return;
        put_character(s, b);
    }
    s->dirty[s->cy] = 1;
}

static void put_byte(Screen *s, unsigned char b) {
    switch (s->state) {
    case PLAIN:
        if (b >= 0x80 || s->part_len) put_utf8(s, b);
        else put_plain(s, b);
        return;
    case ESCAPE:
        s->state = PLAIN;
        s->count = 0;
        s->prefix = s->middle = 0;
        s->text_len = 0;
        switch (b) {
        case '[': s->state = CONTROL; memset(s->params, 0, sizeof(s->params)); memset(s->sub, 0, sizeof(s->sub)); break;
        case ']': s->state = COMMAND; break;
        case 'P': case '_': case '^': case 'X': s->state = SKIP; break;
        case '(': s->state = SET_0; break;
        case ')': s->state = SET_1; break;
        case '*': case '+': case '#': case '%': case ' ': s->state = SKIP_ONE; break;
        case '7': save_place(s, &s->saved); break;
        case '8': s->dirty[s->cy] = 1; restore_place(s, &s->saved); break;
        case 'D': s->dirty[s->cy] = 1; line_down(s); break;
        case 'E': s->dirty[s->cy] = 1; s->cx = 0; line_down(s); break;
        case 'M': s->dirty[s->cy] = 1; line_up(s); break;
        case 'H': if (s->cx < s->cols) s->tabs[s->cx] = 1; break;
        case 'c': full_reset(s); break;
        case 0x1B: s->state = ESCAPE; break;
        }
        s->dirty[s->cy] = 1;
        return;
    case CONTROL:
        if (b >= '0' && b <= '9') {
            if (!s->count) s->count = 1;
            int *p = &s->params[s->count - 1];
            if (*p < 100000) *p = *p * 10 + (b - '0');
        } else if (b == ';' || b == ':') {
            if (!s->count) s->count = 1;
            if (s->count < 32) s->sub[s->count++] = b == ':';
            else s->params[31] = 0;
        } else if (b >= '<' && b <= '?') s->prefix = (char)b;
        else if (b >= ' ' && b <= '/') s->middle = (char)b;
        else if (b == 0x1B) s->state = ESCAPE;
        else if (b == 0x18 || b == 0x1A) s->state = PLAIN;
        else if (b < ' ') put_plain(s, b); /* (some do that) */
        else {
            s->state = PLAIN;
            if (b < 0x7F) control_sequence(s, (char)b);
        }
        return;
    case COMMAND: case COMMAND_END:
        if (b == 7 || s->state == COMMAND_END) { /* ended by BEL or by ESC \ */
            s->state = PLAIN;
            system_command(s);
        } else if (b == 0x1B) s->state = COMMAND_END;
        else if (b == 0x18 || b == 0x1A) s->state = PLAIN;
        else if (s->text_len < (int)sizeof(s->text) - 1) s->text[s->text_len++] = (char)b;
        return;
    case SKIP: s->state = b == 0x1B ? SKIP_END : b == 7 || b == 0x18 || b == 0x1A ? PLAIN : SKIP; return;
    case SKIP_END: s->state = b == '\\' ? PLAIN : b == 0x1B ? SKIP_END : SKIP; return;
    case SET_0: case SET_1: s->charsets[s->state == SET_1] = b; s->state = PLAIN; return;
    default: s->state = PLAIN; return;
    }
}

static void screen_put(Screen *s, const char *data, size_t n) {
    for (size_t i = 0; i < n; i++) put_byte(s, (unsigned char)data[i]);
}

/* ---------------------------------------------------------------- another size */

static void resize_plain(const Screen *s, Row *grid, int cols, int rows) {
    for (int r = 0; r < s->rows || r < rows; r++) {
        if (r >= rows) {
            free(grid[r].cells);
            grid[r].cells = NULL;
            continue;
        }
        Row row;
        new_row(s, &row, cols);
        if (r < s->rows) {
            memcpy(row.cells, grid[r].cells, sizeof(Cell) * (size_t)(cols < s->cols ? cols : s->cols));
            if (cols < s->cols && grid[r].cells[cols].ch == HALF) row.cells[cols - 1] = blank_of(s);
            free(grid[r].cells);
        }
        grid[r] = row;
    }
}

/* The lines take as many rows as they need at the new width, those that went
   off the top too, and the cursor stays at its letter. */
static void screen_resize(Screen *s, int cols, int rows) {
    if (cols == s->cols && rows == s->rows) return;
    unsigned bg = s->bg;
    s->bg = 0;
    int cx = s->on_other ? s->saved_main.x : s->cx, cy = s->on_other ? s->saved_main.y : s->cy;
    if (s->on_other) {
        s->grid = s->main;
        s->cy = s->cy < rows ? s->cy : rows - 1;
    }
    /* What is on the screen: down to the cursor, or the last row with something on it. */
    int used = s->rows;
    while (used > cy + 1 && !used_cells(&s->main[used - 1])) used--;
    int full = used == s->rows;
    i64 first = first_line(s), at_screen = screen_line(s), last = at_screen + used;

    Row *out = NULL;
    int count = 0, room = 0, new_cx = 0, new_cy = 0, new_top = 0;
    Cell *line = NULL;
    int line_room = 0, n = 0, cursor_at = -1, top_at = -1;
    for (i64 i = first; i < last; i++) {
        const Row *row = line_at(s, i);
        int len = row->wrapped ? row->len : used_cells(row);
        if (row->wrapped && len && row->cells[len - 1].ch == ' ' && !row->cells[len - 1].bg && i + 1 < last && line_at(s, i + 1)->len && utf8_cells(line_at(s, i + 1)->cells[0].ch) == 2) len--; /* (it was left free as a wide one did not fit) */
        if (n + len > line_room) line = need(realloc(line, sizeof(Cell) * (size_t)(line_room = (n + len) * 2 + 256)));
        if (i == at_screen) top_at = n;
        if (i == at_screen + cy) cursor_at = n + cx;
        if (len) memcpy(line + n, row->cells, sizeof(Cell) * (size_t)len);
        n += len;
        if (row->wrapped && i + 1 < last) continue;
        for (int from = 0, begin = 1; begin || from < n; begin = 0) {
            int part = n - from < cols ? n - from : cols;
            if (from + part < n && line[from + part].ch == HALF && part > 1) part--;
            if (count == room) out = need(realloc(out, sizeof(Row) * (size_t)(room = room * 2 + 256)));
            new_row(s, &out[count], cols);
            if (part) memcpy(out[count].cells, line + from, sizeof(Cell) * (size_t)part);
            out[count].wrapped = from + part < n;
            if (top_at >= from && (top_at < from + part || !out[count].wrapped)) new_top = count, top_at = -1;
            if (cursor_at >= from && (cursor_at < from + part || !out[count].wrapped)) {
                new_cy = count;
                new_cx = cursor_at - from > cols ? cols : cursor_at - from;
                cursor_at = -1;
            }
            count++;
            from += part;
        }
        n = 0;
        cursor_at = top_at = -1;
    }
    free(line);

    /* The last rows are on the screen; older ones come back into it only if
       it was full (not after `clear`). */
    int start = count - rows;
    if (!full && start < new_top) start = new_top;
    if (start > new_cy) start = new_cy;
    if (start < 0) start = 0;
    i64 newest = at_screen; /* (numbers only ever grow, so that nothing is taken for another line) */
    resize_plain(s, s->other, cols, rows);
    for (int r = 0; r < s->rows; r++) free(s->main[r].cells), s->main[r].cells = NULL;
    for (int i = 0; i < HISTORY; i++) free(s->history[i].cells), s->history[i].cells = NULL;
    s->history_count = s->history_next = 0;
    s->gone = newest;
    s->cols = cols;
    s->rows = rows;
    for (int i = 0; i < count; i++) {
        if (i < start) {
            keep_row(s, &out[i]);
            free(out[i].cells);
        } else if (i - start < rows) s->main[i - start] = out[i];
        else free(out[i].cells);
    }
    for (int r = count - start; r < rows; r++) new_row(s, &s->main[r], cols);
    free(out);
    if (s->on_other) {
        s->grid = s->other;
        s->saved_main.x = new_cx;
        s->saved_main.y = new_cy - start;
    } else {
        s->cx = new_cx;
        s->cy = new_cy - start;
    }
    keep_inside(s);
    s->bg = bg;
    s->top = 0;
    s->bottom = rows - 1;
    touch_all(s);
}

/* What is in a cell, as UTF-8 (at most 12 bytes). */
static int cell_text(const Cell *cell, char *out) {
    int n = utf8_put(out, cell->ch ? cell->ch : ' ');
    for (int i = 0; i < 2 && cell->mark[i]; i++) n += utf8_put(out + n, cell->mark[i]);
    return n;
}
