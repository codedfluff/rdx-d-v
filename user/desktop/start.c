/* desktop/start.c - the start menu (part of desktop.c).

   It opens with the programs, and typing searches: programs, pages of the
   Control panel, files and folders, and sums ("12*7.5"). Enter opens what
   is picked; Up and Down pick. Along the bottom: Lock, Log out, Restart
   and Shut down. */

#define MENU_ITEM_H 30
#define MENU_W 380
#define MENU_ROWS 10
#define MENU_SEARCH_H 44
#define MENU_POWER_H 44

static const char *POWER[] = {"Lock", "Log out", "Restart", "Shut down"};
#define POWER_COUNT 4

enum { FOUND_RUN, FOUND_OPEN, FOUND_COPY };

typedef struct {
    int kind;
    char label[48], detail[44];
    char what[200]; /* the command, the path or the text to copy */
    char letter;
    unsigned color;
} Found;

static Found found[MENU_ROWS];
static int found_count, menu_pick;
static int menu_power = -1; /* the power button under the pointer */
static char menu_query[60];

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

static Found *add_found(int kind, const char *label, const char *detail, const char *what, char letter, unsigned color) {
    if (found_count >= MENU_ROWS) return NULL;
    Found *f = &found[found_count++];
    f->kind = kind;
    snprintf(f->label, sizeof(f->label), "%s", label);
    snprintf(f->detail, sizeof(f->detail), "%s", detail);
    snprintf(f->what, sizeof(f->what), "%s", what);
    f->letter = letter;
    f->color = color;
    return f;
}

static void menu_search(void) {
    found_count = 0;
    menu_pick = 0;
    const char *q = menu_query;
    if (!*q) {
        for (int i = 0; i < APP_COUNT; i++) add_found(FOUND_RUN, APPS[i].label, "", APPS[i].command, APPS[i].letter, APPS[i].color);
        menu_pick = -1; /* (nothing until an arrow key or the pointer picks) */
        return;
    }
    char answer[40], text[60];
    if (work_out(q, answer, sizeof(answer))) {
        snprintf(text, sizeof(text), "= %s", answer);
        add_found(FOUND_COPY, text, "Enter copies it", answer, '=', 0x8E5BC4);
    }
    index_files();
    for (int want = 2; want >= 1; want--) { /* (starts of words before the rest) */
        for (int i = 0; i < APP_COUNT; i++) {
            int a = matches(APPS[i].label, q), b = matches(APPS[i].command, q);
            if ((a > b ? a : b) == want) add_found(FOUND_RUN, APPS[i].label, "Program", APPS[i].command, APPS[i].letter, APPS[i].color);
        }
        for (int i = 0; i < PAGE_COUNT; i++) {
            int a = matches(PAGES[i].label, q), b = matches(PAGES[i].words, q);
            if ((a > b ? a : b) == want) add_found(FOUND_RUN, PAGES[i].label, "Control panel", PAGES[i].command, 'C', 0x5B6B82);
        }
        for (int i = 0; i < index_count; i++) {
            const char *path = file_index[i], *name = strrchr(path, '/') + 1;
            int program = ends_with_any_case(name, ".exe"), known = 0;
            if (matches(name, q) != want) continue;
            if (!program) continue;
            char plain[100];
            snprintf(plain, sizeof(plain), "%s", name);
            plain[strlen(plain) - 4] = 0;
            for (int k = 0; k < APP_COUNT; k++) known |= strcmp(APPS[k].command, plain) == 0;
            if (!known) add_found(FOUND_RUN, plain, "Program", path, (char)toupper((unsigned char)plain[0]), 0x30A46C);
        }
        for (int i = 0; i < index_count; i++) {
            const char *path = file_index[i], *name = strrchr(path, '/') + 1;
            if (ends_with_any_case(name, ".exe") || matches(name, q) != want) continue;
            add_found(FOUND_OPEN, name, index_folder[i] ? "Folder" : "File", path, index_folder[i] ? '/' : (char)toupper((unsigned char)name[0]),
                      index_folder[i] ? 0x3D7DFF : 0x6F7A90);
        }
    }
}

/* ---- where things are ---- */

static void menu_rect(int *x, int *y, int *w, int *h) {
    *w = MENU_W;
    *h = MENU_SEARCH_H + MENU_ROWS * MENU_ITEM_H + MENU_POWER_H + 8;
    *x = 6;
    *y = work_height() - *h - 4;
}

static int menu_item_at(int px, int py) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    y += MENU_SEARCH_H + 4;
    if (px < x + 4 || px >= x + w - 4 || py < y) return -1;
    int i = (py - y) / MENU_ITEM_H;
    return i < found_count ? i : -1;
}

static void menu_power_rect(int i, int *x, int *y, int *w, int *h) {
    int mx, my, mw, mh;
    menu_rect(&mx, &my, &mw, &mh);
    *w = (mw - 16) / POWER_COUNT - 4;
    *x = mx + 8 + i * (*w + 4);
    *h = MENU_POWER_H - 14;
    *y = my + mh - *h - 7;
}

static int menu_power_at(int px, int py) {
    for (int i = 0; i < POWER_COUNT; i++) {
        int x, y, w, h;
        menu_power_rect(i, &x, &y, &w, &h);
        if (inside(px, py, x, y, w, h)) return i;
    }
    return -1;
}

static void touch_menu(void) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    touched(x, y, w + 4, h + 4);
}

