/* desktop/start.c - the start menu (part of desktop.c).

   It opens with the programs; typing searches: programs, pages of the
   Control panel, files and folders, sums ("12*7.5"), and Lock, Log out,
   Restart, Shut down. Enter opens what is picked; Up and Down pick, Right
   and Left go to the places at the right and back. "All programs" lists
   everything in the programs folder. */

enum { FOUND_RUN, FOUND_OPEN, FOUND_COPY, FOUND_POWER };

typedef struct {
    int kind;
    char label[48], detail[44];
    char what[200]; /* the command, the path or the text to copy */
    int icon;
} Found;

#define FOUND_MAX 160
static Found found[FOUND_MAX];
static int found_count, menu_pick;
static int menu_all;    /* every program is listed */
static int menu_scroll; /* the first row shown */
static char menu_query[60];
static void popup_for_power(int right, int bottom);

/* Pages of the Control panel, by what people call them. */
static const struct { const char *label, *words, *command; } PAGES[] = {
    {"System information", "about version memory processor", "control system"},
    {"Network settings", "internet ip address dns wifi ethernet", "control network"},
    {"Devices", "hardware drivers pci", "control devices"},
    {"USB devices", "flash drive eject", "control usb"},
    {"Storage", "disk space drive", "control storage"},
    {"Display settings", "screen resolution mode", "control display"},
    {"Power settings", "sleep idle blank", "control power"},
    {"Mouse and keyboard", "layout pointer speed repeat language", "control input"},
    {"Sound settings", "volume speaker mute loud", "control sound"},
    {"Date and time", "clock zone sync", "control time"},
    {"Background and lock screen", "wallpaper password desktop theme", "control desktop"},
};
#define PAGE_COUNT (int)(sizeof(PAGES) / sizeof(PAGES[0]))

/* ---- the files, listed once each time the menu is searched ---- */

#define INDEX_MAX 1500
static char (*file_index)[120];
static signed char index_folder[INDEX_MAX];
static int index_count, index_ready;

static void index_from(const char *dir, int depth) {
    if (chdir(dir) != 0) return;
    int first = index_count;
    char name[100];
    i64 size;
    for (int i = 0; index_count < INDEX_MAX && (size = file_list(i, name, sizeof(name))) != -1; i++) {
        if (!strcmp(dir, "/") && !strcmp(name, "proc")) continue;
        if (strlen(dir) + strlen(name) + 2 > sizeof(file_index[0])) continue;
        snprintf(file_index[index_count], sizeof(file_index[0]), "%s%s%s", dir, dir[1] ? "/" : "", name);
        index_folder[index_count++] = size == -2;
    }
    int last = index_count;
    for (int i = first; i < last && depth > 0; i++)
        if (index_folder[i]) index_from(file_index[i], depth - 1);
}

static void index_files(void) {
    if (index_ready) return;
    index_ready = 1;
    index_count = 0;
    if (!file_index) file_index = malloc(INDEX_MAX * sizeof(file_index[0]));
    if (!file_index) return;
    char here[200];
    getcwd(here, sizeof(here));
    index_from("/", 4);
    chdir(here);
}

/* ---- a small calculator ---- */

static const char *sum_at;
static int sum_bad;

static double sum_expression(void);

static void sum_space(void) {
    while (*sum_at == ' ') sum_at++;
}

static double sum_value(void) {
    sum_space();
    if (*sum_at == '-') {
        sum_at++;
        return -sum_value();
    }
    if (*sum_at == '(') {
        sum_at++;
        double v = sum_expression();
        sum_space();
        if (*sum_at == ')') sum_at++;
        else sum_bad = 1;
        return v;
    }
    double v = 0, place = 1;
    int digits = 0;
    for (; *sum_at >= '0' && *sum_at <= '9'; sum_at++, digits++) v = v * 10 + (*sum_at - '0');
    if (*sum_at == '.')
        for (sum_at++; *sum_at >= '0' && *sum_at <= '9'; sum_at++, digits++) v += (*sum_at - '0') * (place /= 10);
    if (!digits) sum_bad = 1;
    return v;
}

