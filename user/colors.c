/* colors.c - the window to choose a colour in (gui_choose_color in gui.h):
   a field of all its shades, a bar of all colours, how strong it is, its
   number, and those used lately. */
#include "gui.h"
#include "oneline.h"
#include "ui.h"

#define W 430
#define FIELD 200
#define X0 14
#define Y0 14
#define BAR_X (X0 + FIELD + 12)
#define SIDE_X (BAR_X + 36)
#define LATELY 14

static const unsigned USUAL[28] = {0x000000, 0x434343, 0x7F7F7F, 0xB7B7B7, 0xD9D9D9, 0xF3F3F3, 0xFFFFFF, 0xC02A20, 0xE5484D, 0xF76B15, 0xF5D90A, 0x30A46C, 0x0090FF, 0x8E4EC6,
                                   0x7A2E1D, 0xF6B1AC, 0xFFC799, 0xFFF3A3, 0x9BE3B5, 0x9AD4FF, 0xD6B8F0, 0x5B0F00, 0x783F04, 0x7F6000, 0x274E13, 0x0C343D, 0x1F3A6E, 0x4C1130};

static unsigned from_hsv(float h, float s, float v) { /* h: 0 to 6; the others 0 to 1 */
    float c[3];
    for (int i = 0; i < 3; i++) { /* red is strongest at 0, green at 2, blue at 4 */
        float d = h - 2 * i;
        if (d < 0) d = -d;
        if (d > 3) d = 6 - d;
        d = d < 1 ? 1 : d < 2 ? 2 - d : 0;
        c[i] = v * (1 - s + s * d);
    }
    return (unsigned)(c[0] * 255 + 0.5f) << 16 | (unsigned)(c[1] * 255 + 0.5f) << 8 | (unsigned)(c[2] * 255 + 0.5f);
}
static void to_hsv(unsigned c, float *h, float *s, float *v) { /* (a grey keeps the colour there was) */
    float r = (c >> 16 & 255) / 255.0f, g = (c >> 8 & 255) / 255.0f, b = (c & 255) / 255.0f;
    float hi = r > g ? r > b ? r : b : g > b ? g : b, lo = r < g ? r < b ? r : b : g < b ? g : b, d = hi - lo;
    *v = hi;
    if (hi > 0) *s = d / hi;
    if (d <= 0) return;
    *h = hi == r ? (g - b) / d : hi == g ? 2 + (b - r) / d : 4 + (r - g) / d;
    if (*h < 0) *h += 6;
}
static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int read_number(const char *s, unsigned *out) { /* #rgb or #rrggbb */
    unsigned v = 0;
    int n = 0;
    while (*s == ' ' || *s == '#') s++;
    for (; hex_digit(*s) >= 0 && n < 7; s++, n++) v = v << 4 | (unsigned)hex_digit(*s);
    if (*s || (n != 3 && n != 6)) return -1;
    if (n == 3) v = (v >> 8 & 15) * 0x110000 | (v >> 4 & 15) * 0x1100 | (v & 15) * 0x11;
    *out = v;
    return 0;
}

