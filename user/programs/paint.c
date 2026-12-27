/* paint - draw and change pictures: layers, transparency, brushes, shapes,
   writing.
   Usage: paint [picture]
          paint --info PICTURE    (its size and layers, in the terminal)
          paint --screen          (over the whole screen: a simple one, which
                                  also works without the desktop)

   Tools (left): choose a part with a box, an oval, freely (Lasso) or by its
   colour (Alike); Shift adds to it, Alt takes away. Move takes what is
   chosen (or the whole layer) along; its corners change its size (Shift:
   freely). Brush, Pencil, Eraser, Fill, Fade (from the first colour to the
   second), Pick (the colour under the pointer), shapes and Text. The right
   button paints with the second colour.

   Layers (right): each can be hidden, weaker, or mixed with those below in
   other ways. Menus at the top: Picture, Part, Layer, Looks.

   Keys: b brush, p pencil, e eraser, f fill, g fade, i pick, l line, a arrow, r box,
   u round box, o ellipse, t text, m choose, n oval, j lasso, w alike, v move; x changes the two colours over,
   1-8 a colour, [ and ] the size; + and - or Ctrl+wheel look closer or from
   further away, 0 all of it, the middle button moves the paper.
   Ctrl+Z and Ctrl+Y undo and redo, Ctrl+C, X, V copy, cut, paste, Ctrl+A all,
   Ctrl+D nothing chosen, Delete rubs out; Ctrl+N, O, S, P: new, open, save, print.
   Files: .ora keeps the layers (Krita and GIMP know it), .png and .jpg do not. */
#include "gui.h"
#include "drawing.h"
#include "fileops.h"
#include "oneline.h"
#include "pdfout.h"
#include "photo.h"
#include "png.h"
#include "print.h"
#include "ui.h"

int paint_on_screen(void); /* paintscreen.c */

#define BAR 74
#define TOOLS_W 84
#define SIDE_W 196
#define FOOT 26
#define SCROLL 14
#define LAYER_H 42

enum { MOVE, SELECT, OVAL, LASSO, ALIKE, BRUSH, PENCIL, ERASER, FILL, FADE, PICK, LINE, ARROW, BOX, ROUND, ELLIPSE, TEXT, TOOLS };
static const char *const TOOL_NAMES[TOOLS] = {"Move", "Choose", "Oval", "Lasso", "Alike", "Brush", "Pencil", "Eraser", "Fill", "Fade", "Pick", "Line", "Arrow", "Box", "Round", "Ellipse", "Text"};
static const char TOOL_KEYS[] = "vmnjwbpefgilaruot";
static const char *const TOOL_HELP[TOOLS] = {"Drag what is chosen, or the layer; the corners change its size", "Drag a box; Shift adds, Alt takes away", "Drag an oval; Shift adds, Alt takes away", "Draw around it; Shift adds, Alt takes away",
    "Click a colour: all like it that hangs together", "The right button paints with the second colour", "A thin hard line", "Rubs out down to what is below", "Fills what is of one colour", "From the first colour to the second", "Takes the colour from the picture", "", "", "", "", "", "Click where it begins; Enter is a new line, Escape gives up"};
static const unsigned PALETTE[] = {0x111111, 0xE5484D, 0x30A46C, 0x0090FF, 0xF5D90A, 0x8E4EC6, 0xF76B15, 0x6C7380, 0xFFFFFF, 0x7A2E1D, 0xF7A8B8, 0x9BE3B5, 0x9AD4FF, 0xFFF3A3, 0xD6B8F0, 0xFFC799, 0x1F3A6E, 0xC8CED6};
#define COLORS (int)(sizeof(PALETTE) / sizeof(PALETTE[0]))

static gui_window *win;
static canvas *cv;
static Drawing D;
static unsigned *flat;          /* the picture as it looks, D.s.w * D.s.h */
static int flat_w, flat_h;
static int zoom = 100, sx, sy;  /* percent; what of the picture (in pixels of the view) is at the view's corner */
static int tool = BRUSH, size = 6, soft = 20, strong = 100, near = 40, all_layers = 1, filled, round_fade, text_size = 32, text_face, text_bold, text_italic;
static unsigned front = 0x111111, back = 0xFFFFFF;
static char file[256], status[200];
static int saved_changes, layers_top, hot = -1, mouse_x = -1, mouse_y = -1;
static image copied;            /* what was copied here, with its transparent parts */

/* ---------------------------------------------------------------- the view */

static const int ZOOMS[] = {5, 10, 17, 25, 33, 50, 67, 100, 150, 200, 300, 400, 600, 800, 1200, 1600, 3200};
#define ZOOM_COUNT (int)(sizeof(ZOOMS) / sizeof(ZOOMS[0]))
static int view_w(void) { return win->width - TOOLS_W - SIDE_W - SCROLL; }
static int view_h(void) { return win->height - BAR - FOOT - SCROLL; }
static int shown_w(void) { return (int)((i64)D.s.w * zoom / 100) + (D.s.w * zoom % 100 != 0); }
static int shown_h(void) { return (int)((i64)D.s.h * zoom / 100) + (D.s.h * zoom % 100 != 0); }
static int off_x(void) { return shown_w() < view_w() ? (view_w() - shown_w()) / 2 : -sx; } /* where the picture begins in the view */
static int off_y(void) { return shown_h() < view_h() ? (view_h() - shown_h()) / 2 : -sy; }
static void keep_in(void) {
    if (sx > shown_w() - view_w()) sx = shown_w() - view_w();
    if (sy > shown_h() - view_h()) sy = shown_h() - view_h();
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
}
static float pic_x(int x) { return (x - TOOLS_W - off_x() + 0.5f) * 100 / zoom; }
static float pic_y(int y) { return (y - BAR - off_y() + 0.5f) * 100 / zoom; }
static int down(float v) { int i = (int)v; return i > v ? i - 1 : i; }
static int win_x(float x) { return TOOLS_W + off_x() + (int)(x * zoom / 100); }
static int win_y(float y) { return BAR + off_y() + (int)(y * zoom / 100); }
static void set_zoom(int to, int x, int y) { /* what is at (x, y) of the window stays there */
    float px = pic_x(x), py = pic_y(y);
    zoom = to;
    sx = (int)(px * zoom / 100) - (x - TOOLS_W), sy = (int)(py * zoom / 100) - (y - BAR);
    keep_in();
}
static void zoom_step(int by, int x, int y) {
    int i = 0;
    while (i < ZOOM_COUNT - 1 && ZOOMS[i] < zoom) i++;
    if (by < 0 || ZOOMS[i] == zoom) i += by;
    if (i >= 0 && i < ZOOM_COUNT) set_zoom(ZOOMS[i], x, y);
}
static void zoom_all(void) {
    int z = 100;
    while (z > 5 && ((i64)D.s.w * z / 100 > view_w() - 8 || (i64)D.s.h * z / 100 > view_h() - 8)) z--;
    zoom = z, sx = sy = 0;
}

/* Bring `flat` up to date. */
static int freshen(void) {
    if (!flat || flat_w != D.s.w || flat_h != D.s.h) {
        free(flat);
        flat = malloc((size_t)D.s.w * (size_t)D.s.h * 4);
        flat_w = D.s.w, flat_h = D.s.h;
        D.x0 = D.y0 = 0, D.x1 = D.s.w, D.y1 = D.s.h;
        keep_in();
    }
    if (!flat) return 0;
    if (D.x1 > D.x0) drawing_show(&D, D.x0, D.y0, D.x1 - D.x0, D.y1 - D.y0, flat + (size_t)D.y0 * (size_t)flat_w + D.x0, flat_w);
    D.x0 = D.x1 = 0;
    return 1;
}
static unsigned on_checks(unsigned v, int x, int y) {
    unsigned a = v >> 24, g = (x >> 3 ^ y >> 3) & 1 ? 0xD5D9DE : 0xFFFFFF, out = 0;
    if (a == 255) return v & 0xFFFFFF;
    for (int s = 0; s < 24; s += 8) out |= ((v >> s & 255) * a + (g >> s & 255) * (255 - a) + 127) / 255 << s;
    return out;
}
static int is_chosen(int x, int y) { return x >= 0 && y >= 0 && x < D.s.w && y < D.s.h && D.s.chosen[(size_t)y * (size_t)D.s.w + (size_t)x] > 127; }