static double sum_product(void) {
    double v = sum_value();
    for (;;) {
        sum_space();
        if (*sum_at == '*' || *sum_at == 'x') {
            sum_at++;
            v *= sum_value();
        } else if (*sum_at == '/') {
            sum_at++;
            double by = sum_value();
            if (by == 0) sum_bad = 1;
            else v /= by;
        } else {
            return v;
        }
    }
}

static double sum_expression(void) {
    double v = sum_product();
    for (;;) {
        sum_space();
        if (*sum_at == '+') {
            sum_at++;
            v += sum_product();
        } else if (*sum_at == '-') {
            sum_at++;
            v -= sum_product();
        } else {
            return v;
        }
    }
}

/* The answer to a sum, as text; 0 if the text is not one. */
static int work_out(const char *text, char *out, int max) {
    int operators = 0;
    for (const char *p = text; *p; p++) {
        if (!strchr("0123456789.+-*/x() ", *p)) return 0;
        operators += p > text && strchr("+-*/x", *p) != NULL;
    }
    if (!operators) return 0;
    sum_at = text;
    sum_bad = 0;
    double v = sum_expression();
    sum_space();
    if (sum_bad || *sum_at || v > 1e15 || v < -1e15) return 0;
    int minus = v < 0;
    if (minus) v = -v;
    i64 whole = (i64)v, part = (i64)((v - (double)whole) * 1000000 + 0.5);
    if (part >= 1000000) {
        whole++;
        part -= 1000000;
    }
    int n = 0;
    char digits[24], fraction[8];
    do digits[n++] = (char)('0' + whole % 10);
    while (whole /= 10);
    int at = 0;
    if (minus) out[at++] = '-';
    while (n && at < max - 9) out[at++] = digits[--n];
    if (part) {
        for (int i = 5; i >= 0; i--, part /= 10) fraction[i] = (char)('0' + part % 10);
        int last = 6;
        while (last && fraction[last - 1] == '0') last--;
        out[at++] = '.';
        for (int i = 0; i < last; i++) out[at++] = fraction[i];
    }
    out[at] = 0;
    return 1;
}

/* ---- searching ---- */

/* Where `words` has `query` (any case): 2 at the start of a word, 1
   inside one, 0 nowhere. */
static int matches(const char *words, const char *query) {
    int best = 0;
    for (int i = 0; words[i]; i++) {
        int k = 0;
        while (query[k] && tolower((unsigned char)words[i + k]) == tolower((unsigned char)query[k])) k++;
        if (query[k]) continue;
        if (i == 0 || words[i - 1] == ' ' || words[i - 1] == '-' || words[i - 1] == '_') return 2;
        best = 1;
    }
    return best;
}

static void add_found(int kind, const char *label, const char *detail, const char *what, int icon) {
    if (found_count >= FOUND_MAX) return;
    Found *f = &found[found_count++];
    f->kind = kind;
    snprintf(f->label, sizeof(f->label), "%s", label);
    snprintf(f->detail, sizeof(f->detail), "%s", detail);
    snprintf(f->what, sizeof(f->what), "%s", what);
    f->icon = icon;
}

/* A program file's name without its ending; 0 if it is one of APPS (which
   are listed by their proper names). */
static int plain_name(const char *path, char *out, int max) {
    snprintf(out, (size_t)max, "%s", strrchr(path, '/') + 1);
    out[strlen(out) - 4] = 0;
    for (int k = 0; k < APP_COUNT; k++)
        if (!strcmp(APPS[k].command, out)) return 0;
    return 1;
}

static void list_all_programs(void) {
    index_files();
    for (int i = 0; i < APP_COUNT; i++) add_found(FOUND_RUN, APPS[i].label, "", APPS[i].command, APPS[i].icon);
    int first = found_count;
    for (int i = 0; i < index_count; i++) {
        char plain[100];
        if (index_folder[i] || !ends_with_any_case(file_index[i], ".exe") || !plain_name(file_index[i], plain, sizeof(plain))) continue;
        add_found(FOUND_RUN, plain, "", file_index[i], ui_icon_for_command(plain));
        for (int k = found_count - 1; k > first && strcmp(found[k].label, found[k - 1].label) < 0; k--) { /* (in order) */
            Found swap = found[k];
            found[k] = found[k - 1];
            found[k - 1] = swap;
        }
    }
}

