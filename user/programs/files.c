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
#include "accounts.h"
#include "fileops.h"
#include "gui.h"
#include "image.h"
#include "ui.h"

#define TOP 42
#define SIDE 150
#define HEAD 26
#define STATUS 50 /* about what is chosen */
#define ROW 24
#define CELL_W 112
#define CELL_H 104
#define MAX_ENTRIES 4000

#define TARGET ui_theme(0xF6D9A0) /* where dragged files would go */

typedef struct {
    char name[128]; /* (in a search: the path from the folder searched) */
    i64 size;
    u64 modified;
    int folder, chosen, link;
} Entry;
enum { TO_FILE = 1, TO_FOLDER, TO_NOTHING }; /* Entry.link: what a link leads to */

static gui_window *win;
static canvas *c;
static int W = 860, H = 540;
static char here[PATH_ROOM] = "/";
static Entry *entries;
static int count, cursor = -1, anchor, scroll; /* scroll: rows */
static int icons, hidden;                      /* icon view; files starting with a dot are shown */
static int sort_by, sort_down;                 /* 0 name, 1 size, 2 kind, 3 modified */
static char status[160];
static int mods, pointer_x = -1, pointer_y = -1; /* (-1: the pointer is elsewhere) */

static char back[32][PATH_ROOM], ahead[32][PATH_ROOM];
static int back_count, ahead_count;

/* The last thing done, as moves that can be made backwards. */
#define UNDO_MAX 200
static char (*undo_from)[PATH_ROOM], (*undo_to)[PATH_ROOM];
static int undo_count;

static const struct { const char *label, *path; } PLACES[] = {
    {"Documents", "~/Documents"}, {"Pictures", "~/Pictures"}, {"Music", "~/Music"}, {"Downloads", "~/Downloads"}, {"Computer", "/"}, {"Trash", "~/Trash"},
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
    return !e->folder && (has_ending(e->name, ".png") || has_ending(e->name, ".jpg") || has_ending(e->name, ".jpeg") || has_ending(e->name, ".gif") || has_ending(e->name, ".webp"));
}

static const char *kind_of(const Entry *e) {
    static const char *KINDS[][2] = {
        {".exe", "Program"}, {".txt", "Text"}, {".png", "Picture"}, {".jpg", "Picture"}, {".jpeg", "Picture"}, {".gif", "Picture"},
        {".ppm", "Picture"}, {".webp", "Picture"}, {".html", "Web page"}, {".htm", "Web page"}, {".c", "C source"}, {".h", "C source"}, {".rx", "rx script"},
        {".rc", "Shell script"}, {".wav", "Sound"}, {".mp4", "Video"}, {".ttf", "Font"}, {".wad", "Doom game or levels"}, {".wad.gz", "Doom game or levels"}, {".cfg", "Settings"}, {".theme", "Theme"}, {".pem", "Certificates"},
    };
    if (e->folder) return "Folder";
    if (e->link) return e->link == TO_FOLDER ? "Link to a folder" : e->link == TO_FILE ? "Link" : "Link to nothing";
    for (int i = 0; i < (int)(sizeof(KINDS) / sizeof(KINDS[0])); i++)
        if (has_ending(e->name, KINDS[i][0])) return KINDS[i][1];
    return "File";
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
        file_info f;
        if (file_look(path, &f, 0) != 0) continue;
        entries[i].modified = f.changed;
        if (f.kind != KIND_LINK) continue;
        int leads = file_stat(path, NULL, NULL);
        entries[i].link = leads == 1 ? TO_FOLDER : leads == 0 ? TO_FILE : TO_NOTHING;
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
        snprintf(status, sizeof(status), "Cannot open %s: %s", path, last_error());
        return;
    }
    getcwd(here, sizeof(here));
    gui_session(here);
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
    if (file_stat(home_at(PLACES[i].path), NULL, NULL) < 0) mkdir(home_at(PLACES[i].path));
    go(home_at(PLACES[i].path));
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
        if (!strncmp(to, home_path("Trash/"), strlen(TRASH) + 1)) done += trash_restore(to, NULL) == 0;
        else done += file_rename(to, from) == 0;
    }
    load();
    if (done == all) snprintf(status, sizeof(status), "Undone");
    else snprintf(status, sizeof(status), "Undone in part: %d of %d (%s)", done, all, last_error());
}

/* Say how it went: "Moved 3 items", or what stopped the rest. */
static int into_itself; /* (that was tried) */
static void report(const char *did, int done, int all) {
    if (done == all) snprintf(status, sizeof(status), "%s %d item%s", did, done, done == 1 ? "" : "s");
    else snprintf(status, sizeof(status), "%s %d of %d: %s", did, done, all, into_itself ? "a folder cannot go into itself" : last_error());
}

/* While copying: how far it is, in the status line and on the taskbar. */
static i64 copy_all, copy_done;
static void draw(void);

