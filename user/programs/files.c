/* files - the file manager.

   Places down the left side, the folder's contents on the right, as a
   list (sorted by a click on a heading) or as icons, with small pictures
   of pictures. A double click opens: a folder here, anything else in the
   program for its kind.

   Files are chosen with a click, Ctrl+click for one more, Shift+click up
   to there, or by dragging a box around them; dragged onto a folder or a
   place they move there (with Ctrl held, they are copied). The right
   button opens a menu. Deleting puts things in the Trash, from where they
   can go back; Ctrl+Z undoes what was done, one after the other, and
   Ctrl+Y does it again. Copying and moving is the work of copying.exe.

   Keys: Enter open, Backspace up, Alt+Left/Right back and forward, Delete
   to the Trash, Shift+Delete for good, F2 rename, F5 look again, Ctrl+C,
   X, V copy, cut, paste, Ctrl+A everything, Ctrl+N new folder, Ctrl+F
   search, Ctrl+H hidden files, F3 two folders beside each other, Tab to
   the other one, Ctrl+T, W, Tab new tab, close it, the next one, Alt+P a
   look into the chosen file; F2 with several chosen renames them all; letters go to the
   next name starting so. Archives (zip, tar) open like folders.

   Usage: files [folder] */
#include "accounts.h"
#include "fileops.h"
#include "finder.h"
#include "gui.h"
#include "image.h"
#include "png.h"
#include "ui.h"

#define BAR 42 /* the top bar */
#define TOP (BAR + (tab_count > 1 ? TABS : 0))
#define TABS 28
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
    int says; /* found by what is in it: 1 + which of `said` */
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
static char query[60];
static int only_tag; /* not a folder, but what has this colour */
static int pane;     /* 1: the right one of two is in use */

/* A view is a folder as it is shown. The one in use is in the variables
   above; the others wait in `views`. A tab has one, or two beside each
   other (F3), and there can be ten tabs. */
typedef struct {
    char here[PATH_ROOM], query[60], back[32][PATH_ROOM], ahead[32][PATH_ROOM];
    Entry *entries;
    int count, cursor, anchor, scroll, icons, sort_by, sort_down, back_count, ahead_count, only_tag;
} View;
#define MOST_TABS 10
static View *views[2 * MOST_TABS]; /* tab i has 2 * i and 2 * i + 1 (NULL: not divided) */
static int tab_count = 1, tab, pane; /* pane: 0 left, 1 right, the one in use or (while drawing) being drawn */
static int side_view;                /* what is chosen is shown at the right (Alt+P) */
#define SIDE_VIEW_W 250
static int right_edge(void) { return W - (side_view && W >= 640 ? SIDE_VIEW_W : 0); }
static int divided(void) { return views[2 * tab + 1] != NULL; }
static int middle(void) { return (SIDE + right_edge()) / 2; }
#define LEFT (divided() && pane ? middle() + 2 : SIDE)
#define RIGHT (divided() && !pane ? middle() - 2 : right_edge())

static int mods, pointer_x = -1, pointer_y = -1; /* (-1: the pointer is elsewhere) */

static char back[32][PATH_ROOM], ahead[32][PATH_ROOM];
static int back_count, ahead_count;

/* What was done, as steps that can be made backwards: something came from
   `from` to `to`, or was made at `to` (from is ""). Making them backwards
   gives such a list again, with which it can be done once more. */
typedef struct {
    char from[PATH_ROOM], to[PATH_ROOM];
} Step;
typedef struct {
    Step *steps;
    int count, room;
    char what[24]; /* "Move", "Rename"... */
} Deed;
#define DEEDS 40
static Deed undos[DEEDS], redos[DEEDS];
static int undo_count, redo_count;

static const struct { const char *label, *path; } PLACES[] = {
    {"Documents", "~/Documents"}, {"Pictures", "~/Pictures"}, {"Music", "~/Music"}, {"Downloads", "~/Downloads"}, {"Computer", "/"}, {"Trash", "~/Trash"},
};
#define PLACE_COUNT (int)(sizeof(PLACES) / sizeof(PLACES[0]))

/* ---------------------------------------------------------------- colours files are marked with */

static const char *const TAG_NAMES[] = {"None", "Red", "Orange", "Yellow", "Green", "Blue", "Violet", "Grey"};
static const unsigned TAG_COLOURS[] = {0, 0xE0483C, 0xF08A24, 0xE8C020, 0x3FA64A, 0x3A86DC, 0x9458C8, 0x8A949E};
#define TAG_FILE home_path(".filetags") /* lines of a number and a path */
typedef struct {
    int tag;
    char path[PATH_ROOM];
} Marked;
static Marked *marked;
static int marked_count;

static void tags_load(void) {
    static u64 when;
    file_info f;
    if (file_look(TAG_FILE, &f, 1) != 0) f.changed = 0;
    if (f.changed == when && when) return;
    when = f.changed;
    marked_count = 0;
    char *text = read_all(TAG_FILE, NULL);
    int n;
    char **lines = text ? split_lines(text, &n) : NULL;
    if (lines) {
        Marked *all = realloc(marked, (size_t)(n + 1) * sizeof(Marked));
        if (all) marked = all;
        for (int i = 0; all && i < n; i++) {
            int tag = lines[i][0] - '0';
            if (tag < 1 || tag > 7 || lines[i][1] != ' ' || lines[i][2] != '/') continue;
            marked[marked_count].tag = tag;
            snprintf(marked[marked_count++].path, PATH_ROOM, "%s", lines[i] + 2);
        }
        free(lines);
    }
    free(text);
}

static void tags_save(void) {
    char *text = malloc((size_t)marked_count * (PATH_ROOM + 4) + 1);
    size_t n = 0;
    if (!text) return;
    for (int i = 0; i < marked_count; i++)
        if (marked[i].tag) n += (size_t)snprintf(text + n, PATH_ROOM + 4, "%d %s\n", marked[i].tag, marked[i].path);
    file_write(TAG_FILE, text, n);
    free(text);
}

static int tag_of(const char *path) {
    for (int i = 0; i < marked_count; i++)
        if (!strcmp(marked[i].path, path)) return marked[i].tag;
    return 0;
}

static void tag_set(const char *path, int tag) {
    for (int i = 0; i < marked_count; i++)
        if (!strcmp(marked[i].path, path)) {
            marked[i].tag = tag;
            return;
        }
    Marked *more = tag ? realloc(marked, (size_t)(marked_count + 1) * sizeof(Marked)) : NULL;
    if (!more) return;
    marked = more;
    marked[marked_count].tag = tag;
    snprintf(marked[marked_count++].path, PATH_ROOM, "%s", path);
}

/* The i'th colour that is in use, or 0. */
static int used_tag(int i) {
    for (int tag = 1; tag <= 7; tag++)
        for (int k = 0; k < marked_count; k++)
            if (marked[k].tag == tag) {
                if (!i--) return tag;
                break;
            }
    return 0;
}

/* A file or folder went elsewhere: its mark, and those in it, go along. */
static void tags_follow(const char *from, const char *to) {
    size_t n = strlen(from);
    int any = 0;
    tags_load();
    for (int i = 0; i < marked_count; i++) {
        char rest[PATH_ROOM];
        if (strncmp(marked[i].path, from, n) || (marked[i].path[n] && marked[i].path[n] != '/')) continue;
        strcpy(rest, marked[i].path + n);
        snprintf(marked[i].path, PATH_ROOM, "%s%s", to, rest);
        any = 1;
    }
    if (any) tags_save();
}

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
        {".exe", "Program"}, {".ics", "Calendar"}, {".vcf", "Contacts"}, {".docx", "Document"}, {".ora", "Drawing"}, {".xlsx", "Table"}, {".xlsm", "Table"}, {".csv", "Table"}, {".tsv", "Table"}, {".pdf", "PDF document"}, {".txt", "Text"}, {".png", "Picture"}, {".jpg", "Picture"}, {".jpeg", "Picture"}, {".gif", "Picture"},
        {".ppm", "Picture"}, {".webp", "Picture"}, {".html", "Web page"}, {".htm", "Web page"}, {".c", "C source"}, {".h", "C source"}, {".rx", "rx script"},
        {".rc", "Shell script"}, {".wav", "Sound"}, {".mp4", "Video"}, {".ttf", "Font"}, {".wad", "Doom game or levels"}, {".wad.gz", "Doom game or levels"}, {".cfg", "Settings"}, {".zip", "Archive"}, {".tar", "Archive"}, {".tar.gz", "Archive"}, {".tgz", "Archive"}, {".rdxapp", "Program to install"}, {".theme", "Theme"}, {".pem", "Certificates"},
    };
    if (e->folder) return "Folder";
    if (e->link) return e->link == TO_FOLDER ? "Link to a folder" : e->link == TO_FILE ? "Link" : "Link to nothing";
    for (int i = 0; i < (int)(sizeof(KINDS) / sizeof(KINDS[0])); i++)
        if (has_ending(e->name, KINDS[i][0])) return KINDS[i][1];
    return "File";
}