static void menu_search(void) {
    found_count = 0;
    menu_pick = 0;
    menu_scroll = 0;
    const char *q = menu_query;
    if (!*q) {
        if (menu_all) list_all_programs();
        else for (int i = 0; i < APP_COUNT && i < 9; i++) add_found(FOUND_RUN, APPS[i].label, "", APPS[i].command, APPS[i].icon);
        menu_pick = -1; /* (nothing until an arrow key or the pointer picks) */
        return;
    }
    char answer[40], text[60];
    if (work_out(q, answer, sizeof(answer))) {
        snprintf(text, sizeof(text), "= %s", answer);
        add_found(FOUND_COPY, text, "Enter copies it", answer, ICON_CALCULATOR);
    }
    index_files();
    static const struct { const char *label, *words, *what; int icon; } POWER[] = {
        {"Lock", "lock screen", "0", ICON_LOCK}, {"Log out", "log out off logout logoff sign", "1", ICON_LOG_OUT},
        {"Restart", "restart reboot", "2", ICON_RESTART}, {"Shut down", "shut down shutdown power turn off", "3", ICON_POWER},
    };
    for (int want = 2; want >= 1; want--) { /* (starts of words before the rest) */
        for (int i = 0; i < APP_COUNT; i++) {
            int a = matches(APPS[i].label, q), b = matches(APPS[i].command, q);
            if ((a > b ? a : b) == want) add_found(FOUND_RUN, APPS[i].label, "Program", APPS[i].command, APPS[i].icon);
        }
        for (int i = 0; i < PAGE_COUNT; i++) {
            int a = matches(PAGES[i].label, q), b = matches(PAGES[i].words, q);
            if ((a > b ? a : b) == want) add_found(FOUND_RUN, PAGES[i].label, "Settings", PAGES[i].command, ICON_CONTROL);
        }
        for (int i = 0; i < 4 && want == 2; i++)
            if (matches(POWER[i].words, q) == 2) add_found(FOUND_POWER, POWER[i].label, "", POWER[i].what, POWER[i].icon);
        for (int i = 0; i < index_count; i++) {
            const char *path = file_index[i];
            char plain[100];
            if (index_folder[i] || !ends_with_any_case(path, ".exe") || matches(strrchr(path, '/') + 1, q) != want) continue;
            if (plain_name(path, plain, sizeof(plain))) add_found(FOUND_RUN, plain, "Program", path, ui_icon_for_command(plain));
        }
        for (int i = 0; i < index_count; i++) {
            const char *path = file_index[i], *name = strrchr(path, '/') + 1;
            if (ends_with_any_case(name, ".exe") || matches(name, q) != want) continue;
            add_found(FOUND_OPEN, name, index_folder[i] ? "Folder" : "File", path, ui_icon_for_file(path, index_folder[i]));
        }
    }
}

/* ---- where things are ----

   Two columns, as on Windows 7: programs (or what the search found) on a
   light card at the left, with the search under them; places and the power
   button on the glass at the right. */

#define MENU_ROWS 9
#define MENU_ITEM_H 36
#define MENU_PAD 8
#define MENU_LEFT_W 276
#define MENU_RIGHT_W 172
#define MENU_ALL_H 32
#define MENU_SEARCH_H 42
#define MENU_PLACE_H 29
#define MENU_PICTURE 52
#define MENU_W (3 * MENU_PAD + MENU_LEFT_W + MENU_RIGHT_W)
#define MENU_H (2 * MENU_PAD + 8 + MENU_ROWS * MENU_ITEM_H + MENU_ALL_H + MENU_SEARCH_H)

