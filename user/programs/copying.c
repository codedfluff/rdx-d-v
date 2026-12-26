/* copying - copies or moves files for Files and the desktop, so that they can
   go on with other things. Its window comes when it takes longer than a
   moment, or when there is something to ask.

     copying [--move]

   reads the folder to put things into, and then their paths, a line each.
   It prints what it did, a line each, with a character 31 between parts:
     M from to     moved
     N to          made (what is inside of a new folder is not told)
     T from to     what was there before went to the Trash (to)
     E done of why how it ended */
#include "fileops.h"
#include "gui.h"
#include "ui.h"

#define WIDE 460
#define TALL 250
#define BARS 105 /* of the graph */

static gui_window *win;
static int move, paused, stopped;
static char folder[PATH_ROOM], now_at[PATH_ROOM], problem[200];
static i64 all_bytes, done_bytes;
static int all_files, done_files;
static u64 started, paused_for;
static unsigned speeds[BARS]; /* KB/s, a quarter of a second each */
static int speed_count;
static int hot, down;

/* ---- the question: something of that name is there ---- */

enum { NOTHING, REPLACE, BOTH, SKIP, SAME, PAUSE, STOP };
static int asking, answer, for_all, always; /* always: the answer for all others, too */
static file_info ours, theirs;

static void size_words(i64 size, char *out, size_t max) {
    if (size < 1024) snprintf(out, max, "%lld bytes", size);
    else if (size < 1024 * 1024) snprintf(out, max, "%lld KB", size / 1024);
    else if (size < (i64)10 << 30) snprintf(out, max, "%lld.%lld MB", size >> 20, (size & 0xFFFFF) * 10 >> 20);
    else snprintf(out, max, "%lld GB", size >> 30);
}

static int place(int what, int *x, int *y, int *w) {
    *y = TALL - 38;
    *w = 96;
    switch (what) {
    case REPLACE: *x = 16; return asking;
    case BOTH: *x = 120; return asking;
    case SKIP: *x = 224; return asking;
    case SAME: *x = 16, *y = TALL - 82, *w = 300; return asking && all_files > 1;
    case PAUSE: *x = WIDE - 216; return !asking;
    case STOP: *x = WIDE - 112; return 1;
    }
    return 0;
}

static int at(int px, int py) {
    for (int i = REPLACE; i <= STOP; i++) {
        int x, y, w;
        if (place(i, &x, &y, &w) && px >= x && px < x + w && py >= y && py < y + 26) return i;
    }
    return NOTHING;
}

static void draw_file(canvas *c, int x, const char *title, const file_info *f) {
    char size[32], when[32];
    int room = WIDE / 2 - 24;
    fill_rect(c, x, 92, room, 66, UI_PANEL);
    ui_text(c, x + 10, 98, title, UI_SIZE, 1, UI_INK);
    size_words(f->size, size, sizeof(size));
    ui_text_fit(c, x + 10, 117, room - 20, f->kind == KIND_FOLDER ? "a folder" : size, UI_SIZE, 0, UI_INK);
    if (!f->changed) return;
    format_time(f->changed + (u64)(time_zone_minutes() * 60), when);
    when[16] = 0;
    int newer = f->changed > (f == &ours ? &theirs : &ours)->changed;
    strcat(when, newer ? " (newer)" : "");
    ui_text_fit(c, x + 10, 136, room - 20, when, UI_SIZE, 0, newer ? UI_BLUE : UI_INK);
}

