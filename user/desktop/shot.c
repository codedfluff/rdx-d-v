/* desktop/shot.c - pictures of the screen, and the list of shortcuts
   (part of desktop.c). */

#define SHOTS_FOLDER home_path("Pictures")

static void save_shot(int x, int y, int w, int h) {
    char now[20], path[80], text[120];
    format_time(local_time(), now);
    for (int i = 0; now[i]; i++)
        if (now[i] == ':') now[i] = '.';
    now[10] = '-';
    mkdir(SHOTS_FOLDER);
    snprintf(path, sizeof(path), "%s/Screenshot-%s.png", SHOTS_FOLDER, now);
    gui_clipboard_set_picture(&frame, x, y, w, h);
    if (png_save(path, &frame, x, y, w, h) == 0) {
        snprintf(text, sizeof(text), "paint %s", path);
        add_notice_with("Screenshot saved", path, ICON_PICTURE, path, "Draw on it", text);
        return;
    }
    snprintf(text, sizeof(text), "Could not save the screenshot: %s", last_error());
    add_toast(text);
}

/* ---- a part of the screen, a window or all of it, now or in a while, as a
   picture or as a video: chosen in a bar at the top ---- */

static int snipping; /* 1: choosing, 2: dragging */
static int snip_x, snip_y;
static int snip_window, snip_delay, snip_video; /* (snip_window: click on one, instead of dragging) */
static const int SNIP_DELAYS[] = {0, 3, 5, 10};

/* What was chosen, waiting for its time. */
static u64 wait_until;
static int wait_x, wait_y, wait_w, wait_h, wait_shown;

enum { BAR_PART, BAR_WINDOW, BAR_ALL, BAR_DELAY, BAR_PICTURE, BAR_VIDEO, BAR_CLOSE, BAR_COUNT };
static const int BAR_WIDTHS[BAR_COUNT] = {72, 84, 112, 106, 78, 70, 34};
#define BAR_H 48
#define BAR_Y 16

static int bar_w(void) {
    int w = 12;
    for (int i = 0; i < BAR_COUNT; i++) w += BAR_WIDTHS[i] + (i == BAR_DELAY || i == BAR_PICTURE || i == BAR_CLOSE ? 12 : 4);
    return w;
}

static void bar_rect(int which, int *x, int *y, int *w, int *h) {
    *x = (screen.width - bar_w()) / 2 + 8;
    for (int i = 0; i <= which; i++) *x += (i == BAR_DELAY || i == BAR_PICTURE || i == BAR_CLOSE ? 12 : 4) + (i < which ? BAR_WIDTHS[i] : 0);
    *x -= 4;
    *y = BAR_Y + 9;
    *w = BAR_WIDTHS[which];
    *h = BAR_H - 18;
}

static int bar_at(int px, int py) {
    for (int i = 0; i < BAR_COUNT; i++) {
        int x, y, w, h;
        bar_rect(i, &x, &y, &w, &h);
        if (inside(px, py, x, y, w, h)) return i;
    }
    return -1;
}

static int on_tools(int px, int py) { return inside(px, py, (screen.width - bar_w()) / 2, BAR_Y, bar_w(), BAR_H); }

static void snip_rect(int *x, int *y, int *w, int *h) {
    *x = snip_x < pointer_x ? snip_x : pointer_x;
    *y = snip_y < pointer_y ? snip_y : pointer_y;
    *w = (snip_x > pointer_x ? snip_x : pointer_x) - *x + 1;
    *h = (snip_y > pointer_y ? snip_y : pointer_y) - *y + 1;
}

/* The window under the pointer, as far as it is on the screen. */
static int snip_window_rect(int *x, int *y, int *w, int *h) {
    int slot = on_tools(pointer_x, pointer_y) ? -1 : window_at(pointer_x, pointer_y);
    if (slot < 0) return -1;
    outer_rect(&windows[slot], x, y, w, h);
    if (*x < 0) *w += *x, *x = 0;
    if (*y < 0) *h += *y, *y = 0;
    if (*x + *w > screen.width) *w = screen.width - *x;
    if (*y + *h > screen.height) *h = screen.height - *y;
    return slot;
}

