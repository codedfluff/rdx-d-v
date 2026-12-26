/* notepad - a text editor in a window.

   Usage: notepad [file]

   Type to write; arrows, Home, End, Page Up/Down and a click move the
   cursor. Drag to select (Ctrl+A selects everything); Ctrl+C copies,
   Ctrl+X cuts, Ctrl+V pastes, with the clipboard all
   programs share; a right click has them in a menu. Ctrl+Z undoes, Ctrl+Y redoes. The buttons at the top
   (or Ctrl+N, Ctrl+O, Ctrl+S) start a new text, open a file and save.
   Opening, and saving a text with no name yet, show the folders and files
   to choose from; Save as gives the text another name.
   Find (Ctrl+F) selects the next match and Ctrl+G the one after;
   Replace (Ctrl+R) asks what to replace and with what, then replaces
   every match (capitals or not), which one Ctrl+Z puts back.
   Ctrl+L goes to a line by its number. Shift with the arrows (or a click)
   selects, Ctrl+Left and Right go by words, Ctrl+Home and End to the
   start and the end, and a double click selects a word. Tab with several
   lines selected moves them in, Shift+Tab moves them out.
   Programs (C, JavaScript, Rust, rx, Python, shell) are coloured and have
   line numbers; Ctrl+K shows or hides the numbers for any text. Ctrl with
   + and - makes the letters bigger and smaller, Ctrl+0 as they were.
   Ctrl+Q closes the window; what is not saved yet is asked about first. */
#include "gui.h"
#include "ui.h"

#define TOOLBAR_H 44
#define ASK_H 38    /* the bar with a question, under the toolbar */
#define STATUS_H 26
#define PAD 6
#define SCROLL_W 12

#define C_TEXT ui_theme(0x1E2230)
#define C_SELECT ui_theme(0xBFDDF7)

static gui_window *win;
static char *text;
static int len, cap;
static int cursor;         /* offset in text */
static int top_line;       /* first line shown */
static int left_col;       /* first column shown */
static int want_col = -1;  /* the column up/down keep to */
static int modified;
static char path[256];
static char message[96];   /* shown in the status bar until the next key */

/* The bar with a question, and what is typed there. */
static int asking;         /* 0 no, or one of these: */
#define ASK_FIND 3         /* what to find */
#define ASK_REPLACE 4      /* what to replace */
#define ASK_WITH 5         /* what to replace it with */
#define ASK_LINE 6         /* which line to go to */
#define ASK_UNSAVED 7      /* save the changes first? */
static char field[256];
static int field_len; /* where its caret is */

/* What was about to happen when there turned out to be unsaved changes. */
enum { THEN_NOTHING, THEN_NEW, THEN_OPEN, THEN_CLOSE, THEN_DROPPED };
static char dropped[256]; /* the file for THEN_DROPPED */
static int then, closing;
static int cell_w = 8;     /* how wide a letter is */
#define ROW (cell_w * 2 + 2)
static int mods;           /* Shift, Ctrl... held with the last key or click */

/* ---------------------------------------------------------------- the text */

static int reserve(int more) {
    if (len + more + 1 <= cap) return 1;
    int want = cap ? cap * 2 : 4096;
    while (want < len + more + 1) want *= 2;
    char *bigger = realloc(text, (size_t)want);
    if (!bigger) return 0;
    text = bigger;
    cap = want;
    return 1;
}

/* Undo and redo: every change is kept as "these bytes were put in (or
   taken out) at this place". Typing a run of letters, or rubbing out a
   run, is kept as one change, so Ctrl+Z takes back a word at a time. */
typedef struct {
    char kind; /* 'i' inserted, 'e' erased */
    int at, n;
    char *bytes;
    u64 when;
    int group; /* changes with the same (nonzero) group are undone together */
} Change;

#define UNDO_MAX 300
static Change undo_list[UNDO_MAX], redo_list[UNDO_MAX];
static int undo_count, redo_count, recording = 1;
static int group_now, group_seq; /* the group changes made now go into */

static void forget(Change *list, int *count) {
    for (int i = 0; i < *count; i++) free(list[i].bytes);
    *count = 0;
}

static void push_change(Change *list, int *count, Change c) {
    if (*count == UNDO_MAX) { /* full: the oldest is forgotten */
        free(list[0].bytes);
        memmove(&list[0], &list[1], sizeof(Change) * (UNDO_MAX - 1));
        (*count)--;
    }
    list[(*count)++] = c;
}

static void remember(char kind, int at, const char *bytes, int n) {
    if (!recording || n <= 0) return;
    forget(redo_list, &redo_count);
    u64 now = uptime_ms();
    Change *last = undo_count ? &undo_list[undo_count - 1] : NULL;
    int word_end = n == 1 && (bytes[0] == ' ' || bytes[0] == '\n');
    /* One more letter of the same run (within a few seconds): grow it. */
    if (last && last->kind == kind && n <= 4 && utf8_next(bytes, n, 0) == n && now - last->when < 3000 && !word_end && !group_now && !last->group) {
        if (kind == 'i' && at == last->at + last->n) {
            char *b = realloc(last->bytes, (size_t)(last->n + n));
            if (b) {
                memcpy(b + last->n, bytes, (size_t)n);
                last->n += n;
                last->bytes = b;
                last->when = now;
                return;
            }
        } else if (kind == 'e' && (at + n == last->at || at == last->at)) {
            char *b = realloc(last->bytes, (size_t)(last->n + n));
            if (b) {
                if (at + n == last->at) { /* Backspace: in front */
                    memmove(b + n, b, (size_t)last->n);
                    memcpy(b, bytes, (size_t)n);
                    last->at = at;
                } else { /* Delete: behind */
                    memcpy(b + last->n, bytes, (size_t)n);
                }
                last->n += n;
                last->bytes = b;
                last->when = now;
                return;
            }
        }
    }
    Change c = {kind, at, n, malloc((size_t)n), now, group_now};
    if (!c.bytes) return;
    memcpy(c.bytes, bytes, (size_t)n);
    push_change(undo_list, &undo_count, c);
}