static void draw(void) {
    if (!win) return;
    canvas *c = &win->pixels;
    char text[300], size[32], whole[32];
    fill_rect(c, 0, 0, WIDE, TALL, UI_PAPER);
    if (asking) {
        ui_text(c, 16, 14, "Something of this name is there already", 15, 1, UI_BLUE);
        ui_text_fit(c, 16, 42, WIDE - 32, path_name(now_at), UI_SIZE, 1, UI_INK);
        snprintf(text, sizeof(text), "in %s", folder);
        ui_text_fit(c, 16, 62, WIDE - 32, text, UI_SIZE, 0, UI_FAINT);
        draw_file(c, 16, move ? "The one you move" : "The one you copy", &ours);
        draw_file(c, WIDE / 2 + 8, "The one that is there", &theirs);
    } else {
        snprintf(text, sizeof(text), "%s %d file%s to %s", move ? "Moving" : "Copying", all_files, all_files == 1 ? "" : "s", strcmp(folder, "/") ? path_name(folder) : "Computer");
        ui_text_fit(c, 16, 14, WIDE - 32, text, 15, 1, UI_BLUE);
        ui_text_fit(c, 16, 40, WIDE - 32, path_name(now_at), UI_SIZE, 0, UI_FAINT);
        int part = all_bytes ? (int)(done_bytes * 1000 / all_bytes) : all_files ? done_files * 1000 / all_files : 0;
        if (part > 1000) part = 1000;
        ui_box(c, 16, 62, WIDE - 32, 14, 3, UI_PANEL, UI_PANEL);
        if (part > 8) ui_box(c, 16, 62, (WIDE - 32) * part / 1000, 14, 3, ui_accent(0x7CC1F0), ui_accent(0x2C84C8));
        ui_frame(c, 16, 62, WIDE - 32, 14, 3, UI_RULE);
        /* How fast it was. */
        fill_rect(c, 16, 86, WIDE - 32, 74, UI_PANEL);
        unsigned most = 1;
        int first = speed_count > BARS ? speed_count - BARS : 0;
        for (int i = first; i < speed_count; i++)
            if (speeds[i % BARS] > most) most = speeds[i % BARS];
        for (int i = first; i < speed_count; i++) {
            int h = (int)((u64)speeds[i % BARS] * 66 / most);
            fill_rect(c, 20 + (i - first) * 4, 158 - h, 3, h, ui_accent(0x5AA0DC));
        }
        u64 ms = uptime_ms() - started - paused_for;
        i64 rate = ms > 300 ? done_bytes * 1000 / (i64)ms : 0;
        size_words(done_bytes, size, sizeof(size));
        size_words(all_bytes, whole, sizeof(whole));
        size_t n = (size_t)snprintf(text, sizeof(text), "%s of %s", size, whole);
        if (paused) snprintf(text + n, sizeof(text) - n, ", paused");
        else if (rate > 0) {
            i64 left = (all_bytes - done_bytes) / rate;
            size_words(rate, size, sizeof(size));
            n += (size_t)snprintf(text + n, sizeof(text) - n, ", %s a second, ", size);
            if (left < 1) snprintf(text + n, sizeof(text) - n, "nearly done");
            else if (left < 90) snprintf(text + n, sizeof(text) - n, "%lld s left", left);
            else snprintf(text + n, sizeof(text) - n, "%lld min left", (left + 30) / 60);
        }
        ui_text_fit(c, 16, 170, WIDE - 32, text, UI_SIZE, 0, UI_INK);
    }
    fill_rect(c, 0, TALL - 50, WIDE, 50, UI_PANEL);
    fill_rect(c, 0, TALL - 50, WIDE, 1, UI_RULE);
    static const char *const LABELS[] = {"", "Replace it", "Keep both", "Skip it", "", "", "Stop"};
    for (int i = REPLACE; i <= STOP; i++) {
        int x, y, w;
        if (!place(i, &x, &y, &w)) continue;
        if (i == SAME) ui_tick(c, x, y, "Do the same with all others", for_all, 0, i == hot ? UI_LIT : 0);
        else ui_button(c, x, y, w, 26, i == PAUSE ? (paused ? "Go on" : "Pause") : LABELS[i], i == hot ? UI_LIT : 0);
    }
    gui_update(win, 0, 0, WIDE, TALL);
    gui_progress(win, asking || !all_bytes ? -1 : (int)(done_bytes * 100 / all_bytes));
}

static void press(int what) {
    if (what == STOP) stopped = 1, paused = asking = 0;
    if (what == PAUSE) {
        static u64 since;
        paused = !paused;
        if (paused) since = uptime_ms();
        else paused_for += uptime_ms() - since;
    }
    if (what == SAME) for_all = !for_all;
    if (what >= REPLACE && what <= SKIP && asking) answer = what, asking = 0;
}

