/* files - the file manager.

   Places down the left side, the folder's contents on the right, as a
   list (sorted by a click on a heading) or as icons, with small pictures
   of pictures. A double click opens: a folder here, anything else in the
   program for its kind.

   Files are chosen with a click, Ctrl+click for one more, Shift+click up
   to there, or by dragging a box around them; dragged onto a folder or a
   place they move there (with Ctrl held, they are copied). The right
   button opens a menu. Deleting puts things in the Trash, from where they
   can go back; Ctrl+Z undoes the last move, rename or deletion.

   Keys: Enter open, Backspace up, Alt+Left/Right back and forward, Delete
   to the Trash, Shift+Delete for good, F2 rename, F5 look again, Ctrl+C,
   X, V copy, cut, paste, Ctrl+A everything, Ctrl+N new folder, Ctrl+F
   search, Ctrl+H hidden files; letters go to the next name starting so.

   Usage: files [folder] */
#include "fileops.h"
#include "gui.h"
#include "image.h"

#define TOP 42
#define SIDE 150
#define HEAD 26
#define STATUS 26
#define ROW 24
#define CELL_W 112
#define CELL_H 104
#define MAX_ENTRIES 4000

#define BG 0xFFFFFF
#define BAR_BG 0x2B3245
#define BUTTON 0x3D4560
#define SIDE_BG 0xEEF0F5
#define TEXT 0x1C2030
#define DIM 0x6A7287
#define LINE 0xD5D9E2
#define SELECT 0xCFE0FF
#define ACCENT 0x3D5A99
#define FOLDER 0xE0A030

typedef struct {
    char name[128]; /* (in a search: the path from the folder searched) */
    i64 size;
    u64 modified;
    int folder, chosen;
} Entry;

static gui_window *win;
static canvas *c;
static int W = 860, H = 540;
static char here[PATH_ROOM] = "/";
static Entry *entries;
static int count, cursor = -1, anchor, scroll; /* scroll: rows */
static int icons, hidden;                      /* icon view; files starting with a dot are shown */
static int sort_by, sort_down;                 /* 0 name, 1 size, 2 kind, 3 modified */
static char status[160];
static int mods, pointer_x, pointer_y;

static char back[32][PATH_ROOM], ahead[32][PATH_ROOM];
static int back_count, ahead_count;

/* The last thing done, as moves that can be made backwards. */
#define UNDO_MAX 200
static char (*undo_from)[PATH_ROOM], (*undo_to)[PATH_ROOM];
static int undo_count;

static const struct { const char *label, *path; unsigned color; } PLACES[] = {
    {"Documents", "/Documents", 0x4C8BD0}, {"Pictures", "/Pictures", 0xB0569E}, {"Music", "/Music", 0xD0507A},
    {"Downloads", "/Downloads", 0x4CA36A}, {"System", "/", 0x5B6B82},           {"Trash", TRASH, 0x8A92A6},
};
#define PLACE_COUNT (int)(sizeof(PLACES) / sizeof(PLACES[0]))

/* ---------------------------------------------------------------- what is where */

static int apart(int a, int b) { return a > b ? a - b : b - a; }

static int in_trash(void) { return !strcmp(here, TRASH); }

static void path_of(const Entry *e, char *out) { snprintf(out, PATH_ROOM, "%s/%s", strcmp(here, "/") ? here : "", e->name); }

static int has_ending(const char *s, const char *tail) {
    size_t n = strlen(s), m = strlen(tail);
    if (n < m) return 0;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s[n - m + i]) != tail[i]) return 0;
    return 1;
}

static int is_picture(const Entry *e) {
    return !e->folder && (has_ending(e->name, ".png") || has_ending(e->name, ".jpg") || has_ending(e->name, ".jpeg") || has_ending(e->name, ".gif"));
}

static const char *kind_of(const Entry *e) {
    static const char *KINDS[][2] = {
        {".exe", "Program"}, {".txt", "Text"}, {".png", "Picture"}, {".jpg", "Picture"}, {".jpeg", "Picture"}, {".gif", "Picture"},
        {".ppm", "Picture"}, {".html", "Web page"}, {".htm", "Web page"}, {".c", "C source"}, {".h", "C source"}, {".rx", "rx script"},
        {".rc", "Shell script"}, {".wav", "Sound"}, {".mp4", "Video"}, {".ttf", "Font"}, {".cfg", "Settings"}, {".pem", "Certificates"},
    };
    if (e->folder) return "Folder";
    for (int i = 0; i < (int)(sizeof(KINDS) / sizeof(KINDS[0])); i++)
        if (has_ending(e->name, KINDS[i][0])) return KINDS[i][1];
    return "File";
}

static unsigned color_of(const Entry *e) {
    const char *k = kind_of(e);
    return e->folder ? FOLDER : k[0] == 'P' && k[1] == 'r' ? 0x30A46C : k[0] == 'P' ? 0xB0569E : k[0] == 'W' ? 0x2E7DD0 : k[0] == 'S' && k[1] == 'o' ? 0xD0507A : 0x8A94AA;
}