static void insert(const char *s, int n) {
    if (n <= 0 || !reserve(n)) return;
    remember('i', cursor, s, n);
    memmove(text + cursor + n, text + cursor, (size_t)(len - cursor));
    memcpy(text + cursor, s, (size_t)n);
    len += n;
    cursor += n;
    text[len] = 0;
    modified = 1;
}

static void erase(int at, int n) {
    if (at < 0 || n <= 0 || at + n > len) return;
    remember('e', at, text + at, n);
    memmove(text + at, text + at + n, (size_t)(len - at - n));
    len -= n;
    text[len] = 0;
    if (cursor > at + n) cursor -= n;
    else if (cursor > at) cursor = at;
    modified = 1;
}

/* Take back the last change (or, from the redo list, do it again). */
static void replay_one(Change *from, int *from_count, Change *to, int *to_count) {
    Change c = from[--*from_count];
    recording = 0;
    if (c.kind == 'i') { /* it was put in: take it out (or, redoing an erase, take it out again) */
        erase(c.at, c.n);
        cursor = c.at;
    } else {
        cursor = c.at;
        insert(c.bytes, c.n);
    }
    recording = 1;
    c.kind = c.kind == 'i' ? 'e' : 'i'; /* doing it again is the opposite */
    c.when = 0;                          /* (never grown by later typing) */
    push_change(to, to_count, c);
}

/* A whole group (such as Replace all) goes at once. */
static int replay(Change *from, int *from_count, Change *to, int *to_count) {
    if (!*from_count) return 0;
    int group = from[*from_count - 1].group;
    do replay_one(from, from_count, to, to_count);
    while (group && *from_count && from[*from_count - 1].group == group);
    return 1;
}

static int undo(void) { return replay(undo_list, &undo_count, redo_list, &redo_count); }
static int redo(void) { return replay(redo_list, &redo_count, undo_list, &undo_count); }

/* The selection: from `anchor` to the cursor (none when anchor < 0 or equal). */
static int anchor = -1;

static int has_selection(void) { return anchor >= 0 && anchor != cursor; }

static void selection(int *from, int *to) {
    *from = anchor < cursor ? anchor : cursor;
    *to = anchor < cursor ? cursor : anchor;
}

/* Take the selected text out (typing, Backspace and paste replace it). */
static int delete_selection(void) {
    if (!has_selection()) {
        anchor = -1;
        return 0;
    }
    int from, to;
    selection(&from, &to);
    anchor = -1;
    erase(from, to - from);
    cursor = from;
    return 1;
}

static void copy_selection(void) {
    if (!has_selection()) return;
    int from, to;
    selection(&from, &to);
    gui_clipboard_set(text + from, to - from);
}

static void paste(void) {
    char *clip = malloc(GUI_CLIPBOARD_MAX + 1);
    if (!clip) return;
    int n = gui_clipboard_get(clip, GUI_CLIPBOARD_MAX + 1), k = 0;
    for (int i = 0; i < n; i++)
        if (clip[i] != '\r') clip[k++] = clip[i];
    delete_selection();
    insert(clip, k);
    free(clip);
}

static int line_start(int at) {
    while (at > 0 && text[at - 1] != '\n') at--;
    return at;
}

static int line_end(int at) {
    while (at < len && text[at] != '\n') at++;
    return at;
}

/* Line and column of an offset (counting from 0, in cells: a tab is one
   here, a Chinese letter two). */
static void where(int at, int *line, int *col) {
    int l = 0, start = 0;
    for (int i = 0; i < at; i++)
        if (text[i] == '\n') l++, start = i + 1;
    *line = l;
    *col = text_cells(text + start, at - start);
}

/* The offset of a line and column (clamped to the line). */
static int offset_of(int line, int col) {
    int at = 0;
    for (int l = 0; l < line && at < len; at++)
        if (text[at] == '\n') l++;
    int end = line_end(at);
    return at < end ? at + (int)text_fit(text + at, end - at, col) : end;
}

static int line_count(void) {
    int n = 1;
    for (int i = 0; i < len; i++) n += text[i] == '\n';
    return n;
}

/* ---------------------------------------------------------------- files */

static const char *base_name(const char *p) {
    const char *slash = strrchr(p, '/');
    return slash ? slash + 1 : p;
}

static void set_title(void) {
    static char shown[64];
    char title[64];
    gui_unsaved(win, modified && (len || path[0]));
    snprintf(title, sizeof(title), "%s%s - Text editor", modified ? "*" : "", path[0] ? base_name(path) : "Untitled");
    if (strcmp(title, shown) == 0) return; /* (only when it changes) */
    strcpy(shown, title);
    gui_set_title(win, title);
}

static void say(const char *a, const char *b) {
    message[0] = 0;
    strncat(message, a, sizeof(message) - 1);
    if (b) strncat(message, b, sizeof(message) - 1 - strlen(message));
}