static void snip_start(void) {
    if (rec_client >= 0) { /* (the same keys end it) */
        record_stop();
        return;
    }
    set_menu(0);
    close_panel();
    wait_until = 0;
    snip_window = 0;
    snipping = 1;
    touched(0, 0, screen.width, screen.height);
}

static void snip_take(int x, int y, int w, int h) {
    if (snip_video) {
        char text[100];
        snprintf(text, sizeof(text), "record --part %d %d %d %d", x, y, w, h);
        if (gui_launch(text) < 0) add_toast("Could not start the recorder");
    } else {
        redraw(); /* (without the shading) */
        save_shot(x, y, w, h);
    }
}

static void snip_chosen(int x, int y, int w, int h) {
    snipping = 0;
    touched(0, 0, screen.width, screen.height);
    if (w < 4 || h < 4 || (snip_video && (w < 16 || h < 16))) return;
    if (!snip_delay) {
        snip_take(x, y, w, h);
        return;
    }
    wait_until = uptime_ms() + (u64)snip_delay * 1000;
    wait_shown = snip_delay;
    wait_x = x;
    wait_y = y;
    wait_w = w;
    wait_h = h;
}

static void touch_wait(void) { touched(screen.width / 2 - 40, 16, 80, 80); }

/* Each time around the main loop; how long it may wait. */
static int snip_tick(int wait) {
    if (!wait_until) return wait;
    u64 now = uptime_ms();
    if (now >= wait_until) {
        wait_until = 0;
        touch_wait();
        snip_take(wait_x, wait_y, wait_w, wait_h);
        return wait;
    }
    int left = (int)((wait_until - now + 999) / 1000);
    if (left != wait_shown) {
        wait_shown = left;
        touch_wait();
    }
    int next = (int)((wait_until - now) % 1000) + 1;
    return wait < 0 || wait > next ? next : wait;
}

static void snip_event(int pressed, int released) {
    touched(0, 0, screen.width, screen.height);
    int x, y, w, h, on = bar_at(pointer_x, pointer_y);
    if (snipping == 2) {
        if (!(released & MOUSE_LEFT)) return;
        snip_rect(&x, &y, &w, &h);
        snip_chosen(x, y, w, h);
    } else if (pressed & MOUSE_RIGHT) {
        snipping = 0;
    } else if (!(pressed & MOUSE_LEFT)) {
        return;
    } else if (on == BAR_PART || on == BAR_WINDOW) {
        snip_window = on == BAR_WINDOW;
    } else if (on == BAR_ALL) {
        snip_chosen(0, 0, screen.width, screen.height);
    } else if (on == BAR_DELAY) {
        int i = 0;
        while (i < 3 && SNIP_DELAYS[i] != snip_delay) i++;
        snip_delay = SNIP_DELAYS[(i + 1) % 4];
    } else if (on == BAR_PICTURE || on == BAR_VIDEO) {
        snip_video = on == BAR_VIDEO;
    } else if (on == BAR_CLOSE) {
        snipping = 0;
    } else if (on_tools(pointer_x, pointer_y)) {
        return;
    } else if (snip_window) {
        int slot = snip_window_rect(&x, &y, &w, &h);
        if (slot < 0) return;
        raise_window(slot);
        snip_chosen(x, y, w, h);
    } else {
        snip_x = pointer_x;
        snip_y = pointer_y;
        snipping = 2;
    }
}

static void snip_key(int key) {
    touched(0, 0, screen.width, screen.height);
    if (key == KEY_ESCAPE) snipping = 0;
    if (snipping != 1) return;
    int c = tolower(key & 255);
    if (key >= 256) return;
    if (c == 'p') snip_window = 0;
    else if (c == 'w') snip_window = 1;
    else if (c == 'd') {
        int i = 0;
        while (i < 3 && SNIP_DELAYS[i] != snip_delay) i++;
        snip_delay = SNIP_DELAYS[(i + 1) % 4];
    } else if (c == 'v') snip_video = !snip_video;
    else if (c == 's' || c == '\r' || c == '\n') snip_chosen(0, 0, screen.width, screen.height);
}

