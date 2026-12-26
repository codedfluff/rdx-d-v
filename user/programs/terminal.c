/* terminal - a terminal window on the desktop, with a shell in it.

   The shell runs in a pseudo-terminal, so to it this window is just like
   the console: it edits lines, shows its prompt, and full-screen programs
   (edit, top, more) work. What the shell prints arrives here, colour and
   cursor commands included (as ANSI escape sequences), and is drawn as a
   grid of characters. Keys typed while the window has the focus go to the
   shell. Closing the window hangs up the shell.

   Started with a command - which is how the desktop and the file manager
   run text programs - the window is titled "Terminal - name.exe" and stays
   open when the program finishes, until a key is pressed, so its output can
   be read. The shell in a terminal window also renames the window after
   whatever it is running, with the standard escape sequence for that
   (ESC ] 0 ; title BEL).

   Dragging with the mouse selects text and copies it to the clipboard;
   a right click pastes (types) what is on the clipboard. The mouse wheel
   scrolls back through the last 1000 lines that went off the top; typing
   returns to the live screen. Ctrl with + and - makes the text bigger and
   smaller (kept for the next terminal), Ctrl+0 as it was.

   Usage: terminal [command]    (default: sh) */
#include "gui.h"
#include "ui.h"

#define MAX_COLS 240
#define MAX_ROWS 100
#define PAD 4
#define BG 0x0B0E14
#define FG 0xD0D4DC

typedef struct {
    unsigned ch; /* a character, or HALF */
    unsigned fg;
    unsigned short mark[2]; /* accents that go on it */
} Cell;

#define HALF 1 /* the right half of the wide character before it */
static const Cell BLANK = {' ', FG, {0, 0}};

static Cell cells[MAX_ROWS][MAX_COLS];
static int cols = 80, rows = 25; /* the grid's size now (it follows the window's) */
static int cell_w = CHAR_WIDTH, cell_h = CHAR_HEIGHT; /* a character's size in pixels */
static int cx, cy;
static unsigned fg = FG;
static gui_window *win;
static int focused = 1;
/* The window's title when nothing else is running in it. */
static char base_title[40] = "Terminal";
static char shown_title[40];

static void set_title(const char *program) {
    char title[40];
    if (program && *program) {
        strcpy(title, "Terminal - ");
        size_t n = strlen(title);
        for (size_t i = 0; program[i] && n < sizeof(title) - 1; i++) title[n++] = program[i];
        title[n] = 0;
        utf8_trim(title);
    } else {
        strcpy(title, base_title);
    }
    if (strcmp(title, shown_title) != 0) {
        strcpy(shown_title, title);
        gui_set_title(win, title);
    }
}

/* Rows that need drawing again. */
static int dirty_top = MAX_ROWS, dirty_bottom = -1;

/* Text selected with the mouse, from one cell to another (as positions
   row * MAX_COLS + col, in either order); none when sel_a < 0. */
static int sel_a = -1, sel_b = -1;

static void mark(int row) {
    if (row < dirty_top) dirty_top = row;
    if (row > dirty_bottom) dirty_bottom = row;
}

/* Scrollback: the lines that went off the top, newest last (a ring). */
#define HISTORY 1000
static Cell history[HISTORY][MAX_COLS];
static int history_count, history_next;
static int back; /* how many lines the view is scrolled back (0: the live screen) */

static void keep_line(const Cell *row) {
    memcpy(history[history_next], row, sizeof(history[0]));
    history_next = (history_next + 1) % HISTORY;
    if (history_count < HISTORY) history_count++;
    /* Scrolled back, the view stays on the same text while more arrives. */
    if (back && back < history_count) back++;
}

/* What is shown on screen row r: the live grid, or older lines while scrolled back. */
static const Cell *shown_row(int r) {
    int at = r - back;
    if (at >= 0) return cells[at];
    return history[((history_next + at) % HISTORY + HISTORY) % HISTORY];
}

static void scroll_view(int to) {
    if (to > history_count) to = history_count;
    if (to < 0) to = 0;
    if (to == back) return;
    back = to;
    sel_a = sel_b = -1;
    mark(0);
    mark(rows - 1);
}

static void clear_screen(void) {
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) cells[r][c] = BLANK;
    }
    cx = cy = 0;
    sel_a = sel_b = -1;
    mark(0);
    mark(rows - 1);
}