static void draw_view(void) {
    int w = view_w(), h = view_h(), ox = off_x(), oy = off_y();
    canvas v = {cv->pixels + (size_t)BAR * (size_t)cv->stride + TOOLS_W, w, h, cv->stride};
    fill_rect(&v, 0, 0, w, h, ui_theme(0xC3CCD7));
    if (w < 1 || h < 1 || !freshen()) return;
    int x0 = ox > 0 ? ox : 0, y0 = oy > 0 ? oy : 0, x1 = ox + shown_w() < w ? ox + shown_w() : w, y1 = oy + shown_h() < h ? oy + shown_h() : h;
    int points = zoom >= 100 ? 1 : zoom >= 50 ? 2 : zoom >= 25 ? 4 : 6; /* (each way: the mean of so many) */
    for (int y = y0; y < y1; y++) {
        unsigned *out = v.pixels + (size_t)y * (size_t)v.stride;
        if (points == 1) {
            const unsigned *row = flat + (size_t)((i64)(y - oy) * 100 / zoom) * (size_t)flat_w;
            for (int x = x0; x < x1; x++) {
                unsigned p = row[(i64)(x - ox) * 100 / zoom];
                out[x] = p >> 24 == 255 ? p & 0xFFFFFF : on_checks(p, x, y);
            }
            continue;
        }
        for (int x = x0; x < x1; x++) {
            unsigned a = 0, r = 0, g = 0, b = 0, n = (unsigned)(points * points);
            for (int k = 0; k < points; k++) {
                int py = (int)(((i64)(y - oy) * points + k) * 100 / (zoom * points));
                const unsigned *row = flat + (size_t)(py < flat_h ? py : flat_h - 1) * (size_t)flat_w;
                for (int j = 0; j < points; j++) {
                    int px = (int)(((i64)(x - ox) * points + j) * 100 / (zoom * points));
                    unsigned p = row[px < flat_w ? px : flat_w - 1], pa = p >> 24;
                    a += pa, r += (p >> 16 & 255) * pa, g += (p >> 8 & 255) * pa, b += (p & 255) * pa;
                }
            }
            unsigned p = a ? (a + n / 2) / n << 24 | (r + a / 2) / a << 16 | (g + a / 2) / a << 8 | (b + a / 2) / a : 0;
            out[x] = p >> 24 == 255 ? p & 0xFFFFFF : on_checks(p, x, y);
        }
    }
    if (zoom >= 800) /* the pixels one by one */
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++)
                if ((i64)(x - ox) * 100 % zoom < 100 || (i64)(y - oy) * 100 % zoom < 100) {
                    unsigned *p = &v.pixels[(size_t)y * (size_t)v.stride + (size_t)x];
                    *p = (*p & 0xFEFEFE) / 2 + (*p >> 7 & 0x010101 ? 0x303030 : 0x505050);
                }
    if (D.s.chosen) /* the edge of what is chosen */
        for (int y = y0; y < y1; y++) {
            int py = (int)((i64)(y - oy) * 100 / zoom), ny = (int)((i64)(y + 1 - oy) * 100 / zoom), uy = y > oy ? py : -1;
            for (int x = x0; x < x1; x++) {
                int px = (int)((i64)(x - ox) * 100 / zoom), here = is_chosen(px, py);
                if (!here) continue;
                int nx = (int)((i64)(x + 1 - ox) * 100 / zoom), lx = (int)((i64)(x - 1 - ox + (x == ox)) * 100 / zoom);
                int up = (int)((i64)(y - 1 - oy + (uy < 0)) * 100 / zoom);
                if (is_chosen(nx, py) && is_chosen(px, ny) && (x == ox ? 0 : is_chosen(lx, py)) && (uy < 0 ? 0 : is_chosen(px, up))) continue;
                v.pixels[(size_t)y * (size_t)v.stride + (size_t)x] = (x + y) & 4 ? 0x000000 : 0xFFFFFF;
            }
        }
    if (D.lift) {
        canvas clip = v;
        int ax = win_x(D.lx) - TOOLS_W, ay = win_y(D.ly) - BAR, bx = win_x(D.lx + D.lshow_w) - TOOLS_W, by = win_y(D.ly + D.lshow_h) - BAR;
        for (int x = ax; x < bx; x += 8) fill_rect(&clip, x, ay, 4, 1, 0x1F6FD0), fill_rect(&clip, x + 4, ay, 4, 1, 0xFFFFFF), fill_rect(&clip, x, by - 1, 4, 1, 0x1F6FD0), fill_rect(&clip, x + 4, by - 1, 4, 1, 0xFFFFFF);
        for (int y = ay; y < by; y += 8) fill_rect(&clip, ax, y, 1, 4, 0x1F6FD0), fill_rect(&clip, ax, y + 4, 1, 4, 0xFFFFFF), fill_rect(&clip, bx - 1, y, 1, 4, 0x1F6FD0), fill_rect(&clip, bx - 1, y + 4, 1, 4, 0xFFFFFF);
        for (int k = 0; k < 4; k++) {
            int x = k & 1 ? bx : ax, y = k & 2 ? by : ay;
            ui_box(&clip, x - 4, y - 4, 9, 9, 1, 0x1F6FD0, 0x1F6FD0), ui_box(&clip, x - 3, y - 3, 7, 7, 0, 0xFFFFFF, 0xFFFFFF);
        }
    }
}

/* ---------------------------------------------------------------- writing in the picture */

static int writing, write_x, write_y, write_caret, write_on; /* write_on: it is in the picture (as the last step) */
static char written[400];

static int face(void) { return text_face | (text_bold ? PDFOUT_BOLD : 0) | (text_italic ? PDFOUT_ITALIC : 0); }
static int line_h(void) { return text_size * 5 / 4; }
/* The text as a stencil (malloc'd), and where the caret is in it. */
static unsigned char *stencil(int *w, int *h, int *cx, int *cy) {
    int lines = 1, longest = 0, run = 0;
    for (const char *p = written; *p; p++) { if (*p == '\n') lines++, run = 0; else if (++run > longest) longest = run; }
    *w = longest * text_size * 5 / 4 + text_size, *h = lines * line_h() + text_size / 2;
    if (*w > 6000) *w = 6000;
    canvas c = canvas_new(*w, *h);
    unsigned char *out = malloc((size_t)*w * (size_t)*h);
    if (!c.pixels || !out) { free(c.pixels), free(out); return NULL; }
    fill_rect(&c, 0, 0, *w, *h, 0);
    const char *p = written;
    *cx = *cy = 0;
    for (int i = 0; i < lines; i++) {
        const char *end = strchr(p, '\n');
        int n = end ? (int)(end - p) : (int)strlen(p), at = (int)(p - written);
        ui_letters(&c, text_size / 4, i * line_h() + text_size, p, n, face(), text_size * 64, 0xFFFFFF);
        if (write_caret >= at && write_caret <= at + n) *cx = text_size / 4 + (int)pdfout_text_width(p, write_caret - at, face(), text_size), *cy = i * line_h();
        p += n + 1;
    }
    for (int y = 0; y < *h; y++)
        for (int x = 0; x < *w; x++) out[(size_t)y * (size_t)*w + (size_t)x] = (unsigned char)(c.pixels[(size_t)y * (size_t)c.stride + (size_t)x] >> 8);
    free(c.pixels);
    return out;
}
static unsigned with_strength(unsigned c) { return (unsigned)(strong * 255 / 100) << 24 | (c & 0xFFFFFF); }
static void write_again(void) {
    int w, h, cx, cy;
    if (write_on) drawing_undo(&D), write_on = 0;
    if (!writing || !written[0]) return;
    unsigned char *s = stencil(&w, &h, &cx, &cy);
    if (s) drawing_stencil(&D, s, w, h, write_x - text_size / 4, write_y - text_size * 2 / 3, with_strength(front)), write_on = 1;
    free(s);
}
static void write_end(int keep) {
    if (!writing) return;
    if (!keep) written[0] = 0, write_again();
    writing = write_on = 0, status[0] = 0;
}
static void draw_caret(void) {
    int w, h, cx, cy;
    if (!writing) return;
    unsigned char *s = stencil(&w, &h, &cx, &cy);
    if (!s) return;
    free(s);
    int x = win_x(write_x - text_size / 4 + cx), y = win_y(write_y - text_size * 2 / 3 + cy + text_size / 6);
    if (x >= TOOLS_W && x < TOOLS_W + view_w() && y >= BAR && y < BAR + view_h()) fill_rect(cv, x, y, 2, text_size * zoom / 100, 0x1F6FD0);
}

/* ---------------------------------------------------------------- what is around it */

enum { B_UNDO, B_REDO, B_OPEN, B_SAVE, B_PICTURE, B_PART, B_LAYER, B_LOOKS, BUTTONS };
static const char *const BUTTON_NAMES[BUTTONS] = {"Undo", "Redo", "Open", "Save", "Picture", "Part", "Layer", "Looks"};
static int button_x(int i) { return 10 + i * 66 + (i > B_REDO ? 10 : 0) + (i > B_SAVE ? 10 : 0); }

/* The second row: what the tool can be told. Each is a slider or a tick. */
typedef struct { const char *name; int *value, from, to; } Option;
static int options(Option out[6]) {
    int n = 0, paints = tool >= BRUSH && tool <= TEXT && tool != PICK;
    if (tool == BRUSH || tool == PENCIL || tool == ERASER || tool >= LINE) {
        if (tool == TEXT) out[n++] = (Option){"Size", &text_size, 8, 200};
        else if (tool != PENCIL && !(filled && tool >= BOX)) out[n++] = (Option){"Size", &size, 1, 100};
    }
    if (tool == BRUSH || tool == ERASER) out[n++] = (Option){"Soft", &soft, 0, 100};
    if (paints) out[n++] = (Option){"Strength", &strong, 1, 100};
    if (tool == FILL || tool == ALIKE) out[n++] = (Option){"Near", &near, 0, 200}, out[n++] = (Option){"Look at all layers", &all_layers, 0, 1};
    if (tool >= BOX && tool <= ELLIPSE) out[n++] = (Option){"Filled", &filled, 0, 1};
    if (tool == FADE) out[n++] = (Option){"Round", &round_fade, 0, 1};
    if (tool == TEXT) out[n++] = (Option){"Bold", &text_bold, 0, 1}, out[n++] = (Option){"Italic", &text_italic, 0, 1};
    return n;
}
static int option_w(const Option *o) { return o->to == 1 ? 40 + ui_text_width(o->name, UI_SIZE, 0) : ui_text_width(o->name, UI_SIZE, 0) + 168; }
#define SLIDE 110

