/* desktop/emoji.c - Super+. : emoji and other characters that are not on
   the keyboard (part of desktop.c). What is chosen is typed into the window
   in front; the card stays for more until Esc or a click elsewhere. */
#include "emoji.inc"

#define EMO_ACROSS 9
#define EMO_ROWS 6
#define EMO_CELL 40
#define EMO_W (EMO_ACROSS * EMO_CELL + 28)
#define EMO_TABS_Y 44
#define EMO_GRID_Y 84
#define EMO_H (EMO_GRID_Y + EMO_ROWS * EMO_CELL + 32)
#define EMO_LATELY 27
#define EMO_FILE home_path("emoji-lately.cfg")

static int emo_open, emo_x, emo_y, emo_pick, emo_top, emo_tab; /* tab 0: lately used */
static char emo_find[40];
static int emo_find_at;
static short emo_shown[EMOJI_COUNT], emo_lately[EMO_LATELY];
static int emo_count, emo_lately_count;

/* The text of one: a flag is two letters, and what may also be plain text
   says that it is meant as a picture. */
static void emo_text(int i, char *out) {
    unsigned code = EMOJI[i].code;
    int n;
    if (code >= 0xF1000) {
        n = utf8_put(out, 0x1F1E6 + (code - 0xF1000) / 26);
        n += utf8_put(out + n, 0x1F1E6 + (code - 0xF1000) % 26);
    } else {
        n = utf8_put(out, code);
        if (utf8_cells(code) == 1 && i < EMOJI_SECTIONS[EMOJI_SECTION_COUNT - 1].first) n += utf8_put(out + n, 0xFE0F);
    }
    out[n] = 0;
}

static void emo_read_lately(void) {
    char *text = read_all(EMO_FILE, NULL);
    emo_lately_count = 0;
    for (char *p = text; p && *p && emo_lately_count < EMO_LATELY;) {
        unsigned code = 0;
        for (; *p && *p != ' '; p++) code = code << 4 | (unsigned)(*p >= 'a' ? *p - 'a' + 10 : *p - '0');
        for (int i = 0; i < EMOJI_COUNT; i++)
            if (EMOJI[i].code == code) emo_lately[emo_lately_count++] = (short)i;
        while (*p == ' ' || *p == '\n') p++;
    }
    free(text);
}

static void emo_used(int which) {
    int at = 0;
    while (at < emo_lately_count && emo_lately[at] != which) at++;
    if (at == emo_lately_count && at < EMO_LATELY) emo_lately_count++;
    if (at == EMO_LATELY) at--;
    memmove(&emo_lately[1], &emo_lately[0], (size_t)at * sizeof(emo_lately[0]));
    emo_lately[0] = (short)which;
    char text[EMO_LATELY * 8 + 2];
    int n = 0;
    for (int i = 0; i < emo_lately_count; i++) n += snprintf(text + n, sizeof(text) - (size_t)n, "%x ", EMOJI[emo_lately[i]].code);
    file_write(EMO_FILE, text, (size_t)n);
}

/* Does each word looked for begin a word of the name? */
static int emo_fits(const char *name, const char *what) {
    while (*what) {
        while (*what == ' ') what++;
        size_t n = strcspn(what, " ");
        int found = !n;
        for (const char *p = name; *p && !found; p++)
            if ((p == name || p[-1] == ' ' || p[-1] == '|' || p[-1] == '-') && !strncasecmp(p, what, n)) found = 1;
        if (!found) return 0;
        what += n;
    }
    return 1;
}

static void emo_fill(void) {
    emo_count = emo_pick = emo_top = 0;
    if (emo_find[0]) {
        for (int i = 0; i < EMOJI_COUNT; i++)
            if (emo_fits(EMOJI[i].name, emo_find)) emo_shown[emo_count++] = (short)i;
    } else if (!emo_tab) {
        for (; emo_count < emo_lately_count; emo_count++) emo_shown[emo_count] = emo_lately[emo_count];
    } else {
        int end = emo_tab < EMOJI_SECTION_COUNT ? EMOJI_SECTIONS[emo_tab].first : EMOJI_COUNT;
        for (int i = EMOJI_SECTIONS[emo_tab - 1].first; i < end; i++) emo_shown[emo_count++] = (short)i;
    }
}

