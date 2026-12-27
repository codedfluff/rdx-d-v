/* paint - draw with the mouse. RDX's first graphical program.
   Usage: paint [picture]     (or paint --screen)

   On the desktop it opens a window; otherwise (or as `paint --screen`) it
   takes over the whole screen (the text console comes back when it
   exits). The left button draws with the chosen tool: pencil, line, box,
   ellipse, fill or eraser; the right button always rubs out.

   Arrow draws an arrow, Text writes where you click. Choose marks a part:
   Ctrl+C copies it, Ctrl+X cuts it out, dragging it moves it, Delete rubs
   it out; Ctrl+V puts in what was copied, to be dragged to its place.
   (Ctrl+C with nothing chosen copies the whole drawing.)

   Keys: p l a b o f t m e choose the tool, 1-8 a colour, + and - the brush size,
   Ctrl+Z and Ctrl+Y undo and redo, c clears the picture, Ctrl+O opens one,
   s saves it as a PNG (it asks where, the first time; as paint.ppm without
   the desktop), q or Esc quits.

   How it draws: the drawing is a picture in memory of its own (`paper`).
   What changed of it is copied under the toolbar into `view` (the window's
   pixels, or a picture of the whole screen), and from there shown. */
#include "gui.h"
#include "image.h"
#include "png.h"
#include "print.h"
#include "ui.h"

#define TOOLBAR 78
#define PAPER 0xFFFFFF
#define COLORS 18
#define UNDOS 10

static const unsigned palette[COLORS] = {0x111111, 0xE5484D, 0x30A46C, 0x0090FF, 0xF5D90A, 0x8E4EC6, 0xF76B15, 0x6C7380, 0xFFFFFF,
                                         0x7A2E1D, 0xF7A8B8, 0x9BE3B5, 0x9AD4FF, 0xFFF3A3, 0xD6B8F0, 0xFFC799, 0x1F3A6E, 0xC8CED6};

enum { PENCIL, LINE, ARROW_TOOL, BOX, ELLIPSE, FILL, TEXT, CHOOSE, ERASER, TOOLS };
enum { UNDO = TOOLS, REDO, CLEAR, OPEN, SAVE, SAVE_AS, BUTTONS };
static const char *LABELS[BUTTONS] = {"Pencil", "Line", "Arrow", "Box", "Ellipse", "Fill", "Text", "Choose", "Eraser", "Undo", "Redo", "Clear", "Open", "Save", "Save as"};
enum { ON_NOTHING = -1, ON_SLIDER = 100, ON_COLOR = 200 };

static gui_window *win; /* none on the whole screen */
static display_info screen;
static canvas view, paper;
static canvas undos[UNDOS], redos[UNDOS]; /* oldest first */
static int undo_count, redo_count;
static int unsaved; /* drawn on since it was saved or opened */
static unsigned colour = 0x111111;
static int brush = 4, strokes, tool = PENCIL, hot = ON_NOTHING;
static int toolbar_old = 1;
static int doing = ON_NOTHING; /* what the button held down is doing: a tool, or ON_SLIDER */
static int start_x, start_y;   /* where on the paper it went down */
static char file[256], status[200];

/* The part that is chosen: only marked (no pixels), or lifted off the paper,
   where it can be dragged about until it is put down. */
static int part_on, part_x, part_y, part_w, part_h, part_grab_x, part_grab_y, part_moving;
static canvas part;
/* The text being written. */
static int writing, write_x, write_y, write_caret;
static char written[200];

/* Changed area of the view waiting to be shown. */
static int dirty_x0 = 1 << 30, dirty_y0 = 1 << 30, dirty_x1 = -1, dirty_y1 = -1;

static void touched(int x, int y, int w, int h) {
    if (x < dirty_x0) dirty_x0 = x;
    if (y < dirty_y0) dirty_y0 = y;
    if (x + w > dirty_x1) dirty_x1 = x + w;
    if (y + h > dirty_y1) dirty_y1 = y + h;
}

static void touched_all(void) { touched(0, TOOLBAR, view.width, view.height - TOOLBAR); }

/* ---------------------------------------------------------------- the paper */

static void copy_canvas(canvas *to, const canvas *from) {
    int w = to->width < from->width ? to->width : from->width, h = to->height < from->height ? to->height : from->height;
    for (int y = 0; y < h; y++)
        memcpy(to->pixels + (size_t)y * (size_t)to->stride, from->pixels + (size_t)y * (size_t)from->stride, (size_t)w * 4);
}