static void glyph(int t, int x, int y, unsigned ink) { /* a small picture of the tool, 16 x 16 */
    canvas *c = cv;
    switch (t) {
    case MOVE: draw_line(c, x + 8, y + 1, x + 8, y + 14, 1, ink), draw_line(c, x + 1, y + 8, x + 14, y + 8, 1, ink); for (int k = -2; k <= 2; k++) { int a = k < 0 ? -k : k; draw_line(c, x + 8 + k, y + 1 + a, x + 8 + k, y + 1 + a, 1, ink), draw_line(c, x + 8 + k, y + 14 - a, x + 8 + k, y + 14 - a, 1, ink), draw_line(c, x + 1 + a, y + 8 + k, x + 1 + a, y + 8 + k, 1, ink), draw_line(c, x + 14 - a, y + 8 + k, x + 14 - a, y + 8 + k, 1, ink); } break;
    case SELECT: for (int i = 1; i < 15; i += 4) fill_rect(c, x + i, y + 2, 2, 1, ink), fill_rect(c, x + i, y + 13, 2, 1, ink), fill_rect(c, x + 1, y + i + 1, 1, 2, ink), fill_rect(c, x + 14, y + i + 1, 1, 2, ink); break;
    case OVAL: ui_frame(c, x + 1, y + 2, 14, 12, 6, ink); fill_rect(c, x + 6, y + 2, 2, 1, UI_PANEL), fill_rect(c, x + 8, y + 13, 2, 1, UI_PANEL), fill_rect(c, x + 1, y + 7, 1, 2, UI_PANEL), fill_rect(c, x + 14, y + 7, 1, 2, UI_PANEL); break;
    case LASSO: ui_frame(c, x + 1, y + 1, 14, 9, 4, ink), draw_line(c, x + 5, y + 9, x + 3, y + 14, 1, ink); break;
    case ALIKE: draw_line(c, x + 2, y + 14, x + 9, y + 7, 2, ink), fill_rect(c, x + 11, y + 1, 1, 5, ink), fill_rect(c, x + 9, y + 3, 5, 1, ink), fill_rect(c, x + 5, y + 2, 2, 2, ink), fill_rect(c, x + 13, y + 9, 2, 2, ink); break;
    case BRUSH: draw_line(c, x + 14, y + 1, x + 7, y + 8, 2, ink), ui_box(c, x + 2, y + 8, 6, 6, 3, ink, ink); break;
    case PENCIL: draw_line(c, x + 13, y + 2, x + 3, y + 12, 2, ink), fill_rect(c, x + 1, y + 14, 2, 1, ink); break;
    case ERASER: ui_frame(c, x + 1, y + 5, 14, 7, 2, ink), ui_box(c, x + 1, y + 5, 7, 7, 2, ink, ink); break;
    case FILL: ui_box(c, x + 2, y + 5, 9, 9, 2, ink, ink), draw_line(c, x + 4, y + 5, x + 8, y + 1, 1, ink), ui_box(c, x + 12, y + 8, 3, 5, 1, ink, ink); break;
    case FADE: for (int i = 0; i < 14; i += 2) for (int k = (i / 2) & 1; k < 12; k += 1 + (13 - i) / 3) fill_rect(c, x + 1 + i, y + 2 + k, 2, 1, ink); break; /* (denser to the right) */
    case PICK: draw_line(c, x + 2, y + 13, x + 9, y + 6, 2, ink), ui_box(c, x + 9, y + 1, 5, 5, 2, ink, ink); break;
    case LINE: draw_line(c, x + 2, y + 13, x + 13, y + 2, 2, ink); break;
    case ARROW: draw_line(c, x + 2, y + 13, x + 12, y + 3, 1, ink), fill_rect(c, x + 7, y + 2, 7, 2, ink), fill_rect(c, x + 12, y + 2, 2, 7, ink); break;
    case BOX: draw_rect(c, x + 1, y + 3, 14, 10, ink); break;
    case ROUND: ui_frame(c, x + 1, y + 3, 14, 10, 4, ink); break;
    case ELLIPSE: ui_frame(c, x + 1, y + 2, 14, 12, 6, ink); break;
    case TEXT: ui_text(c, x + 3, y - 1, "T", 16, 1, ink); break;
    }
}
#define TOOL_H 23
static int layer_y(int i) { return BAR + 30 + (D.s.count - 1 - i - layers_top) * LAYER_H; } /* (the topmost first) */
static int layers_room(void) { return (win->height - BAR - 30 - 128 - FOOT) / LAYER_H; }
static int in(int x, int y, int w, int h) { return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h; }

static void draw(void) {
    char text[120];
    int W = win->width, H = win->height;
    cv = &win->pixels;
    keep_in();
    draw_view();
    draw_caret();
    ui_toolbar(cv, 0, 0, W, BAR);
    for (int i = 0; i < BUTTONS; i++) {
        int off = (i == B_UNDO && !D.undo_count) || (i == B_REDO && !D.redo_count);
        ui_button(cv, button_x(i), 8, 62, 26, BUTTON_NAMES[i], (off ? UI_OFF : 0) | (hot == i ? UI_LIT : 0));
    }
    Option o[6];
    int n = options(o), x = 10;
    for (int i = 0; i < n; i++) {
        if (o[i].to == 1) ui_tick(cv, x, 45, o[i].name, *o[i].value, 0, 0);
        else {
            int w = ui_text_width(o[i].name, UI_SIZE, 0);
            ui_text(cv, x, 46, o[i].name, UI_SIZE, 0, UI_INK);
            ui_slider(cv, x + w + 8, 44, SLIDE, *o[i].value - o[i].from, o[i].to - o[i].from, 0);
            snprintf(text, sizeof(text), "%d", *o[i].value);
            ui_text(cv, x + w + SLIDE + 16, 46, text, UI_SIZE, 0, UI_FAINT);
        }
        x += option_w(&o[i]);
    }
    ui_text_fit(cv, x + 6, 46, W - x - 16, status[0] ? status : TOOL_HELP[tool], UI_SIZE, 0, status[0] ? UI_INK : UI_FAINT);

    /* the tools, and the two colours */
    ui_box(cv, 0, BAR, TOOLS_W, H - BAR, 0, UI_PANEL, UI_PANEL), ui_box(cv, TOOLS_W - 1, BAR, 1, H - BAR, 0, UI_RULE, UI_RULE);
    for (int i = 0; i < TOOLS; i++) {
        int y = BAR + 4 + i * TOOL_H;
        if (i == tool || in(0, y, TOOLS_W, TOOL_H)) ui_pick(cv, 4, y, TOOLS_W - 9, TOOL_H - 1, i == tool);
        glyph(i, 9, y + 3, UI_INK);
        ui_text(cv, 31, y + 3, TOOL_NAMES[i], UI_SIZE, 0, UI_INK);
    }
    int cy = BAR + 8 + TOOLS * TOOL_H;
    ui_box(cv, 34, cy + 18, 34, 28, 3, back, back), ui_edge(cv, 34, cy + 18, 34, 28, 3, 0x6B7B90);
    ui_box(cv, 14, cy + 4, 34, 28, 3, front, front), ui_edge(cv, 14, cy + 4, 34, 28, 3, 0x1B2A3D);

    /* the layers */
    int lx = W - SIDE_W;
    ui_box(cv, lx, BAR, SIDE_W, H - BAR, 0, UI_PANEL, UI_PANEL), ui_box(cv, lx, BAR, 1, H - BAR, 0, UI_RULE, UI_RULE);
    ui_text(cv, lx + 12, BAR + 7, "Layers", UI_SIZE, 1, UI_BLUE);
    int room = layers_room();
    if (layers_top > D.s.count - room) layers_top = D.s.count - room;
    if (layers_top < 0) layers_top = 0;
    for (int i = 0; i < D.s.count; i++) {
        const DrawLayer *l = &D.s.layers[i];
        int y = layer_y(i), k = D.s.count - 1 - i - layers_top;
        if (k < 0 || k >= room) continue;
        if (i == D.s.now || in(lx + 4, y, SIDE_W - 8, LAYER_H - 2)) ui_pick(cv, lx + 4, y, SIDE_W - 8, LAYER_H - 2, i == D.s.now);
        int big = D.s.w * 30 > D.s.h * 44 ? D.s.w * 30 / 44 : D.s.h, tw = D.s.w * 30 / (big ? big : 1), th = D.s.h * 30 / (big ? big : 1); /* small, in 44 x 30 */
        if (tw < 1) tw = 1;
        if (th < 1) th = 1;
        for (int py = 0; py < th; py++)
            for (int px = 0; px < tw && px < 44; px++) cv->pixels[(size_t)(y + 5 + py) * (size_t)cv->stride + (size_t)(lx + 32 + px)] = on_checks(drawing_get(l, &D.s, px * D.s.w / tw, py * D.s.h / th), px, py);
        ui_edge(cv, lx + 31, y + 4, (tw < 44 ? tw : 44) + 2, th + 2, 0, 0x8D9DB2);
        ui_tick(cv, lx + 9, y + 11, "", !l->hidden, 0, 0);
        ui_text_fit(cv, lx + 82, y + 4, SIDE_W - 92, l->name, UI_SIZE, i == D.s.now, UI_INK);
        snprintf(text, sizeof(text), l->mode ? "%d %%, %s" : "%d %%", (l->strength * 100 + 127) / 255, DRAW_MODE_NAMES[l->mode]);
        if (l->strength < 255 || l->mode) ui_text_fit(cv, lx + 82, y + 21, SIDE_W - 92, text, 12, 0, UI_FAINT);
    }
    int py = H - FOOT - 122;
    const DrawLayer *l = &D.s.layers[D.s.now];
    ui_box(cv, lx + 8, py - 4, SIDE_W - 16, 1, 0, UI_RULE, UI_RULE);
    ui_text(cv, lx + 12, py + 4, "Strength", UI_SIZE, 0, UI_INK), ui_slider(cv, lx + 74, py + 2, 108, l->strength, 255, 0);
    ui_text(cv, lx + 12, py + 33, "Mixing", UI_SIZE, 0, UI_INK), ui_button(cv, lx + 74, py + 27, 108, 26, DRAW_MODE_NAMES[l->mode], in(lx + 74, py + 27, 108, 26) ? UI_LIT : 0);
    static const char *const ACTS[] = {"New", "Copy", "Join", "Up", "Down", "Delete"};
    for (int i = 0; i < 6; i++) {
        int bx = lx + 10 + i % 3 * 60, by = py + 62 + i / 3 * 30, off = (i == 5 && D.s.count < 2) || ((i == 2 || i == 4) && !D.s.now) || (i == 3 && D.s.now == D.s.count - 1);
        ui_button(cv, bx, by, 56, 26, ACTS[i], (off ? UI_OFF : 0) | (in(bx, by, 56, 26) ? UI_LIT : 0));
    }

    /* below: colours, where the pointer is, how close */
    ui_box(cv, TOOLS_W, H - FOOT, W - TOOLS_W, FOOT, 0, UI_PANEL, UI_PANEL), ui_box(cv, TOOLS_W, H - FOOT, W - TOOLS_W, 1, 0, UI_RULE, UI_RULE);
    for (int i = 0; i < COLORS; i++) ui_box(cv, TOOLS_W + 8 + i * 20, H - FOOT + 5, 16, 16, 3, PALETTE[i], PALETTE[i]), ui_edge(cv, TOOLS_W + 8 + i * 20, H - FOOT + 5, 16, 16, 3, PALETTE[i] == front ? 0x1D5FA8 : 0x8D9DB2);
    int at = TOOLS_W + 8 + COLORS * 20 + 8;
    float fx = pic_x(mouse_x), fy = pic_y(mouse_y);
    if (in(TOOLS_W, BAR, view_w(), view_h()) && fx >= 0 && fy >= 0 && fx < D.s.w && fy < D.s.h) snprintf(text, sizeof(text), "%d x %d     at %d, %d", D.s.w, D.s.h, (int)fx, (int)fy);
    else snprintf(text, sizeof(text), "%d x %d", D.s.w, D.s.h);
    ui_text_fit(cv, at, H - FOOT + 6, W - at - 150, text, UI_SIZE, 0, UI_FAINT);
    snprintf(text, sizeof(text), "%d %%", zoom);
    ui_text(cv, W - 90 - ui_text_width(text, UI_SIZE, 0) / 2, H - FOOT + 6, text, UI_SIZE, 0, UI_INK);
    ui_button(cv, W - 140, H - FOOT + 3, 24, 20, "-", 0), ui_button(cv, W - 64, H - FOOT + 3, 24, 20, "+", 0);
    ui_scrollbar(cv, W - SIDE_W - SCROLL, BAR, SCROLL, view_h(), sy, view_h(), shown_h());
    /* (across: drawn here, the shared one goes down only) */
    int by = H - FOOT - SCROLL, all = shown_w(), vw = view_w();
    ui_box(cv, TOOLS_W, by, vw + SCROLL, SCROLL, 0, UI_PANEL, UI_PANEL);
    if (all > vw) { int len = vw * vw / all; if (len < 24) len = 24; ui_surface(cv, TOOLS_W + (int)((i64)(vw - len) * sx / (all - vw)), by + 2, len, SCROLL - 4, 4, 0xC9D4E1, 0xB3C1D2); }
    gui_update(win, 0, 0, W, H);
}
static void resized(void) { draw(); }