static void touch_emoji(void) { touch_card(emo_x, emo_y, EMO_W, EMO_H); }

static void set_emoji(int open) {
    if (emo_open) touch_emoji();
    emo_open = open;
    if (!open) return;
    set_menu(0);
    close_popup();
    close_panel();
    if (clips_open) set_clips(0);
    emo_read_lately();
    emo_find[0] = 0;
    emo_find_at = 0;
    emo_tab = emo_lately_count ? 0 : 1;
    emo_fill();
    emo_x = pointer_x + EMO_W > screen.width - 12 ? screen.width - 12 - EMO_W : pointer_x;
    emo_y = pointer_y + EMO_H > work_bottom() - 12 ? work_bottom() - 12 - EMO_H : pointer_y;
    if (emo_x < 0) emo_x = 0;
    if (emo_y < 0) emo_y = 0;
    touch_emoji();
}

static void emo_choose(int at) {
    if (at < 0 || at >= emo_count) return;
    char text[12];
    int which = emo_shown[at];
    emo_text(which, text);
    for (int k = 0; text[k];) {
        unsigned code;
        k += utf8_get(text + k, -1, &code);
        if (focused >= 0) send_to(windows[focused].client, MSG_KEY, windows[focused].id, (int)code, 0, 0, NULL);
        else if (sticky_writing >= 0) note_key((int)code);
        else gui_clipboard_set(text, (int)strlen(text)); /* (nobody to type for: to be pasted) */
    }
    emo_used(which);
}

static void emo_show_pick(void) {
    int row = emo_pick / EMO_ACROSS;
    if (row < emo_top) emo_top = row;
    if (row >= emo_top + EMO_ROWS) emo_top = row - EMO_ROWS + 1;
}

static void emo_key(int key) {
    int before = emo_pick;
    if (key == KEY_ESCAPE) {
        set_emoji(0);
        return;
    }
    if (key == KEY_LEFT && emo_pick) emo_pick--;
    else if (key == KEY_RIGHT && emo_pick < emo_count - 1) emo_pick++;
    else if (key == KEY_UP && emo_pick >= EMO_ACROSS) emo_pick -= EMO_ACROSS;
    else if (key == KEY_DOWN && emo_pick / EMO_ACROSS < (emo_count - 1) / EMO_ACROSS) emo_pick = emo_pick + EMO_ACROSS < emo_count ? emo_pick + EMO_ACROSS : emo_count - 1;
    else if (key == KEY_PAGE_UP) emo_pick = emo_pick > EMO_ACROSS * EMO_ROWS ? emo_pick - EMO_ACROSS * EMO_ROWS : 0;
    else if (key == KEY_PAGE_DOWN && emo_count) emo_pick = emo_pick + EMO_ACROSS * EMO_ROWS < emo_count ? emo_pick + EMO_ACROSS * EMO_ROWS : emo_count - 1;
    else if (key == '\t') {
        emo_find[0] = 0;
        emo_find_at = 0;
        emo_tab = (emo_tab + (mods & MOD_SHIFT ? EMOJI_SECTION_COUNT : 1)) % (EMOJI_SECTION_COUNT + 1);
        emo_fill();
    } else if (key == '\n' || key == '\r') emo_choose(emo_pick);
    else if ((key == '\b' || key == 127 || key_types(key)) && text_edit(emo_find, sizeof(emo_find), &emo_find_at, key)) emo_fill();
    if (emo_pick != before) emo_show_pick();
    touch_emoji();
}

/* The one at a point, or -1. */
static int emo_at(int x, int y) {
    int gx = emo_x + 14, gy = emo_y + EMO_GRID_Y;
    if (!inside(x, y, gx, gy, EMO_ACROSS * EMO_CELL, EMO_ROWS * EMO_CELL)) return -1;
    int at = ((y - gy) / EMO_CELL + emo_top) * EMO_ACROSS + (x - gx) / EMO_CELL;
    return at < emo_count ? at : -1;
}

static int emo_tab_at(int x, int y) {
    if (!inside(x, y, emo_x + 14, emo_y + EMO_TABS_Y, (EMOJI_SECTION_COUNT + 1) * 30, 32)) return -1;
    return (x - emo_x - 14) / 30;
}

