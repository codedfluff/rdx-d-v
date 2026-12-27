/* imgview - look at pictures (PNG, JPEG, GIF, BMP or PPM) in a window.
   Usage: imgview [file]          (without one, it asks which)
          imgview --info <file>   print its size and some pixels (for scripts)
   In the window: the wheel or + and - zoom, 0 fits the picture to the
   window, 1 shows it at its actual size, r turns it, dragging (or the
   arrows) moves it around. Left and Right (when all of it can be seen) or
   Page Up and Page Down go through the pictures of the folder, o
   (or Ctrl+O) opens another. q closes.
   The window can be resized. */
#include "gui.h"
#include "image.h"
#include "print.h"
#include "ui.h"

#define MAX_W 1000
#define MAX_H 660
#define BAR 42

static gui_window *win;
static image img;        /* no pixels: it could not be read, and `error` says why */
static char error[120];
static char name[128];   /* the file, in the working directory */
static char (*names)[128]; /* the folder's pictures, by name */
static int name_count, name_at;
static int fitting = 1, zoom100 = 100, pan_x, pan_y; /* pan: the picture's centre moved by */

enum { BACK, NEXT, SMALLER, BIGGER, FIT, ACTUAL, TURN, OPEN, BUTTONS };
static const struct { const char *label, *tip; int w; } BUTTON[BUTTONS] = {
    {"\xE2\x97\x84", "The picture before (Left)", 32}, {"\xE2\x96\xBA", "The next picture (Right)", 32}, {"\xE2\x88\x92", "Smaller (-)", 32}, {"+", "Bigger (+)", 32},
    {"Fit", "All of it in the window (0)", 44}, {"1:1", "Its actual size (1)", 44}, {"Turn", "A quarter turn (r)", 50}, {"Open", "Another picture (o)", 54}};
static int hot = -1;

static int is_picture(const char *n) {
    static const char *TAILS[] = {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".ppm", ".webp"};
    size_t len = strlen(n);
    for (int i = 0; i < 7; i++) {
        size_t k = strlen(TAILS[i]), at = 0;
        if (len <= k) continue;
        while (at < k && tolower((unsigned char)n[len - k + at]) == TAILS[i][at]) at++;
        if (at == k) return 1;
    }
    return 0;
}

