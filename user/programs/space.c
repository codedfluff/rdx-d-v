/* space - what takes the space on the disk: every file as a rectangle, as
   large as the file is, coloured by its kind.
   Usage: space [FOLDER]
          space --list [FOLDER]    (the same as text: the 20 largest things in it)

   A click chooses a file; the list at the right shows what is in the folder,
   the largest first. A double click goes into a folder or opens a file, the
   right button offers more (show it in Files, put it into the Trash).
   Backspace or "Up" goes back out. What came with the system from the start
   disk takes no space on this disk and is left out.
   "Check the disk" looks whether everything is where it should be (fsck). */
#include "fileops.h"
#include "gui.h"
#include "ui.h"

#define BAR 48
#define SIDE 280
#define FOOT 26
#define ROW 24

typedef struct Item {
    struct Item *in, *first, *next; /* the folder it is in; what is in it, the largest first */
    i64 size;
    int files, folder;
    char name[1];
} Item;

static Item *top, *shown, *picked, *hovered;   /* (shown: the folder on the map) */
static volatile int reading, found_files;
static u64 start_time;                         /* the boot files have this time, both ways */
static char start_at[PATH_ROOM] = "/";
static gui_window *win;
static canvas *cv;
static int scroll, mouse_x, mouse_y;
static char status[160];

/* ---------------------------------------------------------------- reading */

typedef struct { Item *into; int depth; } Reading;

static Item *item_new(Item *in, const char *name, int folder) {
    Item *i = calloc(1, sizeof(Item) + strlen(name));
    if (!i) return NULL;
    strcpy(i->name, name), i->in = in, i->folder = folder;
    if (in) i->next = in->first, in->first = i;
    return i;
}
static void item_free(Item *i) {
    while (i->first) { Item *next = i->first->next; item_free(i->first); i->first = next; }
    free(i);
}
/* The list of a folder, sorted by size (merging, as there may be many). */
static Item *sorted(Item *list) {
    if (!list || !list->next) return list;
    Item *slow = list, *fast = list->next, head = {0}, *end = &head;
    while (fast && fast->next) slow = slow->next, fast = fast->next->next;
    Item *b = slow->next;
    slow->next = NULL;
    Item *a = sorted(list);
    b = sorted(b);
    while (a && b) {
        Item **one = a->size >= b->size ? &a : &b;
        end = end->next = *one;
        *one = (*one)->next;
    }
    end->next = a ? a : b;
    return head.next;
}
static int read_one(const char *path, int is_folder, void *arg);
static void read_folder(Item *into, const char *path, int depth) {
    Reading r = {into, depth};
    if (depth < 40) folder_each(path, read_one, &r);
    into->first = sorted(into->first);
}
static int read_one(const char *path, int is_folder, void *arg) {
    Reading *r = arg;
    file_info f;
    if (!strcmp(path, "/proc") || file_look(path, &f, 0) != 0) return 0;
    if (!is_folder && f.made == start_time && f.changed == start_time && f.owner == 0 && path_name(path) == path + 1) return 0;
    Item *i = item_new(r->into, path_name(path), is_folder);
    if (!i) return -1;
    if (is_folder) read_folder(i, path, r->depth + 1);
    else i->size = f.size, i->files = 1, found_files++;
    r->into->size += i->size, r->into->files += i->files;
    return 0;
}
static Item *read_all_of(const char *path) {
    file_info f;
    start_time = file_look("/space.exe", &f, 1) == 0 && f.made == f.changed ? f.made : 0;
    found_files = 0;
    Item *i = item_new(NULL, path, 1);
    if (i) read_folder(i, path, 0);
    return i;
}
static Item *volatile fresh;
static void reader(void *arg) { (void)arg; fresh = read_all_of(start_at); __sync_synchronize(); reading = 2; thread_exit(); }
static void read_again(void) {
    if (reading) return;
    reading = 1, fresh = NULL;
    if (thread_create(reader, NULL) < 0) fresh = read_all_of(start_at), reading = 2;
}

