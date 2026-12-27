/* desktop/drop.c - files dragged out of a window (part of desktop.c).

   The program the drag starts in says so (gui_drag_files) and goes on
   getting the mouse as usual. While the pointer is outside its window the
   desktop draws the files at the pointer and says what letting go would
   do: hand them to another window that takes files (gui_want_files), open
   them with a program on the taskbar or the desktop, put them into the
   Trash or a folder there, or put icons for them on the free desktop.
   Resting on a taskbar button brings its window up, to drop into. */

static int files_from = -1; /* the window they come from; -1: no drag */
static int files_count, files_icon;
static char files_say[80]; /* what letting go here would do; "": nothing */
static int files_into = -1; /* the window that would get them */
static int files_out;       /* the pointer has left the window they come from */
static int rest_task = -1;  /* the taskbar button the pointer rests on */
static u64 rest_since;
#define REST_MS 600
#define DROP_W 330

/* Programs that can be started with a file, and what they are called. */
static const struct { const char *program, *name; } TAKERS[] = {
    {"notepad", "the text editor"}, {"paint", "Paint"}, {"imgview", "Pictures"}, {"browser", "the web browser"}, {"media", "the media player"}, {"pdf", "the PDF viewer"},
};

static const char *taker(const char *program) {
    for (size_t i = 0; i < sizeof(TAKERS) / sizeof(TAKERS[0]); i++)
        if (!strcmp(TAKERS[i].program, program)) return TAKERS[i].name;
    return NULL;
}

static int files_x, files_y; /* where they are drawn */

static void touch_files(void) {
    int x = files_x + DROP_W > screen.width ? screen.width - DROP_W : files_x;
    touched(x - 10, files_y - 30, DROP_W + 10, 80);
    if (files_into >= 0 && windows[files_into].used) touch_window(&windows[files_into]);
}

static void files_begin(int slot, int count, int icon) {
    if (slot != mouse_target || locked) return; /* (its button is up already) */
    files_from = slot;
    files_count = count;
    files_icon = icon;
    files_say[0] = 0;
    files_into = rest_task = -1;
    files_out = 0;
}

static void files_end(void) {
    if (files_from < 0) return;
    touch_files();
    files_from = files_into = rest_task = -1;
    files_out = 0;
}

/* The person thought better of it. */
static void files_cancel(void) {
    int slot = files_from;
    files_end();
    if (slot < 0 || mouse_target != slot) return;
    mouse_target = -1;
    send_to(windows[slot].client, MSG_MOUSE, windows[slot].id, -1, -1, 0, NULL);
}

static int each_file(int (*give)(const char *path, const char *with), const char *with, int most) {
    char *list = gui_dropped_files();
    int good = 0;
    for (char *line = list; line && *line && most-- > 0;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        good += give(line, with) == 0;
        line = end ? end + 1 : NULL;
    }
    free(list);
    return good;
}

static int give_open(const char *path, const char *program) {
    char line[300];
    snprintf(line, sizeof(line), strchr(path, ' ') ? "%s \"%s\"" : "%s %s", program, path);
    launch(line);
    return 0;
}

static int give_trash(const char *path, const char *with) {
    (void)with;
    size_t n = strlen(TRASH);
    return strncmp(path, TRASH, n) || (path[n] && path[n] != '/') ? trash_put(path, NULL) : -1;
}

/* copying.exe does it, with a window if it takes long. */
static int give_folder(const char *folder) {
    char *list = gui_dropped_files(), *args[] = {"/copying.exe", mods & MOD_CTRL ? NULL : "--move", NULL};
    int ends[2], pid = -1, quiet = open("/dev/null", OPEN_WRITE);
    if (list && pipe(ends) == 0) {
        pid = spawn_args(args, ends[0], quiet, quiet);
        close(ends[0]);
        if (pid > 0) {
            fd_write(ends[1], folder, strlen(folder));
            fd_write(ends[1], "\n", 1);
            fd_write(ends[1], list, strlen(list));
        }
        close(ends[1]);
    }
    if (quiet >= 0) close(quiet);
    free(list);
    return pid > 0 ? 0 : -1;
}

static int give_desktop(const char *path, const char *with) {
    (void)with;
    return gui_desktop_put(path) < 0 ? -1 : 0;
}