/* ---------------------------------------------------------------- small questions, over the picture */

typedef struct { const char *name; int value, from, to; } Number;

/* Up to three numbers (with sliders if `live`, which is then called with each
   change) and a tick. 1: yes. */
static int ask_numbers(const char *title, Number *n, int count, const char *tick, int *ticked, void (*live)(const Number *, int)) {
    int w = 360, h = 96 + count * 36 + (tick ? 30 : 0), on = 0, held = -1, buttons = 0, done = 0;
    oneline line[3];
    char text[40];
    for (int i = 0; i < count; i++) snprintf(text, sizeof(text), "%d", n[i].value), oneline_set(&line[i], text);
    while (!done) {
        draw();
        int x = TOOLS_W + (view_w() - w) / 2, y = live ? win->height - FOOT - h - 24 : BAR + (view_h() - h) / 2; /* (live: the picture is to be seen) */
        ui_card(cv, x, y, w, h);
        ui_text(cv, x + 18, y + 12, title, 16, 1, UI_BLUE);
        for (int i = 0; i < count; i++) {
            int ry = y + 44 + i * 36;
            ui_text(cv, x + 18, ry + 6, n[i].name, UI_SIZE, 0, UI_INK);
            if (live) ui_slider(cv, x + 100, ry + 4, 160, n[i].value - n[i].from, n[i].to - n[i].from, 0);
            ui_field(cv, x + (live ? 274 : 130), ry, 68, 27, line[i].text, on == i ? line[i].caret : -1, NULL);
        }
        if (tick) ui_tick(cv, x + 18, y + 44 + count * 36 + 4, tick, *ticked, 0, 0);
        ui_button(cv, x + w - 172, y + h - 40, 74, 28, "Yes", UI_ON), ui_button(cv, x + w - 90, y + h - 40, 74, 28, "Cancel", 0);
        gui_update(win, 0, 0, win->width, win->height);
        gui_message m;
        int got = gui_next(&m, -1), changed = 0;
        if (got < 0) return 0;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) { gui_put_back(&m); return 0; }
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE) return 0;
            if (m.a == '\r' || m.a == '\n') done = 1;
            else if (m.a == '\t') on = (on + 1) % (count ? count : 1);
            else if (count && oneline_key(&line[on], m.a, m.d)) n[on].value = atoi(line[on].text), changed = 1;
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons & MOUSE_LEFT, mx = m.a - x, my = m.b - y;
            buttons = m.c;
            if (!(m.c & MOUSE_LEFT)) held = -1;
            if (pressed) {
                if (my >= h - 40 && my < h - 12 && mx >= w - 172) { if (mx >= w - 90) return 0; done = 1; }
                if (tick && my >= 44 + count * 36 && my < 44 + count * 36 + 26) *ticked = !*ticked;
                int i = (my - 44) / 36;
                if (my >= 44 && i < count) { on = i; if (live && mx < 266) held = i; }
            }
            if (held >= 0) {
                int v = n[held].from + (mx - 106) * (n[held].to - n[held].from) / 148;
                n[held].value = v < n[held].from ? n[held].from : v > n[held].to ? n[held].to : v;
                snprintf(text, sizeof(text), "%d", n[held].value), oneline_set(&line[held], text);
                changed = 1;
                if (gui_waiting()) continue; /* (only the last one counts) */
            }
        }
        if (changed && live) live(n, count);
    }
    for (int i = 0; i < count; i++) if (n[i].value < n[i].from || n[i].value > n[i].to) { snprintf(status, sizeof(status), "%s: from %d to %d", n[i].name, n[i].from, n[i].to); return 0; }
    return 1;
}
static int choose_from(int x, int y, const char *const *names, int count, int now) {
    gui_menu_item items[24];
    for (int i = 0; i < count; i++) items[i] = (gui_menu_item){.label = names[i], .keys = i == now ? "\xE2\x9C\x93" : NULL};
    return gui_menu(win, x, y, items, count);
}

/* ---------------------------------------------------------------- files */

static int ends(const char *name, const char *with) { size_t n = strlen(name), k = strlen(with); return n > k && !strncasecmp(name + n - k, with, k); }
static void name_window(void) {
    char title[40];
    snprintf(title, sizeof(title), "Paint - %.28s", file[0] ? path_name(file) : "new picture");
    gui_set_title(win, title);
}
static void begin_with(Drawing *d) { /* takes it */
    write_end(1);
    drawing_free(&D);
    D = *d;
    saved_changes = D.changes, layers_top = 0, flat_w = 0;
    zoom_all();
}
static void open_picture(const char *path) {
    size_t len;
    char error[100] = "it cannot be read";
    unsigned char *data = (unsigned char *)read_all(path, &len);
    Drawing d;
    image img;
    int ok = 0;
    if (data && ends(path, ".ora")) ok = drawing_from_ora(&d, data, len, error) == 0;
    else if (data && image_decode(data, len, &img, error) == 0) {
        ok = drawing_from(&d, &img) == 0;
        if (!ok) strcpy(error, "it is too large");
        image_free(&img);
    }
    free(data);
    if (!ok) { snprintf(status, sizeof(status), "%.100s: %s", path_name(path), error); return; }
    begin_with(&d);
    snprintf(file, sizeof(file), "%s", path);
    status[0] = 0;
    gui_recent_add(path);
    name_window();
}
static int save(int other_name) { /* 1: it is saved */
    write_end(1);
    drawing_put_down(&D);
    if (!file[0] || other_name || !(ends(file, ".png") || ends(file, ".ora") || ends(file, ".jpg") || ends(file, ".jpeg"))) {
        char to[sizeof(file)];
        const char *tail = D.s.count > 1 ? ".ora" : ".png";
        snprintf(to, sizeof(to) - 5, "%s", file);
        char *dot = strrchr(to, '.');
        if (dot && !strchr(dot, '/')) strcpy(dot, tail);
        for (int i = 1; !file[0] && i < 1000; i++) { /* one that no file has yet */
            char name[40];
            if (i == 1) snprintf(name, sizeof(name), "Pictures/drawing%s", tail);
            else snprintf(name, sizeof(name), "Pictures/drawing %d%s", i, tail);
            snprintf(to, sizeof(to), "%s", home_path(name));
            if (file_stat(to, NULL, NULL) != 0) break;
        }
        if (!gui_choose_file(win, resized, 1, D.s.count > 1 ? " .ora .png .jpg .jpeg" : " .png .ora .jpg .jpeg", to, sizeof(to))) return 0;
        strcpy(file, to);
    }
    unsigned char *data = NULL;
    size_t len = 0;
    int whole = ends(file, ".ora");
    if (whole) data = drawing_ora(&D, &len);
    else {
        image f;
        if (drawing_flat(&D, &f) == 0) {
            int clear = 0;
            size_t n = (size_t)f.width * (size_t)f.height;
            for (size_t i = 0; i < n && !clear; i++) clear = f.pixels[i] >> 24 != 255;
            if (ends(file, ".png")) data = png_encode(f.pixels, f.width, f.height, f.width, clear, &len);
            else { /* (a JPEG has nothing transparent: on white) */
                for (size_t i = 0; i < n; i++) { unsigned v = f.pixels[i], a = v >> 24, o = 0; for (int s = 0; s < 24; s += 8) o |= ((v >> s & 255) * a + 255 * (255 - a) + 127) / 255 << s; f.pixels[i] = o; }
                data = jpeg_encode(f.pixels, f.width, f.height, f.width, 92, NULL, 0, &len);
            }
            image_free(&f);
        }
    }
    int bad = !data || file_put(file, data, len) != 0;
    if (bad) snprintf(status, sizeof(status), "Not saved: %s", data ? last_error() : "not enough memory");
    else snprintf(status, sizeof(status), !whole && D.s.count > 1 ? "Saved as one picture; an .ora file would keep the layers" : "Saved");
    free(data);
    if (bad) return 0;
    saved_changes = D.changes;
    name_window(), gui_recent_add(file);
    return 1;
}
static int may_close(void) { /* also before another picture takes its place */
    if (D.changes == saved_changes) return 1;
    const gui_menu_item items[] = {{.label = "This picture is not saved", .off = 1}, {0}, {.label = "Save it"}, {.label = "Go on without saving"}, {.label = "Cancel"}};
    draw();
    int k = gui_menu(win, win->width / 2 - 100, win->height / 2 - 60, items, 5);
    return k == 3 || (k == 2 && save(0));
}

