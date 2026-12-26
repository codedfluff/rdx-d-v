/* theme.c - the colours everything is drawn in (ui.h: ui_theme and its
   relatives).

   Programs are written in one set of colours, the design: dark text on
   white, with blue where something matters. The theme in use is worked out
   from those, so a program needs no colours of its own for each theme:

     - the accent colour takes the place of the blue: the hue is turned and
       the brightness kept, so what could be read still can;
     - dark turns lightness around: white becomes nearly black and dark
       text light, and a colour stays that colour.

   The settings (in /desktop.cfg): accent=0..8, dark=1, glass=0..8 (the
   accent's colour if not set), clear=0..100. */
#include "gui.h"
#include "ui.h"

static const struct { const char *name; short hue, strength; } COLORS[UI_COLORS] = {
    {"Blue", 210, 100}, {"Teal", 182, 90}, {"Green", 138, 80}, {"Gold", 43, 100}, {"Orange", 24, 105},
    {"Red", 2, 95}, {"Pink", 328, 90}, {"Purple", 266, 90}, {"Graphite", 214, 16},
};

static int ready, accent, dark, text_size;

/* What was worked out already: programs ask for the same few again and again. */
static struct { unsigned from, to; int known; } kept[256];

static int number(const char *name, int least, int most, int otherwise) {
    char text[32];
    if (gui_setting(name, text, sizeof(text)) != 0 || !text[0]) return otherwise;
    int n = atoi(text);
    return n < least || n > most ? otherwise : n;
}

void ui_theme_read(void) {
    accent = number("accent", 0, UI_COLORS - 1, 0);
    dark = number("dark", 0, 1, 0);
    text_size = number("textsize", 0, 2, 0);
    memset(kept, 0, sizeof(kept));
    ready = 1;
}

int ui_theme_dark(void) {
    if (!ready) ui_theme_read();
    return dark;
}

int ui_text_size(void) {
    if (!ready) ui_theme_read();
    return text_size;
}

int ui_theme_accent(void) {
    if (!ready) ui_theme_read();
    return accent;
}

const char *ui_color_name(int color) { return color >= 0 && color < UI_COLORS ? COLORS[color].name : ""; }

static float bright(const float *c) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; }

unsigned ui_tint(unsigned design, int color) {
    if (color <= 0 || color >= UI_COLORS) return design;
    float c[3] = {(float)(design >> 16 & 255), (float)(design >> 8 & 255), (float)(design & 255)};
    float high = c[2], low = c[0]; /* (the blues: most blue, least red) */
    if (c[1] > high || c[1] < low || high - low < 3) return design;
    float hue = 240 - 60 * (c[1] - low) / (high - low);
    if (hue < 190 || hue > 235) return design;
    float want = bright(c), much = (high - low) * (float)COLORS[color].strength / 100;
    hue = hue - 210 + (float)COLORS[color].hue;
    if (hue < 0) hue += 360;
    if (hue >= 360) hue -= 360;
    float at = hue / 60;
    int part = (int)at;
    float up = much * (at - (float)part), down = much - up;
    const float SIXTHS[6][3] = {{much, up, 0}, {down, much, 0}, {0, much, up}, {0, down, much}, {up, 0, much}, {much, 0, down}};
    memcpy(c, SIXTHS[part], sizeof(c));
    /* As bright as it was; paler if there is no such colour that bright. */
    float is = bright(c), top = much, scale = 1;
    if (is > want) scale = want / is;
    else if (top - is > 255 - want) scale = (255 - want) / (top - is);
    unsigned out = design & 0xFF000000;
    for (int i = 0; i < 3; i++) {
        float v = is > want ? c[i] * scale : want + (c[i] - is) * scale;
        out |= (unsigned)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f) << (16 - 8 * i);
    }
    return out;
}

unsigned ui_shade(unsigned design) {
    int c[3] = {(int)(design >> 16 & 255), (int)(design >> 8 & 255), (int)(design & 255)}, high = c[0], low = c[0];
    for (int i = 1; i < 3; i++) {
        if (c[i] > high) high = c[i];
        if (c[i] < low) low = c[i];
    }
    int light = (high + low) / 2, now = 31 + (255 - light) * 245 / 255;
    if (now > 237) now = 237;
    unsigned out = design & 0xFF000000;
    for (int i = 0; i < 3; i++) {
        int v = c[i] - light + now;
        out |= (unsigned)(v < 0 ? 0 : v > 255 ? 255 : v) << (16 - 8 * i);
    }
    return out;
}

unsigned ui_accent(unsigned design) {
    if (!ready) ui_theme_read();
    return ui_tint(design, accent);
}

unsigned ui_theme(unsigned design) {
    if (!ready) ui_theme_read();
    if (!accent && !dark) return design;
    unsigned at = (design ^ design >> 8 ^ design >> 16) & 255;
    if (kept[at].known && kept[at].from == design) return kept[at].to;
    unsigned to = ui_tint(design, accent);
    if (dark) to = ui_shade(to);
    kept[at].from = design;
    kept[at].to = to;
    kept[at].known = 1;
    return to;
}