static void draw_menu(canvas *v, int ox, int oy) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    tint(v, x + 4 + ox, y + 4 + oy, w, h, 0, 110);
    fill_rect(v, x + ox, y + oy, w, h, 0x0E1118);
    fill_rect(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, COLOR_MENU);
    /* What is typed. */
    fill_rect(v, x + 8 + ox, y + 8 + oy, w - 16, MENU_SEARCH_H - 14, 0x10141D);
    draw_rect(v, x + 8 + ox, y + 8 + oy, w - 16, MENU_SEARCH_H - 14, COLOR_BUTTON_ACTIVE);
    int ty = y + 8 + (MENU_SEARCH_H - 14 - CHAR_HEIGHT) / 2;
    int typed = (int)strlen(menu_query);
    if (typed) draw_text(v, x + 18 + ox, ty + oy, menu_query, COLOR_TEXT);
    else draw_text(v, x + 26 + ox, ty + oy, "Type to search programs, files, settings", COLOR_DIM);
    fill_rect(v, x + 18 + typed * CHAR_WIDTH + ox, ty + oy, 2, CHAR_HEIGHT, 0x9FB8F0);
    for (int i = 0; i < found_count; i++) {
        const Found *f = &found[i];
        int iy = y + MENU_SEARCH_H + 4 + i * MENU_ITEM_H;
        if (i == menu_pick) fill_rect(v, x + 4 + ox, iy + oy, w - 8, MENU_ITEM_H, COLOR_MENU_HOVER);
        draw_tile(v, x + 10 + ox, iy + 4 + oy, MENU_ITEM_H - 8, f->color, f->letter);
        int right = x + w - 14 - (int)strlen(f->detail) * CHAR_WIDTH, room = (right - x - 48) / CHAR_WIDTH;
        char label[48];
        snprintf(label, sizeof(label), "%s", f->label);
        if (room > 2 && (int)strlen(label) > room) strcpy(label + room - 2, "..");
        draw_text(v, x + 42 + ox, iy + (MENU_ITEM_H - CHAR_HEIGHT) / 2 + oy, label, COLOR_TEXT);
        draw_text(v, right + ox, iy + (MENU_ITEM_H - CHAR_HEIGHT) / 2 + oy, f->detail, i == menu_pick ? 0xC9D6F5 : COLOR_DIM);
    }
    if (!found_count) draw_text(v, x + 18 + ox, y + MENU_SEARCH_H + 14 + oy, "Nothing found", COLOR_DIM);
    fill_rect(v, x + 8 + ox, y + h - MENU_POWER_H + oy, w - 16, 1, 0x343C50);
    for (int i = 0; i < POWER_COUNT; i++) {
        int bx, by, bw, bh;
        menu_power_rect(i, &bx, &by, &bw, &bh);
        fill_rect(v, bx + ox, by + oy, bw, bh, i == menu_power ? (i >= 2 ? 0x8C3A3A : COLOR_BUTTON_HOVER) : COLOR_BUTTON);
        draw_text(v, bx + (bw - (int)strlen(POWER[i]) * CHAR_WIDTH) / 2 + ox, by + (bh - CHAR_HEIGHT) / 2 + oy, POWER[i], COLOR_TEXT);
    }
}

static void set_menu(int open) {
    if (menu_open == open) return;
    touch_menu();
    menu_open = open;
    menu_power = -1;
    if (open) {
        close_panel();
        menu_query[0] = 0;
        index_ready = 0; /* (files may have come and gone since) */
        menu_search();
    }
    touch_menu();
    touch_taskbar();
}

static void menu_choose(int item) {
    if (item < 0 || item >= found_count) return;
    Found f = found[item];
    set_menu(0);
    if (f.kind == FOUND_RUN) {
        launch(f.what);
    } else if (f.kind == FOUND_OPEN) {
        if (gui_open(f.what) < 0) add_toast("Could not open that file");
    } else {
        gui_clipboard_set(f.what, (int)strlen(f.what));
        add_toast("Copied the answer");
    }
}

static void menu_press(int x, int y) {
    int power = menu_power_at(x, y);
    if (power < 0) {
        menu_choose(menu_item_at(x, y));
        return;
    }
    set_menu(0);
    if (power == 0) lock_screen();
    else quit = power; /* log out, restart, shut down */
}

static void menu_hover(int x, int y) {
    int item = menu_item_at(x, y), power = menu_power_at(x, y);
    if ((item >= 0 && item != menu_pick) || power != menu_power) {
        if (item >= 0) menu_pick = item;
        menu_power = power;
        touch_menu();
    }
}

static void menu_key(int key) {
    int n = (int)strlen(menu_query);
    if (key == KEY_ESCAPE) {
        if (!n) {
            set_menu(0);
            return;
        }
        menu_query[0] = 0;
        menu_search();
    } else if (key == KEY_DOWN) {
        if (found_count) menu_pick = (menu_pick + 1) % found_count;
    } else if (key == KEY_UP) {
        if (found_count) menu_pick = menu_pick <= 0 ? found_count - 1 : menu_pick - 1;
    } else if (key == '\n' || key == '\r') {
        menu_choose(menu_pick);
        return;
    } else if (key == '\b' || key == 127) {
        if (n) menu_query[n - 1] = 0;
        menu_search();
    } else if (key >= 32 && key < 127 && n < 40) {
        menu_query[n] = (char)key;
        menu_query[n + 1] = 0;
        menu_search();
    }
    touch_menu();
}
