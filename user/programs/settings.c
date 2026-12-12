/* settings - the desktop's settings, and what this computer is.

   Background: click one of the pictures; the desktop changes at once and
   remembers it (in /desktop.cfg, kept on the RDX disk).
   Start-up: whether RDX starts the desktop when it boots (a line
   "set DESKTOP=off" in startup.rc turns that off).
   Lock screen: a password for it (type it, then Set or Enter; only a
   salted hash is kept), and how long with no input before it locks. */
#include "gui.h"

#define W 520
#define H 620

#define C_BG 0xF4F6FA
#define C_TEXT 0x1E2230
#define C_DIM 0x5D6578
#define C_HEAD 0x2D3A5C
#define C_LINE 0xD5DAE3
#define C_ACCENT 0x3D5A99

static gui_window *win;
static int background;
static int autostart = 1;
static char note[96];
static int lock_after, has_password;
static char password[64]; /* being typed */
static int password_len;

/* The lock screen's controls. */
#define LOCK_Y 274
#define FIELD_X 110
#define FIELD_W 220
#define SET_X 340
#define SET_W 60
#define REMOVE_X 410
#define REMOVE_W 80
#define AFTER_Y 334
static const int AFTER[] = {0, 5, 15, 30};
static const char *AFTER_NAMES[] = {"Never", "5 min", "15 min", "30 min"};
#define AFTER_COUNT 4
static int after_x(int i) { return 120 + i * 88; }
#define INFO_Y 446

/* The same pictures the desktop draws (top colour, bottom colour). */
static const unsigned BACKGROUNDS[DESKTOP_BACKGROUNDS][2] = {
    {0x121830, 0x3A2262}, {0x0F3B5F, 0x1C7C8C}, {0x13301F, 0x3E6B3A},
    {0x3B1E40, 0xC2664A}, {0x1E2024, 0x4A4F59}, {0x4C6EA8, 0xD9A9B8},
};
static const char *BACKGROUND_NAMES[DESKTOP_BACKGROUNDS] = {"Midnight", "Ocean", "Forest", "Sunset", "Graphite", "Dawn"};

#define SWATCH_W 72
#define SWATCH_H 48
#define SWATCH_Y 60
#define CHECK_Y 182

static int swatch_x(int i) { return 20 + i * (SWATCH_W + 10); }

/* ---------------------------------------------------------------- reading and saving */

static void load(void) {
    char text[64];
    if (gui_setting("background", text, sizeof(text)) == 0) background = atoi(text);
    if (background < 0 || background >= DESKTOP_BACKGROUNDS) background = 0;
    lock_after = gui_setting("lock_after", text, sizeof(text)) == 0 ? atoi(text) : 0;
    has_password = gui_lock_has_password();
    i64 n;
    /* startup.rc: is there a "set DESKTOP=off"? */
    char *rc = malloc(16384);
    if (!rc) return;
    n = file_read("/startup.rc", rc, 16383);
    autostart = 1;
    if (n > 0) {
        rc[n < 16383 ? n : 16383] = 0;
        for (char *line = rc; line && *line;) {
            char *end = strchr(line, '\n');
            while (*line == ' ' || *line == '\t') line++;
            if (strncmp(line, "set DESKTOP=off", 15) == 0) autostart = 0;
            line = end ? end + 1 : NULL;
        }
    }
    free(rc);
}

static void save_background(void) {
    char text[16];
    snprintf(text, sizeof(text), "%d", background);
    if (gui_setting_set("background", text) < 0) snprintf(note, sizeof(note), "Could not save the background");
    else gui_settings_changed();
}

static void set_password(void) {
    if (!password_len) {
        snprintf(note, sizeof(note), "Type a password first (in the box)");
        return;
    }
    if (gui_lock_set(password) < 0) {
        snprintf(note, sizeof(note), "Could not save the password");
    } else {
        has_password = 1;
        snprintf(note, sizeof(note), "Password set: the lock screen asks for it");
        gui_settings_changed();
    }
    memset(password, 0, sizeof(password));
    password_len = 0;
}

static void remove_password(void) {
    if (gui_lock_set("") < 0) {
        snprintf(note, sizeof(note), "Could not remove the password");
        return;
    }
    has_password = 0;
    snprintf(note, sizeof(note), "No password: a click opens the lock screen");
    gui_settings_changed();
}

static void set_lock_after(int minutes) {
    char text[16];
    snprintf(text, sizeof(text), "%d", minutes);
    if (gui_setting_set("lock_after", minutes ? text : NULL) < 0) {
        snprintf(note, sizeof(note), "Could not save that");
        return;
    }
    lock_after = minutes;
    gui_settings_changed();
}

/* Rewrite startup.rc without its DESKTOP lines, adding "set DESKTOP=off"
   if the desktop should not start. */