/* The paper is at least this big; what is on it stays. */
static int paper_fits(int w, int h) {
    if (paper.pixels && paper.width >= w && paper.height >= h) return 1;
    if (paper.width > w) w = paper.width;
    if (paper.height > h) h = paper.height;
    canvas bigger = canvas_new(w, h);
    if (!bigger.pixels) return 0;
    fill_rect(&bigger, 0, 0, w, h, PAPER);
    if (paper.pixels) copy_canvas(&bigger, &paper);
    free(paper.pixels);
    paper = bigger;
    return 1;
}

static void forget(canvas *list, int *count) {
    while (*count) free(list[--*count].pixels);
}

/* Put a copy of the paper on a list; the oldest goes when it is full. */
static void keep(canvas *list, int *count) {
    canvas copy = canvas_new(paper.width, paper.height);
    if (*count && (*count == UNDOS || !copy.pixels)) {
        free(list[0].pixels);
        memmove(list, list + 1, (size_t)--*count * sizeof(canvas));
        if (!copy.pixels) copy = canvas_new(paper.width, paper.height);
    }
    if (!copy.pixels) return;
    copy_canvas(&copy, &paper);
    list[(*count)++] = copy;
}

static void part_down(void);
static void write_end(void);

static void before_change(void) {
    unsaved = 1;
    keep(undos, &undo_count);
    forget(redos, &redo_count);
    status[0] = 0;
    toolbar_old = 1;
}

/* Take the newest from one list, leaving what was on the paper on the other. */
static void step(canvas *from, int *from_count, canvas *to, int *to_count) {
    write_end();
    part_down();
    if (!*from_count) return;
    unsaved = 1;
    keep(to, to_count);
    canvas c = from[--*from_count];
    fill_rect(&paper, 0, 0, paper.width, paper.height, PAPER);
    copy_canvas(&paper, &c);
    free(c.pixels);
    status[0] = 0;
    toolbar_old = 1;
    touched_all();
}

/* ---------------------------------------------------------------- the tools */

static void area_changed(int x0, int y0, int x1, int y1, int size) {
    int lx = x0 < x1 ? x0 : x1, ly = y0 < y1 ? y0 : y1, hx = x0 < x1 ? x1 : x0, hy = y0 < y1 ? y1 : y0;
    touched(lx - size - 1, TOOLBAR + ly - size - 1, hx - lx + 2 * size + 3, hy - ly + 2 * size + 3);
}

/* A line drawn with a round brush. */
static void stroke(int x0, int y0, int x1, int y1, unsigned c, int size) {
    if (size <= 2) {
        draw_line(&paper, x0, y0, x1, y1, size, c);
    } else {
        int dx = x1 - x0, dy = y1 - y0, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
        int far = ax > ay ? ax : ay, every = size / 6 > 1 ? size / 6 : 1, n = far / every + 1;
        for (int i = 0; i <= n; i++) ui_box(&paper, x0 + dx * i / n - size / 2, y0 + dy * i / n - size / 2, size, size, size / 2, c, c);
    }
    area_changed(x0, y0, x1, y1, size);
}

static void box(int x0, int y0, int x1, int y1) {
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1, w = (x0 < x1 ? x1 : x0) - x + 1, h = (y0 < y1 ? y1 : y0) - y + 1;
    int t = brush < w ? brush : w, u = brush < h ? brush : h;
    fill_rect(&paper, x, y, w, u, colour);
    fill_rect(&paper, x, y + h - u, w, u, colour);
    fill_rect(&paper, x, y, t, h, colour);
    fill_rect(&paper, x + w - t, y, t, h, colour);
}

static double root(double v) {
    double r = v > 1 ? v : 1;
    for (int i = 0; i < 40; i++) r = (r + v / r) / 2;
    return r;
}

/* A line with a head at its end. */
static void arrow(int x0, int y0, int x1, int y1) {
    double dx = x1 - x0, dy = y1 - y0, far = root(dx * dx + dy * dy), head = 10 + brush * 3;
    if (far < 2) return;
    if (head > far) head = far;
    dx /= far, dy /= far;
    double bx = x1 - dx * head, by = y1 - dy * head;
    stroke(x0, y0, (int)(bx + dx * head / 4), (int)(by + dy * head / 4), colour, brush);
    /* The head, filled: each point is looked at in how far along and across it is. */
    int r = (int)head + 2;
    for (int py = -r; py <= r; py++)
        for (int px = -r; px <= r; px++) {
            double mx = x1 + px - bx, my = y1 + py - by, along = mx * dx + my * dy, across = mx * dy - my * dx;
            if (across < 0) across = -across;
            if (along < 0 || along > head) continue;
            double in = (head - along) * 0.5 + 0.5 - across; /* (how far inside: its edge is soft) */
            if (in <= 0) continue;
            unsigned a = in >= 1 ? 255 : (unsigned)(in * 255);
            ui_box(&paper, x1 + px, y1 + py, 1, 1, 0, (255 - a) << 24 | colour, (255 - a) << 24 | colour);
        }
    area_changed(x0, y0, x1, y1, brush + r);
}