static const struct { const char *label, *command, *about; int icon; } MENU_PLACES[] = {
    {"Documents", "files /Documents", "Your documents", ICON_DOCUMENTS},
    {"Pictures", "files /Pictures", "Pictures and screenshots", ICON_PICTURES},
    {"Music", "files /Music", "Sound files", ICON_MUSIC},
    {"Downloads", "files /Downloads", "What the browser saved", ICON_DOWNLOADS},
    {NULL, NULL, NULL, 0},
    {"Computer", "files /", "Every file and folder", ICON_COMPUTER},
    {"Task manager", "monitor", "What is running, and what it uses", ICON_MONITOR},
    {"Control panel", "control", "Settings for the screen, network, sound, time and more", ICON_CONTROL},
    {"Devices", "control devices", "The hardware in this computer and its drivers", ICON_PROGRAM},
    {"Keyboard shortcuts", "", "Keys that work everywhere (Super and /)", ICON_HELP},
};
#define MENU_PLACE_COUNT (int)(sizeof(MENU_PLACES) / sizeof(MENU_PLACES[0]))

enum { MENU_ON_NOTHING = -1, MENU_ON_ALL = 1000, MENU_ON_POWER, MENU_ON_POWER_MORE, MENU_ON_PLACE = 2000 };
static int menu_lit = MENU_ON_NOTHING; /* what else is under the pointer, or picked with Right */

static void menu_rect(int *x, int *y, int *w, int *h) {
    *w = MENU_W;
    *h = MENU_H;
    *x = 4;
    *y = work_height() - *h - 3;
}

static void menu_place_rect(int i, int *x, int *y, int *w, int *h) {
    int mx, my, mw, mh, above = 0;
    menu_rect(&mx, &my, &mw, &mh);
    for (int k = 0; k < i; k++) above += MENU_PLACES[k].label ? MENU_PLACE_H : 9;
    *x = mx + 2 * MENU_PAD + MENU_LEFT_W;
    *w = MENU_RIGHT_W;
    *y = my + 62 + above;
    *h = MENU_PLACE_H;
}

static void menu_power_rect(int more, int *x, int *y, int *w, int *h) {
    int mx, my, mw, mh;
    menu_rect(&mx, &my, &mw, &mh);
    *h = 28;
    *y = my + mh - MENU_PAD - *h - 4;
    *x = mx + mw - MENU_PAD - 30 - (more ? 0 : 108);
    *w = more ? 26 : 108;
}

/* A row of the list, MENU_ON_..., or MENU_ON_NOTHING. */
static int menu_at(int px, int py) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    int left = x + MENU_PAD, top = y + MENU_PAD + 4;
    if (px >= left && px < left + MENU_LEFT_W) {
        if (py < top) return MENU_ON_NOTHING;
        int row = (py - top) / MENU_ITEM_H;
        if (row < MENU_ROWS) return menu_scroll + row < found_count ? menu_scroll + row : MENU_ON_NOTHING;
        return !menu_query[0] && py < top + MENU_ROWS * MENU_ITEM_H + 4 + MENU_ALL_H ? MENU_ON_ALL : MENU_ON_NOTHING;
    }
    for (int more = 0; more < 2; more++) {
        menu_power_rect(more, &x, &y, &w, &h);
        if (inside(px, py, x, y, w, h)) return more ? MENU_ON_POWER_MORE : MENU_ON_POWER;
    }
    for (int i = 0; i < MENU_PLACE_COUNT; i++) {
        menu_place_rect(i, &x, &y, &w, &h);
        if (MENU_PLACES[i].label && inside(px, py, x, y, w, h)) return MENU_ON_PLACE + i;
    }
    return MENU_ON_NOTHING;
}

static void touch_menu(void) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    touched(x - 12, y - 40, w + 24, h + 52);
}

