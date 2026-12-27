/* One terminal of the window: its programs, the part of its lines that is
   in view, and how that is drawn, selected, searched and clicked on.
   (Included from terminal.c.) */

#define PAD 4

typedef struct Pane {
    Screen s;
    int master, child;
    int x, y, w, h;       /* where it is in the window */
    int own_program;      /* no shell: the window stays when it ends */
    int over;             /* it has: a key closes this */
    char name[48];        /* "ls.exe", without a shell */
    char running[200];    /* what the shell says is running */
    int up;               /* scrolled up: the first line in view is `top` */
    i64 top;
    int chosen;           /* text is selected from (a, ac) to (b, bc) */
    i64 a, b;
    int ac, bc;
    int drawn_cy;
    char *waiting;        /* typed or pasted, not taken yet */
    size_t waiting_len, waiting_room;
    int finding;          /* the line to search with is open */
    char find[100];
    int find_caret;
    i64 found;            /* the match shown now, or -1 */
    int found_col, found_count, found_number;
    int link;             /* the pointer is on one, from (la, lac) to (lb, lbc) */
    i64 la, lb;
    int lac, lbc;
    char link_to[600];
    int rang;
} Pane;

static gui_window *win;
static int cell_w = CHAR_WIDTH, cell_h = CHAR_HEIGHT; /* a character's size in pixels */
static int focused = 1;
static Pane *now; /* the one that gets the keys */
static int several; /* more than one is in view */

/* ---------------------------------------------------------------- to the program */

static void push(Pane *p) {
    while (p->waiting_len) {
        pollfd can = {p->master, POLLOUT, 0};
        if (poll(&can, 1, 0) <= 0 || !(can.revents & POLLOUT)) return;
        i64 n = fd_write_part(p->master, p->waiting, p->waiting_len);
        if (n <= 0) {
            p->waiting_len = 0;
            return;
        }
        p->waiting_len -= (size_t)n;
        memmove(p->waiting, p->waiting + n, p->waiting_len);
    }
}

/* What does not fit is kept until there is room, so that a program that
   prints a lot while much is pasted cannot stop us both. */
static void type(Pane *p, const char *text, size_t n) {
    if (p->over || !n) return;
    if (p->waiting_len + n > p->waiting_room) {
        char *more = realloc(p->waiting, p->waiting_len + n + 1024);
        if (!more) return;
        p->waiting = more;
        p->waiting_room = p->waiting_len + n + 1024;
    }
    memcpy(p->waiting + p->waiting_len, text, n);
    p->waiting_len += n;
    push(p);
}

static void paste(Pane *p) {
    char *clip = malloc(GUI_CLIPBOARD_MAX);
    if (!clip) return;
    int n = gui_clipboard_get(clip, GUI_CLIPBOARD_MAX), k = 0;
    for (int i = 0; i < n; i++) {
        if (clip[i] == '\r') continue;
        if (p->s.paste_marks && clip[i] == 0x1B) continue; /* (so that the text cannot say it is over) */
        clip[k++] = p->s.strict && clip[i] == '\n' ? '\r' : clip[i];
    }
    if (k) {
        if (p->s.paste_marks) type(p, "\x1b[200~", 6);
        type(p, clip, (size_t)k);
        if (p->s.paste_marks) type(p, "\x1b[201~", 6);
    }
    free(clip);
}

/* ---------------------------------------------------------------- what is in view */

static i64 top_line(const Pane *p) { return p->up ? p->top : screen_line(&p->s); }

static void scroll_to(Pane *p, i64 to) {
    if (to < first_line(&p->s)) to = first_line(&p->s);
    p->up = to < screen_line(&p->s);
    p->top = to;
    touch_all(&p->s);
}

static void scroll_by(Pane *p, int lines) { scroll_to(p, top_line(p) + lines); }

static void show_line(Pane *p, i64 line) {
    if (line < top_line(p) || line >= top_line(p) + p->s.rows) scroll_to(p, line - p->s.rows / 2);
}

/* The place in the text at a point of the window; `between`: the nearest gap
   between two letters, else the letter itself. */
static void place_at(const Pane *p, int x, int y, int between, i64 *line, int *col) {
    int r = (y - p->y - PAD) / cell_h, c = (x - p->x - PAD + (between ? cell_w / 2 : 0)) / cell_w;
    if (y < p->y + PAD) r = 0;
    *line = top_line(p) + (r >= p->s.rows ? p->s.rows - 1 : r);
    *col = c < 0 ? 0 : c > p->s.cols ? p->s.cols : c;
}