static void path_of(const Item *i, char out[PATH_ROOM]) {
    if (!i->in) { snprintf(out, PATH_ROOM, "%s", i->name); return; }
    path_of(i->in, out);
    size_t n = strlen(out);
    snprintf(out + n, PATH_ROOM - n, "%s%s", n && out[n - 1] == '/' ? "" : "/", i->name);
}
static void size_text(i64 bytes, char *out, size_t max) {
    static const char *const UNITS[] = {"bytes", "KB", "MB", "GB", "TB"};
    int u = 0;
    i64 tenths = bytes * 10;
    while (tenths >= 10240 && u < 4) tenths /= 1024, u++;
    if (u && tenths < 100) snprintf(out, max, "%d.%d %s", (int)(tenths / 10), (int)(tenths % 10), UNITS[u]);
    else snprintf(out, max, "%d %s", (int)(tenths / 10), UNITS[u]);
}

/* ---------------------------------------------------------------- the map */

static const struct { const char *name; unsigned color; const char *endings; } KINDS[] = {
    {"Pictures", 0x4FA3E3, " png jpg jpeg gif bmp webp ppm ora svg ico "}, {"Music and sound", 0x9A6BD6, " mp3 flac ogg oga m4a wav m3u opus "},
    {"Video", 0xE05A8A, " mp4 m4v mov webm "}, {"Documents", 0x3FAE6B, " txt md docx xlsx csv pdf html htm rtf ics vcf "},
    {"Packages and archives", 0xE08A2E, " zip gz tar tgz rdxapp iso img "}, {"Programs", 0xD04A45, " exe c h sh rx wasm js "}, {"Other", 0x7D8AA0, NULL}};
#define KIND_COUNT (int)(sizeof(KINDS) / sizeof(KINDS[0]))
static int kind_of_name(const char *name) {
    const char *dot = strrchr(name, '.');
    char want[14];
    if (!dot || strlen(dot + 1) > 10 || dot == name) return KIND_COUNT - 1;
    size_t n = 0;
    want[n++] = ' ';
    for (const char *p = dot + 1; *p; p++) want[n++] = (char)tolower((unsigned char)*p);
    want[n++] = ' ', want[n] = 0;
    for (int k = 0; k < KIND_COUNT - 1; k++) if (strstr(KINDS[k].endings, want)) return k;
    return KIND_COUNT - 1;
}

typedef struct { const Item *item; int x, y, w, h; } Place;
static Place *places; /* what was drawn, for the mouse (what is on top comes later) */
static int place_count, place_room;
static void place_add(const Item *i, int x, int y, int w, int h) {
    if (place_count == place_room) {
        int room = place_room ? place_room * 2 : 512;
        Place *more = realloc(places, (size_t)room * sizeof(Place));
        if (!more) return;
        places = more, place_room = room;
    }
    places[place_count++] = (Place){i, x, y, w, h};
}

static void tile(const Item *i, int x, int y, int w, int h, int depth);

/* What is in a folder, in rows along the shorter side: each row takes more
   as long as that makes its pieces more like squares (Bruls, Huizing, van
   Wijk: "Squarified treemaps"). */
static void lay_out(const Item *first, i64 left, int x, int y, int w, int h, int depth) {
    while (first && left > 0 && w > 1 && h > 1) {
        int side = w < h ? w : h;
        double scale = (double)w * h / (double)left, worst = 1e30;
        i64 row = 0;
        const Item *end = first;
        while (end && end->size > 0) {
            double sum = (double)(row + end->size) * scale, deep = sum / side, a = (double)first->size * scale / deep / deep, b = (double)end->size * scale / deep / deep;
            if (a < 1) a = 1 / a;
            if (b < 1) b = 1 / b;
            double now = a > b ? a : b;
            if (row && now > worst) break;
            worst = now, row += end->size, end = end->next;
        }
        if (!row) return;
        int deep = row >= left ? (w < h ? h : w) : (int)((double)row * scale / side + 0.5), at = 0;
        if (deep < 1) deep = 1;
        i64 before = 0;
        for (const Item *i = first; i != end; i = i->next) {
            before += i->size;
            int to = (int)((double)before / (double)row * side + 0.5);
            if (w < h) tile(i, x + at, y, to - at, deep, depth);
            else tile(i, x, y + at, deep, to - at, depth);
            at = to;
        }
        if (w < h) y += deep, h -= deep;
        else x += deep, w -= deep;
        left -= row, first = end;
    }
}
static unsigned darker(unsigned c, int by) { return ((c >> 16 & 255) * (unsigned)by / 100) << 16 | ((c >> 8 & 255) * (unsigned)by / 100) << 8 | (c & 255) * (unsigned)by / 100; }
static unsigned lighter(unsigned c, int by) { unsigned o = 0; for (int s = 0; s < 24; s += 8) o |= ((c >> s & 255) + (255 - (c >> s & 255)) * (unsigned)by / 100) << s; return o; }
static int is_in(const Item *i, const Item *folder) { for (; i; i = i->in) if (i == folder) return 1; return 0; }