int gui_choose_color(gui_window *parent, void (*resized)(void), const char *title, unsigned *color, int with_strength) {
    int H = Y0 + FIELD + 118 + (with_strength ? 34 : 0), swatch_y = Y0 + FIELD + 12 + (with_strength ? 34 : 0);
    gui_window *box = gui_window_new(W, H, title);
    if (!box) return 0;
    gui_want_hover(box);
    float h = 0, s = 0, v = 0;
    unsigned was = *color & 0xFFFFFF, now = was, lately[LATELY];
    int strong = with_strength ? (int)(*color >> 24) : 255, count = 0, done = 0, held = 0, buttons = 0, mx = -1, my = -1, typed = 0;
    to_hsv(now, &h, &s, &v);
    char text[LATELY * 8 + 8];
    if (gui_setting("colors_lately", text, sizeof(text)) == 0) /* rrggbb and so on, with a space after each */
        for (const char *p = text; strlen(p) >= 6 && count < LATELY; p += p[6] ? 7 : 6) {
            char one[7];
            snprintf(one, sizeof(one), "%.6s", p);
            if (read_number(one, &lately[count]) == 0) count++;
        }
    oneline line;
    snprintf(text, sizeof(text), "%06X", now);
    oneline_set(&line, text);
    while (!done) {
        canvas *c = &box->pixels;
        ui_box(c, 0, 0, W, H, 0, UI_PANEL, UI_PANEL);
        for (int y = 0; y < FIELD; y++)
            for (int x = 0; x < FIELD; x++) c->pixels[(size_t)(Y0 + y) * (size_t)c->stride + (size_t)(X0 + x)] = from_hsv(h, (float)x / (FIELD - 1), 1 - (float)y / (FIELD - 1));
        for (int y = 0; y < FIELD; y++) fill_rect(c, BAR_X, Y0 + y, 20, 1, from_hsv(6.0f * y / FIELD, 1, 1));
        int px = X0 + (int)(s * (FIELD - 1)), py = Y0 + (int)((1 - v) * (FIELD - 1)), hy = Y0 + (int)(h * FIELD / 6);
        ui_frame(c, px - 6, py - 6, 13, 13, 6, 0), ui_frame(c, px - 5, py - 5, 11, 11, 5, 0xFFFFFF);
        ui_frame(c, BAR_X - 3, hy - 3, 26, 7, 2, UI_INK), ui_frame(c, BAR_X - 2, hy - 2, 24, 5, 1, 0xFFFFFF);
        ui_text(c, SIDE_X, Y0, "New", UI_SIZE, 0, UI_FAINT), ui_text(c, SIDE_X + 78, Y0, "Before", UI_SIZE, 0, UI_FAINT);
        ui_box(c, SIDE_X, Y0 + 20, 77, 46, 0, now, now), ui_box(c, SIDE_X + 77, Y0 + 20, 77, 46, 0, was, was);
        ui_edge(c, SIDE_X, Y0 + 20, 154, 46, 0, 0x8D9DB2);
        ui_text(c, SIDE_X, Y0 + 83, "Number", UI_SIZE, 0, UI_INK);
        ui_field(c, SIDE_X + 64, Y0 + 77, 90, 27, line.text, line.caret, "RRGGBB");
        snprintf(text, sizeof(text), "Red %u   Green %u   Blue %u", now >> 16, now >> 8 & 255, now & 255);
        ui_text_fit(c, SIDE_X, Y0 + 114, 156, text, 12, 0, UI_FAINT);
        ui_button(c, SIDE_X, Y0 + FIELD - 28, 74, 28, "Use it", UI_ON | (mx >= SIDE_X && mx < SIDE_X + 74 && my >= Y0 + FIELD - 28 && my < Y0 + FIELD ? UI_LIT : 0));
        ui_button(c, SIDE_X + 80, Y0 + FIELD - 28, 74, 28, "Cancel", mx >= SIDE_X + 80 && mx < SIDE_X + 154 && my >= Y0 + FIELD - 28 && my < Y0 + FIELD ? UI_LIT : 0);
        if (with_strength) {
            snprintf(text, sizeof(text), "Strength %d %%", (strong * 100 + 127) / 255);
            ui_text(c, X0, Y0 + FIELD + 14, text, UI_SIZE, 0, UI_INK);
            ui_slider(c, X0 + 110, Y0 + FIELD + 12, W - 2 * X0 - 110, strong, 255, 0);
        }
        for (int i = 0; i < 28 + count; i++) {
            int x = X0 + i % 14 * 29, y = swatch_y + i / 14 * 27 + (i >= 28 ? 4 : 0);
            unsigned one = i < 28 ? USUAL[i] : lately[i - 28];
            ui_box(c, x, y, 24, 22, 3, one, one), ui_edge(c, x, y, 24, 22, 3, one == now ? 0x1D5FA8 : 0x8D9DB2);
        }
        gui_update(box, 0, 0, W, H);

        gui_message m;
        int got = gui_next(&m, -1), changed = 0;
        if (got < 0) break;
        if (got == 0) continue;
        if (parent && m.window == parent->id) {
            if ((m.type == MSG_RESIZED && gui_resized(parent, &m) == 0) || m.type == MSG_THEME) resized();
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE) break;
            if (m.a == '\r' || m.a == '\n') done = 1;
            else if (oneline_key(&line, m.a, m.d)) {
                typed = 1;
                if (read_number(line.text, &now) == 0) to_hsv(now, &h, &s, &v);
            }
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons & MOUSE_LEFT;
            buttons = m.c, mx = m.a, my = m.b;
            if (!(m.c & MOUSE_LEFT)) held = 0;
            if (pressed) {
                held = 0;
                if (my >= Y0 && my < Y0 + FIELD) {
                    if (mx >= X0 && mx < X0 + FIELD) held = 1;
                    else if (mx >= BAR_X - 4 && mx < BAR_X + 24) held = 2;
                }
                if (with_strength && my >= Y0 + FIELD + 8 && my < Y0 + FIELD + 36 && mx >= X0 + 104) held = 3;
                if (my >= Y0 + FIELD - 28 && my < Y0 + FIELD && mx >= SIDE_X && mx < SIDE_X + 154) done = mx < SIDE_X + 77 ? 1 : 2;
                if (mx >= SIDE_X + 77 && mx < SIDE_X + 154 && my >= Y0 + 20 && my < Y0 + 66) now = was, changed = 2;
                if (mx >= SIDE_X + 64 && my >= Y0 + 77 && my < Y0 + 104) oneline_click(&line, mx - SIDE_X - 70);
                for (int i = 0; i < 28 + count; i++) {
                    int x = X0 + i % 14 * 29, y = swatch_y + i / 14 * 27 + (i >= 28 ? 4 : 0);
                    if (mx >= x && mx < x + 27 && my >= y && my < y + 25) now = i < 28 ? USUAL[i] : lately[i - 28], changed = 2;
                }
            }
            float ax = (float)(mx - X0) / (FIELD - 1), ay = (float)(my - Y0) / (FIELD - 1);
            ax = ax < 0 ? 0 : ax > 1 ? 1 : ax, ay = ay < 0 ? 0 : ay > 1 ? 1 : ay;
            if (held == 1) s = ax, v = 1 - ay, changed = 1;
            if (held == 2) h = ay * 5.999f, changed = 1;
            if (held == 3) { strong = (mx - X0 - 116) * 255 / (W - 2 * X0 - 122); strong = strong < 0 ? 0 : strong > 255 ? 255 : strong; }
        }
        if (changed == 1) now = from_hsv(h, s, v);
        if (changed == 2) to_hsv(now, &h, &s, &v);
        if (changed) snprintf(text, sizeof(text), "%06X", now), oneline_set(&line, text), typed = 0;
    }
    gui_window_close(box);
    unsigned last;
    if (done != 1 || (typed && read_number(line.text, &last) != 0)) return 0;
    *color = (with_strength ? (unsigned)strong << 24 : *color & 0xFF000000) | now;
    /* Among those used lately, first, unless it is there for everybody anyway. */
    for (int i = 0; i < 28; i++) if (USUAL[i] == now) return 1;
    size_t at = (size_t)snprintf(text, sizeof(text), "%06X", now);
    for (int i = 0, n = 1; i < count && n < LATELY; i++) if (lately[i] != now) at += (size_t)snprintf(text + at, sizeof(text) - at, " %06X", lately[i]), n++;
    gui_setting_set("colors_lately", text);
    return 1;
}