static void draw_menu(canvas *v, int ox, int oy) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    ui_shadow(v, x + ox, y + oy, w, h, 11, 120);
    draw_glass(v, x, y, w, h, ox, oy, 8, ROUND_TOP | ROUND_BOTTOM, 0x50264A74, 0x400A1B30);
    ui_box(v, x + 1 + ox, y + 1 + oy, w - 2, 60, 7, 0xA0FFFFFF, 0xF8FFFFFF); /* (the light on it) */
    ui_frame(v, x + ox, y + oy, w, h, 8, 0x30081426);
    ui_frame(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, 7, 0x90FFFFFF);

    /* The programs, or what was found. */
    int lx = x + MENU_PAD + ox, ly = y + MENU_PAD + oy, lh = h - 2 * MENU_PAD;
    ui_box(v, lx, ly, MENU_LEFT_W, lh, 4, 0xFFFFFF, 0xF6F9FC);
    ui_frame(v, lx, ly, MENU_LEFT_W, lh, 4, 0x203A5574);
    int top = ly + 4, rows = found_count - menu_scroll < MENU_ROWS ? found_count - menu_scroll : MENU_ROWS;
    int bar = found_count > MENU_ROWS ? 10 : 0;
    for (int i = 0; i < rows; i++) {
        const Found *f = &found[menu_scroll + i];
        int iy = top + i * MENU_ITEM_H, picked = menu_scroll + i == menu_pick;
        if (picked) draw_pick(v, lx + 4, iy, MENU_LEFT_W - 8 - bar, MENU_ITEM_H - 1);
        ui_icon(v, lx + 10, iy + 4, 28, f->icon);
        int room = MENU_LEFT_W - 56 - bar;
        if (f->detail[0]) {
            text_right(v, lx + MENU_LEFT_W - 12 - bar, iy + 10, f->detail, UI_GREY);
            room -= text_w(f->detail) + 8;
        }
        ui_text_fit(v, lx + 46, iy + 10, room, f->label, UI_SIZE, 0, UI_DARK);
    }
    if (bar) {
        int all = MENU_ROWS * MENU_ITEM_H, size = all * MENU_ROWS / found_count;
        if (size < 24) size = 24;
        ui_box(v, lx + MENU_LEFT_W - 10, top + (all - size) * menu_scroll / (found_count - MENU_ROWS), 6, size, 3, 0xB9C7D8, 0xA3B4C8);
    }
    if (!found_count) text_at(v, lx + 16, top + 12, "Nothing found. Enter searches the web.", UI_GREY);
    int ay = top + MENU_ROWS * MENU_ITEM_H + 4;
    ui_box(v, lx + 12, ay - 1, MENU_LEFT_W - 24, 1, 0, UI_LINE, UI_LINE);
    if (!menu_query[0]) {
        if (menu_lit == MENU_ON_ALL) draw_pick(v, lx + 4, ay + 2, MENU_LEFT_W - 8, MENU_ALL_H - 4);
        for (int i = 0; i < 5; i++) /* a little arrow: into the list, or back */
            ui_box(v, lx + (menu_all ? 23 - i : 19 + i), ay + 11 + i, 1, 9 - 2 * i, 0, 0x4A5F7A, 0x4A5F7A);
        text_at(v, lx + 46, ay + 8, menu_all ? "Back" : "All programs", UI_DARK);
    } else {
        char count[40];
        snprintf(count, sizeof(count), found_count == 1 ? "%d result" : "%d results", found_count);
        text_at(v, lx + 16, ay + 8, count, UI_GREY);
    }

    /* What is typed. */
    int sy = ly + lh - MENU_SEARCH_H + 4, sw = MENU_LEFT_W - 20;
    ui_box(v, lx + 10, sy, sw, 28, 3, 0xFFFFFF, 0xFFFFFF);
    ui_frame(v, lx + 10, sy, sw, 28, 3, menu_query[0] ? 0x3C7FB1 : 0x9FB2C8);
    int typed = 0;
    if (menu_query[0]) typed = ui_text(v, lx + 18, sy + 6, menu_query, UI_SIZE, 0, UI_DARK);
    else ui_text(v, lx + 22, sy + 6, "Search programs, files and settings", UI_SIZE, 0, 0x8394A9);
    ui_box(v, lx + 19 + typed, sy + 6, 1, 16, 0, UI_DARK, UI_DARK);
    ui_icon(v, lx + 10 + sw - 23, sy + 6, 16, ICON_SEARCH);

    /* The right column. */
    int rx = x + 2 * MENU_PAD + MENU_LEFT_W;
    ui_shadow(v, rx + (MENU_RIGHT_W - MENU_PICTURE) / 2 + ox, y - 26 + oy, MENU_PICTURE, MENU_PICTURE, 5, 90);
    ui_icon(v, rx + (MENU_RIGHT_W - MENU_PICTURE) / 2 + ox, y - 26 + oy, MENU_PICTURE, menu_lit >= MENU_ON_PLACE ? MENU_PLACES[menu_lit - MENU_ON_PLACE].icon : ICON_USER);
    int nw = ui_text_width(user_name, 14, 1);
    if (nw > MENU_RIGHT_W) nw = MENU_RIGHT_W;
    ui_text_fit(v, rx + (MENU_RIGHT_W - nw) / 2 + 1 + ox, y + 35 + oy, MENU_RIGHT_W, user_name, 14, 1, 0x60000000);
    ui_text_fit(v, rx + (MENU_RIGHT_W - nw) / 2 + ox, y + 34 + oy, MENU_RIGHT_W, user_name, 14, 1, UI_LIGHT);
    for (int i = 0; i < MENU_PLACE_COUNT; i++) {
        int px, py, pw, ph;
        menu_place_rect(i, &px, &py, &pw, &ph);
        if (!MENU_PLACES[i].label) {
            ui_box(v, px + 8 + ox, py + 3 + oy, pw - 16, 1, 0, 0x80000000, 0x80000000);
            ui_box(v, px + 8 + ox, py + 4 + oy, pw - 16, 1, 0, 0xC0FFFFFF, 0xC0FFFFFF);
            continue;
        }
        if (menu_lit == MENU_ON_PLACE + i) draw_glow(v, px + ox, py + oy, pw, ph - 1, 0);
        text_on_glass(v, px + 14 + ox, py + 6 + oy, pw - 20, MENU_PLACES[i].label, UI_LIGHT);
    }
    for (int more = 0; more < 2; more++) {
        int bx, by, bw, bh, lit = menu_lit == (more ? MENU_ON_POWER_MORE : MENU_ON_POWER);
        menu_power_rect(more, &bx, &by, &bw, &bh);
        ui_box(v, bx + ox, by + oy, bw, bh, 3, lit ? 0x30F28B78 : 0x90FFFFFF, lit ? 0x20B8301F : 0xD8FFFFFF);
        ui_frame(v, bx + ox, by + oy, bw, bh, 3, 0x40081426);
        ui_frame(v, bx + 1 + ox, by + 1 + oy, bw - 2, bh - 2, 2, 0xA0FFFFFF);
        if (more) {
            for (int i = 0; i < 4; i++) ui_box(v, bx + 11 + i + ox, by + 10 + i + oy, 1, 8 - 2 * i, 0, UI_LIGHT, UI_LIGHT);
        } else {
            ui_icon(v, bx + 7 + ox, by + 6 + oy, 16, ICON_POWER);
            text_on_glass(v, bx + 29 + ox, by + 6 + oy, bw - 30, "Shut down", UI_LIGHT);
        }
    }
}