static void newline(void) {
    cx = 0;
    if (cy + 1 < rows) {
        cy++;
        return;
    }
    int was_back = back;
    keep_line(cells[0]);
    memmove(cells[0], cells[1], sizeof(cells[0]) * (rows - 1));
    for (int c = 0; c < cols; c++) cells[rows - 1][c] = BLANK;
    /* A selection moves up with its text (and is gone once that is) -
       unless the view is scrolled back and so did not move. */
    if (!was_back || back == was_back) {
        sel_a -= MAX_COLS;
        sel_b -= MAX_COLS;
        if (sel_a < 0 || sel_b < 0) sel_a = sel_b = -1;
    }
    mark(0);
    mark(rows - 1);
}

/* ---- ANSI escape sequences: the same set the kernel console handles ---- */

static const unsigned ANSI[16] = {0x2E3440, 0xFF5C57, 0x5AF78E, 0xF3F99D, 0x57C7FF, 0xFF6AC1, 0x9AEDFE, 0xD0D4DC,
                                  0x6C7380, 0xFF8A85, 0x8CFFB0, 0xFAFFC8, 0x8FDBFF, 0xFF9CD8, 0xC6F7FF, 0xFFFFFF};
static int esc, params[8], nparams;
static char osc[64]; /* the text of an ESC ] ... BEL sequence */
static int osc_len;

/* "0;title" or "2;title": set the window title. */
static void operating_system_command(void) {
    osc[osc_len] = 0;
    if ((osc[0] == '0' || osc[0] == '2') && osc[1] == ';') set_title(osc + 2);
}

static int param(int i) { return i < nparams ? params[i] : 0; }

static void control_sequence(char last) {
    int count = param(0) > 0 ? param(0) : 1;
    switch (last) {
    case 'A': cy = cy - count < 0 ? 0 : cy - count; break;
    case 'B': cy = cy + count >= rows ? rows - 1 : cy + count; break;
    case 'C': cx = cx + count >= cols ? cols - 1 : cx + count; break;
    case 'D':
        while (count--) {
            if (cx > 0) {
                cx--;
            } else if (cy > 0) {
                cy--;
                cx = cols - 1;
            }
        }
        break;
    case 'H':
    case 'f':
        cy = (param(0) > 0 ? param(0) : 1) - 1;
        cx = (param(1) > 0 ? param(1) : 1) - 1;
        if (cy >= rows) cy = rows - 1;
        if (cx >= cols) cx = cols - 1;
        break;
    case 'J':
        if (param(0) == 2) {
            int x = cx, y = cy;
            clear_screen();
            cx = x;
            cy = y;
        }
        break;
    case 'K':
        for (int c = cx; c < cols; c++) cells[cy][c] = BLANK;
        break;
    case 'm':
        if (nparams == 0) fg = FG;
        for (int i = 0; i < nparams; i++) {
            int p = params[i];
            if (p == 0 || p == 39) fg = FG;
            else if (p >= 30 && p <= 37) fg = ANSI[p - 30];
            else if (p >= 90 && p <= 97) fg = ANSI[p - 90 + 8];
            else if (p == 38 && param(i + 1) == 2) {
                fg = (unsigned)(param(i + 2) & 0xFF) << 16 | (unsigned)(param(i + 3) & 0xFF) << 8 |
                     (unsigned)(param(i + 4) & 0xFF);
                i += 4;
            }
        }
        break;
    }
    mark(cy);
}

/* Change a cell of the cursor's row; of a wide character that loses one
   half, the other goes too. */
static void set_cell(int c, Cell to) {
    Cell *row = cells[cy];
    if (row[c].ch == HALF && to.ch != HALF && c) row[c - 1] = BLANK;
    if (c + 1 < cols && row[c + 1].ch == HALF) row[c + 1] = BLANK;
    row[c] = to;
}

static void put_character(unsigned code) {
    int width = utf8_cells(code);
    if (!width) { /* an accent: onto the letter before */
        int c = cx - 1;
        if (c > 0 && cells[cy][c].ch == HALF) c--;
        if (c < 0 || code > 0xFFFF || (code >= 0x200B && code <= 0x200F) || (code >= 0xFE00 && code <= 0xFE0F)) return;
        unsigned short *mark = cells[cy][c].mark;
        if (!mark[0]) mark[0] = (unsigned short)code;
        else if (!mark[1]) mark[1] = (unsigned short)code;
        return;
    }
    if (cx + width > cols) newline();
    set_cell(cx, (Cell){code, fg, {0, 0}});
    if (width == 2) {
        set_cell(cx + 1, BLANK); /* (what was there goes, with its other half) */
        cells[cy][cx + 1] = (Cell){HALF, fg, {0, 0}};
    }
    cx += width;
}