static void save_autostart(void) {
    char *rc = malloc(16384), *out = malloc(16384 + 64);
    if (!rc || !out) {
        free(rc);
        free(out);
        return;
    }
    i64 n = file_read("/startup.rc", rc, 16383);
    if (n < 0) n = 0;
    rc[n < 16383 ? n : 16383] = 0;
    size_t at = 0;
    for (char *line = rc; *line;) {
        char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
        const char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (strncmp(s, "set DESKTOP=", 12) != 0) {
            memcpy(out + at, line, len);
            at += len;
        }
        line += len;
    }
    if (at && out[at - 1] != '\n') out[at++] = '\n';
    if (!autostart) {
        const char *off = "set DESKTOP=off\n";
        memcpy(out + at, off, strlen(off));
        at += strlen(off);
    }
    if (file_write("/startup.rc", out, at) < 0) snprintf(note, sizeof(note), "Could not change startup.rc");
    else snprintf(note, sizeof(note), autostart ? "The desktop will start when RDX boots" : "RDX will boot to the text console");
    free(rc);
    free(out);
}

/* ---------------------------------------------------------------- drawing */

static unsigned mix(unsigned a, unsigned b, int t) {
    unsigned out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int x = (int)(a >> shift & 255), y = (int)(b >> shift & 255);
        out |= (unsigned)(x + (y - x) * t / 255) << shift;
    }
    return out;
}

static void heading(canvas *c, int y, const char *text) {
    draw_text(c, 20, y, text, C_HEAD);
    fill_rect(c, 20, y + CHAR_HEIGHT + 4, W - 40, 1, C_LINE);
}

/* The first line of a /proc file (without its newline). */
static void proc_line(const char *file, const char *starting, char *out, size_t size) {
    char text[2048];
    out[0] = 0;
    i64 n = file_read(file, text, sizeof(text) - 1);
    if (n <= 0) return;
    text[n] = 0;
    char *line = text;
    if (starting) {
        char *found = strstr(text, starting);
        if (found) line = found;
    }
    char *end = strchr(line, '\n');
    if (end) *end = 0;
    snprintf(out, size, "%s", line);
}

static void draw(void) {
    canvas *c = &win->pixels;
    fill_rect(c, 0, 0, W, H, C_BG);
    heading(c, 24, "Background");
    for (int i = 0; i < DESKTOP_BACKGROUNDS; i++) {
        int x = swatch_x(i);
        if (i == background) fill_rect(c, x - 3, SWATCH_Y - 3, SWATCH_W + 6, SWATCH_H + 6, C_ACCENT);
        for (int y = 0; y < SWATCH_H; y++) fill_rect(c, x, SWATCH_Y + y, SWATCH_W, 1, mix(BACKGROUNDS[i][0], BACKGROUNDS[i][1], y * 255 / SWATCH_H));
        int tw = (int)strlen(BACKGROUND_NAMES[i]) * CHAR_WIDTH;
        draw_text(c, x + (SWATCH_W - tw) / 2, SWATCH_Y + SWATCH_H + 8, BACKGROUND_NAMES[i], i == background ? C_ACCENT : C_DIM);
    }

    heading(c, 146, "Start-up");
    fill_rect(c, 20, CHECK_Y, 18, 18, C_DIM);
    fill_rect(c, 21, CHECK_Y + 1, 16, 16, 0xFFFFFF);
    if (autostart) {
        fill_rect(c, 24, CHECK_Y + 4, 10, 10, C_ACCENT);
    }
    draw_text(c, 48, CHECK_Y + 1, "Start the desktop when RDX boots", C_TEXT);
    draw_text(c, 48, CHECK_Y + 22, "(off: RDX starts in the text console; type desktop there)", C_DIM);

    heading(c, 240, "Lock screen");
    draw_text(c, 20, LOCK_Y + 5, "Password:", C_TEXT);
    fill_rect(c, FIELD_X, LOCK_Y, FIELD_W, 26, C_ACCENT);
    fill_rect(c, FIELD_X + 1, LOCK_Y + 1, FIELD_W - 2, 24, 0xFFFFFF);
    for (int i = 0; i < password_len && 10 + i * 12 < FIELD_W - 12; i++) fill_rect(c, FIELD_X + 8 + i * 12, LOCK_Y + 9, 8, 8, C_TEXT);
    fill_rect(c, FIELD_X + 8 + password_len * 12, LOCK_Y + 5, 2, 16, C_ACCENT);
    fill_rect(c, SET_X, LOCK_Y, SET_W, 26, C_ACCENT);
    draw_text(c, SET_X + (SET_W - 3 * CHAR_WIDTH) / 2, LOCK_Y + 5, "Set", 0xFFFFFF);
    fill_rect(c, REMOVE_X, LOCK_Y, REMOVE_W, 26, has_password ? C_DIM : C_LINE);
    draw_text(c, REMOVE_X + (REMOVE_W - 6 * CHAR_WIDTH) / 2, LOCK_Y + 5, "Remove", 0xFFFFFF);
    draw_text(c, 20, LOCK_Y + 34, has_password ? "A password is set." : "No password: a click opens the lock screen.", C_DIM);
    draw_text(c, 20, AFTER_Y + 5, "Lock after:", C_TEXT);
    for (int i = 0; i < AFTER_COUNT; i++) {
        int on = lock_after == AFTER[i];
        fill_rect(c, after_x(i), AFTER_Y, 80, 26, on ? C_ACCENT : C_LINE);
        int tw = (int)strlen(AFTER_NAMES[i]) * CHAR_WIDTH;
        draw_text(c, after_x(i) + (80 - tw) / 2, AFTER_Y + 5, AFTER_NAMES[i], on ? 0xFFFFFF : C_TEXT);
    }
    draw_text(c, 20, AFTER_Y + 34, "Lock now: Lock in the start menu, or right-click the desktop.", C_DIM);

    heading(c, INFO_Y - 34, "This computer");
    char line[160];
    int y = INFO_Y;
    proc_line("/proc/version", NULL, line, sizeof(line));
    draw_text(c, 20, y, line, C_TEXT);
    y += 20;
    sys_info info;
    if (sysinfo(&info) == 0) {
        u64 up = info.uptime_ms / 1000;
        snprintf(line, sizeof(line), "Processors: %d    Up for %dh %02dm %02ds", (int)info.cpus, (int)(up / 3600), (int)(up / 60 % 60), (int)(up % 60));
        draw_text(c, 20, y, line, C_TEXT);
        y += 20;
    }
    proc_line("/proc/mem", "physical", line, sizeof(line));
    if (line[0]) {
        draw_text(c, 20, y, line, C_TEXT);
        y += 20;
    }
    proc_line("/proc/display", NULL, line, sizeof(line));
    if (line[0]) {
        draw_text(c, 20, y, line, C_TEXT);
        y += 20;
    }
    proc_line("/proc/disk", NULL, line, sizeof(line));
    if (line[0]) {
        draw_text(c, 20, y, line, C_TEXT);
        y += 20;
    }
    if (note[0]) draw_text(c, 20, H - 30, note, C_ACCENT);
    gui_update(win, 0, 0, W, H);
}