/* ---- using it ---- */

static void set_menu(int open) {
    if (menu_open == open) return;
    touch_menu();
    menu_open = open;
    menu_lit = MENU_ON_NOTHING;
    if (open) {
        close_panel();
        menu_query[0] = 0;
        menu_all = 0;
        index_ready = 0; /* (files may have come and gone since) */
        menu_search();
    }
    touch_menu();
    touch_taskbar();
}

static void set_help(int open);

static void menu_choose(int item) {
    if (item < 0 || item >= found_count) return;
    Found f = found[item];
    set_menu(0);
    if (f.kind == FOUND_RUN) {
        launch(f.what);
    } else if (f.kind == FOUND_OPEN) {
        if (gui_open(f.what) < 0) add_toast("Could not open that file");
    } else if (f.kind == FOUND_POWER) {
        if (f.what[0] == '0') lock_screen();
        else quit = f.what[0] - '0'; /* 1 log out, 2 restart, 3 shut down */
    } else {
        gui_clipboard_set(f.what, (int)strlen(f.what));
        add_notice("Copied the answer", f.what, ICON_CALCULATOR, NULL);
    }
}

static void menu_go(int to) {
    if (to >= 0 && to < MENU_ON_ALL) {
        menu_choose(to);
    } else if (to == MENU_ON_ALL) {
        menu_all = !menu_all;
        menu_search();
        touch_menu();
    } else if (to == MENU_ON_POWER) {
        set_menu(0);
        quit = 3;
    } else if (to == MENU_ON_POWER_MORE) {
        int x, y, w, h;
        menu_power_rect(1, &x, &y, &w, &h);
        popup_for_power(x + w + 6, y + h);
    } else if (to >= MENU_ON_PLACE) {
        const char *command = MENU_PLACES[to - MENU_ON_PLACE].command;
        set_menu(0);
        if (!command[0]) {
            set_help(1);
        } else {
            if (!strncmp(command, "files /", 7) && command[7]) mkdir(command + 6); /* (made the first time) */
            launch(command);
        }
    }
}