/* How far out a point is in an ellipse with these half-widths (1: on it). */
static double out_at(double dx, double dy, double a, double b) { return a <= 0 || b <= 0 ? 2 : dx * dx / (a * a) + dy * dy / (b * b); }

static void ellipse(int x0, int y0, int x1, int y1) {
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1, w = (x0 < x1 ? x1 : x0) - x + 1, h = (y0 < y1 ? y1 : y0) - y + 1;
    double a = w / 2.0, b = h / 2.0;
    for (int py = 0; py < h; py++) {
        for (int px = 0; px < w; px++) {
            int in = 0; /* of four points in the pixel, how many are on the ring */
            for (int k = 0; k < 4; k++) {
                double dx = px + (k & 1 ? 0.75 : 0.25) - a, dy = py + (k & 2 ? 0.75 : 0.25) - b;
                in += out_at(dx, dy, a, b) <= 1 && out_at(dx, dy, a - brush, b - brush) > 1;
            }
            if (in) ui_box(&paper, x + px, y + py, 1, 1, 0, (unsigned)(255 - in * 255 / 4) << 24 | colour, (unsigned)(255 - in * 255 / 4) << 24 | colour);
        }
    }
}

static int alike(unsigned a, unsigned b) {
    for (int s = 0; s < 24; s += 8) {
        int d = (int)(a >> s & 255) - (int)(b >> s & 255);
        if (d > 40 || d < -40) return 0;
    }
    return 1;
}

/* Colour in everything of about the same colour that hangs together. */
static void fill(int x, int y) {
    if (x < 0 || y < 0 || x >= paper.width || y >= paper.height) return;
    int w = paper.width, h = paper.height, top = 0;
    unsigned char *seen = calloc((size_t)w * (size_t)h, 1);
    int *todo = malloc((size_t)w * (size_t)h * sizeof(int));
    if (seen && todo) {
        unsigned was = paper.pixels[(size_t)y * (size_t)paper.stride + x];
        todo[top++] = y * w + x;
        seen[y * w + x] = 1;
        while (top) {
            int at = todo[--top], cx = at % w, cy = at / w;
            paper.pixels[(size_t)cy * (size_t)paper.stride + cx] = colour;
            const int next[4][2] = {{cx - 1, cy}, {cx + 1, cy}, {cx, cy - 1}, {cx, cy + 1}};
            for (int i = 0; i < 4; i++) {
                int nx = next[i][0], ny = next[i][1];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h || seen[ny * w + nx]) continue;
                if (!alike(paper.pixels[(size_t)ny * (size_t)paper.stride + nx], was)) continue;
                seen[ny * w + nx] = 1;
                todo[top++] = ny * w + nx;
            }
        }
    }
    free(seen);
    free(todo);
    touched_all();
}

/* ---------------------------------------------------------------- a part of it, and text */

static void part_touch(void) { touched(part_x - 2, TOOLBAR + part_y - 2, part_w + 4, part_h + 4); }

/* Put down what was lifted (nothing if it was only marked). */
static void part_down(void) {
    if (!part_on) return;
    part_touch();
    part_on = part_moving = 0;
    if (!part.pixels) return;
    if (part_x + part_w > paper.width || part_y + part_h > paper.height) paper_fits(part_x + part_w, part_y + part_h);
    image img = {part.width, part.height, part.pixels};
    image_draw(&paper, &img, part_x, part_y, part_w, part_h);
    free(part.pixels);
    part.pixels = NULL;
    touched_all();
}

/* Copy the marked part out of the paper. */
static int part_take(void) {
    if (part.pixels) return 1;
    canvas c = canvas_new(part_w, part_h);
    if (!c.pixels) return 0;
    if (c.stride != c.width) { /* (image_draw wants its rows one after the other) */
        free(c.pixels);
        return 0;
    }
    for (int y = 0; y < part_h; y++)
        for (int x = 0; x < part_w; x++) {
            int px = part_x + x, py = part_y + y;
            c.pixels[(size_t)y * (size_t)c.stride + x] = 0xFF000000 | (px < 0 || py < 0 || px >= paper.width || py >= paper.height ? PAPER : paper.pixels[(size_t)py * (size_t)paper.stride + px]);
        }
    part = c;
    return 1;
}

static void part_lift(void) {
    if (!part_on || part.pixels) return;
    before_change();
    if (part_take()) fill_rect(&paper, part_x, part_y, part_w, part_h, PAPER);
}

