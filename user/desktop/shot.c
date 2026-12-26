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
        add_notice("Screenshot saved", path, ICON_PICTURE, path);
        return;
    }
    snprintf(text, sizeof(text), "Could not save the screenshot: %s", last_error());
    add_toast(text);
}

/* ---- a part of the screen, chosen by dragging ---- */

static int snipping; /* 1: waiting for the drag, 2: dragging */
static int snip_x, snip_y;

static void snip_rect(int *x, int *y, int *w, int *h) {
    *x = snip_x < pointer_x ? snip_x : pointer_x;
    *y = snip_y < pointer_y ? snip_y : pointer_y;
    *w = (snip_x > pointer_x ? snip_x : pointer_x) - *x + 1;
    *h = (snip_y > pointer_y ? snip_y : pointer_y) - *y + 1;
}

static void snip_start(void) {
    snipping = 1;
    touched(0, 0, screen.width, screen.height);
}

static void snip_event(int pressed, int released) {
    if (snipping == 1 && (pressed & MOUSE_LEFT)) {
        snip_x = pointer_x;
        snip_y = pointer_y;
        snipping = 2;
    } else if ((pressed & MOUSE_RIGHT) || (snipping == 1 && pressed)) {
        snipping = 0;
    } else if (snipping == 2 && (released & MOUSE_LEFT)) {
        int x, y, w, h;
        snip_rect(&x, &y, &w, &h);
        snipping = 0;
        touched(0, 0, screen.width, screen.height);
        redraw(); /* (without the shading) */
        if (w > 3 && h > 3) save_shot(x, y, w, h);
    }
    touched(0, 0, screen.width, screen.height);
}

static void draw_snip(canvas *v, int ox, int oy) {
    if (snipping == 2) {
        int x, y, w, h;
        snip_rect(&x, &y, &w, &h);
        tint(v, ox, oy, screen.width, y, 0, 120);
        tint(v, ox, y + oy, x, h, 0, 120);
        tint(v, x + w + ox, y + oy, screen.width - x - w, h, 0, 120);
        tint(v, ox, y + h + oy, screen.width, screen.height - y - h, 0, 120);
        draw_rect(v, x - 1 + ox, y - 1 + oy, w + 2, h + 2, 0xFFFFFF);
    } else {
        tint(v, ox, oy, screen.width, screen.height, 0, 120);
        text_middle(v, ox, screen.width, 40 + oy, "Drag over the part to keep (Esc: never mind)", UI_LIGHT);
    }
}

/* ---- the shortcuts ---- */

static int help_open;

static const char *HELP[][2] = {
    {"Super", "Start menu (then type to search)"},
    {"Super + R", "Run something by its name"},
    {"Super + X", "Tools for looking after the computer"},
    {"Super + arrows", "Snap the window: halves, quarters, all"},
    {"Super + Z", "Share the screen between windows"},
    {"Alt + Tab", "Switch windows"},
    {"Alt + F4", "Close the window"},
    {"Super + Tab", "All windows and desktops"},
    {"Super + D", "Show the desktop, and back"},
    {"Super + 1 to 9", "The program at that place on the taskbar"},
    {"Ctrl + Super + 1 to 4", "Go to that desktop"},
    {"Super + Shift + 1 to 4", "Send the window to that desktop"},
    {"Ctrl + Super + left/right", "The desktop before or after"},
    {"Super + A", "Quick settings"},
    {"Super + V", "What was copied lately, to paste again"},
    {"Super + E", "Files"},
    {"Super + T, Ctrl + Alt + T", "Terminal"},
    {"Super + B", "Web browser"},
    {"Super + I", "Control panel"},
    {"Ctrl + Shift + Esc", "Task manager"},
    {"Super + .", "Emoji and other characters"},
    {"Super + Space", "The next keyboard layout"},
    {"Super + L", "Lock"},
    {"Super + F1", "Help"},
    {"Print Screen", "Save a picture of the screen"},
    {"Alt + Print Screen", "Save a picture of the window"},
    {"Super + Shift + S", "Save a part of the screen"},
    {"Super + plus, minus, 0", "Magnify the screen: more, less, off"},
    {"Super + /", "This list"},
};
#define HELP_COUNT (int)(sizeof(HELP) / sizeof(HELP[0]))
#define HELP_W 600
#define HELP_ROW 21
#define HELP_H (HELP_COUNT * HELP_ROW + 64)

static void set_help(int open) {
    help_open = open;
    touch_card((screen.width - HELP_W) / 2, (work_height() - HELP_H) / 2, HELP_W, HELP_H);
}

static void draw_help(canvas *v, int ox, int oy) {
    int x = (screen.width - HELP_W) / 2 + ox, y = (work_height() - HELP_H) / 2 + oy;
    draw_card(v, x, y, HELP_W, HELP_H);
    ui_icon(v, x + 18, y + 10, 24, ICON_HELP);
    ui_text(v, x + 52, y + 14, "Keyboard shortcuts", 15, 1, UI_DARK);
    ui_box(v, x + 20, y + 42, HELP_W - 40, 1, 0, UI_LINE, UI_LINE);
    for (int i = 0; i < HELP_COUNT; i++) {
        text_at(v, x + 20, y + 52 + i * HELP_ROW, HELP[i][0], UI_ACCENT);
        text_at(v, x + 250, y + 52 + i * HELP_ROW, HELP[i][1], UI_DARK);
    }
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

/* 1 if the key was one of them. */
static int desktop_key(int key) {
    int super = mods & MOD_SUPER, window = focused >= 0 && windows[focused].used;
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
        if (window) snap_key(focused, key);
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
    if (key == '\t' && !(mods & MOD_CTRL)) {
        set_overview(1);
        return 1;
    }
    if (key == KEY_F1) {
        launch("help");
        return 1;
    }
    if (key == KEY_HOME) {
        if (window) only_this(focused);
        return 1;
    }
    if (key < 32 && key > 0) key += 'a' - 1; /* (Ctrl held too) */
    switch (tolower(key)) {
    case 'd': case 'm': show_desktop(); break;
    case 'a': open_panel(TRAY_QUICK); break;
    case 'z': if (window) open_layouts(focused); break;
    case 'v': set_clips(!clips_open); break;
    case '.': case ';': set_emoji(!emo_open); break;
    case 'e': launch("files"); break;
    case 't': launch("terminal"); break;
    case 'b': launch("browser"); break;
    case 'i': launch("control"); break;
    case 'l': lock_screen(); break;
    case 'r': run_box(); break;
    case 'x': set_menu(0); popup_for_tools(); break;
    case 'n': open_panel(TRAY_CLOCK); break;
    case 'p': launch("control display"); break;
    case 'u': launch("control seeing"); break;
    case 's':
        if (mods & MOD_SHIFT) snip_start();
        else set_menu(1);
        break;
    case '+': case '=': zoom_step(1); break;
    case '-': case '_': zoom_step(-1); break;
    case '0': zoom_step(0); break;
    case '/': case '?': set_help(!help_open); break;
    }
    return 1; /* (nothing typed with Super held is for a window) */
}