/* ---------------------------------------------------------------- selecting */

static int before(i64 a, int ac, i64 b, int bc) { return a < b || (a == b && ac < bc); }

static void ordered(const Pane *p, i64 *a, int *ac, i64 *b, int *bc) {
    int swap = before(p->b, p->bc, p->a, p->ac);
    *a = swap ? p->b : p->a, *ac = swap ? p->bc : p->ac;
    *b = swap ? p->a : p->b, *bc = swap ? p->ac : p->bc;
}

static int is_chosen(const Pane *p, i64 line, int col) {
    if (!p->chosen) return 0;
    i64 a, b;
    int ac, bc;
    ordered(p, &a, &ac, &b, &bc);
    return !before(line, col, a, ac) && before(line, col, b, bc);
}

static void drop_selection(Pane *p) {
    if (p->chosen) touch_all(&p->s);
    p->chosen = 0;
}

/* The selected text to the clipboard: lines without their trailing blanks,
   and one that only went on in the next row as one. */
/* The text from (a, ac) up to (b, bc), malloc'd. */
static char *lines_text(Pane *p, i64 a, int ac, i64 b, int bc, int *len) {
    if (a < first_line(&p->s)) a = first_line(&p->s), ac = 0;
    char *out = malloc(GUI_CLIPBOARD_MAX);
    int n = 0;
    *len = 0;
    if (!out) return NULL;
    for (i64 line = a; line <= b && n < GUI_CLIPBOARD_MAX - 16; line++) {
        const Row *row = line_at(&p->s, line);
        if (!row) break;
        int from = line == a ? ac : 0, to = line == b && bc < row->len ? bc : row->len;
        if (!row->wrapped || line == b)
            while (to > from && (row->cells[to - 1].ch == ' ' || !row->cells[to - 1].ch)) to--;
        if (from && from < row->len && row->cells[from].ch == HALF) from--;
        for (int c = from; c < to && n < GUI_CLIPBOARD_MAX - 16; c++)
            if (row->cells[c].ch != HALF) n += cell_text(&row->cells[c], out + n);
        if (line < b && !row->wrapped) out[n++] = '\n';
    }
    *len = n;
    return out;
}

static void copy_selection(Pane *p) {
    if (!p->chosen) return;
    i64 a, b;
    int ac, bc, n;
    ordered(p, &a, &ac, &b, &bc);
    char *out = lines_text(p, a, ac, b, bc, &n);
    if (n) gui_clipboard_set(out, n);
    free(out);
}

/* What is chosen on paper, or all there is. */
static void print_lines(Pane *p, void (*resized)(void)) {
    i64 a = first_line(&p->s), b = end_line(&p->s) - 1;
    int ac = 0, bc = 1 << 20, n;
    if (p->chosen) ordered(p, &a, &ac, &b, &bc);
    char *out = lines_text(p, a, ac, b, bc, &n);
    while (n && (out[n - 1] == '\n' || out[n - 1] == ' ')) n--;
    if (n) print_text(win, resized, "Terminal", out, n, 1);
    free(out);
}

static int in_word(unsigned ch) { return ch > ' ' && !(ch < 128 && strchr("\"'`()[]{}<>|;,=&", (int)ch)); }

static unsigned char_at(const Pane *p, i64 line, int col) {
    const Row *row = line_at(&p->s, line);
    if (!row || col < 0) return 0;
    if (col >= row->len) return ' ';
    if (row->cells[col].ch == HALF && col) return row->cells[col - 1].ch;
    return row->cells[col].ch;
}

/* One letter on or back, into the rows that belong to the same line. */
static int step(const Pane *p, i64 *line, int *col, int by) {
    const Row *row = line_at(&p->s, *line);
    if (!row) return 0;
    int c = *col + by;
    if (c < 0) {
        const Row *above = line_at(&p->s, *line - 1);
        if (!above || !above->wrapped) return 0;
        --*line, *col = above->len - 1;
    } else if (c >= row->len) {
        if (!row->wrapped || !line_at(&p->s, *line + 1)) return 0;
        ++*line, *col = 0;
    } else *col = c;
    return 1;
}