static int load(const char *name) {
    i64 size = file_read(name, NULL, 0);
    if (size < 0) {
        say("No such file: ", name);
        return 0;
    }
    char *data = malloc((size_t)size + 1);
    if (!data) {
        say("Not enough memory for ", name);
        return 0;
    }
    file_read(name, data, (size_t)size);
    data[size] = 0;
    /* (carriage returns from other systems are dropped) */
    int n = 0;
    for (i64 i = 0; i < size; i++)
        if (data[i] != '\r') data[n++] = data[i];
    data[n] = 0;
    free(text);
    text = data;
    len = n;
    cap = (int)size + 1;
    cursor = top_line = left_col = 0;
    anchor = -1;
    forget(undo_list, &undo_count);
    forget(redo_list, &redo_count);
    modified = 0;
    strncpy(path, name, sizeof(path) - 1);
    path[sizeof(path) - 1] = 0;
    if (win) gui_recent_add(name);
    say("Opened ", name);
    return 1;
}

static int save(const char *name) {
    if (file_write(name, text ? text : "", (size_t)len) < 0) {
        say("Could not save ", name);
        return 0;
    }
    if (name != path) {
        strncpy(path, name, sizeof(path) - 1);
        path[sizeof(path) - 1] = 0;
    }
    modified = 0;
    if (win) gui_recent_add(name);
    say("Saved ", name);
    return 1;
}

static void new_text(void) {
    len = cursor = top_line = left_col = 0;
    anchor = -1;
    forget(undo_list, &undo_count);
    forget(redo_list, &redo_count);
    if (text) text[0] = 0;
    path[0] = 0;
    modified = 0;
    say("A new text", NULL);
}

/* ---------------------------------------------------------------- find and replace */

static char find_text[128];

static int match_len; /* of what search() found (a capital may take more bytes) */

/* Where `what` next appears at or after `from` (capitals or not), or -1. */
static int search(int from, const char *what) {
    unsigned first, x, y;
    if (!*what) return -1;
    utf8_get(what, -1, &first);
    first = utf8_lower(first);
    for (int at = from; at < len;) {
        int t = at + utf8_get(text + at, len - at, &x), next = t;
        if (utf8_lower(x) == first) {
            const char *w = what + utf8_get(what, -1, &y);
            while (*w && t < len) {
                int n = utf8_get(text + t, len - t, &x), m = utf8_get(w, -1, &y);
                if (utf8_lower(x) != utf8_lower(y)) break;
                t += n;
                w += m;
            }
            if (!*w) {
                match_len = t - at;
                return at;
            }
        }
        at = next;
    }
    return -1;
}

/* Select the next match after the cursor (going round to the top). */
static void find_next(void) {
    if (!find_text[0]) {
        say("Nothing to find yet (Ctrl+F)", NULL);
        return;
    }
    int from = cursor;
    if (has_selection()) {
        int a, b;
        selection(&a, &b);
        from = b;
    }
    int at = search(from, find_text);
    int wrapped = 0;
    if (at < 0) {
        at = search(0, find_text);
        wrapped = 1;
    }
    if (at < 0) {
        say("Not found: ", find_text);
        return;
    }
    anchor = at;
    cursor = at + match_len;
    say(wrapped ? "Went round to the top (Ctrl+G: next)" : "Found (Ctrl+G: next)", NULL);
}

/* Replace every match; one Ctrl+Z takes them all back. */
static void replace_all(const char *with) {
    int wn = (int)strlen(with), count = 0;
    if (!find_text[0]) return;
    group_now = ++group_seq;
    for (int at = search(0, find_text); at >= 0; at = search(at + wn, find_text)) {
        erase(at, match_len);
        cursor = at;
        insert(with, wn);
        count++;
    }
    group_now = 0;
    anchor = -1;
    char note[48];
    if (count) snprintf(note, sizeof(note), "Replaced %d (Ctrl+Z puts them back)", count);
    else snprintf(note, sizeof(note), "Not found: ");
    say(note, count ? NULL : find_text);
}

/* ---------------------------------------------------------------- colours for programs */

enum { L_NONE, L_C, L_JS, L_RUST, L_RX, L_HASH };
enum { S_TEXT, S_WORD, S_STRING, S_COMMENT, S_NUMBER, S_DIRECTIVE };
static const unsigned STYLE_COLORS[] = {0x1E2230, 0x7A3EB1, 0x2B7A3D, 0x808898, 0xB3541E, 0x1F6FA8};
static int numbers = -1; /* line numbers: 0, 1, or -1 for "if it is a program" */

static int language(void) {
    static const struct { const char *ending; int is; } KINDS[] = {
        {".c", L_C}, {".h", L_C}, {".js", L_JS}, {".json", L_JS}, {".rs", L_RUST}, {".rx", L_RX},
        {".py", L_HASH}, {".sh", L_HASH}, {".rc", L_HASH}, {".cfg", L_HASH},
    };
    size_t n = strlen(path);
    for (size_t i = 0; i < sizeof(KINDS) / sizeof(KINDS[0]); i++) {
        size_t m = strlen(KINDS[i].ending);
        if (n > m && !strcmp(path + n - m, KINDS[i].ending)) return KINDS[i].is;
    }
    return L_NONE;
}

static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_word(char c) { return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (c & 0x80); }