void ui_surface(canvas *c, int x, int y, int w, int h, int r, unsigned top, unsigned bottom) {
    if (ui_theme_dark()) { /* (the light still comes from above) */
        unsigned was = top;
        top = bottom;
        bottom = was;
    }
    ui_box(c, x, y, w, h, r, ui_theme(top), ui_theme(bottom));
}

void ui_edge(canvas *c, int x, int y, int w, int h, int r, unsigned color) { ui_frame(c, x, y, w, h, r, ui_theme(color)); }

/* ---- themes as files: the settings that are about looks, and no others
   (a theme from someone else must not be able to change the password) ---- */

static const char *const PARTS[] = {"accent", "dark", "glass", "clear", "background", "wallpaper"};
#define PART_COUNT (int)(sizeof(PARTS) / sizeof(PARTS[0]))

int ui_theme_apply(const char *text) {
    char values[PART_COUNT][200];
    const char *names[PART_COUNT], *set[PART_COUNT];
    int known = 0;
    for (int i = 0; i < PART_COUNT; i++) names[i] = PARTS[i], set[i] = NULL;
    while (*text) {
        size_t len = 0;
        while (text[len] && text[len] != '\n') len++;
        size_t end = len;
        while (end && (text[end - 1] == '\r' || text[end - 1] == ' ')) end--;
        for (int i = 0; i < PART_COUNT; i++) {
            size_t n = strlen(PARTS[i]);
            if (end <= n || strncmp(text, PARTS[i], n) || text[n] != '=' || end - n - 1 >= sizeof(values[i])) continue;
            memcpy(values[i], text + n + 1, end - n - 1);
            values[i][end - n - 1] = 0;
            if (values[i][0]) set[i] = values[i];
            known++;
        }
        text += len;
        if (*text) text++;
    }
    if (!known) return -1;
    if (gui_settings_set(names, set, PART_COUNT) < 0) return -1;
    gui_settings_changed();
    return 0;
}

int ui_theme_save(const char *path) {
    char text[600] = "# An RDX theme: open it to use it.\n", value[200];
    size_t at = strlen(text);
    for (int i = 0; i < PART_COUNT; i++)
        if (gui_setting(PARTS[i], value, sizeof(value)) == 0) at += (size_t)snprintf(text + at, sizeof(text) - at, "%s=%s\n", PARTS[i], value);
    if (at >= sizeof(text)) return -1;
    if (strchr(text, '=') == NULL) at += (size_t)snprintf(text + at, sizeof(text) - at, "accent=0\n"); /* (as RDX comes) */
    return file_write(path, text, at) < 0 ? -1 : 0;
}

/* ---- the themes that come with RDX, in the order of their backgrounds ---- */

const ui_theme_set UI_THEMES[UI_THEME_COUNT] = {
    {"RDX", "accent=0\n", 6, 0, 0, 0x0A3C78, 0x3F9BD0},
    {"Midnight", "accent=0\ndark=1\nbackground=0\n", 0, 0, 1, 0x121830, 0x3A2262},
    {"Ocean", "accent=1\nbackground=1\n", 1, 1, 0, 0x0F3B5F, 0x1C7C8C},
    {"Forest", "accent=2\ndark=1\nbackground=2\n", 2, 2, 1, 0x13301F, 0x3E6B3A},
    {"Sunset", "accent=4\nbackground=3\n", 3, 4, 0, 0x3B1E40, 0xC2664A},
    {"Graphite", "accent=8\ndark=1\nbackground=4\n", 4, 8, 1, 0x1E2024, 0x4A4F59},
    {"Dawn", "accent=6\nbackground=5\n", 5, 6, 0, 0x4C6EA8, 0xD9A9B8},
};

void ui_theme_picture(canvas *c, int x, int y, int w, int h, const ui_theme_set *t) {
    int a = t->accent, bar = h * 7 / 48;
    ui_box(c, x, y, w, h, 2, t->top, t->bottom);
    ui_box(c, x + 12, y + h / 7, w - 26, h * 28 / 48, 2, ui_tint(0x9CC4EE, a), ui_tint(0x7CA8D8, a));
    unsigned paper = t->dark ? ui_shade(0xFFFFFF) : 0xFFFFFF, ink = t->dark ? ui_shade(0x9AA8BA) : 0x9AA8BA;
    ui_box(c, x + 14, y + h / 7 + 6, w - 30, h * 28 / 48 - 8, 0, paper, paper);
    for (int l = 0; l < h * 28 / 48 / 4 - 4; l++) ui_box(c, x + 17, y + h / 7 + 9 + l * 4, w - 44 - l % 3 * 5, 1, 0, ink, ink);
    ui_box(c, x + w - 28, y + h / 7 + h * 28 / 48 - 8, 10, 4, 1, ui_tint(0x3C8AD8, a), ui_tint(0x1D5FA8, a));
    ui_box(c, x, y + h - bar, w, bar, 0, ui_tint(0x355F92, a), ui_tint(0x0A1A2E, a));
    ui_edge(c, x, y, w, h, 2, 0x5D6B80);
}