static void tile(const Item *i, int x, int y, int w, int h, int depth) {
    if (w < 2 || h < 2) { if (w > 0 && h > 0) fill_rect(cv, x, y, w, h, 0x8A96A8); return; }
    place_add(i, x, y, w, h);
    if (i->folder) {
        unsigned back = ui_theme(depth & 1 ? 0xDDE4EE : 0xCBD5E3);
        ui_box(cv, x, y, w, h, 0, back, back), ui_edge(cv, x, y, w, h, 0, i == picked ? 0x1D5FA8 : 0x8A98AD);
        int head = w > 50 && h > 34 ? 17 : 2;
        if (head > 2) ui_text_fit(cv, x + 5, y + 2, w - 8, i->name, 12, 1, UI_INK);
        if (w > 8 && h > head + 4) lay_out(i->first, i->size, x + 2, y + head, w - 4, h - head - 2, depth + 1);
        return;
    }
    unsigned c = KINDS[kind_of_name(i->name)].color;
    if (i == hovered) c = lighter(c, 25);
    if (w > 4 && h > 4) ui_box(cv, x, y, w - 1, h - 1, 0, lighter(c, 18), darker(c, 88));
    else fill_rect(cv, x, y, w - (w > 2), h - (h > 2), c);
    if (i == picked) ui_edge(cv, x, y, w - 1, h - 1, 0, 0xFFFFFF), ui_edge(cv, x + 1, y + 1, w - 3, h - 3, 0, 0x111111);
    if (w > 46 && h > 18) {
        char s[24];
        ui_text_fit(cv, x + 4, y + 2, w - 8, i->name, 12, 0, 0xFFFFFF);
        size_text(i->size, s, sizeof(s));
        if (h > 34) ui_text_fit(cv, x + 4, y + 17, w - 8, s, 12, 0, 0xF0F4FA);
    }
}

/* ---------------------------------------------------------------- the window */

enum { B_UP, B_AGAIN, B_CHECK, BUTTONS };
static const char *const NAMES[BUTTONS] = {"Up", "Read again", "Check the disk"};
static const int WIDE[BUTTONS] = {54, 92, 118};
static int button_at(int x, int y) {
    int at = 10;
    if (y < 10 || y >= 38) return -1;
    for (int i = 0; i < BUTTONS; i++) { if (x >= at && x < at + WIDE[i]) return i; at += WIDE[i] + 6; }
    return -1;
}
static int rows(void) { return (win->height - BAR - FOOT - 34 - KIND_COUNT * 19 - 14) / ROW; }
static const Item *list_item(int row) { const Item *i = shown ? shown->first : NULL; while (i && row-- > 0) i = i->next; return i; }