static void put(unsigned char b);

/* Bytes from 0x80 up, until they are a character. */
static char part[4];
static int part_len;

static void put_utf8(unsigned char b) {
    part[part_len++] = (char)b;
    while (part_len) {
        unsigned code;
        unsigned char lead = (unsigned char)part[0];
        int want = lead < 0xC2 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : lead < 0xF5 ? 4 : 1, k = 1;
        while (k < part_len && ((unsigned char)part[k] & 0xC0) == 0x80) k++;
        if (part_len < want && k == part_len) return; /* (not all of it yet) */
        int n = utf8_get(part, part_len, &code);
        part_len -= n;
        memmove(part, part + n, (size_t)part_len);
        if (code >= 0x80) {
            put_character(code);
        } else {
            int left = part_len; /* (an ordinary character cut the one before short: it is the last) */
            part_len = 0;
            put((unsigned char)code);
            if (left) return;
        }
    }
}

static void put(unsigned char b) {
    if (esc == 1) {
        esc = b == '[' ? 2 : b == ']' ? 3 : 0;
        nparams = 0;
        osc_len = 0;
        memset(params, 0, sizeof(params));
        return;
    }
    if (esc == 3 || esc == 4) { /* ESC ] text, ended by BEL or by ESC \ */
        if (b == 7 || esc == 4) {
            esc = 0;
            operating_system_command();
        } else if (b == 0x1B) {
            esc = 4;
        } else if (osc_len < (int)sizeof(osc) - 1) {
            osc[osc_len++] = (char)b;
        }
        return;
    }
    if (esc == 2) {
        if (b >= '0' && b <= '9') {
            if (nparams == 0) nparams = 1;
            if (nparams <= 8) params[nparams - 1] = params[nparams - 1] * 10 + (b - '0');
        } else if (b == ';') {
            nparams = (nparams < 1 ? 1 : nparams) + 1;
            if (nparams > 8) nparams = 8;
        } else if (b < 0x20 || b > 0x3F) {
            esc = 0;
            control_sequence((char)b);
        }
        return;
    }
    mark(cy);
    if (b >= 0x80 || part_len) {
        put_utf8(b);
        mark(cy);
        return;
    }
    switch (b) {
    case 0x1B: esc = 1; return;
    case '\n': newline(); break;
    case '\r': cx = 0; break;
    case 8:
        if (cx > 0) {
            cx--;
            set_cell(cx, BLANK);
        }
        break;
    case '\t':
        do put(' ');
        while (cx % 4);
        break;
    default:
        if (b < 32) break;
        put_character(b);
    }
    mark(cy);
}

/* ---- selecting and the clipboard ---- */

static int selected(int r, int c) {
    if (sel_a < 0 || sel_a == sel_b) return 0;
    int lo = sel_a < sel_b ? sel_a : sel_b, hi = sel_a < sel_b ? sel_b : sel_a, at = r * MAX_COLS + c;
    return at >= lo && at < hi;
}

static int cell_at(int x, int y) {
    int r = (y - PAD) / cell_h, c = (x - PAD + cell_w / 2) / cell_w;
    if (r < 0) r = 0;
    if (r >= rows) r = rows - 1;
    if (c < 0) c = 0;
    if (c > cols) c = cols;
    return r * MAX_COLS + c;
}

static void mark_selection(void) {
    if (sel_a < 0) return;
    mark(sel_a / MAX_COLS);
    mark(sel_b / MAX_COLS);
}

static void drop_selection(void) {
    mark_selection();
    sel_a = sel_b = -1;
}

/* What is in a cell, as UTF-8. */
static int cell_text(const Cell *cell, char *out) {
    int n = utf8_put(out, cell->ch ? cell->ch : ' ');
    for (int i = 0; i < 2 && cell->mark[i]; i++) n += utf8_put(out + n, cell->mark[i]);
    return n;
}