static void copied(i64 bytes) {
    static u64 shown;
    copy_done += bytes;
    if (uptime_ms() - shown < 150 || copy_all <= 0) return;
    shown = uptime_ms();
    int percent = (int)(copy_done * 100 / copy_all);
    gui_progress(win, percent);
    snprintf(status, sizeof(status), "Copying: %d%%", percent);
    draw();
}

/* Copy or move files (paths on lines of `list`) into a folder. */
static void bring(char *list, const char *folder, int copy) {
    int done = 0, all = 0;
    into_itself = 0;
    if (!copy) undo_count = 0;
    copy_all = copy_done = 0;
    for (const char *line = list; copy && line && *line;) {
        const char *end = strchr(line, '\n');
        char path[PATH_ROOM];
        snprintf(path, end && end - line < PATH_ROOM ? (size_t)(end - line) + 1 : sizeof(path), "%s", line);
        copy_all += tree_size(path, NULL);
        line = end ? end + 1 : NULL;
    }
    tree_copied = copy && win ? copied : NULL;
    for (char *line = list; line && *line;) {
        char *end = strchr(line, '\n'), to[PATH_ROOM];
        if (end) *end = 0;
        all++;
        snprintf(to, sizeof(to), "%s/%s", strcmp(folder, "/") ? folder : "", path_name(line));
        size_t n = strlen(line);
        if (!strncmp(to, line, n) && to[n] == '/') into_itself = 1;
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
    tree_copied = NULL;
    if (copy && win) gui_progress(win, -1);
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
static char box_text[100], box_lines[9][72];
static char rights_of[PATH_ROOM]; /* in the box "About": whose rights are shown ("": none) */
static file_info rights;
static int box_cursor, box_line_count;

#define BOX_W 420
#define RIGHTS_Y (52 + box_line_count * 20) /* (from the top of the box) */
#define RIGHTS_X 150
#define BOX_H (box == BOX_ABOUT ? 70 + box_line_count * 20 + 40 + (rights_of[0] ? 100 : 0) : 140)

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
        char leads[LINK_ROOM];
        if (n && entries[one].link && file_link_target(path, leads, sizeof(leads)) >= 0) snprintf(box_lines[box_line_count++], 72, "Leads to: %s", leads);
        if (!n || entries[one].folder) snprintf(box_lines[box_line_count++], 72, "Contains: %d files", files);
        u64 modified = 0;
        file_info f = {0};
        if (file_look(path, &f, 0) == 0) modified = f.changed;
        if (modified) {
            format_time(modified + (u64)(time_zone_minutes() * 60), when);
            snprintf(box_lines[box_line_count++], 72, "Modified: %s", when);
        }
    }
    snprintf(box_lines[box_line_count++], 72, "Size:     %s (%d bytes)", size, (int)bytes);
    rights_of[0] = 0;
    if (n <= 1 && file_look(path, &rights, 0) == 0 && rights.kind != KIND_LINK) {
        char owner[32], group[32];
        strcpy(rights_of, path);
        snprintf(box_lines[box_line_count++], 72, "Owner:    %s, group %s", account_name((int)rights.owner, owner), group_name((int)rights.group, group));
    }
    box = BOX_ABOUT;
}

/* One of the nine boxes of rights was clicked (0 to 8, from the top left). */
static void change_right(int which) {
    unsigned mode = (rights.mode ^ (0400u >> which)) & 07777;
    if (file_set_mode(rights_of, (int)mode) != 0) {
        char number[8], *args[] = {"/sudo.exe", "chmod", number, rights_of, NULL};
        snprintf(status, sizeof(status), "%s", last_error());
        snprintf(number, sizeof(number), "%o", mode);
        int pid = user_id() && (int)rights.owner != user_id() ? spawn_args(args, -1, -1, -1) : -1; /* (it asks an administrator) */
        if (pid >= 0 && wait(pid) == 0) status[0] = 0;
    }
    file_look(rights_of, &rights, 0);
}

static void text_in(int x, int y, const char *text, int room, unsigned color);