static void part_copy(void) {
    if (!part_on) {
        strcpy(status, gui_clipboard_set_picture(&paper, 0, 0, paper.width, paper.height) == 0 ? "The whole drawing is copied" : "Could not copy it");
        return;
    }
    int only_marked = !part.pixels;
    if (part_take()) strcpy(status, gui_clipboard_set_picture(&part, 0, 0, part_w, part_h) == 0 ? "Copied" : "Could not copy it");
    if (only_marked) free(part.pixels), part.pixels = NULL;
}

static void part_erase(void) {
    if (!part_on) return;
    part_lift();
    free(part.pixels);
    part.pixels = NULL;
    part_touch();
    part_on = 0;
}

static void part_paste(void) {
    canvas c;
    write_end();
    part_down();
    if (!gui_clipboard_picture(&c)) {
        strcpy(status, "No picture was copied");
        return;
    }
    if (c.stride != c.width) {
        free(c.pixels);
        return;
    }
    before_change();
    paper_fits(c.width, c.height);
    part = c;
    part_on = 1;
    part_x = part_y = 0;
    part_w = c.width;
    part_h = c.height;
    tool = CHOOSE;
    strcpy(status, "Drag it to its place");
    touched_all();
}

static int write_size(void) { return 12 + brush * 2; }

static void write_end(void) {
    if (!writing) return;
    writing = 0;
    touched_all();
    if (!written[0]) return;
    before_change();
    ui_text(&paper, write_x, write_y - write_size() / 2, written, write_size(), 0, colour);
}

/* What floats above the paper, into the view. */
static void draw_floating(void) {
    canvas c = {view.pixels + (size_t)TOOLBAR * (size_t)view.stride, view.width, view.height - TOOLBAR, view.stride};
    if (part_on) {
        image img = {part.width, part.height, part.pixels};
        if (part.pixels) image_draw(&c, &img, part_x, part_y, part_w, part_h);
        for (int i = 0; i < part_w; i += 8) fill_rect(&c, part_x + i, part_y, 4, 1, 0x1F6FD0), fill_rect(&c, part_x + i, part_y + part_h - 1, 4, 1, 0x1F6FD0);
        for (int i = 0; i < part_h; i += 8) fill_rect(&c, part_x, part_y + i, 1, 4, 0x1F6FD0), fill_rect(&c, part_x + part_w - 1, part_y + i, 1, 4, 0x1F6FD0);
    }
    if (writing) {
        int size = write_size(), y = write_y - size / 2;
        ui_text(&c, write_x, y, written, size, 0, colour);
        char before[sizeof(written)];
        snprintf(before, (size_t)write_caret + 1, "%s", written);
        fill_rect(&c, write_x + ui_text_width(before, size, 0), y, 2, size + 4, 0x1F6FD0);
    }
}

/* ---------------------------------------------------------------- files */

/* As a PPM image file, which needs nothing but the numbers. */
static int save_ppm(const char *path) {
    char header[64];
    snprintf(header, sizeof(header), "P6\n%d %d\n255\n", paper.width, paper.height);
    size_t head = strlen(header), size = head + (size_t)paper.width * (size_t)paper.height * 3;
    unsigned char *data = malloc(size);
    if (!data) return -1;
    memcpy(data, header, head);
    unsigned char *out = data + head;
    for (int y = 0; y < paper.height; y++) {
        for (int x = 0; x < paper.width; x++) {
            unsigned v = paper.pixels[(size_t)y * (size_t)paper.stride + x];
            *out++ = (unsigned char)(v >> 16);
            *out++ = (unsigned char)(v >> 8);
            *out++ = (unsigned char)v;
        }
    }
    int result = file_write(path, data, size) < 0 ? -1 : 0;
    free(data);
    return result;
}

/* The file's name goes in the window's title. */
static void name_window(void) {
    const char *base = file;
    for (const char *p = file; *p; p++)
        if (*p == '/') base = p + 1;
    char title[40];
    snprintf(title, sizeof(title), "Paint - %s", base);
    if (win) gui_set_title(win, title);
}

static int is_png(const char *name) {
    size_t n = strlen(name);
    return n > 4 && !strcmp(name + n - 4, ".png");
}

/* The window has a new size. */
static void fit_window(void) {
    view = win->pixels;
    paper_fits(view.width, view.height - TOOLBAR);
    toolbar_old = 1;
    gui_pointer(win, 0, TOOLBAR, view.width, view.height - TOOLBAR, POINT_CROSS);
    touched_all();
}

static void compose(void);
static void show_all(void) {
    fit_window();
    compose();
    gui_update(win, 0, 0, view.width, view.height);
}