/* The selected text to the clipboard: lines without their trailing blanks. */
static void copy_selection(void) {
    if (sel_a < 0 || sel_a == sel_b) return;
    int lo = sel_a < sel_b ? sel_a : sel_b, hi = sel_a < sel_b ? sel_b : sel_a;
    static char out[MAX_ROWS * (MAX_COLS * 6 + 1)];
    int n = 0;
    for (int r = lo / MAX_COLS; r <= hi / MAX_COLS && r < rows; r++) {
        int from = r == lo / MAX_COLS ? lo % MAX_COLS : 0, to = r == hi / MAX_COLS ? hi % MAX_COLS : cols;
        if (to > cols) to = cols;
        int end = to;
        const Cell *row = shown_row(r);
        while (end > from && (row[end - 1].ch == ' ' || !row[end - 1].ch)) end--;
        if (from && row[from].ch == HALF) from--;
        for (int c = from; c < end && n < (int)sizeof(out) - 16; c++)
            if (row[c].ch != HALF) n += cell_text(&row[c], out + n);
        if (r < hi / MAX_COLS) out[n++] = '\n';
    }
    gui_clipboard_set(out, n);
}

static void paste(int master) {
    static char clip[8192];
    int n = gui_clipboard_get(clip, sizeof(clip)), k = 0;
    for (int i = 0; i < n; i++)
        if (clip[i] != '\r') clip[k++] = clip[i];
    if (k) fd_write(master, clip, (size_t)k);
}

/* ---- drawing ---- */

static int drawn_cy;

static void render(void) {
    /* The row the cursor was drawn on needs repainting too. */
    mark(drawn_cy);
    if (cy + back < rows) mark(cy + back);
    if (back) mark(0); /* (the note) */
    if (dirty_bottom < dirty_top) return;
    for (int r = dirty_top; r <= dirty_bottom; r++) {
        int y = PAD + r * cell_h;
        fill_rect(&win->pixels, 0, y, win->width, cell_h, BG);
        const Cell *row = shown_row(r);
        for (int c = 0; c < cols; c++) {
            int sel = selected(r, c);
            if (sel) fill_rect(&win->pixels, PAD + c * cell_w, y, cell_w, cell_h, 0x3A5A9A);
        }
        /* (the letters after all of the ground: some reach beyond their cell) */
        for (int c = 0; c < cols; c++) {
            if (row[c].ch <= ' ') continue;
            char text[16];
            int n = cell_text(&row[c], text);
            ui_mono(&win->pixels, PAD + c * cell_w, y, text, n, cell_w, 0, selected(r, c) ? 0xFFFFFF : row[c].fg);
        }
    }
    /* The cursor: a bar under the character, solid when focused (where
       its row is in view). */
    int x = PAD + (cx < cols ? cx : cols - 1) * cell_w, y = PAD + (cy + back) * cell_h;
    if (cy + back < rows) {
        if (focused) fill_rect(&win->pixels, x, y + cell_h - 3, cell_w, 3, FG);
        else draw_rect(&win->pixels, x, y + cell_h - 3, cell_w, 3, 0x6C7380);
    }
    /* Scrolled back: say so, top right. */
    if (back && dirty_top == 0) {
        char note[48];
        snprintf(note, sizeof(note), "%d line%s back, type to return", back, back == 1 ? "" : "s");
        int w = ui_text_width(note, 12, 0) + 16, nx = win->width - PAD - w;
        ui_box(&win->pixels, nx, PAD, w, cell_h, 3, ui_accent(0x3F7FC0), ui_accent(0x1D5FA8));
        ui_text(&win->pixels, nx + 8, PAD + (cell_h - 15) / 2, note, 12, 0, 0xFFFFFF);
    }

    drawn_cy = cy + back < rows ? cy + back : 0;
    gui_update(win, 0, PAD + dirty_top * cell_h, win->width, (dirty_bottom - dirty_top + 1) * cell_h);
    dirty_top = MAX_ROWS;
    dirty_bottom = -1;
}

/* The window changed size: as many cells as fit in it now. What is on
   screen stays (cut off at the right, and moved up if the cursor's row no
   longer fits); the program is told the new size through the terminal. */
