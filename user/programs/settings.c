/* settings - the desktop's settings, and what this computer is.

   Background: click one of the pictures; the desktop changes at once and
   remembers it (in /desktop.cfg, kept on the RDX disk).
   Start-up: whether RDX starts the desktop when it boots (a line
   "set DESKTOP=off" in startup.rc turns that off). */
#include "gui.h"

#define W 520
#define H 470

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
    char text[512];
    i64 n = file_read(DESKTOP_SETTINGS, text, sizeof(text) - 1);
    if (n > 0) {
        text[n] = 0;
        const char *b = strstr(text, "background=");
        if (b) background = atoi(b + 11);
    }
    if (background < 0 || background >= DESKTOP_BACKGROUNDS) background = 0;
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
    char text[64];
    snprintf(text, sizeof(text), "background=%d\n", background);
    if (file_write(DESKTOP_SETTINGS, text, strlen(text)) < 0) snprintf(note, sizeof(note), "Could not save the background");
    else gui_settings_changed();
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

    heading(c, 240, "This computer");
    char line[160];
    int y = 274;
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
            if (m.type == MSG_CLOSE || (m.type == MSG_KEY && (m.a == KEY_ESCAPE || m.a == CTRL('Q')))) break;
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
