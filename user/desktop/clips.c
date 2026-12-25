/* desktop/clips.c - what was copied lately (part of desktop.c). Super+V
   shows it; what is chosen goes on the clipboard and into the window in
   front. It is kept in memory only, and gone after logging out. */

#define CLIPS_MAX 12
#define CLIPS_W 380
#define CLIPS_ROW 46
#define CLIPS_TOP 40

static struct { char *text; int len; } clips[CLIPS_MAX]; /* the newest first */
static int clip_count, clips_open, clips_x, clips_y, clips_pick;

static unsigned clip_sum(const char *text, int len) {
    unsigned sum = 2166136261u;
    for (int i = 0; i < len; i++) sum = (sum ^ (unsigned char)text[i]) * 16777619u;
    return sum;
}

static void clip_remove(int i) {
    free(clips[i].text);
    clip_count--;
    memmove(&clips[i], &clips[i + 1], (size_t)(clip_count - i) * sizeof(clips[0]));
}

/* Look whether something new was copied. It is taken the second time it
   is seen, so never while a program is still writing it. */
static void clips_look(void) {
    static char *now;
    static unsigned seen, taken;
    static u64 last;
    if (uptime_ms() - last < 200) return;
    last = uptime_ms();
    if (!now && !(now = malloc(GUI_CLIPBOARD_MAX + 1))) return;
    int len = gui_clipboard_get(now, GUI_CLIPBOARD_MAX + 1);
    unsigned sum = clip_sum(now, len);
    int again = sum == seen;
    seen = sum;
    if (!again || sum == taken) return;
    taken = sum;
    if (!len || !strncmp(now, "rdx-files cut", 13)) return; /* (files can be moved only once) */
    for (int i = 0; i < clip_count; i++)
        if (clips[i].len == len && !memcmp(clips[i].text, now, (size_t)len)) clip_remove(i);
    char *copy = malloc((size_t)len + 1);
    if (!copy) return;
    memcpy(copy, now, (size_t)len + 1);
    if (clip_count == CLIPS_MAX) clip_remove(CLIPS_MAX - 1);
    memmove(&clips[1], &clips[0], (size_t)clip_count * sizeof(clips[0]));
    clips[0].text = copy;
    clips[0].len = len;
    clip_count++;
}

static int clips_h(void) { return CLIPS_TOP + (clip_count ? clip_count * CLIPS_ROW : 56) + 8; }
static void touch_clips(void) { touch_card(clips_x, clips_y, CLIPS_W, clips_h()); }

static void set_clips(int open) {
    if (clips_open) touch_clips();
    clips_open = open;
    if (!open) return;
    set_menu(0);
    close_popup();
    close_panel();
    clips_pick = 0;
    clips_x = pointer_x + CLIPS_W > screen.width - 12 ? screen.width - 12 - CLIPS_W : pointer_x;
    clips_y = pointer_y + clips_h() > work_height() - 12 ? work_height() - 12 - clips_h() : pointer_y;
    if (clips_y < 0) clips_y = 0;
    touch_clips();
}

/* Put it on the clipboard and have the window in front paste it. */
static void clip_use(int i) {
    set_clips(0);
    if (i < 0 || i >= clip_count) return;
    gui_clipboard_set(clips[i].text, clips[i].len);
    if (focused >= 0) send_to(windows[focused].client, MSG_KEY, windows[focused].id, CTRL('V'), 1, 0, NULL); /* (b: a paste, whatever Ctrl+V is there) */
}

static void clip_forget(int i) {
    if (i < 0 || i >= clip_count) return;
    touch_clips();
    clip_remove(i);
    if (clips_pick >= clip_count) clips_pick = clip_count ? clip_count - 1 : 0;
}

/* The row at a point, or -1. */
static int clip_at(int x, int y) {
    if (!inside(x, y, clips_x, clips_y + CLIPS_TOP, CLIPS_W, clip_count * CLIPS_ROW)) return -1;
    return (y - clips_y - CLIPS_TOP) / CLIPS_ROW;
}

static void clips_mouse(int x, int y, int pressed) {
    int at = clip_at(x, y), old = clips_pick;
    if (at >= 0) clips_pick = at;
    if (clips_pick != old || at >= 0) touch_clips();
    if (!pressed) return;
    if (at >= 0 && x >= clips_x + CLIPS_W - 32) clip_forget(at);
    else if (at >= 0) clip_use(at);
    else if (clip_count && inside(x, y, clips_x + CLIPS_W - 92, clips_y + 8, 80, 24)) {
        touch_clips();
        while (clip_count) clip_remove(0);
    } else if (!inside(x, y, clips_x, clips_y, CLIPS_W, clips_h())) set_clips(0);
}

static void clips_key(int key) {
    if (key == KEY_DOWN && clips_pick < clip_count - 1) clips_pick++;
    else if (key == KEY_UP && clips_pick > 0) clips_pick--;
    else if (key == KEY_DELETE) clip_forget(clips_pick);
    else if (key == '\n' || key == '\r') {
        clip_use(clips_pick);
        return;
    } else if (key == KEY_ESCAPE) {
        set_clips(0);
        return;
    }
    touch_clips();
}

/* Is there more than white space from here on? */
static int clip_lines(const char *p) {
    while (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t') p++;
    return *p != 0;
}

static void draw_clips(canvas *v, int ox, int oy) {
    int x = clips_x + ox, y = clips_y + oy;
    draw_card(v, x, y, CLIPS_W, clips_h());
    ui_text(v, x + 14, y + 11, "Copied lately", 15, 1, UI_BLUE);
    if (clip_count) draw_card_button(v, x + CLIPS_W - 92, y + 8, 80, 24, "Clear all", inside(pointer_x, pointer_y, clips_x + CLIPS_W - 92, clips_y + 8, 80, 24));
    else text_at(v, x + 14, y + CLIPS_TOP + 14, "Nothing yet: what you copy will be here.", UI_FAINT);
    for (int i = 0; i < clip_count; i++) {
        int ry = y + CLIPS_TOP + i * CLIPS_ROW;
        if (i == clips_pick) draw_pick(v, x + 4, ry, CLIPS_W - 8, CLIPS_ROW - 2);
        /* Its first two lines with something in them. */
        const char *p = clips[i].text;
        int files = !strncmp(p, "rdx-files copy\n", 15), lines = 0;
        if (files) p += 15;
        for (; *p && lines < 2; lines++) {
            while (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t') p++;
            if (!*p) break;
            char line[120];
            int n = 0;
            for (; *p && *p != '\n' && *p != '\r'; p++)
                if (n < (int)sizeof(line) - 1) line[n++] = *p == '\t' ? ' ' : *p;
            while (n && ((unsigned char)line[n - 1] & 0xC0) == 0x80 && n == (int)sizeof(line) - 1) n--; /* (no half letters) */
            line[n] = 0;
            ui_text_fit(v, x + 40, ry + (clip_lines(p) || lines ? 5 : 13) + lines * 17, CLIPS_W - 80, line, UI_SIZE, 0, lines ? UI_FAINT : UI_DARK);
        }
        ui_icon(v, x + 14, ry + 13, 18, files ? ICON_FILES : !strncmp(clips[i].text, "http", 4) ? ICON_WEB : ICON_TEXT);
        ui_text(v, x + CLIPS_W - 25, ry + 12, "\xC3\x97", 16, 0, i == clip_at(pointer_x, pointer_y) && pointer_x >= clips_x + CLIPS_W - 32 ? ui_theme(0xC02B1B) : UI_FAINT);
    }
}