static int compare_names(const char *a, const char *b) { return text_order(a, b); }

static int before(const Entry *a, const Entry *b) {
    if (a->folder != b->folder) return a->folder; /* (folders first, whichever way) */
    if (!a->says != !b->says) return !a->says;    /* (what has the name, then what has it inside) */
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

static int searching; /* the search box has the keyboard */

static int contains(const char *text, const char *what) { return text_find(text, what) != NULL; }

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

/* The files under this folder that have what is looked for in them: the
   indexer knows (finder.h). */
#define SAID_MOST 60
static char said[2][SAID_MOST][120];

static void gather_inside(void) {
    static find_hit hits[SAID_MOST];
    size_t top = strcmp(here, "/") ? strlen(here) : 0;
    int n = strlen(query) < 2 ? 0 : find_files(query, here, hits, SAID_MOST, 500, NULL, NULL);
    for (int i = 0; i < n && count < MAX_ENTRIES; i++) {
        const char *name = hits[i].path + top + 1;
        int there = strlen(name) >= sizeof(entries[0].name);
        for (int k = 0; k < count && !there; k++) there = !strcmp(entries[k].name, name);
        file_info f;
        if (there || file_look(hits[i].path, &f, 0) != 0) continue;
        Entry *e = &entries[count++];
        memset(e, 0, sizeof(*e));
        strcpy(e->name, name);
        e->folder = f.kind == KIND_FOLDER;
        e->size = e->folder ? 0 : f.size;
        if (!hits[i].says[0]) continue;
        snprintf(said[pane][i], sizeof(said[pane][i]), "%s", hits[i].says);
        utf8_trim(said[pane][i]);
        e->says = 1 + i;
    }
}

/* What has the colour only_tag, wherever it is (`here` is / then). */
static void gather_marked(void) {
    for (int i = 0; i < marked_count && count < MAX_ENTRIES; i++) {
        file_info f;
        Entry *e = &entries[count];
        if (marked[i].tag != only_tag || strlen(marked[i].path) > sizeof(e->name) || file_look(marked[i].path, &f, 0) != 0) continue;
        if (query[0] && !contains(path_name(marked[i].path), query)) continue;
        memset(e, 0, sizeof(*e));
        strcpy(e->name, marked[i].path + 1);
        e->folder = f.kind == KIND_FOLDER;
        e->size = e->folder ? 0 : f.size;
        count++;
    }
}

static int per_row(void) {
    int n = icons ? (RIGHT - LEFT - 16) / CELL_W : 1;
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
    tags_load();
    if (only_tag) gather_marked();
    else gather("", 6);
    if (query[0] && !only_tag) gather_inside();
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

/* The system says when something changes in the folders shown (both, if
   there are two), and then they are read again: a moment later, as there
   is often more to come. */
static struct {
    char path[PATH_ROOM];
    int fd, deep, news;
} told[2] = {{"", -1, 0, 0}, {"", -1, 0, 0}};
static u64 read_at; /* when (0: nothing changed) */

static void told_look(int p, const char *path, int deep) {
    if (!strcmp(told[p].path, path) && told[p].deep >= deep) return;
    if (told[p].fd >= 0) close(told[p].fd);
    int first = !told[p].path[0];
    strcpy(told[p].path, path);
    told[p].deep = deep;
    told[p].fd = path[0] ? file_watch(path, deep) : -1;
    if (first || !path[0]) return;
    told[p].news = 1; /* (it may have been waiting behind another tab for long) */
    if (!read_at) read_at = uptime_ms() + 100;
}

static void told_both(void) {
    const View *v = views[2 * tab + !pane];
    told_look(pane, only_tag ? "" : here, query[0] != 0);
    told_look(!pane, divided() && !v->only_tag ? v->here : "", v && v->query[0]);
    int fds[2] = {told[0].fd, told[1].fd};
    gui_also(fds, 2);
}

static void told_read(void) {
    char buf[4096];
    for (int p = 0; p < 2; p++) {
        while (told[p].fd >= 0) {
            i64 got = recv_nb(told[p].fd, buf, sizeof(buf));
            if (got <= 0) break;
            told[p].news = 1;
        }
        if (told[p].news && !read_at) read_at = uptime_ms() + (query[0] ? 1000 : 200);
    }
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

static struct {
    char folder[PATH_ROOM], archive[PATH_ROOM];
} opened[24];
static int opened_count;
static int opened_at(const char *path);

static void title(void) {
    char text[40];
    int in = opened_at(here);
    if (in >= 0) snprintf(text, sizeof(text), "Files: %s%s", path_name(opened[in].archive), here + strlen(opened[in].folder));
    else snprintf(text, sizeof(text), "Files: %s", only_tag ? TAG_NAMES[only_tag] : here);
    gui_set_title(win, text);
}

static void visit(const char *where) {
    char path[PATH_ROOM];
    int colour = !strncmp(where, "tag:", 4) ? atoi(where + 4) : 0;
    snprintf(path, sizeof(path), "%s", colour ? "/" : where);
    if (chdir(path) != 0) {
        snprintf(status, sizeof(status), "Cannot open %s: %s", path, last_error());
        return;
    }
    getcwd(here, sizeof(here));
    only_tag = colour;
    if (opened_at(here) < 0) gui_session(here);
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

/* What `visit` takes to come here again. */
static const char *address(char out[PATH_ROOM]) {
    if (only_tag) snprintf(out, PATH_ROOM, "tag:%d", only_tag);
    else strcpy(out, here);
    return out;
}

static void go(const char *where) {
    char was[PATH_ROOM], is[PATH_ROOM];
    address(was);
    visit(where);
    if (!strcmp(was, address(is))) return;
    push(back, &back_count, was);
    ahead_count = 0;
}

static void go_back(void) {
    if (!back_count) return;
    char at[PATH_ROOM];
    push(ahead, &ahead_count, address(at));
    visit(back[--back_count]);
}

static void go_ahead(void) {
    if (!ahead_count) return;
    char at[PATH_ROOM];
    push(back, &back_count, address(at));
    visit(ahead[--ahead_count]);
}

static void go_up(void) {
    if (!strcmp(here, "/")) return;
    int in = opened_at(here);
    if (in >= 0 && !strcmp(here, opened[in].folder)) { /* out of an archive */
        char beside[PATH_ROOM], name[PATH_ROOM];
        strcpy(name, path_name(opened[in].archive));
        snprintf(beside, sizeof(beside), "%.*s", (int)(path_name(opened[in].archive) - opened[in].archive - 1), opened[in].archive);
        go(beside[0] ? beside : "/");
        choose_name(name);
        return;
    }
    char was[PATH_ROOM], up[PATH_ROOM];
    strcpy(was, path_name(here));
    strcpy(up, here);
    *strrchr(up, '/') = 0;
    go(up[0] ? up : "/");
    choose_name(was);
}

static void go_place(int i) {
    if (i >= PLACE_COUNT) {
        char to[8];
        snprintf(to, sizeof(to), "tag:%d", used_tag(i - PLACE_COUNT));
        go(to);
        return;
    }
    if (file_stat(home_at(PLACES[i].path), NULL, NULL) < 0) mkdir(home_at(PLACES[i].path));
    go(home_at(PLACES[i].path));
}

/* ---------------------------------------------------------------- tabs and panes */

static void view_put(View *v) { /* the one in use, to wait */
    strcpy(v->here, here), strcpy(v->query, query);
    memcpy(v->back, back, sizeof(back)), memcpy(v->ahead, ahead, sizeof(ahead));
    v->entries = entries, v->count = count, v->cursor = cursor, v->anchor = anchor, v->scroll = scroll, v->icons = icons;
    v->sort_by = sort_by, v->sort_down = sort_down, v->back_count = back_count, v->ahead_count = ahead_count, v->only_tag = only_tag;
}

static void view_take(const View *v) {
    strcpy(here, v->here), strcpy(query, v->query);
    memcpy(back, v->back, sizeof(back)), memcpy(ahead, v->ahead, sizeof(ahead));
    entries = v->entries, count = v->count, cursor = v->cursor, anchor = v->anchor, scroll = v->scroll, icons = v->icons;
    sort_by = v->sort_by, sort_down = v->sort_down, back_count = v->back_count, ahead_count = v->ahead_count, only_tag = v->only_tag;
}

static void other_pane(void) {
    view_put(views[2 * tab + pane]);
    pane = !pane;
    view_take(views[2 * tab + pane]);
}

/* A view of the same folder as the one in use. 0 if there is no memory. */
static int view_new(int slot) {
    View *v = calloc(1, sizeof(View));
    Entry *list = malloc(sizeof(Entry) * MAX_ENTRIES);
    if (!v || !list) {
        free(v), free(list);
        return 0;
    }
    view_put(v);
    memcpy(list, entries, (size_t)count * sizeof(Entry));
    v->entries = list;
    v->back_count = v->ahead_count = v->query[0] = 0;
    views[slot] = v;
    return 1;
}

static void view_free(int slot) {
    if (views[slot]) free(views[slot]->entries);
    free(views[slot]);
    views[slot] = NULL;
}

static int tab_pane[MOST_TABS]; /* the pane in use of each */

static void tab_to(int i) {
    if (i == tab || i < 0 || i >= tab_count) return;
    view_put(views[2 * tab + pane]);
    tab_pane[tab] = pane;
    tab = i;
    pane = tab_pane[i];
    view_take(views[2 * tab + pane]);
    searching = 0;
    status[0] = 0;
    load();
    title();
}

static void tab_new(const char *where) {
    if (tab_count == MOST_TABS || !view_new(2 * tab_count)) return;
    tab_pane[tab_count++] = 0;
    tab_to(tab_count - 1);
    if (where) visit(where);
}

/* 1: it was the last one. */
static int tab_close(int i) {
    if (tab_count == 1) return 1;
    if (i == tab) tab_to(i ? i - 1 : 1);
    view_free(2 * i), view_free(2 * i + 1);
    for (int k = i; k < tab_count - 1; k++) views[2 * k] = views[2 * k + 2], views[2 * k + 1] = views[2 * k + 3], tab_pane[k] = tab_pane[k + 1];
    tab_count--;
    views[2 * tab_count] = views[2 * tab_count + 1] = NULL;
    if (tab > i) tab--;
    return 0;
}

static void divide(void) {
    if (!divided()) {
        if (view_new(2 * tab + 1)) other_pane(), keep_scroll();
        return;
    }
    if (pane) { /* (the one in use stays) */
        view_put(views[2 * tab + 1]);
        View *stays = views[2 * tab + 1];
        views[2 * tab + 1] = views[2 * tab];
        views[2 * tab] = stays;
        pane = 0;
    }
    view_free(2 * tab + 1);
    keep_scroll();
}

/* ---------------------------------------------------------------- doing things */

static void deed_note(Deed *d, const char *from, const char *to) {
    if (from[0]) tags_follow(from, to);
    if (d->count == d->room) {
        Step *more = realloc(d->steps, (size_t)(d->room + 32) * sizeof(Step));
        if (!more) return;
        d->steps = more;
        d->room += 32;
    }
    snprintf(d->steps[d->count].from, PATH_ROOM, "%s", from);
    snprintf(d->steps[d->count++].to, PATH_ROOM, "%s", to);
}

/* Put a deed on a pile (which has it from now on). */
static void deed_keep(Deed pile[DEEDS], int *n, Deed d) {
    if (!d.count) {
        free(d.steps);
        return;
    }
    if (*n == DEEDS) {
        free(pile[0].steps);
        memmove(&pile[0], &pile[1], (DEEDS - 1) * sizeof(Deed));
        --*n;
    }
    pile[(*n)++] = d;
}

/* Something new was done: what was undone before cannot come back. */
static void did(Deed d, const char *what) {
    snprintf(d.what, sizeof(d.what), "%s", what);
    if (d.count)
        while (redo_count) free(redos[--redo_count].steps);
    deed_keep(undos, &undo_count, d);
}

static void did_one(const char *what, const char *from, const char *to) {
    Deed d = {0};
    deed_note(&d, from, to);
    did(d, what);
}

static int of_trash(const char *path) { return !strncmp(path, home_path("Trash/"), strlen(TRASH) + 1); }

static int step_back(const Step *s, Deed *inverse) {
    char now[PATH_ROOM];
    if (of_trash(s->to)) {
        if (trash_restore(s->to, now) != 0) return -1;
    } else if (!s->from[0] || of_trash(s->from)) {
        if (trash_put(s->to, now) != 0) return -1;
    } else {
        file_info f;
        if (file_look(s->from, &f, 0) == 0) return -1; /* (something else is there now) */
        folders_for(s->from);
        if (file_rename(s->to, s->from) != 0) return -1;
        strcpy(now, s->from);
    }
    deed_note(inverse, s->to, now);
    return 0;
}

static void undo(int again) {
    Deed *pile = again ? redos : undos;
    int *n = again ? &redo_count : &undo_count, done = 0;
    if (!*n) {
        strcpy(status, again ? "Nothing to do again" : "Nothing to undo");
        return;
    }
    Deed d = pile[--*n], inverse = {0};
    for (int again_ = 1; again_;) { /* (one may have to wait for the place another is at) */
        again_ = 0;
        for (int i = d.count - 1; i >= 0; i--)
            if (d.steps[i].to[0] && step_back(&d.steps[i], &inverse) == 0) d.steps[i].to[0] = 0, done++, again_ = 1;
    }
    memcpy(inverse.what, d.what, sizeof(d.what));
    deed_keep(again ? undos : redos, again ? &undo_count : &redo_count, inverse);
    load();
    size_t k = (size_t)snprintf(status, sizeof(status), again ? "%s: done again" : "%s: undone", d.what);
    if (done < d.count) snprintf(status + k, sizeof(status) - k, " in part, %d of %d (the rest was changed since)", done, d.count);
    free(d.steps);
}

/* Say how it went: "Moved 3 items", or what stopped the rest. */
static void report(const char *did, int done, int all, const char *why) {
    if (done == all && !why[0]) snprintf(status, sizeof(status), "%s %d item%s", did, done, done == 1 ? "" : "s");
    else snprintf(status, sizeof(status), "%s %d of %d: %s", did, done, all, why);
}

/* copying.exe does the copying and moving, several at a time if need be,
   and says what it did. */
#define JOBS 6
static struct {
    int pid, from; /* its output */
    int copy; /* 0 move, 1 copy, 2 pack, 3 take an archive apart to look into it */
    char about[PATH_ROOM]; /* (2, 3: the archive) */
    char line[2 * PATH_ROOM + 200];
    size_t len;
    Deed deed;
} jobs[JOBS];

static int jobs_run(void) {
    int n = 0;
    for (int i = 0; i < JOBS; i++) n += jobs[i].pid > 0;
    return n;
}

static void draw(void);

static void job_archive(int j, int code);
static void job_line(int j, char *line) {
    char *part[4] = {line, "", "", ""};
    for (int k = 1; k < 4 && (part[k] = strchr(part[k - 1], 31)); k++) *part[k]++ = 0;
    for (int k = 1; k < 4; k++)
        if (!part[k]) part[k] = "";
    if (line[0] == 'M' || line[0] == 'T') deed_note(&jobs[j].deed, part[1], part[2]);
    if (line[0] == 'N') deed_note(&jobs[j].deed, "", part[1]);
    if (line[0] == 'E') report(jobs[j].copy ? "Copied" : "Moved", atoi(part[1]), atoi(part[2]), part[3]);
}

/* Archives open like folders: they are taken apart into a folder of their
   own, which goes away with this window. What is changed there does not go
   back into the archive. */
#define OPENED home_path(".opened")

static int is_archive(const char *path) {
    return has_ending(path, ".zip") || has_ending(path, ".tar") || has_ending(path, ".tar.gz") || has_ending(path, ".tgz");
}

/* The archive that `path` is in, or -1. */
static int opened_at(const char *path) {
    for (int i = 0; i < opened_count; i++) {
        size_t n = strlen(opened[i].folder);
        if (!strncmp(path, opened[i].folder, n) && (!path[n] || path[n] == '/')) return i;
    }
    return -1;
}

static void opened_tidy(int own) { /* what this window took apart (own), or windows that are no more */
    char name[128], gone[32][128];
    int n = 0, here_too = getpid();
    proc_info p;
    if (chdir(OPENED) != 0) return;
    for (int i = 0; n < 32 && file_list(i, name, sizeof(name)) != -1; i++) {
        int pid = atoi(name), runs = 0;
        for (int k = 0; pid != here_too && !runs && proc_list(k, &p) == 0; k++) runs = (int)p.pid == pid;
        if (own ? pid == here_too : !runs) strcpy(gone[n++], name);
    }
    while (n--) {
        char path[PATH_ROOM];
        if (snprintf(path, sizeof(path), "%s/%s", OPENED, gone[n]) < (int)sizeof(path)) tree_delete(path);
    }
}

static void job_archive(int j, int code) {
    if (jobs[j].copy == 2) {
        if (code) snprintf(status, sizeof(status), "%s was not made: %s", path_name(jobs[j].about), jobs[j].len ? jobs[j].line : "stopped");
        else {
            snprintf(status, sizeof(status), "Packed into %s", path_name(jobs[j].about));
            did_one("Packing", "", jobs[j].about);
        }
        return;
    }
    if (code) snprintf(status, sizeof(status), "%s could not be opened: it may be damaged", path_name(jobs[j].about));
    int at = opened_at(jobs[j].deed.steps ? jobs[j].deed.steps[0].to : "");
    free(jobs[j].deed.steps);
    if (at < 0 || code) return;
    go(opened[at].folder);
    strcpy(status, "Changes in here do not go back into the archive");
}

/* Run a program in the background as job j. */
static int job_start(char **args, int kind, const char *about) {
    int j = 0, out[2];
    while (j < JOBS && jobs[j].pid > 0) j++;
    if (j == JOBS || pipe(out) != 0) return -1;
    memset(&jobs[j], 0, sizeof(jobs[j]));
    jobs[j].pid = spawn_args(args, -1, out[1], out[1]);
    close(out[1]);
    if (jobs[j].pid <= 0) {
        jobs[j].pid = 0;
        close(out[0]);
        return -1;
    }
    jobs[j].from = out[0];
    jobs[j].copy = kind;
    snprintf(jobs[j].about, PATH_ROOM, "%s", about);
    return j;
}

static void open_archive(const char *path) {
    for (int i = 0; i < opened_count; i++)
        if (!strcmp(opened[i].archive, path) && file_stat(opened[i].folder, NULL, NULL) == 1) {
            go(opened[i].folder);
            return;
        }
    if (opened_count == (int)(sizeof(opened) / sizeof(opened[0]))) {
        strcpy(status, "So many archives are open already: close this window and open it again");
        return;
    }
    char *folder = opened[opened_count].folder;
    int zip = has_ending(path, ".zip");
    if (snprintf(folder, PATH_ROOM, "%s/%d-%d/%s", OPENED, getpid(), opened_count, path_name(path)) >= PATH_ROOM - 60) return;
    strcpy(opened[opened_count].archive, path);
    folders_for(folder);
    file_set_mode(OPENED, 0700);
    mkdir(folder);
    char *unzip[] = {"/unzip.exe", "-q", "-o", (char *)path, "-d", folder, NULL}, *untar[] = {"/tar.exe", "-xf", (char *)path, "-C", folder, NULL};
    int j = job_start(zip ? unzip : untar, 3, path);
    if (j < 0) {
        snprintf(status, sizeof(status), "Could not open it: %s", last_error());
        return;
    }
    opened_count++;
    Step *s = calloc(1, sizeof(Step)); /* (which one it was) */
    if (s) strcpy(s->to, folder), jobs[j].deed.steps = s;
    snprintf(status, sizeof(status), "Opening %s...", path_name(path));
}

/* The chosen files into a zip archive beside them. */
static void pack(void) {
    int n = chosen_count(), k = 3;
    char **args = calloc((size_t)n + 5, sizeof(char *)), to[PATH_ROOM], base[128];
    if (!n || !args) return;
    snprintf(base, sizeof(base), "%s", n == 1 ? path_name(entries[cursor < 0 ? 0 : cursor].name) : strcmp(here, "/") ? path_name(here) : "Files");
    char *dot = strrchr(base, '.');
    if (n == 1 && dot && dot != base && !entries[cursor < 0 ? 0 : cursor].folder) *dot = 0;
    if (snprintf(to, sizeof(to), "%s/%s.zip", strcmp(here, "/") ? here : "", base) >= (int)sizeof(to)) return;
    path_make_free(to);
    args[0] = "/zip.exe", args[1] = "-q", args[2] = to;
    for (int i = 0; i < count; i++)
        if (entries[i].chosen) args[k++] = entries[i].name;
    chdir(here);
    snprintf(status, sizeof(status), job_start(args, 2, to) < 0 ? "Could not make %s" : "Packing into %s...", path_name(to));
    free(args);
}

/* What they said meanwhile. 1: something is new. */
static int jobs_look(void) {
    int news = 0;
    for (int j = 0; j < JOBS; j++) {
        pollfd p = {jobs[j].from, POLLIN, 0};
        char more[4096];
        while (jobs[j].pid > 0 && poll(&p, 1, 0) > 0) {
            i64 n = read(jobs[j].from, more, sizeof(more));
            for (i64 i = 0; i < n; i++) {
                if (more[i] != '\n') {
                    if (jobs[j].len < sizeof(jobs[j].line) - 1) jobs[j].line[jobs[j].len++] = more[i];
                    continue;
                }
                jobs[j].line[jobs[j].len] = 0;
                jobs[j].len = 0;
                job_line(j, jobs[j].line);
            }
            if (n > 0) continue;
            close(jobs[j].from);
            int code = wait(jobs[j].pid);
            jobs[j].pid = 0;
            if (jobs[j].copy > 1) {
                job_archive(j, code);
                news = 1;
                continue;
            }
            did(jobs[j].deed, jobs[j].copy ? "Copying" : "Moving");
            news = 1;
        }
    }
    if (news) load();
    if (news && divided()) other_pane(), load(), other_pane();
    return news;
}

/* Copy or move files (paths on lines of `list`) into a folder. */
static void bring(char *list, const char *folder, int copy) {
    if (!copy && !strcmp(folder, TRASH)) { /* (that is done at once) */
        int done = 0, all = 0;
        char to[PATH_ROOM];
        Deed d = {0};
        for (char *line = list; line && *line;) {
            char *end = strchr(line, '\n');
            if (end) *end = 0;
            all++;
            if (of_trash(line)) done++;
            else if (trash_put(line, to) == 0) {
                deed_note(&d, line, to);
                done++;
            }
            line = end ? end + 1 : NULL;
        }
        report("Moved", done, all, done < all ? last_error() : "");
        did(d, "Moving to the Trash");
        load();
        return;
    }
    int j = 0, in[2], out[2];
    while (j < JOBS && jobs[j].pid > 0) j++;
    if (j == JOBS) {
        strcpy(status, "So much is being copied already: wait for some of it");
        return;
    }
    if (pipe(in) != 0) return;
    if (pipe(out) != 0) {
        close(in[0]), close(in[1]);
        return;
    }
    char *args[] = {"/copying.exe", copy ? NULL : "--move", NULL};
    memset(&jobs[j], 0, sizeof(jobs[j]));
    jobs[j].pid = spawn_args(args, in[0], out[1], -1);
    close(in[0]), close(out[1]);
    if (jobs[j].pid <= 0) {
        jobs[j].pid = 0;
        snprintf(status, sizeof(status), "Could not start copying: %s", last_error());
        close(in[1]), close(out[0]);
        return;
    }
    jobs[j].copy = copy;
    jobs[j].from = out[0];
    fd_write(in[1], folder, strlen(folder));
    fd_write(in[1], "\n", 1);
    fd_write(in[1], list, strlen(list));
    close(in[1]);
    strcpy(status, copy ? "Copying..." : "Moving...");
    pollfd p = {out[0], POLLIN, 0};
    for (int i = 0; i < 6 && jobs[j].pid > 0; i++) { /* (a small job is done before anybody could look away) */
        if (poll(&p, 1, 50) > 0) jobs_look();
        else break;
    }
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
        canvas c;
        char to[PATH_ROOM];
        if (gui_clipboard_picture(&c)) { /* a picture: a file of it */
            snprintf(to, sizeof(to), "%s/Picture.png", strcmp(here, "/") ? here : "");
            path_make_free(to);
            if (png_save(to, &c, 0, 0, c.width, c.height) == 0) did_one("The new picture", "", to), load();
            else snprintf(status, sizeof(status), "Could not save the picture: %s", last_error());
            free(c.pixels);
        } else {
            strcpy(status, "There are no files on the clipboard");
        }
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
    if (undo_count && undos[undo_count - 1].count == n) snprintf(status, sizeof(status), "%d item%s in the Trash (Ctrl+Z brings %s back)", n, n == 1 ? "" : "s", n == 1 ? "it" : "them");
}

static void restore(void) {
    int done = 0, all = chosen_count();
    for (int i = 0; i < count; i++) {
        char path[PATH_ROOM];
        path_of(&entries[i], path);
        if (entries[i].chosen) done += trash_restore(path, NULL) == 0;
    }
    load();
    report("Put back", done, all, done < all ? last_error() : "");
}

static void delete_for_good(void) {
    int done = 0, all = chosen_count();
    for (int i = 0; i < count; i++) {
        char path[PATH_ROOM];
        path_of(&entries[i], path);
        if (entries[i].chosen) done += tree_delete(path) == 0;
    }
    load();
    report("Deleted", done, all, done < all ? last_error() : "");
}

static void open_path(const char *path) {
    int kind = file_stat(path, NULL, NULL);
    if (kind == 1) {
        go(path);
        return;
    }
    if (kind == 0 && is_archive(path)) {
        open_archive(path);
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

enum { NO_BOX, BOX_RENAME, BOX_NEW_FOLDER, BOX_NEW_FILE, BOX_DELETE, BOX_EMPTY, BOX_ABOUT, BOX_RENAME_ALL };
static int box;
static char box_text[100], box_lines[9][72];
static char rights_of[PATH_ROOM]; /* in the box "About": whose rights are shown ("": none) */
static file_info rights;
static int box_cursor, box_line_count;

#define BOX_W 420
#define RIGHTS_Y (52 + box_line_count * 20) /* (from the top of the box) */
#define RIGHTS_X 150
#define BOX_H (box == BOX_ABOUT ? 70 + box_line_count * 20 + 40 + (rights_of[0] ? 100 : 0) : box == BOX_RENAME_ALL ? 206 : 140)

/* The name number `n` of `all` gets, by the pattern in the box. Its ending
   stays if the pattern has none. */
static void new_name(const char *old, int n, int all, char *out, size_t max) {
    const char *dot = strrchr(old, '.');
    int base = dot && dot != old ? (int)(dot - old) : (int)strlen(old), wide = all > 99 ? 3 : all > 9 ? 2 : 1;
    size_t at = 0;
    out[0] = 0;
    for (const char *p = box_text; *p && at < max - 1; p++) {
        if (*p == '#') at += (size_t)snprintf(out + at, max - at, "%0*d", wide, n);
        else if (*p == '*') at += (size_t)snprintf(out + at, max - at, "%.*s", base, old);
        else out[at++] = *p, out[at] = 0;
        if (at >= max) at = max - 1;
    }
    if (!strrchr(box_text, '.') && old[base] && at < max - 1) snprintf(out + at, max - at, "%s", old + base);
}

static void rename_all(void) {
    static const char SPARE[] = ".renaming-";
    char path[PATH_ROOM], to[PATH_ROOM], name[128];
    int n = 0, all = chosen_count(), bad = 0;
    file_info f;
    if (!strchr(box_text, '#') && !strchr(box_text, '*')) bad = 1;
    for (int i = 0; i < count && !bad; i++) { /* first, whether all of the names are free */
        if (!entries[i].chosen) continue;
        new_name(path_name(entries[i].name), ++n, all, name, sizeof(name));
        path_of(&entries[i], path);
        snprintf(to, sizeof(to), "%.*s%s", (int)(path_name(path) - path), path, name);
        for (int k = 0, m = 0; k < count && !bad; k++) {
            char other[128];
            if (!entries[k].chosen) continue;
            new_name(path_name(entries[k].name), ++m, all, other, sizeof(other));
            if (k != i && !strcmp(other, name)) bad = 2;
        }
        if (file_look(to, &f, 0) != 0) continue;
        int own = 0;
        for (int k = 0; k < count; k++) own |= entries[k].chosen && !strcmp(path_name(entries[k].name), name);
        if (!own) bad = 3;
    }
    if (bad) {
        strcpy(status, bad == 1 ? "The pattern needs a # or a *, or all would have the same name" : bad == 2 ? "Two of them would have the same name" : "One of these names is there already");
        return;
    }
    Deed d = {0};
    int done = 0;
    for (int turn = 0; turn < 2; turn++) { /* (all to spare names first: one may get the name another has now) */
        n = 0;
        for (int i = 0; i < count; i++) {
            if (!entries[i].chosen) continue;
            char spare[PATH_ROOM];
            new_name(path_name(entries[i].name), ++n, all, name, sizeof(name));
            path_of(&entries[i], path);
            int folder = (int)(path_name(path) - path);
            if (snprintf(to, sizeof(to), "%.*s%s", folder, path, name) >= (int)sizeof(to) || snprintf(spare, sizeof(spare), "%.*s%s%d", folder, path, SPARE, n) >= (int)sizeof(spare)) continue;
            if (!turn) file_rename(path, spare);
            else if (file_rename(spare, to) == 0) deed_note(&d, path, to), done++;
            else file_rename(spare, path);
        }
    }
    report("Renamed", done, all, done < all ? last_error() : "");
    did(d, "Renaming");
    choose_none();
    load();
}

static void open_box(int which) {
    if (which == BOX_RENAME && chosen_count() > 1) which = BOX_RENAME_ALL;
    box = which;
    box_text[0] = 0;
    if (which == BOX_RENAME_ALL) strcpy(box_text, "* #");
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
    if (which == BOX_RENAME_ALL) {
        if (!box_text[0] || strchr(box_text, '/')) strcpy(status, "A name cannot be empty or have a / in it");
        else rename_all();
        return;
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
        file_info there;
        if (file_look(path, &there, 0) == 0) {
            snprintf(status, sizeof(status), "%s is there already", box_text);
            return;
        }
        if (file_rename(old, path) != 0) {
            snprintf(status, sizeof(status), "Could not rename it: %s", last_error());
            return;
        }
        did_one("Renaming", old, path);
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
        did_one("Making it", "", path);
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
    did_one("Making a link", "", place);
    load();
    choose_name(path_name(place));
    snprintf(status, sizeof(status), "%s leads to it", path_name(place));
}

/* ---- the right-click menu ---- */

enum { DO_NOTHING, DO_OPEN, DO_EDIT, DO_WITH, DO_CUT, DO_COPY, DO_PASTE, DO_RENAME, DO_DESKTOP, DO_TRASH, DO_RESTORE, DO_DELETE, DO_EMPTY,
       DO_NEW_FOLDER, DO_NEW_FILE, DO_ALL, DO_LINK, DO_TERMINAL, DO_HIDDEN, DO_ABOUT, DO_UNDO, DO_REDO, DO_TAB, DO_MARK, DO_PACK };

static int menu_open, menu_x, menu_y, menu_count, menu_hover = -1;
static struct { const char *label; int what; } menu[18];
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
        if (n == 1 && entries[cursor < 0 ? 0 : cursor].folder && tab_count < MOST_TABS) item("Open in a new tab", DO_TAB);
        item("Cut", DO_CUT);
        item("Copy", DO_COPY);
        if (n == 1) {
            item("Rename...", DO_RENAME);
            item("Make a link", DO_LINK);
            item("Put on the desktop", DO_DESKTOP);
        } else item("Rename them all...", DO_RENAME);
        item("Mark with a colour...", DO_MARK);
        item("Pack into a zip archive", DO_PACK);
        item("Move to the Trash", DO_TRASH);
    } else {
        item("New folder...", DO_NEW_FOLDER);
        item("New text file...", DO_NEW_FILE);
        if (clip_has_files()) item("Paste", DO_PASTE);
        if (undo_count) item("Undo", DO_UNDO);
        if (redo_count) item("Do it again", DO_REDO);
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
static int with_pending, mark_pending;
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

static void mark(void) {
    gui_menu_item items[8] = {0};
    char path[PATH_ROOM];
    mark_pending = 0;
    if (cursor < 0 || cursor >= count) return;
    path_of(&entries[cursor], path);
    for (int i = 0; i < 8; i++) items[i].label = TAG_NAMES[(i + 1) % 8], items[i].keys = tag_of(path) == (i + 1) % 8 ? "now" : NULL;
    draw();
    int chosen = gui_menu(win, menu_x, menu_y, items, 8);
    if (chosen < 0) return;
    tags_load();
    for (int i = 0; i < count; i++)
        if (entries[i].chosen) path_of(&entries[i], path), tag_set(path, (chosen + 1) % 8);
    tags_save();
    if (only_tag) load();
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
    case DO_TAB: path_of(&entries[cursor], path), tab_new(path); break;
    case DO_MARK: mark_pending = 1; break;
    case DO_PACK: pack(); break;
    case DO_UNDO: undo(0); break;
    case DO_REDO: undo(1); break;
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

/* A picture file, at most this large; pixels stays NULL if it is none. */
static void picture_small(const char *path, int most_w, int most_h, int most_mb, canvas *result) {
    i64 bytes = 0;
    if (file_stat(path, &bytes, NULL) != 0 || bytes > (i64)most_mb << 20) return;
    size_t len;
    char *data = read_all(path, &len), error[96];
    image img;
    if (data && image_decode((unsigned char *)data, len, &img, error) == 0) {
        int w = most_w, h = img.height * most_w / (img.width ? img.width : 1);
        if (h > most_h) {
            h = most_h;
            w = img.width * most_h / img.height;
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
            *result = out;
        }
        image_free(&img);
    }
    free(data);
}

static void small_make(const char *path, u64 modified) {
    int k = small_count < SMALL_MAX ? small_count++ : small_next++ % SMALL_MAX;
    canvas made = {0};
    free(small[k].pixels);
    memset(&small[k], 0, sizeof(small[k]));
    strcpy(small[k].path, path);
    small[k].modified = modified;
    picture_small(path, SMALL_W, SMALL_H, 6, &made);
    small[k].pixels = made.pixels;
    small[k].w = made.width;
    small[k].h = made.height;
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
    *w = icons ? CELL_W : RIGHT - LEFT - 10;
    *h = icons ? CELL_H : ROW;
    *x = LEFT + (icons ? 6 + i % per_row() * CELL_W : 0);
    *y = list_top() + row * *h;
    return row >= 0 && *y + (icons ? 0 : *h) <= H - STATUS;
}

static int item_at(int px, int py) {
    if (px < LEFT || px >= RIGHT || py < list_top() || py >= H - STATUS) return -1;
    for (int i = scroll * per_row(); i < count; i++) {
        int x, y, w, h;
        if (!item_rect(i, &x, &y, &w, &h)) break;
        if (px >= x && px < x + w && py >= y && py < y + h) return i;
    }
    return -1;
}

/* A place, or (from PLACE_COUNT on) a colour in use. */
static int place_at(int px, int py) {
    int i = (py - TOP - 34) / 30;
    if (px < 0 || px >= SIDE || py < TOP + 34 || py >= H - STATUS) return -1;
    if (i < PLACE_COUNT) return i;
    i = (py - TOP - 34 - 8) / 30;
    return i >= PLACE_COUNT && used_tag(i - PLACE_COUNT) ? i : -1;
}

/* Where dragged files would go: a folder's entry, or a place. */
static int drop_target(char *out) {
    int i = item_at(pointer_x, pointer_y), p = place_at(pointer_x, pointer_y);
    if (pointer_x < 0) return 0; /* (outside the window) */
    if (p >= PLACE_COUNT) return 0;
    if (p >= 0) {
        strcpy(out, home_at(PLACES[p].path));
        return 1;
    }
    if (i >= 0 && entries[i].folder && !entries[i].chosen) {
        path_of(&entries[i], out);
        return 1;
    }
    if (divided() && pointer_x >= SIDE && pointer_x < right_edge() && pointer_y >= list_top() && pointer_y < H - STATUS && (pointer_x < LEFT || pointer_x >= RIGHT)) {
        other_pane(); /* the folder on the other side, or one in it */
        i = item_at(pointer_x, pointer_y);
        int good = !only_tag;
        if (i >= 0 && entries[i].folder) path_of(&entries[i], out), good = 1;
        else strcpy(out, here);
        other_pane();
        return good;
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
    int y = (BAR - 28) / 2, lit = pointer_y < BAR && pointer_x >= x && pointer_x < x + 28;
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
static int halves_x(void) { return search_x() - VIEW_W - 78; } /* two buttons: two folders, side view */
static int view_x(void) { return search_x() - VIEW_W - 8; }
static int dates(void) { return RIGHT - LEFT >= 410; }
static int kind_w(void) { return RIGHT - LEFT < 610 ? 0 : 120; } /* (in a narrow window the names need the room) */
static int col_size(void) { return RIGHT - (dates() ? 270 : 100) - kind_w(); }

/* The parts of the path in the top bar: where part k is; 0 past the last. */
static int crumb(int k, int *x, int *w, char *path) {
    *x = 144;
    strcpy(path, "/");
    *w = text_w("Computer") + 12;
    if (k == 0) return 1;
    char shown[2 * PATH_ROOM];
    int in = opened_at(here);
    size_t outside = in >= 0 ? strlen(opened[in].archive) : 0;
    if (in >= 0) snprintf(shown, sizeof(shown), "%s%s", opened[in].archive, here + strlen(opened[in].folder));
    else strcpy(shown, here);
    const char *p = shown + 1;
    for (int i = 1; *p; i++) {
        const char *end = strchr(p, '/');
        int n = end ? (int)(end - p) : (int)strlen(p);
        *x += *w + 14;
        char part[PATH_ROOM];
        snprintf(part, (size_t)n + 1, "%s", p);
        *w = text_w(part) + 12;
        if (i == k) {
            size_t whole = (size_t)(p - shown + n);
            if (in >= 0 && whole >= outside) snprintf(path, PATH_ROOM, "%s%.*s", opened[in].folder, (int)(whole - outside), shown + outside);
            else snprintf(path, PATH_ROOM, "%.*s", (int)whole, shown);
            return *x + *w < halves_x();
        }
        if (!end) break;
        p = end + 1;
    }
    return 0;
}

static void draw_box(void) {
    int x = (W - BOX_W) / 2, y = (H - BOX_H) / 2;
    ui_card(c, x, y, BOX_W, BOX_H);
    static const char *TITLES[] = {"", "Rename", "New folder", "New text file", "Delete for good?", "Empty the Trash?", "About", "Rename them all"};
    ui_text(c, x + 18, y + 14, TITLES[box], 15, 1, UI_BLUE);
    const char *yes = box == BOX_RENAME || box == BOX_RENAME_ALL ? "Rename" : box == BOX_DELETE || box == BOX_EMPTY ? "Delete" : box == BOX_ABOUT ? "OK" : "Make";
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
        if (box == BOX_RENAME_ALL) {
            char name[128], line[300];
            int number = 0;
            text_in(x + 18, y + 80, "# is a number, * the old name", BOX_W - 36, UI_FAINT);
            for (int i = 0; i < count && number < 3; i++) {
                if (!entries[i].chosen) continue;
                new_name(path_name(entries[i].name), ++number, chosen_count(), name, sizeof(name));
                snprintf(line, sizeof(line), "%s   becomes   %s", path_name(entries[i].name), name);
                text_in(x + 18, y + 82 + number * 19, line, BOX_W - 36, UI_INK);
            }
        }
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
    } else if (p >= PLACE_COUNT) {
        snprintf(text, sizeof(text), "Everything marked %s", TAG_NAMES[used_tag(p - PLACE_COUNT)]);
    } else if (p >= 0) {
        snprintf(text, sizeof(text), "%s", !strcmp(home_at(PLACES[p].path), "/") ? "Every file and folder" : !strcmp(home_at(PLACES[p].path), TRASH) ? "What was deleted; it can be put back" : home_at(PLACES[p].path));
    } else if (pointer_x >= 0 && pointer_y < BAR && pointer_x < 136) {
        snprintf(text, sizeof(text), "%s", pointer_x < 40 ? "Back (Alt+Left)" : pointer_x < 74 ? "Forward (Alt+Right)" : "The folder this one is in (Backspace)");
    } else if (pointer_x >= halves_x() && pointer_y < BAR && pointer_x < view_x()) {
        snprintf(text, sizeof(text), "%s", pointer_x < halves_x() + 34 ? "Two folders beside each other (F3)" : "Show what is in the chosen file (Alt+P)");
    } else if (pointer_x >= 0 && pointer_y < BAR && pointer_x >= view_x() && pointer_x < search_x()) {
        snprintf(text, sizeof(text), "%s", icons ? "Show a list with sizes and dates" : "Show big icons, and pictures of pictures");
    }
    if (text[0]) ui_tip(c, pointer_x, pointer_y, text);
}

static int count_inside(const char *path, int is_folder, void *arg) {
    (void)path, (void)is_folder;
    ++*(int *)arg;
    return 0;
}

static void draw_dot(int x, int y, int size, int tag) {
    ui_box(c, x, y, size, size, size / 2, TAG_COLOURS[tag], TAG_COLOURS[tag]);
}

static int tab_w(void) {
    int w = (W - 40) / tab_count;
    return w > 180 ? 180 : w;
}

static void draw_tabs(void) {
    ui_surface(c, 0, BAR, W, TABS, 0, 0xDCE6F1, 0xCFDCEA);
    int w = tab_w();
    for (int i = 0; i < tab_count; i++) {
        int x = 4 + i * w, over = pointer_y >= BAR && pointer_y < TOP && pointer_x >= x && pointer_x < x + w;
        const char *path = i == tab ? here : views[2 * i + tab_pane[i]]->here;
        int colour = i == tab ? only_tag : views[2 * i + tab_pane[i]]->only_tag;
        if (i == tab || over) ui_box(c, x, BAR + 3, w - 3, TABS - 3, 3, i == tab ? UI_PAPER : UI_PANEL, i == tab ? UI_PAPER : UI_PANEL);
        text_in(x + 10, BAR + 8, colour ? TAG_NAMES[colour] : strcmp(path, "/") ? path_name(path) : "Computer", w - 38, i == tab ? UI_INK : UI_FAINT);
        if (i == tab || over)
            for (int k = 0; k < 7; k++) fill_rect(c, x + w - 20 + k, BAR + 13 + k, 2, 1, UI_FAINT), fill_rect(c, x + w - 14 - k, BAR + 13 + k, 2, 1, UI_FAINT);
    }
    int x = 4 + tab_count * w + 6;
    fill_rect(c, x + 5, BAR + 10, 2, 12, UI_INK), fill_rect(c, x, BAR + 15, 12, 2, UI_INK);
}

/* What was chosen, larger, or its first lines. */
static void draw_side_view(void) {
    static char of[PATH_ROOM];
    static u64 of_when;
    static canvas shown;
    static char *text;
    static int inside;
    int x = right_edge(), room = SIDE_VIEW_W - 28, one = -1, y = TOP + 14;
    ui_box(c, x, TOP, SIDE_VIEW_W, H - TOP - STATUS, 0, UI_PANEL, UI_PANEL);
    fill_rect(c, x, TOP, 1, H - TOP - STATUS, UI_RULE);
    for (int i = 0; i < count; i++)
        if (entries[i].chosen) one = one == -1 ? i : -2;
    x += 14;
    if (one < 0) {
        ui_text(c, x, y, one == -2 ? "Several are chosen" : "Choose a file to see it here", UI_SIZE, 0, UI_FAINT);
        return;
    }
    const Entry *e = &entries[one];
    char path[PATH_ROOM], line[80];
    path_of(e, path);
    if (strcmp(path, of) || e->modified != of_when) {
        strcpy(of, path);
        of_when = e->modified;
        free(shown.pixels), free(text);
        shown.pixels = NULL, text = NULL, inside = 0;
        if (e->folder) folder_each(path, count_inside, &inside);
        else if (is_picture(e)) picture_small(path, SIDE_VIEW_W - 34, 240, 24, &shown);
        else {
            int fd = open(path, OPEN_READ), zeros = 0;
            i64 n = 0;
            text = malloc(4097);
            if (fd >= 0 && text) n = read(fd, text, 4096);
            if (fd >= 0) close(fd);
            for (i64 i = 0; i < n; i++) zeros += !text[i] || ((unsigned char)text[i] < 9);
            if (text) text[n > 0 ? n : 0] = 0;
            if (zeros || n <= 0) free(text), text = NULL;
        }
    }
    ui_text_fit(c, x, y, room, path_name(e->name), UI_SIZE, 1, UI_INK);
    y += 28;
    if (shown.pixels) {
        blit(c, x + (room - shown.width) / 2, y, &shown, 0, 0, shown.width, shown.height);
        y += shown.height + 10;
    } else if (text) {
        ui_box(c, x - 4, y, room + 8, H - STATUS - y - 10, 3, UI_PAPER, UI_PAPER);
        y += 6;
        for (const char *p = text; *p && y < H - STATUS - 28; y += 16) {
            const char *end = strchr(p, '\n');
            size_t n = end ? (size_t)(end - p) : strlen(p), k = n;
            if (k > sizeof(line) - 1) k = sizeof(line) - 1;
            while (k < n && k && ((unsigned char)p[k] & 0xC0) == 0x80) k--; /* (no half letters) */
            memcpy(line, p, k), line[k] = 0;
            for (size_t i = 0; i < k; i++)
                if (line[i] == '\t' || line[i] == '\r') line[i] = ' ';
            ui_text_fit(c, x, y, room, line, 12, 0, UI_INK);
            p = end ? end + 1 : p + n;
        }
        return;
    } else {
        draw_icon(x + (room - 96) / 2, y + 10, 96, e);
        y += 126;
    }
    ui_text_fit(c, x, y, room, kind_of(e), UI_SIZE, 0, UI_FAINT);
    if (e->folder) snprintf(line, sizeof(line), "%d thing%s in it", inside, inside == 1 ? "" : "s");
    else size_text(line, sizeof(line), e->size);
    ui_text_fit(c, x, y + 20, room, line, UI_SIZE, 0, UI_FAINT);
}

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

/* The entries of the view in use. */
static void draw_list(const char *onto) {
    char text[160], path[PATH_ROOM];
    int over = menu_open || box || band || carrying ? -1 : item_at(pointer_x, pointer_y);
    if (!icons) {
        ui_surface(c, LEFT, TOP, RIGHT - LEFT, HEAD, 0, 0xFFFFFF, 0xF1F5FA);
        ui_box(c, LEFT, TOP + HEAD - 1, RIGHT - LEFT, 1, 0, UI_RULE, UI_RULE);
        const char *names[] = {"Name", "Size", "Kind", "Changed"};
        int at[] = {LEFT + 38, col_size(), col_size() + 84, col_size() + 84 + kind_w()};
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
            int n = text_w(name), mark = tag_of(path);
            if (mark) draw_dot(x + w - 22, y + 8, 12, mark);
            text_in(n < w - 12 ? x + (w - n) / 2 : x + 6, y + 76, name, w - 12, UI_INK);
            continue;
        }
        int mark = tag_of(path);
        draw_icon(x + 11, y + 2, 20, e);
        if (mark) draw_dot(col_size() - 28, y + 7, 10, mark);
        text_in(x + 38, y + 4, e->name, col_size() - x - (mark ? 70 : 54), UI_INK);
        if (e->says && kind_w()) { /* (the words themselves instead of its kind and date) */
            size_text(text, sizeof(text), e->size);
            text_in(col_size(), y + 4, text, 76, UI_FAINT);
            text_in(col_size() + 84, y + 4, said[pane][e->says - 1], x + w - col_size() - 92, UI_FAINT);
            continue;
        }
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
    if (!count) text_in(LEFT + 24, list_top() + 16, query[0] ? "Nothing found" : in_trash() ? "The Trash is empty" : "This folder is empty", 300, UI_FAINT);
    ui_scrollbar(c, RIGHT - 10, list_top(), 10, H - STATUS - list_top(), scroll, rows_shown(), rows_all());
    if (band) {
        int x = band_x < pointer_x ? band_x : pointer_x, y = band_y < pointer_y ? band_y : pointer_y;
        int w = apart(pointer_x, band_x) + 1, h = apart(pointer_y, band_y) + 1;
        ui_box(c, x, y, w, h, 0, ui_accent(0xB05AA0E0), ui_accent(0xB05AA0E0));
        ui_edge(c, x, y, w, h, 0, 0x3C7FB1);
    }
}

static void draw(void) {
    char text[160], path[PATH_ROOM], onto[PATH_ROOM] = "";
    c = &win->pixels;
    fill_rect(c, 0, 0, W, H, ui_theme(0xFFFFFF));
    if (carrying) drop_target(onto);
    draw_list(onto);
    if (divided()) {
        int inside = band, x = LEFT, w = RIGHT - LEFT;
        band = 0;
        other_pane();
        draw_list(onto);
        other_pane();
        band = inside;
        ui_box(c, middle() - 2, TOP, 4, H - TOP - STATUS, 0, UI_PANEL, UI_PANEL);
        fill_rect(c, x, TOP, w, 2, UI_BLUE); /* (this is the one the keys are for) */
    }
    if (right_edge() < W) draw_side_view();
    /* The places. */
    ui_box(c, 0, TOP, SIDE, H - TOP - STATUS, 0, UI_PANEL, UI_PANEL);
    ui_box(c, SIDE - 1, TOP, 1, H - TOP - STATUS, 0, UI_RULE, UI_RULE);
    ui_text(c, 14, TOP + 11, "Places", UI_SIZE, 1, UI_BLUE);
    int over_place = menu_open || box ? -1 : place_at(pointer_x, pointer_y);
    for (int i = 0; i < PLACE_COUNT; i++) {
        int y = TOP + 34 + i * 30, target = onto[0] && !strcmp(onto, home_at(PLACES[i].path)), on = !only_tag && !strcmp(here, home_at(PLACES[i].path));
        if (target) ui_box(c, 5, y, SIDE - 11, 28, 3, TARGET, TARGET);
        else if (on || i == over_place) ui_pick(c, 5, y, SIDE - 11, 28, on);
        ui_icon(c, 12, y + 4, 20, ui_icon_for_file(home_at(PLACES[i].path), 1));
        text_in(40, y + 6, PLACES[i].label, SIDE - 50, UI_INK);
    }
    for (int i = 0, n; (n = used_tag(i)); i++) {
        int y = TOP + 34 + (PLACE_COUNT + i) * 30 + 8;
        if (only_tag == n || PLACE_COUNT + i == over_place) ui_pick(c, 5, y, SIDE - 11, 28, only_tag == n);
        draw_dot(16, y + 8, 12, n);
        text_in(40, y + 6, TAG_NAMES[n], SIDE - 50, UI_INK);
    }
    draw_details(); /* (over the last row and the last place, which may be cut) */
    if (tab_count > 1) draw_tabs();

    /* The top bar: back, forward, up, where this is, how it is shown, search. */
    ui_toolbar(c, 0, 0, W, BAR);
    arrow_button(8, 1, back_count > 0);
    arrow_button(42, 0, ahead_count > 0);
    ui_button(c, 78, 8, 40, BAR - 16, "Up", !strcmp(here, "/") ? UI_OFF : pointer_x >= 0 && pointer_y < BAR && pointer_x >= 78 && pointer_x < 118 ? UI_LIT : 0);
    ui_surface(c, 126, 8, halves_x() - 134, BAR - 16, 3, 0xFFFFFF, 0xFFFFFF);
    ui_edge(c, 126, 8, halves_x() - 134, BAR - 16, 3, 0x9FB2C8);
    int x, w;
    for (int k = 0; crumb(k, &x, &w, path); k++) {
        if (pointer_x >= 0 && pointer_y < BAR && pointer_x >= x && pointer_x < x + w && !menu_open && !box) ui_pick(c, x, 10, w, BAR - 20, 0);
        for (int i = 0; i < 4 && k; i++) fill_rect(c, x - 9 + i, BAR / 2 - 4 + i, 1, 8 - 2 * i, ui_theme(0x7E8FA5));
        ui_text(c, x + 6, 13, k ? path_name(path) : "Computer", UI_SIZE, 0, !strcmp(path, here) ? UI_INK : UI_BLUE);
    }
    ui_button(c, view_x(), 8, VIEW_W, BAR - 16, icons ? "List" : "Icons", pointer_x >= 0 && pointer_y < BAR && pointer_x >= view_x() && pointer_x < view_x() + VIEW_W ? UI_LIT : 0);
    ui_field(c, search_x(), 8, SEARCH_W, BAR - 16, query, searching ? (int)strlen(query) : -1, W < 560 ? "Search" : "Search this folder");
    if (!query[0]) ui_icon(c, search_x() + SEARCH_W - 22, 13, 16, ICON_SEARCH);

    for (int i = 0; i < 2; i++) {
        int bx = halves_x() + i * 36, on = i ? side_view : divided(), over_it = pointer_x >= bx && pointer_x < bx + 32 && pointer_y >= 0 && pointer_y < BAR;
        ui_button(c, bx, 8, 32, BAR - 16, "", on ? UI_ON : over_it ? UI_LIT : 0);
        unsigned ink = on ? 0xFFFFFF : UI_INK;
        for (int k = 0; k < 2; k++) fill_rect(c, bx + 8, 15 + k * 11, 16, 1, ink), fill_rect(c, bx + 8 + k * 15, 15, 1, 12, ink);
        if (i) fill_rect(c, bx + 18, 15, 6, 12, ink);
        else fill_rect(c, bx + 15, 15, 2, 12, ink);
    }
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
    if (key == CTRL('U')) text[0] = 0, *at = 0;
    else text_edit(text, (size_t)max, at, key);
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
        unsigned first;
        utf8_get(path_name(entries[i].name), -1, &first);
        if (utf8_lower(first) == utf8_lower((unsigned)key)) {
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
        else if (box <= BOX_NEW_FILE || box == BOX_RENAME_ALL) edit_text(box_text, &box_cursor, (int)sizeof(box_text), k);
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
    if (k == '\t' && ctrl) tab_to((tab + (mods & MOD_SHIFT ? tab_count - 1 : 1)) % tab_count);
    else if (k == '\t' && divided()) other_pane(), title();
    else if (k == KEY_F1 + 2) divide();
    else if ((mods & MOD_ALT) && (k == 'p' || k == 'P')) side_view = !side_view, gui_setting_set("files_side", side_view ? "1" : NULL), keep_scroll();
    else if ((mods & MOD_ALT) && k == KEY_LEFT) go_back();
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
    else if (k == ('z' & 31)) undo(0);
    else if (k == ('y' & 31)) undo(1);
    else if (k == ('f' & 31)) searching = 1;
    else if (k == ('w' & 31)) return tab_close(tab);
    else if (k == ('t' & 31)) tab_new(NULL);
    else if (k != ' ' && key_types(k) && count) type_ahead(k);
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
    if (y >= BAR && y < TOP) { /* the tabs */
        int w = tab_w(), i = (x - 4) / w;
        if (x < 4) return;
        if (i >= tab_count) {
            if (x < 4 + tab_count * w + 24) tab_new(NULL);
        } else if (x >= 4 + (i + 1) * w - 24) tab_close(i);
        else tab_to(i);
        return;
    }
    if (y < BAR) {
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
        } else if (x >= halves_x()) {
            if (x < halves_x() + 34) divide();
            else side_view = !side_view, gui_setting_set("files_side", side_view ? "1" : NULL), keep_scroll();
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
    if (x >= right_edge()) return;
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
    if (pressed && divided() && !box && !menu_open && x >= SIDE && x < right_edge() && y >= TOP && y < H - STATUS && (x < LEFT || x >= RIGHT)) {
        other_pane();
        title();
    }
    if (pressed & MOUSE_MIDDLE) {
        int i = item_at(x, y);
        if (box || menu_open) return;
        if (y >= BAR && y < TOP && x >= 4 && (x - 4) / tab_w() < tab_count) tab_close((x - 4) / tab_w());
        else if (i >= 0 && entries[i].folder) {
            char path[PATH_ROOM];
            path_of(&entries[i], path);
            tab_new(path);
        }
        return;
    }
    if (pressed & MOUSE_RIGHT) {
        if (box) return;
        menu_open = 0;
        int i = item_at(x, y);
        if (x < LEFT || x >= RIGHT || y < list_top()) return;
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
    if (box) return;
    if (divided() && x >= SIDE && x < right_edge() && (x < LEFT || x >= RIGHT)) other_pane(), title();
    int i = item_at(x, y), p = place_at(x, y);
    menu_open = 0;
    if (p >= PLACE_COUNT || (p < 0 && only_tag && (i < 0 || !entries[i].folder))) return;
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
    if (pointer_y < TOP) return 100000 + pointer_x / 2 + (pointer_y >= BAR) * 50000;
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
    views[0] = calloc(1, sizeof(View));
    if (!entries || !views[0]) return 1;
    win = gui_window_new_resizable(W, H, "Files");
    if (!win) return 1;
    gui_want_hover(win);
    gui_want_files(win, "Move here");
    opened_tidy(0);
    W = win->width;
    H = win->height;
    char set[8];
    icons = gui_setting("files_icons", set, sizeof(set)) == 0 && atoi(set);
    side_view = gui_setting("files_side", set, sizeof(set)) == 0 && atoi(set);
    if (argc > 1 && is_archive(argv[1]) && file_stat(argv[1], NULL, NULL) == 0) {
        char full[PATH_ROOM], start[PATH_ROOM];
        getcwd(start, sizeof(start));
        snprintf(full, sizeof(full), "%s%s%s", argv[1][0] == '/' || !strcmp(start, "/") ? "" : start, argv[1][0] == '/' ? "" : "/", argv[1]);
        visit(start);
        open_archive(full);
    } else if (argc > 1) visit(home_at(argv[1]));
    else {
        char start[PATH_ROOM];
        getcwd(start, sizeof(start));
        visit(start);
    }
    draw();
    int buttons = 0;
    u64 moved_at = 0; /* (when the pointer moved last; 0: nothing to say until it does) */
    gui_message m;
    for (;;) {
        int more = small_work();
        if (more) draw();
        int free_now = !box && !carrying && !band && !menu_open, wait = !resting && moved_at ? 100 : -1;
        told_both();
        if (read_at && free_now && uptime_ms() >= read_at) {
            read_at = 0;
            if (told[pane].news) load();
            if (told[!pane].news && divided()) {
                other_pane();
                load();
                other_pane();
                chdir(here);
            }
            told[0].news = told[1].news = 0;
            draw();
        }
        if (read_at && free_now && (wait < 0 || wait > 50)) wait = 50;
        int got = gui_next(&m, more ? 0 : jobs_run() ? 50 : wait);
        if (got < 0) return 0;
        if (got == 2) {
            told_read();
            got = 0;
            if (!jobs_run()) continue;
        }
        if (jobs_run()) {
            if (jobs_look()) draw();
            if (got == 0) continue;
        }
        if (got == 0 && !resting && moved_at) {
            if (uptime_ms() - moved_at >= 600) {
                resting = 1;
                draw();
            }
            continue;
        }
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED && gui_resized(win, &m) == 0) {
            W = win->width;
            H = win->height;
            keep_scroll();
        } else if (m.type == MSG_WHEEL) {
            int other = divided() && pointer_x >= SIDE && (pointer_x < LEFT || pointer_x >= RIGHT);
            if (other) other_pane();
            scroll += m.c * (icons ? 1 : 3);
            keep_scroll();
            if (other) other_pane();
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
            if (mark_pending && !buttons) mark();
        } else if (m.type == MSG_DROP) {
            mods = m.d;
            dropped(m.a, m.b);
        } else if (m.type != MSG_FOCUS && m.type != MSG_RESIZED && m.type != MSG_THEME) {
            continue;
        }
        draw();
    }
    gui_window_close(win);
    opened_tidy(1);
    return 0;
}
