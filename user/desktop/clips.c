/* desktop/clips.c - what was copied lately (part of desktop.c). Super+V
   shows it; what is chosen goes on the clipboard and into the window in
   front. It is kept in memory only, and gone after logging out; but what
   is pinned stays, in the folder ~/.pinned. */

#define CLIPS_MAX 14 /* pinned ones too, which come first */
#define PINNED home_path(".pinned")
#define CLIPS_W 380
#define CLIPS_ROW 46
#define CLIPS_TOP 40

static struct {
    char *text, *html; /* (html: NULL if it has no looks) */
    int len;
    canvas picture;    /* instead of a text */
    int pin;           /* the number of its file, or 0 */
} clips[CLIPS_MAX]; /* the newest first */
static int clip_count, clips_open, clips_x, clips_y, clips_pick;

static unsigned clip_sum(const char *text, int len) {
    unsigned sum = 2166136261u;
    for (int i = 0; i < len; i++) sum = (sum ^ (unsigned char)text[i]) * 16777619u;
    return sum;
}

static void clip_file(int pin, const char *kind, char *out, int max) { snprintf(out, (size_t)max, "%s/%d.%s", PINNED, pin, kind); }

/* Keep it in a file, or no longer. */
static void clip_store(int i, int on) {
    char name[200];
    if (!on) {
        static const char *const KINDS[] = {"txt", "html", "png"};
        for (int k = 0; k < 3; k++) clip_file(clips[i].pin, KINDS[k], name, sizeof(name)), file_delete(name);
        return;
    }
    mkdir(PINNED);
    file_set_mode(PINNED, 0700);
    clip_file(clips[i].pin, clips[i].picture.pixels ? "png" : "txt", name, sizeof(name));
    if (clips[i].picture.pixels) png_save(name, &clips[i].picture, 0, 0, clips[i].picture.width, clips[i].picture.height);
    else file_write(name, clips[i].text, (size_t)clips[i].len);
    if (clips[i].html) clip_file(clips[i].pin, "html", name, sizeof(name)), file_write(name, clips[i].html, strlen(clips[i].html));
}

static void clip_remove(int i) {
    if (clips[i].pin) clip_store(i, 0);
    free(clips[i].text);
    free(clips[i].html);
    free(clips[i].picture.pixels);
    clip_count--;
    memmove(&clips[i], &clips[i + 1], (size_t)(clip_count - i) * sizeof(clips[0]));
}

/* Room for a new one after those that are pinned: its place, or -1. */
static int clip_place(void) {
    int at = 0;
    while (at < clip_count && clips[at].pin) at++;
    if (clip_count == CLIPS_MAX) {
        if (at == CLIPS_MAX) return -1;
        clip_remove(CLIPS_MAX - 1);
    }
    memmove(&clips[at + 1], &clips[at], (size_t)(clip_count - at) * sizeof(clips[0]));
    memset(&clips[at], 0, sizeof(clips[0]));
    clip_count++;
    return at;
}

/* Those that were pinned the last time. */
static void clips_load(void) {
    for (int pin = 1; pin < 100 && clip_count < CLIPS_MAX - 2; pin++) {
        char name[200];
        size_t len;
        clip_file(pin, "txt", name, sizeof(name));
        char *text = file_stat(name, NULL, NULL) == 0 ? read_all(name, &len) : NULL;
        image img = {0};
        if (!text) {
            char why[100];
            clip_file(pin, "png", name, sizeof(name));
            unsigned char *data = file_stat(name, NULL, NULL) == 0 ? (unsigned char *)read_all(name, &len) : NULL;
            if (!data) continue;
            if (image_decode(data, len, &img, why) != 0) img.pixels = NULL;
            free(data);
            if (!img.pixels) continue;
        }
        int at = clip_place();
        clips[at].pin = pin;
        if (text) {
            clips[at].text = text;
            clips[at].len = (int)len;
            clip_file(pin, "html", name, sizeof(name));
            if (file_stat(name, NULL, NULL) == 0) clips[at].html = read_all(name, &len);
        } else {
            clips[at].picture = canvas_new(img.width, img.height);
            if (clips[at].picture.pixels) image_draw(&clips[at].picture, &img, 0, 0, img.width, img.height);
            image_free(&img);
        }
    }
}

/* Pin it, or no longer: it moves to its place. */
static void clip_pin(int i) {
    if (i < 0 || i >= clip_count) return;
    int pins = 0;
    while (pins < clip_count && clips[pins].pin) pins++;
    if (!clips[i].pin && pins >= CLIPS_MAX - 2) return;
    if (clips[i].pin) {
        clip_store(i, 0);
        clips[i].pin = 0;
        pins--;
    } else {
        int pin = 1;
        for (int k = 0; k < clip_count; k++)
            if (clips[k].pin == pin) pin++, k = -1;
        clips[i].pin = pin;
        clip_store(i, 1);
    }
    unsigned char keep[sizeof(clips[0])];
    memcpy(keep, &clips[i], sizeof(keep));
    memmove(&clips[i], &clips[i + 1], (size_t)(clip_count - i - 1) * sizeof(clips[0]));
    memmove(&clips[pins + 1], &clips[pins], (size_t)(clip_count - pins - 1) * sizeof(clips[0]));
    memcpy(&clips[pins], keep, sizeof(keep));
    clips_pick = pins;
}

/* Look whether something new was copied. It is taken the second time it
   is seen, so never while a program is still writing it. */