static void resize_grid(int master) {
    int nc = (win->width - 2 * PAD) / cell_w, nr = (win->height - 2 * PAD) / cell_h;
    if (nc < 10) nc = 10;
    if (nr < 3) nr = 3;
    if (nc > MAX_COLS) nc = MAX_COLS;
    if (nr > MAX_ROWS) nr = MAX_ROWS;
    for (int r = 0; r < MAX_ROWS; r++)
        for (int c = r < rows ? cols : 0; c < MAX_COLS; c++) cells[r][c] = BLANK;
    if (cy >= nr) {
        int shift = cy - nr + 1;
        for (int r = 0; r < shift; r++) keep_line(cells[r]);
        memmove(cells[0], cells[shift], sizeof(cells[0]) * (size_t)(rows - shift));
        for (int r = rows - shift; r < rows; r++)
            for (int c = 0; c < MAX_COLS; c++) cells[r][c] = BLANK;
        cy -= shift;
    }
    cols = nc;
    rows = nr;
    sel_a = sel_b = -1;
    back = 0;
    if (cx > cols) cx = cols;
    fill_rect(&win->pixels, 0, 0, win->width, win->height, BG);
    mark(0);
    mark(rows - 1);
    drawn_cy = cy;
    pty_resize(master, cols, rows);
}

/* The text bigger or smaller: as many characters as fit then. */
static void text_size(int master, int to) {
    char value[8];
    if (to < 6 || to > 20 || to == cell_w) return;
    cell_w = to;
    cell_h = 2 * to;
    snprintf(value, sizeof(value), "%d", to);
    gui_setting_set("terminal_text", value);
    resize_grid(master);
    render();
}

/* Show a line of our own in the window. */
static void say(const char *text) {
    for (const char *p = text; *p; p++) put((unsigned char)*p);
}