/* What letting go at (x, y) does: says it, and does it with `now` set. */
static void files_over(int x, int y, int now) {
    int start, slot = y < work_height() ? window_at(x, y) : -1;
    files_say[0] = 0;
    files_into = -1;
    if (y >= work_height()) {
        int task = taskbar_hit(x, &start);
        const char *name = task >= 0 ? taker(tasks[task].program) : NULL;
        if (task != rest_task) {
            rest_task = task;
            rest_since = uptime_ms();
        }
        if (!name) return;
        snprintf(files_say, sizeof(files_say), "Open with %s", name);
        if (now) each_file(give_open, tasks[task].program, 5);
        return;
    }
    rest_task = -1;
    if (slot >= 0) {
        const Window *w = &windows[slot];
        if (slot == files_from || !w->takes[0] || !inside(x, y, w->x, w->y, w->w, w->h)) return;
        files_into = slot;
        snprintf(files_say, sizeof(files_say), "%s", !strcmp(w->takes, "Move here") && (mods & MOD_CTRL) ? "Copy here" : w->takes);
        if (now) {
            send_to(w->client, MSG_DROP, w->id, x - w->x, y - w->y, files_count, NULL);
            raise_window(slot);
        }
        return;
    }
    if (toast_at(x, y) >= 0 || gadget_at(x, y) >= 0 || sticky_at(x, y) >= 0) return;
    int icon = icon_at(x, y), good = files_count;
    const char *did = NULL;
    if (icon >= APP_COUNT) { /* a file or folder that was put there */
        const char *path = shortcut[icon - APP_COUNT];
        if (file_stat(path, NULL, NULL) != 1) return;
        snprintf(files_say, sizeof(files_say), "%s to %s", mods & MOD_CTRL ? "Copy" : "Move", path_name(path));
        if (now) good = give_folder(path) == 0 ? files_count : 0, did = mods & MOD_CTRL ? "being copied" : "being moved";
    } else if (icon >= 0 && !strcmp(APPS[icon].command, "files ~/Trash")) {
        strcpy(files_say, "Move to the Trash");
        if (now) good = each_file(give_trash, NULL, files_count), did = "put in the Trash";
    } else if (icon >= 0) {
        const char *name = taker(APPS[icon].command);
        if (!name) return;
        snprintf(files_say, sizeof(files_say), "Open with %s", name);
        if (now) each_file(give_open, APPS[icon].command, 5);
    } else {
        strcpy(files_say, "Put on the desktop");
        if (now) {
            good = each_file(give_desktop, NULL, files_count), did = "put on the desktop";
            int before = shortcut_count, col, row;
            load_icons();
            drop_cell_at(x, y, &col, &row);
            if (shortcut_count > before && icon_in_cell(col, row) < 0) { /* where it was dropped */
                icon_col[APP_COUNT + before] = col;
                icon_row[APP_COUNT + before] = row;
                save_icons();
            }
            make_wallpaper();
            touched(0, 0, screen.width, screen.height);
        }
    }
    if (did && good < files_count) {
        char text[100];
        snprintf(text, sizeof(text), "%d of %d could not be %s", files_count - good, files_count, did);
        add_toast(text);
    }
}

/* The pointer moved with files held (or the button came up). Returns
   whether the window they come from needs no telling. */
static int files_move(int x, int y, int released) {
    if (files_from < 0 || files_from != mouse_target) return 0;
    const Window *w = &windows[files_from];
    int out = window_at(x, y) != files_from || y >= work_height() || !inside(x, y, w->x, w->y, w->w, w->h);
    if (!out && !files_out) { /* (it draws them itself) */
        if (released) files_end();
        return 0;
    }
    touch_files();
    files_say[0] = 0;
    files_into = -1;
    int was_out = files_out;
    files_out = out;
    if (!out) {
        rest_task = -1;
        if (released) files_end();
        return 0;
    }
    if (released || !was_out) send_to(w->client, MSG_MOUSE, w->id, -1, -1, released ? 0 : MOUSE_LEFT, NULL);
    if (released) {
        mouse_target = -1;
        files_over(x, y, 1);
        files_end();
        return 1;
    }
    files_x = x;
    files_y = y;
    files_over(x, y, 0);
    touch_files();
    return 1;
}

/* Now and then: bring up the window whose button the pointer rests on. */
static void files_tick(void) {
    if (files_from < 0) return;
    if (mouse_target != files_from) { /* (the screen was locked, the window closed...) */
        files_end();
        return;
    }
    if (rest_task < 0 || uptime_ms() - rest_since < REST_MS) return;
    tasks_build();
    if (rest_task < task_count && tasks[rest_task].count) raise_window(task_top(&tasks[rest_task]));
    rest_task = -1;
}

/* Around the window that would get them (drawn with it, so what is in front stays in front). */
static void draw_files_target(canvas *v, int ox, int oy) {
    const Window *w = &windows[files_into];
    for (int i = 0; i < 3; i++) draw_rect(v, w->x + i + ox, w->y + i + oy, w->w - 2 * i, w->h - 2 * i, ui_accent(0x3C8FDC));
}

static void draw_files(canvas *v, int ox, int oy) {
    if (files_from < 0 || !files_out) return;
    char text[120];
    if (files_say[0]) snprintf(text, sizeof(text), files_count > 1 ? "%s (%d)" : "%s", files_say, files_count);
    else snprintf(text, sizeof(text), "%d item%s", files_count, files_count == 1 ? "" : "s");
    int w = text_w(text) + 16, x = files_x + 16, y = files_y + 20;
    if (w > DROP_W - 20) w = DROP_W - 20;
    if (x + w > screen.width) x = screen.width - w;
    if (y + 22 > screen.height) y = files_y - 26;
    ui_icon(v, files_x - 8 + ox, files_y - 8 + oy, 32, files_icon);
    ui_surface(v, x + ox, y + oy, w, 22, 3, 0xFFFFFF, 0xE4EBF4);
    ui_edge(v, x + ox, y + oy, w, 22, 3, 0x767F8C);
    ui_text_fit(v, x + 8 + ox, y + 3 + oy, w - 12, text, UI_SIZE, 0, files_say[0] ? UI_DARK : UI_GREY);
}