/* ---------------------------------------------------------------- the menus */

static int look_now, look_on;
static void look_live(const Number *n, int count) {
    (void)count;
    if (look_on) drawing_undo(&D);
    look_on = drawing_look(&D, look_now, n[0].value) == 0;
}
static void looks_menu(int x) {
    static const char *const NAMES[] = {"Negative", "Grey", "Lighter or darker...", "Contrast...", "Strength of the colours...", "Turn the colours...", "Blur...", "Sharpen..."};
    int k = choose_from(x, BAR - 38, NAMES, DRAW_LOOKS, -1);
    if (k < 0) return;
    if (D.s.layers[D.s.now].hidden) { strcpy(status, "This layer is hidden"); return; }
    if (k == DRAW_INVERT || k == DRAW_GREY) { drawing_look(&D, k, 0); return; }
    drawing_put_down(&D);
    Number n = {"How much", k == DRAW_BLUR ? 3 : k == DRAW_SHARPEN ? 40 : 0, k == DRAW_HUE ? -180 : k == DRAW_BLUR ? 1 : k == DRAW_SHARPEN ? 0 : -100, k == DRAW_HUE ? 180 : k == DRAW_BLUR ? 50 : 100};
    int before = D.changes;
    char title[40];
    snprintf(title, sizeof(title), "%.*s", (int)strlen(NAMES[k]) - 3, NAMES[k]);
    look_now = k, look_on = 0;
    if (n.value) look_live(&n, 1);
    int yes = ask_numbers(title, &n, 1, NULL, NULL, look_live);
    if (!yes && look_on) drawing_undo(&D);
    if (!yes && before == saved_changes) saved_changes = D.changes; /* (as it was) */
}

static void picture_menu(int x) {
    const gui_menu_item items[] = {{"New...", "Ctrl+N", 0, 0}, {"Open...", "Ctrl+O", 0, 0}, {"Save", "Ctrl+S", 0, 0}, {"Save as...", "Ctrl+Shift+S", 0, 0}, {"Print...", "Ctrl+P", 0, 0}, {0},
        {"Size of the picture...", NULL, 0, 0}, {"Size of the paper...", NULL, 0, 0}, {"Only what is chosen", NULL, 0, !D.s.chosen}, {0},
        {"Turn to the right", NULL, 0, 0}, {"Turn to the left", NULL, 0, 0}, {"Upside down", NULL, 0, 0}, {"Left and right changed", NULL, 0, 0}, {"Top and bottom changed", NULL, 0, 0}, {0},
        {"All layers into one", NULL, 0, D.s.count < 2}};
    int k = gui_menu(win, x, BAR - 38, items, 17);
    if (k < 0) return;
    status[0] = 0;
    if (k == 0) {
        Number n[] = {{"Width", D.s.w, 1, 6000}, {"Height", D.s.h, 1, 6000}};
        int clear = 0;
        if (!may_close() || !ask_numbers("A new picture", n, 2, "Transparent", &clear, NULL)) return;
        Drawing d;
        if ((i64)n[0].value * n[1].value > 16000000 || drawing_new(&d, n[0].value, n[1].value, clear ? 0 : 0xFFFFFFFF) != 0) { strcpy(status, "That is too large"); return; }
        begin_with(&d), file[0] = 0, name_window();
    }
    if (k == 1 && may_close()) {
        char from[sizeof(file)];
        strcpy(from, file[0] ? file : home_path("Pictures/"));
        if (gui_choose_file(win, resized, 0, " .ora .png .jpg .jpeg .gif .bmp .ppm .webp", from, sizeof(from))) open_picture(from);
    }
    if (k == 2 || k == 3) save(k == 3);
    if (k == 4) {
        drawing_put_down(&D);
        canvas c = canvas_new(D.s.w, D.s.h);
        if (c.pixels && freshen()) {
            for (int y = 0; y < D.s.h; y++) for (int i = 0; i < D.s.w; i++) { unsigned v = flat[(size_t)y * (size_t)flat_w + (size_t)i], a = v >> 24, o = 0; for (int s = 0; s < 24; s += 8) o |= ((v >> s & 255) * a + 255 * (255 - a) + 127) / 255 << s; c.pixels[(size_t)y * (size_t)c.stride + (size_t)i] = o; }
            print_picture(win, resized, file[0] ? path_name(file) : "Drawing", &c, NULL);
        }
        free(c.pixels);
    }
    if (k == 6 || k == 7) {
        Number n[] = {{"Width", D.s.w, 1, 6000}, {"Height", D.s.h, 1, 6000}};
        int w = D.s.w, h = D.s.h, tick = 1;
        if (!ask_numbers(k == 6 ? "Size of the picture" : "Size of the paper", n, 2, k == 6 ? "Keep its shape" : "The picture stays in the middle", &tick, NULL)) return;
        if (k == 6 && tick) { /* the one that was changed decides */
            if (n[0].value != w) n[1].value = (int)(((i64)h * n[0].value + w / 2) / w);
            else n[0].value = (int)(((i64)w * n[1].value + h / 2) / h);
            if (n[0].value < 1) n[0].value = 1;
            if (n[1].value < 1) n[1].value = 1;
        }
        if ((i64)n[0].value * n[1].value > 16000000 || (k == 6 ? drawing_scale(&D, n[0].value, n[1].value) : drawing_paper(&D, n[0].value, n[1].value, tick ? (n[0].value - w) / 2 : 0, tick ? (n[1].value - h) / 2 : 0)) != 0) strcpy(status, "That is too large");
        zoom_all();
    }
    if (k == 8) drawing_crop(&D), zoom_all();
    if (k >= 10 && k <= 14) { drawing_put_down(&D), drawing_turn(&D, k - 10 + DRAW_TURN_RIGHT); zoom_all(); }
    if (k == 16) drawing_join_all(&D);
}

