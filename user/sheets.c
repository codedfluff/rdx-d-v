/* sheets.c - questions that slide down inside a window, and the choice of a
   font (see sheets.h). */
#include "sheets.h"
#include "pdfout.h"
#include "ui.h"

#define PAD 20

static int moves(void) { /* (the Control panel can turn all such movement off) */
    char text[16];
    return gui_setting("motion", text, sizeof(text)) != 0 || atoi(text);
}
static int inside(int mx, int my, int x, int y, int w, int h) { return mx >= x && my >= y && mx < x + w && my < y + h; }

static int hides; /* the line shows as stars */
int gui_sheet_hidden(gui_window *win, void (*draw)(void), const char *text, const char *const *answers, int count, oneline *line) {
    hides = 1;
    int k = gui_sheet(win, draw, text, answers, count, line);
    hides = 0;
    return k;
}

int gui_sheet(gui_window *win, void (*draw)(void), const char *text, const char *const *answers, int count, oneline *line) {
    unsigned *behind = NULL;
    int bw = 0, bh = 0, mx = -1, my = -1, picked = -2, buttons = -1, again = 1;
    char first[400];
    const char *rest = strchr(text, '\n');
    snprintf(first, sizeof(first), "%.*s", rest ? (int)(rest - text) : (int)strlen(text), text);
    if (rest) rest++;
    if (count > 4) count = 4;
    u64 began = moves() ? uptime_ms() : 0;
    while (picked == -2) {
        canvas *c = &win->pixels;
        if (again) { /* what is behind it, darkened */
            free(behind);
            bw = c->width, bh = c->height, again = 0;
            behind = malloc((size_t)bw * (size_t)bh * sizeof(unsigned));
            for (int y = 0; behind && y < bh; y++)
                for (int x = 0; x < bw; x++) {
                    unsigned p = c->pixels[(size_t)y * (size_t)c->stride + (size_t)x];
                    behind[(size_t)y * (size_t)bw + (size_t)x] = ((p & 0xFF00FF) * 170 >> 8 & 0xFF00FF) | ((p & 0xFF00) * 170 >> 8 & 0xFF00);
                }
        }
        for (int y = 0; behind && y < bh; y++) memcpy(c->pixels + (size_t)y * (size_t)c->stride, behind + (size_t)y * (size_t)bw, (size_t)bw * sizeof(unsigned));

        /* Its size: the text is drawn once where nobody sees it. */
        int W = bw - 24 < 460 ? bw - 24 : 460, room = W - 2 * PAD, x = (bw - W) / 2, wide[4], all = 0, high;
        canvas none = {c->pixels, 0, 0, c->stride};
        high = ui_paragraph(&none, 0, 0, room, first, UI_SIZE, 0);
        if (rest) high = ui_paragraph(&none, 0, high + 5, room, rest, UI_SIZE, 0);
        if (line) high += 38;
        for (int i = 0; i < count; i++) {
            wide[i] = ui_text_width(answers[i], UI_SIZE, i == 0) + 30;
            if (wide[i] < 78) wide[i] = 78;
            all += wide[i] + 8;
        }
        int below = all - 8 > room, H = PAD - 4 + high + 14 + (below ? count * 34 : 34) + 10;
        u64 gone = uptime_ms() - began;
        int out = 0;
        if (gone < 140) { /* slows down towards its end */
            int left = 1000 - (int)(gone * 1000 / 140);
            out = (int)((i64)H * left / 1000 * left / 1000);
        }
        int y = -6 - out;
        ui_card(c, x, y, W, H + 6);
        int ty = y + PAD + 2;
        if (rest) { /* (the first line is bold, but may be too long for one) */
            if (ui_text_width(first, UI_SIZE, 1) <= room) ui_text(c, x + PAD, ty, first, UI_SIZE, 1, UI_INK), ty += 17;
            else ty = ui_paragraph(c, x + PAD, ty, room, first, UI_SIZE, UI_INK);
            ty = ui_paragraph(c, x + PAD, ty + 5, room, rest, UI_SIZE, UI_FAINT);
        } else ty = ui_paragraph(c, x + PAD, ty, room, first, UI_SIZE, UI_INK);
        int field_y = ty + 8;
        if (line) {
            char stars[sizeof(line->text)];
            memset(stars, '*', sizeof(stars)), stars[strlen(line->text)] = 0;
            ui_field(c, x + PAD, field_y, room, 28, hides ? stars : line->text, line->caret, "");
        }
        int px[4], py[4], bx = x + W - PAD, by = y + 6 + H - (below ? count * 34 : 34) - 10;
        for (int i = 0; i < count; i++) { /* the first at the right, where the eye ends */
            if (below) px[i] = x + PAD, py[i] = by + i * 34, wide[i] = room;
            else px[i] = bx -= wide[i], bx -= 8, py[i] = by;
            ui_button(c, px[i], py[i], wide[i], 28, answers[i], (i == 0 ? UI_ON : 0) | (inside(mx, my, px[i], py[i], wide[i], 28) ? UI_LIT : 0));
        }
        gui_update(win, 0, 0, bw, bh);

        gui_message m;
        int got = gui_next(&m, out ? 12 : -1);
        if (got < 0) { picked = -1; break; }
        if (got == 0) continue;
        if (m.type == MSG_THEME) draw(), again = 1;
        if (m.window != win->id) continue;
        if (m.type == MSG_RESIZED) gui_resized(win, &m), draw(), again = 1;
        if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE) picked = -1;
            else if (m.a == '\n' || m.a == '\r') picked = 0;
            else if (line) oneline_key(line, m.a, m.d);
            else if (m.a > 32 && m.a < 127)
                for (int i = 0; i < count && picked == -2; i++) if (tolower(m.a) == tolower((unsigned char)answers[i][0])) picked = i;
        }
        if (m.type == MSG_MOUSE) {
            int pressed = buttons < 0 ? 0 : m.c & ~buttons; /* (the click that led here is not one for an answer) */
            if (buttons < 0 && !(m.c & MOUSE_LEFT)) buttons = 0;
            if (buttons >= 0) buttons = m.c;
            mx = m.a, my = m.b;
            if (pressed & MOUSE_LEFT) {
                for (int i = 0; i < count; i++) if (inside(mx, my, px[i], py[i], wide[i], 28)) picked = i;
                if (line && inside(mx, my, x + PAD, field_y, room, 28)) oneline_click(line, mx - x - PAD - 8);
            }
        }
    }
    free(behind);
    draw();
    return picked;
}