static void menu_press(int x, int y) { menu_go(menu_at(x, y)); }

static void menu_hover(int x, int y) {
    int on = menu_at(x, y), item = on >= 0 && on < MENU_ON_ALL;
    int lit = item ? MENU_ON_NOTHING : on;
    if ((item && on != menu_pick) || lit != menu_lit) {
        if (item) menu_pick = on;
        menu_lit = lit;
        touch_menu();
    }
}

static void menu_scroll_by(int rows) {
    int most = found_count - MENU_ROWS;
    menu_scroll += rows;
    if (menu_scroll > most) menu_scroll = most;
    if (menu_scroll < 0) menu_scroll = 0;
    touch_menu();
}

static void menu_key(int key) {
    int n = (int)strlen(menu_query), places = menu_lit >= MENU_ON_PLACE;
    if (key == KEY_ESCAPE) {
        if (!n && !menu_all) {
            set_menu(0);
            return;
        }
        menu_query[0] = 0;
        menu_all = 0;
        menu_search();
    } else if (key == KEY_RIGHT) {
        if (!places) menu_lit = MENU_ON_PLACE;
        menu_pick = -1;
    } else if (key == KEY_LEFT) {
        if (places) {
            menu_lit = MENU_ON_NOTHING;
            menu_pick = menu_scroll;
        }
    } else if (places && (key == KEY_UP || key == KEY_DOWN)) {
        int i = menu_lit - MENU_ON_PLACE, step = key == KEY_DOWN ? 1 : MENU_PLACE_COUNT - 1;
        do i = (i + step) % MENU_PLACE_COUNT;
        while (!MENU_PLACES[i].label);
        menu_lit = MENU_ON_PLACE + i;
    } else if (key == KEY_DOWN) {
        if (found_count) menu_pick = (menu_pick + 1) % found_count;
    } else if (key == KEY_UP) {
        if (found_count) menu_pick = menu_pick <= 0 ? found_count - 1 : menu_pick - 1;
    } else if (key == '\n' || key == '\r') {
        if (places) menu_go(menu_lit);
        else if (n && !found_count) { /* nothing here: ask the web */
            char line[200] = "browser https://duckduckgo.com/html/?q=";
            size_t at = strlen(line);
            for (int i = 0; i < n && at < sizeof(line) - 4; i++) {
                char c = menu_query[i];
                if ((c >= '0' && c <= '9') || (tolower(c) >= 'a' && tolower(c) <= 'z')) line[at++] = c;
                else at += (size_t)snprintf(line + at, 4, "%%%02X", (unsigned char)c);
            }
            line[at] = 0;
            set_menu(0);
            launch(line);
        } else menu_choose(menu_pick);
        return;
    } else if (key == '\b' || key == 127) {
        if (n) menu_query[n - 1] = 0;
        menu_search();
    } else if (key >= 32 && key < 127 && n < 36) {
        menu_query[n] = (char)key;
        menu_query[n + 1] = 0;
        menu_search();
    }
    if (menu_pick >= 0 && menu_pick < menu_scroll) menu_scroll = menu_pick;
    if (menu_pick >= menu_scroll + MENU_ROWS) menu_scroll = menu_pick - MENU_ROWS + 1;
    touch_menu();
}