static void part_copy(int all) {
    image img;
    write_end(1);
    if (drawing_copy(&D, all, &img) != 0) { strcpy(status, "There is nothing to copy"); return; }
    if (copied.pixels) image_free(&copied);
    copied = img;
    canvas c = canvas_new(img.width, img.height); /* for other programs: on white */
    for (int y = 0; c.pixels && y < img.height; y++)
        for (int x = 0; x < img.width; x++) {
            unsigned v = img.pixels[(size_t)y * (size_t)img.width + (size_t)x], a = v >> 24, o = 0;
            for (int s = 0; s < 24; s += 8) o |= ((v >> s & 255) * a + 255 * (255 - a) + 127) / 255 << s;
            c.pixels[(size_t)y * (size_t)c.stride + (size_t)x] = o;
        }
    strcpy(status, c.pixels && gui_clipboard_set_picture(&c, 0, 0, c.width, c.height) == 0 ? "Copied" : "It is too large for other programs; here it can be pasted");
    free(c.pixels);
}
static void part_paste(void) {
    canvas c;
    image img;
    write_end(1);
    if (!gui_clipboard_picture(&c)) { strcpy(status, "No picture was copied"); return; }
    img.width = c.width, img.height = c.height;
    img.pixels = malloc((size_t)c.width * (size_t)c.height * 4);
    int own = copied.pixels && copied.width == c.width && copied.height == c.height; /* is it what was copied here? Then with its transparent parts */
    for (int y = 0; img.pixels && y < c.height; y++)
        for (int x = 0; x < c.width; x++) {
            unsigned p = c.pixels[(size_t)y * (size_t)c.stride + (size_t)x] & 0xFFFFFF;
            size_t at = (size_t)y * (size_t)c.width + (size_t)x;
            img.pixels[at] = 0xFF000000 | p;
            if (own) {
                unsigned v = copied.pixels[at], a = v >> 24, o = 0;
                for (int s = 0; s < 24; s += 8) o |= ((v >> s & 255) * a + 255 * (255 - a) + 127) / 255 << s;
                own = o == p;
            }
        }
    free(c.pixels);
    if (!img.pixels) return;
    float mx = pic_x(TOOLS_W + view_w() / 2), my = pic_y(BAR + view_h() / 2);
    int x = (int)mx - img.width / 2, y = (int)my - img.height / 2;
    if (img.width >= D.s.w || x < 0) x = 0;
    if (img.height >= D.s.h || y < 0) y = 0;
    if (drawing_paste(&D, own ? &copied : &img, x, y) != 0) strcpy(status, "It could not be pasted");
    else strcpy(status, "On a layer of its own: drag it to its place"), tool = MOVE;
    image_free(&img);
}
static void part_menu(int x) {
    int some = D.s.chosen != NULL || D.lift;
    const gui_menu_item items[] = {{"Cut", "Ctrl+X", 0, 0}, {"Copy", "Ctrl+C", 0, 0}, {"Copy, of all layers", "Ctrl+Shift+C", 0, 0}, {"Paste", "Ctrl+V", 0, 0}, {"Rub it out", "Delete", 0, 0}, {0},
        {"Choose everything", "Ctrl+A", 0, 0}, {"Choose nothing", "Ctrl+D", 0, !some}, {"Choose the others", "Ctrl+I", 0, 0}, {0},
        {"Turn it to the right", NULL, 0, 0}, {"Turn it to the left", NULL, 0, 0}, {"Left and right changed", NULL, 0, 0}, {"Top and bottom changed", NULL, 0, 0}};
    int k = gui_menu(win, x, BAR - 38, items, 14);
    if (k < 0) return;
    status[0] = 0;
    if (k == 0) part_copy(0), drawing_erase(&D);
    if (k == 1 || k == 2) part_copy(k == 2);
    if (k == 3) part_paste();
    if (k == 4) drawing_erase(&D);
    if (k == 6) drawing_choose_all(&D);
    if (k == 7) drawing_choose_none(&D);
    if (k == 8) drawing_choose_others(&D);
    if (k >= 10) {
        static const int HOW[] = {DRAW_TURN_RIGHT, DRAW_TURN_LEFT, DRAW_MIRROR, DRAW_UPSIDE};
        if (D.lift || drawing_lift(&D, 0) == 0) drawing_turn(&D, HOW[k - 10]), tool = MOVE;
        else strcpy(status, "There is nothing on this layer");
    }
}
static void rename_layer(void) {
    oneline line;
    oneline_set(&line, D.s.layers[D.s.now].name);
    for (;;) {
        draw();
        int x = win->width - SIDE_W - 60, y = BAR + 60;
        ui_card(cv, x - 180, y, 340, 92);
        ui_text(cv, x - 164, y + 12, "The layer's name", UI_SIZE, 1, UI_BLUE);
        ui_field(cv, x - 164, y + 40, 308, 28, line.text, line.caret, NULL);
        gui_update(win, 0, 0, win->width, win->height);
        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) return;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) { gui_put_back(&m); return; }
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        if (m.type == MSG_KEY && m.a == KEY_ESCAPE) return;
        if (m.type == MSG_KEY && (m.a == '\n' || m.a == '\r')) break;
        if (m.type == MSG_KEY) oneline_key(&line, m.a, m.d);
        if (m.type == MSG_MOUSE && (m.c & MOUSE_LEFT) && (m.a < x - 180 || m.a > x + 160 || m.b < y || m.b > y + 92)) break;
    }
    if (!line.text[0]) return;
    drawing_step(&D);
    size_t n = strlen(line.text);
    if (n > 39) { n = 39; while (n && ((unsigned char)line.text[n] & 0xC0) == 0x80) n--; }
    line.text[n] = 0;
    strcpy(D.s.layers[D.s.now].name, line.text);
}
static void layer_do(int what) { /* 0 New, 1 Copy, 2 Join, 3 Up, 4 Down, 5 Delete */
    int bad = 0;
    write_end(1);
    status[0] = 0;
    if (what == 0) bad = drawing_layer_add(&D, NULL);
    if (what == 1) bad = drawing_layer_copy(&D);
    if (what == 2) bad = drawing_layer_join(&D);
    if (what == 3) drawing_layer_move(&D, 1);
    if (what == 4) drawing_layer_move(&D, -1);
    if (what == 5) drawing_layer_remove(&D);
    if (bad) strcpy(status, D.s.count >= DRAW_LAYERS ? "There can be 32 layers" : "That cannot be done");
    int k = D.s.count - 1 - D.s.now; /* it is to be seen */
    if (k < layers_top) layers_top = k;
    if (k >= layers_top + layers_room()) layers_top = k - layers_room() + 1;
}
static void layer_menu(int x, int y) {
    const DrawLayer *l = &D.s.layers[D.s.now];
    const gui_menu_item items[] = {{"New", "Ctrl+Shift+N", 0, 0}, {"Copy", NULL, 0, 0}, {"Join with the one below", "Ctrl+E", 0, !D.s.now}, {"Up", NULL, 0, D.s.now == D.s.count - 1}, {"Down", NULL, 0, !D.s.now}, {"Delete", NULL, 0, D.s.count < 2}, {0}, {"Name...", NULL, 0, 0}, {l->hidden ? "Show" : "Hide", NULL, 0, 0}};
    int k = gui_menu(win, x, y, items, 9);
    if (k >= 0 && k < 6) layer_do(k);
    if (k == 7) rename_layer();
    if (k == 8) drawing_step(&D), D.s.layers[D.s.now].hidden ^= 1, drawing_touch(&D, 0, 0, D.s.w, D.s.h);
}

static void press_button(int b) {
    write_end(1);
    int x = button_x(b);
    if (b == B_UNDO) drawing_undo(&D);
    if (b == B_REDO) drawing_redo(&D);
    if (b == B_SAVE) save(0);
    if (b == B_OPEN && may_close()) {
        char from[sizeof(file)];
        strcpy(from, file[0] ? file : home_path("Pictures/"));
        if (gui_choose_file(win, resized, 0, " .ora .png .jpg .jpeg .gif .bmp .ppm .webp", from, sizeof(from))) open_picture(from);
    }
    if (b == B_PICTURE) picture_menu(x);
    if (b == B_PART) part_menu(x);
    if (b == B_LAYER) layer_menu(x, BAR - 38);
    if (b == B_LOOKS) looks_menu(x);
}

/* ---------------------------------------------------------------- the mouse */

enum { DO_NOTHING, DO_PAINT, DO_SHAPE, DO_FADE, DO_CHOOSE, DO_LASSO, DO_MOVE, DO_SIZE, DO_SLIDER, DO_STRENGTH, DO_SCROLL_X, DO_SCROLL_Y, DO_PAN, DO_PICK, DO_LAYER };
static int doing, held_option, start_wx, start_wy, was_sx, was_sy, corner, grab_x, grab_y, how_choose, fixed_x, fixed_y, dragged_layer, two;
static float start_x, start_y, last_x, last_y;
static float *around;
static int around_n, around_room;

static int corner_at(int x, int y) { /* of what floats: 0 to 3, or -1 */
    if (!D.lift) return -1;
    for (int k = 0; k < 4; k++) {
        int cx = win_x(D.lx + (k & 1 ? D.lshow_w : 0)), cy = win_y(D.ly + (k & 2 ? D.lshow_h : 0));
        if (x >= cx - 7 && x <= cx + 7 && y >= cy - 7 && y <= cy + 7) return k;
    }
    return -1;
}
static DrawBrush brush_for(int second) {
    DrawBrush b = {with_strength(second ? back : front), tool == ERASER, tool == PENCIL ? 1 : size, tool == BRUSH || tool == ERASER ? soft : 0};
    return b;
}
static void around_add(float x, float y) {
    if (around_n == around_room) {
        int room = around_room ? around_room * 2 : 256;
        float *more = realloc(around, (size_t)room * 8);
        if (!more) return;
        around = more, around_room = room;
    }
    around[2 * around_n] = x, around[2 * around_n + 1] = y, around_n++;
}
static void pick_at(float x, float y, int second) {
    int px = down(x), py = down(y);
    if (px < 0 || py < 0 || px >= D.s.w || py >= D.s.h || !freshen()) return;
    unsigned v = flat[(size_t)py * (size_t)flat_w + (size_t)px];
    if (v >> 24) *(second ? &back : &front) = v & 0xFFFFFF;
}

static void press_view(int x, int y, int button, int mods, int times) {
    float px = pic_x(x), py = pic_y(y);
    int hidden = D.s.layers[D.s.now].hidden;
    start_x = last_x = px, start_y = last_y = py, start_wx = x, start_wy = y, two = button == MOUSE_RIGHT;
    how_choose = mods & MOD_SHIFT ? CHOOSE_MORE : mods & MOD_ALT ? CHOOSE_LESS : CHOOSE_NEW;
    if (tool != TEXT) write_end(1);
    status[0] = 0;
    if (button == MOUSE_MIDDLE) { doing = DO_PAN, was_sx = sx, was_sy = sy; return; }
    if (hidden && tool != PICK && !(tool >= SELECT && tool <= ALIKE)) { strcpy(status, "This layer is hidden: show it (its tick), or choose another"); return; }
    switch (tool) {
    case MOVE:
        if ((corner = corner_at(x, y)) >= 0) {
            doing = DO_SIZE;
            fixed_x = D.lx + (corner & 1 ? 0 : D.lshow_w), fixed_y = D.ly + (corner & 2 ? 0 : D.lshow_h);
            return;
        }
        if (D.lift && (px < D.lx || py < D.ly || px >= D.lx + D.lshow_w || py >= D.ly + D.lshow_h)) { drawing_put_down(&D); return; }
        if (!D.lift && drawing_lift(&D, mods & MOD_ALT) != 0) { strcpy(status, "There is nothing on this layer"); return; }
        doing = DO_MOVE, grab_x = down(px) - D.lx, grab_y = down(py) - D.ly;
        break;
    case SELECT: case OVAL: doing = DO_CHOOSE; if (how_choose == CHOOSE_NEW) drawing_choose_none(&D); break;
    case LASSO: doing = DO_LASSO, around_n = 0, around_add(px, py); break;
    case ALIKE: drawing_choose_alike(&D, how_choose, down(px), down(py), near, all_layers); break;
    case BRUSH: case PENCIL: case ERASER: {
        DrawBrush b = brush_for(two);
        if (drawing_begin(&D) == 0) doing = DO_PAINT, drawing_line(&D, &b, px, py, px, py);
        break;
    }
    case FILL: drawing_fill(&D, down(px), down(py), with_strength(two ? back : front), near, all_layers); break;
    case FADE: if (drawing_begin(&D) == 0) doing = DO_FADE; break;
    case PICK: doing = DO_PICK, pick_at(px, py, two); break;
    case TEXT:
        write_end(1);
        writing = 1, write_on = 0, write_x = down(px), write_y = down(py), write_caret = 0, written[0] = 0;
        break;
    default: if (drawing_begin(&D) == 0) doing = DO_SHAPE;
    }
    (void)times;
}