static void clips_look(void) {
    static char *now;
    static unsigned seen, taken;
    static u64 last;
    static int loaded;
    if (!loaded) loaded = 1, clips_load();
    if (uptime_ms() - last < 200) return;
    last = uptime_ms();
    if (!now && !(now = malloc(GUI_CLIPBOARD_MAX + 1))) return;
    if (gui_clipboard_secret()) return;
    int len = gui_clipboard_get(now, GUI_CLIPBOARD_MAX + 1);
    unsigned sum = clip_sum(now, len) * 31 + gui_clipboard_serial() * 2 + (unsigned)gui_clipboard_has_picture();
    int again = sum == seen;
    seen = sum;
    if (!again || sum == taken) return;
    taken = sum;
    canvas picture = {0};
    if (!len && gui_clipboard_picture(&picture)) {
        size_t bytes = (size_t)picture.stride * (size_t)picture.height * 4;
        for (int i = 0; i < clip_count; i++)
            if (clips[i].picture.pixels && clips[i].picture.width == picture.width && clips[i].picture.height == picture.height &&
                !memcmp(clips[i].picture.pixels, picture.pixels, bytes)) {
                if (clips[i].pin) {
                    free(picture.pixels);
                    return;
                }
                clip_remove(i--);
            }
        /* No more than 64 MB of pictures: the oldest go. */
        for (int i = clip_count - 1; i >= 0; i--) {
            size_t all = bytes;
            for (int k = 0; k < clip_count; k++) all += clips[k].picture.pixels ? (size_t)clips[k].picture.stride * (size_t)clips[k].picture.height * 4 : 0;
            if (all <= 64 << 20) break;
            if (clips[i].picture.pixels && !clips[i].pin) clip_remove(i);
        }
        int at = clip_place();
        if (at >= 0) clips[at].picture = picture;
        else free(picture.pixels);
        return;
    }
    if (!len || !strncmp(now, "rdx-files cut", 13)) return; /* (files can be moved only once) */
    for (int i = 0; i < clip_count; i++)
        if (clips[i].text && clips[i].len == len && !memcmp(clips[i].text, now, (size_t)len)) {
            if (clips[i].pin) return;
            clip_remove(i--);
        }
    char *copy = malloc((size_t)len + 1);
    if (!copy) return;
    memcpy(copy, now, (size_t)len + 1);
    int at = clip_place();
    if (at < 0) {
        free(copy);
        return;
    }
    clips[at].text = copy;
    clips[at].len = len;
    clips[at].html = gui_clipboard_html();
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
    clips_y = pointer_y + clips_h() > work_bottom() - 12 ? work_bottom() - 12 - clips_h() : pointer_y;
    if (clips_y < 0) clips_y = 0;
    touch_clips();
}

/* Put it on the clipboard and have the window in front paste it. */
static void clip_use(int i) {
    set_clips(0);
    if (i < 0 || i >= clip_count) return;
    if (clips[i].picture.pixels) gui_clipboard_set_picture(&clips[i].picture, 0, 0, clips[i].picture.width, clips[i].picture.height);
    else gui_clipboard_set_formatted(clips[i].text, clips[i].len, clips[i].html);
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
    else if (at >= 0 && x >= clips_x + CLIPS_W - 62) clip_pin(at);
    else if (at >= 0) clip_use(at);
    else if (clip_count && inside(x, y, clips_x + CLIPS_W - 92, clips_y + 8, 80, 24)) {
        touch_clips();
        for (int i = clip_count - 1; i >= 0; i--)
            if (!clips[i].pin) clip_remove(i);
    } else if (!inside(x, y, clips_x, clips_y, CLIPS_W, clips_h())) set_clips(0);
}

static void clips_key(int key) {
    if (key == KEY_DOWN && clips_pick < clip_count - 1) clips_pick++;
    else if (key == KEY_UP && clips_pick > 0) clips_pick--;
    else if (key == KEY_DELETE) clip_forget(clips_pick);
    else if (key == 'p' || key == ' ') clip_pin(clips_pick);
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
        ui_text(v, x + CLIPS_W - 56, ry + 13, clips[i].pin ? "\xF0\x9F\x93\x8C" : i == clips_pick ? "Pin" : "", UI_SIZE, 0, UI_BLUE);
        if (clips[i].picture.pixels) {
            const canvas *c = &clips[i].picture;
            int w = 120, h = CLIPS_ROW - 8;
            if (c->width * h < c->height * w) w = c->width * h / c->height;
            else h = c->height * w / c->width;
            image img = {c->width, c->height, c->pixels};
            char size[40];
            if (c->stride == c->width) image_draw(v, &img, x + 14, ry + (CLIPS_ROW - 2 - h) / 2, w < 1 ? 1 : w, h < 1 ? 1 : h);
            snprintf(size, sizeof(size), "%d x %d", c->width, c->height);
            ui_text(v, x + 144, ry + 13, size, UI_SIZE, 0, UI_FAINT);
            ui_text(v, x + CLIPS_W - 25, ry + 12, "\xC3\x97", 16, 0, i == clip_at(pointer_x, pointer_y) && pointer_x >= clips_x + CLIPS_W - 32 ? ui_theme(0xC02B1B) : UI_FAINT);
            continue;
        }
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
            ui_text_fit(v, x + 40, ry + (clip_lines(p) || lines ? 5 : 13) + lines * 17, CLIPS_W - 106, line, UI_SIZE, 0, lines ? UI_FAINT : UI_DARK);
        }
        ui_icon(v, x + 14, ry + 13, 18, files ? ICON_FILES : !strncmp(clips[i].text, "http", 4) ? ICON_WEB : ICON_TEXT);
        ui_text(v, x + CLIPS_W - 25, ry + 12, "\xC3\x97", 16, 0, i == clip_at(pointer_x, pointer_y) && pointer_x >= clips_x + CLIPS_W - 32 ? ui_theme(0xC02B1B) : UI_FAINT);
    }
}