static void save(int other_name) {
    int bad;
    write_end();
    part_down();
    if (!win) {
        strcpy(file, "paint.ppm");
        bad = save_ppm(file);
    } else {
        if (!is_png(file) || other_name) { /* a new name: at first, one that no file has yet */
            char to[sizeof(file)];
            snprintf(to, sizeof(to) - 4, "%s", file);
            char *dot = strrchr(to, '.');
            if (dot && !strchr(dot, '/')) strcpy(dot, ".png");
            for (int i = 1; !file[0] && i < 1000; i++) {
                snprintf(to, sizeof(to), i == 1 ? "%s.png" : "%s %d.png", home_path("Pictures/drawing"), i);
                if (file_stat(to, NULL, NULL) != 0) break;
            }
            if (!gui_choose_file(win, show_all, 1, " .png", to, sizeof(to))) return;
            strcpy(file, to);
        }
        bad = png_save(file, &paper, 0, 0, paper.width, paper.height);
    }
    strcpy(status, bad ? "Not saved" : "Saved");
    if (!bad) name_window(), unsaved = 0;
    if (!bad && win) gui_recent_add(file);
    toolbar_old = 1;
}

static void open_picture(const char *path) {
    size_t len;
    char error[100] = "it cannot be read";
    unsigned char *data = (unsigned char *)read_all(path, &len);
    image img;
    if (data && image_decode(data, len, &img, error) == 0) {
        if (paper_fits(img.width, img.height)) {
            before_change();
            fill_rect(&paper, 0, 0, paper.width, paper.height, PAPER);
            image_draw(&paper, &img, 0, 0, img.width, img.height);
            touched_all();
            status[0] = 0;
            unsaved = 0;
        }
        image_free(&img);
        snprintf(file, sizeof(file), "%s", path);
        gui_recent_add(path);
        name_window();
    } else {
        snprintf(status, sizeof(status), "%s: %s", path, error);
    }
    free(data);
}

/* ---------------------------------------------------------------- the toolbar */

#define BUTTON_W 53
#define COLOR_X 10
#define COLOR_STEP 24
#define SLIDER_X (COLOR_X + COLORS * COLOR_STEP + 46)
#define SLIDER_W 120

static int button_x(int i) { return 10 + i * (BUTTON_W + 4) + (i >= UNDO ? 14 : 0); }

static int under(int x, int y) {
    if (y < 0 || y >= TOOLBAR) return ON_NOTHING;
    if (y >= 8 && y < 36)
        for (int i = 0; i < BUTTONS; i++)
            if (x >= button_x(i) && x < button_x(i) + BUTTON_W) return i;
    if (y >= 42 && y < 74) {
        if (x >= COLOR_X && x < COLOR_X + COLORS * COLOR_STEP) return ON_COLOR + (x - COLOR_X) / COLOR_STEP;
        if (x >= SLIDER_X && x < SLIDER_X + SLIDER_W) return ON_SLIDER;
    }
    return ON_NOTHING;
}

static void draw_toolbar(void) {
    canvas *c = &view;
    ui_toolbar(c, 0, 0, c->width, TOOLBAR);
    for (int i = 0; i < BUTTONS; i++) {
        int off = (i == UNDO && !undo_count) || (i == REDO && !redo_count);
        ui_button(c, button_x(i), 9, BUTTON_W, 26, LABELS[i], (i == tool ? UI_ON : 0) | (hot == i ? UI_LIT : 0) | (off ? UI_OFF : 0));
    }
    ui_text_fit(c, SLIDER_X + SLIDER_W + 96, 49, c->width - SLIDER_X - SLIDER_W - 104, status, UI_SIZE, 0, UI_FAINT);
    for (int i = 0; i < COLORS; i++) {
        int x = COLOR_X + i * COLOR_STEP;
        if (palette[i] == colour || hot == ON_COLOR + i) ui_pick(c, x - 1, 45, 24, 24, palette[i] == colour);
        ui_box(c, x + 2, 48, 18, 18, 3, palette[i], palette[i]);
        ui_edge(c, x + 2, 48, 18, 18, 3, 0x6B7B90);
    }
    ui_text(c, SLIDER_X - 34, 49, "Size", UI_SIZE, 0, UI_INK);
    ui_slider(c, SLIDER_X, 47, SLIDER_W, brush - 1, 39, hot == ON_SLIDER ? UI_LIT : 0);
    char size[12];
    snprintf(size, sizeof(size), "%d", brush);
    ui_text(c, SLIDER_X + SLIDER_W + 10, 49, size, UI_SIZE, 0, UI_INK);
    if (c->width > SLIDER_X + SLIDER_W + 90) { /* what the brush looks like */
        int cx = SLIDER_X + SLIDER_W + 60;
        ui_box(c, cx - brush / 2, 57 - (brush > 34 ? 34 : brush) / 2, brush, brush > 34 ? 34 : brush, brush / 2, tool == ERASER ? 0xFFFFFF : colour, tool == ERASER ? 0xFFFFFF : colour);
    }
    touched(0, 0, c->width, TOOLBAR);
    toolbar_old = 0;
}