static int is_keyword(int lang, const char *s, int n) {
    static const char *WORDS[] = {
        [L_NONE] = "",
        [L_C] = " auto break case char const continue default do double else enum extern float for goto if inline int long register return"
                " short signed sizeof static struct switch typedef union unsigned void volatile while NULL size_t u8 u16 u32 u64 i32 i64 ",
        [L_JS] = " async await break case catch class const continue default delete do else export extends false finally for function if import"
                 " in instanceof let new null of return static super switch this throw true try typeof undefined var void while yield ",
        [L_RUST] = " as async await break const continue crate dyn else enum extern false fn for if impl in let loop match mod move mut pub ref"
                   " return self Self static struct super trait true type unsafe use where while bool u8 u16 u32 u64 usize i32 i64 str String ",
        [L_RX] = " let fn if else while for in return break continue true false nil and or not ",
        [L_HASH] = " and as break class continue def do done elif else except exit export False fi finally for from if import in is lambda None"
                   " not or pass raise return set then True try unset while with yield ",
    };
    char word[24];
    if (n > 20) return 0;
    word[0] = ' ';
    memcpy(word + 1, s, (size_t)n);
    word[n + 1] = ' ';
    word[n + 2] = 0;
    return strstr(WORDS[lang], word) != NULL;
}

/* The style of each character from `from` up to `to`. The text is read
   from its start: a comment may have begun long before. */
static unsigned char *styles(int lang, int from, int to) {
    static unsigned char *out;
    static int room;
    if (to - from + 1 > room) {
        unsigned char *bigger = realloc(out, (size_t)(to - from + 1));
        if (!bigger) return NULL;
        out = bigger;
        room = to - from + 1;
    }
    int hash = lang == L_HASH, slashes = !hash;
    for (int i = 0; i < to;) {
        int start = i, style = S_TEXT;
        char ch = text[i];
        if (slashes && ch == '/' && i + 1 < len && text[i + 1] == '/') {
            style = S_COMMENT;
            i = line_end(i);
        } else if (slashes && ch == '/' && i + 1 < len && text[i + 1] == '*') {
            style = S_COMMENT;
            i += 2;
            while (i < len && !(text[i] == '/' && text[i - 1] == '*' && i - 1 > start + 1)) i++;
            if (i < len) i++;
        } else if (ch == '#' && lang != L_JS) {
            style = lang == L_C || lang == L_RUST ? S_DIRECTIVE : S_COMMENT;
            if (style == S_COMMENT) i = line_end(i);
            else for (i++; i < len && is_word(text[i]);) i++;
        } else if (ch == '"' || ch == '`' || (ch == '\'' && !(lang == L_RUST && i + 2 < len && text[i + 1] != '\\' && text[i + 2] != '\''))) {
            style = S_STRING;
            for (i++; i < len && text[i] != ch && (text[i] != '\n' || ch == '`'); i++)
                if (text[i] == '\\' && i + 1 < len) i++;
            if (i < len && text[i] == ch) i++;
        } else if (is_word(ch)) {
            while (i < len && is_word(text[i])) i++;
            if (is_digit(ch)) style = S_NUMBER;
            else if (is_keyword(lang, text + start, i - start)) style = S_WORD;
        } else {
            i++;
        }
        for (int k = start > from ? start : from; k < i && k < to; k++) out[k - from] = (unsigned char)style;
    }
    return out;
}

/* ---------------------------------------------------------------- drawing */

typedef struct {
    const char *label;
    int x, w;
} Button;

static Button choice[3] = {{"Save", 0, 0}, {"Discard", 0, 0}, {"Cancel", 0, 0}};

enum { NEW, OPEN, SAVE, SAVE_AS, UNDO, REDO, FIND, REPLACE, TOOLS };
static Button tool[TOOLS] = {{"New", 0, 0}, {"Open", 0, 0}, {"Save", 0, 0}, {"Save as", 0, 0}, {"Undo", 0, 0}, {"Redo", 0, 0}, {"Find", 0, 0}, {"Replace", 0, 0}};
static int hot = -1; /* the button the pointer is over: a tool, or 100 + a choice */

/* Where the text begins, from the top. */
static int text_top(void) { return TOOLBAR_H + (asking ? ASK_H : 0); }

static int rows_shown(void) { return (win->height - text_top() - STATUS_H - 2 * PAD) / ROW; }

/* Where the text starts: after the line numbers, if they are shown. */
static int text_x(void) {
    if (numbers == 0 || (numbers < 0 && language() == L_NONE)) return PAD;
    int digits = 3;
    for (int n = line_count(); n >= 1000; n /= 10) digits++;
    return PAD + digits * cell_w + 12;
}
static int cols_shown(void) { return (win->width - text_x() - PAD - SCROLL_W) / cell_w; }

static int under(int x, int y) {
    if (y >= 9 && y < 35)
        for (int i = 0; i < TOOLS; i++)
            if (x >= tool[i].x && x < tool[i].x + tool[i].w) return i;
    if (asking == ASK_UNSAVED && y >= TOOLBAR_H + 6 && y < TOOLBAR_H + 32)
        for (int i = 0; i < 3; i++)
            if (x >= choice[i].x && x < choice[i].x + choice[i].w) return 100 + i;
    return -1;
}

static void keep_cursor_in_view(void) {
    int line, col;
    where(cursor, &line, &col);
    int rows = rows_shown(), cols = cols_shown();
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (line < top_line) top_line = line;
    if (line >= top_line + rows) top_line = line - rows + 1;
    if (col < left_col) left_col = col;
    if (col >= left_col + cols) left_col = col - cols + 1;
}