static void draw_bar(canvas *v, int ox, int oy) {
    draw_card(v, (screen.width - bar_w()) / 2 + ox, BAR_Y + oy, bar_w(), BAR_H);
    char delay[24];
    if (snip_delay) snprintf(delay, sizeof(delay), "In %d seconds", snip_delay);
    else snprintf(delay, sizeof(delay), "Right away");
    const char *names[BAR_COUNT] = {"A part", "A window", "Whole screen", delay, "Picture", "Video", ""};
    int over = bar_at(pointer_x, pointer_y);
    for (int i = 0; i < BAR_COUNT; i++) {
        int x, y, w, h;
        bar_rect(i, &x, &y, &w, &h);
        int on = (i == BAR_PART && !snip_window) || (i == BAR_WINDOW && snip_window) || (i == BAR_PICTURE && !snip_video) || (i == BAR_VIDEO && snip_video);
        ui_button(v, x + ox, y + oy, w, h, names[i], (over == i ? UI_LIT : 0) | (on ? UI_ON : 0));
        if (i == BAR_CLOSE)
            for (int k = 0; k < 9; k++) {
                fill_rect(v, x + w / 2 - 5 + k + ox, y + h / 2 - 4 + k + oy, 2, 1, UI_DARK);
                fill_rect(v, x + w / 2 + 3 - k + ox, y + h / 2 - 4 + k + oy, 2, 1, UI_DARK);
            }
    }
    const char *hint = snip_window ? "Click on the window (Esc: never mind)" : "Drag over the part to keep (Esc: never mind)";
    int wide = text_w(hint) + 28;
    ui_box(v, (screen.width - wide) / 2 + ox, BAR_Y + BAR_H + 8 + oy, wide, 26, 5, 0x30101820, 0x30101820);
    text_middle(v, ox, screen.width, BAR_Y + BAR_H + 13 + oy, hint, UI_LIGHT);
}

static void draw_snip(canvas *v, int ox, int oy) {
    int x, y, w, h, some = snipping == 2;
    if (some) snip_rect(&x, &y, &w, &h);
    else if (snip_window) some = snip_window_rect(&x, &y, &w, &h) >= 0;
    if (some) {
        tint(v, ox, oy, screen.width, y, 0, 120);
        tint(v, ox, y + oy, x, h, 0, 120);
        tint(v, x + w + ox, y + oy, screen.width - x - w, h, 0, 120);
        tint(v, ox, y + h + oy, screen.width, screen.height - y - h, 0, 120);
        draw_rect(v, x - 1 + ox, y - 1 + oy, w + 2, h + 2, 0xFFFFFF);
        if (snipping == 2) {
            char size[32];
            snprintf(size, sizeof(size), "%d x %d", w, h);
            text_at(v, x + ox + 4, (y > 20 ? y - 20 : y + 4) + oy, size, UI_LIGHT);
        }
    } else {
        tint(v, ox, oy, screen.width, screen.height, 0, 120);
    }
    if (snipping == 1) draw_bar(v, ox, oy);
}

static void draw_wait(canvas *v, int ox, int oy) {
    if (!wait_until) return;
    char text[8];
    snprintf(text, sizeof(text), "%d", wait_shown);
    draw_card(v, screen.width / 2 - 32 + ox, 24 + oy, 64, 64);
    ui_text(v, screen.width / 2 - ui_text_width(text, 32, 1) / 2 + ox, 24 + 14 + oy, text, 32, 1, UI_DARK);
}

/* ---- the shortcuts ---- */

static int help_open;

/* What keys do; with a name from KEY_ACTIONS (keys.h) the keys are those that
   the person chose. */
