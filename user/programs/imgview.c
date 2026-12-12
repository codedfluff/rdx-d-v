/* imgview - look at a picture (PNG, JPEG, GIF, BMP or PPM) in a window.
   Usage: imgview <file>
          imgview --info <file>   print its size and some pixels (for scripts)
   In the window: the wheel or + and - zoom, 0 fits it to the window, 1
   shows it at its actual size, dragging (or the arrows) moves it around,
   q closes. The window can be resized. */
#include "gui.h"
#include "image.h"

#define MAX_W 1000
#define MAX_H 640
#define STATUS 22

int main(int argc, char **argv) {
    GUI_PROGRAM();
    int info = argc > 2 && strcmp(argv[1], "--info") == 0;
    const char *name = info ? argv[2] : argc > 1 ? argv[1] : NULL;
    if (!name) {
        printf("usage: imgview <picture file>\n");
        return 1;
    }
    size_t len;
    char *data = read_all(name, &len);
    if (!data) {
        printf("imgview: %s: no such file\n", name);
        return 1;
    }
    image img;
    char error[96];
    u64 started = uptime_ms();
    if (image_decode((unsigned char *)data, len, &img, error) != 0) {
        printf("imgview: %s: %s\n", name, error);
        return 1;
    }
    u64 took = uptime_ms() - started;
    free(data);

    if (info) {
        /* Size, then pixels at a few fixed places, for comparing decoders. */
        printf("%s: %dx%d, decoded in %llu ms\n", name, img.width, img.height, took);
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
        printf("imgview: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    /* The window: the picture's size, within limits (it can be resized). */
    int ww = img.width, wh = img.height + STATUS;
    if (ww > MAX_W || wh > MAX_H) {
        int zw = MAX_W * 100 / img.width, zh = (MAX_H - STATUS) * 100 / img.height, z = zw < zh ? zw : zh;
        ww = img.width * z / 100;
        wh = img.height * z / 100 + STATUS;
    }
    if (ww < 320) ww = 320;
    if (wh < 160) wh = 160;
    char title[40] = "Image - ";
    const char *base = name;
    for (const char *p = name; *p; p++) {
        if (*p == '/') base = p + 1;
    }
    for (size_t i = 0, n = strlen(title); base[i] && n < sizeof(title) - 1; i++) title[n++] = base[i], title[n] = 0;
    gui_window *win = gui_window_new_resizable(ww, wh, title);
    if (!win) return 1;
    int fitting = 1, zoom100 = 100, pan_x = 0, pan_y = 0; /* pan: the picture's centre moved by */
    int buttons = 0, drag_x = 0, drag_y = 0;
    for (;;) {
        ww = win->width;
        wh = win->height;
        int vh = wh - STATUS;
        if (fitting) { /* as big as fits (never bigger than it is) */
            int zw = ww * 100 / img.width, zh = vh * 100 / img.height;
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
        canvas view = {win->pixels.pixels, ww, vh, win->pixels.stride};
        /* A checkerboard behind, so transparent parts can be seen. */
        for (int y = 0; y < vh; y += 8)
            for (int x = 0; x < ww; x += 8) fill_rect(&view, x, y, 8, 8, ((x ^ y) & 8) ? 0xD8D8D8 : 0xF4F4F4);
        image_draw(&view, &img, (ww - w) / 2 + pan_x, (vh - h) / 2 + pan_y, w, h);
        fill_rect(&win->pixels, 0, vh, ww, STATUS, 0xE3E6EE);
        char status[96];
        snprintf(status, sizeof(status), "%d x %d   %d%%%s   wheel or +/- zoom, 0 fit, 1 actual size", img.width, img.height,
                 zoom100, fitting ? " (fit)" : "");
        draw_text(&win->pixels, 8, vh + (STATUS - CHAR_HEIGHT) / 2, status, 0x5A6275);
        gui_update(win, 0, 0, ww, wh);

        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) break;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        int zoom_in = 0, zoom_out = 0;
        if (m.type == MSG_KEY) {
            if (m.a == 'q' || m.a == KEY_ESCAPE) break;
            if (m.a == '+' || m.a == '=') zoom_in = 1;
            if (m.a == '-') zoom_out = 1;
            if (m.a == '0') fitting = 1;
            if (m.a == '1') fitting = 0, zoom100 = 100;
            if (m.a == KEY_LEFT) pan_x += 40;
            if (m.a == KEY_RIGHT) pan_x -= 40;
            if (m.a == KEY_UP) pan_y += 40;
            if (m.a == KEY_DOWN) pan_y -= 40;
        }
        if (m.type == MSG_WHEEL) {
            if (m.c < 0) zoom_in = 1;
            else zoom_out = 1;
        }
        if (zoom_in && zoom100 < 3200) {
            fitting = 0;
            pan_x = pan_x * 5 / 4, pan_y = pan_y * 5 / 4;
            zoom100 = zoom100 * 5 / 4 + 1;
        }
        if (zoom_out && zoom100 > 2) {
            fitting = 0;
            pan_x = pan_x * 4 / 5, pan_y = pan_y * 4 / 5;
            zoom100 = zoom100 * 4 / 5;
        }
        if (m.type == MSG_MOUSE) { /* drag to move the picture around */
            int pressed = m.c & ~buttons;
            buttons = m.c;
            if ((m.c & MOUSE_LEFT) && !(pressed & MOUSE_LEFT)) {
                pan_x += m.a - drag_x;
                pan_y += m.b - drag_y;
            }
            drag_x = m.a;
            drag_y = m.b;
        }
    }
    gui_window_close(win);
    return 0;
}
