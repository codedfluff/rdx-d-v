/* desktop/shot.c - pictures of the screen, and the list of shortcuts
   (part of desktop.c). */

#define SHOTS_FOLDER "/Pictures"

static void save_shot(int x, int y, int w, int h) {
    char now[20], path[80], text[120];
    format_time(local_time(), now);
    for (int i = 0; now[i]; i++)
        if (now[i] == ':') now[i] = '.';
    now[10] = '-';
    mkdir(SHOTS_FOLDER);
    snprintf(path, sizeof(path), SHOTS_FOLDER "/Screenshot-%s.png", now);
    if (png_save(path, &frame, x, y, w, h) == 0) snprintf(text, sizeof(text), "Saved in Pictures:\n%s", path + strlen(SHOTS_FOLDER) + 1);
    else snprintf(text, sizeof(text), "Could not save the screenshot: %s", last_error());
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
        draw_text(v, (screen.width - 48 * CHAR_WIDTH) / 2 + ox, 40 + oy, "Drag over the part to keep (Esc: never mind)", 0xFFFFFF);
    }
}

/* ---- the shortcuts ---- */

static int help_open;

static const char *HELP[][2] = {
    {"Super", "Start menu (then type to search)"},
    {"Super + arrows", "Snap the window: halves, quarters, all"},
    {"Alt + Tab", "Switch windows"},
    {"Alt + F4", "Close the window"},
    {"Super + D", "Show the desktop, and back"},
    {"Super + 1 to 4", "Go to that desktop"},
    {"Super + Shift + 1 to 4", "Send the window to that desktop"},
    {"Ctrl + Super + left/right", "The desktop before or after"},
    {"Super + E", "Files"},
    {"Super + T, Ctrl + Alt + T", "Terminal"},
    {"Super + B", "Web browser"},
    {"Super + I", "Control panel"},
    {"Ctrl + Shift + Esc", "Task manager"},
    {"Super + L", "Lock"},
    {"Print Screen", "Save a picture of the screen"},
    {"Alt + Print Screen", "Save a picture of the window"},
    {"Super + Shift + S", "Save a part of the screen"},
    {"Super + /", "This list"},
};
#define HELP_COUNT (int)(sizeof(HELP) / sizeof(HELP[0]))
#define HELP_W 600
#define HELP_H (HELP_COUNT * 24 + 64)

static void set_help(int open) {
    help_open = open;
    touched((screen.width - HELP_W) / 2, (work_height() - HELP_H) / 2, HELP_W + 6, HELP_H + 6);
}

static void draw_help(canvas *v, int ox, int oy) {
    int x = (screen.width - HELP_W) / 2 + ox, y = (work_height() - HELP_H) / 2 + oy;
    tint(v, x + 5, y + 5, HELP_W, HELP_H, 0, 110);
    fill_rect(v, x, y, HELP_W, HELP_H, 0x0E1118);
    fill_rect(v, x + 1, y + 1, HELP_W - 2, HELP_H - 2, COLOR_MENU);
    draw_text(v, x + 20, y + 16, "Keyboard shortcuts", COLOR_TEXT);
    fill_rect(v, x + 20, y + 40, HELP_W - 40, 1, 0x343C50);
    for (int i = 0; i < HELP_COUNT; i++) {
        draw_text(v, x + 20, y + 52 + i * 24, HELP[i][0], 0x9FB8F0);
        draw_text(v, x + 250, y + 52 + i * 24, HELP[i][1], COLOR_TEXT);
    }
}

/* ---- keys that are the desktop's own, whatever window is in front ---- */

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
    for (int i = 0; i < DESKS; i++) {
        if (key == '1' + i && !(mods & MOD_SHIFT)) show_desk(i);
        else if ((key == '1' + i || key == SHIFTED[i]) && window) move_to_desk(focused, i);
    }
    if (key < 32 && key > 0) key += 'a' - 1; /* (Ctrl held too) */
    switch (tolower(key)) {
    case 'd': case 'm': show_desktop(); break;
    case 'e': launch("files"); break;
    case 't': launch("terminal"); break;
    case 'b': launch("browser"); break;
    case 'i': launch("control"); break;
    case 'l': lock_screen(); break;
    case 'r': set_menu(1); break;
    case 's':
        if (mods & MOD_SHIFT) snip_start();
        else set_menu(1);
        break;
    case '/': case '?': set_help(!help_open); break;
    }
    return 1; /* (nothing typed with Super held is for a window) */
}