static void draw(void) {
    canvas *c = &win->pixels;
    int W = win->width, H = win->height, top = text_top();
    fill_rect(c, 0, 0, W, H, ui_theme(0xFFFFFF));
    /* The toolbar: buttons, then the file's name. */
    ui_toolbar(c, 0, 0, W, TOOLBAR_H);
    int x = 8;
    for (int i = 0; i < TOOLS; i++) {
        int off = (i == UNDO && !undo_count) || (i == REDO && !redo_count);
        if (i == UNDO || i == FIND) x += 10;
        tool[i].x = x;
        tool[i].w = ui_text_width(tool[i].label, UI_SIZE, 0) + 24;
        ui_button(c, x, 9, tool[i].w, 26, tool[i].label, (hot == i ? UI_LIT : 0) | (off ? UI_OFF : 0));
        x += tool[i].w + 4;
    }
    ui_text_fit(c, x + 10, 14, W - x - 20, path[0] ? path : "Not saved yet", UI_SIZE, 0, UI_FAINT);
    if (asking) {
        const char *q = asking == ASK_UNSAVED ? "Save the changes first?" : asking == ASK_LINE ? "Go to line"
                      : asking == ASK_FIND ? "Find" : asking == ASK_REPLACE ? "Replace" : "Replace it with";
        ui_surface(c, 0, TOOLBAR_H, W, ASK_H, 0, 0xFFF9E3, 0xFDF1C4);
        ui_surface(c, 0, TOOLBAR_H + ASK_H - 1, W, 1, 0, 0xD9C88C, 0xD9C88C);
        x = 12 + ui_text(c, 12, TOOLBAR_H + 11, q, UI_SIZE, 0, UI_INK) + 12;
        if (asking == ASK_UNSAVED) {
            for (int i = 0; i < 3; i++) {
                choice[i].x = x;
                choice[i].w = ui_text_width(choice[i].label, UI_SIZE, 0) + 28;
                ui_button(c, x, TOOLBAR_H + 6, choice[i].w, 26, choice[i].label, (i ? 0 : UI_ON) | (hot == 100 + i ? UI_LIT : 0));
                x += choice[i].w + 6;
            }
        } else {
            ui_field(c, x, TOOLBAR_H + 6, W - x - 12, 26, field, field_len, "Enter goes on, Esc gives up");
        }
    }
    /* The text. */
    keep_cursor_in_view();
    int rows = rows_shown(), cols = cols_shown();
    int at = offset_of(top_line, 0);
    if (top_line > 0 && at == 0) at = 0;
    int cur_line, cur_col;
    where(cursor, &cur_line, &cur_col);
    int sel_from = 0, sel_to = 0;
    if (has_selection()) selection(&sel_from, &sel_to);
    int lang = language(), left = text_x(), first = at, last = at;
    unsigned char *style = NULL;
    if (lang != L_NONE) {
        for (int r = 0; r < rows && last < len; r++) last = line_end(last) + 1;
        if (last > len) last = len;
        style = styles(lang, first, last);
    }
    if (left > PAD) {
        ui_box(c, 0, top, left - 6, H - top - STATUS_H, 0, UI_PANEL, UI_PANEL);
        ui_box(c, left - 7, top, 1, H - top - STATUS_H, 0, UI_RULE, UI_RULE);
    }
    for (int r = 0; r < rows && at <= len; r++) {
        int end = line_end(at);
        int y = top + PAD + r * ROW;
        if (top_line + r == cur_line && !has_selection()) fill_rect(c, left - (left > PAD ? 6 : PAD), y, W, ROW, ui_theme(0xEEF6FD));
        if (left > PAD) {
            char number[12];
            snprintf(number, sizeof(number), "%d", top_line + r + 1);
            int n = (int)strlen(number);
            ui_mono(c, left - 12 - n * cell_w, y + 1, number, n, cell_w, 0, top_line + r == cur_line ? UI_BLUE : ui_theme(0x9AA8BA));
        }
        int k = (int)text_fit(text + at, end - at, left_col), col = text_cells(text + at, k);
        if (col < left_col && k < end - at) { /* (the left edge goes through a wide letter) */
            k = (int)utf8_next(text + at, end - at, k);
            col = text_cells(text + at, k);
        }
        while (at + k <= end && col - left_col < cols) {
            int x = left + (col - left_col) * cell_w, next = (int)utf8_next(text + at, end - at, k);
            int cells = at + k == end ? 1 : text_cells(text + at + k, next - k);
            if (at + k >= sel_from && at + k < sel_to) fill_rect(c, x, y, cells * cell_w, ROW, C_SELECT); /* (the line's end too) */
            if (at + k == end) break;
            if (text[at + k] != '\t') ui_mono(c, x, y + 1, text + at + k, next - k, cell_w, 0, style && at + k < last ? ui_theme(STYLE_COLORS[style[at + k - first]]) : C_TEXT);
            col += cells;
            k = next;
        }
        if (top_line + r == cur_line && !asking) fill_rect(c, left + (cur_col - left_col) * cell_w, y, 2, ROW, UI_BLUE);
        if (end >= len) break;
        at = end + 1;
    }
    int lines = line_count();
    ui_scrollbar(c, W - SCROLL_W, top, SCROLL_W, H - top - STATUS_H, top_line, rows, lines);
    /* The status bar. */
    ui_surface(c, 0, H - STATUS_H, W, STATUS_H, 0, 0xF8FBFE, 0xE4EDF6);
    ui_surface(c, 0, H - STATUS_H, W, 1, 0, 0xB4C5D8, 0xB4C5D8);
    char status[80];
    snprintf(status, sizeof(status), "Line %d of %d, column %d", cur_line + 1, lines, cur_col + 1);
    int sw = ui_text_width(status, UI_SIZE, 0);
    ui_text(c, W - 24 - sw, H - 21, status, UI_SIZE, 0, UI_FAINT);
    ui_text_fit(c, 12, H - 21, W - sw - 60, message, UI_SIZE, 0, UI_INK);
    gui_update(win, 0, 0, W, H);
    set_title();
}

/* ---------------------------------------------------------------- input */