static void choose_word(Pane *p, i64 line, int col) {
    if (!in_word(char_at(p, line, col))) return;
    i64 a = line, b = line, l = line;
    int ac = col, bc = col, c = col;
    for (int n = 0; n < 4000 && step(p, &l, &c, -1) && in_word(char_at(p, l, c)); n++) a = l, ac = c;
    l = line, c = col;
    for (int n = 0; n < 4000 && step(p, &l, &c, 1) && in_word(char_at(p, l, c)); n++) b = l, bc = c;
    p->a = a, p->ac = ac, p->b = b, p->bc = bc + 1;
    p->chosen = 1;
    touch_all(&p->s);
}

static void choose_line(Pane *p, i64 line) {
    i64 a = line, b = line;
    while (line_at(&p->s, a - 1) && line_at(&p->s, a - 1)->wrapped) a--;
    while (line_at(&p->s, b) && line_at(&p->s, b)->wrapped && line_at(&p->s, b + 1)) b++;
    p->a = a, p->ac = 0, p->b = b, p->bc = p->s.cols;
    p->chosen = 1;
    touch_all(&p->s);
}

/* ---------------------------------------------------------------- finding */

static unsigned wanted[100];
static int wanted_count;

static void prepare_find(const Pane *p) {
    size_t len = strlen(p->find);
    wanted_count = 0;
    for (size_t i = 0; i < len;) {
        unsigned code;
        i += (size_t)utf8_get(p->find + i, len - i, &code);
        wanted[wanted_count++] = utf8_lower(code);
    }
}

/* What was searched for begins here. */
static int matches(const Pane *p, i64 line, int col) {
    const Row *row = line_at(&p->s, line);
    if (!wanted_count || !row || col >= row->len || row->cells[col].ch == HALF) return 0;
    for (int i = 0;; ) {
        row = line_at(&p->s, line);
        if (!row || col >= row->len) return 0;
        if (utf8_lower(row->cells[col].ch) != wanted[i]) return 0;
        if (++i == wanted_count) return 1;
        do
            if (!step(p, &line, &col, 1)) return 0;
        while (line_at(&p->s, line)->cells[col].ch == HALF);
    }
}

/* The next match older (by -1) or newer (by 1) than the one shown; round at the ends. */
static void find_next(Pane *p, int by) {
    prepare_find(p);
    i64 best = -1, wrap = -1;
    int best_col = 0, wrap_col = 0, count = 0, at = 0, wrap_at = 0;
    i64 from = p->found >= 0 ? p->found : by < 0 ? end_line(&p->s) : -1;
    int from_col = p->found >= 0 ? p->found_col : 0;
    for (i64 line = first_line(&p->s); wanted_count && line < end_line(&p->s); line++) {
        int len = line_at(&p->s, line)->len;
        for (int c = 0; c < len; c++) {
            if (!matches(p, line, c)) continue;
            count++;
            int fits = by < 0 ? before(line, c, from, from_col) : before(from, from_col, line, c);
            if (fits && (by < 0 || best < 0)) best = line, best_col = c, at = count;
            if (by < 0 || wrap < 0) wrap = line, wrap_col = c, wrap_at = count;
        }
    }
    if (best < 0) best = wrap, best_col = wrap_col, at = wrap_at;
    p->found = best;
    p->found_col = best_col;
    p->found_count = count;
    p->found_number = at;
    if (best >= 0) show_line(p, best);
    touch_all(&p->s);
}

/* ---------------------------------------------------------------- links */

static int starts_with(const char *s, const char *with) { return !strncasecmp(s, with, strlen(with)); }

/* A file by its name as it stands there, perhaps with :line behind it. */
static int find_file(const Pane *p, char *name, int len, char *out, size_t max) {
    for (int tries = 0; tries < 4 && len > 0; tries++) {
        char keep = name[len];
        name[len] = 0;
        i64 size;
        u64 modified;
        if (name[0] == '/') snprintf(out, max, "%s", name);
        else if (name[0] == '~' && name[1] == '/') snprintf(out, max, "%s", home_path(name + 2));
        else snprintf(out, max, "%s/%s", strcmp(p->s.folder, "/") ? p->s.folder : "", name);
        name[len] = keep;
        if (file_stat(out, &size, &modified) == 0) return len;
        int k = len;
        while (k > 0 && name[k - 1] >= '0' && name[k - 1] <= '9') k--;
        if (k == len && k > 0 && strchr(":,.", name[k - 1])) len--;
        else if (k > 0 && name[k - 1] == ':') len = k - 1;
        else return 0;
    }
    return 0;
}

