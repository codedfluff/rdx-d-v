/* desktop/magnify.c - the magnifier, and a larger pointer (part of
   desktop.c). Super with + and - make the whole screen larger and smaller
   again; what is shown moves along with the pointer.

   The point under the pointer stays where it is: a point p of the frame is
   shown at pointer + (p - pointer) * zoom. So clicks need no translating,
   and at the edges of the screen the edges of the frame show. */

static int zoom = 100;       /* percent; 100: off */
static int pointer_size = 1; /* 1 to 3 times */
static const int ZOOMS[] = {100, 150, 200, 300, 400};
#define ZOOM_COUNT (int)(sizeof(ZOOMS) / sizeof(ZOOMS[0]))

static void set_zoom(int percent) {
    int most = ZOOMS[ZOOM_COUNT - 1];
    zoom = percent < 100 ? 100 : percent > most ? most : percent;
    touched(0, 0, screen.width, screen.height);
}

/* One step larger (1), smaller (-1), or off (0). */
static void zoom_step(int way) {
    int at = 0;
    while (at < ZOOM_COUNT - 1 && ZOOMS[at] < zoom) at++;
    at = way ? at + way : 0;
    set_zoom(ZOOMS[at < 0 ? 0 : at >= ZOOM_COUNT ? ZOOM_COUNT - 1 : at]);
}

/* A row of the frame's colours, as the screen wants them. */
static void show_row(unsigned *to, const unsigned *from, int w, int warm) {
    int swapped = screen.format != 0;
    for (int i = 0; i < w; i++) {
        unsigned c = from[i], r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
        if (warm) g = g * 236 >> 8, b = b * 196 >> 8; /* (at night: less blue) */
        to[i] = swapped ? b << 16 | g << 8 | r : r << 16 | g << 8 | b;
    }
}

static unsigned mixed(unsigned a, unsigned b, unsigned much) { /* much of b: 0 to 256 */
    return (((a & 0xFF00FF) * (256 - much) + (b & 0xFF00FF) * much) >> 8 & 0xFF00FF) | (((a & 0x00FF00) * (256 - much) + (b & 0x00FF00) * much) >> 8 & 0x00FF00);
}

/* One row of the frame, drawn out to the screen's width. */
static void stretch_row(unsigned *to, int row, i64 first, i64 step) {
    const unsigned *from = frame.pixels + (size_t)row * (size_t)frame.stride;
    i64 at = first;
    for (int i = 0; i < screen.width; i++, at += step) {
        int x = (int)(at >> 16);
        to[i] = mixed(from[x], from[x + 1 < screen.width ? x + 1 : x], (unsigned)(at >> 8 & 255));
    }
}

/* The whole screen, magnified. */
static void show_magnified(void) {
    static unsigned *rows[3]; /* two rows of the frame drawn out, and one for the screen */
    static int have[2];
    for (int i = 0; i < 3; i++)
        if (!rows[i] && !(rows[i] = malloc((size_t)screen.width * 4))) {
            zoom = 100; /* (no memory for it) */
            touched(0, 0, screen.width, screen.height);
            return;
        }
    int px = pointer_x < 0 ? 0 : pointer_x, py = pointer_y < 0 ? 0 : pointer_y, warm = night_on();
    i64 step = 65536 * 100 / zoom, left = (i64)px * (65536 - step), top = (i64)py * (65536 - step);
    have[0] = have[1] = -1;
    for (int y = 0; y < screen.height; y++) {
        i64 at = top + y * step;
        int row = (int)(at >> 16), next = row + 1 < screen.height ? row + 1 : row;
        if (have[1] == row) { /* (the lower one is the upper one now) */
            unsigned *swap = rows[0];
            rows[0] = rows[1], rows[1] = swap;
            have[0] = row, have[1] = -1;
        }
        if (have[0] != row) stretch_row(rows[0], row, left, step), have[0] = row;
        if (have[1] != next) stretch_row(rows[1], next, left, step), have[1] = next;
        unsigned much = (unsigned)(at >> 8 & 255);
        for (int i = 0; i < screen.width; i++) rows[2][i] = mixed(rows[0][i], rows[1][i], much);
        show_row(screen.pixels + (size_t)y * (size_t)screen.stride, rows[2], screen.width, warm);
    }
}

static void show_warm(void *what, int from, int to) {
    const int *part = what;
    for (int row = from; row < to; row++)
        show_row(screen.pixels + (size_t)row * (size_t)screen.stride + part[0], frame.pixels + (size_t)row * (size_t)frame.stride + part[0], part[1], 1);
}

/* Copy part of the frame to the screen. */
static void show_part(int x, int y, int w, int h) {
    share_part(x, y, w, h);
    if (zoom > 100) {
        show_magnified();
        return;
    }
    if (!night_on()) {
        present(&screen, &frame, x, y, w, h);
        return;
    }
    int part[2] = {x, w};
    gfx_rows(show_warm, part, y, y + h, w);
}