static void draw(void) {
    int W = win->width, H = win->height, mw = W - SIDE;
    char text[PATH_ROOM + 80], s[24];
    cv = &win->pixels;
    ui_toolbar(cv, 0, 0, W, BAR);
    int x = 10, over = button_at(mouse_x, mouse_y);
    for (int i = 0; i < BUTTONS; i++) {
        ui_button(cv, x, 10, WIDE[i], 28, NAMES[i], ((i == B_UP && (!shown || !shown->in)) || (i == B_AGAIN && reading) ? UI_OFF : 0) | (over == i ? UI_LIT : 0));
        x += WIDE[i] + 6;
    }
    sys_info info;
    if (sysinfo(&info) == 0 && info.disk_capacity) { /* how full the disk is */
        char all[24];
        size_text((i64)info.disk_used, s, sizeof(s)), size_text((i64)info.disk_capacity, all, sizeof(all));
        snprintf(text, sizeof(text), "%s of %s used", s, all);
        int full = (int)(info.disk_used * 180 / info.disk_capacity);
        ui_box(cv, W - 196, 28, 182, 9, 3, ui_theme(0xC9D3E0), ui_theme(0xDCE3EC));
        if (full > 0) ui_box(cv, W - 195, 29, full < 4 ? 4 : full, 7, 2, full > 162 ? 0xE0605A : 0x5BA7E6, full > 162 ? 0xC0403A : 0x2F78C0);
        ui_text(cv, W - 196, 9, text, 12, 0, UI_INK);
        if (x + 8 < W - 210) ui_text_fit(cv, x + 8, 16, W - 218 - x, status, UI_SIZE, 0, UI_FAINT);
    } else ui_text_fit(cv, x + 8, 16, W - x - 16, "There is no RDX disk: files are only in memory", UI_SIZE, 0, UI_FAINT);

    unsigned back = ui_theme(0xEEF2F7);
    ui_box(cv, 0, BAR, mw, H - BAR - FOOT, 0, back, back);
    place_count = 0;
    if (shown && shown->size) lay_out(shown->first, shown->size, 6, BAR + 6, mw - 12, H - BAR - FOOT - 12, 0);
    else ui_text(cv, 20, BAR + 20, shown ? "Nothing here takes any space" : "Reading...", UI_SIZE, 0, UI_FAINT);

    /* The list, and what the colours mean. */
    ui_box(cv, mw, BAR, SIDE, H - BAR - FOOT, 0, UI_PAPER, UI_PAPER), ui_box(cv, mw, BAR, 1, H - BAR - FOOT, 0, UI_RULE, UI_RULE);
    if (shown) {
        path_of(shown, text);
        ui_text_fit(cv, mw + 12, BAR + 9, SIDE - 24, text, UI_SIZE, 1, UI_BLUE);
        int room = rows(), n = 0;
        for (const Item *i = shown->first; i; i = i->next) n++;
        if (scroll > n - room) scroll = n - room;
        if (scroll < 0) scroll = 0;
        int k = 0;
        for (const Item *i = list_item(scroll); i && k < room; i = i->next, k++) {
            int y = BAR + 34 + k * ROW;
            if (i == picked || (mouse_x > mw && mouse_y >= y && mouse_y < y + ROW)) ui_pick(cv, mw + 4, y, SIDE - 18, ROW - 1, i == picked);
            int part = shown->size ? (int)(i->size * 60 / shown->size) : 0;
            unsigned c = i->folder ? 0xE3B34A : KINDS[kind_of_name(i->name)].color;
            ui_box(cv, mw + 10, y + 7, 60, 9, 2, ui_theme(0xDCE3EC), ui_theme(0xDCE3EC));
            if (part > 0) ui_box(cv, mw + 10, y + 7, part < 3 ? 3 : part, 9, 2, c, c);
            size_text(i->size, s, sizeof(s));
            int sw = ui_text_width(s, 12, 0);
            ui_text(cv, W - 20 - sw, y + 4, s, 12, 0, UI_FAINT);
            snprintf(text, sizeof(text), "%s%s", i->name, i->folder ? "/" : "");
            ui_text_fit(cv, mw + 78, y + 3, SIDE - 104 - sw, text, UI_SIZE, i->folder, UI_INK);
        }
        ui_scrollbar(cv, W - 12, BAR + 34, 12, room * ROW, scroll, room, n);
    }
    int y = H - FOOT - KIND_COUNT * 19 - 6;
    ui_box(cv, mw + 8, y - 6, SIDE - 16, 1, 0, UI_RULE, UI_RULE);
    for (int k = 0; k < KIND_COUNT; k++, y += 19) ui_box(cv, mw + 12, y + 3, 12, 12, 2, lighter(KINDS[k].color, 18), KINDS[k].color), ui_text(cv, mw + 32, y, KINDS[k].name, 12, 0, UI_INK);

    ui_box(cv, 0, H - FOOT, W, FOOT, 0, UI_PANEL, UI_PANEL), ui_box(cv, 0, H - FOOT, W, 1, 0, UI_RULE, UI_RULE);
    const Item *about = hovered ? hovered : picked;
    if (reading) snprintf(text, sizeof(text), "Reading: %d files so far", found_files);
    else if (about) {
        char path[PATH_ROOM];
        path_of(about, path), size_text(about->size, s, sizeof(s));
        if (about->folder) snprintf(text, sizeof(text), "%s:  %s in %d file%s", path, s, about->files, about->files == 1 ? "" : "s");
        else snprintf(text, sizeof(text), "%s:  %s", path, s);
    } else if (top) size_text(top->size, s, sizeof(s)), snprintf(text, sizeof(text), "%s in %d files", s, top->files);
    else text[0] = 0;
    ui_text_fit(cv, 10, H - FOOT + 5, W - 20, text, UI_SIZE, 0, UI_FAINT);
    gui_update(win, 0, 0, W, H);
}