/* ---------------------------------------------------------------- fonts */

static const char *const FACES[] = {"As usual", "Sans", "Serif", "Mono"};
static const int SIZES[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 48, 60, 72};
#define SIZE_COUNT (int)(sizeof(SIZES) / sizeof(SIZES[0]))

static int style_of(const gui_font *f) {
    return (f->face == 3 ? PDFOUT_MONO : f->face == 2 ? PDFOUT_SERIF : PDFOUT_SANS) | (f->bold ? PDFOUT_BOLD : 0) | (f->italic ? PDFOUT_ITALIC : 0);
}
static void size_line(oneline *o, int size) {
    char t[16];
    snprintf(t, sizeof(t), size & 1 ? "%d.5" : "%d", size / 2);
    oneline_set(o, t);
}

int gui_choose_font(gui_window *parent, void (*resized)(void), gui_font *font) {
    enum { W = 470, H = 372 };
    gui_window *box = gui_window_new(W, H, "Font");
    if (!box) return 0;
    gui_want_hover(box);
    gui_font f = *font;
    oneline line;
    size_line(&line, f.size);
    int done = 0, mx = -1, my = -1, buttons = 0;
    while (!done) {
        canvas *c = &box->pixels;
        ui_box(c, 0, 0, W, H, 0, UI_PANEL, UI_PANEL);
        ui_text(c, 16, 12, "Font", UI_SIZE, 1, UI_INK), ui_text(c, 216, 12, "Size", UI_SIZE, 1, UI_INK);
        ui_box(c, 16, 34, 184, 126, 3, UI_PAPER, UI_PAPER), ui_edge(c, 16, 34, 184, 126, 3, UI_RULE);
        for (int i = 0; i < 4; i++) {
            int y = 38 + i * 30;
            gui_font one = {.face = i};
            if (i == f.face || inside(mx, my, 18, y, 180, 29)) ui_pick(c, 19, y, 178, 28, i == f.face);
            ui_letters(c, 28, y + 20, FACES[i], (int)strlen(FACES[i]), style_of(&one), 17 * 64, UI_INK);
        }
        ui_field(c, 216, 34, 88, 28, line.text, line.caret, "");
        for (int i = 0; i < SIZE_COUNT; i++) { /* four in a row */
            char t[8];
            int x = 216 + i % 4 * 38, y = 68 + i / 4 * 23;
            snprintf(t, sizeof(t), "%d", SIZES[i]);
            ui_button(c, x, y, 35, 21, t, (SIZES[i] * 2 == f.size ? UI_ON : 0) | (inside(mx, my, x, y, 35, 21) ? UI_LIT : 0));
        }
        ui_tick(c, 384, 40, "Bold", f.bold, 0, 0), ui_tick(c, 384, 66, "Italic", f.italic, 0, 0);
        ui_box(c, 16, 174, W - 32, 142, 3, UI_PAPER, UI_PAPER), ui_edge(c, 16, 174, W - 32, 142, 3, UI_RULE);
        canvas part = {c->pixels + (size_t)175 * (size_t)c->stride + 17, W - 34, 140, c->stride}; /* (nothing of the letters goes beyond it) */
        int size = f.size * 64 * 2 / 3, line_h = f.size * 4 / 5; /* half points at 96 dots per inch: 2/3 of a dot each */
        static const char *const SAMPLE[] = {"The quick brown fox", "jumps over 13 lazy dogs", "\xC3\x84\xC3\xB6\xC3\xBC \xC3\xA9\xC3\xA8 \xC5\x99\xC5\xBE \xD0\x96\xD1\x8F \xCE\xA9 & 0123456789"};
        for (int i = 0, y = 14 + f.size * 3 / 5; i < 3 && y < 140 + size / 64; i++, y += line_h) ui_letters(&part, 12, y, SAMPLE[i], (int)strlen(SAMPLE[i]), style_of(&f), size, UI_INK);
        ui_button(c, W - 198, H - 42, 88, 28, "Use it", UI_ON | (inside(mx, my, W - 198, H - 42, 88, 28) ? UI_LIT : 0));
        ui_button(c, W - 104, H - 42, 88, 28, "Cancel", inside(mx, my, W - 104, H - 42, 88, 28) ? UI_LIT : 0);
        gui_update(box, 0, 0, W, H);

        gui_message m;
        if (gui_next(&m, -1) < 0) break;
        if (m.window != box->id) {
            if (parent && m.window == parent->id && m.type == MSG_RESIZED) { gui_resized(parent, &m); if (resized) resized(); }
            if (m.type == MSG_CLOSE) gui_raise(box);
            continue;
        }
        if (m.type == MSG_CLOSE) done = 2;
        if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE) done = 2;
            else if (m.a == '\n' || m.a == '\r') done = 1;
            else if (m.a == KEY_UP && f.face > 0) f.face--;
            else if (m.a == KEY_DOWN && f.face < 3) f.face++;
            else if (m.a == CTRL('B')) f.bold = !f.bold;
            else if (oneline_key(&line, m.a, m.d)) {
                int size2 = atoi(line.text) * 2 + (strstr(line.text, ".5") || strstr(line.text, ",5"));
                if (size2 >= 8 && size2 <= 800) f.size = size2;
            }
        }
        if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c, mx = m.a, my = m.b;
            if (!(pressed & MOUSE_LEFT)) continue;
            if (inside(mx, my, 18, 38, 180, 120)) f.face = (my - 38) / 30;
            if (inside(mx, my, 216, 34, 88, 28)) oneline_click(&line, mx - 224);
            for (int i = 0; i < SIZE_COUNT; i++) if (inside(mx, my, 216 + i % 4 * 38, 68 + i / 4 * 23, 35, 21)) f.size = SIZES[i] * 2, size_line(&line, f.size);
            if (inside(mx, my, 384, 38, 80, 22)) f.bold = !f.bold;
            if (inside(mx, my, 384, 64, 80, 22)) f.italic = !f.italic;
            if (inside(mx, my, W - 198, H - 42, 88, 28)) done = 1;
            if (inside(mx, my, W - 104, H - 42, 88, 28)) done = 2;
        }
    }
    gui_window_close(box);
    if (done == 1) *font = f;
    return done == 1;
}