static void ask(int what) {
    asking = what;
    field_len = 0;
    field[0] = 0;
    if (what == ASK_FIND || what == ASK_REPLACE) {
        /* Start from the selected words (if short and on one line), or the last search. */
        int a = 0, b = 0;
        if (has_selection()) selection(&a, &b);
        int one_line = 1;
        for (int i = a; i < b; i++)
            if (text[i] == '\n') one_line = 0;
        if (b > a && b - a < (int)sizeof(find_text) && one_line) {
            memcpy(field, text + a, (size_t)(b - a));
            field[b - a] = 0;
        } else {
            strcpy(field, find_text);
        }
    }
    field_len = (int)strlen(field);
}

static int buttons; /* of the mouse, held down */

static void ask_open(void) {
    char to[sizeof(path)];
    strcpy(to, path);
    if (gui_choose_file(win, draw, 0, NULL, to, sizeof(to))) load(to);
    buttons = 0; /* (let go of over the other window) */
}

/* Returns whether it is saved. */
static int save_as(void) {
    char to[sizeof(path)];
    strcpy(to, path);
    draw(); /* (without the question just answered) */
    int ok = gui_choose_file(win, draw, 1, NULL, to, sizeof(to)) && save(to);
    buttons = 0;
    return ok;
}

/* Go on with what the unsaved changes held up. */
static void go_on(void) {
    int what = then;
    then = THEN_NOTHING;
    if (what == THEN_NEW) new_text();
    else if (what == THEN_OPEN) ask_open();
    else if (what == THEN_DROPPED) load(dropped);
    else if (what == THEN_CLOSE) closing = 1;
}

/* Do something that loses the text: after asking, if it is not saved. */
static void leave_for(int what) {
    then = what;
    if (modified && (len || path[0])) asking = ASK_UNSAVED;
    else go_on();
}

static void answer(int button) { /* 0 save, 1 discard, 2 cancel */
    asking = 0;
    int closes = then == THEN_CLOSE;
    if (button != 2 && (button == 1 || (path[0] ? save(path) : save_as()))) {
        go_on();
        return;
    }
    then = THEN_NOTHING;
    if (closes) gui_stay(win);
}

static void field_key(int key) {
    if (asking == ASK_UNSAVED) {
        if (key == '\n' || key == '\r' || key == 's' || key == 'y') answer(0);
        else if (key == 'd' || key == 'n') answer(1);
        else if (key == KEY_ESCAPE || key == 'c') answer(2);
        return;
    }
    if (key == KEY_ESCAPE) {
        asking = 0;
        then = THEN_NOTHING;
    } else if (key == '\n' || key == '\r') {
        int what = asking;
        asking = 0;
        if (what == ASK_WITH) { /* (replacing with nothing is fine) */
            replace_all(field);
            return;
        }
        if (!field[0]) return;
        if (what == ASK_LINE) {
            cursor = offset_of(atoi(field) > 1 ? atoi(field) - 1 : 0, 0);
            anchor = -1;
            top_line = atoi(field) - 1 - rows_shown() / 2; /* (in the middle) */
            if (top_line < 0) top_line = 0;
        }
        else {
            strncpy(find_text, field, sizeof(find_text) - 1);
            find_text[sizeof(find_text) - 1] = 0;
            if (what == ASK_FIND) {
                find_next();
            } else {
                ask(ASK_WITH);
            }
        }
    } else {
        text_edit(field, sizeof(field), &field_len, key);
    }
}

/* The start of the word before `at`, or the end of the one after. */
static int word_from(int at, int way) {
    if (way < 0) {
        while (at > 0 && !is_word(text[at - 1])) at--;
        while (at > 0 && is_word(text[at - 1])) at--;
    } else {
        while (at < len && !is_word(text[at])) at++;
        while (at < len && is_word(text[at])) at++;
    }
    return at;
}

/* Move the selected lines in by four spaces, or out again; one Ctrl+Z
   puts them back. */
static void indent_lines(int out) {
    int from, to;
    selection(&from, &to);
    from = line_start(from);
    if (to > from && text[to - 1] == '\n') to--; /* (a line only just touched stays) */
    group_now = ++group_seq;
    for (int at = from; at <= to;) {
        if (!out) {
            cursor = at;
            insert("    ", 4);
            to += 4;
        } else {
            int n = 0;
            while (n < 4 && at + n < len && text[at + n] == ' ') n++;
            if (!n && at < len && text[at] == '\t') n = 1;
            erase(at, n);
            to -= n;
        }
        at = line_end(at) + 1;
        if (at > len) break;
    }
    group_now = 0;
    anchor = from;
    cursor = to > from ? to : from;
}

static void move_lines(int delta) {
    int line, col;
    where(cursor, &line, &col);
    if (want_col < 0) want_col = col;
    line += delta;
    if (line < 0) line = 0;
    int last = line_count() - 1;
    if (line > last) line = last;
    cursor = offset_of(line, want_col);
}