/* Bring the view up to date; what must be shown is the dirty area. */
static void compose(void) {
    if (toolbar_old) draw_toolbar();
    if (part_on || writing) touched_all(); /* (what is under them must be fresh) */
    if (dirty_x1 < 0) return;
    if (dirty_x0 < 0) dirty_x0 = 0;
    if (dirty_y0 < 0) dirty_y0 = 0;
    if (dirty_x1 > view.width) dirty_x1 = view.width;
    if (dirty_y1 > view.height) dirty_y1 = view.height;
    for (int y = dirty_y0 < TOOLBAR ? TOOLBAR : dirty_y0; y < dirty_y1 && y - TOOLBAR < paper.height; y++) {
        int w = (dirty_x1 < paper.width ? dirty_x1 : paper.width) - dirty_x0;
        if (w > 0) memcpy(view.pixels + (size_t)y * (size_t)view.stride + dirty_x0, paper.pixels + (size_t)(y - TOOLBAR) * (size_t)paper.stride + dirty_x0, (size_t)w * 4);
    }
    draw_floating();
}

static void shown(void) {
    dirty_x0 = dirty_y0 = 1 << 30;
    dirty_x1 = dirty_y1 = -1;
}

/* ---------------------------------------------------------------- what the person does */

static void act(int what) {
    if (what != SAVE && what != OPEN) write_end();
    if (what >= 0 && what < TOOLS) {
        if (what != CHOOSE) part_down();
        tool = what;
    }
    if (what == CLEAR) part_down();
    if (what == UNDO) step(undos, &undo_count, redos, &redo_count);
    if (what == REDO) step(redos, &redo_count, undos, &undo_count);
    if (what == SAVE || what == SAVE_AS) save(what == SAVE_AS);
    if (what == OPEN && win) {
        char from[sizeof(file)];
        strcpy(from, file[0] ? file : home_path("Pictures/"));
        if (gui_choose_file(win, show_all, 0, " .png .jpg .jpeg .gif .bmp .ppm .webp", from, sizeof(from))) open_picture(from);
    }
    if (what == CLEAR) {
        before_change();
        fill_rect(&paper, 0, 0, paper.width, paper.height, PAPER);
        touched_all();
    }
    toolbar_old = 1;
}

/* Returns 0 to quit. */
static int key(int k) {
    static const char TOOL_KEYS[] = "plaboftme";
    if (writing) {
        if (k == KEY_ESCAPE) writing = 0;
        else if (k == '\n' || k == '\r') {
            int x = write_x, y = write_y + write_size() + 4;
            write_end();
            writing = 1, write_x = x, write_y = y, write_caret = 0, written[0] = 0; /* (the next line) */
        } else if (k == CTRL('V')) {
            char clip[sizeof(written)];
            int n = gui_clipboard_get(clip, sizeof(clip));
            for (int i = 0; i < n; i++)
                if ((unsigned char)clip[i] < 32) clip[i] = ' ';
            text_insert(written, sizeof(written), &write_caret, clip, n);
        } else if (!text_edit(written, sizeof(written), &write_caret, k)) {
            write_end();
            return key(k);
        }
        touched_all();
        return 1;
    }
    if (part_on && k == KEY_ESCAPE) {
        part_down();
        return 1;
    }
    const char *t = k > 32 && k < 127 ? strchr(TOOL_KEYS, k) : NULL;
    if (k == 'q' || k == KEY_ESCAPE || k == CTRL('Q')) return 0;
    if (t) act((int)(t - TOOL_KEYS));
    else if (k >= '1' && k <= '8') colour = palette[k - '1'];
    else if (k == '+' || k == '=') brush = brush < 40 ? brush + 1 : 40;
    else if (k == '-') brush = brush > 1 ? brush - 1 : 1;
    else if (k == 'c') act(CLEAR);
    else if (k == 's' || k == CTRL('S')) act(SAVE);
    else if (k == CTRL('O')) act(OPEN);
    else if (k == CTRL('P')) {
        write_end();
        print_picture(win, show_all, "Drawing", &paper, NULL);
    }
    else if (k == CTRL('C')) part_copy();
    else if (k == CTRL('X') && part_on) part_copy(), part_erase();
    else if (k == CTRL('V')) part_paste();
    else if (k == CTRL('A')) {
        act(CHOOSE);
        part_down();
        part_on = 1, part_x = part_y = 0, part_w = paper.width, part_h = paper.height;
        part_touch();
    } else if (k == KEY_DELETE || (k == '\b' && part_on)) part_erase();
    else if (k == CTRL('Z')) act(UNDO);
    else if (k == CTRL('Y')) act(REDO);
    toolbar_old = 1;
    return 1;
}