static void click(int x, int y) {
    note[0] = 0;
    for (int i = 0; i < DESKTOP_BACKGROUNDS; i++) {
        if (x >= swatch_x(i) && x < swatch_x(i) + SWATCH_W && y >= SWATCH_Y && y < SWATCH_Y + SWATCH_H + 24) {
            if (background != i) {
                background = i;
                save_background();
            }
            return;
        }
    }
    if (y >= CHECK_Y - 2 && y < CHECK_Y + 20 && x >= 18 && x < 48 + 33 * CHAR_WIDTH) {
        autostart = !autostart;
        save_autostart();
    }
    if (y >= LOCK_Y && y < LOCK_Y + 26) {
        if (x >= SET_X && x < SET_X + SET_W) set_password();
        else if (x >= REMOVE_X && x < REMOVE_X + REMOVE_W && has_password) remove_password();
    }
    if (y >= AFTER_Y && y < AFTER_Y + 26)
        for (int i = 0; i < AFTER_COUNT; i++)
            if (x >= after_x(i) && x < after_x(i) + 80 && lock_after != AFTER[i]) set_lock_after(AFTER[i]);
}

/* Keys go to the password box. Returns 0 to close the window. */
static int key(int k) {
    note[0] = 0;
    if (k == CTRL('Q')) return 0;
    if (k == KEY_ESCAPE) {
        if (!password_len) return 0;
        memset(password, 0, sizeof(password));
        password_len = 0;
    } else if (k == '\n' || k == '\r') {
        set_password();
    } else if (k == '\b' || k == 127) {
        if (password_len) password[--password_len] = 0;
    } else if (k >= 32 && k < 127 && password_len < (int)sizeof(password) - 1) {
        password[password_len++] = (char)k;
    }
    return 1;
}

int main(void) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("settings: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new(W, H, "Settings");
    if (!win) return 1;
    load();
    draw();
    int buttons = 0;
    u64 last = uptime_ms();
    for (;;) {
        gui_message m;
        int got = gui_next(&m, 1000);
        if (got < 0) return 0;
        if (got > 0) {
            if (m.type == MSG_CLOSE) break;
            if (m.type == MSG_KEY) {
                if (!key(m.a)) break;
                draw();
            }
            if (m.type == MSG_MOUSE) {
                int down = m.c & ~buttons;
                buttons = m.c;
                if (down & MOUSE_LEFT) {
                    click(m.a, m.b);
                    draw();
                }
            }
        }
        if (uptime_ms() - last >= 1000) { /* (the uptime ticks on) */
            last = uptime_ms();
            draw();
        }
    }
    gui_window_close(win);
    return 0;
}