/* Returns 0 to close the window. */
static int key(int k) {
    char typed[5];
    message[0] = 0;
    if ((mods & MOD_CTRL) && !(mods & MOD_ALT) && (k == '+' || k == '=' || k == '-' || k == '0')) {
        int to = k == '0' ? 8 : k == '-' ? cell_w - 1 : cell_w + 1;
        if (to >= 6 && to <= 20) cell_w = to;
        return 1;
    }
    if (asking) {
        field_key(k);
        return 1;
    }
    int moves = k == KEY_LEFT || k == KEY_RIGHT || k == KEY_UP || k == KEY_DOWN || k == KEY_HOME || k == KEY_END || k == KEY_PAGE_UP || k == KEY_PAGE_DOWN;
    int extend = moves && (mods & MOD_SHIFT);
    if (extend && anchor < 0) anchor = cursor;
    if ((k == KEY_LEFT || k == KEY_RIGHT) && has_selection() && !(mods & (MOD_SHIFT | MOD_CTRL))) { /* to that end of the selection */
        int from, to;
        selection(&from, &to);
        cursor = k == KEY_LEFT ? from : to;
        anchor = -1;
        keep_cursor_in_view();
        return 1;
    }
    if (k == '\t' && has_selection()) {
        int from, to;
        selection(&from, &to);
        if ((mods & MOD_SHIFT) || line_end(from) < to) { /* several lines */
            indent_lines(mods & MOD_SHIFT);
            return 1;
        }
    }
    if (k != KEY_UP && k != KEY_DOWN && k != KEY_PAGE_UP && k != KEY_PAGE_DOWN) want_col = -1;
    switch (k) { /* the selection: kept by these, replaced by what is typed, dropped by moving */
    case CTRL('A'):
        anchor = 0;
        cursor = len;
        return 1;
    case CTRL('C'):
        copy_selection();
        if (has_selection()) say("Copied", NULL);
        return 1;
    case CTRL('X'):
        copy_selection();
        delete_selection();
        return 1;
    case CTRL('V'):
        paste();
        return 1;
    case KEY_DELETE:
    case '\b':
    case 127:
        if (delete_selection()) return 1;
        break;
    case CTRL('Q'):
    case CTRL('S'):
    case CTRL('O'):
    case CTRL('N'):
    case CTRL('F'):
    case CTRL('G'):
    case CTRL('R'):
    case CTRL('L'):
    case CTRL('K'):
        break;
    default:
        if (extend) break;
        if (key_types(k)) delete_selection();
        else if (k == '\r' || k == '\n' || k == '\t') delete_selection();
        else anchor = -1;
    }
    switch (k) {
    case CTRL('Q'):
        leave_for(THEN_CLOSE);
        return !closing;
    case CTRL('L'):
        ask(ASK_LINE);
        break;
    case CTRL('K'):
        numbers = text_x() == PAD;
        break;
    case CTRL('S'):
        if (path[0]) save(path);
        else save_as();
        break;
    case CTRL('O'):
        leave_for(THEN_OPEN);
        break;
    case CTRL('N'):
        leave_for(THEN_NEW);
        break;
    case CTRL('F'):
        ask(ASK_FIND);
        break;
    case CTRL('G'):
        find_next();
        break;
    case CTRL('R'):
        ask(ASK_REPLACE);
        break;
    case CTRL('Z'):
        if (!undo()) say("Nothing to undo", NULL);
        break;
    case CTRL('Y'):
        if (!redo()) say("Nothing to redo", NULL);
        break;
    case KEY_LEFT:
        if (mods & MOD_CTRL) cursor = word_from(cursor, -1);
        else cursor = (int)utf8_prev(text, cursor);
        break;
    case KEY_RIGHT:
        if (mods & MOD_CTRL) cursor = word_from(cursor, 1);
        else cursor = (int)utf8_next(text, len, cursor);
        break;
    case KEY_UP:
        move_lines(-1);
        break;
    case KEY_DOWN:
        move_lines(1);
        break;
    case KEY_PAGE_UP:
        move_lines(-rows_shown());
        break;
    case KEY_PAGE_DOWN:
        move_lines(rows_shown());
        break;
    case KEY_HOME:
        cursor = mods & MOD_CTRL ? 0 : line_start(cursor);
        break;
    case KEY_END:
        cursor = mods & MOD_CTRL ? len : line_end(cursor);
        break;
    case KEY_DELETE:
        if (cursor < len) erase(cursor, (int)utf8_next(text, len, cursor) - cursor);
        break;
    case '\b':
    case 127:
        if (cursor > 0) {
            int from = (int)utf8_prev(text, cursor);
            erase(from, cursor - from);
        }
        break;
    case '\r':
    case '\n': {
        /* A new line, indented like this one. */
        char indent[81] = "\n";
        int n = 1;
        for (int i = line_start(cursor); i < cursor && (text[i] == ' ' || text[i] == '\t') && n < 80; i++) indent[n++] = text[i];
        insert(indent, n);
        break;
    }
    case '\t':
        insert("    ", 4);
        break;
    default:
        insert(typed, key_text(k, typed));
    }
    return 1;
}

/* The offset of the character at a point in the text area. */
static int offset_at(int x, int y) {
    int line = top_line + (y - text_top() - PAD) / ROW, col = left_col + (x - text_x() + cell_w / 2) / cell_w;
    if (y < text_top() + PAD) line = top_line - 1; /* (dragging above the text scrolls up) */
    if (line < 0) line = 0;
    if (col < 0) col = 0;
    int last = line_count() - 1;
    if (line > last) line = last;
    return offset_of(line, col);
}

/* Show the text from this line on. The cursor stays where it is unless it
   would leave the view. */
static void scroll_to(int line) {
    int last = line_count() - 1, at, col;
    top_line = line > last ? last : line;
    if (top_line < 0) top_line = 0;
    where(cursor, &at, &col);
    if (at < top_line) cursor = offset_of(top_line, col);
    else if (at >= top_line + rows_shown()) cursor = offset_of(top_line + rows_shown() - 1, col);
}

/* The scroll bar, taken hold of at y: that place in the text in the middle. */
static void drag_scroll(int y) {
    int room = win->height - text_top() - STATUS_H, all = line_count(), to = (int)((i64)(y - text_top()) * all / (room > 0 ? room : 1)) - rows_shown() / 2;
    anchor = -1;
    scroll_to(to > all - rows_shown() ? all - rows_shown() : to);
}