static int by_name(const char *a, const char *b) {
    for (; *a && tolower((unsigned char)*a) == tolower((unsigned char)*b); a++, b++) {}
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

#define NAMES_MAX 1000
static void list_folder(void) {
    char n[128];
    i64 size;
    if (!names) names = malloc(NAMES_MAX * sizeof(names[0]));
    name_count = 0;
    name_at = -1;
    if (!names) return;
    for (int i = 0; name_count < NAMES_MAX && (size = file_list(i, n, sizeof(n))) != -1; i++) {
        if (size < 0 || !is_picture(n)) continue;
        int k = name_count++;
        for (; k > 0 && by_name(n, names[k - 1]) < 0; k--) strcpy(names[k], names[k - 1]);
        strcpy(names[k], n);
    }
    for (int i = 0; i < name_count; i++)
        if (!strcmp(names[i], name)) name_at = i;
}

static int turned;
static int load(const char *path) {
    turned = 0;
    size_t len;
    char *data = read_all(path, &len);
    if (img.pixels) image_free(&img);
    img.pixels = NULL;
    if (!data) strcpy(error, "no such file");
    else if (image_decode((unsigned char *)data, len, &img, error) != 0) img.pixels = NULL;
    free(data);
    return img.pixels ? 0 : -1;
}

static void set_title(void) {
    char title[40];
    snprintf(title, sizeof(title), "%s", name);
    gui_set_title(win, title);
}

/* The picture `by` places on in the folder, going round. */
static void go(int by) {
    list_folder();
    if (!name_count) return;
    int to = name_at < 0 ? 0 : (name_at + by + name_count) % name_count;
    strcpy(name, names[to]);
    name_at = to;
    load(name);
    fitting = 1;
    set_title();
}

static int turned; /* it is not as it is in its file */
static void turn(void) {
    if (!img.pixels) return;
    turned = 1;
    unsigned *to = malloc((size_t)img.width * (size_t)img.height * 4);
    if (!to) return;
    for (int y = 0; y < img.height; y++)
        for (int x = 0; x < img.width; x++)
            to[(size_t)x * (size_t)img.height + (img.height - 1 - y)] = img.pixels[(size_t)y * (size_t)img.width + x];
    image turned = {img.height, img.width, to};
    image_free(&img);
    img = turned;
    int was = pan_x;
    pan_x = -pan_y;
    pan_y = was;
}

static void zoom(int in) {
    if (in && zoom100 < 3200) {
        fitting = 0;
        pan_x = pan_x * 5 / 4, pan_y = pan_y * 5 / 4;
        zoom100 = zoom100 * 5 / 4 + 1;
    }
    if (!in && zoom100 > 2) {
        fitting = 0;
        pan_x = pan_x * 4 / 5, pan_y = pan_y * 4 / 5;
        zoom100 = zoom100 * 4 / 5;
    }
}

/* Its folder becomes the working directory, for going through it. */
static void settle(const char *path) {
    const char *base = strrchr(path, '/');
    if (base) {
        char folder[256];
        snprintf(folder, sizeof(folder), "%s", path);
        if ((size_t)(base - path) < sizeof(folder)) folder[base > path ? base - path : 1] = 0;
        chdir(folder);
    }
    snprintf(name, sizeof(name), "%s", base ? base + 1 : path);
    list_folder();
}

#define KINDS " .png .jpg .jpeg .gif .bmp .ppm .webp"
static void redraw(void);

static void open_path(const char *path) {
    if (load(path) == 0) gui_recent_add(path);
    settle(path);
    fitting = 1;
    set_title();
}

static void open_other(void) {
    char path[256];
    if (getcwd(path, sizeof(path) - 2) < 0) path[0] = 0;
    strcat(path, "/");
    if (gui_choose_file(win, redraw, 0, KINDS, path, sizeof(path))) open_path(path);
}

static int button_x(int i) {
    int x = win->width - 18;
    for (int k = BUTTONS - 1; k >= i; k--) x -= BUTTON[k].w + 4 + (k == NEXT || k == BIGGER || k == ACTUAL || k == TURN ? 8 : 0);
    return x + 4;
}

static int under(int x, int y) {
    if (y >= win->height - BAR + 8 && y < win->height - 8)
        for (int i = 0; i < BUTTONS; i++)
            if (x >= button_x(i) && x < button_x(i) + BUTTON[i].w) return i;
    return -1;
}

static void act(int button) {
    if (button == BACK) go(-1);
    if (button == NEXT) go(1);
    if (button == SMALLER || button == BIGGER) zoom(button == BIGGER);
    if (button == FIT) fitting = 1;
    if (button == ACTUAL) fitting = 0, zoom100 = 100;
    if (button == TURN) turn();
    if (button == OPEN) open_other();
}

static void as_background(void) {
    char path[260];
    if (!img.pixels || getcwd(path, 128) < 0) return;
    if (path[1]) strcat(path, "/");
    strcat(path, name);
    if (strlen(path) < 200 && gui_setting_set("wallpaper", path) == 0) gui_settings_changed();
    else gui_notify("Could not make it the background");
}

static void copy_it(void) {
    canvas c = canvas_new(img.width, img.height);
    if (!c.pixels) return;
    fill_rect(&c, 0, 0, c.width, c.height, 0xFFFFFF); /* (behind what can be seen through) */
    image_draw(&c, &img, 0, 0, c.width, c.height);
    gui_clipboard_set_picture(&c, 0, 0, c.width, c.height);
    free(c.pixels);
}

static void print_it(void) {
    canvas c = canvas_new(img.width, img.height);
    if (!c.pixels) return;
    fill_rect(&c, 0, 0, c.width, c.height, 0xFFFFFF);
    image_draw(&c, &img, 0, 0, c.width, c.height);
    print_picture(win, redraw, name, &c, turned ? NULL : name);
    free(c.pixels);
}

static void draw_on_it(void) {
    char path[260], line[300];
    if (getcwd(path, 128) < 0) return;
    snprintf(line, sizeof(line), "paint \"%s%s%s\"", path, path[1] ? "/" : "", name);
    gui_launch(line);
}

static void menu(int x, int y) {
    int none = !img.pixels;
    const gui_menu_item items[] = {
        {"Use as the background", "b", ICON_PICTURE, none}, {"Turn", "r", 0, none}, {"Copy", "Ctrl+C", 0, none}, {"Draw on it", "d", 0, none}, {NULL, NULL, 0, 0},
        {"All of it", "0", 0, none}, {"Actual size", "1", 0, none}, {NULL, NULL, 0, 0},
        {"Next picture", NULL, 0, name_count < 2}, {"The one before", NULL, 0, name_count < 2}, {"Open", "o", ICON_FOLDER, 0}, {"Print", "Ctrl+P", 0, none},
    };
    static const int ACTS[] = {-1, TURN, -2, -3, -1, FIT, ACTUAL, -1, NEXT, BACK, OPEN};
    int choice = gui_menu(win, x, y, items, 12);
    if (choice == 0) as_background();
    else if (choice == 2) copy_it();
    else if (choice == 3) draw_on_it();
    else if (choice == 11) print_it();
    else if (choice > 0) act(ACTS[choice]);
}

/* Returns whether all of the picture can be seen. */
static int draw(void) {
    int ww = win->width, wh = win->height, vh = wh - BAR, all_seen = 1;
    canvas *c = &win->pixels, area = {c->pixels, ww, vh, c->stride};
    ui_surface(c, 0, 0, ww, vh, 0, 0xE9EFF6, 0xD3DDE9);
    if (img.pixels) {
        if (fitting) { /* as big as fits (never bigger than it is) */
            int zw = (ww - 16) * 100 / img.width, zh = (vh - 16) * 100 / img.height;
            zoom100 = zw < zh ? zw : zh;
            if (zoom100 > 100) zoom100 = 100;
            if (zoom100 < 1) zoom100 = 1;
            pan_x = pan_y = 0;
        }
        int w = (int)((long long)img.width * zoom100 / 100), h = (int)((long long)img.height * zoom100 / 100);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        /* Panning only as far as there is picture to see. */
        int px = w > ww ? (w - ww) / 2 : 0, py = h > vh ? (h - vh) / 2 : 0;
        if (pan_x > px) pan_x = px;
        if (pan_x < -px) pan_x = -px;
        if (pan_y > py) pan_y = py;
        if (pan_y < -py) pan_y = -py;
        all_seen = !px && !py;
        int left = (ww - w) / 2 + pan_x, top = (vh - h) / 2 + pan_y;
        ui_shadow(&area, left, top, w, h, 7, 90);
        /* A checkerboard behind, so transparent parts can be seen. */
        int x1 = left + w < ww ? left + w : ww, y1 = top + h < vh ? top + h : vh, x0 = left > 0 ? left : 0, y0 = top > 0 ? top : 0;
        for (int y = y0; y < y1; y += 8)
            for (int x = x0; x < x1; x += 8)
                fill_rect(&area, x, y, x1 - x < 8 ? x1 - x : 8, y1 - y < 8 ? y1 - y : 8, (((x - x0) ^ (y - y0)) & 8) ? 0xDCE1E8 : 0xFAFBFD);
        image_draw(&area, &img, left, top, w, h);
    } else {
        ui_icon(c, ww / 2 - 24, vh / 2 - 50, 48, ICON_WARNING);
        int tw = ui_text_width(error, UI_SIZE, 0);
        ui_text_fit(c, tw < ww - 20 ? (ww - tw) / 2 : 10, vh / 2 + 8, ww - 20, error, UI_SIZE, 0, UI_INK);
    }
    ui_surface(c, 0, vh, ww, BAR, 0, 0xF8FBFE, 0xDCE7F3);
    ui_surface(c, 0, vh, ww, 1, 0, 0xA9BBD0, 0xA9BBD0);
    for (int i = 0; i < BUTTONS; i++)
        ui_button(c, button_x(i), vh + 8, BUTTON[i].w, 26, BUTTON[i].label, (hot == i ? UI_LIT : 0) | (i <= NEXT && name_count < 2 ? UI_OFF : 0));
    char line[160];
    if (img.pixels) snprintf(line, sizeof(line), "%d x %d, %d%%", img.width, img.height, zoom100);
    else strcpy(line, "Not shown");
    if (name_count > 1 && name_at >= 0) {
        char more[40];
        snprintf(more, sizeof(more), ", %d of %d", name_at + 1, name_count);
        strcat(line, more);
    }
    ui_text_fit(c, 12, vh + 13, button_x(0) - 24, line, UI_SIZE, 0, UI_FAINT);
    if (hot >= 0) {
        int tw = ui_text_width(BUTTON[hot].tip, 12, 0) + 18, x = button_x(hot);
        ui_tip(c, x + tw > ww ? ww - tw : x, vh - 28, BUTTON[hot].tip);
    }
    gui_update(win, 0, 0, ww, wh);
    return all_seen;
}

static void redraw(void) { draw(); }

int main(int argc, char **argv) {
    GUI_PROGRAM();
    int info = argc > 2 && strcmp(argv[1], "--info") == 0;
    const char *path = info ? argv[2] : argc > 1 ? argv[1] : NULL;
    static char asked[256];
    snprintf(asked, sizeof(asked), "%s", home_path("Pictures/"));
    if (!path && gui_connect() >= 0) {
        if (!gui_choose_file(NULL, NULL, 0, KINDS, asked, sizeof(asked))) return 0;
        path = asked;
    }
    if (!path) {
        eprintf("usage: imgview <picture file>\n");
        return 1;
    }
    u64 started = uptime_ms();
    if (load(path) != 0 && (info || strcmp(error, "no such file") == 0)) {
        eprintf("imgview: %s: %s\n", path, error);
        return 1;
    }
    u64 took = uptime_ms() - started;

    if (info) {
        /* Size, then pixels at a few fixed places, for comparing decoders. */
        printf("%s: %dx%d, decoded in %llu ms\n", path, img.width, img.height, took);
        int points[5][2] = {{0, 0}, {img.width - 1, 0}, {img.width / 2, img.height / 2}, {0, img.height - 1},
                            {img.width - 1, img.height - 1}};
        for (int i = 0; i < 5; i++) {
            unsigned p = img.pixels[(size_t)points[i][1] * (size_t)img.width + points[i][0]];
            printf("pixel %d,%d = %02x %02x %02x %02x\n", points[i][0], points[i][1], p >> 16 & 255, p >> 8 & 255,
                   p & 255, p >> 24);
        }
        /* Every pixel, two ways: an exact checksum (fully transparent
           pixels count as 0, their colour being meaningless), and the
           average colour of each cell of a 4x4 grid. */
        unsigned sum = 2166136261u;
        u64 cells[16][3];
        int counts[16];
        memset(cells, 0, sizeof(cells));
        memset(counts, 0, sizeof(counts));
        for (int y = 0; y < img.height; y++)
            for (int x = 0; x < img.width; x++) {
                unsigned p = img.pixels[(size_t)y * (size_t)img.width + x];
                if ((p >> 24) == 0) p = 0;
                for (int k = 0; k < 4; k++) sum = (sum ^ (p >> (8 * k) & 255)) * 16777619u;
                int cell = (y * 4 / img.height) * 4 + x * 4 / img.width;
                cells[cell][0] += p >> 16 & 255;
                cells[cell][1] += p >> 8 & 255;
                cells[cell][2] += p & 255;
                counts[cell]++;
            }
        printf("checksum %08x\ngrid", sum);
        for (int i = 0; i < 16; i++) {
            int n = counts[i] ? counts[i] : 1;
            printf(" %02x%02x%02x", (unsigned)(cells[i][0] / (u64)n), (unsigned)(cells[i][1] / (u64)n),
                   (unsigned)(cells[i][2] / (u64)n));
        }
        printf("\n");
        return 0;
    }

    if (gui_connect() < 0) {
        eprintf("imgview: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    settle(path);

    /* The window: the picture's size, within limits (it can be resized). */
    int ww = img.pixels ? img.width + 16 : 480, wh = img.pixels ? img.height + 16 + BAR : 320;
    if (ww > MAX_W || wh > MAX_H) {
        int zw = (MAX_W - 16) * 100 / img.width, zh = (MAX_H - BAR - 16) * 100 / img.height, z = zw < zh ? zw : zh;
        ww = img.width * z / 100 + 16;
        wh = img.height * z / 100 + 16 + BAR;
    }
    if (ww < 480) ww = 480;
    if (wh < 240) wh = 240;
    win = gui_window_new_resizable(ww, wh, "Pictures");
    if (!win) return 1;
    gui_want_hover(win);
    gui_want_files(win, "Show here");
    set_title();
    int buttons = 0, drag_x = 0, drag_y = 0, dragging = 0, changed = 1, all_seen = 1;
    for (;;) {
        if (changed) all_seen = draw();
        changed = 1;
        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) break;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        char given[256];
        if (m.type == MSG_DROP && gui_dropped_file(given, sizeof(given)) == 0) open_path(given);
        if (m.type == MSG_KEY) {
            if (m.a == 'q' || m.a == KEY_ESCAPE || m.a == CTRL('Q')) break;
            if (m.a == '+' || m.a == '=') zoom(1);
            if (m.a == '-') zoom(0);
            if (m.a == CTRL('C') && img.pixels) copy_it();
            if (m.a == 'd' && img.pixels) draw_on_it();
            if (m.a == CTRL('P') && img.pixels) print_it();
            if (m.a == '0') act(FIT);
            if (m.a == '1') act(ACTUAL);
            if (m.a == 'r') turn();
            if (m.a == 'b') as_background();
            if (m.a == 'o' || m.a == CTRL('O')) open_other();
            if (m.a == KEY_PAGE_UP || (m.a == KEY_LEFT && all_seen)) go(-1);
            else if (m.a == KEY_LEFT) pan_x += 40;
            if (m.a == KEY_PAGE_DOWN || (m.a == KEY_RIGHT && all_seen)) go(1);
            else if (m.a == KEY_RIGHT) pan_x -= 40;
            if (m.a == KEY_UP) pan_y += 40;
            if (m.a == KEY_DOWN) pan_y -= 40;
        }
        if (m.type == MSG_WHEEL) zoom(m.c < 0);
        if (m.type == MSG_MOUSE) { /* drag to move the picture around */
            int pressed = m.c & ~buttons, was = hot;
            buttons = m.c;
            if (!buttons) dragging = 0;
            hot = dragging ? -1 : under(m.a, m.b);
            if (pressed & MOUSE_RIGHT) {
                menu(m.a, m.b);
                buttons = 0, hot = -1;
            } else if (pressed & MOUSE_LEFT) {
                if (hot >= 0) act(hot);
                if (hot == OPEN) buttons = 0, hot = -1; /* (let go of over the other window) */
                else dragging = m.b < win->height - BAR;
            } else if (dragging) {
                pan_x += m.a - drag_x;
                pan_y += m.b - drag_y;
            }
            drag_x = m.a;
            drag_y = m.b;
            changed = dragging || pressed || hot != was; /* (not for a pointer just passing over) */
        }
    }
    gui_window_close(win);
    return 0;
}