static const char *HELP[][3] = {
    {"Super", "Start menu (then type to search)"},
    {"Super+R", "Run something by its name", "run"},
    {"Super+X", "Tools for looking after the computer", "tools"},
    {"Super+arrows", "Snap the window: halves, quarters, all"},
    {"Super+Z", "Share the screen between windows", "layouts"},
    {"Super+Y", "Windows share this desktop by themselves, or not", "tiles"},
    {"Super+G", "One window floats above the others, or not", "float"},
    {"Alt+Tab", "Switch windows"},
    {"Alt+F4", "Close the window"},
    {"Super+Tab", "All windows and desktops", "overview"},
    {"Super+D", "Show the desktop, and back", "desktop"},
    {"Super+1 to 9", "The program at that place on the taskbar"},
    {"Ctrl+Super+1 to 4", "Go to that desktop"},
    {"Super+Shift+1 to 4", "Send the window to that desktop"},
    {"Ctrl+Super+left/right", "The desktop before or after"},
    {"Super+A", "Quick settings", "quick"},
    {"Super+V", "What was copied lately, to paste again", "clipboard"},
    {"Super+E", "Files", "files"},
    {"Super+T, Ctrl+Alt+T", "Terminal", "terminal"},
    {"Super+B", "Web browser", "browser"},
    {"Super+I", "Control panel", "control"},
    {"Ctrl+Shift+Esc", "Task manager"},
    {"Super+.", "Emoji and other characters", "emoji"},
    {"Super+Space", "The next keyboard layout"},
    {"Super+L", "Lock", "lock"},
    {"Super+F1", "Help", "help"},
    {"Print Screen", "Save a picture of the screen"},
    {"Alt+Print Screen", "Save a picture of the window"},
    {"Super+Shift+S", "Picture or video of a part, a window or all", "snip"},
    {"Super+plus, minus, 0", "Magnify the screen: more, less, off"},
    {"Super+/", "This list", "list"},
};
#define HELP_COUNT (int)(sizeof(HELP) / sizeof(HELP[0]))
#define HELP_W 600
#define HELP_ROW 21
#define HELP_H (HELP_COUNT * HELP_ROW + 88)

static void set_help(int open) {
    help_open = open;
    touch_card((screen.width - HELP_W) / 2, work_top() + (work_height() - HELP_H) / 2, HELP_W, HELP_H);
}

static void draw_help(canvas *v, int ox, int oy) {
    int x = (screen.width - HELP_W) / 2 + ox, y = work_top() + (work_height() - HELP_H) / 2 + oy;
    draw_card(v, x, y, HELP_W, HELP_H);
    ui_icon(v, x + 18, y + 10, 24, ICON_HELP);
    ui_text(v, x + 52, y + 14, "Keyboard shortcuts", 15, 1, UI_DARK);
    ui_box(v, x + 20, y + 42, HELP_W - 40, 1, 0, UI_LINE, UI_LINE);
    for (int i = 0; i < HELP_COUNT; i++) {
        char keys[60];
        if (HELP[i][2]) keys_for(key_choice, key_choices, HELP[i][2], keys);
        text_at(v, x + 20, y + 52 + i * HELP_ROW, !HELP[i][2] ? HELP[i][0] : keys[0] ? keys : "(none)", UI_ACCENT);
        text_at(v, x + 250, y + 52 + i * HELP_ROW, HELP[i][1], UI_DARK);
    }
    text_at(v, x + 20, y + HELP_H - 28, "Click here to change them, or to give a program its own", UI_ACCENT);
}

/* ---- keys that are the desktop's own, whatever window is in front ---- */

/* The Run box, or the one that is open already. */
static void run_box(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && !strcmp(window_program(&windows[i]), "run")) {
            raise_window(i);
            return;
        }
    set_menu(0);
    launch("run");
}

/* All windows but the one in front go away. */
static void only_this(int slot) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && i != slot && shown(&windows[i])) minimize(i);
}

/* What the person can put on other keys. */
static void key_action(const char *does) {
    int window = focused >= 0 && windows[focused].used;
#define DOES(id) (!strcmp(does, "@" id))
    if (does[0] == '/' && !strchr(does, ' ')) { if (gui_open(does) < 0) launch(does); }
    else if (does[0] != '@') launch(does);
    else if (DOES("files") || DOES("terminal") || DOES("browser") || DOES("control") || DOES("help")) launch(does + 1);
    else if (DOES("run")) run_box();
    else if (DOES("list")) set_help(!help_open);
    else if (DOES("tools")) set_menu(0), popup_for_tools();
    else if (DOES("overview")) set_overview(1);
    else if (DOES("desktop")) show_desktop();
    else if (DOES("only")) { if (window) only_this(focused); }
    else if (DOES("layouts")) { if (window) open_layouts(focused); }
    else if (DOES("tiles")) set_tiling(!tiling_here());
    else if (DOES("float")) { if (window) windows[focused].floats = !windows[focused].floats; }
    else if (DOES("quick")) open_panel(TRAY_QUICK);
    else if (DOES("notices")) open_panel(TRAY_CLOCK);
    else if (DOES("clipboard")) set_clips(!clips_open);
    else if (DOES("emoji")) set_emoji(!emo_open);
    else if (DOES("snip")) snip_start();
    else if (DOES("lock")) lock_screen();
    else if (DOES("display")) launch("control display");
    else if (DOES("seeing")) launch("control seeing");
}

