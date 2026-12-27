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
   Several texts are open in tabs: Ctrl+T, Ctrl+W, Ctrl+Tab. Several
   cursors type at once: Ctrl+click puts one more, Ctrl+Alt+Up and Down one
   in the next line, Ctrl+D chooses the next text like the chosen one (with
   Shift all of them), Esc goes back to one. Ctrl+Shift+F looks through all
   files of a folder; F4 goes to the next place found.
   F5 (or Run) saves a program and runs it (C is compiled first; also shell
   and rx): what it says is shown below, F4 or a click goes to the line an
   error names, F5 again stops it. What is not saved is
   kept in ~/.recover every few seconds, and is there again after a crash.
   Ctrl+Q closes the window; what is not saved yet is asked about first. */
#include "fileops.h"
#include "gui.h"
#include "print.h"
#include "sheets.h"
#include "ui.h"

#define TOOLBAR_H 44
#define ASK_H 38    /* the bar with a question, under the toolbar */
#define STATUS_H 26
#define TABS_H 30
#define FOUND_H 176 /* what was found in files, above the status bar */
#define BAR_TOP (TOOLBAR_H + (doc_count > 1 ? TABS_H : 0))
#define BOTTOM (STATUS_H + (found_open ? FOUND_H : 0))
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
static int doc_count = 1, doc;   /* the tabs, and the one that is shown */
static int found_open;
static char path[256];
static char message[96];   /* shown in the status bar until the next key */

/* The bar with a question, and what is typed there. */
static int asking;         /* 0 no, or one of these: */
#define ASK_FIND 3         /* what to find */
#define ASK_REPLACE 4      /* what to replace */
#define ASK_WITH 5         /* what to replace it with */
#define ASK_LINE 6         /* which line to go to */
#define ASK_UNSAVED 7      /* save the changes first? */
#define ASK_FILES 8        /* what to find in all files of a folder */
static char field[256];
static int field_len; /* where its caret is */

/* What was about to happen when there turned out to be unsaved changes. */
enum { THEN_NOTHING, THEN_CLOSE, THEN_TAB };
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

#define UNDO_MAX 2000
static Change *undo_list, *redo_list; /* (UNDO_MAX each) */
static u64 changes, kept;             /* how often the text changed; and when it was last kept for a crash */
static int undo_count, redo_count, recording = 1;
static int group_now, group_seq; /* the group changes made now go into */

static void forget(Change *list, int *count) {
    for (int i = 0; i < *count; i++) free(list[i].bytes);
    *count = 0;
}