/* Take in what happened in the window; wait_ms: how long to wait for it. */
static void look(int wait_ms) {
    gui_message m;
    int changed = 0;
    while (win && gui_next(&m, wait_ms) > 0) {
        wait_ms = 0;
        if (m.type == MSG_CLOSE) press(STOP);
        else if (m.type == MSG_KEY) {
            if (m.a == 27) press(asking ? SKIP : STOP);
            else if (m.a == ' ') press(asking ? SAME : PAUSE);
            else if (asking && (m.a == 'r' || m.a == 'R')) press(REPLACE);
            else if (asking && (m.a == 'b' || m.a == 'B' || m.a == '\n')) press(BOTH); /* (Enter: what loses nothing) */
            else if (asking && (m.a == 's' || m.a == 'S')) press(SKIP);
        } else if (m.type == MSG_MOUSE) {
            int over = m.a < 0 ? NOTHING : at(m.a, m.b), held = m.c & MOUSE_LEFT;
            if (held && !down) down = over ? over : -1;
            if (!held && down) {
                if (down == over) press(over);
                down = 0;
            }
            if (over == hot) continue;
            hot = over;
        } else if (m.type != MSG_THEME) continue;
        changed = 1;
    }
    if (changed) draw();
}

static void window_open(void) {
    if (win || gui_connect() < 0) return;
    win = gui_window_new(WIDE, TALL, move ? "Moving files" : "Copying files");
    if (win) gui_want_hover(win);
}

/* Between two pieces of a file, and between files. 1: stop. */
static int go_on(i64 bytes) {
    static u64 looked;
    static i64 before;
    done_bytes += bytes;
    u64 now = uptime_ms();
    if (!win && now - started > 500) window_open(), draw();
    if (now - looked >= 250) {
        if (looked) speeds[speed_count++ % BARS] = (unsigned)((u64)(done_bytes - before) * 1000 / 1024 / (now - looked));
        looked = now;
        before = done_bytes;
        draw();
    }
    look(0);
    while (paused && !stopped) look(1000), looked = uptime_ms();
    return stopped;
}

/* ---- the work ---- */

static void tell(char what, const char *a, const char *b) { printf(b ? "%c\x1f%s\x1f%s\n" : "%c\x1f%s\n", what, a, b); }

static int fail(const char *path) {
    if (!problem[0]) snprintf(problem, sizeof(problem), "%s: %s", path_name(path), last_error());
    return -1;
}

static int copy_file(const char *from, const char *to, const file_info *f) {
    static char piece[262144];
    int in = open(from, OPEN_READ), out = in < 0 ? -1 : open(to, OPEN_WRITE);
    i64 n = out < 0 ? -1 : 0;
    if (out < 0) fail(in < 0 ? from : to);
    while (n >= 0 && (n = read(in, piece, sizeof(piece))) > 0) {
        if (fd_write(out, piece, (size_t)n) < 0) n = -1;
        else if (go_on(n)) n = -2;
    }
    if (out >= 0 && n == -1) fail(to);
    if (out >= 0 && n < 0) file_abandon(out); /* (nothing half copied stays) */
    if (out >= 0 && close(out) < 0 && n == 0) n = fail(to);
    if (in >= 0) close(in);
    if (n == 0) file_set_mode(to, (int)(f->mode & 0777));
    done_files += n == 0;
    return n < 0 ? -1 : 0;
}

typedef struct {
    const char *to;
    int quiet;
} Inside;

static int item(const char *from, const char *wanted, int quiet);

static int item_inside(const char *path, int is_folder, void *arg) {
    const Inside *in = arg;
    char to[PATH_ROOM];
    (void)is_folder;
    if (snprintf(to, sizeof(to), "%s/%s", in->to, path_name(path)) >= (int)sizeof(to)) {
        if (!problem[0]) snprintf(problem, sizeof(problem), "%s: its path would be too long", path_name(path));
        return 0;
    }
    item(path, to, in->quiet);
    return stopped;
}

static int count_inside(const char *path, int is_folder, void *arg) {
    (void)path, (void)is_folder;
    ++*(int *)arg;
    return 0;
}

/* One file, folder or link to where it is wanted. quiet: it is inside of a
   folder that was told of. */