static int compare_names(const char *a, const char *b) {
    for (; *a && tolower((unsigned char)*a) == tolower((unsigned char)*b); a++, b++) {}
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int before(const Entry *a, const Entry *b) {
    if (a->folder != b->folder) return a->folder; /* (folders first, whichever way) */
    i64 d = sort_by == 1 ? a->size - b->size : sort_by == 2 ? compare_names(kind_of(a), kind_of(b)) : sort_by == 3 ? (i64)a->modified - (i64)b->modified : 0;
    if (!d) d = compare_names(a->name, b->name);
    return sort_down ? d > 0 : d < 0;
}

static void sort_range(Entry *a, Entry *spare, int n) { /* merge sort */
    if (n < 2) return;
    int half = n / 2, i = 0, j = half, k = 0;
    sort_range(a, spare, half);
    sort_range(a + half, spare, n - half);
    while (i < half && j < n) spare[k++] = before(&a[j], &a[i]) ? a[j++] : a[i++];
    while (i < half) spare[k++] = a[i++];
    memcpy(a, spare, sizeof(Entry) * (size_t)k); /* (what is left of the second half is in place) */
}

static void sort_entries(void) {
    Entry *spare = malloc(sizeof(Entry) * (size_t)(count + 1));
    if (!spare) return;
    sort_range(entries, spare, count);
    free(spare);
}

static char query[60];
static int searching; /* the search box has the keyboard */

static int contains(const char *text, const char *what) {
    for (; *text; text++) {
        int k = 0;
        while (what[k] && tolower((unsigned char)text[k]) == tolower((unsigned char)what[k])) k++;
        if (!what[k]) return 1;
    }
    return !*what;
}

/* Take in a folder's contents; `within` is its path from `here` ("" for
   here itself). A search goes into the folders below too. */
static void gather(const char *within, int depth) {
    char folder[PATH_ROOM], name[128];
    snprintf(folder, sizeof(folder), "%s/%s", strcmp(here, "/") ? here : "", within);
    if (chdir(folder) != 0) return;
    i64 size;
    int first = count;
    for (int i = 0; count < MAX_ENTRIES && (size = file_list(i, name, sizeof(name))) != -1; i++) {
        if (name[0] == '.' && !hidden) continue;
        Entry *e = &entries[count];
        memset(e, 0, sizeof(*e));
        if (snprintf(e->name, sizeof(e->name), "%s%s%s", within, *within ? "/" : "", name) >= (int)sizeof(e->name)) continue;
        e->folder = size == -2;
        e->size = e->folder ? 0 : size;
        count++;
    }
    if (!query[0]) return;
    /* Go into the folders, then drop what does not match. */
    int last = count;
    for (int i = first; i < last && depth > 0; i++) {
        if (entries[i].folder && strcmp(entries[i].name, "proc")) {
            char next[128];
            strcpy(next, entries[i].name);
            gather(next, depth - 1);
        }
    }
    int keep = first;
    for (int i = first; i < count; i++)
        if (i >= last || contains(path_name(entries[i].name), query)) entries[keep++] = entries[i];
    count = keep;
}

static int per_row(void) {
    int n = icons ? (W - SIDE - 16) / CELL_W : 1;
    return n < 1 ? 1 : n;
}
static int list_top(void) { return icons ? TOP + 6 : TOP + HEAD; }
static int rows_shown(void) { return (H - STATUS - list_top()) / (icons ? CELL_H : ROW); }
static int rows_all(void) { return (count + per_row() - 1) / per_row(); }

static void keep_scroll(void) {
    int most = rows_all() - rows_shown();
    if (scroll > most) scroll = most;
    if (scroll < 0) scroll = 0;
}

/* Read the folder again, keeping what was chosen. */
static void load(void) {
    static char (*chosen)[128];
    if (!chosen) chosen = malloc(512 * sizeof(chosen[0]));
    int n = 0;
    char at[128] = "";
    for (int i = 0; i < count; i++)
        if (entries[i].chosen && n < 512) strcpy(chosen[n++], entries[i].name);
    if (cursor >= 0 && cursor < count) strcpy(at, entries[cursor].name);
    count = 0;
    gather("", 6);
    chdir(here);
    for (int i = 0; i < count; i++) {
        char path[PATH_ROOM];
        path_of(&entries[i], path);
        file_stat(path, NULL, &entries[i].modified);
    }
    sort_entries();
    cursor = -1;
    for (int i = 0; i < count; i++) {
        for (int k = 0; k < n; k++)
            if (!strcmp(chosen[k], entries[i].name)) entries[i].chosen = 1;
        if (at[0] && !strcmp(at, entries[i].name)) cursor = i;
    }
    keep_scroll();
}

/* Something that changes when the folder's contents do. */
static u64 fingerprint(void) {
    char name[128];
    u64 h = 14695981039346656037ull;
    i64 size;
    chdir(here);
    for (int i = 0; (size = file_list(i, name, sizeof(name))) != -1; i++) {
        for (const char *p = name; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ull;
        h = (h ^ (u64)size) * 1099511628211ull;
    }
    return h;
}

static int chosen_count(void) {
    int n = 0;
    for (int i = 0; i < count; i++) n += entries[i].chosen;
    return n;
}

static void choose_none(void) {
    for (int i = 0; i < count; i++) entries[i].chosen = 0;
}

static void show_cursor(void) {
    if (cursor < 0) return;
    int row = cursor / per_row();
    if (row < scroll) scroll = row;
    if (row >= scroll + rows_shown()) scroll = row - rows_shown() + 1;
}

static void choose_only(int i) {
    choose_none();
    cursor = anchor = i;
    if (i >= 0) entries[i].chosen = 1;
    show_cursor();
}

static void choose_name(const char *name) {
    for (int i = 0; i < count; i++)
        if (!strcmp(entries[i].name, name)) choose_only(i);
}

static void title(void) {
    char text[40];
    snprintf(text, sizeof(text), "Files: %s", here);
    gui_set_title(win, text);
}

static void visit(const char *where) {
    char path[PATH_ROOM];
    snprintf(path, sizeof(path), "%s", where);
    if (chdir(path) != 0) {
        snprintf(status, sizeof(status), "Cannot open %s", path);
        return;
    }
    getcwd(here, sizeof(here));
    query[0] = 0;
    searching = 0;
    status[0] = 0;
    count = 0;
    scroll = 0;
    load();
    title();
}

static void push(char stack[32][PATH_ROOM], int *n, const char *path) {
    if (*n == 32) memmove(stack[0], stack[1], 31 * PATH_ROOM), --*n;
    strcpy(stack[(*n)++], path);
}

static void go(const char *where) {
    char was[PATH_ROOM];
    strcpy(was, here);
    visit(where);
    if (!strcmp(was, here)) return;
    push(back, &back_count, was);
    ahead_count = 0;
}

static void go_back(void) {
    if (!back_count) return;
    push(ahead, &ahead_count, here);
    visit(back[--back_count]);
}

static void go_ahead(void) {
    if (!ahead_count) return;
    push(back, &back_count, here);
    visit(ahead[--ahead_count]);
}

static void go_up(void) {
    if (!strcmp(here, "/")) return;
    char was[PATH_ROOM], up[PATH_ROOM];
    strcpy(was, path_name(here));
    strcpy(up, here);
    *strrchr(up, '/') = 0;
    go(up[0] ? up : "/");
    choose_name(was);
}

static void go_place(int i) {
    if (file_stat(PLACES[i].path, NULL, NULL) < 0) mkdir(PLACES[i].path);
    go(PLACES[i].path);
}

/* ---------------------------------------------------------------- doing things */

static void undo_note(const char *from, const char *to) {
    if (undo_count >= UNDO_MAX) return;
    strcpy(undo_from[undo_count], from);
    strcpy(undo_to[undo_count++], to);
}

static void undo(void) {
    if (!undo_count) {
        strcpy(status, "Nothing to undo");
        return;
    }
    int done = 0, all = undo_count;
    while (undo_count) {
        undo_count--;
        const char *from = undo_from[undo_count], *to = undo_to[undo_count];
        if (!strncmp(to, TRASH "/", strlen(TRASH) + 1)) done += trash_restore(to, NULL) == 0;
        else done += file_rename(to, from) == 0;
    }
    load();
    if (done == all) snprintf(status, sizeof(status), "Undone");
    else snprintf(status, sizeof(status), "Undone in part: %d of %d (%s)", done, all, last_error());
}

/* Say how it went: "Moved 3 items", or what stopped the rest. */
static void report(const char *did, int done, int all) {
    if (done == all) snprintf(status, sizeof(status), "%s %d item%s", did, done, done == 1 ? "" : "s");
    else snprintf(status, sizeof(status), "%s %d of %d: %s", did, done, all, last_error());
}

/* Copy or move files (paths on lines of `list`) into a folder. */
static void bring(char *list, const char *folder, int copy) {
    int done = 0, all = 0;
    if (!copy) undo_count = 0;
    for (char *line = list; line && *line;) {
        char *end = strchr(line, '\n'), to[PATH_ROOM];
        if (end) *end = 0;
        all++;
        snprintf(to, sizeof(to), "%s/%s", strcmp(folder, "/") ? folder : "", path_name(line));
        if (!copy && !strcmp(to, line)) {
            done++; /* (it is there already) */
        } else if (!copy && !strcmp(folder, TRASH)) {
            if (trash_put(line, to) == 0) {
                undo_note(line, to);
                done++;
            }
        } else {
            path_make_free(to);
            if (copy) {
                done += tree_copy(line, to) == 0;
            } else if (file_rename(line, to) == 0) {
                undo_note(line, to);
                done++;
            }
        }
        line = end ? end + 1 : NULL;
    }
    load();
    report(copy ? "Copied" : "Moved", done, all);
}

/* The chosen files' paths, one to a line (malloc'd). */
static char *chosen_paths(const char *first) {
    char *text = malloc((size_t)(chosen_count() + 1) * PATH_ROOM + 32);
    if (!text) return NULL;
    size_t n = (size_t)snprintf(text, 32, "%s", first);
    for (int i = 0; i < count; i++) {
        if (!entries[i].chosen) continue;
        path_of(&entries[i], text + n);
        n += strlen(text + n);
        text[n++] = '\n';
    }
    text[n] = 0;
    return text;
}

/* The clipboard holds text: a first line that says what follows is files.
   (So they can be pasted in another window too.) */
#define CLIP_COPY "rdx-files copy\n"
#define CLIP_CUT "rdx-files cut\n"

static void clip(int cut) {
    if (!chosen_count()) return;
    char *text = chosen_paths(cut ? CLIP_CUT : CLIP_COPY);
    if (text && gui_clipboard_set(text, (int)strlen(text)) == 0)
        snprintf(status, sizeof(status), "%s %d item%s: paste with Ctrl+V", cut ? "Cut" : "Copied", chosen_count(), chosen_count() == 1 ? "" : "s");
    free(text);
}

static int clip_has_files(void) {
    char start[24];
    gui_clipboard_get(start, sizeof(start));
    return !strncmp(start, "rdx-files ", 10);
}

static void paste(void) {
    char *text = malloc(GUI_CLIPBOARD_MAX);
    if (!text) return;
    gui_clipboard_get(text, GUI_CLIPBOARD_MAX);
    int cut = !strncmp(text, CLIP_CUT, strlen(CLIP_CUT));
    if (cut || !strncmp(text, CLIP_COPY, strlen(CLIP_COPY))) {
        bring(text + strlen(cut ? CLIP_CUT : CLIP_COPY), here, !cut);
        if (cut) gui_clipboard_set("", 0);
    } else {
        strcpy(status, "There are no files on the clipboard");
    }
    free(text);
}

static void to_trash(void) {
    char *list = chosen_paths("");
    int n = chosen_count();
    if (!list || !n) {
        free(list);
        return;
    }
    int first = 0;
    while (!entries[first].chosen) first++;
    bring(list, TRASH, 0);
    free(list);
    choose_none();
    if (first < count) cursor = first;
    if (undo_count == n) snprintf(status, sizeof(status), "%d item%s in the Trash (Ctrl+Z brings %s back)", n, n == 1 ? "" : "s", n == 1 ? "it" : "them");
}

static void restore(void) {
    int done = 0, all = chosen_count();
    for (int i = 0; i < count; i++) {
        char path[PATH_ROOM];
        path_of(&entries[i], path);
        if (entries[i].chosen) done += trash_restore(path, NULL) == 0;
    }
    load();
    report("Put back", done, all);
}

static void delete_for_good(void) {
    int done = 0, all = chosen_count();
    for (int i = 0; i < count; i++) {
        char path[PATH_ROOM];
        path_of(&entries[i], path);
        if (entries[i].chosen) done += tree_delete(path) == 0;
    }
    load();
    report("Deleted", done, all);
}

static void open_path(const char *path) {
    int kind = file_stat(path, NULL, NULL);
    if (kind == 1) {
        go(path);
        return;
    }
    snprintf(status, sizeof(status), gui_open(path) < 0 ? "Could not open %s" : "Opened %s", path_name(path));
}

static void open_chosen(void) {
    static char paths[16][PATH_ROOM];
    int n = 0;
    for (int i = 0; i < count && n < 16; i++)
        if (entries[i].chosen) path_of(&entries[i], paths[n++]);
    for (int i = 0; i < n; i++)
        if (n == 1 || file_stat(paths[i], NULL, NULL) == 0) open_path(paths[i]);
}

/* ---------------------------------------------------------------- small windows on top */

enum { NO_BOX, BOX_RENAME, BOX_NEW_FOLDER, BOX_NEW_FILE, BOX_DELETE, BOX_EMPTY, BOX_ABOUT };
static int box;
static char box_text[100], box_lines[6][72];
static int box_cursor, box_line_count;

#define BOX_W 420
#define BOX_H (box == BOX_ABOUT ? 70 + box_line_count * 20 + 40 : 140)

static void open_box(int which) {
    box = which;
    box_text[0] = 0;
    if (which == BOX_RENAME) {
        if (cursor < 0 || !entries[cursor].chosen) {
            box = NO_BOX;
            return;
        }
        snprintf(box_text, sizeof(box_text), "%s", path_name(entries[cursor].name));
    } else if (which == BOX_NEW_FOLDER || which == BOX_NEW_FILE) {
        char path[PATH_ROOM];
        snprintf(path, sizeof(path), "%s/%s", strcmp(here, "/") ? here : "", which == BOX_NEW_FOLDER ? "New folder" : "New file.txt");
        path_make_free(path);
        snprintf(box_text, sizeof(box_text), "%s", path_name(path));
    }
    box_cursor = (int)strlen(box_text);
    char *dot = strrchr(box_text, '.');
    if (dot && dot != box_text) box_cursor = (int)(dot - box_text); /* (before the ending) */
}

static void size_text(char *out, size_t max, i64 size) {
    if (size < 1024) snprintf(out, max, "%d B", (int)size);
    else if (size < 10 * 1024) snprintf(out, max, "%d.%d KB", (int)(size / 1024), (int)(size % 1024 * 10 / 1024));
    else if (size < 1024 * 1024) snprintf(out, max, "%d KB", (int)(size / 1024));
    else snprintf(out, max, "%d.%d MB", (int)(size >> 20), (int)((size & 0xFFFFF) * 10 >> 20));
}

static void about(void) {
    char path[PATH_ROOM], size[24], when[20];
    i64 bytes = 0;
    int files = 0, n = chosen_count(), one = -1;
    for (int i = 0; i < count; i++) {
        if (!entries[i].chosen) continue;
        int inside = 0;
        path_of(&entries[i], path);
        bytes += tree_size(path, &inside);
        files += inside;
        one = i;
    }
    if (!n) {
        strcpy(path, here);
        bytes = tree_size(here, &files);
    }
    box_line_count = 0;
    size_text(size, sizeof(size), bytes);
    if (n > 1) {
        snprintf(box_lines[box_line_count++], 72, "%d items, %d files in all", n, files);
    } else {
        snprintf(box_lines[box_line_count++], 72, "%s", path);
        snprintf(box_lines[box_line_count++], 72, "Kind:     %s", n ? kind_of(&entries[one]) : "Folder");
        if (!n || entries[one].folder) snprintf(box_lines[box_line_count++], 72, "Contains: %d files", files);
        u64 modified = 0;
        if (file_stat(path, NULL, &modified) >= 0 && modified) {
            format_time(modified + (u64)(time_zone_minutes() * 60), when);
            snprintf(box_lines[box_line_count++], 72, "Modified: %s", when);
        }
    }
    snprintf(box_lines[box_line_count++], 72, "Size:     %s (%d bytes)", size, (int)bytes);
    box = BOX_ABOUT;
}

static void finish_box(void) {
    int which = box;
    box = NO_BOX;
    if (which == BOX_DELETE) {
        delete_for_good();
    } else if (which == BOX_EMPTY) {
        trash_empty();
        load();
        strcpy(status, "The Trash is empty");
    }
    if (which != BOX_RENAME && which != BOX_NEW_FOLDER && which != BOX_NEW_FILE) return;
    if (!box_text[0] || strchr(box_text, '/')) {
        strcpy(status, "A name cannot be empty or have a / in it");
        return;
    }
    char path[PATH_ROOM], old[PATH_ROOM];
    if (which == BOX_RENAME) {
        path_of(&entries[cursor], old);
        strcpy(path, old);
        snprintf(path + (path_name(path) - path), PATH_ROOM - (size_t)(path_name(path) - path), "%s", box_text);
        if (!strcmp(path, old)) return;
        if (file_rename(old, path) != 0) {
            snprintf(status, sizeof(status), "Could not rename it: %s", last_error());
            return;
        }
        undo_count = 0;
        undo_note(old, path);
    } else {
        snprintf(path, sizeof(path), "%s/%s", strcmp(here, "/") ? here : "", box_text);
        if (file_stat(path, NULL, NULL) >= 0) {
            snprintf(status, sizeof(status), "%s is there already", box_text);
            return;
        }
        if ((which == BOX_NEW_FOLDER ? mkdir(path) : (int)file_write(path, "", 0)) != 0) {
            snprintf(status, sizeof(status), "Could not make it: %s", last_error());
            return;
        }
    }
    status[0] = 0;
    load();
    choose_name(box_text);
}

/* ---- the right-click menu ---- */

enum { DO_NOTHING, DO_OPEN, DO_EDIT, DO_CUT, DO_COPY, DO_PASTE, DO_RENAME, DO_DESKTOP, DO_TRASH, DO_RESTORE, DO_DELETE, DO_EMPTY,
       DO_NEW_FOLDER, DO_NEW_FILE, DO_ALL, DO_TERMINAL, DO_HIDDEN, DO_ABOUT };

static int menu_open, menu_x, menu_y, menu_count, menu_hover = -1;
static struct { const char *label; int what; } menu[14];
#define MENU_W 210
#define MENU_ROW 25

static void item(const char *label, int what) {
    menu[menu_count].label = label;
    menu[menu_count++].what = what;
}

static void open_menu(int x, int y) {
    int n = chosen_count();
    menu_count = 0;
    if (in_trash()) {
        if (n) {
            item("Put back", DO_RESTORE);
            item("Delete for good...", DO_DELETE);
        }
        if (count) item("Empty the Trash...", DO_EMPTY);
    } else if (n) {
        item("Open", DO_OPEN);
        if (n == 1 && !entries[cursor < 0 ? 0 : cursor].folder) item("Open in the text editor", DO_EDIT);
        item("Cut", DO_CUT);
        item("Copy", DO_COPY);
        if (n == 1) {
            item("Rename...", DO_RENAME);
            item("Put on the desktop", DO_DESKTOP);
        }
        item("Move to the Trash", DO_TRASH);
    } else {
        item("New folder...", DO_NEW_FOLDER);
        item("New text file...", DO_NEW_FILE);
        if (clip_has_files()) item("Paste", DO_PASTE);
        item("Select everything", DO_ALL);
        item("Open a terminal here", DO_TERMINAL);
        item(hidden ? "Hide hidden files" : "Show hidden files", DO_HIDDEN);
    }
    item("About this", DO_ABOUT);
    int h = menu_count * MENU_ROW + 8;
    menu_x = x + MENU_W > W ? W - MENU_W : x;
    menu_y = y + h > H ? (y > h ? y - h : 0) : y;
    menu_hover = -1;
    menu_open = 1;
}

static int menu_at(int x, int y) {
    if (x < menu_x || x >= menu_x + MENU_W || y < menu_y + 4 || y >= menu_y + 4 + menu_count * MENU_ROW) return -1;
    return (y - menu_y - 4) / MENU_ROW;
}

static void act(int what) {
    char path[PATH_ROOM];
    switch (what) {
    case DO_OPEN: open_chosen(); break;
    case DO_EDIT:
        path_of(&entries[cursor], path);
        char line[PATH_ROOM + 20];
        snprintf(line, sizeof(line), "notepad \"%s\"", path);
        gui_launch(line);
        break;
    case DO_CUT: clip(1); break;
    case DO_COPY: clip(0); break;
    case DO_PASTE: paste(); break;
    case DO_RENAME: open_box(BOX_RENAME); break;
    case DO_DESKTOP:
        path_of(&entries[cursor], path);
        int got = gui_desktop_add(path);
        snprintf(status, sizeof(status), got < 0 ? "Could not put %s on the desktop" : got ? "%s is on the desktop already" : "%s is on the desktop now", path_name(path));
        break;
    case DO_TRASH: to_trash(); break;
    case DO_RESTORE: restore(); break;
    case DO_DELETE: if (chosen_count()) open_box(BOX_DELETE); break;
    case DO_EMPTY: open_box(BOX_EMPTY); break;
    case DO_NEW_FOLDER: open_box(BOX_NEW_FOLDER); break;
    case DO_NEW_FILE: open_box(BOX_NEW_FILE); break;
    case DO_ALL:
        for (int i = 0; i < count; i++) entries[i].chosen = 1;
        break;
    case DO_TERMINAL:
        chdir(here);
        gui_launch("terminal");
        break;
    case DO_HIDDEN:
        hidden = !hidden;
        load();
        break;
    case DO_ABOUT: about(); break;
    }
}

/* ---------------------------------------------------------------- small pictures */

/* Pictures shown in icon view, made smaller once and kept. They are made
   one at a time between other things, so the window never waits. */
#define SMALL_MAX 60
#define SMALL_W 88
#define SMALL_H 60
static struct { char path[PATH_ROOM]; u64 modified; int w, h; unsigned *pixels; } small[SMALL_MAX];
static int small_count, small_next;

static int small_find(const char *path, u64 modified) {
    for (int i = 0; i < small_count; i++)
        if (small[i].modified == modified && !strcmp(small[i].path, path)) return i;
    return -1;
}

static void small_make(const char *path, u64 modified) {
    int k = small_count < SMALL_MAX ? small_count++ : small_next++ % SMALL_MAX;
    free(small[k].pixels);
    memset(&small[k], 0, sizeof(small[k]));
    strcpy(small[k].path, path);
    small[k].modified = modified;
    i64 bytes = 0;
    if (file_stat(path, &bytes, NULL) != 0 || bytes > 6 * 1024 * 1024) return;
    size_t len;
    char *data = read_all(path, &len), error[96];
    image img;
    if (data && image_decode((unsigned char *)data, len, &img, error) == 0) {
        int w = SMALL_W, h = img.height * SMALL_W / (img.width ? img.width : 1);
        if (h > SMALL_H) {
            h = SMALL_H;
            w = img.width * SMALL_H / img.height;
        }
        if (w > img.width) w = img.width, h = img.height;
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        canvas out = canvas_new(w, h);
        if (out.pixels) {
            /* Each point the average of the ones it stands for. */
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    int x0 = x * img.width / w, x1 = (x + 1) * img.width / w, y0 = y * img.height / h, y1 = (y + 1) * img.height / h, n = 0;
                    unsigned r = 0, g = 0, b = 0;
                    int sx = (x1 - x0) / 6 + 1, sy = (y1 - y0) / 6 + 1;
                    for (int j = y0; j < y1 || j == y0; j += sy)
                        for (int i = x0; i < x1 || i == x0; i += sx, n++) {
                            unsigned p = img.pixels[(size_t)j * (size_t)img.width + (size_t)i], a = p >> 24;
                            r += ((p >> 16 & 255) * a + 255 * (255 - a)) / 255;
                            g += ((p >> 8 & 255) * a + 255 * (255 - a)) / 255;
                            b += ((p & 255) * a + 255 * (255 - a)) / 255;
                        }
                    out.pixels[y * w + x] = (r / (unsigned)n) << 16 | (g / (unsigned)n) << 8 | b / (unsigned)n;
                }
            small[k].pixels = out.pixels;
            small[k].w = w;
            small[k].h = h;
        }
        image_free(&img);
    }
    free(data);
}

/* Make one that is on the screen and still missing. 1 if there was one. */
static int small_work(void) {
    if (!icons) return 0;
    int first = scroll * per_row(), last = first + (rows_shown() + 1) * per_row();
    for (int i = first; i < last && i < count; i++) {
        char path[PATH_ROOM];
        if (!is_picture(&entries[i])) continue;
        path_of(&entries[i], path);
        if (small_find(path, entries[i].modified) >= 0) continue;
        small_make(path, entries[i].modified);
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- drawing */

static int band, band_x, band_y;           /* a box being dragged around files */
static int press_item = -1, press_x, press_y, carrying; /* files being dragged */

/* Where entry i is; 0 if it is not on the screen. */
static int item_rect(int i, int *x, int *y, int *w, int *h) {
    int row = i / per_row() - scroll;
    *w = icons ? CELL_W : W - SIDE - 10;
    *h = icons ? CELL_H : ROW;
    *x = SIDE + (icons ? 6 + i % per_row() * CELL_W : 0);
    *y = list_top() + row * *h;
    return row >= 0 && *y + (icons ? 0 : *h) <= H - STATUS;
}

static int item_at(int px, int py) {
    if (px < SIDE || py < list_top() || py >= H - STATUS) return -1;
    for (int i = scroll * per_row(); i < count; i++) {
        int x, y, w, h;
        if (!item_rect(i, &x, &y, &w, &h)) break;
        if (px >= x && px < x + w && py >= y && py < y + h) return i;
    }
    return -1;
}

static int place_at(int px, int py) {
    int i = (py - TOP - 34) / 30;
    return px < SIDE && py >= TOP + 34 && i < PLACE_COUNT ? i : -1;
}

/* Where dragged files would go: a folder's entry, or a place. */
static int drop_target(char *out) {
    int i = item_at(pointer_x, pointer_y), p = place_at(pointer_x, pointer_y);
    if (p >= 0) {
        strcpy(out, PLACES[p].path);
        return 1;
    }
    if (i >= 0 && entries[i].folder && !entries[i].chosen) {
        path_of(&entries[i], out);
        return 1;
    }
    return 0;
}

static void text_in(int x, int y, const char *text, int room, unsigned color) { /* the middle left out if it is too long */
    char line[160];
    int n = room / CHAR_WIDTH;
    if (n > 158) n = 158;
    if (n < 3) return;
    snprintf(line, (size_t)n + 1, "%s", text);
    int len = (int)strlen(text), end = (n - 2) / 2;
    if (len > n) snprintf(line + n - end - 2, sizeof(line) - (size_t)(n - end - 2), "..%s", text + len - end);
    draw_text(c, x, y, line, color);
}

static void draw_kind(const Entry *e, int x, int y, int size) {
    unsigned color = color_of(e);
    if (e->folder) {
        fill_rect(c, x, y + size / 8, size / 2, size / 6 + 1, 0xC98C22);
        fill_rect(c, x, y + size / 4, size, size - size / 4 - size / 10, color);
        return;
    }
    int w = size * 3 / 4, fold = size / 4;
    x += (size - w) / 2;
    fill_rect(c, x, y, w - fold, fold, color);
    fill_rect(c, x, y + fold, w, size - fold, color);
    for (int i = 0; i < fold; i++) fill_rect(c, x + w - fold, y + i, i, 1, 0xC9CFDC);
    for (int i = 0; i < 3 && size > 20; i++) fill_rect(c, x + w / 5, y + fold + size / 8 + i * size / 6, w * 3 / 5, size / 20 + 1, 0xFFFFFF);
}

static void button(int x, int w, const char *label, int on) {
    fill_rect(c, x, 8, w, TOP - 16, on ? BUTTON : 0x323A4E);
    draw_text(c, x + (w - (int)strlen(label) * CHAR_WIDTH) / 2, 13, label, on ? 0xFFFFFF : 0x7A8296);
}

#define SEARCH_W 190
#define VIEW_W 56
static int search_x(void) { return W - SEARCH_W - 10; }
static int view_x(void) { return search_x() - VIEW_W - 8; }
static int col_size(void) { return W - 420; }

/* The parts of the path in the top bar: where part k is; 0 past the last. */
static int crumb(int k, int *x, int *w, char *path) {
    *x = 124;
    strcpy(path, "/");
    *w = CHAR_WIDTH * 6 + 8;
    if (k == 0) return 1;
    const char *p = here + 1;
    for (int i = 1; *p; i++) {
        const char *end = strchr(p, '/');
        int n = end ? (int)(end - p) : (int)strlen(p);
        *x += *w + 14;
        *w = n * CHAR_WIDTH + 8;
        if (i == k) {
            memcpy(path, here, (size_t)(p - here + n));
            path[p - here + n] = 0;
            return *x + *w < view_x();
        }
        if (!end) break;
        p = end + 1;
    }
    return 0;
}

static void draw_box(void) {
    int x = (W - BOX_W) / 2, y = (H - BOX_H) / 2;
    fill_rect(c, x + 4, y + 4, BOX_W, BOX_H, 0x9AA1B2);
    fill_rect(c, x, y, BOX_W, BOX_H, 0xF7F8FB);
    draw_rect(c, x, y, BOX_W, BOX_H, ACCENT);
    static const char *TITLES[] = {"", "Rename", "New folder", "New text file", "Delete for good?", "Empty the Trash?", "About"};
    draw_text(c, x + 18, y + 14, TITLES[box], ACCENT);
    const char *yes = box == BOX_RENAME ? "Rename" : box == BOX_DELETE || box == BOX_EMPTY ? "Delete" : box == BOX_ABOUT ? "OK" : "Make";
    if (box == BOX_ABOUT) {
        for (int i = 0; i < box_line_count; i++) text_in(x + 18, y + 44 + i * 20, box_lines[i], BOX_W - 36, TEXT);
    } else if (box == BOX_DELETE || box == BOX_EMPTY) {
        char line[80];
        int n = box == BOX_EMPTY ? count : chosen_count();
        snprintf(line, sizeof(line), "%d item%s will be gone. This cannot be undone.", n, n == 1 ? "" : "s");
        draw_text(c, x + 18, y + 50, line, TEXT);
    } else {
        fill_rect(c, x + 18, y + 44, BOX_W - 36, 28, 0xFFFFFF);
        draw_rect(c, x + 18, y + 44, BOX_W - 36, 28, 0x9AA3B8);
        int from = box_cursor > 44 ? box_cursor - 44 : 0;
        text_in(x + 24, y + 50, box_text + from, BOX_W - 48, TEXT);
        fill_rect(c, x + 24 + (box_cursor - from) * CHAR_WIDTH, y + 49, 2, 18, ACCENT);
    }
    int by = y + BOX_H - 40;
    fill_rect(c, x + BOX_W - 108, by, 90, 28, box == BOX_DELETE || box == BOX_EMPTY ? 0xC0392B : ACCENT);
    draw_text(c, x + BOX_W - 63 - (int)strlen(yes) * 4, by + 6, yes, 0xFFFFFF);
    if (box != BOX_ABOUT) {
        fill_rect(c, x + BOX_W - 208, by, 90, 28, 0xDDE1EA);
        draw_text(c, x + BOX_W - 163 - 24, by + 6, "Cancel", TEXT);
    }
}

static void draw(void) {
    char text[160], path[PATH_ROOM];
    c = &win->pixels;
    fill_rect(c, 0, 0, W, H, BG);

    /* The entries. */
    char onto[PATH_ROOM] = "";
    if (carrying) drop_target(onto);
    if (!icons) {
        fill_rect(c, SIDE, TOP, W - SIDE, HEAD, 0xF4F5F9);
        fill_rect(c, SIDE, TOP + HEAD - 1, W - SIDE, 1, LINE);
        const char *names[] = {"Name", "Size", "Kind", "Modified"};
        int at[] = {SIDE + 34, col_size(), col_size() + 84, col_size() + 204};
        for (int i = 0; i < 4; i++) {
            snprintf(text, sizeof(text), "%s%s", names[i], sort_by == i ? (sort_down ? " v" : " ^") : "");
            draw_text(c, at[i], TOP + 5, text, sort_by == i ? ACCENT : DIM);
        }
    }
    for (int i = scroll * per_row(); i < count; i++) {
        const Entry *e = &entries[i];
        int x, y, w, h;
        if (!item_rect(i, &x, &y, &w, &h)) break;
        path_of(e, path);
        int target = onto[0] && !strcmp(onto, path);
        if (e->chosen || target) fill_rect(c, x, y, w, h - (icons ? 4 : 0), target ? 0xF6D9A0 : SELECT);
        if (i == cursor && !e->chosen) draw_rect(c, x, y, w, h - (icons ? 4 : 0), 0xB9C7E6);
        if (icons) {
            int k = is_picture(e) ? small_find(path, e->modified) : -1;
            if (k >= 0 && small[k].pixels) {
                canvas s = {small[k].pixels, small[k].w, small[k].h, small[k].w};
                int sx = x + (w - s.width) / 2, sy = y + 8 + (SMALL_H - s.height) / 2;
                blit(c, sx, sy, &s, 0, 0, s.width, s.height);
                draw_rect(c, sx - 1, sy - 1, s.width + 2, s.height + 2, 0xB4BCCB);
            } else {
                draw_kind(e, x + (w - 48) / 2, y + 14, 48);
            }
            const char *name = path_name(e->name);
            int n = (int)strlen(name) * CHAR_WIDTH;
            text_in(n < w - 8 ? x + (w - n) / 2 : x + 4, y + 76, name, w - 8, TEXT);
            continue;
        }
        draw_kind(e, x + 10, y + 4, 16);
        text_in(x + 34, y + 4, e->name, col_size() - x - 44, TEXT);
        if (!e->folder) {
            size_text(text, sizeof(text), e->size);
            draw_text(c, col_size(), y + 4, text, DIM);
        }
        draw_text(c, col_size() + 84, y + 4, kind_of(e), DIM);
        if (e->modified) {
            format_time(e->modified + (u64)(time_zone_minutes() * 60), text);
            text[16] = 0; /* (no seconds) */
            draw_text(c, col_size() + 204, y + 4, text, DIM);
        }
    }
    if (!count) draw_text(c, SIDE + 24, list_top() + 16, query[0] ? "Nothing found" : in_trash() ? "The Trash is empty" : "This folder is empty", DIM);
    if (rows_all() > rows_shown() && rows_shown() > 0) { /* how far down */
        int room = H - STATUS - list_top(), size = room * rows_shown() / rows_all();
        if (size < 24) size = 24;
        fill_rect(c, W - 8, list_top(), 8, room, 0xEEF0F5);
        fill_rect(c, W - 7, list_top() + (room - size) * scroll / (rows_all() - rows_shown()), 6, size, 0xA9B2C6);
    }
    if (band) {
        int x = band_x < pointer_x ? band_x : pointer_x, y = band_y < pointer_y ? band_y : pointer_y;
        draw_rect(c, x, y, apart(pointer_x, band_x) + 1, apart(pointer_y, band_y) + 1, ACCENT);
    }

    /* The places. */
    fill_rect(c, 0, TOP, SIDE, H - TOP, SIDE_BG);
    fill_rect(c, SIDE - 1, TOP, 1, H - TOP, LINE);
    draw_text(c, 14, TOP + 12, "Places", DIM);
    for (int i = 0; i < PLACE_COUNT; i++) {
        int y = TOP + 34 + i * 30, target = onto[0] && !strcmp(onto, PLACES[i].path);
        if (target || !strcmp(here, PLACES[i].path)) fill_rect(c, 0, y, SIDE - 1, 30, target ? 0xF6D9A0 : 0xD5DEF2);
        fill_rect(c, 14, y + 9, 12, 12, PLACES[i].color);
        draw_text(c, 36, y + 7, PLACES[i].label, TEXT);
    }

    /* The top bar. */
    fill_rect(c, 0, 0, W, TOP, BAR_BG);
    button(8, 30, "<", back_count > 0);
    button(42, 30, ">", ahead_count > 0);
    button(76, 36, "Up", strcmp(here, "/") != 0);
    int x, w;
    for (int k = 0; crumb(k, &x, &w, path); k++) {
        if (k) draw_text(c, x - 11, 13, ">", 0x7A8296);
        draw_text(c, x + 4, 13, k ? path_name(path) : "System", !strcmp(path, here) ? 0xFFFFFF : 0xB4BED4);
    }
    button(view_x(), VIEW_W, icons ? "List" : "Icons", 1);
    fill_rect(c, search_x(), 8, SEARCH_W, TOP - 16, searching ? 0xFFFFFF : 0x3A4257);
    if (query[0] || searching) {
        draw_text(c, search_x() + 8, 13, query, searching ? TEXT : 0xFFFFFF);
        if (searching) fill_rect(c, search_x() + 8 + (int)strlen(query) * CHAR_WIDTH, 12, 2, 18, ACCENT);
    } else {
        draw_text(c, search_x() + 8, 13, "Search", 0x9AA5BD);
    }

    /* The bottom line. */
    fill_rect(c, 0, H - STATUS, W, STATUS, 0xE3E6EE);
    int chosen = chosen_count();
    if (status[0]) {
        snprintf(text, sizeof(text), "%s", status);
    } else if (chosen) {
        i64 bytes = 0;
        char size[24];
        for (int i = 0; i < count; i++)
            if (entries[i].chosen) bytes += entries[i].size;
        size_text(size, sizeof(size), bytes);
        snprintf(text, sizeof(text), "%d of %d chosen, %s", chosen, count, size);
    } else {
        snprintf(text, sizeof(text), "%d item%s", count, count == 1 ? "" : "s");
    }
    text_in(12, H - STATUS + 5, text, W - 210, TEXT);
    sys_info sys;
    if (sysinfo(&sys) == 0 && sys.disk_capacity) {
        char size[24];
        size_text(size, sizeof(size), (i64)(sys.disk_capacity - sys.disk_used));
        snprintf(text, sizeof(text), "%s free", size);
        draw_text(c, W - 12 - (int)strlen(text) * CHAR_WIDTH, H - STATUS + 5, text, DIM);
    }

    if (carrying) { /* what is being dragged, at the pointer */
        snprintf(text, sizeof(text), "%s %d", mods & MOD_CTRL ? "Copy" : "Move", chosen);
        int tw = (int)strlen(text) * CHAR_WIDTH + 12;
        fill_rect(c, pointer_x + 12, pointer_y + 12, tw, 22, ACCENT);
        draw_text(c, pointer_x + 18, pointer_y + 15, text, 0xFFFFFF);
    }
    if (menu_open) {
        int h = menu_count * MENU_ROW + 8;
        fill_rect(c, menu_x + 3, menu_y + 3, MENU_W, h, 0x9AA1B2);
        fill_rect(c, menu_x, menu_y, MENU_W, h, 0xFBFCFE);
        draw_rect(c, menu_x, menu_y, MENU_W, h, 0x9AA3B8);
        for (int i = 0; i < menu_count; i++) {
            int y = menu_y + 4 + i * MENU_ROW;
            if (i == menu_hover) fill_rect(c, menu_x + 3, y, MENU_W - 6, MENU_ROW, SELECT);
            draw_text(c, menu_x + 14, y + 5, menu[i].label, menu[i].what == DO_DELETE || menu[i].what == DO_EMPTY ? 0xC0392B : TEXT);
        }
    }
    if (box) draw_box();
    gui_update(win, 0, 0, W, H);
}

/* ---------------------------------------------------------------- input */

static void edit_text(char *text, int *at, int max, int key) {
    int n = (int)strlen(text);
    if (key == '\b' && *at > 0) memmove(text + *at - 1, text + *at, (size_t)(n - *at + 1)), --*at;
    else if (key == KEY_DELETE && *at < n) memmove(text + *at, text + *at + 1, (size_t)(n - *at));
    else if (key == KEY_LEFT && *at > 0) --*at;
    else if (key == KEY_RIGHT && *at < n) ++*at;
    else if (key == KEY_HOME) *at = 0;
    else if (key == KEY_END) *at = n;
    else if (key == 21) text[0] = 0, *at = 0; /* Ctrl+U */
    else if (key >= 32 && key < 127 && n < max - 1) {
        memmove(text + *at + 1, text + *at, (size_t)(n - *at + 1));
        text[(*at)++] = (char)key;
    }
}

static void move_cursor(int to) {
    if (!count) return;
    if (to < 0) to = 0;
    if (to >= count) to = count - 1;
    if (mods & MOD_SHIFT) {
        int from = anchor;
        if (from < 0 || from >= count) from = to;
        choose_none();
        for (int i = from < to ? from : to; i <= (from < to ? to : from); i++) entries[i].chosen = 1;
        cursor = to;
        anchor = from;
        show_cursor();
    } else {
        choose_only(to);
    }
    status[0] = 0;
}

static void type_ahead(int key) { /* the next name that starts with it */
    for (int k = 1; k <= count; k++) {
        int i = (cursor + k + count) % count;
        if (tolower((unsigned char)path_name(entries[i].name)[0]) == tolower(key)) {
            choose_only(i);
            return;
        }
    }
}

/* 1: close the window. */
static int key_event(int k) {
    int ctrl = mods & MOD_CTRL;
    if (box) {
        if (k == KEY_ESCAPE) box = NO_BOX;
        else if (k == '\n') finish_box();
        else if (box <= BOX_NEW_FILE) edit_text(box_text, &box_cursor, (int)sizeof(box_text), k);
        return 0;
    }
    if (menu_open) {
        menu_open = 0;
        if (k == KEY_ESCAPE) return 0;
    }
    if (searching) {
        int at = (int)strlen(query);
        if (k == KEY_ESCAPE) query[0] = 0, searching = 0;
        else if (k == '\n' || k == KEY_DOWN) {
            searching = 0;
            if (count) choose_only(0);
            return 0;
        } else if (k != KEY_LEFT && k != KEY_HOME) edit_text(query, &at, 22, k);
        choose_none();
        status[0] = 0;
        scroll = 0;
        load();
        return 0;
    }
    if ((mods & MOD_ALT) && k == KEY_LEFT) go_back();
    else if ((mods & MOD_ALT) && k == KEY_RIGHT) go_ahead();
    else if ((mods & MOD_ALT) && k == KEY_UP) go_up();
    else if (k == KEY_ESCAPE) {
        if (query[0]) {
            query[0] = 0;
            load();
        }
        choose_none();
        status[0] = 0;
    } else if (k == KEY_DOWN) move_cursor(cursor < 0 ? 0 : cursor + per_row());
    else if (k == KEY_UP) move_cursor(cursor - per_row() < 0 ? (cursor < 0 ? 0 : cursor) : cursor - per_row());
    else if (k == KEY_LEFT && icons) move_cursor(cursor - 1);
    else if (k == KEY_RIGHT && icons) move_cursor(cursor + 1);
    else if (k == KEY_PAGE_DOWN) move_cursor(cursor + rows_shown() * per_row());
    else if (k == KEY_PAGE_UP) move_cursor(cursor - rows_shown() * per_row());
    else if (k == KEY_HOME) move_cursor(0);
    else if (k == KEY_END) move_cursor(count - 1);
    else if (k == '\n') open_chosen();
    else if (k == '\b' && ctrl) act(DO_HIDDEN); /* (Ctrl+H is the same key as Backspace otherwise) */
    else if (k == '\b') go_up();
    else if (k == KEY_DELETE) act(in_trash() || (mods & MOD_SHIFT) ? DO_DELETE : DO_TRASH);
    else if (k == KEY_F1 + 1) act(DO_RENAME);
    else if (k == KEY_F1 + 4) load();
    else if (k == ('c' & 31)) clip(0);
    else if (k == ('x' & 31)) clip(1);
    else if (k == ('v' & 31)) paste();
    else if (k == ('a' & 31)) act(DO_ALL);
    else if (k == ('n' & 31)) act(DO_NEW_FOLDER);
    else if (k == ('z' & 31)) undo();
    else if (k == ('f' & 31)) searching = 1;
    else if (k == ('w' & 31)) return 1;
    else if (k > 32 && k < 127 && count) type_ahead(k);
    return 0;
}

static int last_item = -2;
static u64 last_click;

static void left_press(int x, int y) {
    if (box) {
        int bx = (W - BOX_W) / 2, by = (H - BOX_H) / 2 + BOX_H - 40;
        if (y >= by && y < by + 28 && x >= bx + BOX_W - 108 && x < bx + BOX_W - 18) finish_box();
        else if (box == BOX_ABOUT || (y >= by && y < by + 28 && x >= bx + BOX_W - 208 && x < bx + BOX_W - 118)) box = NO_BOX;
        return;
    }
    if (menu_open) {
        int i = menu_at(x, y);
        menu_open = 0;
        if (i >= 0) act(menu[i].what);
        return;
    }
    searching = 0;
    if (y < TOP) {
        char path[PATH_ROOM];
        int cx, cw;
        if (x < 40) go_back();
        else if (x < 74) go_ahead();
        else if (x < 114) go_up();
        else if (x >= search_x()) searching = 1;
        else if (x >= view_x()) {
            icons = !icons;
            scroll = 0;
            gui_setting_set("files_icons", icons ? "1" : NULL);
            show_cursor();
        } else {
            for (int k = 0; crumb(k, &cx, &cw, path); k++)
                if (x >= cx && x < cx + cw) {
                    go(path);
                    break;
                }
        }
        return;
    }
    if (x < SIDE) {
        if (place_at(x, y) >= 0) go_place(place_at(x, y));
        return;
    }
    if (y < list_top()) {
        int by = x < col_size() ? 0 : x < col_size() + 84 ? 1 : x < col_size() + 204 ? 2 : 3;
        sort_down = sort_by == by ? !sort_down : by == 3; /* (dates: newest first) */
        sort_by = by;
        sort_entries();
        cursor = -1;
        return;
    }
    if (y >= H - STATUS) return;
    status[0] = 0;
    int i = item_at(x, y);
    if (i < 0) {
        if (!(mods & MOD_CTRL)) choose_none();
        band = 1;
        band_x = x;
        band_y = y;
        last_item = -2;
        return;
    }
    u64 now = uptime_ms();
    if (i == last_item && now - last_click < 450 && !(mods & (MOD_CTRL | MOD_SHIFT))) {
        last_item = -2;
        choose_only(i);
        open_chosen();
        return;
    }
    last_item = i;
    last_click = now;
    if (mods & MOD_SHIFT) {
        move_cursor(i);
    } else if (mods & MOD_CTRL) {
        entries[i].chosen = !entries[i].chosen;
        cursor = anchor = i;
    } else {
        if (!entries[i].chosen) choose_only(i);
        cursor = i;
        press_item = i; /* (perhaps the start of a drag) */
        press_x = x;
        press_y = y;
    }
}

static void mouse_event(int x, int y, int buttons, int was) {
    int pressed = buttons & ~was, released = was & ~buttons;
    pointer_x = x;
    pointer_y = y;
    if (menu_open) menu_hover = menu_at(x, y);
    if (pressed & MOUSE_RIGHT) {
        if (box) return;
        menu_open = 0;
        int i = item_at(x, y);
        if (x < SIDE || y < list_top()) return;
        if (i < 0) choose_none();
        else if (!entries[i].chosen) choose_only(i);
        else cursor = i;
        open_menu(x, y);
    } else if (pressed & MOUSE_LEFT) {
        left_press(x, y);
    } else if (band) {
        int x0 = band_x < x ? band_x : x, x1 = band_x < x ? x : band_x, y0 = band_y < y ? band_y : y, y1 = band_y < y ? y : band_y;
        for (int i = scroll * per_row(); i < count; i++) {
            int ix, iy, iw, ih;
            if (!item_rect(i, &ix, &iy, &iw, &ih)) break;
            entries[i].chosen = ix < x1 && ix + iw > x0 && iy < y1 && iy + ih > y0;
        }
        if (released) band = 0;
    } else if (press_item >= 0) {
        if (!carrying && (apart(x, press_x) > 6 || apart(y, press_y) > 6)) carrying = 1;
        if (released) {
            char onto[PATH_ROOM];
            if (carrying && drop_target(onto)) {
                char *list = chosen_paths("");
                if (list) bring(list, onto, (mods & MOD_CTRL) != 0 && strcmp(onto, TRASH));
                free(list);
            } else if (!carrying && press_item < count) {
                choose_only(press_item); /* (one of several, clicked: only that one now) */
            }
            press_item = -1;
            carrying = 0;
        }
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("files: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    entries = malloc(sizeof(Entry) * MAX_ENTRIES);
    undo_from = malloc(UNDO_MAX * sizeof(undo_from[0]));
    undo_to = malloc(UNDO_MAX * sizeof(undo_to[0]));
    if (!entries || !undo_from || !undo_to) return 1;
    win = gui_window_new_resizable(W, H, "Files");
    if (!win) return 1;
    W = win->width;
    H = win->height;
    char set[8];
    icons = gui_setting("files_icons", set, sizeof(set)) == 0 && atoi(set);
    if (argc > 1) visit(argv[1]);
    else {
        char start[PATH_ROOM];
        getcwd(start, sizeof(start));
        visit(start);
    }
    draw();
    int buttons = 0;
    u64 seen = fingerprint();
    gui_message m;
    for (;;) {
        int more = small_work();
        if (more) draw();
        int got = gui_next(&m, more ? 0 : 1500);
        if (got < 0) return 0;
        if (got == 0) { /* did another program change something here? */
            u64 now = more ? seen : fingerprint();
            if (now != seen && !box && !carrying && !band && !menu_open) {
                load();
                draw();
            }
            seen = now;
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED && gui_resized(win, &m) == 0) {
            W = win->width;
            H = win->height;
            keep_scroll();
        } else if (m.type == MSG_WHEEL) {
            scroll += m.c * (icons ? 1 : 3);
            keep_scroll();
        } else if (m.type == MSG_KEY) {
            mods = m.d;
            if (key_event(m.a)) break;
        } else if (m.type == MSG_MOUSE) {
            mods = m.d;
            mouse_event(m.a, m.b, m.c, buttons);
            buttons = m.c;
        } else if (m.type != MSG_FOCUS && m.type != MSG_RESIZED) {
            continue;
        }
        draw();
    }
    gui_window_close(win);
    return 0;
}