static const Item *item_at(int x, int y) {
    if (x >= win->width - SIDE) {
        int row = (y - BAR - 34) / ROW;
        return y >= BAR + 34 && row < rows() && x < win->width - 14 ? list_item(scroll + row) : NULL;
    }
    const Item *best = NULL;
    for (int i = 0; i < place_count; i++) if (x >= places[i].x && y >= places[i].y && x < places[i].x + places[i].w && y < places[i].y + places[i].h) best = places[i].item;
    return best;
}
static void show(Item *folder) { if (folder) shown = folder, scroll = 0, hovered = NULL, picked = NULL; }

/* It is gone: also from what was read. */
static void item_take_out(Item *i) {
    for (Item *f = i->in; f; f = f->in) f->size -= i->size, f->files -= i->files;
    for (Item **at = &i->in->first; *at; at = &(*at)->next) if (*at == i) { *at = i->next; break; }
    if (is_in(picked, i)) picked = NULL;
    hovered = NULL;
    item_free(i);
}
static void act_on(Item *i, int x, int y) {
    char path[PATH_ROOM], line[PATH_ROOM + 20];
    path_of(i, path);
    int trash = !strncmp(path, TRASH, strlen(TRASH));
    const gui_menu_item items[] = {{i->folder ? "Look into it" : "Open", NULL, 0, 0}, {"Show in Files", NULL, ICON_FOLDER, 0}, {0}, {trash ? "It is in the Trash" : "Move to the Trash", NULL, ICON_TRASH, trash || !i->in}};
    int k = gui_menu(win, x, y, items, 4);
    if (k == 0) { if (i->folder) show(i); else gui_open(path); }
    if (k == 1) {
        path_of(i->folder ? i : i->in, path);
        snprintf(line, sizeof(line), "files \"%s\"", path);
        gui_launch(line);
    }
    if (k == 3) {
        if (trash_put(path, NULL) == 0) snprintf(status, sizeof(status), "In the Trash; empty it to have the space"), item_take_out(i);
        else snprintf(status, sizeof(status), "It stays: %s", last_error());
    }
}