/* Is there an address at this letter (or, if asked for, the name of a file)? */
static int link_at(const Pane *p, i64 line, int col, int files, Pane *out) {
    const Row *row = line_at(&p->s, line);
    if (!row || col >= row->len) return 0;
    int given = (int)(row->cells[col].bg >> B_LINK);
    i64 l = line;
    int c = col;
    if (given && given <= LINKS && p->s.link[given - 1]) {
        out->la = out->lb = line, out->lac = col, out->lbc = col + 1;
        for (int n = 0; n < 4000 && step(p, &l, &c, -1) && (int)(line_at(&p->s, l)->cells[c].bg >> B_LINK) == given; n++) out->la = l, out->lac = c;
        l = line, c = col;
        for (int n = 0; n < 4000 && step(p, &l, &c, 1) && (int)(line_at(&p->s, l)->cells[c].bg >> B_LINK) == given; n++) out->lb = l, out->lbc = c + 1;
        const char *to = p->s.link[given - 1];
        if (starts_with(to, "file://")) to = strchr(to + 7, '/') ? strchr(to + 7, '/') : "/";
        else if (!starts_with(to, "http://") && !starts_with(to, "https://")) return 0;
        snprintf(out->link_to, sizeof(out->link_to), "%s", to);
        return 1;
    }
    /* The letters around it, up to blanks and quotes. */
    char text[600];
    i64 lines[600];
    int cols[600], n = 0, at = -1;
    #define STOPS(ch) ((ch) <= ' ' || (ch) == '"' || (ch) == '\'' || (ch) == '<' || (ch) == '>' || (ch) == '`')
    if (STOPS(char_at(p, line, col))) return 0;
    for (int i = 0; i < 290; i++) {
        i64 before_l = l;
        int before_c = c;
        if (!step(p, &l, &c, -1)) break;
        if (STOPS(char_at(p, l, c))) {
            l = before_l, c = before_c;
            break;
        }
    }
    for (;;) {
        unsigned ch = line_at(&p->s, l)->cells[c].ch;
        if (l == line && c == col) at = n;
        if (ch != HALF) {
            if (STOPS(ch)) break;
            char put[4];
            int k = utf8_put(put, ch);
            if (n + k > 590) break;
            for (int i = 0; i < k; i++) lines[n] = l, cols[n] = c, text[n++] = put[i];
        }
        if (!step(p, &l, &c, 1)) break;
    }
    #undef STOPS
    text[n] = 0;
    if (at < 0 || at >= n) at = n - 1;
    if (n < 1) return 0;
    int from = -1, end = n;
    for (int i = 0; i <= at; i++)
        if (starts_with(text + i, "http://") || starts_with(text + i, "https://") || (starts_with(text + i, "www.") && (!i || !in_word((unsigned char)text[i - 1])))) from = i;
    if (from >= 0) {
        for (;;) { /* what ends a sentence is not part of it; nor is a bracket that was opened before it */
            int last = end > from ? text[end - 1] : 0, open = 0;
            if (last && strchr(".,;:!?", last)) end--;
            else if (last == ')' || last == ']') {
                for (int i = from; i < end; i++) open += (text[i] == (last == ')' ? '(' : '[')) - (text[i] == last);
                if (open >= 0) break;
                end--;
            } else break;
        }
        if (at >= end || end - from < 9) return 0;
        snprintf(out->link_to, sizeof(out->link_to), "%s%.*s", starts_with(text + from, "www.") ? "https://" : "", end - from, text + from);
    } else {
        if (!files) return 0;
        from = 0;
        while (from < end && strchr("([{=", text[from])) from++;
        while (end > from && strchr(")]},;", text[end - 1])) end--;
        int len = find_file(p, text + from, end - from, out->link_to, sizeof(out->link_to));
        if (!len || at < from || at >= end) return 0;
        end = from + len;
    }
    out->la = lines[from], out->lac = cols[from];
    out->lb = lines[end - 1], out->lbc = cols[end - 1] + 1;
    return 1;
}

static void drop_link(Pane *p) {
    if (p->link) touch_all(&p->s);
    p->link = 0;
}