/* Files were dropped here: their names, as if typed. */
static void type_names(int master) {
    char *list = gui_dropped_files();
    for (char *line = list; line && *line;) {
        char *end = strchr(line, '\n'), text[300];
        if (end) *end = 0;
        int n = snprintf(text, sizeof(text), strchr(line, ' ') ? "\"%s\" " : "%s ", line);
        fd_write(master, text, (size_t)n);
        line = end ? end + 1 : NULL;
    }
    free(list);
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    /* One argument may be a whole command line: terminal "ls -l". */
    char *command = argc > 2 ? join_args(argv + 1) : argc > 1 ? argv[1] : "sh";
    int for_program = argc > 1;
    if (for_program) {
        /* The program's name, as the title: "Terminal - name.exe". */
        char name[48];
        size_t n = 0;
        while (argv[1][n] && argv[1][n] != ' ' && n < 40) {
            name[n] = argv[1][n];
            n++;
        }
        name[n] = 0;
        const char *base = name;
        for (const char *p = name; *p; p++) {
            if (*p == '/') base = p + 1;
        }
        size_t len = strlen(base);
        strcpy(base_title, "Terminal - ");
        strcpy(base_title + 11, base);
        if (len < 4 || strcmp(base + len - 4, ".exe") != 0) strcpy(base_title + 11 + len, ".exe");
        base_title[39] = 0;
    }
    if (gui_connect() < 0) {
        printf("terminal: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    char value[8];
    if (gui_setting("terminal_text", value, sizeof(value)) == 0 && atoi(value) >= 6 && atoi(value) <= 20) {
        cell_w = atoi(value);
        cell_h = 2 * cell_w;
    }
    win = gui_window_new_resizable(cols * cell_w + 2 * PAD, rows * cell_h + 2 * PAD, base_title);
    if (win) gui_want_files(win, "Type the name here");
    if (!win) return 1;
    cols = (win->width - 2 * PAD) / cell_w; /* (big text: the window may have been kept to the screen) */
    rows = (win->height - 2 * PAD) / cell_h;
    strcpy(shown_title, base_title);
    /* The shell checks this to know it may rename the window. */
    setenv("TERM_WINDOW", "1");
    fill_rect(&win->pixels, 0, 0, win->width, win->height, BG);
    clear_screen();

    int ends[2];
    if (pty_open(ends) != 0) return 1;
    int master = ends[0];
    pty_resize(master, cols, rows);
    int child = spawn_fds(command, ends[1], ends[1], ends[1]);
    close(ends[1]);
    /* A program with no shell around it: Ctrl+C goes straight to it, and
       closing the window hangs it up. */
    if (for_program && child >= 0) pty_foreground(master, &child, 1);
    if (child < 0) {
        say("cannot start ");
        say(command);
        say(": ");
        say(last_error());
    }
    render();

    char buf[4096];
    int window_closed = 0, buttons = 0, selecting = 0;
    for (;;) {
        pollfd watch[2] = {{gui_fd(), POLLIN, 0}, {master, POLLIN, 0}};
        int ready = poll(watch, 2, -1);
        if (ready == EINTR) continue;
        if (ready < 0) break;
        if (watch[1].revents & (POLLIN | POLLHUP)) {
            i64 n = read(master, buf, sizeof(buf));
            if (n <= 0) break; /* the shell has exited */
            for (i64 i = 0; i < n; i++) put((unsigned char)buf[i]);
            render();
        }
        if (watch[0].revents) {
            gui_message m;
            int got, closing = 0;
            while ((got = gui_poll(&m)) > 0) {
                if (m.type == MSG_KEY) {
                    if (m.a == CTRL('V') && m.b == 1) { /* (chosen from what was copied lately) */
                        paste(master);
                        continue;
                    }
                    if (m.a > KEY_SWITCH_BACK) continue; /* (F1 and the like: text programs do not know them) */
                    if ((m.d & MOD_CTRL) && !(m.d & MOD_ALT) && (m.a == '+' || m.a == '=' || m.a == '-' || m.a == '0')) {
                        text_size(master, m.a == '0' ? CHAR_WIDTH : m.a == '-' ? cell_w - 1 : cell_w + 1);
                        continue;
                    }
                    char key[5] = {(char)m.a}; /* (a character as UTF-8, an arrow as its byte) */
                    int key_len = key_text(m.a, key);
                    if (!key_len) key[0] = (char)m.a;
                    if (back) { /* typing returns to the live screen */
                        scroll_view(0);
                        render();
                    }
                    if (sel_a >= 0) {
                        drop_selection();
                        render();
                    }
                    fd_write(master, key, key_len ? (size_t)key_len : 1);
                } else if (m.type == MSG_WHEEL) {
                    scroll_view(back - m.c * 3);
                    render();
                } else if (m.type == MSG_MOUSE) {
                    /* Drag to select (the selection is copied when the button
                       is let go); a right click pastes. */
                    int pressed = m.c & ~buttons;
                    buttons = m.c;
                    if (pressed & MOUSE_LEFT) {
                        drop_selection();
                        sel_a = sel_b = cell_at(m.a, m.b);
                        selecting = 1;
                    } else if (selecting && (m.c & MOUSE_LEFT)) {
                        int at = cell_at(m.a, m.b);
                        if (at != sel_b) {
                            mark_selection();
                            sel_b = at;
                            mark_selection(); /* (marks the rows between too) */
                            render();
                        }
                    } else if (selecting) {
                        selecting = 0;
                        copy_selection();
                    }
                    if (pressed & MOUSE_RIGHT) paste(master);
                } else if (m.type == MSG_DROP) {
                    type_names(master);
                } else if (m.type == MSG_CLOSE) {
                    closing = 1;
                } else if (m.type == MSG_FOCUS) {
                    focused = m.a;
                    render();
                } else if (m.type == MSG_RESIZED && gui_resized(win, &m) == 0) {
                    resize_grid(master);
                    render();
                }
            }
            if (got < 0 || closing) { /* the desktop has gone, or the window was closed */
                window_closed = 1;
                break;
            }
        }
    }
    /* A program run in its own window: keep its output on screen until it
       has been read. */
    if (for_program && !window_closed && child >= 0) {
        int status = wait(child);
        set_title(NULL);
        fg = 0x6C7380;
        say(cx ? "\n\n[" : "\n[");
        say(base_title + 11);
        if (status == 0) {
            say(" finished]");
        } else if (status == -1) {
            say(" was stopped]");
        } else if (status == CRASHED) {
            say(" crashed: there is a report in /crashes]");
        } else {
            char code[16];
            int k = 0, v = status < 0 ? -status : status;
            do code[k++] = (char)('0' + v % 10);
            while (v /= 10);
            say(" exited with code ");
            if (status < 0) put('-');
            while (k) put((unsigned char)code[--k]);
            say("]");
        }
        say("  Press any key to close this window.");
        render();
        gui_message m;
        int got;
        while ((got = gui_next(&m, -1)) >= 0) {
            if (got > 0 && (m.type == MSG_KEY || m.type == MSG_CLOSE)) break;
        }
    }
    gui_window_close(win);
    close(master); /* hangs up whatever is still running in it */
    return 0;
}