static void slide(int x) {
    int to = 1 + (x - SLIDER_X - 6) * 39 / (SLIDER_W - 12);
    brush = to < 1 ? 1 : to > 40 ? 40 : to;
    toolbar_old = 1;
}

static void pointer(int nx, int ny, int now) {
    static int x, y, buttons;
    int pressed = now & ~buttons, py = ny - TOOLBAR, was_y = y - TOOLBAR;
    if (!now) {
        int over = under(nx, ny);
        if (over != hot) hot = over, toolbar_old = 1;
        doing = ON_NOTHING;
    }
    if (pressed & MOUSE_LEFT) strokes++;
    if (pressed && doing == ON_NOTHING) {
        if (ny < TOOLBAR) {
            int over = under(nx, ny);
            if (!(pressed & MOUSE_LEFT)) over = ON_NOTHING;
            if (over == ON_SLIDER) doing = ON_SLIDER;
            else if (over >= ON_COLOR) colour = palette[over - ON_COLOR], toolbar_old = 1;
            else if (over != ON_NOTHING) act(over);
            if (over == OPEN || over == SAVE || over == SAVE_AS) now = 0; /* (let go of over the other window) */
        } else {
            doing = pressed & MOUSE_LEFT ? tool : pressed & MOUSE_RIGHT ? ERASER : ON_NOTHING;
            write_end();
            if (doing != CHOOSE) part_down();
            if (doing == TEXT) {
                writing = 1, write_x = nx, write_y = py, write_caret = 0, written[0] = 0;
                strcpy(status, "Write; Enter begins another line");
                toolbar_old = 1;
                touched_all();
            } else if (doing == CHOOSE) {
                part_moving = part_on && nx >= part_x && py >= part_y && nx < part_x + part_w && py < part_y + part_h;
                if (part_moving) part_lift(), part_grab_x = nx - part_x, part_grab_y = py - part_y;
                else part_down();
            } else if (doing != ON_NOTHING) before_change();
            start_x = nx;
            start_y = py;
            if (doing == FILL) fill(nx, py);
        }
        x = nx;
        y = ny;
        was_y = py;
    }
    if (doing == ON_SLIDER) slide(nx);
    if (doing == PENCIL) stroke(x, was_y, nx, py, colour, brush);
    if (doing == ERASER) stroke(x, was_y, nx, py, PAPER, brush * 4);
    if (doing == CHOOSE) {
        part_touch();
        if (part_moving) {
            part_x = nx - part_grab_x;
            part_y = py - part_grab_y;
        } else {
            int cx = nx < 0 ? 0 : nx >= paper.width ? paper.width - 1 : nx, cy = py < 0 ? 0 : py >= paper.height ? paper.height - 1 : py;
            part_x = cx < start_x ? cx : start_x;
            part_y = cy < start_y ? cy : start_y;
            part_w = (cx < start_x ? start_x - cx : cx - start_x) + 1;
            part_h = (cy < start_y ? start_y - cy : cy - start_y) + 1;
            part_on = part_w > 2 && part_h > 2;
        }
        part_touch();
    }
    if ((doing == LINE || doing == ARROW_TOOL || doing == BOX || doing == ELLIPSE) && undo_count) {
        copy_canvas(&paper, &undos[undo_count - 1]); /* (take back the last try) */
        area_changed(start_x, start_y, x, was_y, doing == ARROW_TOOL ? 14 + brush * 4 : brush);
        if (doing == LINE) stroke(start_x, start_y, nx, py, colour, brush);
        if (doing == ARROW_TOOL) arrow(start_x, start_y, nx, py);
        if (doing == BOX) box(start_x, start_y, nx, py);
        if (doing == ELLIPSE) ellipse(start_x, start_y, nx, py);
        area_changed(start_x, start_y, nx, py, brush);
    }
    x = nx;
    y = ny;
    buttons = now;
}

/* ---------------------------------------------------------------- on the desktop */

/* May the window close? With a drawing that is not saved, that is asked. */
static int may_close(void) {
    if (!unsaved) return 1;
    const gui_menu_item items[] = {{.label = "This drawing is not saved", .off = 1}, {0}, {.label = "Save it"}, {.label = "Close without saving"}, {.label = "Go on drawing"}};
    int chosen = gui_menu(win, win->width / 2 - 100, win->height / 2 - 60, items, 5);
    if (chosen == 2) save(0);
    if (chosen == 3 || (chosen == 2 && !unsaved)) return 1;
    gui_stay(win);
    return 0;
}