static void look_for_link(Pane *p, int x, int y, int files) {
    i64 line;
    int col;
    place_at(p, x, y, 0, &line, &col);
    if (p->link && !before(line, col, p->la, p->lac) && before(line, col, p->lb, p->lbc)) return;
    drop_link(p);
    if (x < p->x + PAD || y < p->y + PAD || y >= p->y + PAD + p->s.rows * cell_h || !link_at(p, line, col, files, p)) return;
    p->link = 1;
    touch_all(&p->s);
}

/* An address in the browser, a file in the program for it. Programs are not
   started: whoever printed the name should not have that so easy. */
static void open_link(Pane *p) {
    char line[700];
    const char *to = p->link_to, *dot = strrchr(to, '.');
    if (to[0] == '/') {
        if (dot && !strncasecmp(dot, ".exe", 5)) return;
        gui_open(to);
        return;
    }
    for (const char *c = to; *c; c++)
        if ((unsigned char)*c <= ' ' || *c == '"') return;
    snprintf(line, sizeof(line), "browser %s", to);
    gui_launch(line);
}

/* ---------------------------------------------------------------- drawing */

static unsigned mix(unsigned a, unsigned b) { return ((a & 0xFEFEFE) + (b & 0xFEFEFE)) >> 1; }

/* Lines and blocks fill their cell, so that they join: 1 if it is one of those. */
static int draw_line_letter(canvas *g, int x, int y, unsigned ch, unsigned color) {
    /* Which ways the lines of U+2500 to 253C go: 1 left, 2 right, 4 up, 8 down. */
    static const struct { unsigned short first, last; unsigned char arms; } ARMS[] = {
        {0x2500, 0x2501, 3}, {0x2502, 0x2503, 12}, {0x250C, 0x250F, 10}, {0x2510, 0x2513, 9}, {0x2514, 0x2517, 6}, {0x2518, 0x251B, 5}, {0x251C, 0x2523, 14},
        {0x2524, 0x252B, 13}, {0x252C, 0x2533, 11}, {0x2534, 0x253B, 7}, {0x253C, 0x254B, 15}, {0x256D, 0x256D, 10}, {0x256E, 0x256E, 9}, {0x256F, 0x256F, 5},
        {0x2570, 0x2570, 6}, {0x2574, 0x2574, 1}, {0x2575, 0x2575, 4}, {0x2576, 0x2576, 2}, {0x2577, 0x2577, 8}};
    int w = cell_w, h = cell_h, thick = cell_w < 14 ? 1 : 2, mx = x + (w - thick) / 2, my = y + (h - thick) / 2;
    if (ch >= 0x2580 && ch <= 0x2590) {
        if (ch == 0x2580) fill_rect(g, x, y, w, h / 2, color);
        else if (ch <= 0x2588) {
            int part = (int)(ch - 0x2580) * h / 8;
            fill_rect(g, x, y + h - part, w, part, color);
        } else if (ch < 0x2590) fill_rect(g, x, y, (int)(0x2590 - ch) * w / 8, h, color);
        else fill_rect(g, x + w / 2, y, w - w / 2, h, color);
        return 1;
    }
    for (int i = 0; i < (int)(sizeof(ARMS) / sizeof(ARMS[0])); i++) {
        if (ch < ARMS[i].first || ch > ARMS[i].last) continue;
        int arms = ARMS[i].arms;
        if (arms & 1) fill_rect(g, x, my, mx - x + thick, thick, color);
        if (arms & 2) fill_rect(g, mx, my, x + w - mx, thick, color);
        if (arms & 4) fill_rect(g, mx, y, thick, my - y + thick, color);
        if (arms & 8) fill_rect(g, mx, my, thick, y + h - my, color);
        return 1;
    }
    return 0;
}