static void draw_rights(int x, int y) {
    static const char *const WHO[] = {"The owner", "The group", "Everybody else"}, *const FILE_MAY[] = {"Read", "Change", "Run"}, *const FOLDER_MAY[] = {"Look in", "Change", "Enter"};
    for (int i = 0; i < 9; i++) {
        if (i % 3 == 0) text_in(x + 18, y + i / 3 * 26, WHO[i / 3], RIGHTS_X - 20, UI_FAINT);
        ui_tick(c, x + RIGHTS_X + i % 3 * 88, y + i / 3 * 26, (rights.kind == KIND_FOLDER ? FOLDER_MAY : FILE_MAY)[i % 3], (rights.mode & (0400u >> i)) != 0, 0, 0);
    }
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

/* A link to the chosen file or folder, beside it. */
static void make_link(void) {
    char path[PATH_ROOM], place[PATH_ROOM];
    if (cursor < 0 || cursor >= count) return;
    path_of(&entries[cursor], path);
    if (snprintf(place, sizeof(place) - 16, "%s", path) >= (int)sizeof(place) - 16) return;
    path_make_free(place);
    if (file_link(path, place) != 0) {
        snprintf(status, sizeof(status), "No link was made: %s", last_error());
        return;
    }
    load();
    choose_name(path_name(place));
    snprintf(status, sizeof(status), "%s leads to it", path_name(place));
}

/* ---- the right-click menu ---- */

enum { DO_NOTHING, DO_OPEN, DO_EDIT, DO_WITH, DO_CUT, DO_COPY, DO_PASTE, DO_RENAME, DO_DESKTOP, DO_TRASH, DO_RESTORE, DO_DELETE, DO_EMPTY,
       DO_NEW_FOLDER, DO_NEW_FILE, DO_ALL, DO_LINK, DO_TERMINAL, DO_HIDDEN, DO_ABOUT };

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
        if (n == 1 && !entries[cursor < 0 ? 0 : cursor].folder) item("Open with...", DO_WITH);
        item("Cut", DO_CUT);
        item("Copy", DO_COPY);
        if (n == 1) {
            item("Rename...", DO_RENAME);
            item("Make a link", DO_LINK);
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

/* Which program? For this file now, or for all with its ending from now on. */
static int with_pending;
static void draw(void);

static void open_with(void) {
    char path[PATH_ROOM], usual[32] = "", always[60];
    gui_menu_item items[12];
    with_pending = 0;
    if (cursor < 0 || cursor >= count) return;
    path_of(&entries[cursor], path);
    const char *ending = strrchr(path_name(path), '.'), *label;
    gui_opens_with(path, usual, sizeof(usual));
    snprintf(always, sizeof(always), "Always open %s files with", ending ? ending : "");
    for (int all = 0; all < 2; all++) {
        int n = 0, programs;
        memset(items, 0, sizeof(items));
        if (all) items[n].label = always, items[n].off = 1, n++, n++; /* (a title and a line) */
        int first = n;
        for (; gui_opener(n - first, &label); n++) {
            items[n].label = label;
            items[n].icon = ui_icon_for_command(gui_opener(n - first, NULL));
            if (!strcmp(usual, gui_opener(n - first, NULL))) items[n].keys = "always";
        }
        programs = n - first;
        if (all) items[n++].label = "As RDX comes";
        else if (ending && ending != path_name(path)) n++, items[n++].label = "Always...";
        draw();
        int chosen = gui_menu(win, menu_x, menu_y, items, n) - first;
        if (chosen < 0) return;
        if (!all && chosen < programs) {
            snprintf(status, sizeof(status), gui_open_with(gui_opener(chosen, NULL), path) < 0 ? "Could not open %s" : "Opened %s", path_name(path));
            return;
        }
        for (gui_message m; !all;) { /* (the click must be over before the next menu) */
            int got = gui_next(&m, 1000);
            if (got <= 0 || (m.type == MSG_MOUSE && !m.c) || m.type == MSG_KEY) break;
            if (m.type == MSG_CLOSE || m.type == MSG_RESIZED || m.type == MSG_THEME) {
                gui_put_back(&m);
                return;
            }
        }
        if (all) {
            int ok = gui_set_opener(path, chosen < programs ? gui_opener(chosen, &label) : NULL) == 0;
            if (chosen >= programs) label = "the usual program";
            if (ok) snprintf(status, sizeof(status), "%s files open with %s now", ending, label);
            else strcpy(status, "Could not save that");
        }
    }
}

static void act(int what) {
    char path[PATH_ROOM];
    switch (what) {
    case DO_OPEN: open_chosen(); break;
    case DO_WITH: with_pending = 1; break; /* (once the button is up) */
    case DO_EDIT:
        path_of(&entries[cursor], path);
        char line[PATH_ROOM + 20];
        snprintf(line, sizeof(line), "notepad \"%s\"", path);
        gui_launch(line);
        break;
    case DO_CUT: clip(1); break;
    case DO_COPY: clip(0); break;
    case DO_LINK: make_link(); break;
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
static int press_item = -1, press_x, press_y, press_ctrl, carrying; /* files being dragged */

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
    if (pointer_x < 0) return 0; /* (outside the window) */
    if (p >= 0) {
        strcpy(out, home_at(PLACES[p].path));
        return 1;
    }
    if (i >= 0 && entries[i].folder && !entries[i].chosen) {
        path_of(&entries[i], out);
        return 1;
    }
    return 0;
}

static void text_in(int x, int y, const char *text, int room, unsigned color) { ui_text_fit(c, x, y, room, text, UI_SIZE, 0, color); }
static int text_w(const char *text) { return ui_text_width(text, UI_SIZE, 0); }

static int icon_of(const Entry *e) {
    char path[PATH_ROOM];
    path_of(e, path);
    return ui_icon_for_file(path, e->folder || e->link == TO_FOLDER);
}

/* With a small arrow in the corner if it is a link. */
static void draw_icon(int x, int y, int size, const Entry *e) {
    ui_icon(c, x, y, size, icon_of(e));
    if (!e->link) return;
    int s = size >= 32 ? 14 : 9, m = s / 2;
    y += size - s;
    fill_rect(c, x, y, s, s, 0x8496AA);
    fill_rect(c, x + 1, y + 1, s - 2, s - 2, 0xFFFFFF);
    unsigned ink = e->link == TO_NOTHING ? 0xC03828 : 0x2468B4;
    for (int i = 0; i < m; i++) { /* up and to the right */
        fill_rect(c, x + 2 + i, y + s - 3 - i, size >= 32 ? 2 : 1, 1, ink);
        fill_rect(c, x + s - 2 - m + i, y + 2, 1, 1, ink);
        fill_rect(c, x + s - 3, y + 2 + i, 1, 1, ink);
    }
}

static void time_text(u64 modified, char *out) { /* (no seconds) */
    format_time(modified + (u64)(time_zone_minutes() * 60), out);
    out[16] = 0;
}


/* Back and forward: round, with an arrow. */
static void arrow_button(int x, int back, int on) {
    int y = (TOP - 28) / 2, lit = pointer_y < TOP && pointer_x >= x && pointer_x < x + 28;
    if (on) ui_box(c, x, y, 28, 28, 14, ui_accent(lit ? 0x6FB4F0 : 0x5A9BDC), ui_accent(lit ? 0x2468B4 : 0x1D4F91));
    else ui_surface(c, x, y, 28, 28, 14, 0xE3EAF2, 0xD0DAE6);
    ui_frame(c, x, y, 28, 28, 14, on ? ui_accent(0x173F75) : ui_theme(0xB4C1D0));
    unsigned ink = on ? 0xFFFFFF : ui_theme(0xF7FAFD);
    for (int i = 0; i < 7; i++) fill_rect(c, back ? x + 7 + i : x + 20 - i, y + 14 - i, 1, 2 * i, ink);
    fill_rect(c, back ? x + 13 : x + 8, y + 12, 8, 4, ink);
}

#define SEARCH_W (W < 560 ? 110 : 190)
#define VIEW_W 56
static int search_x(void) { return W - SEARCH_W - 10; }
static int view_x(void) { return search_x() - VIEW_W - 8; }
static int dates(void) { return W >= 560; }
static int kind_w(void) { return W < 760 ? 0 : 120; } /* (in a narrow window the names need the room) */
static int col_size(void) { return W - (dates() ? 270 : 100) - kind_w(); }

/* The parts of the path in the top bar: where part k is; 0 past the last. */
static int crumb(int k, int *x, int *w, char *path) {
    *x = 144;
    strcpy(path, "/");
    *w = text_w("Computer") + 12;
    if (k == 0) return 1;
    const char *p = here + 1;
    for (int i = 1; *p; i++) {
        const char *end = strchr(p, '/');
        int n = end ? (int)(end - p) : (int)strlen(p);
        *x += *w + 14;
        char part[PATH_ROOM];
        snprintf(part, (size_t)n + 1, "%s", p);
        *w = text_w(part) + 12;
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
    ui_card(c, x, y, BOX_W, BOX_H);
    static const char *TITLES[] = {"", "Rename", "New folder", "New text file", "Delete for good?", "Empty the Trash?", "About"};
    ui_text(c, x + 18, y + 14, TITLES[box], 15, 1, UI_BLUE);
    const char *yes = box == BOX_RENAME ? "Rename" : box == BOX_DELETE || box == BOX_EMPTY ? "Delete" : box == BOX_ABOUT ? "OK" : "Make";
    if (box == BOX_ABOUT) {
        for (int i = 0; i < box_line_count; i++) text_in(x + 18, y + 44 + i * 20, box_lines[i], BOX_W - 36, UI_INK);
        if (rights_of[0]) draw_rights(x, y + RIGHTS_Y);
    } else if (box == BOX_DELETE || box == BOX_EMPTY) {
        char line[80];
        int n = box == BOX_EMPTY ? count : chosen_count();
        snprintf(line, sizeof(line), "%d item%s will be gone. This cannot be undone.", n, n == 1 ? "" : "s");
        text_in(x + 18, y + 50, line, BOX_W - 36, UI_INK);
    } else {
        ui_field(c, x + 18, y + 44, BOX_W - 36, 28, box_text, box_cursor, NULL);
    }
    int by = y + BOX_H - 40, lit = pointer_y >= by && pointer_y < by + 28 && pointer_x >= x + BOX_W - 208 && pointer_x < x + BOX_W - 18 ? 1 + (pointer_x >= x + BOX_W - 108) : 0;
    ui_button(c, x + BOX_W - 108, by, 90, 28, yes, box == BOX_DELETE || box == BOX_EMPTY ? UI_DANGER : lit == 2 ? UI_LIT : 0);
    if (box != BOX_ABOUT) ui_button(c, x + BOX_W - 208, by, 90, 28, "Cancel", lit == 1 && pointer_x < x + BOX_W - 118 ? UI_LIT : 0);
}

static void draw_menu(void) {
    int h = menu_count * MENU_ROW + 8;
    ui_card(c, menu_x, menu_y, MENU_W, h);
    for (int i = 0; i < menu_count; i++) {
        int y = menu_y + 4 + i * MENU_ROW;
        if (i == menu_hover) ui_pick(c, menu_x + 3, y, MENU_W - 6, MENU_ROW, 1);
        text_in(menu_x + 16, y + 5, menu[i].label, MENU_W - 24, menu[i].what == DO_DELETE || menu[i].what == DO_EMPTY ? ui_theme(0xB03020) : UI_INK);
    }
}

static int resting; /* the pointer has stayed where it is: say what is there */

/* What is under the pointer, in words. */
static void draw_tip(void) {
    if (!resting || pointer_x < 0 || menu_open || box || carrying || band) return;
    int i = item_at(pointer_x, pointer_y), p = place_at(pointer_x, pointer_y);
    char text[400] = "", when[24], size[24];
    if (i >= 0) {
        const Entry *e = &entries[i];
        size_text(size, sizeof(size), e->size);
        if (e->modified) time_text(e->modified, when);
        snprintf(text, sizeof(text), "%s\n%s%s%s%s%s", e->name, kind_of(e), e->folder ? "" : ", ", e->folder ? "" : size, e->modified ? "\nChanged: " : "", e->modified ? when : "");
    } else if (p >= 0) {
        snprintf(text, sizeof(text), "%s", !strcmp(home_at(PLACES[p].path), "/") ? "Every file and folder" : !strcmp(home_at(PLACES[p].path), TRASH) ? "What was deleted; it can be put back" : home_at(PLACES[p].path));
    } else if (pointer_x >= 0 && pointer_y < TOP && pointer_x < 136) {
        snprintf(text, sizeof(text), "%s", pointer_x < 40 ? "Back (Alt+Left)" : pointer_x < 74 ? "Forward (Alt+Right)" : "The folder this one is in (Backspace)");
    } else if (pointer_x >= 0 && pointer_y < TOP && pointer_x >= view_x() && pointer_x < search_x()) {
        snprintf(text, sizeof(text), "%s", icons ? "Show a list with sizes and dates" : "Show big icons, and pictures of pictures");
    }
    if (text[0]) ui_tip(c, pointer_x, pointer_y, text);
}

/* The bottom: what is chosen, or this folder. */
static void draw_details(void) {
    char text[160], size[24];
    int y = H - STATUS, chosen = chosen_count(), one = -1;
    i64 bytes = 0;
    ui_surface(c, 0, y, W, STATUS, 0, 0xF3F8FD, 0xD9E5F2);
    ui_surface(c, 0, y, W, 1, 0, 0xB4C4D6, 0xB4C4D6);
    for (int i = 0; i < count; i++)
        if (entries[i].chosen) {
            bytes += entries[i].size;
            one = i;
        }
    size_text(size, sizeof(size), bytes);
    int room = W - 240;
    if (chosen == 1) {
        const Entry *e = &entries[one];
        char when[24] = "";
        if (e->modified) time_text(e->modified, when);
        draw_icon(12, y + 9, 32, e);
        ui_text_fit(c, 56, y + 8, room, path_name(e->name), UI_SIZE, 1, UI_INK);
        snprintf(text, sizeof(text), "%s%s%s%s%s", kind_of(e), e->folder ? "" : "     ", e->folder ? "" : size, when[0] ? "     Changed " : "", when);
    } else {
        ui_icon(c, 12, y + 9, 32, chosen ? ICON_FILE : ui_icon_for_file(here, 1));
        if (chosen) snprintf(text, sizeof(text), "%d of %d chosen", chosen, count);
        else snprintf(text, sizeof(text), "%s", strcmp(here, "/") ? path_name(here) : "Computer");
        ui_text_fit(c, 56, y + 8, room, text, UI_SIZE, 1, UI_INK);
        if (chosen) snprintf(text, sizeof(text), "%s", size);
        else snprintf(text, sizeof(text), "%d item%s", count, count == 1 ? "" : "s");
    }
    text_in(56, y + 26, status[0] ? status : text, room, status[0] ? UI_BLUE : UI_FAINT);
    sys_info sys;
    if (sysinfo(&sys) == 0 && sys.disk_capacity) {
        size_text(size, sizeof(size), (i64)(sys.disk_capacity - sys.disk_used));
        snprintf(text, sizeof(text), "%s free", size);
        text_in(W - 24 - 120, y + 8, text, 130, UI_FAINT);
        int used = (int)(sys.disk_used * 120 / sys.disk_capacity);
        ui_surface(c, W - 144, y + 28, 120, 10, 2, 0xFFFFFF, 0xEEF2F7);
        if (used > 1) ui_box(c, W - 144, y + 28, used > 120 ? 120 : used, 10, 2, used > 108 ? 0xE98A7C : ui_accent(0x7CC1F0), used > 108 ? 0xC23B2A : ui_accent(0x2C84C8));
        ui_edge(c, W - 144, y + 28, 120, 10, 2, 0x8FA2B9);
    }
}

static void draw(void) {
    char text[160], path[PATH_ROOM];
    c = &win->pixels;
    fill_rect(c, 0, 0, W, H, ui_theme(0xFFFFFF));

    /* The entries. */
    char onto[PATH_ROOM] = "";
    if (carrying) drop_target(onto);
    int over = menu_open || box || band || carrying ? -1 : item_at(pointer_x, pointer_y);
    if (!icons) {
        ui_surface(c, SIDE, TOP, W - SIDE, HEAD, 0, 0xFFFFFF, 0xF1F5FA);
        ui_box(c, SIDE, TOP + HEAD - 1, W - SIDE, 1, 0, UI_RULE, UI_RULE);
        const char *names[] = {"Name", "Size", "Kind", "Changed"};
        int at[] = {SIDE + 38, col_size(), col_size() + 84, col_size() + 84 + kind_w()};
        for (int i = 0; i < 4; i++) {
            if ((i == 2 && !kind_w()) || (i == 3 && !dates())) continue;
            text_in(at[i], TOP + 5, names[i], 100, sort_by == i ? UI_BLUE : UI_FAINT);
            if (i) fill_rect(c, at[i] - 10, TOP + 4, 1, HEAD - 9, UI_RULE);
            for (int k = 0; k < 4 && sort_by == i; k++) /* which way it is sorted */
                fill_rect(c, at[i] + text_w(names[i]) + 11 - (sort_down ? 3 - k : k), TOP + 10 + k, 1 + 2 * (sort_down ? 3 - k : k), 1, UI_BLUE);
        }
    }
    for (int i = scroll * per_row(); i < count; i++) {
        const Entry *e = &entries[i];
        int x, y, w, h;
        if (!item_rect(i, &x, &y, &w, &h)) break;
        path_of(e, path);
        int target = onto[0] && !strcmp(onto, path), bh = h - (icons ? 4 : 1);
        if (target) ui_box(c, x + 3, y, w - 6, bh, 3, TARGET, TARGET);
        else if (e->chosen || i == over) ui_pick(c, x + 3, y, w - 6, bh, e->chosen);
        if (i == cursor && !e->chosen) ui_edge(c, x + 3, y, w - 6, bh, 3, 0xA9C8E6);
        if (icons) {
            int k = is_picture(e) ? small_find(path, e->modified) : -1;
            if (k >= 0 && small[k].pixels) {
                canvas s = {small[k].pixels, small[k].w, small[k].h, small[k].w};
                int sx = x + (w - s.width) / 2, sy = y + 8 + (SMALL_H - s.height) / 2;
                ui_shadow(c, sx - 3, sy - 3, s.width + 6, s.height + 6, 3, 60);
                fill_rect(c, sx - 3, sy - 3, s.width + 6, s.height + 6, 0xFFFFFF);
                blit(c, sx, sy, &s, 0, 0, s.width, s.height);
            } else {
                draw_icon(x + (w - 56) / 2, y + 12, 56, e);
            }
            const char *name = path_name(e->name);
            int n = text_w(name);
            text_in(n < w - 12 ? x + (w - n) / 2 : x + 6, y + 76, name, w - 12, UI_INK);
            continue;
        }
        draw_icon(x + 11, y + 2, 20, e);
        text_in(x + 38, y + 4, e->name, col_size() - x - 54, UI_INK);
        if (!e->folder) {
            size_text(text, sizeof(text), e->size);
            text_in(col_size(), y + 4, text, 76, UI_FAINT);
        }
        if (kind_w()) text_in(col_size() + 84, y + 4, kind_of(e), 112, UI_FAINT);
        if (e->modified && dates()) {
            time_text(e->modified, text);
            text_in(col_size() + 84 + kind_w(), y + 4, text, 160, UI_FAINT);
        }
    }
    draw_details(); /* (over the last row, which may be cut) */
    if (!count) text_in(SIDE + 24, list_top() + 16, query[0] ? "Nothing found" : in_trash() ? "The Trash is empty" : "This folder is empty", 300, UI_FAINT);
    ui_scrollbar(c, W - 10, list_top(), 10, H - STATUS - list_top(), scroll, rows_shown(), rows_all());
    if (band) {
        int x = band_x < pointer_x ? band_x : pointer_x, y = band_y < pointer_y ? band_y : pointer_y;
        int w = apart(pointer_x, band_x) + 1, h = apart(pointer_y, band_y) + 1;
        ui_box(c, x, y, w, h, 0, ui_accent(0xB05AA0E0), ui_accent(0xB05AA0E0));
        ui_edge(c, x, y, w, h, 0, 0x3C7FB1);
    }

    /* The places. */
    ui_box(c, 0, TOP, SIDE, H - TOP - STATUS, 0, UI_PANEL, UI_PANEL);
    ui_box(c, SIDE - 1, TOP, 1, H - TOP - STATUS, 0, UI_RULE, UI_RULE);
    ui_text(c, 14, TOP + 11, "Places", UI_SIZE, 1, UI_BLUE);
    int over_place = menu_open || box ? -1 : place_at(pointer_x, pointer_y);
    for (int i = 0; i < PLACE_COUNT; i++) {
        int y = TOP + 34 + i * 30, target = onto[0] && !strcmp(onto, home_at(PLACES[i].path)), on = !strcmp(here, home_at(PLACES[i].path));
        if (target) ui_box(c, 5, y, SIDE - 11, 28, 3, TARGET, TARGET);
        else if (on || i == over_place) ui_pick(c, 5, y, SIDE - 11, 28, on);
        ui_icon(c, 12, y + 4, 20, ui_icon_for_file(home_at(PLACES[i].path), 1));
        text_in(40, y + 6, PLACES[i].label, SIDE - 50, UI_INK);
    }

    /* The top bar: back, forward, up, where this is, how it is shown, search. */
    ui_toolbar(c, 0, 0, W, TOP);
    arrow_button(8, 1, back_count > 0);
    arrow_button(42, 0, ahead_count > 0);
    ui_button(c, 78, 8, 40, TOP - 16, "Up", !strcmp(here, "/") ? UI_OFF : pointer_x >= 0 && pointer_y < TOP && pointer_x >= 78 && pointer_x < 118 ? UI_LIT : 0);
    ui_surface(c, 126, 8, view_x() - 134, TOP - 16, 3, 0xFFFFFF, 0xFFFFFF);
    ui_edge(c, 126, 8, view_x() - 134, TOP - 16, 3, 0x9FB2C8);
    int x, w;
    for (int k = 0; crumb(k, &x, &w, path); k++) {
        if (pointer_x >= 0 && pointer_y < TOP && pointer_x >= x && pointer_x < x + w && !menu_open && !box) ui_pick(c, x, 10, w, TOP - 20, 0);
        for (int i = 0; i < 4 && k; i++) fill_rect(c, x - 9 + i, TOP / 2 - 4 + i, 1, 8 - 2 * i, ui_theme(0x7E8FA5));
        ui_text(c, x + 6, 13, k ? path_name(path) : "Computer", UI_SIZE, 0, !strcmp(path, here) ? UI_INK : UI_BLUE);
    }
    ui_button(c, view_x(), 8, VIEW_W, TOP - 16, icons ? "List" : "Icons", pointer_x >= 0 && pointer_y < TOP && pointer_x >= view_x() && pointer_x < view_x() + VIEW_W ? UI_LIT : 0);
    ui_field(c, search_x(), 8, SEARCH_W, TOP - 16, query, searching ? (int)strlen(query) : -1, W < 560 ? "Search" : "Search this folder");
    if (!query[0]) ui_icon(c, search_x() + SEARCH_W - 22, 13, 16, ICON_SEARCH);

    if (carrying && pointer_x >= 0) { /* what is being dragged, at the pointer */
        int chosen = chosen_count();
        snprintf(text, sizeof(text), "%s %d item%s", mods & MOD_CTRL ? "Copy" : "Move", chosen, chosen == 1 ? "" : "s");
        if (cursor >= 0 && cursor < count) ui_icon(c, pointer_x - 8, pointer_y - 8, 32, icon_of(&entries[cursor]));
        ui_tip(c, pointer_x, pointer_y, text);
    }
    if (menu_open) draw_menu();
    if (box) draw_box();
    draw_tip();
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
        if (box == BOX_ABOUT && rights_of[0]) {
            int row = y - ((H - BOX_H) / 2 + RIGHTS_Y) + 4, col = x - bx - RIGHTS_X;
            if (row >= 0 && row < 78 && col >= 0 && col < 264) {
                change_right(row / 26 * 3 + col / 88);
                return;
            }
        }
        if (y >= by && y < by + 28 && x >= bx + BOX_W - 108 && x < bx + BOX_W - 18) finish_box();
        else if ((box == BOX_ABOUT && (x < bx || x >= bx + BOX_W || y < (H - BOX_H) / 2 || y >= (H + BOX_H) / 2)) || (y >= by && box != BOX_ABOUT && y >= by && y < by + 28 && x >= bx + BOX_W - 208 && x < bx + BOX_W - 118)) box = NO_BOX;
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
        else if (x < 122) go_up();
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
        int by = x < col_size() ? 0 : x < col_size() + 84 ? 1 : x < col_size() + 84 + kind_w() ? 2 : 3;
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
        press_ctrl = entries[i].chosen ? 2 : 1;
        entries[i].chosen = 1; /* (or, if it was already, no longer: once the button is up without a drag) */
        cursor = anchor = press_item = i;
        press_x = x;
        press_y = y;
    } else {
        if (!entries[i].chosen) choose_only(i);
        cursor = i;
        press_ctrl = 0;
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
        if (!carrying && (apart(x, press_x) > 6 || apart(y, press_y) > 6)) {
            carrying = 1; /* (and the desktop goes on with them outside this window) */
            char *list = chosen_paths("");
            if (list) gui_drag_files(win, list, press_item < count ? icon_of(&entries[press_item]) : ICON_TEXT);
            free(list);
        }
        if (released) {
            char onto[PATH_ROOM];
            if (carrying && drop_target(onto)) {
                char *list = chosen_paths("");
                if (list) bring(list, onto, (mods & MOD_CTRL) != 0 && strcmp(onto, TRASH));
                free(list);
            } else if (!carrying && press_item < count && press_ctrl) {
                if (press_ctrl == 2) entries[press_item].chosen = 0;
            } else if (!carrying && press_item < count) {
                choose_only(press_item); /* (one of several, clicked: only that one now) */
            }
            press_item = -1;
            carrying = 0;
        }
    }
}

/* Files from another window (or this one) were let go at (x, y). */
static void dropped(int x, int y) {
    char onto[PATH_ROOM];
    int i = item_at(x, y), p = place_at(x, y);
    if (box) return;
    menu_open = 0;
    if (p >= 0) strcpy(onto, home_at(PLACES[p].path));
    else if (i >= 0 && entries[i].folder) path_of(&entries[i], onto);
    else strcpy(onto, here);
    char *list = gui_dropped_files();
    if (list) bring(list, onto, (mods & MOD_CTRL) != 0 && strcmp(onto, TRASH));
    free(list);
}

/* What the pointer is on, as one number: moving on it changes nothing. */
static int under_pointer(void) {
    if (pointer_x < 0) return 0;
    if (menu_open) return 1 + menu_hover;
    if (pointer_y < TOP) return 100000 + pointer_x / 2;
    if (pointer_x < SIDE) return 200 + place_at(pointer_x, pointer_y);
    return 1000 + item_at(pointer_x, pointer_y);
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
    gui_want_hover(win);
    gui_want_files(win, "Move here");
    W = win->width;
    H = win->height;
    char set[8];
    icons = gui_setting("files_icons", set, sizeof(set)) == 0 && atoi(set);
    if (argc > 1) visit(home_at(argv[1]));
    else {
        char start[PATH_ROOM];
        getcwd(start, sizeof(start));
        visit(start);
    }
    draw();
    int buttons = 0;
    u64 seen = fingerprint(), moved_at = 0; /* (when the pointer moved last; 0: nothing to say until it does) */
    gui_message m;
    for (;;) {
        int more = small_work();
        if (more) draw();
        int wait = !resting && moved_at ? 100 : 1500;
        int got = gui_next(&m, more ? 0 : wait);
        if (got < 0) return 0;
        if (got == 0 && !resting && moved_at) {
            if (uptime_ms() - moved_at >= 600) {
                resting = 1;
                draw();
            }
            continue;
        }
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
            resting = 0;
            moved_at = 0;
            if (key_event(m.a)) break;
        } else if (m.type == MSG_MOUSE) {
            mods = m.d;
            int was = under_pointer(), rested = resting, idle = !m.c && !buttons && !box;
            mouse_event(m.a, m.b, m.c, buttons);
            buttons = m.c;
            moved_at = uptime_ms();
            if (idle && under_pointer() == was) {
                if (!rested) continue; /* (nothing looks different) */
                moved_at = 0;          /* (it has been said) */
                continue;
            }
            resting = 0;
            if (with_pending && !buttons) open_with();
        } else if (m.type == MSG_DROP) {
            mods = m.d;
            dropped(m.a, m.b);
        } else if (m.type != MSG_FOCUS && m.type != MSG_RESIZED && m.type != MSG_THEME) {
            continue;
        }
        draw();
    }
    gui_window_close(win);
    return 0;
}