static int item(const char *from, const char *wanted, int quiet) {
    char to[PATH_ROOM], leads[LINK_ROOM];
    file_info f, there;
    if (go_on(0)) return -1;
    snprintf(to, sizeof(to), "%s", wanted);
    snprintf(now_at, sizeof(now_at), "%s", from);
    if (file_look(from, &f, 0) != 0) return fail(from);
    size_t n = strlen(from);
    if (f.kind == KIND_FOLDER && !strncmp(to, from, n) && to[n] == '/') {
        if (!problem[0]) strcpy(problem, "a folder cannot go into itself");
        return -1;
    }
    if (!strcmp(from, to)) {
        if (move) return 0;
        path_make_free(to); /* (a copy beside it) */
    } else if (file_look(to, &there, 0) == 0) {
        if (f.kind == KIND_FOLDER && there.kind == KIND_FOLDER) { /* the two become one */
            Inside in = {to, quiet};
            int left = 0;
            folder_each(from, item_inside, &in);
            if (move && folder_each(from, count_inside, &left) == 0 && !left) tree_delete(from);
            return stopped ? -1 : 0;
        }
        int what = always;
        if (!what) {
            window_open();
            if (!win) what = BOTH; /* (nobody to ask) */
            ours = f, theirs = there;
            for_all = answer = 0;
            asking = win != NULL;
            draw();
            u64 since = uptime_ms();
            while (asking) look(1000);
            paused_for += uptime_ms() - since;
            if (stopped) return -1;
            if (win) what = answer;
            if (for_all) always = what;
            draw();
        }
        if (what == SKIP) {
            done_bytes += f.kind == KIND_FOLDER ? tree_size(from, NULL) : f.size;
            return 0;
        }
        if (what == BOTH) path_make_free(to);
        else {
            char trash[PATH_ROOM];
            if (trash_put(to, trash) != 0) return fail(to);
            tell('T', to, trash);
        }
    }
    if (move) {
        if (file_rename(from, to) != 0) return fail(from);
        tell('M', from, to);
        done_files++;
        return 0;
    }
    if (f.kind == KIND_LINK) {
        if (file_link_target(from, leads, sizeof(leads)) < 0 || file_link(leads, to) != 0) return fail(from);
        done_files++;
    } else if (f.kind == KIND_FOLDER) {
        if (mkdir(to) != 0) return fail(to);
        if (!quiet) tell('N', to, NULL);
        Inside in = {to, 1};
        folder_each(from, item_inside, &in);
        file_set_mode(to, (int)(f.mode & 0777));
        return stopped ? -1 : 0;
    } else if (copy_file(from, to, &f) != 0) return -1;
    if (!quiet) tell('N', to, NULL);
    return 0;
}

int main(int argc, char **argv) {
    move = argc == 2 && !strcmp(argv[1], "--move");
    if (argc > 1 + move) return eprintf("usage: copying [--move] (a folder and then files, a line each)\n"), 2;
    size_t len = 0, room = 65536;
    char *text = malloc(room);
    i64 n;
    while (text && (n = read(0, text + len, room - 1 - len)) > 0) {
        len += (size_t)n;
        if (len == room - 1) text = realloc(text, room *= 2);
    }
    if (!text) return 1;
    text[len] = 0;
    int lines, done = 0, all = 0;
    char **line = split_lines(text, &lines);
    if (!line || lines < 1) return 2;
    snprintf(folder, sizeof(folder), "%s", line[0]);
    started = uptime_ms();
    for (int i = 1; i < lines; i++) {
        int files = 0;
        if (!line[i][0]) continue;
        all++;
        if (move) files = 1; /* (a move is one step, however much is in it) */
        else all_bytes += tree_size(line[i], &files);
        all_files += files;
    }
    for (int i = 1; i < lines && !stopped; i++) {
        char to[PATH_ROOM];
        if (!line[i][0]) continue;
        if (snprintf(to, sizeof(to), "%s/%s", strcmp(folder, "/") ? folder : "", path_name(line[i])) >= (int)sizeof(to)) {
            if (!problem[0]) strcpy(problem, "its path would be too long");
            continue;
        }
        done += item(line[i], to, 0) == 0;
    }
    if (win) gui_window_close(win);
    printf("E\x1f%d\x1f%d\x1f%s\n", done, all, stopped ? "stopped" : problem);
    return stopped || problem[0];
}