static void draw_row(Pane *p, int r, const unsigned char *hits) {
    canvas *g = &win->pixels;
    i64 line = top_line(p) + r;
    const Row *row = line_at(&p->s, line);
    int y = p->y + PAD + r * cell_h, x = p->x + PAD;
    fill_rect(g, p->x, y, p->w, cell_h, BG);
    if (!row) return;
    unsigned ink[MAX_COLS];
    for (int c = 0; c < p->s.cols; c++) {
        unsigned fg = FG, bg = BG, style = 0;
        if (c < row->len) {
            const Cell *cell = &row->cells[c];
            style = cell->fg & 0xFF000000u;
            fg = cell->fg & 0xFFFFFF;
            if (cell->bg & B_SET) bg = cell->bg & 0xFFFFFF;
        }
        if (style & S_INVERSE) {
            unsigned t = fg;
            fg = bg, bg = t;
        }
        if (style & S_DIM) fg = mix(fg, bg);
        if (style & S_HIDDEN) fg = bg;
        if (hits && hits[c]) fg = 0x101010, bg = hits[c] == 2 ? 0xFF9632 : 0xE5C15A;
        if (is_chosen(p, line, c)) fg = 0xFFFFFF, bg = 0x3A5A9A;
        ink[c] = fg;
        if (bg != BG) fill_rect(g, x + c * cell_w, y, cell_w, cell_h, bg);
    }
    /* (the letters after all of the ground: some reach beyond their cell) */
    for (int c = 0; c < row->len && c < p->s.cols; c++) {
        const Cell *cell = &row->cells[c];
        int cx = x + c * cell_w, link = p->link && !before(line, c, p->la, p->lac) && before(line, c, p->lb, p->lbc);
        if (cell->fg & S_UNDER || link) fill_rect(g, cx, y + cell_h - 2, cell_w, 1, link ? 0x8FC7FF : ink[c]);
        else if (cell->bg >> B_LINK)
            for (int i = 0; i < cell_w; i += 3) fill_rect(g, cx + i, y + cell_h - 2, 1, 1, ink[c]);
        if (cell->fg & S_STRIKE) fill_rect(g, cx, y + cell_h / 2 + 1, cell_w, 1, ink[c]);
        if (cell->ch <= ' ' || draw_line_letter(g, cx, y, cell->ch, ink[c])) continue;
        char text[16];
        int n = cell_text(cell, text);
        ui_mono_style(g, cx, y, text, n, cell_w, (cell->fg & S_BOLD) != 0, (cell->fg & S_ITALIC) != 0, ink[c]);
    }
}

static void draw_find(Pane *p) {
    canvas *g = &win->pixels;
    int w = p->w - 16 < 380 ? p->w - 16 : 380, x = p->x + p->w - w - 8, y = p->y + 6;
    if (w < 60) return;
    ui_card(g, x, y, w, 30);
    char count[40];
    snprintf(count, sizeof(count), !p->find[0] ? "Find" : !p->found_count ? "not found" : "%d of %d", p->found_number, p->found_count);
    int cw = ui_text_width(count, 12, 0);
    ui_text(g, x + w - cw - 10, y + 8, count, 12, 0, UI_FAINT);
    int room = w - cw - 32;
    const char *from = p->find;
    char left[100];
    for (;;) { /* (the end of a long text with the cursor in it) */
        int n = p->find_caret - (int)(from - p->find);
        memcpy(left, from, (size_t)n);
        left[n] = 0;
        if (!n || ui_text_width(left, 13, 0) < room - 4) break;
        from += utf8_next(from, strlen(from), 0);
    }
    ui_text_fit(g, x + 10, y + 7, room, from, 13, 0, UI_INK);
    fill_rect(g, x + 10 + ui_text_width(left, 13, 0), y + 7, 1, 17, UI_BLUE);
}