static void emo_mouse(int x, int y, int pressed) {
    int at = emo_at(x, y), tab = emo_tab_at(x, y);
    static int lit_tab = -1;
    if ((at >= 0 && at != emo_pick) || tab != lit_tab) touch_emoji();
    lit_tab = tab;
    if (at >= 0) emo_pick = at;
    if (!pressed) return;
    if (at >= 0) emo_choose(at);
    else if (tab >= 0) {
        emo_find[0] = 0;
        emo_find_at = 0;
        emo_tab = tab;
        emo_fill();
        touch_emoji();
    } else if (!inside(x, y, emo_x, emo_y, EMO_W, EMO_H)) set_emoji(0);
}

static void emo_wheel(int dy) {
    int most = (emo_count - 1) / EMO_ACROSS + 1 - EMO_ROWS;
    emo_top += dy;
    if (emo_top > most) emo_top = most;
    if (emo_top < 0) emo_top = 0;
    int at = emo_at(pointer_x, pointer_y);
    if (at >= 0) emo_pick = at;
    touch_emoji();
}

static void draw_emoji(canvas *v, int ox, int oy) {
    int x = emo_x + ox, y = emo_y + oy;
    char text[60];
    draw_card(v, x, y, EMO_W, EMO_H);
    ui_field(v, x + 14, y + 10, EMO_W - 28, 26, emo_find, emo_find_at, "Type to find one");
    for (int i = 0; i <= EMOJI_SECTION_COUNT; i++) {
        int tx = x + 14 + i * 30;
        if (!emo_find[0] && i == emo_tab) draw_pick(v, tx, y + EMO_TABS_Y, 30, 32);
        else if (emo_tab_at(pointer_x, pointer_y) == i) ui_frame(v, tx, y + EMO_TABS_Y, 30, 32, 4, ui_theme(0xB4C1D0));
        if (i == EMOJI_SECTION_COUNT) strcpy(text, "\xCE\xA9");
        else if (i) emo_text(EMOJI_SECTIONS[i - 1].first, text);
        else strcpy(text, "\xF0\x9F\x95\x90"); /* (a clock) */
        ui_text(v, tx + 15 - ui_text_width(text, 16, 0) / 2, y + EMO_TABS_Y + 7, text, 16, 0, UI_DARK);
    }
    for (int i = 0; i < EMO_ROWS * EMO_ACROSS && i + emo_top * EMO_ACROSS < emo_count; i++) {
        int at = i + emo_top * EMO_ACROSS, cx = x + 14 + i % EMO_ACROSS * EMO_CELL, cy = y + EMO_GRID_Y + i / EMO_ACROSS * EMO_CELL;
        if (cx >= v->width || cy >= v->height || cx + EMO_CELL <= 0 || cy + EMO_CELL <= 0) continue;
        if (at == emo_pick) draw_pick(v, cx + 1, cy + 1, EMO_CELL - 2, EMO_CELL - 2);
        emo_text(emo_shown[at], text);
        ui_text(v, cx + (EMO_CELL - ui_text_width(text, 24, 0)) / 2, cy + 6, text, 24, 0, UI_DARK);
    }
    int rows = (emo_count + EMO_ACROSS - 1) / EMO_ACROSS;
    if (rows > EMO_ROWS) {
        int all = EMO_ROWS * EMO_CELL, h = all * EMO_ROWS / rows;
        ui_box(v, x + EMO_W - 10, y + EMO_GRID_Y + (all - h) * emo_top / (rows - EMO_ROWS), 5, h, 2, ui_theme(0xAAB6C4), ui_theme(0xAAB6C4));
    }
    if (!emo_count) text_at(v, x + 20, y + EMO_GRID_Y + 12, emo_find[0] ? "Nothing is called that." : "What you choose will be here.", UI_FAINT);
    else {
        const char *name = EMOJI[emo_shown[emo_pick]].name;
        snprintf(text, sizeof(text), "%.*s", (int)strcspn(name, "|"), name);
        ui_text_fit(v, x + 16, y + EMO_H - 25, EMO_W - 32, text, UI_SIZE, 0, UI_GREY);
    }
}