static int scrolling; /* the scroll bar is held */

/* Returns 1 if the press went into the text (a selection may follow). */
static int click(int x, int y) {
    int on = under(x, y);
    if (asking == ASK_UNSAVED) {
        if (on >= 100) answer(on - 100);
        return 0; /* (nothing else until it is answered) */
    }
    if (y < TOOLBAR_H) {
        if (on < 0) return 0;
        asking = 0;
        then = THEN_NOTHING;
        message[0] = 0;
        if (on == NEW) leave_for(THEN_NEW);
        else if (on == OPEN) leave_for(THEN_OPEN);
        else if (on == FIND) ask(ASK_FIND);
        else if (on == REPLACE) ask(ASK_REPLACE);
        else if (on == UNDO) anchor = -1, undo();
        else if (on == REDO) anchor = -1, redo();
        else if (on == SAVE && path[0]) save(path);
        else save_as();
        return 0;
    }
    if (y < text_top() || y >= win->height - STATUS_H) return 0;
    if (x >= win->width - SCROLL_W) {
        scrolling = line_count() > rows_shown();
        if (scrolling) drag_scroll(y);
        return 0;
    }
    int at = offset_at(x, y); /* (before the question's bar goes, which moves the text) */
    asking = 0;
    then = THEN_NOTHING;
    static u64 last_click;
    static int last_at = -1;
    want_col = -1;
    if (mods & MOD_SHIFT) { /* up to here */
        if (anchor < 0) anchor = cursor;
        cursor = at;
        return 1;
    }
    if (at == last_at && uptime_ms() - last_click < 450) { /* a double click: the word */
        last_at = -1;
        anchor = cursor = at;
        while (anchor > 0 && is_word(text[anchor - 1])) anchor--;
        while (cursor < len && is_word(text[cursor])) cursor++;
        return 0;
    }
    last_at = at;
    last_click = uptime_ms();
    cursor = anchor = at;
    return 1;
}

static void right_click(int x, int y) {
    static const int KEYS[] = {CTRL('Z'), CTRL('Y'), 0, CTRL('X'), CTRL('C'), CTRL('V'), 0, CTRL('A'), CTRL('F')};
    int at = offset_at(x, y), from, to;
    selection(&from, &to);
    if (!has_selection() || at < from || at > to) { /* (on the selection it stays) */
        cursor = at;
        anchor = -1;
        draw();
    }
    char some[2];
    int chosen = has_selection();
    const gui_menu_item items[] = {
        {"Undo", "Ctrl+Z", 0, !undo_count}, {"Redo", "Ctrl+Y", 0, !redo_count}, {NULL, NULL, 0, 0},
        {"Cut", "Ctrl+X", 0, !chosen}, {"Copy", "Ctrl+C", 0, !chosen}, {"Paste", "Ctrl+V", 0, !gui_clipboard_get(some, 2)}, {NULL, NULL, 0, 0},
        {"Select all", "Ctrl+A", 0, 0}, {"Find", "Ctrl+F", 0, 0},
    };
    int choice = gui_menu(win, x, y, items, (int)(sizeof(items) / sizeof(items[0])));
    if (choice >= 0) key(KEYS[choice]);
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("notepad: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new_resizable(760, 500, "Text editor");
    if (win) gui_want_files(win, "Open here");
    if (!win) return 1;
    gui_want_hover(win);
    reserve(1);
    if (text) text[0] = 0;
    if (argc > 1 && !load(argv[1])) {
        strncpy(path, argv[1], sizeof(path) - 1); /* a new file of that name */
        say("New file: ", argv[1]);
    }
    draw();
    int selecting = 0;
    for (;;) {
        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) return 0;
        if (got == 0) continue;
        if (m.type == MSG_THEME) draw();
        if (m.type == MSG_DROP && !asking && gui_dropped_file(dropped, sizeof(path)) == 0) {
            leave_for(THEN_DROPPED);
            draw();
        }
        if (m.type == MSG_CLOSE) {
            leave_for(THEN_CLOSE);
            if (closing) break;
            draw();
        } else if (m.type == MSG_KEY) {
            mods = m.d;
            if (!key(m.a) || closing) break;
            draw();
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c;
            mods = m.d;
            if (pressed & MOUSE_LEFT) {
                selecting = click(m.a, m.b);
                if (closing) break;
                draw();
            } else if (scrolling) {
                if (m.c & MOUSE_LEFT) {
                    drag_scroll(m.b);
                    draw();
                } else {
                    scrolling = 0;
                }
            } else if (selecting && (m.c & MOUSE_LEFT)) { /* dragging: the selection follows */
                int at = offset_at(m.a, m.b);
                if (at != cursor) {
                    cursor = at;
                    draw();
                }
            } else if (selecting) {
                selecting = 0;
                if (anchor == cursor) anchor = -1;
            } else if (under(m.a, m.b) != hot) {
                hot = under(m.a, m.b);
                draw();
            }
            if ((pressed & MOUSE_RIGHT) && !asking && m.b >= text_top() && m.b < win->height - STATUS_H) {
                right_click(m.a, m.b);
                buttons = 0;
                if (closing) break;
                draw();
            }
        } else if (m.type == MSG_RESIZED) {
            if (gui_resized(win, &m) == 0) draw();
        } else if (m.type == MSG_WHEEL) {
            scroll_to(top_line + m.c * 3);
            draw();
        }
    }
    gui_window_close(win);
    return 0;
}