static void drag_view(int x, int y, int mods) {
    float px = pic_x(x), py = pic_y(y);
    DrawBrush b = brush_for(two);
    switch (doing) {
    case DO_PAINT: drawing_line(&D, &b, last_x, last_y, px, py); break;
    case DO_SHAPE: {
        float ex = px, ey = py, dx = px - start_x, dy = py - start_y, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
        if (mods & MOD_SHIFT) { /* a square, a circle, a straight line */
            if (tool <= ARROW) { if (ax > 2 * ay) ey = start_y; else if (ay > 2 * ax) ex = start_x; else { float m = ax > ay ? ax : ay; ex = start_x + (dx < 0 ? -m : m), ey = start_y + (dy < 0 ? -m : m); } }
            else { float m = ax > ay ? ax : ay; ex = start_x + (dx < 0 ? -m : m), ey = start_y + (dy < 0 ? -m : m); }
        }
        static const int SHAPE[] = {[LINE] = DRAW_LINE, [ARROW] = DRAW_ARROW, [BOX] = DRAW_BOX, [ROUND] = DRAW_ROUND, [ELLIPSE] = DRAW_ELLIPSE};
        if (tool >= BOX) drawing_shape(&D, &b, SHAPE[tool], filled, down(start_x), down(start_y), down(ex) + 1, down(ey) + 1); /* (whole pixels: sharp edges) */
        else drawing_shape(&D, &b, SHAPE[tool], 0, start_x, start_y, ex, ey);
        break;
    }
    case DO_FADE: drawing_gradient(&D, with_strength(two ? back : front), with_strength(two ? front : back), round_fade, start_x, start_y, px, py); break;
    case DO_LASSO: around_add(px, py); break;
    case DO_PICK: pick_at(px, py, two); break;
    case DO_MOVE:
        drawing_touch(&D, D.lx, D.ly, D.lshow_w, D.lshow_h);
        D.lx = down(px) - grab_x, D.ly = down(py) - grab_y;
        drawing_touch(&D, D.lx, D.ly, D.lshow_w, D.lshow_h);
        break;
    case DO_SIZE: {
        int w = down(px + 0.5f) - fixed_x, h = down(py + 0.5f) - fixed_y;
        if (!(corner & 1)) w = -w;
        if (!(corner & 2)) h = -h;
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (!(mods & MOD_SHIFT)) { if ((i64)w * D.lh > (i64)h * D.lw) h = (int)((i64)w * D.lh / D.lw); else w = (int)((i64)h * D.lw / D.lh); }
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        drawing_touch(&D, D.lx, D.ly, D.lshow_w, D.lshow_h);
        if (drawing_lift_size(&D, w > 6000 ? 6000 : w, h > 6000 ? 6000 : h) == 0) {
            D.lx = corner & 1 ? fixed_x : fixed_x - D.lshow_w, D.ly = corner & 2 ? fixed_y : fixed_y - D.lshow_h;
            drawing_touch(&D, D.lx, D.ly, D.lshow_w, D.lshow_h);
        }
        break;
    }
    case DO_PAN: sx = was_sx - (x - start_wx), sy = was_sy - (y - start_wy), keep_in(); break;
    }
    last_x = px, last_y = py;
}

/* What is being chosen, while it is. */
static void spot(int x, int y, int k) {
    if (x >= TOOLS_W && x < TOOLS_W + view_w() && y >= BAR && y < BAR + view_h()) cv->pixels[(size_t)y * (size_t)cv->stride + (size_t)x] = k & 4 ? 0 : 0xFFFFFF;
}
static void draw_choosing(void) {
    if (doing == DO_CHOOSE) {
        int x0 = start_wx < mouse_x ? start_wx : mouse_x, x1 = start_wx < mouse_x ? mouse_x : start_wx, y0 = start_wy < mouse_y ? start_wy : mouse_y, y1 = start_wy < mouse_y ? mouse_y : start_wy;
        if (tool == SELECT) {
            for (int x = x0; x <= x1; x++) spot(x, y0, x), spot(x, y1, x);
            for (int y = y0; y <= y1; y++) spot(x0, y, y), spot(x1, y, y);
        } else { /* the oval: where the inside ends in each row and column */
            float a = (x1 - x0) / 2.0f, b = (y1 - y0) / 2.0f, mx = x0 + a, my = y0 + b;
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
                float dx = (x - mx) / (a + 0.5f), dy = (y - my) / (b + 0.5f), e = dx * dx + dy * dy, dx2 = ((x < mx ? x - 1 : x + 1) - mx) / (a + 0.5f), dy2 = ((y < my ? y - 1 : y + 1) - my) / (b + 0.5f);
                if (e <= 1 && (dx2 * dx2 + dy * dy > 1 || dx * dx + dy2 * dy2 > 1)) spot(x, y, x + y);
            }
        }
    }
    if (doing == DO_LASSO)
        for (int i = 1; i < around_n; i++) {
            int ax = win_x(around[2 * i - 2]), ay = win_y(around[2 * i - 1]), bx = win_x(around[2 * i]), by = win_y(around[2 * i + 1]), dx = bx - ax, dy = by - ay, n = dx < 0 ? -dx : dx, m = dy < 0 ? -dy : dy;
            if (m > n) n = m;
            for (int k = 0; k <= n; k++) spot(ax + (n ? dx * k / n : 0), ay + (n ? dy * k / n : 0), k + i);
        }
}

static void slide(int x) {
    Option o[6];
    int n = options(o), at = 10;
    for (int i = 0; i < n && i <= held_option; i++) {
        if (i == held_option) {
            int left = at + ui_text_width(o[i].name, UI_SIZE, 0) + 8, v = o[i].from + ((x - left - 6) * (o[i].to - o[i].from) + (SLIDE - 12) / 2) / (SLIDE - 12);
            *o[i].value = v < o[i].from ? o[i].from : v > o[i].to ? o[i].to : v;
            if (writing) write_again();
        }
        at += option_w(&o[i]);
    }
}
static void press(int x, int y, int button, int mods, int times) {
    int W = win->width, H = win->height, lx = W - SIDE_W;
    doing = DO_NOTHING;
    if (x >= TOOLS_W && x < TOOLS_W + view_w() && y >= BAR && y < BAR + view_h()) { press_view(x, y, button, mods, times); return; }
    if (button == MOUSE_RIGHT && !(x >= lx && y >= BAR)) { /* a colour for the second */
        int i = (x - TOOLS_W - 8) / 20;
        if (y >= H - FOOT && x >= TOOLS_W + 8 && i < COLORS) back = PALETTE[i];
        return;
    }
    if (y < BAR) {
        for (int b = 0; b < BUTTONS; b++) if (y >= 8 && y < 34 && x >= button_x(b) && x < button_x(b) + 62) { press_button(b); return; }
        Option o[6];
        int n = options(o), at = 10;
        for (int i = 0; i < n; i++) {
            int w = option_w(&o[i]);
            if (y >= 38 && x >= at && x < at + w - 10) {
                if (o[i].to == 1) { *o[i].value = !*o[i].value; if (writing) write_again(); }
                else doing = DO_SLIDER, held_option = i, slide(x);
            }
            at += w;
        }
        return;
    }
    if (x < TOOLS_W) {
        int i = (y - BAR - 4) / TOOL_H, cy = BAR + 8 + TOOLS * TOOL_H;
        if (i >= 0 && i < TOOLS) { write_end(1); if (i != MOVE) drawing_put_down(&D); tool = i, status[0] = 0; }
        else if (x >= 14 && x < 48 && y >= cy + 4 && y < cy + 32) gui_choose_color(win, resized, "The first colour", &front, 0);
        else if (x >= 34 && x < 68 && y >= cy + 18 && y < cy + 46) gui_choose_color(win, resized, "The second colour", &back, 0);
        if (writing) write_again();
        return;
    }
    if (x >= lx && y < H - FOOT) {
        int py = H - FOOT - 122;
        if (y >= BAR + 30 && y < BAR + 30 + layers_room() * LAYER_H) {
            int i = D.s.count - 1 - layers_top - (y - BAR - 30) / LAYER_H;
            if (i < 0 || i >= D.s.count) return;
            write_end(1), drawing_put_down(&D);
            if (x < lx + 30 && button == MOUSE_LEFT) { drawing_step(&D), D.s.layers[i].hidden ^= 1, drawing_touch(&D, 0, 0, D.s.w, D.s.h); return; }
            D.s.now = i;
            if (button == MOUSE_RIGHT) layer_menu(x, y);
            else if (times == 2) rename_layer();
            else doing = DO_LAYER, dragged_layer = i;
            return;
        }
        if (button != MOUSE_LEFT) return;
        if (y >= py && y < py + 24 && x >= lx + 70) { drawing_put_down(&D), drawing_step(&D), doing = DO_STRENGTH; return; }
        if (y >= py + 27 && y < py + 53 && x >= lx + 74) {
            int k = choose_from(lx + 74, py + 53, DRAW_MODE_NAMES, DRAW_MODES, D.s.layers[D.s.now].mode);
            if (k >= 0) drawing_step(&D), D.s.layers[D.s.now].mode = k, drawing_touch(&D, 0, 0, D.s.w, D.s.h);
            return;
        }
        int i = (y - py - 62) / 30 * 3 + (x - lx - 10) / 60;
        if (y >= py + 62 && y < py + 122 && (y - py - 62) % 30 < 26 && x >= lx + 10 && (x - lx - 10) % 60 < 56 && (x - lx - 10) / 60 < 3) layer_do(i);
        return;
    }
    if (y >= H - FOOT) {
        int i = (x - TOOLS_W - 8) / 20;
        if (x >= TOOLS_W + 8 && i < COLORS) { front = PALETTE[i]; if (times == 2) gui_choose_color(win, resized, "The first colour", &front, 0); if (writing) write_again(); }
        if (x >= W - 140 && x < W - 116) zoom_step(-1, TOOLS_W + view_w() / 2, BAR + view_h() / 2);
        else if (x >= W - 64 && x < W - 40) zoom_step(1, TOOLS_W + view_w() / 2, BAR + view_h() / 2);
        else if (x >= W - 116 && x < W - 64) set_zoom(100, TOOLS_W + view_w() / 2, BAR + view_h() / 2);
        return;
    }
    doing = x >= TOOLS_W + view_w() ? DO_SCROLL_Y : DO_SCROLL_X;
}
static void mouse(const gui_message *m) {
    static int buttons, last_px, last_py, times;
    static u64 last;
    int pressed = m->c & ~buttons, x = m->a, y = m->b;
    buttons = m->c, mouse_x = x, mouse_y = y;
    if (pressed && doing == DO_NOTHING) {
        times = uptime_ms() - last < 400 && x - last_px < 5 && last_px - x < 5 && y - last_py < 5 && last_py - y < 5 ? times + 1 : 1;
        last = uptime_ms(), last_px = x, last_py = y;
        press(x, y, pressed & MOUSE_LEFT ? MOUSE_LEFT : pressed & MOUSE_RIGHT ? MOUSE_RIGHT : MOUSE_MIDDLE, m->d, times);
        buttons = gui_held;
    } else if (m->c) {
        if (doing == DO_SLIDER) slide(x);
        else if (doing == DO_STRENGTH) {
            int v = (x - (win->width - SIDE_W + 80)) * 255 / 96;
            D.s.layers[D.s.now].strength = v < 0 ? 0 : v > 255 ? 255 : v;
            drawing_touch(&D, 0, 0, D.s.w, D.s.h);
        } else if (doing == DO_SCROLL_Y) sy = (int)((i64)(y - BAR) * shown_h() / view_h()) - view_h() / 2, keep_in();
        else if (doing == DO_SCROLL_X) sx = (int)((i64)(x - TOOLS_W) * shown_w() / view_w()) - view_w() / 2, keep_in();
        else if (doing != DO_NOTHING && doing != DO_LAYER) drag_view(x, y, m->d);
    }
    if (!m->c && doing != DO_NOTHING) {
        if (doing == DO_PAINT || doing == DO_SHAPE || doing == DO_FADE) drawing_end(&D);
        if (doing == DO_CHOOSE && (x - start_wx > 2 || start_wx - x > 2 || y - start_wy > 2 || start_wy - y > 2)) {
            int ax = down(start_x < last_x ? start_x : last_x), bx = down(start_x < last_x ? last_x : start_x) + 1, ay = down(start_y < last_y ? start_y : last_y), by = down(start_y < last_y ? last_y : start_y) + 1;
            drawing_choose_shape(&D, how_choose, tool == OVAL ? DRAW_ELLIPSE : DRAW_BOX, ax, ay, bx, by);
        }
        if (doing == DO_LASSO && around_n > 2) drawing_choose_around(&D, how_choose, around, around_n);
        if (doing == DO_LAYER && (y - last_py > 8 || last_py - y > 8)) { /* to another place */
            int to = D.s.count - 1 - layers_top - (y - BAR - 30) / LAYER_H;
            if (y < BAR + 30) to = D.s.count - 1;
            to = to < 0 ? 0 : to >= D.s.count ? D.s.count - 1 : to;
            if (dragged_layer < D.s.count && to != dragged_layer) drawing_layer_move(&D, to - dragged_layer);
        }
        doing = DO_NOTHING;
    }
    if (!m->c) {
        hot = -1;
        for (int b = 0; b < BUTTONS; b++) if (in(button_x(b), 8, 62, 26)) hot = b;
    }
}