/* 1 if the key was one of them. */
static int desktop_key(int key) {
    int super = mods & MOD_SUPER, window = focused >= 0 && windows[focused].used;
    if (catching >= 0) {
        if (catching == focused && window && windows[catching].id == catching_id) return key == KEY_SUPER;
        catching = -1;
    }
    if (super || (mods & MOD_ALT)) {
        const char *does = keys_do(key_choice, key_choices, key, mods);
        if (does) {
            key_action(does);
            return 1;
        }
    }
    if (key == KEY_SUPER) {
        set_menu(!menu_open);
        return 1;
    }
    if (key == KEY_VOLUME_UP || key == KEY_VOLUME_DOWN || key == KEY_VOLUME_MUTE) {
        volume_key(key);
        return 1;
    }
    if (key == KEY_PRINT) {
        if ((mods & MOD_ALT) && window) {
            int x, y, w, h;
            outer_rect(&windows[focused], &x, &y, &w, &h);
            save_shot(x, y, w, h);
        } else if (super || (mods & MOD_SHIFT)) {
            snip_start();
        } else {
            save_shot(0, 0, screen.width, screen.height);
        }
        return 1;
    }
    if (key == KEY_F1 + 3 && (mods & MOD_ALT)) {
        if (window) send_to(windows[focused].client, MSG_CLOSE, windows[focused].id, 0, 0, 0, NULL);
        return 1;
    }
    if ((mods & (MOD_CTRL | MOD_ALT)) == (MOD_CTRL | MOD_ALT) && key == ('t' & 31)) {
        launch("terminal");
        return 1;
    }
    if (key == KEY_ESCAPE && (mods & (MOD_CTRL | MOD_SHIFT)) == (MOD_CTRL | MOD_SHIFT)) {
        launch("monitor");
        return 1;
    }
    if (key == KEY_ESCAPE && mods == MOD_CTRL) { /* (for keyboards without Super) */
        set_menu(!menu_open);
        return 1;
    }
    if (key == KEY_DELETE && (mods & (MOD_CTRL | MOD_ALT)) == (MOD_CTRL | MOD_ALT)) {
        set_menu(0);
        popup_for_trouble();
        return 1;
    }
    if (key == ' ' && mods == MOD_ALT && window) {
        popup_for_window(focused, windows[focused].x, windows[focused].y);
        return 1;
    }
    if (!super) return 0;
    if ((mods & MOD_CTRL) && (key == KEY_LEFT || key == KEY_RIGHT)) {
        show_desk(desk + (key == KEY_LEFT ? -1 : 1));
        return 1;
    }
    if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) {
        if (window && !tile_key(focused, key, mods & MOD_SHIFT)) snap_key(focused, key);
        return 1;
    }
    static const char SHIFTED[] = "!@#$";
    if (key >= '1' && key <= '9' && !(mods & (MOD_SHIFT | MOD_CTRL))) {
        tasks_build();
        task_use(key - '1', 1);
        return 1;
    }
    for (int i = 0; i < DESKS; i++) {
        if (key == '1' + i && (mods & MOD_CTRL)) show_desk(i);
        else if ((key == '1' + i || key == SHIFTED[i]) && window) move_to_desk(focused, i);
    }
    if (key < 32 && key > 0) key += 'a' - 1; /* (Ctrl held too) */
    switch (tolower(key)) {
    case 'm': show_desktop(); break; /* (second keys for the same; the first ones are in KEY_ACTIONS) */
    case ';': set_emoji(!emo_open); break;
    case 's': set_menu(1); break;
    case '+': case '=': zoom_step(1); break;
    case '-': case '_': zoom_step(-1); break;
    case '0': zoom_step(0); break;
    case '?': set_help(!help_open); break;
    }
    return 1; /* (nothing typed with Super held is for a window) */
}