static void draw_pane(Pane *p) {
    Screen *s = &p->s;
    int marking = p->finding && p->find[0], note = p->up || p->finding || p->link;
    int any = s->all_dirty;
    for (int r = 0; r < s->rows; r++) any |= s->dirty[r];
    if (!any && p->drawn_cy == s->cy && !note) return;
    if (note) s->all_dirty = 1; /* (what is on top of the rows) */
    s->dirty[p->drawn_cy < s->rows ? p->drawn_cy : 0] = 1;
    s->dirty[s->cy] = 1;
    unsigned char *hits = NULL;
    i64 top = top_line(p);
    if (p->up && p->top < first_line(s)) p->top = top = first_line(s);
    if (marking && (hits = calloc((size_t)s->rows, (size_t)s->cols + 1)) != NULL) {
        prepare_find(p);
        for (i64 line = top - 1; line < top + s->rows; line++) {
            const Row *row = line_at(s, line);
            for (int c = 0; row && c < row->len; c++) {
                if (!matches(p, line, c)) continue;
                i64 l = line;
                int k = c;
                for (int i = 0; i < wanted_count; i++) {
                    do
                        if (l >= top && l < top + s->rows && k < s->cols) hits[(l - top) * s->cols + k] = line == p->found && c == p->found_col ? 2 : 1;
                    while (step(p, &l, &k, 1) && line_at(s, l)->cells[k].ch == HALF);
                }
            }
        }
    }
    int first = s->rows, last = -1;
    for (int r = 0; r < s->rows; r++) {
        if (!s->all_dirty && !s->dirty[r]) continue;
        s->dirty[r] = 0;
        if (r < first) first = r;
        last = r;
        draw_row(p, r, hits ? hits + r * s->cols : NULL);
    }
    free(hits);
    canvas *g = &win->pixels;
    i64 at = screen_line(s) + s->cy - top;
    if (at < s->rows && !s->hidden && !p->over) {
        int col = s->cx < s->cols ? s->cx : s->cols - 1, x = p->x + PAD + col * cell_w, y = p->y + PAD + (int)at * cell_h;
        int wide = col + 1 < s->cols && s->grid[s->cy].cells[col + 1].ch == HALF ? 2 * cell_w : cell_w;
        int tall = s->cursor_shape == 1 || s->cursor_shape == 2, upright = s->cursor_shape >= 5, strong = focused && p == now && !p->finding;
        if (!strong) draw_rect(g, x, tall ? y : y + cell_h - 3, upright ? 2 : wide, tall || upright ? cell_h : 3, 0x6C7380);
        else if (upright) fill_rect(g, x, y, 2, cell_h, FG);
        else if (!tall) fill_rect(g, x, y + cell_h - 3, wide, 3, FG);
        else {
            const Cell *cell = &s->grid[s->cy].cells[col];
            char text[16];
            fill_rect(g, x, y, wide, cell_h, FG);
            if (cell->ch > ' ') ui_mono_style(g, x, y, text, cell_text(cell, text), cell_w, (cell->fg & S_BOLD) != 0, 0, BG);
        }
    }
    p->drawn_cy = s->cy;
    if (s->all_dirty) { /* what is over the rows, and beside them */
        fill_rect(g, p->x, p->y, p->w, PAD, BG);
        fill_rect(g, p->x, p->y + PAD + s->rows * cell_h, p->w, p->h - PAD - s->rows * cell_h, BG);
        i64 all = end_line(s) - first_line(s);
        if (p->up) {
            int tall = (int)((i64)p->h * s->rows / all);
            if (tall < 20) tall = 20;
            fill_rect(g, p->x + p->w - 4, p->y + (int)((i64)(p->h - tall) * (top - first_line(s)) / (all - s->rows)), 4, tall, 0x5A6A80);
        }
        if (p->up && !p->finding) {
            char text[60];
            i64 back = screen_line(s) - top;
            snprintf(text, sizeof(text), "%d line%s back, type to return", (int)back, back == 1 ? "" : "s");
            int w = ui_text_width(text, 12, 0) + 16, x = p->x + p->w - PAD - w - 4;
            ui_box(g, x, p->y + PAD, w, 18, 3, ui_accent(0x3F7FC0), ui_accent(0x1D5FA8));
            ui_text(g, x + 8, p->y + PAD + 1, text, 12, 0, 0xFFFFFF);
        }
        if (p->link) {
            char text[660];
            snprintf(text, sizeof(text), "Ctrl+click opens %s", p->link_to);
            int w = ui_text_width(text, 12, 0) + 16;
            if (w > p->w - 8) w = p->w - 8;
            int low = p->y + p->h - 24, over = p->y + PAD + (int)(p->la - top) * cell_h; /* (not on the link itself) */
            if (p->y + PAD + (int)(p->lb - top + 1) * cell_h > low && over > low - 26) low = over - 26;
            ui_box(g, p->x + 4, low, w, 20, 3, 0x2A3344, 0x2A3344);
            ui_text_fit(g, p->x + 12, low + 2, w - 16, text, 12, 0, 0xE4EAF2);
        }
        if (p->finding) draw_find(p);
        gui_update(win, p->x, p->y, p->w, p->h);
        s->all_dirty = 0;
    } else gui_update(win, p->x, p->y + PAD + first * cell_h, p->w, (last - first + 1) * cell_h);
}