/* ---------------------------------------------------------------- the keys */

static int key(int k, int mods) { /* 0: it is to close */
    if (writing && !(k == CTRL('Z') || k == CTRL('S') || k == CTRL('Q'))) {
        if (k == KEY_ESCAPE) write_end(0);
        else if (k == CTRL('V')) {
            char clip[sizeof(written)];
            int n = gui_clipboard_get(clip, sizeof(clip));
            for (int i = 0; i < n; i++) if ((unsigned char)clip[i] < 32 && clip[i] != '\n') clip[i] = ' ';
            text_insert(written, sizeof(written), &write_caret, clip, n), write_again();
        } else if (k == '\n' || k == '\r') text_insert(written, sizeof(written), &write_caret, "\n", 1), write_again();
        else if (text_edit(written, sizeof(written), &write_caret, k)) write_again();
        return 1;
    }
    if (doing != DO_NOTHING) return 1;
    status[0] = 0;
    int shift = mods & MOD_SHIFT, mx = TOOLS_W + view_w() / 2, my = BAR + view_h() / 2;
    const char *t = k > 32 && k < 127 && !(mods & (MOD_CTRL | MOD_ALT)) ? strchr(TOOL_KEYS, k) : NULL;
    if (t) { if (t - TOOL_KEYS != MOVE) drawing_put_down(&D); tool = (int)(t - TOOL_KEYS); return 1; }
    if (D.lift && (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_UP || k == KEY_DOWN)) {
        int by = shift ? 10 : 1;
        drawing_touch(&D, D.lx, D.ly, D.lshow_w, D.lshow_h);
        D.lx += k == KEY_LEFT ? -by : k == KEY_RIGHT ? by : 0, D.ly += k == KEY_UP ? -by : k == KEY_DOWN ? by : 0;
        drawing_touch(&D, D.lx, D.ly, D.lshow_w, D.lshow_h);
        return 1;
    }
    switch (k) {
    case CTRL('Q'): return 0;
    case KEY_ESCAPE: case '\n': case '\r': if (D.lift) drawing_put_down(&D); else drawing_choose_none(&D); break;
    case CTRL('Z'): write_end(1); shift ? drawing_redo(&D) : drawing_undo(&D); break;
    case CTRL('Y'): drawing_redo(&D); break;
    case CTRL('S'): save(shift != 0); break;
    case CTRL('O'): press_button(B_OPEN); break;
    case CTRL('N'): if (shift) layer_do(0); else press_button(B_PICTURE); break;
    case CTRL('P'): press_button(B_PICTURE); break;
    case CTRL('C'): part_copy(shift != 0); break;
    case CTRL('X'): part_copy(0), drawing_erase(&D); break;
    case CTRL('V'): part_paste(); break;
    case CTRL('A'): drawing_choose_all(&D); break;
    case CTRL('D'): drawing_choose_none(&D); break;
    case CTRL('E'): layer_do(2); break;
    case KEY_DELETE: case '\b': drawing_erase(&D); break;
    case '+': case '=': zoom_step(1, mx, my); break;
    case '-': zoom_step(-1, mx, my); break;
    case '0': zoom_all(); break;
    case '[': size = size > 1 ? size - 1 - size / 10 : 1; break;
    case ']': size = size + 1 + size / 10 > 100 ? 100 : size + 1 + size / 10; break;
    case 'x': { unsigned c = front; front = back, back = c; break; }
    case KEY_LEFT: sx -= 40; break;
    case KEY_RIGHT: sx += 40; break;
    case KEY_UP: sy -= 40; break;
    case KEY_DOWN: sy += 40; break;
    default: if (k >= '1' && k <= '8') front = PALETTE[k - '1'];
    }
    return 1;
}

static int shape_of_pointer(void) {
    if (!in(TOOLS_W, BAR, view_w(), view_h())) return POINT_ARROW;
    if (tool == MOVE) return POINT_MOVE;
    return tool == TEXT ? POINT_TEXT : POINT_CROSS;
}

static int info(const char *path) {
    size_t len;
    char error[100] = "it cannot be read";
    unsigned char *data = (unsigned char *)read_all(path, &len);
    if (!data || drawing_from_ora(&D, data, len, error) != 0) { eprintf("paint: %s: %s\n", path, error); return 1; }
    printf("%d x %d, %d layer%s\n", D.s.w, D.s.h, D.s.count, D.s.count == 1 ? "" : "s");
    for (int i = 0; i < D.s.count; i++) {
        const DrawLayer *l = &D.s.layers[i];
        i64 empty = 0;
        for (int y = 0; y < D.s.h; y++) for (int x = 0; x < D.s.w; x++) empty += drawing_get(l, &D.s, x, y) >> 24 == 0;
        printf("  %s: %d %%, %s, %d %% empty%s\n", l->name, (l->strength * 100 + 127) / 255, DRAW_MODE_NAMES[l->mode], (int)(empty * 100 / ((i64)D.s.w * D.s.h)), l->hidden ? ", hidden" : "");
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--info")) return info(argv[2]);
    GUI_PROGRAM();
    if ((argc > 1 && !strcmp(argv[1], "--screen")) || gui_connect() < 0) return paint_on_screen();
    win = gui_window_new_resizable(1060, 640, "Paint - new picture");
    if (!win) return 1;
    gui_want_hover(win), gui_want_files(win, "Open here");
    if (drawing_new(&D, view_w() - 24, view_h() - 24, 0xFFFFFFFF) != 0) { eprintf("paint: not enough memory\n"); return 1; }
    if (argc > 1) open_picture(argv[1]);
    int buttons = 0;
    for (;;) {
        gui_pointer(win, 0, 0, win->width, win->height, shape_of_pointer());
        gui_unsaved(win, D.changes != saved_changes);
        draw();
        if (doing == DO_CHOOSE || doing == DO_LASSO) draw_choosing(), gui_update(win, TOOLS_W, BAR, view_w(), view_h());
        gui_message m;
        int got = 0;
        do { /* (all that waits, then the picture once) */
            got = gui_next(&m, -1);
            if (got < 0) return 0;
            if (got == 0) continue;
            if (m.type == MSG_CLOSE) {
                write_end(1);
                if (may_close()) { gui_window_close(win); return 0; }
                gui_stay(win);
            } else if (m.type == MSG_RESIZED) gui_resized(win, &m);
            else if (m.type == MSG_KEY) {
                if (!key(m.a, m.d) && may_close()) { gui_window_close(win); return 0; }
            } else if (m.type == MSG_MOUSE) buttons = m.c, mouse(&m);
            else if (m.type == MSG_WHEEL) {
                if (m.a >= win->width - SIDE_W) layers_top += m.c;
                else if (m.d & MOD_CTRL) zoom_step(m.c > 0 ? -1 : 1, m.a, m.b);
                else if (m.d & MOD_SHIFT) sx += m.c * 40;
                else sy += m.c * 40;
            } else if (m.type == MSG_DROP) {
                char path[sizeof(file)];
                if (gui_dropped_file(path, sizeof(path)) == 0 && may_close()) open_picture(path);
            }
        } while (gui_waiting());
        (void)buttons;
    }
}