/* The check runs in the kernel; how it went is asked for now and then. */
static int checking;
static void check_begin(void) {
    if (checking) return;
    if (file_write("/proc/settings", "disk.check=1\n", 13) != 0) { snprintf(status, sizeof(status), "%s", last_error()); return; }
    checking = 1;
    strcpy(status, "The disk is being checked...");
}
static void check_look(void) {
    char *text = checking ? read_all("/proc/fsck", NULL) : NULL;
    if (text && strcmp(text, "checking\n")) {
        checking = 0;
        char *end = strchr(text, '\n');
        if (end) *end = 0;
        snprintf(status, sizeof(status), "%s", text);
    }
    free(text);
}
static void press(int b) {
    if (b == B_UP && shown && shown->in) { Item *was = shown; show(shown->in), picked = was; }
    if (b == B_AGAIN) read_again();
    if (b == B_CHECK) check_begin();
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    int list = argc > 1 && !strcmp(argv[1], "--list");
    const char *from = argc > 1 + list ? argv[1 + list] : "/";
    if (from[0] == '/') snprintf(start_at, sizeof(start_at), "%s", from);
    else { char here[PATH_ROOM]; getcwd(here, sizeof(here)); snprintf(start_at, sizeof(start_at), "%s%s%s", strcmp(here, "/") ? here : "", "/", from); }
    size_t n = strlen(start_at);
    if (n > 1 && start_at[n - 1] == '/') start_at[n - 1] = 0;
    if (file_stat(start_at, NULL, NULL) != 1) { eprintf("space: %s is not a folder\n", start_at); return 1; }
    if (list) {
        char s[24];
        top = read_all_of(start_at);
        if (!top) return 1;
        size_text(top->size, s, sizeof(s));
        printf("%s: %s in %d files\n", start_at, s, top->files);
        int left = 20;
        for (Item *i = top->first; i && left; i = i->next, left--) size_text(i->size, s, sizeof(s)), printf("%10s  %s%s\n", s, i->name, i->folder ? "/" : "");
        return 0;
    }
    win = gui_window_new_resizable(960, 600, "Disk space");
    if (!win) return 1;
    gui_want_hover(win);
    read_again();
    int buttons = 0, last_x = 0, last_y = 0;
    u64 last = 0;
    for (;;) {
        draw();
        gui_message m;
        int got = gui_next(&m, reading || checking ? 100 : -1);
        if (got < 0) return 0;
        check_look();
        if (reading == 2) { /* there: the same folder is shown again, if it still exists */
            char was[PATH_ROOM] = "", path[PATH_ROOM];
            if (shown) path_of(shown, was);
            if (top) item_free(top);
            top = fresh, reading = 0, picked = hovered = NULL;
            shown = top;
            for (Item *i = top ? top->first : NULL; i && was[0];) {
                path_of(i, path);
                size_t k = strlen(path);
                if (i->folder && !strncmp(was, path, k) && (!was[k] || was[k] == '/')) shown = i, i = was[k] ? i->first : NULL;
                else i = i->next;
            }
            if (!top) strcpy(status, "Not enough memory");
        }
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) return 0;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        if (m.type == MSG_KEY) {
            if (m.a == '\b' || m.a == KEY_LEFT) press(B_UP);
            if (m.a == KEY_F1 + 4) press(B_AGAIN);
            if ((m.a == '\n' || m.a == '\r' || m.a == KEY_RIGHT) && picked && picked->folder) show(picked);
            if (m.a == KEY_DOWN && shown) picked = picked && picked->in == shown ? (picked->next ? picked->next : picked) : shown->first;
            if (m.a == KEY_UP && shown && picked && picked->in == shown && picked != shown->first) { Item *i = shown->first; while (i->next != picked) i = i->next; picked = i; }
            if ((m.a == KEY_DOWN || m.a == KEY_UP) && picked) {
                int at = 0;
                for (Item *i = shown->first; i && i != picked; i = i->next) at++;
                if (at < scroll) scroll = at;
                if (at >= scroll + rows()) scroll = at - rows() + 1;
            }
            if (m.a == KEY_ESCAPE || m.a == CTRL('Q')) return 0;
        }
        if (m.type == MSG_WHEEL && m.a >= win->width - SIDE) scroll += m.c * 3;
        if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c, mouse_x = m.a, mouse_y = m.b;
            Item *i = m.b >= BAR && m.b < win->height - FOOT ? (Item *)item_at(m.a, m.b) : NULL;
            hovered = i;
            if (pressed && m.b < BAR) press(button_at(m.a, m.b));
            else if (pressed && i) {
                int twice = pressed & MOUSE_LEFT && i == picked && uptime_ms() - last < 450 && m.a - last_x < 5 && last_x - m.a < 5 && m.b - last_y < 5 && last_y - m.b < 5;
                picked = i, last = uptime_ms(), last_x = m.a, last_y = m.b;
                if (pressed & MOUSE_RIGHT) draw(), act_on(i, m.a, m.b), buttons = 0;
                else if (twice) {
                    char path[PATH_ROOM];
                    path_of(i, path), last = 0;
                    if (i->folder) show(i); else gui_open(path);
                }
            }
        }
    }
}