static void push_change(Change *list, int *count, Change c) {
    if (*count == UNDO_MAX) { /* full: the oldest is forgotten, a group as a whole */
        int gone = 1;
        while (list[0].group && gone < UNDO_MAX && list[gone].group == list[0].group) gone++;
        for (int i = 0; i < gone; i++) free(list[i].bytes);
        memmove(&list[0], &list[gone], sizeof(Change) * (size_t)(UNDO_MAX - gone));
        *count -= gone;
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
    changes++;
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
    changes++;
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

/* The other cursors, when there are several. */
typedef struct {
    int cursor, anchor, main;
} Caret;
#define MORE 400
static Caret more[MORE];
static int more_count;

/* All cursors, the last in the text first, without those that met. */
static int carets_take(Caret *all) {
    int n = 0;
    all[n++] = (Caret){cursor, anchor, 1};
    for (int i = 0; i < more_count; i++) {
        int k = n++;
        for (; k > 0 && all[k - 1].cursor < more[i].cursor; k--) all[k] = all[k - 1];
        all[k] = more[i];
        all[k].main = 0;
    }
    int kept_ones = 1;
    for (int i = 1; i < n; i++) {
        Caret *a = &all[kept_ones - 1], b = all[i];
        int a_from = a->anchor >= 0 && a->anchor < a->cursor ? a->anchor : a->cursor, a_to = a->anchor > a->cursor ? a->anchor : a->cursor;
        int b_from = b.anchor >= 0 && b.anchor < b.cursor ? b.anchor : b.cursor, b_to = b.anchor > b.cursor ? b.anchor : b.cursor;
        if (a->cursor != b.cursor && b_to <= a_from) {
            all[kept_ones++] = b;
            continue;
        }
        int from = a_from < b_from ? a_from : b_from, to = a_to > b_to ? a_to : b_to, back = a->anchor > a->cursor || b.anchor > b.cursor;
        a->main |= b.main;
        a->cursor = back ? from : to;
        a->anchor = from == to ? -1 : back ? to : from;
    }
    return kept_ones;
}

static void carets_put(const Caret *all, int n) {
    more_count = 0;
    for (int i = 0; i < n; i++) {
        if (all[i].main) cursor = all[i].cursor, anchor = all[i].anchor;
        else more[more_count++] = all[i];
    }
}

/* One more cursor: where the main one is stays one of the others. */
static int caret_leave(void) {
    if (more_count == MORE) return 0;
    more[more_count++] = (Caret){cursor, anchor, 0};
    return 1;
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
    if (more_count) { /* all that is selected, each on a line */
        static Caret all[MORE + 1];
        int n = carets_take(all), at = 0;
        char *out = malloc(GUI_CLIPBOARD_MAX);
        if (!out) return;
        for (int i = n - 1; i >= 0; i--) {
            int from = all[i].anchor < 0 ? all[i].cursor : all[i].anchor, to = all[i].cursor;
            if (from > to) from = all[i].cursor, to = all[i].anchor;
            if (to - from + 1 > GUI_CLIPBOARD_MAX - at) break;
            memcpy(out + at, text + from, (size_t)(to - from));
            at += to - from;
            if (i) out[at++] = '\n';
        }
        gui_clipboard_set(out, at);
        free(out);
        return;
    }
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

static int any_unsaved(void);
static void recover_forget(void);

static void set_title(void) {
    static char shown[64];
    char title[64];
    gui_unsaved(win, any_unsaved());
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
    more_count = 0;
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
    recover_forget();
    if (win) gui_recent_add(name);
    say("Saved ", name);
    return 1;
}

/* ---------------------------------------------------------------- several texts */

#define MOST_DOCS 12
typedef struct {
    char *text;
    int len, cap, cursor, anchor, top_line, left_col, modified, undo_count, redo_count;
    Change *undo_list, *redo_list;
    u64 changes, kept;
    unsigned id;  /* of the copy for a crash */
    int has_copy; /* there is one */
    char path[256];
} Doc;
static Doc docs[MOST_DOCS]; /* (docs[doc] is old: what is shown is in the variables above) */

static void doc_put(void) {
    Doc *d = &docs[doc];
    d->text = text, d->len = len, d->cap = cap, d->cursor = cursor, d->anchor = anchor, d->top_line = top_line, d->left_col = left_col;
    d->modified = modified, d->undo_count = undo_count, d->redo_count = redo_count, d->undo_list = undo_list, d->redo_list = redo_list;
    d->changes = changes, d->kept = kept;
    strcpy(d->path, path);
}

static void doc_take(int i) {
    const Doc *d = &docs[doc = i];
    text = d->text, len = d->len, cap = d->cap, cursor = d->cursor, anchor = d->anchor, top_line = d->top_line, left_col = d->left_col;
    modified = d->modified, undo_count = d->undo_count, redo_count = d->redo_count, undo_list = d->undo_list, redo_list = d->redo_list;
    changes = d->changes, kept = d->kept;
    strcpy(path, d->path);
    more_count = 0;
    want_col = -1;
}

static int doc_make(int i) { /* an empty one */
    Doc d;
    memset(&d, 0, sizeof(d));
    d.anchor = -1;
    d.text = calloc(1, d.cap = 4096);
    d.undo_list = calloc(UNDO_MAX, sizeof(Change));
    d.redo_list = calloc(UNDO_MAX, sizeof(Change));
    getrandom(&d.id, sizeof(d.id));
    if (!d.text || !d.undo_list || !d.redo_list) {
        free(d.text), free(d.undo_list), free(d.redo_list);
        return 0;
    }
    docs[i] = d;
    return 1;
}

static void tab_to(int i) {
    if (i == doc || i < 0 || i >= doc_count) return;
    doc_put();
    doc_take(i);
}

static int tab_new(void) {
    if (doc_count == MOST_DOCS || !doc_make(doc_count)) {
        say(doc_count == MOST_DOCS ? "So many texts are open already" : "Not enough memory", NULL);
        return 0;
    }
    tab_to(doc_count++);
    return 1;
}

/* Close the tab that is shown (what is in it is lost). */
static void tab_close(void) {
    recover_forget();
    if (doc_count == 1) {
        closing = 1;
        return;
    }
    int gone = doc;
    forget(undo_list, &undo_count);
    forget(redo_list, &redo_count);
    free(text), free(undo_list), free(redo_list);
    doc_take(gone ? gone - 1 : 1);
    memmove(&docs[gone], &docs[gone + 1], sizeof(Doc) * (size_t)(doc_count - gone - 1));
    doc_count--;
    if (!gone) doc = 0;
}

static int blank(void) { return !path[0] && !len && !modified; }

static int unsaved(int i) {
    if (i == doc) return modified && (len || path[0]);
    return docs[i].modified && (docs[i].len || docs[i].path[0]);
}

static int any_unsaved(void) {
    for (int i = 0; i < doc_count; i++)
        if (unsaved(i)) return 1;
    return 0;
}

/* Open a file: where it is open already, or here if there is nothing yet,
   or in a new tab. */
static int open_file(const char *name) {
    char full[sizeof(path)] = "";
    if (name[0] != '/') {
        getcwd(full, sizeof(full) - 1);
        if (full[0] && full[strlen(full) - 1] != '/') strcat(full, "/");
    }
    if (strlen(full) + strlen(name) >= sizeof(full)) return 0;
    strcat(full, name);
    for (int i = 0; i < doc_count; i++)
        if (!strcmp(i == doc ? path : docs[i].path, full)) {
            tab_to(i);
            return 1;
        }
    if (blank()) return load(full);
    int was = doc;
    if (!tab_new()) return 0;
    if (load(full)) return 1;
    tab_close();
    tab_to(was);
    return 0;
}

/* ---------------------------------------------------------------- kept for a crash */

/* What is not saved is written to a file of its own every few seconds; if
   the program or the computer stops, the next text editor finds it. */
#define RECOVER home_path(".recover")
#define RECOVER_MOST (16 << 20)

static void recover_name(char *out, int max) { snprintf(out, (size_t)max, "%s/%d-%u", RECOVER, getpid(), docs[doc].id); }

static void recover_forget(void) {
    char name[256];
    if (!docs[doc].has_copy) return;
    recover_name(name, sizeof(name));
    file_delete(name);
    docs[doc].has_copy = 0;
}

static void recover_keep(void) {
    char name[256];
    size_t head = strlen(path) + 1;
    if (!unsaved(doc) || changes == kept || len > RECOVER_MOST) return;
    char *all = malloc(head + (size_t)len);
    if (!all) return;
    memcpy(all, path, head - 1);
    all[head - 1] = '\n';
    memcpy(all + head, text, (size_t)len);
    mkdir(RECOVER);
    file_set_mode(RECOVER, 0700);
    recover_name(name, sizeof(name));
    if (file_write(name, all, head + (size_t)len) >= 0) docs[doc].has_copy = 1;
    kept = changes;
    free(all);
}

static int runs(int pid) { /* another text editor of this number (this one has just begun) */
    proc_info p;
    for (int i = 0; pid != getpid() && proc_list(i, &p) == 0; i++)
        if ((int)p.pid == pid && !strncmp(p.name, "notepad", 7)) return 1;
    return 0;
}

/* Bring back what others left behind. How many. */
static int recover_all(void) {
    char name[128], names[MOST_DOCS][128];
    int n = 0, back = 0;
    char here[256];
    getcwd(here, sizeof(here));
    if (chdir(RECOVER) != 0) return 0;
    for (int i = 0; n < MOST_DOCS - 1 && file_list(i, name, sizeof(name)) != -1; i++)
        if (name[0] >= '0' && name[0] <= '9' && !runs(atoi(name))) strcpy(names[n++], name);
    chdir(here);
    for (int i = 0; i < n; i++) {
        char from[256];
        snprintf(from, sizeof(from), "%s/%s", RECOVER, names[i]);
        i64 size = file_read(from, NULL, 0);
        char *data = size > 0 ? malloc((size_t)size + 1) : NULL;
        if (!data) continue;
        file_read(from, data, (size_t)size);
        data[size] = 0;
        char *body = strchr(data, '\n');
        if (body && body - data < (int)sizeof(path) && (blank() || tab_new())) {
            *body++ = 0;
            recording = 0;
            insert(body, (int)(data + size - body));
            recording = 1;
            strcpy(path, data);
            cursor = 0;
            recover_keep();
            if (docs[doc].has_copy) file_delete(from);
            back++;
        }
        free(data);
    }
    if (back) say(back == 1 ? "This was not saved when the editor stopped: here it is again" : "These were not saved when the editor stopped: here they are again", NULL);
    return back;
}

/* ---------------------------------------------------------------- find and replace */

static char find_text[128];

static int match_len; /* of what search() found (a capital may take more bytes) */

/* Where `what` next appears at or after `from` (capitals or not), or -1. */
static int search_in(const char *text, int len, int from, const char *what) {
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

static int search(int from, const char *what) { return search_in(text, len, from, what); }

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


enum { NEW, OPEN, SAVE, SAVE_AS, UNDO, REDO, FIND, REPLACE, RUN, TOOLS };
static Button tool[TOOLS] = {{"New", 0, 0}, {"Open", 0, 0}, {"Save", 0, 0}, {"Save as", 0, 0}, {"Undo", 0, 0}, {"Redo", 0, 0}, {"Find", 0, 0}, {"Replace", 0, 0}, {"Run", 0, 0}};
static int hot = -1; /* the tool the pointer is over */

/* Where the text begins, from the top. */
static int text_top(void) { return BAR_TOP + (asking ? ASK_H : 0); }

static int rows_shown(void) { return (win->height - text_top() - BOTTOM - 2 * PAD) / ROW; }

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

static int pointer_x, pointer_y;

static int tab_w(void) {
    int w = (win->width - 40) / doc_count;
    return w > 190 ? 190 : w;
}

static void draw_tabs(void) {
    canvas *c = &win->pixels;
    ui_surface(c, 0, TOOLBAR_H, win->width, TABS_H, 0, 0xDCE6F1, 0xCFDCEA);
    int w = tab_w();
    for (int i = 0; i < doc_count; i++) {
        int x = 4 + i * w, over = pointer_y >= TOOLBAR_H && pointer_y < BAR_TOP && pointer_x >= x && pointer_x < x + w;
        const char *name = i == doc ? path : docs[i].path;
        char shown[140];
        snprintf(shown, sizeof(shown), "%s%s", unsaved(i) ? "*" : "", name[0] ? base_name(name) : "Untitled");
        if (i == doc || over) ui_box(c, x, TOOLBAR_H + 3, w - 3, TABS_H - 3, 3, i == doc ? UI_PAPER : UI_PANEL, i == doc ? UI_PAPER : UI_PANEL);
        ui_text_fit(c, x + 10, TOOLBAR_H + 8, w - 38, shown, UI_SIZE, 0, i == doc ? UI_INK : UI_FAINT);
        if (i == doc || over)
            for (int k = 0; k < 7; k++) fill_rect(c, x + w - 20 + k, TOOLBAR_H + 13 + k, 2, 1, UI_FAINT), fill_rect(c, x + w - 14 - k, TOOLBAR_H + 13 + k, 2, 1, UI_FAINT);
    }
    int x = 4 + doc_count * w + 6;
    fill_rect(c, x + 5, TOOLBAR_H + 10, 2, 12, UI_INK), fill_rect(c, x, TOOLBAR_H + 15, 12, 2, UI_INK);
}

/* ---- find in files: a bit at a time, so that the window goes on working */

typedef struct {
    char *path;
    int line;       /* 0: no place, only something a program said (see run_start) */
    char text[200];
} Hit;
#define MOST_HITS 1000
static Hit hits[MOST_HITS];
static int hit_count, hit_top, hit_on = -1;
static char files_question[80], files_folder[256], files_what[128];
static char **waiting; /* folders and files still to be looked at ('/' or '-' before the path) */
static int waiting_count, waiting_room, files_seen;

/* ---- running the program that is being written (the rest is further down) */

static int run_pid, run_fd = -1;     /* the shell that does it, and what it says */
static char ran[140], run_folder[256]; /* its name (empty: the list below is of places that were found) */
static char run_state[60];

static void run_stop(void) {
    if (run_fd < 0) return;
    kill(-run_pid, SIGKILL);
    close(run_fd);
    wait(run_pid);
    run_fd = -1;
    strcpy(run_state, "stopped");
}

static int files_add(const char *path, int is_folder, void *arg) {
    (void)arg;
    char to[256];
    if (base_name(path)[0] == '.' || !strcmp(path, "/proc") || (strlen(path) > 4 && !strcmp(path + strlen(path) - 4, ".exe")) || file_link_target(path, to, sizeof(to)) >= 0) return 0;
    if (waiting_count == waiting_room) {
        char **bigger = realloc(waiting, sizeof(char *) * (size_t)(waiting_room ? waiting_room * 2 : 256));
        if (!bigger) return -1;
        waiting = bigger;
        waiting_room = waiting_room ? waiting_room * 2 : 256;
    }
    size_t n = strlen(path);
    char *one = malloc(n + 2);
    if (!one) return -1;
    one[0] = is_folder ? '/' : '-';
    memcpy(one + 1, path, n + 1);
    waiting[waiting_count++] = one;
    return 0;
}

static void files_of(const char *folder) { /* (the last one waiting is looked at first: so turn them round) */
    int from = waiting_count;
    folder_each(folder, files_add, NULL);
    for (int a = from, b = waiting_count - 1; a < b; a++, b--) {
        char *t = waiting[a];
        waiting[a] = waiting[b], waiting[b] = t;
    }
}

static void files_stop(void) {
    while (waiting_count) free(waiting[--waiting_count]);
}

static void hits_forget(void) {
    for (int i = 0; i < hit_count; i++) free(hits[i].path);
    hit_count = hit_top = files_seen = 0;
    hit_on = -1;
}

static void files_start(const char *what) {
    files_stop();
    run_stop();
    hits_forget();
    ran[0] = 0;
    snprintf(files_what, sizeof(files_what), "%s", what);
    found_open = 1;
    files_of(files_folder);
}

static void files_look(const char *name) {
    i64 size = file_read(name, NULL, 0);
    if (size <= 0 || size > 4 << 20) return;
    char *data = malloc((size_t)size + 1);
    if (!data) return;
    size = file_read(name, data, (size_t)size);
    if (size < 0) size = 0;
    data[size] = 0;
    files_seen++;
    if (!memchr(data, 0, (size_t)(size < 4096 ? size : 4096))) { /* (a zero: not a text) */
        int line = 1, counted = 0;
        for (int at = search_in(data, (int)size, 0, files_what); at >= 0 && hit_count < MOST_HITS;) {
            for (; counted < at; counted++) line += data[counted] == '\n';
            int from = at, to = at;
            while (from > 0 && data[from - 1] != '\n') from--;
            while (from < at && (data[from] == ' ' || data[from] == '\t')) from++;
            while (to < size && data[to] != '\n') to++;
            Hit *h = &hits[hit_count];
            if (!(h->path = malloc(strlen(name) + 1))) break;
            strcpy(h->path, name);
            h->line = line;
            if (at - from > 60) from = (int)utf8_prev(data, at - 40);
            int n = to - from < 110 ? to - from : (int)utf8_prev(data + from, 110);
            memcpy(h->text, data + from, (size_t)n);
            h->text[n] = 0;
            for (char *q = h->text; *q; q++)
                if ((unsigned char)*q < 32) *q = ' ';
            hit_count++;
            at = to < size ? search_in(data, (int)size, to, files_what) : -1; /* (each line once) */
        }
    }
    free(data);
}

/* Go on looking for some milliseconds. */
static void files_step(void) {
    u64 until = uptime_ms() + 15;
    while (waiting_count && uptime_ms() < until) {
        char *one = waiting[--waiting_count];
        if (one[0] == '/') files_of(one + 1);
        else files_look(one + 1);
        free(one);
        if (hit_count == MOST_HITS) files_stop();
    }
}

#define HIT_H 20
#define HITS_SHOWN ((FOUND_H - 30) / HIT_H)

static void draw_found(void) {
    canvas *c = &win->pixels;
    int y = win->height - BOTTOM, W = win->width;
    char head[400];
    ui_box(c, 0, y, W, FOUND_H, 0, UI_PAPER, UI_PAPER);
    ui_surface(c, 0, y, W, 26, 0, 0xF8FBFE, 0xE4EDF6);
    fill_rect(c, 0, y, W, 1, UI_RULE);
    snprintf(head, sizeof(head), "\"%s\" in %s: %s%d line%s, %d file%s looked at%s", files_what, files_folder, hit_count == MOST_HITS ? "the first " : "", hit_count,
             hit_count == 1 ? "" : "s", files_seen, files_seen == 1 ? "" : "s", waiting_count ? "..." : "");
    if (ran[0]) snprintf(head, sizeof(head), "%s: %s", ran, run_state);
    ui_text_fit(c, 12, y + 6, W - 60, head, UI_SIZE, 0, UI_INK);
    for (int k = 0; k < 9; k++) fill_rect(c, W - 24 + k, y + 9 + k, 2, 1, UI_FAINT), fill_rect(c, W - 16 - k, y + 9 + k, 2, 1, UI_FAINT);
    for (int i = 0; i < HITS_SHOWN && hit_top + i < hit_count; i++) {
        const Hit *h = &hits[hit_top + i];
        int row = y + 28 + i * HIT_H, over = pointer_y >= row && pointer_y < row + HIT_H && pointer_x < W - SCROLL_W;
        if (hit_top + i == hit_on || over) ui_box(c, 3, row, W - SCROLL_W - 6, HIT_H, 2, hit_top + i == hit_on ? C_SELECT : UI_PANEL, hit_top + i == hit_on ? C_SELECT : UI_PANEL);
        if (!h->line) {
            ui_text_fit(c, 12, row + 3, W - SCROLL_W - 24, h->text, UI_SIZE, 0, UI_INK);
            continue;
        }
        size_t skip = strlen(ran[0] ? run_folder : files_folder);
        char where_is[300];
        snprintf(where_is, sizeof(where_is), "%s:%d", h->path + (skip > 1 && strlen(h->path) > skip ? skip + 1 : 1), h->line);
        ui_text_fit(c, 12, row + 3, 210, where_is, UI_SIZE, 0, UI_BLUE);
        ui_text_fit(c, 230, row + 3, W - SCROLL_W - 240, h->text, UI_SIZE, 0, UI_INK);
    }
    ui_scrollbar(c, W - SCROLL_W, y + 27, SCROLL_W, FOUND_H - 27, hit_top, HITS_SHOWN, hit_count);
}

static void hit_scroll(int to) {
    if (to > hit_count - HITS_SHOWN) to = hit_count - HITS_SHOWN;
    hit_top = to < 0 ? 0 : to;
}

static void hit_go(int i) { /* show a place that was found */
    int by = i < hit_on ? -1 : 1;
    while (i >= 0 && i < hit_count && !hits[i].line) i += by;
    if (i < 0 || i >= hit_count) return;
    hit_on = i;
    if (i < hit_top) hit_scroll(i);
    if (i >= hit_top + HITS_SHOWN) hit_scroll(i - HITS_SHOWN + 1);
    if (!open_file(hits[i].path)) return;
    more_count = 0;
    cursor = offset_of(hits[i].line - 1, 0);
    anchor = -1;
    int at = ran[0] ? -1 : search(cursor, files_what);
    if (at >= 0 && at <= line_end(cursor)) anchor = at, cursor = at + match_len;
    top_line = hits[i].line - 1 - rows_shown() / 2;
    if (top_line < 0) top_line = 0;
}

/* A line a program said: "name:12: ..." is a place, if there is such a file. */
static void run_line(char *line) {
    int at_end = hit_top + HITS_SHOWN >= hit_count;
    if (hit_count == MOST_HITS) { /* (the oldest go) */
        for (int i = 0; i < 100; i++) free(hits[i].path);
        memmove(hits, hits + 100, sizeof(Hit) * (MOST_HITS - 100));
        hit_count -= 100, hit_top = hit_top > 100 ? hit_top - 100 : 0, hit_on = hit_on >= 100 ? hit_on - 100 : -1;
    }
    Hit *h = &hits[hit_count];
    char full[300];
    const char *say = line, *colon = strchr(line, ':');
    h->path = NULL, h->line = 0;
    if (colon && colon > line && colon - line < 200 && is_digit(colon[1])) {
        int n = (int)(colon - line), number = atoi(colon + 1);
        const char *p = colon + 1;
        while (is_digit(*p)) p++;
        if (line[0] == '/') snprintf(full, sizeof(full), "%.*s", n, line);
        else snprintf(full, sizeof(full), "%s/%.*s", strcmp(run_folder, "/") ? run_folder : "", n, line);
        if (*p == ':' && number > 0 && file_stat(full, NULL, NULL) == 0 && (h->path = malloc(strlen(full) + 1))) {
            strcpy(h->path, full), h->line = number;
            for (say = p + 1; *say == ' '; say++) {}
        }
    }
    snprintf(h->text, sizeof(h->text), "%s", say);
    utf8_trim(h->text);
    hit_count++;
    if (at_end) hit_scroll(hit_count);
}

/* Something came from it (or it is over). */
static void run_look(void) {
    static char line[1000];
    static int n;
    char some[4096];
    pollfd p = {run_fd, POLLIN, 0};
    u64 until = uptime_ms() + 30; /* (a program that says much does not keep the editor from working) */
    while (run_fd >= 0 && uptime_ms() < until && poll(&p, 1, 0) > 0) {
        i64 got = read(run_fd, some, sizeof(some));
        for (i64 i = 0; i < got; i++) {
            if (some[i] == '\n' || n == sizeof(line) - 1) line[n] = 0, run_line(line), n = 0;
            if (some[i] == '\t') some[i] = ' ';
            if ((unsigned char)some[i] >= 32) line[n++] = some[i];
        }
        if (got > 0) continue;
        if (n) line[n] = 0, run_line(line), n = 0;
        close(run_fd);
        run_fd = -1;
        int code = wait(run_pid);
        snprintf(run_state, sizeof(run_state), code ? "it ended with %d" : "it has ended", code);
        if (code)
            for (int i = 0; i < hit_count; i++)
                if (hits[i].line) { hit_go(i); break; } /* (straight to the first error) */
    }
}

static int can_run(void) {
    size_t n = strlen(path);
    return language() == L_RX || (n > 2 && !strcmp(path + n - 2, ".c")) || (n > 3 && !strcmp(path + n - 3, ".sh"));
}

static void run_start(void) {
    char script[1400], quoted[700], ends[1] = "";
    size_t n = 0;
    if (run_fd >= 0) { run_stop(); return; }
    if (!can_run()) { say(path[0] ? "Only C, shell and rx programs can be run" : "Save it first, as name.c, name.sh or name.rx", ends); return; }
    if ((unsaved(doc) || file_stat(path, NULL, NULL) != 0) && !save(path)) return;
    const char *name = path_name(path);
    if (path[0] == '/') snprintf(run_folder, sizeof(run_folder), "%.*s", name - path > 1 ? (int)(name - path) - 1 : 1, path);
    else getcwd(run_folder, sizeof(run_folder));
    /* the folder and the name, each as one word for the shell, whatever is in them */
    const char *words[] = {run_folder, name}, *at[2];
    for (int w = 0; w < 2; w++) {
        at[w] = quoted + n;
        quoted[n++] = '\'';
        for (const char *p = words[w]; *p && n < sizeof(quoted) - 12; p++) {
            if (*p == '\'') memcpy(quoted + n, "'\\''", 4), n += 4;
            else quoted[n++] = *p;
        }
        quoted[n++] = '\'', quoted[n++] = 0;
    }
    if (language() == L_C) {
        snprintf(script, sizeof(script), "cd %s && c-comp %s && f=%s && \"./${f%%.c}.exe\"", at[0], at[1], at[1]);
    } else snprintf(script, sizeof(script), "cd %s && %s %s", at[0], language() == L_RX ? "rx" : "sh", at[1]);
    int out[2], in[2];
    if (pipe(out) != 0) return;
    if (pipe(in) != 0) { close(out[0]), close(out[1]); return; }
    char *args[] = {"sh", "-c", script, NULL};
    job_lead(1); /* (so that it can be stopped with all it started) */
    run_pid = spawn_args(args, in[0], out[1], out[1]);
    job_lead(0);
    close(in[0]), close(in[1]), close(out[1]); /* (it has nothing to read) */
    if (run_pid < 0) { close(out[0]), say("It cannot be started: ", last_error()); return; }
    files_stop();
    hits_forget();
    run_fd = out[0], found_open = 1;
    snprintf(ran, sizeof(ran), "%s", name);
    strcpy(run_state, "running (F5 stops it)");
}

static void draw(void) {
    canvas *c = &win->pixels;
    int W = win->width, H = win->height, top = text_top();
    tool[RUN].label = run_fd >= 0 ? "Stop" : "Run";
    fill_rect(c, 0, 0, W, H, ui_theme(0xFFFFFF));
    gui_pointer(win, text_x() - 6, top, W - text_x() - 8, H - top - BOTTOM, POINT_TEXT);
    /* The toolbar: buttons, then the file's name. */
    ui_toolbar(c, 0, 0, W, TOOLBAR_H);
    int x = 8;
    for (int i = 0; i < TOOLS; i++) {
        int off = (i == UNDO && !undo_count) || (i == REDO && !redo_count);
        if (i == RUN && run_fd < 0 && !can_run()) { tool[i].x = tool[i].w = 0; continue; }
        if (i == UNDO || i == FIND) x += 10;
        tool[i].x = x;
        tool[i].w = ui_text_width(tool[i].label, UI_SIZE, 0) + 24;
        ui_button(c, x, 9, tool[i].w, 26, tool[i].label, (hot == i ? UI_LIT : 0) | (off ? UI_OFF : 0));
        x += tool[i].w + 4;
    }
    ui_text_fit(c, x + 10, 14, W - x - 20, path[0] ? path : "Not saved yet", UI_SIZE, 0, UI_FAINT);
    if (doc_count > 1) draw_tabs();
    if (asking) {
        const char *q = asking == ASK_LINE ? "Go to line"
                      : asking == ASK_FIND ? "Find" : asking == ASK_REPLACE ? "Replace" : asking == ASK_FILES ? files_question : "Replace it with";
        ui_surface(c, 0, BAR_TOP, W, ASK_H, 0, 0xFFF9E3, 0xFDF1C4);
        ui_surface(c, 0, BAR_TOP + ASK_H - 1, W, 1, 0, 0xD9C88C, 0xD9C88C);
        x = 12 + ui_text(c, 12, BAR_TOP + 11, q, UI_SIZE, 0, UI_INK) + 12;
        ui_field(c, x, BAR_TOP + 6, W - x - 12, 26, field, field_len, "Enter goes on, Esc gives up");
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
        ui_box(c, 0, top, left - 6, H - top - BOTTOM, 0, UI_PANEL, UI_PANEL);
        ui_box(c, left - 7, top, 1, H - top - BOTTOM, 0, UI_RULE, UI_RULE);
    }
    /* The other cursors that can be seen. */
    static Caret near[MORE];
    int near_count = 0, seen_to = at;
    for (int r = 0; more_count && r <= rows && seen_to < len; r++) seen_to = line_end(seen_to) + 1;
    for (int i = 0; i < more_count; i++) {
        Caret m = more[i];
        if (m.anchor < 0) m.anchor = m.cursor;
        if ((m.cursor >= at || m.anchor >= at) && (m.cursor <= seen_to || m.anchor <= seen_to)) near[near_count++] = m;
    }
    for (int r = 0; r < rows && at <= len; r++) {
        int end = line_end(at);
        int y = top + PAD + r * ROW;
        if (top_line + r == cur_line && !has_selection() && !more_count) fill_rect(c, left - (left > PAD ? 6 : PAD), y, W, ROW, ui_theme(0xEEF6FD));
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
            for (int i = 0; i < near_count; i++) {
                int a = near[i].cursor, b = near[i].anchor;
                if (at + k >= (a < b ? a : b) && at + k < (a < b ? b : a)) fill_rect(c, x, y, cells * cell_w, ROW, C_SELECT);
            }
            if (at + k == end) break;
            if (text[at + k] != '\t') ui_mono(c, x, y + 1, text + at + k, next - k, cell_w, 0, style && at + k < last ? ui_theme(STYLE_COLORS[style[at + k - first]]) : C_TEXT);
            col += cells;
            k = next;
        }
        if (top_line + r == cur_line && !asking) fill_rect(c, left + (cur_col - left_col) * cell_w, y, 2, ROW, UI_BLUE);
        for (int i = 0; i < near_count; i++)
            if (near[i].cursor >= at && near[i].cursor <= end) {
                int col = text_cells(text + at, near[i].cursor - at) - left_col;
                if (col >= 0 && col <= cols) fill_rect(c, left + col * cell_w, y, 2, ROW, UI_BLUE);
            }
        if (end >= len) break;
        at = end + 1;
    }
    int lines = line_count();
    ui_scrollbar(c, W - SCROLL_W, top, SCROLL_W, H - top - BOTTOM, top_line, rows, lines);
    if (found_open) draw_found();
    /* The status bar. */
    ui_surface(c, 0, H - STATUS_H, W, STATUS_H, 0, 0xF8FBFE, 0xE4EDF6);
    ui_surface(c, 0, H - STATUS_H, W, 1, 0, 0xB4C5D8, 0xB4C5D8);
    char status[80];
    if (more_count) snprintf(status, sizeof(status), "%d cursors (Esc: one)", more_count + 1);
    else snprintf(status, sizeof(status), "Line %d of %d, column %d", cur_line + 1, lines, cur_col + 1);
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
    if (what == ASK_FILES) { /* the folder of this text, or Documents */
        snprintf(files_folder, sizeof(files_folder), "%s", path[0] ? path : home_path("Documents/"));
        char *slash = strrchr(files_folder, '/');
        if (slash) slash[slash == files_folder] = 0;
        snprintf(files_question, sizeof(files_question), "Find in all files of %.50s", files_folder[1] ? base_name(files_folder) : "the computer");
    }
    if (what == ASK_FIND || what == ASK_REPLACE || what == ASK_FILES) {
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
    if (gui_choose_file(win, draw, 0, NULL, to, sizeof(to))) open_file(to);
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

static unsigned discarded; /* the tabs that may be lost, a bit each */

/* Close the tab or the window: after asking for each text that is not saved. */
static void leave_for(int what) {
    then = what;
    if (what == THEN_TAB) {
        if (unsaved(doc) && !(discarded & 1)) {
            asking = ASK_UNSAVED;
            return;
        }
        tab_close();
    } else {
        for (int k = 0; k < doc_count; k++) {
            int i = (doc + k) % doc_count;
            if (!unsaved(i) || (discarded >> i & 1)) continue;
            tab_to(i);
            asking = ASK_UNSAVED;
            return;
        }
        for (int i = 0; i < doc_count; i++) tab_to(i), recover_forget();
        closing = 1;
    }
    then = THEN_NOTHING;
    discarded = 0;
}

static void answer(int button) { /* 0 save, 1 discard, 2 cancel */
    asking = 0;
    int what = then;
    if (button != 2 && (button == 1 || (path[0] ? save(path) : save_as()))) {
        if (button == 1) discarded |= what == THEN_TAB ? 1 : 1u << doc;
        leave_for(what);
        return;
    }
    then = THEN_NOTHING;
    discarded = 0;
    if (what == THEN_CLOSE) gui_stay(win);
}

static void field_key(int key) {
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
        if (what == ASK_FILES) {
            files_start(field);
        } else if (what == ASK_LINE) {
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
    int group = group_now; /* (each of several cursors: all are one) */
    if (!group) group_now = ++group_seq;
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
    group_now = group;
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

static int key_here(int k);

/* Do something at every cursor, from the last to the first (so that those
   still to come stay where they are); one Ctrl+Z takes it back. */
static void every(int (*act)(int), int k) {
    static Caret all[MORE + 1];
    static u64 last;
    static int last_group;
    u64 now = uptime_ms();
    int n = carets_take(all), types = key_types(k) && k != ' ';
    if (types && last_group && now - last < 3000 && undo_count && undo_list[undo_count - 1].group == last_group) group_now = last_group;
    else group_now = ++group_seq;
    last_group = types ? group_now : 0;
    last = now;
    for (int i = 0; i < n; i++) {
        int before = len;
        cursor = all[i].cursor, anchor = all[i].anchor;
        want_col = -1;
        act(k);
        all[i].cursor = cursor, all[i].anchor = anchor;
        for (int j = 0; j < i; j++) {
            all[j].cursor += len - before;
            if (all[j].anchor >= 0) all[j].anchor += len - before;
        }
    }
    group_now = 0;
    carets_put(all, n);
    carets_put(all, carets_take(all)); /* (some may have met) */
}

/* Paste at every cursor: as many lines as there are cursors go one to each. */
static char *pieces;
static int pieces_each, pieces_len;
static int paste_piece(int k) {
    (void)k;
    delete_selection();
    int from = 0;
    if (pieces_each) {
        while (pieces_len > 0 && pieces[pieces_len - 1] != '\n') pieces_len--;
        from = pieces_len;
    }
    insert(pieces + from, (int)strlen(pieces + from));
    if (pieces_each && pieces_len > 0) pieces[--pieces_len] = 0;
    return 1;
}
static void paste_every(void) {
    static Caret all[MORE + 1];
    if (!(pieces = malloc(GUI_CLIPBOARD_MAX + 1))) return;
    int n = gui_clipboard_get(pieces, GUI_CLIPBOARD_MAX + 1), k = 0, lines = 1;
    for (int i = 0; i < n; i++)
        if (pieces[i] != '\r') pieces[k++] = pieces[i];
    if (k && pieces[k - 1] == '\n') k--;
    pieces[pieces_len = k] = 0;
    for (int i = 0; i < k; i++) lines += pieces[i] == '\n';
    pieces_each = lines == carets_take(all);
    every(paste_piece, 0);
    free(pieces);
}

/* Choose the next text like the chosen one as well. 0: there is none. */
static int choose_next(void) {
    char what[128];
    int from, to;
    if (!has_selection()) {
        anchor = cursor;
        while (anchor > 0 && is_word(text[anchor - 1])) anchor--;
        while (cursor < len && is_word(text[cursor])) cursor++;
        if (anchor == cursor) anchor = -1;
        return anchor >= 0;
    }
    selection(&from, &to);
    if (to - from >= (int)sizeof(what)) return 0;
    memcpy(what, text + from, (size_t)(to - from));
    what[to - from] = 0;
    int at = search(to, what);
    if (at < 0) at = search(0, what);
    if (at < 0 || at == from) return 0;
    for (int i = 0; i < more_count; i++)
        if (at == (more[i].anchor >= 0 && more[i].anchor < more[i].cursor ? more[i].anchor : more[i].cursor)) return 0;
    if (!caret_leave()) return 0;
    anchor = at;
    cursor = at + match_len;
    return 1;
}

/* Returns 0 to close the window. */
static int key(int k) {
    message[0] = 0;
    int ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT;
    if ((mods & MOD_CTRL) && !(mods & MOD_ALT) && (k == '+' || k == '=' || k == '-' || k == '0')) {
        int to = k == '0' ? 8 : k == '-' ? cell_w - 1 : cell_w + 1;
        if (to >= 6 && to <= 20) cell_w = to;
        return 1;
    }
    if (asking) {
        field_key(k);
        return !closing;
    }
    if (ctrl && k == '\t') {
        tab_to((doc + (shift ? doc_count - 1 : 1)) % doc_count);
        return 1;
    }
    if (ctrl && shift && k == CTRL('F')) {
        ask(ASK_FILES);
        return 1;
    }
    if (k == KEY_F1 + 4) {
        run_start();
        return 1;
    }
    if (k == KEY_F1 + 3) {
        hit_go(shift ? hit_on - 1 : hit_on + 1);
        return 1;
    }
    if (k == CTRL('D')) {
        if (!shift) {
            if (!choose_next()) say("There is no other like it", NULL);
        } else {
            if (!has_selection()) choose_next();
            while (choose_next()) {}
        }
        return 1;
    }
    if (ctrl && (mods & MOD_ALT) && (k == KEY_UP || k == KEY_DOWN)) {
        int was = cursor;
        if (caret_leave()) {
            anchor = -1;
            move_lines(k == KEY_UP ? -1 : 1);
            if (line_start(was) == line_start(cursor)) more_count--;
        }
        return 1;
    }
    if (k == KEY_ESCAPE && !more_count && found_open) {
        found_open = 0;
        files_stop();
        return 1;
    }
    if (more_count) {
        int moving = k >= KEY_UP && k <= KEY_PAGE_DOWN;
        if (k == CTRL('C')) {
            copy_selection();
            say("Copied", NULL);
            return 1;
        }
        if (k == CTRL('V')) {
            paste_every();
            return 1;
        }
        if (k == CTRL('X')) copy_selection();
        if (k == CTRL('X') || moving || key_types(k) || k == '\b' || k == 127 || k == KEY_DELETE || k == '\r' || k == '\n' || k == '\t') {
            every(key_here, k == CTRL('X') ? 0 : k);
            return 1;
        }
        if (k != CTRL('S')) more_count = 0;
    }
    return key_here(k);
}

static int key_here(int k) { /* at the main cursor */
    char typed[5];
    if (!k) { /* (cut: it is in the clipboard already) */
        delete_selection();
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
    case CTRL('W'):
    case CTRL('T'):
    case CTRL('S'):
    case CTRL('O'):
    case CTRL('N'):
    case CTRL('F'):
    case CTRL('G'):
    case CTRL('R'):
    case CTRL('L'):
    case CTRL('K'):
    case CTRL('P'):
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
    case CTRL('P'):
        print_text(win, draw, path[0] ? strrchr(path, '/') + 1 : "Text", text ? text : "", len, 1);
        break;
    case CTRL('W'):
        leave_for(THEN_TAB);
        return !closing;
    case CTRL('O'):
        ask_open();
        break;
    case CTRL('N'):
        if (!blank()) tab_new();
        break;
    case CTRL('T'):
        tab_new();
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
    int room = win->height - text_top() - BOTTOM, all = line_count(), to = (int)((i64)(y - text_top()) * all / (room > 0 ? room : 1)) - rows_shown() / 2;
    anchor = -1;
    scroll_to(to > all - rows_shown() ? all - rows_shown() : to);
}

static int scrolling; /* the scroll bar is held */

/* Returns 1 if the press went into the text (a selection may follow). */
static int click(int x, int y) {
    int on = under(x, y);
    if (y < TOOLBAR_H) {
        if (on < 0) return 0;
        asking = 0;
        then = THEN_NOTHING;
        message[0] = 0;
        discarded = 0;
        more_count = 0;
        if (on == NEW) blank() || tab_new();
        else if (on == OPEN) ask_open();
        else if (on == FIND) ask(ASK_FIND);
        else if (on == REPLACE) ask(ASK_REPLACE);
        else if (on == UNDO) anchor = -1, undo();
        else if (on == REDO) anchor = -1, redo();
        else if (on == RUN) run_start();
        else if (on == SAVE && path[0]) save(path);
        else save_as();
        return 0;
    }
    if (y < BAR_TOP) { /* a tab, its cross, or the plus */
        int w = tab_w(), i = (x - 4) / w;
        asking = 0;
        if (i >= doc_count) {
            if (x < 4 + doc_count * w + 24) tab_new();
        } else {
            tab_to(i);
            if (x >= 4 + (i + 1) * w - 24) leave_for(THEN_TAB);
        }
        return 0;
    }
    if (found_open && y >= win->height - BOTTOM && y < win->height - STATUS_H) {
        int row = (y - (win->height - BOTTOM) - 28) / HIT_H, top = win->height - BOTTOM;
        if (y < top + 26) {
            if (x >= win->width - 32) found_open = 0, files_stop();
        } else if (x >= win->width - SCROLL_W) hit_scroll((y - top - 27) * hit_count / (FOUND_H - 27) - HITS_SHOWN / 2);
        else if (y >= top + 28 && row < HITS_SHOWN) hit_go(hit_top + row);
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
    if (mods & MOD_CTRL) { /* one more cursor */
        if (caret_leave()) cursor = anchor = at;
        return 1;
    }
    more_count = 0;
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
    static const int KEYS[] = {CTRL('Z'), CTRL('Y'), 0, CTRL('X'), CTRL('C'), CTRL('V'), 0, CTRL('A'), CTRL('D'), CTRL('F'), CTRL('F'), 0, CTRL('P')};
    int at = offset_at(x, y), from, to;
    selection(&from, &to);
    if (!has_selection() || at < from || at > to) { /* (on the selection it stays) */
        cursor = at;
        anchor = -1;
        more_count = 0;
        draw();
    }
    char some[2];
    int chosen = has_selection();
    const gui_menu_item items[] = {
        {"Undo", "Ctrl+Z", 0, !undo_count}, {"Redo", "Ctrl+Y", 0, !redo_count}, {NULL, NULL, 0, 0},
        {"Cut", "Ctrl+X", 0, !chosen}, {"Copy", "Ctrl+C", 0, !chosen}, {"Paste", "Ctrl+V", 0, !gui_clipboard_get(some, 2)}, {NULL, NULL, 0, 0},
        {"Select all", "Ctrl+A", 0, 0}, {"Select the next like it", "Ctrl+D", 0, 0}, {"Find", "Ctrl+F", 0, 0}, {"Find in files", "Ctrl+Shift+F", 0, 0}, {NULL, NULL, 0, 0}, {"Print...", "Ctrl+P", 0, 0},
    };
    int choice = gui_menu(win, x, y, items, (int)(sizeof(items) / sizeof(items[0])));
    mods = MOD_CTRL | (choice == 11 ? MOD_SHIFT : 0);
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
    if (!doc_make(0)) return 1;
    doc_take(0);
    int back = recover_all();
    char named[300] = ""; /* (whole: so that it is known again when somebody else names it) */
    if (argc > 1) {
        if (argv[1][0] != '/') getcwd(named, sizeof(named));
        size_t n = strlen(named);
        snprintf(named + n, sizeof(named) - n, "%s%s", argv[1][0] == '/' || (n && named[n - 1] == '/') ? "" : "/", !strncmp(argv[1], "./", 2) ? argv[1] + 2 : argv[1]);
    }
    if (argc > 1 && !open_file(named) && (blank() || tab_new())) {
        strncpy(path, named, sizeof(path) - 1); /* a new file of that name */
        say("New file: ", argv[1]);
    }
    if (back && argc > 1) say("What was not saved when the editor stopped is here again", NULL);
    draw();
    int selecting = 0;
    for (;;) {
        gui_message m;
        static u64 kept_when;
        while (asking == ASK_UNSAVED) { /* (once more for each text that is not saved) */
            static const char *const A[] = {"Save", "Discard", "Cancel"};
            char what[400];
            asking = 0;
            if (changes != kept) recover_keep();
            draw();
            snprintf(what, sizeof(what), "Save the changes to %s?\nWhat you changed since it was saved last is lost otherwise.", path[0] ? path_name(path) : "this new text");
            int k = gui_sheet(win, draw, what, A, 3, NULL);
            answer(k < 0 ? 2 : k);
            draw();
        }
        if (closing) break;
        int to_keep = changes != kept && unsaved(doc);
        int got = gui_next(&m, waiting_count ? 0 : run_fd >= 0 ? 50 : to_keep ? 1500 : -1);
        if (got < 0) return 0;
        if (to_keep && ((got == 0 && !waiting_count && run_fd < 0) || uptime_ms() - kept_when > 8000)) {
            recover_keep();
            kept_when = uptime_ms();
        }
        if (run_fd >= 0) {
            int had = hit_count;
            run_look();
            if (hit_count != had || run_fd < 0) draw();
        }
        if (got == 0) {
            static u64 drawn;
            if (!waiting_count) continue;
            files_step();
            if (!waiting_count || uptime_ms() - drawn > 150) draw(), drawn = uptime_ms();
            continue;
        }
        if (m.type == MSG_THEME) draw();
        char dropped[sizeof(path)];
        if (m.type == MSG_DROP && !asking && gui_dropped_file(dropped, sizeof(dropped)) == 0) {
            open_file(dropped);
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
            int was_y = pointer_y;
            pointer_x = m.a, pointer_y = m.b;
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
                if (more_count) { /* (some may have met) */
                    static Caret all[MORE + 1];
                    carets_put(all, carets_take(all));
                    draw();
                }
            } else if (under(m.a, m.b) != hot) {
                hot = under(m.a, m.b);
                draw();
            } else if ((doc_count > 1 && (m.b < BAR_TOP || was_y < BAR_TOP)) || (found_open && (m.b >= win->height - BOTTOM || was_y >= win->height - BOTTOM))) {
                draw();
            }
            if ((pressed & MOUSE_RIGHT) && !asking && m.b >= text_top() && m.b < win->height - BOTTOM) {
                right_click(m.a, m.b);
                buttons = 0;
                if (closing) break;
                draw();
            }
        } else if (m.type == MSG_RESIZED) {
            if (gui_resized(win, &m) == 0) draw();
        } else if (m.type == MSG_WHEEL) {
            if (found_open && pointer_y >= win->height - BOTTOM) hit_scroll(hit_top + m.c * 2);
            else scroll_to(top_line + m.c * 3);
            draw();
        }
    }
    run_stop();
    gui_window_close(win);
    return 0;
}