static int run_in_window(const char *path) {
    win = gui_window_new_resizable(900, 600, "Paint");
    if (!win) return 1;
    gui_want_hover(win);
    gui_want_files(win, "Open here");
    view = win->pixels;
    if (!paper_fits(view.width, view.height - TOOLBAR)) return 1;
    if (path) open_picture(path);
    gui_pointer(win, 0, TOOLBAR, view.width, view.height - TOOLBAR, POINT_CROSS);
    touched_all();
    for (;;) {
        compose();
        if (dirty_x1 >= 0) gui_update(win, dirty_x0, dirty_y0, dirty_x1 - dirty_x0, dirty_y1 - dirty_y0);
        shown();
        gui_unsaved(win, unsaved);
        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) return 0;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE && may_close()) break;
        if (m.type == MSG_RESIZED && gui_resized(win, &m) == 0) {
            fit_window();
        } else if (m.type == MSG_KEY) {
            if (!key(m.a) && may_close()) break;
        } else if (m.type == MSG_MOUSE) {
            pointer(m.a, m.b, m.c);
        } else if (m.type == MSG_DROP) {
            char path[sizeof(file)];
            if (gui_dropped_file(path, sizeof(path)) == 0) open_picture(path);
            toolbar_old = 1;
        } else if (m.type == MSG_THEME) {
            fit_window();
        }
    }
    gui_window_close(win);
    return 0;
}

/* ---------------------------------------------------------------- the whole screen */

/* The pointer: an arrow, 1 = outline, 2 = fill. */
static const char *ARROW[] = {
    "1",           "11",          "121",         "1221",        "12221",       "122221",      "1222221",
    "12222221",    "122222221",   "1222222221",  "12222211111", "1221221",     "121 1221",    "11  1221",
    "1    1221",   "     1221",   "      11",
};
#define ARROW_ROWS 17
#define ARROW_COLS 11

static void draw_pointer(int x, int y) {
    canvas s = screen_canvas(&screen);
    for (int row = 0; row < ARROW_ROWS; row++) {
        for (int col = 0; ARROW[row][col]; col++) {
            char p = ARROW[row][col];
            if (p == ' ') continue;
            unsigned v = p == '1' ? 0x000000 : 0xFFFFFF;
            int px = x + col, py = y + row;
            if (px < s.width && py < s.height) s.pixels[(size_t)py * (size_t)s.stride + px] = v;
        }
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    /* With the desktop running, a window; otherwise (or with --screen) the whole screen. */
    if (!(argc > 1 && strcmp(argv[1], "--screen") == 0) && gui_connect() >= 0) return run_in_window(argc > 1 ? argv[1] : NULL);
    int events = display_open(&screen);
    if (events < 0) {
        eprintf("paint: cannot use the display: %s\n", last_error());
        return 1;
    }
    view = canvas_new(screen.width, screen.height);
    if (!view.pixels || !paper_fits(screen.width, screen.height - TOOLBAR)) {
        close(events);
        eprintf("paint: not enough memory for a %dx%d picture\n", screen.width, screen.height);
        return 1;
    }
    touched_all();

    int x = screen.mouse_x, y = screen.mouse_y, quit = 0, held = 0;
    int moves = 0, clicks = 0;
    input_event batch[64];
    for (;;) {
        /* Copy what changed to the screen, then the pointer over it. */
        compose();
        if (dirty_x1 >= 0) present(&screen, &view, dirty_x0, dirty_y0, dirty_x1 - dirty_x0, dirty_y1 - dirty_y0);
        shown();
        draw_pointer(x, y);
        if (quit) break;

        int n = read_events(events, batch, 64);
        if (n == EINTR) continue;
        if (n < 0) break;
        /* Where the pointer was must be repainted from the picture. */
        touched(x, y, ARROW_COLS, ARROW_ROWS);
        for (int i = 0; i < n; i++) {
            input_event *e = &batch[i];
            if (e->kind == EVENT_KEY) {
                if (e->code == CTRL('C') || !key((int)e->code)) quit = 1;
            } else if (e->kind == EVENT_MOUSE) {
                moves++;
                if (e->code & ~(unsigned)held & MOUSE_LEFT) clicks++;
                held = (int)e->code;
                x = e->x;
                y = e->y;
                pointer(x, y, held);
            }
        }
    }
    close(events); /* the console takes the screen back */
    eprintf("paint: %d stroke(s), %d mouse event(s), %d click(s), pointer ended at %d,%d\n", strokes, moves, clicks,
           x, y);
    return 0;
}
