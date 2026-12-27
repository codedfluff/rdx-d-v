/* ui.c - smooth text, icons, rounded boxes and shadows (see ui.h). */
#include "ui.h"
#include "package.h"
#include "image.h"
#include "inflate.h"

/* The browser's font renderer, without the parts for fonts from pages. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
static unsigned char *woff2_to_sfnt(const unsigned char *d, size_t len, size_t *out_len) {
    (void)d, (void)len, (void)out_len;
    return NULL;
}
#include "web/font.c"
#pragma clang diagnostic pop

/* ---------------------------------------------------------------- text */

/* The baseline of a line of this size, from its top: 12 for 13 pixels. */
static int baseline_of(int size) { return (size * 15 + 8) / 16; }

/* A size as the person wants it, in 1/64 pixels. */
static int wanted(int size) {
    static const int MORE[] = {100, 110, 121};
    return size * 64 * MORE[ui_text_size()] / 100;
}

static int text_part(canvas *c, int x, int y, const char *text, int len, int size, int bold, unsigned color) {
    int is = wanted(size), more = (is - size * 64) * 3 / 8; /* (larger both up and down) */
    font_draw(c, x, y + baseline_of(size) + (more + 32) / 64, text, len, FACE_SANS, bold, 0, is, color);
    return font_width(FACE_SANS, bold, 0, is, text, len);
}

int ui_text(canvas *c, int x, int y, const char *text, int size, int bold, unsigned color) {
    return text_part(c, x, y, text, (int)strlen(text), size, bold, color);
}

void ui_letters(canvas *c, int x, int y, const char *text, int len, int style, int size, unsigned color) {
    font_draw(c, x, y, text, len, (style & 7) == 1 ? FACE_SERIF : (style & 7) == 2 ? FACE_MONO : (style & 7) == 3 ? FACE_WIDE : FACE_SANS, !!(style & 8), !!(style & 16), size, color);
}
int ui_text_width(const char *text, int size, int bold) { return font_width(FACE_SANS, bold, 0, wanted(size), text, (int)strlen(text)); }

void ui_mono_style(canvas *c, int x, int y, const char *text, int len, int cell, int bold, int italic, unsigned color) {
    int size = cell * 10665 / 100; /* (the font's characters are 0.6 of its size wide) */
    for (int i = 0; i < len;) {
        if ((unsigned char)text[i] < 0x80 && (i + 1 >= len || (unsigned char)text[i + 1] < 0x80)) {
            if (text[i] > ' ') font_draw(c, x, y + cell * 3 / 2, text + i, 1, FACE_MONO, bold, italic, size, color);
            x += cell;
            i++;
            continue;
        }
        int next = (int)utf8_next(text, len, i), room = text_cells(text + i, next - i) * cell;
        int is = size, w = font_width(FACE_MONO, bold, italic, size, text + i, next - i);
        if (w > room + 1 && room) { /* (from another font, whose letters are wider) */
            is = size * room / w;
            w = room;
        }
        font_draw(c, x + (room - w) / 2, y + cell * 3 / 2, text + i, next - i, FACE_MONO, bold, italic, is, color);
        x += room;
        i = next;
    }
}

void ui_mono(canvas *c, int x, int y, const char *text, int len, int cell, int bold, unsigned color) {
    ui_mono_style(c, x, y, text, len, cell, bold, 0, color);
}

/* How many bytes fit, whole characters. */
static int fitting(const char *text, int len, int room, int size, int bold) {
    int low = 0, high = len;
    while (low < high) {
        int half = (low + high + 1) / 2;
        if (font_width(FACE_SANS, bold, 0, wanted(size), text, half) <= room) low = half;
        else high = half - 1;
    }
    while (low > 0 && low < len && ((unsigned char)text[low] & 0xC0) == 0x80) low--;
    return low;
}

int ui_text_fit(canvas *c, int x, int y, int room, const char *text, int size, int bold, unsigned color) {
    int len = (int)strlen(text);
    if (ui_text_width(text, size, bold) <= room) return text_part(c, x, y, text, len, size, bold, color);
    int dots = ui_text_width("...", size, bold);
    if (room < dots) return 0;
    int n = fitting(text, len, room - dots, size, bold);
    while (n > 0 && text[n - 1] == ' ') n--;
    int w = text_part(c, x, y, text, n, size, bold, color);
    return w + text_part(c, x + w, y, "...", 3, size, bold, color);
}

int ui_text_break(const char *text, int room, int size, int bold) {
    int len = 0;
    while (text[len] && text[len] != '\n') len++;
    int n = fitting(text, len, room, size, bold);
    if (n < len) {
        int k = n;
        while (k > 0 && text[k] != ' ') k--;
        if (k > 0) n = k;
    }
    return n || !len ? n : 1;
}

/* ---------------------------------------------------------------- shapes */

static float root(float v) {
    if (v <= 0) return 0;
    __asm__("sqrtss %0, %0" : "+x"(v));
    return v;
}

static inline unsigned over(unsigned under, unsigned color, unsigned alpha) { /* alpha: 0 to 255 */
    unsigned a = alpha + (alpha >> 7), rb = under & 0xFF00FF, g = under & 0x00FF00;
    rb += ((color & 0xFF00FF) - rb) * a >> 8;
    g += ((color & 0x00FF00) - g) * a >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00);
}

static unsigned between(unsigned a, unsigned b, int at, int of) { /* (transparency too) */
    unsigned out = 0;
    if (of < 1) of = 1;
    for (int shift = 0; shift <= 24; shift += 8) {
        int p = (int)(a >> shift & 255), q = (int)(b >> shift & 255);
        out |= (unsigned)(p + (q - p) * at / of) << shift;
    }
    return out;
}

int ui_corner(int px, int py, int w, int h, int r) {
    int dx = px < r ? r - 1 - px : px >= w - r ? px - (w - r) : -1, dy = py < r ? r - 1 - py : py >= h - r ? py - (h - r) : -1;
    if (dx < 0 || dy < 0) return 255;
    float fx = (float)dx + 0.5f, fy = (float)dy + 0.5f, in = (float)r - root(fx * fx + fy * fy) + 0.5f;
    return in >= 1 ? 255 : in <= 0 ? 0 : (int)(in * 255);
}

typedef struct {
    canvas *c;
    int x, y, w, h, r;
    unsigned top, bottom;
} box_rows;
static void box_some(void *what, int y0, int y1);

void ui_box(canvas *c, int x, int y, int w, int h, int r, unsigned top, unsigned bottom) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int y0 = y < 0 ? 0 : y, y1 = y + h > c->height ? c->height : y + h;
    box_rows b = {c, x, y, w, h, r, top, bottom};
    gfx_rows(box_some, &b, y0, y1, x + w > c->width ? c->width - (x < 0 ? 0 : x) : x < 0 ? x + w : w);
}

static void box_some(void *what, int y0, int y1) {
    const box_rows *b = what;
    const canvas *c = b->c;
    int x = b->x, y = b->y, w = b->w, h = b->h, r = b->r;
    int x0 = x < 0 ? 0 : x, x1 = x + w > c->width ? c->width : x + w;
    for (int j = y0; j < y1; j++) {
        unsigned color = between(b->top, b->bottom, j - y, h - 1), alpha = 255 - (color >> 24);
        unsigned *row = c->pixels + (size_t)j * (size_t)c->stride;
        int round = j - y < r || j - y >= h - r;
        color &= 0xFFFFFF;
        if (!round) {
            if (alpha >= 255) for (int i = x0; i < x1; i++) row[i] = color;
            else for (int i = x0; i < x1; i++) row[i] = over(row[i], color, alpha);
            continue;
        }
        for (int i = x0; i < x1; i++) {
            unsigned a = alpha;
            if (round && (i - x < r || i - x >= w - r)) a = a * (unsigned)ui_corner(i - x, j - y, w, h, r) / 255;
            row[i] = a >= 255 ? color : over(row[i], color, a);
        }
    }
}

void ui_frame(canvas *c, int x, int y, int w, int h, int r, unsigned color) {
    unsigned alpha = 255 - (color >> 24);
    int x0 = x < 0 ? 0 : x, x1 = x + w > c->width ? c->width : x + w;
    int y0 = y < 0 ? 0 : y, y1 = y + h > c->height ? c->height : y + h;
    color &= 0xFFFFFF;
    for (int j = y0; j < y1; j++) {
        int py = j - y, edge = py < r || py >= h - r || py == 0 || py == h - 1;
        unsigned *row = c->pixels + (size_t)j * (size_t)c->stride;
        for (int i = x0; i < x1; i++) {
            int px = i - x;
            if (!edge && px >= 1 && x + w - 1 > i) { /* (between the two sides: nothing; the left one may be out of sight) */
                i = x + w - 2;
                continue;
            }
            int outer = ui_corner(px, py, w, h, r);
            int inner = px > 0 && py > 0 && px < w - 1 && py < h - 1 ? ui_corner(px - 1, py - 1, w - 2, h - 2, r > 0 ? r - 1 : 0) : 0;
            if (outer > inner) row[i] = over(row[i], color, alpha * (unsigned)(outer - inner) / 255);
        }
    }
}

void ui_shadow(canvas *c, int x, int y, int w, int h, int spread, int strength) {
    int r = 7; /* (as round as windows; cards are nearly) */
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int x0 = x - spread < 0 ? 0 : x - spread, x1 = x + w + spread > c->width ? c->width : x + w + spread;
    int y0 = y - spread < 0 ? 0 : y - spread, y1 = y + h + spread > c->height ? c->height : y + h + spread;
    for (int j = y0; j < y1; j++) {
        unsigned *row = c->pixels + (size_t)j * (size_t)c->stride;
        /* How far outside the box, or (up to -r) how near its edge inside:
           the shadow goes round the corners as what is drawn on it does. */
        int dy = j < y + r ? y - j : j >= y + h - r ? j - (y + h) + 1 : -r;
        for (int i = x0; i < x1; i++) {
            if (dy <= 0 && i >= x + (dy > -r ? r : 0) && i < x + w - (dy > -r ? r : 0)) { /* (inside: nothing) */
                i = x + w - (dy > -r ? r : 0) - 1;
                continue;
            }
            int dx = i < x + r ? x - i : i >= x + w - r ? i - (x + w) + 1 : -r;
            float d = dx > -r && dy > -r ? root((float)((dx + r) * (dx + r) + (dy + r) * (dy + r))) - (float)r : (float)(dx > dy ? dx : dy);
            if (d < -1) continue; /* (inside the round corner) */
            float left = 1 - (d > 0 ? d : 0) / (float)(spread + 1);
            if (left > 0) row[i] = over(row[i], 0, (unsigned)((float)strength * left * left));
        }
    }
}

/* ---------------------------------------------------------------- icons */

/* Each is a list of shapes on a 64 x 64 square, painted in order, each
   fading from colour a at its top to b at its bottom. */
enum { END, BOX /* x y w h radius */, OVAL /* middle, radii */, POLY /* up to 6 points, ended by a repeat of -1 */, LINE /* from, to, width */,
       RING /* middle, radius, width */, ARC /* RING, then the part left out: a wedge up to this far each side of the top (0..1) */ };

typedef struct {
    int kind;
    unsigned a, b;
    float p[13];
} Shape;

#define WHITE 0xFFFFFF
#define PAPER {BOX, 0xB0000000, 0xB0000000, {13, 6, 41, 55, 3}}, {POLY, 0x8FA0B5, 0x7489A3, {11, 3, 41, 3, 53, 15, 53, 60, 11, 60, -1, -1}}, \
              {POLY, 0xFFFFFF, 0xE8EEF5, {12, 4, 40, 4, 52, 16, 52, 59, 12, 59, -1, -1}}, {POLY, 0xDCE5EF, 0xB3C2D3, {40, 4, 52, 16, 40, 16, -1, -1}}
#define FOLDER_BACK(dark, light) {BOX, 0xB0000000, 0xB0000000, {5, 15, 56, 42, 4}}, {BOX, dark, dark, {5, 9, 26, 16, 4}}, {BOX, dark, dark, {5, 14, 54, 41, 4}}, \
              {BOX, WHITE, 0xE4EAF2, {10, 17, 44, 26, 2}}
#define FOLDER_FRONT(light, dark) {BOX, dark, dark, {4, 23, 56, 34, 4}}, {BOX, light, dark, {5, 24, 54, 32, 3}}, {BOX, 0x90FFFFFF, 0xF0FFFFFF, {6, 25, 52, 9, 3}}
#define FOLDER_SHAPES FOLDER_BACK(0xD89A2B, 0), FOLDER_FRONT(0xFFE08A, 0xF0B540)
#define DISC(top, bottom, edge) {OVAL, 0xA0000000, 0xA0000000, {32, 34, 28, 28}}, {OVAL, edge, edge, {32, 32, 28, 28}}, {OVAL, top, bottom, {32, 32, 26, 26}}
#define TILE(top, bottom, edge) {BOX, 0xA0000000, 0xA0000000, {6, 8, 54, 54, 9}}, {BOX, edge, edge, {5, 5, 54, 54, 9}}, {BOX, top, bottom, {6, 6, 52, 52, 8}}

static const Shape SHAPES[ICON_BUILT_IN][24] = {
    [ICON_NONE] = {{END, 0, 0, {0}}},
    [ICON_RDX] = {{OVAL, 0xC0000000, 0xC0000000, {32, 33, 31, 30}}, {OVAL, 0x9CC9F2, 0x0B2A55, {32, 32, 30, 30}}, {OVAL, 0x3F86D0, 0x0C2F66, {32, 32, 28, 28}},
        {OVAL, 0xFF6BD0FF, 0x406BD0FF, {32, 46, 20, 12}},
        {POLY, 0xBDF3FF, 0x4FC8F2, {32, 12, 49, 21.5f, 32, 31, 15, 21.5f, -1, -1}}, {POLY, 0xFF9CC4, 0xD83A7E, {14, 24, 30.5f, 33.2f, 30.5f, 52, 14, 42.5f, -1, -1}},
        {POLY, 0xFFD777, 0xF29A2E, {50, 24, 33.5f, 33.2f, 33.5f, 52, 50, 42.5f, -1, -1}}, {OVAL, 0x70FFFFFF, 0xF8FFFFFF, {32, 17, 23, 13}}},
    [ICON_TERMINAL] = {{BOX, 0xA0000000, 0xA0000000, {4, 11, 57, 46, 5}}, {BOX, 0xC9D3DF, 0x7F8EA3, {3, 8, 58, 47, 5}}, {BOX, 0x3A4252, 0x10141C, {5, 16, 54, 37, 2}},
        {OVAL, 0xE8604F, 0xE8604F, {9, 12, 1.8f, 1.8f}}, {OVAL, 0xF0B63E, 0xF0B63E, {15, 12, 1.8f, 1.8f}}, {OVAL, 0x55B95F, 0x55B95F, {21, 12, 1.8f, 1.8f}},
        {LINE, 0x7CF29A, 0x7CF29A, {12, 25, 20, 32, 4}}, {LINE, 0x7CF29A, 0x7CF29A, {20, 32, 12, 39, 4}}, {LINE, WHITE, WHITE, {25, 41, 38, 41, 4}},
        {POLY, 0xC0FFFFFF, 0xF0FFFFFF, {5, 16, 59, 16, 59, 22, 5, 38, -1, -1}}},
    [ICON_FILES] = {FOLDER_BACK(0xD89A2B, 0), {BOX, 0x7FB8EE, 0x3E7FC6, {14, 13, 36, 20, 2}}, {BOX, 0xF2F7FC, 0xD5E2F0, {17, 17, 30, 14, 1}}, FOLDER_FRONT(0xFFE08A, 0xF0B540),
        {BOX, 0x5A9BDD, 0x2D6DB5, {19, 44, 26, 17, 4}}, {BOX, 0xD9ECFB, 0xA9D0F0, {23, 47, 18, 9, 2}}},
    [ICON_BROWSER] = {DISC(0x8FD2FA, 0x1E62B8, 0x174C92), {POLY, 0x9BE08A, 0x49A84E, {16, 18, 30, 12, 34, 22, 26, 32, 17, 30, 11, 24, -1}},
        {POLY, 0x7DD070, 0x3E9A48, {36, 30, 50, 26, 55, 34, 48, 47, 40, 50, 37, 40, -1}}, {POLY, 0x7DD070, 0x3E9A48, {20, 40, 28, 42, 27, 52, 21, 50, -1, -1}},
        {RING, 0x90FFFFFF, 0x90FFFFFF, {32, 32, 17, 1.4f}}, {LINE, 0x90FFFFFF, 0x90FFFFFF, {32, 7, 32, 57, 1.4f}}, {LINE, 0x90FFFFFF, 0x90FFFFFF, {7, 32, 57, 32, 1.4f}},
        {OVAL, 0x60FFFFFF, 0xF8FFFFFF, {32, 18, 21, 11}}},
    [ICON_EDITOR] = {PAPER, {BOX, 0x5AA7E8, 0x2F78C2, {12, 4, 28, 7, 0}}, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 24, 46, 24, 2}}, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 31, 44, 31, 2}},
        {LINE, 0x9FB2C8, 0x9FB2C8, {18, 38, 38, 38, 2}}, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 45, 30, 45, 2}}, {LINE, 0x9A5A12, 0x9A5A12, {54, 28, 36, 50, 9}},
        {LINE, 0xFFC94F, 0xF29B21, {54, 28, 38, 47.5f, 7}}, {LINE, 0xF4DDB8, 0xF4DDB8, {37, 49, 34.5f, 52, 5}}, {LINE, 0x2A2F38, 0x2A2F38, {33.5f, 53, 33, 54, 3}},
        {LINE, 0xE66A7A, 0xE66A7A, {56, 25.5f, 57, 24.3f, 7}}},
    [ICON_PAINT] = {{OVAL, 0xA0000000, 0xA0000000, {31, 36, 28, 23}}, {OVAL, 0x9A6632, 0x7A4A1E, {31, 34, 28, 23}}, {OVAL, 0xF3CF9A, 0xD79B58, {31, 33, 27, 22}},
        {OVAL, 0x9A6632, 0x9A6632, {38, 45, 6, 5}}, {OVAL, 0xE8EEF5, 0xCBD6E2, {38, 45.6f, 5, 4}}, {OVAL, 0xF26257, 0xC5352B, {14, 32, 5.5f, 5}}, {OVAL, 0xFFD54D, 0xE8A91D, {22, 21, 5.5f, 5}},
        {OVAL, 0x67CC6B, 0x3B9A45, {35, 18, 5.5f, 5}}, {OVAL, 0x57A9F0, 0x2C6EC0, {19, 44, 5.5f, 5}}, {LINE, 0x6B3F18, 0x6B3F18, {59, 7, 43, 28, 5}},
        {LINE, 0x4A7DC0, 0x2C5594, {58.5f, 7.5f, 45, 25.5f, 3.4f}}, {LINE, 0xC9D3DF, 0xC9D3DF, {45, 25, 42, 29, 5}}, {POLY, 0xB072D8, 0x7B3FB0, {45, 32, 39, 28, 32, 37, 40, 36, -1, -1}}},
    [ICON_CALCULATOR] = {{BOX, 0xA0000000, 0xA0000000, {12, 6, 43, 56, 5}}, {BOX, 0x6B7A90, 0x3A465A, {11, 3, 42, 57, 5}}, {BOX, 0xA9B7CA, 0x5F6F87, {12, 4, 40, 55, 4}},
        {BOX, 0xD9F2D0, 0xA6D59B, {16, 9, 32, 12, 2}}, {LINE, 0x2F5A33, 0x2F5A33, {40, 12, 40, 18, 2.4f}}, {LINE, 0x2F5A33, 0x2F5A33, {45, 12, 45, 18, 2.4f}},
        {BOX, WHITE, 0xD5DDE8, {16, 26, 8, 7, 2}}, {BOX, WHITE, 0xD5DDE8, {28, 26, 8, 7, 2}}, {BOX, 0xFFC163, 0xEE8A20, {40, 26, 8, 7, 2}}, {BOX, WHITE, 0xD5DDE8, {16, 36, 8, 7, 2}},
        {BOX, WHITE, 0xD5DDE8, {28, 36, 8, 7, 2}}, {BOX, 0xFFC163, 0xEE8A20, {40, 36, 8, 7, 2}}, {BOX, WHITE, 0xD5DDE8, {16, 46, 20, 7, 2}}, {BOX, 0x79B8F5, 0x2E74C4, {40, 46, 8, 7, 2}}},
    [ICON_MINES] = {TILE(0xD6E6F6, 0x8FB2D6, 0x5B7FA6), {LINE, 0x20262F, 0x20262F, {32, 14, 32, 52, 4}}, {LINE, 0x20262F, 0x20262F, {13, 33, 51, 33, 4}},
        {LINE, 0x20262F, 0x20262F, {18.5f, 19.5f, 45.5f, 46.5f, 4}}, {LINE, 0x20262F, 0x20262F, {45.5f, 19.5f, 18.5f, 46.5f, 4}}, {OVAL, 0x596475, 0x0E1116, {32, 33, 14, 14}},
        {OVAL, 0x40FFFFFF, 0xC0FFFFFF, {27, 27.5f, 4.5f, 4}}, {OVAL, 0xFF6B55, 0xD42A1C, {36, 37, 3, 3}}},
    [ICON_MONITOR] = {{BOX, 0xA0000000, 0xA0000000, {4, 9, 57, 40, 4}}, {BOX, 0xDCE4ED, 0x8493A8, {3, 6, 58, 41, 4}}, {BOX, 0x123B2A, 0x071A13, {6, 9, 52, 34, 2}},
        {LINE, 0x80337A55, 0x80337A55, {6, 20, 58, 20, 1}}, {LINE, 0x80337A55, 0x80337A55, {6, 31, 58, 31, 1}}, {LINE, 0x80337A55, 0x80337A55, {23, 9, 23, 43, 1}},
        {LINE, 0x80337A55, 0x80337A55, {41, 9, 41, 43, 1}}, {LINE, 0x7CF29A, 0x7CF29A, {8, 34, 18, 32, 2.6f}}, {LINE, 0x7CF29A, 0x7CF29A, {18, 32, 26, 16, 2.6f}},
        {LINE, 0x7CF29A, 0x7CF29A, {26, 16, 34, 36, 2.6f}}, {LINE, 0x7CF29A, 0x7CF29A, {34, 36, 42, 24, 2.6f}}, {LINE, 0x7CF29A, 0x7CF29A, {42, 24, 56, 28, 2.6f}},
        {BOX, 0xA9B7CA, 0x76869C, {26, 47, 12, 7, 0}}, {BOX, 0xDCE4ED, 0x8493A8, {17, 53, 30, 5, 2}}},
    [ICON_CONTROL] = {{BOX, 0xA0000000, 0xA0000000, {4, 9, 57, 46, 5}}, {BOX, 0x5E8FC6, 0x2C5A93, {3, 6, 58, 47, 5}}, {BOX, 0xD9EAFB, 0x9CC5EC, {5, 8, 54, 43, 3}},
        {LINE, WHITE, WHITE, {13, 18, 33, 18, 4}}, {LINE, WHITE, WHITE, {13, 29, 27, 29, 4}}, {LINE, WHITE, WHITE, {13, 40, 24, 40, 4}}, {OVAL, 0x5FC26A, 0x34913F, {26, 18, 4.5f, 4.5f}},
        {OVAL, 0xFFC163, 0xEE8A20, {17, 29, 4.5f, 4.5f}}, {OVAL, 0xF27A6B, 0xCB3A2B, {21, 40, 4.5f, 4.5f}}, {LINE, 0x4B5A70, 0x4B5A70, {43, 25, 43, 57, 8}},
        {LINE, 0x4B5A70, 0x4B5A70, {27, 41, 59, 41, 8}}, {LINE, 0x4B5A70, 0x4B5A70, {31.7f, 29.7f, 54.3f, 52.3f, 8}}, {LINE, 0x4B5A70, 0x4B5A70, {54.3f, 29.7f, 31.7f, 52.3f, 8}},
        {OVAL, 0xB9C5D4, 0x6F8098, {43, 41, 13.5f, 13.5f}}, {OVAL, 0xF1F5FA, 0xD4DEE9, {43, 41, 5.5f, 5.5f}}},
    [ICON_PROGRAM] = {{BOX, 0xA0000000, 0xA0000000, {6, 10, 54, 46, 4}}, {BOX, 0x4B7FB8, 0x2C5A93, {5, 7, 54, 46, 4}}, {BOX, 0x7FB8EE, 0x3E7FC6, {6, 8, 52, 9, 3}},
        {BOX, WHITE, 0xE4ECF5, {7, 18, 50, 33, 2}}, {BOX, 0xF27A6B, 0xCB3A2B, {49, 10, 6, 5, 1}}, {BOX, 0x7FB8EE, 0x3E7FC6, {12, 23, 16, 11, 2}}, {BOX, 0x8FD48A, 0x4AA652, {12, 37, 16, 9, 2}},
        {LINE, 0x9FB2C8, 0x9FB2C8, {34, 26, 51, 26, 2.4f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {34, 33, 48, 33, 2.4f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {34, 40, 51, 40, 2.4f}}},
    [ICON_CONSOLE] = {{BOX, 0xA0000000, 0xA0000000, {6, 10, 54, 46, 4}}, {BOX, 0x8E9DB2, 0x5D6B80, {5, 7, 54, 46, 4}}, {BOX, 0x3A4252, 0x161B24, {7, 15, 50, 36, 2}},
        {LINE, 0xD5DEE9, 0xD5DEE9, {13, 24, 19, 29, 3}}, {LINE, 0xD5DEE9, 0xD5DEE9, {19, 29, 13, 34, 3}}, {LINE, 0xD5DEE9, 0xD5DEE9, {23, 36, 33, 36, 3}}},
    [ICON_FOLDER] = {FOLDER_SHAPES},
    [ICON_DOCUMENTS] = {FOLDER_BACK(0xD89A2B, 0), {LINE, 0x8FA8C6, 0x8FA8C6, {16, 20, 46, 20, 2}}, FOLDER_FRONT(0xFFE08A, 0xF0B540), {BOX, 0x7A8CA3, 0x7A8CA3, {33, 30, 24, 30, 2}},
        {BOX, WHITE, 0xE4ECF5, {34, 31, 22, 28, 1}}, {LINE, 0x5A9BDD, 0x5A9BDD, {38, 38, 52, 38, 2.2f}}, {LINE, 0x5A9BDD, 0x5A9BDD, {38, 44, 52, 44, 2.2f}}, {LINE, 0x5A9BDD, 0x5A9BDD, {38, 50, 47, 50, 2.2f}}},
    [ICON_PICTURES] = {FOLDER_SHAPES, {BOX, 0x7A8CA3, 0x7A8CA3, {25, 33, 34, 26, 2}}, {BOX, WHITE, WHITE, {26, 34, 32, 24, 1}}, {BOX, 0x9AD4FA, 0xD8F0FF, {28, 36, 28, 20, 0}},
        {OVAL, 0xFFE27A, 0xFFC43A, {49, 41, 3, 3}}, {POLY, 0x6FC46A, 0x3B9A45, {28, 56, 38, 42, 48, 56, -1, -1}}, {POLY, 0x55AE5A, 0x2F8740, {42, 56, 49, 47, 56, 54, 56, 56, -1, -1}}},
    [ICON_MUSIC] = {FOLDER_SHAPES, {LINE, 0x2C5A93, 0x2C5A93, {38, 34, 38, 53, 3.4f}}, {LINE, 0x2C5A93, 0x2C5A93, {55, 30, 55, 49, 3.4f}}, {LINE, 0x2C5A93, 0x2C5A93, {38, 34.5f, 55, 30.5f, 6}},
        {OVAL, 0x5A9BDD, 0x2C5A93, {34, 54, 6, 4.5f}}, {OVAL, 0x5A9BDD, 0x2C5A93, {51, 50, 6, 4.5f}}},
    [ICON_DOWNLOADS] = {FOLDER_SHAPES, {OVAL, 0x2B7D36, 0x2B7D36, {45, 45, 15, 15}}, {OVAL, 0x86DB80, 0x3FA24A, {45, 45, 14, 14}}, {LINE, WHITE, WHITE, {45, 37, 45, 48, 5}},
        {POLY, WHITE, WHITE, {36.5f, 45, 53.5f, 45, 45, 54, -1, -1}}},
    [ICON_COMPUTER] = {{BOX, 0xA0000000, 0xA0000000, {4, 9, 57, 40, 4}}, {BOX, 0xDCE4ED, 0x8493A8, {3, 6, 58, 41, 4}}, {BOX, 0x7CC3F5, 0x1D5AA8, {6, 9, 52, 34, 2}},
        {POLY, 0xA0FFFFFF, 0xE8FFFFFF, {6, 9, 44, 9, 24, 43, 6, 43, -1, -1}}, {BOX, 0xA9B7CA, 0x76869C, {26, 47, 12, 7, 0}}, {BOX, 0xDCE4ED, 0x8493A8, {16, 53, 32, 5, 2}}},
#define CAN {POLY, 0xA0000000, 0xA0000000, {13, 18, 53, 18, 48, 62, 18, 62, -1, -1}}, {POLY, 0x7E8EA3, 0x5D6B80, {11, 16, 53, 16, 48, 60, 16, 60, -1, -1}}, \
            {POLY, 0xE6F0F8, 0xAFC1D3, {13, 18, 51, 18, 46.5f, 58.5f, 17.5f, 58.5f, -1, -1}}, {LINE, 0x8CA0B6, 0x8CA0B6, {23, 25, 25, 52, 2.4f}}, {LINE, 0x8CA0B6, 0x8CA0B6, {32, 25, 32, 52, 2.4f}}, \
            {LINE, 0x8CA0B6, 0x8CA0B6, {41, 25, 39, 52, 2.4f}}
#define CAN_RIM {BOX, 0x7E8EA3, 0x5D6B80, {8, 11, 48, 8, 4}}, {BOX, 0xF4F8FC, 0xBCCBDA, {9, 12, 46, 6, 3}}
    [ICON_TRASH] = {CAN, CAN_RIM, {BOX, 0x7E8EA3, 0x7E8EA3, {25, 6, 14, 6, 2}}, {BOX, 0xE6F0F8, 0xBCCBDA, {27, 8, 10, 4, 1}}},
    [ICON_TRASH_FULL] = {{POLY, 0xFFFFFF, 0xD5E0EC, {16, 14, 20, 4, 32, 7, 33, 16, -1, -1}}, {POLY, 0xFFE9A8, 0xF0C25A, {30, 15, 34, 3, 48, 6, 47, 16, -1, -1}}, CAN, CAN_RIM},
    [ICON_FILE] = {PAPER},
    [ICON_TEXT] = {PAPER, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 17, 34, 17, 2.2f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 25, 46, 25, 2.2f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 33, 44, 33, 2.2f}},
        {LINE, 0x9FB2C8, 0x9FB2C8, {18, 41, 46, 41, 2.2f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 49, 36, 49, 2.2f}}},
    [ICON_PDF] = {PAPER, {BOX, 0xE2473C, 0xB3261E, {8, 30, 42, 20, 3}}, {LINE, WHITE, WHITE, {14, 35, 14, 45, 2.4f}}, {LINE, WHITE, WHITE, {14, 35, 19, 36.5f, 2.4f}}, {LINE, WHITE, WHITE, {19, 39, 14, 40.5f, 2.4f}},
        {LINE, WHITE, WHITE, {25, 35, 25, 45, 2.4f}}, {LINE, WHITE, WHITE, {25, 35, 31, 38, 2.4f}}, {LINE, WHITE, WHITE, {31, 38, 31, 42, 2.4f}}, {LINE, WHITE, WHITE, {31, 42, 25, 45, 2.4f}},
        {LINE, WHITE, WHITE, {38, 35, 38, 45, 2.4f}}, {LINE, WHITE, WHITE, {38, 35, 44, 35, 2.4f}}, {LINE, WHITE, WHITE, {38, 40, 43, 40, 2.4f}}},
    [ICON_WRITER] = {PAPER, {BOX, 0x3F7FCC, 0x1F4E86, {8, 24, 42, 28, 3}}, {LINE, WHITE, WHITE, {14, 30, 19, 46, 2.4f}}, {LINE, WHITE, WHITE, {19, 46, 29, 32, 2.4f}}, {LINE, WHITE, WHITE, {29, 32, 39, 46, 2.4f}}, {LINE, WHITE, WHITE, {39, 46, 44, 30, 2.4f}}},
    [ICON_TABLE] = {PAPER, {BOX, 0x3E9A57, 0x1F6B38, {8, 24, 42, 28, 3}}, {LINE, WHITE, WHITE, {8, 33, 50, 33, 1.8f}}, {LINE, WHITE, WHITE, {8, 42.5f, 50, 42.5f, 1.8f}}, {LINE, WHITE, WHITE, {22, 24, 22, 52, 1.8f}}, {LINE, WHITE, WHITE, {36, 24, 36, 52, 1.8f}}},
    [ICON_MICROPHONE] = {{BOX, 0xF2F6FA, 0xC3D0DE, {24, 5, 16, 32, 8}}, {BOX, 0x8FA2B9, 0x5D7089, {26, 7, 12, 28, 6}}, {LINE, 0xDCE5EF, 0xDCE5EF, {28, 15, 36, 15, 2}}, {LINE, 0xDCE5EF, 0xDCE5EF, {28, 21, 36, 21, 2}},
        {LINE, 0xDCE5EF, 0xDCE5EF, {28, 27, 36, 27, 2}}, {LINE, 0x4C5F78, 0x4C5F78, {17, 27, 19, 37, 3.4f}}, {LINE, 0x4C5F78, 0x4C5F78, {19, 37, 27, 44, 3.4f}}, {LINE, 0x4C5F78, 0x4C5F78, {27, 44, 37, 44, 3.4f}},
        {LINE, 0x4C5F78, 0x4C5F78, {37, 44, 45, 37, 3.4f}}, {LINE, 0x4C5F78, 0x4C5F78, {45, 37, 47, 27, 3.4f}}, {LINE, 0x4C5F78, 0x4C5F78, {32, 44, 32, 54, 3.4f}}, {BOX, 0x6D819B, 0x43566E, {19, 53, 26, 6, 3}}},
    [ICON_CODE] = {PAPER, {LINE, 0x2E74C4, 0x2E74C4, {25, 27, 18, 35, 3.6f}}, {LINE, 0x2E74C4, 0x2E74C4, {18, 35, 25, 43, 3.6f}}, {LINE, 0x2E74C4, 0x2E74C4, {39, 27, 46, 35, 3.6f}},
        {LINE, 0x2E74C4, 0x2E74C4, {46, 35, 39, 43, 3.6f}}, {LINE, 0xEE8A20, 0xEE8A20, {35, 24, 29, 46, 3.2f}}},
    [ICON_SCRIPT] = {PAPER, {BOX, 0x3A4252, 0x161B24, {16, 24, 32, 24, 3}}, {LINE, 0x7CF29A, 0x7CF29A, {21, 30, 26, 35, 3}}, {LINE, 0x7CF29A, 0x7CF29A, {26, 35, 21, 40, 3}}, {LINE, WHITE, WHITE, {30, 42, 40, 42, 3}}},
    [ICON_PICTURE] = {{BOX, 0xA0000000, 0xA0000000, {5, 11, 56, 45, 3}}, {BOX, 0x8FA0B5, 0x7489A3, {4, 8, 56, 45, 3}}, {BOX, WHITE, 0xF1F5FA, {5, 9, 54, 43, 2}}, {BOX, 0x7CC3F5, 0xD8F0FF, {9, 13, 46, 35, 0}},
        {OVAL, 0xFFE98A, 0xFFC43A, {44, 22, 5, 5}}, {POLY, 0x7FD07A, 0x3B9A45, {9, 48, 24, 24, 40, 48, -1, -1}}, {POLY, 0x55AE5A, 0x2F8740, {30, 48, 43, 33, 55, 44, 55, 48, -1, -1}}},
    [ICON_WEB] = {PAPER, {OVAL, 0x174C92, 0x174C92, {32, 36, 15, 15}}, {OVAL, 0x8FD2FA, 0x1E62B8, {32, 36, 14, 14}}, {POLY, 0x9BE08A, 0x49A84E, {22, 30, 32, 25, 34, 33, 25, 39, -1, -1}},
        {POLY, 0x7DD070, 0x3E9A48, {34, 38, 44, 35, 42, 44, 35, 48, -1, -1}}},
    [ICON_SOUND] = {PAPER, {LINE, 0xC2417A, 0xC2417A, {26, 26, 26, 46, 3.4f}}, {LINE, 0xC2417A, 0xC2417A, {42, 22, 42, 42, 3.4f}}, {LINE, 0xC2417A, 0xC2417A, {26, 26.5f, 42, 22.5f, 6}},
        {OVAL, 0xF07FAE, 0xC2417A, {22, 47, 6, 4.5f}}, {OVAL, 0xF07FAE, 0xC2417A, {38, 43, 6, 4.5f}}},
    [ICON_VIDEO] = {{BOX, 0xA0000000, 0xA0000000, {5, 12, 56, 43, 3}}, {BOX, 0x4A5567, 0x20262F, {4, 9, 56, 43, 3}}, {BOX, 0x8FC4F2, 0x2C5A93, {13, 12, 38, 37, 1}}, {BOX, WHITE, WHITE, {6, 13, 5, 5, 1}},
        {BOX, WHITE, WHITE, {6, 23, 5, 5, 1}}, {BOX, WHITE, WHITE, {6, 33, 5, 5, 1}}, {BOX, WHITE, WHITE, {6, 43, 5, 5, 1}}, {BOX, WHITE, WHITE, {53, 13, 5, 5, 1}}, {BOX, WHITE, WHITE, {53, 23, 5, 5, 1}},
        {BOX, WHITE, WHITE, {53, 33, 5, 5, 1}}, {BOX, WHITE, WHITE, {53, 43, 5, 5, 1}}, {POLY, WHITE, 0xDCE8F4, {26, 20, 43, 30.5f, 26, 41, -1, -1}}},
    [ICON_FONT] = {PAPER, {LINE, 0x2C5A93, 0x2C5A93, {20, 49, 32, 20, 4.4f}}, {LINE, 0x2C5A93, 0x2C5A93, {32, 20, 44, 49, 4.4f}}, {LINE, 0x2C5A93, 0x2C5A93, {25, 39, 39, 39, 4}}},
    [ICON_SETTINGS_FILE] = {PAPER, {LINE, 0x6F8098, 0x6F8098, {32, 23, 32, 49, 6}}, {LINE, 0x6F8098, 0x6F8098, {19, 36, 45, 36, 6}}, {LINE, 0x6F8098, 0x6F8098, {22.8f, 26.8f, 41.2f, 45.2f, 6}},
        {LINE, 0x6F8098, 0x6F8098, {41.2f, 26.8f, 22.8f, 45.2f, 6}}, {OVAL, 0xA9B7CA, 0x6F8098, {32, 36, 11, 11}}, {OVAL, WHITE, WHITE, {32, 36, 4.5f, 4.5f}}},
    [ICON_CERTIFICATE] = {PAPER, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 22, 46, 22, 2.2f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {18, 29, 40, 29, 2.2f}}, {POLY, 0xD8483A, 0xB02C20, {33, 44, 45, 44, 45, 57, 39, 52, 33, 57, -1, -1}},
        {OVAL, 0xFFDF7E, 0xE8A021, {39, 41, 8.5f, 8.5f}}, {OVAL, 0xFFF2C4, 0xFFD25A, {39, 41, 4.5f, 4.5f}}},
    [ICON_USER] = {{BOX, 0xF4F8FC, 0x9FB4CC, {2, 2, 60, 60, 7}}, {BOX, 0x9AD0F5, 0x2A6DB8, {5, 5, 54, 54, 4}}, {OVAL, 0xF8FBFF, 0xDCE8F4, {32, 53, 20, 10}}, {BOX, 0xE6EFF8, 0xC5D8EC, {12, 53, 40, 6, 0}},
        {OVAL, 0xFFFFFF, 0xD3E2F1, {32, 27, 12, 13.5f}}, {BOX, 0xA9BDD4, 0x9FB4CC, {5, 59, 54, 2.5f, 0}}},
    [ICON_CHESS] = {TILE(0xF6E7CC, 0xE3C79C, 0x6B4A2B), {BOX, 0xB58A63, 0x966C48, {32, 6, 26, 26, 4}}, {BOX, 0xB58A63, 0x966C48, {6, 32, 26, 26, 4}},
        {OVAL, 0x3A4048, 0x15181C, {32, 19, 8, 8}}, {POLY, 0x3A4048, 0x15181C, {28, 25, 36, 25, 41, 45, 23, 45, -1, -1}}, {BOX, 0x3A4048, 0x15181C, {24, 25, 16, 4, 2}}, {BOX, 0x3A4048, 0x15181C, {18, 44, 28, 8, 3}}, {OVAL, 0x90FFFFFF, 0xE0FFFFFF, {30, 16, 3, 3}}},
    [ICON_SNAKE] = {TILE(0x2F6B45, 0x15402A, 0x0C2A1A), {LINE, 0x9BE07A, 0x55B34A, {14, 46, 44, 46, 8}}, {LINE, 0x9BE07A, 0x55B34A, {44, 46, 44, 32, 8}}, {LINE, 0x9BE07A, 0x55B34A, {44, 32, 20, 32, 8}}, {LINE, 0x9BE07A, 0x55B34A, {20, 32, 20, 19, 8}}, {LINE, 0x9BE07A, 0x55B34A, {20, 19, 32, 19, 8}},
        {OVAL, 0xB8F09A, 0x6CC45A, {34, 19, 6.5f, 6.5f}}, {OVAL, 0x10261A, 0x10261A, {35, 17, 1.6f, 1.6f}}, {OVAL, 0xF26A5A, 0xC22E22, {48, 19, 4.5f, 4.5f}}},
    [ICON_2048] = {TILE(0xCDBFAE, 0xB3A392, 0x7A6B5A), {BOX, 0xF0E6DA, 0xE4D8C8, {10, 10, 21, 21, 4}}, {BOX, 0xF5B27C, 0xE99455, {33, 10, 21, 21, 4}}, {BOX, 0xF5C95E, 0xEBB332, {10, 33, 21, 21, 4}}, {BOX, 0xF27A5E, 0xD9512F, {33, 33, 21, 21, 4}},
        {LINE, WHITE, WHITE, {39, 38, 48, 38, 2.4f}}, {LINE, WHITE, WHITE, {48, 38, 48, 43, 2.4f}}, {LINE, WHITE, WHITE, {48, 43, 39, 43, 2.4f}}, {LINE, WHITE, WHITE, {39, 43, 39, 49, 2.4f}}, {LINE, WHITE, WHITE, {39, 49, 48, 49, 2.4f}}},
    [ICON_FREECELL] = {{BOX, 0xA0000000, 0xA0000000, {8, 8, 36, 50, 5}}, {BOX, 0x5FBF7E, 0x1F7A41, {5, 5, 36, 50, 5}}, {BOX, 0x90FFFFFF, 0xB0FFFFFF, {9, 9, 28, 42, 3}}, {BOX, 0xA0000000, 0xA0000000, {23, 14, 36, 48, 5}}, {BOX, WHITE, 0xE8EEF5, {21, 12, 36, 48, 5}},
        {POLY, 0xE24A3C, 0xB82218, {39, 22, 49, 36, 39, 50, 29, 36, -1, -1}}},
    [ICON_PHOTOS] = {{BOX, 0xA0000000, 0xA0000000, {17, 9, 40, 34, 3}}, {BOX, WHITE, 0xE2E8F0, {15, 6, 40, 34, 3}}, {BOX, 0xF7C873, 0xE58A3C, {18, 9, 34, 28, 1}}, {BOX, 0xA0000000, 0xA0000000, {9, 22, 42, 37, 3}}, {BOX, WHITE, 0xE8EDF4, {7, 19, 42, 37, 3}}, {BOX, 0x7CC4F2, 0xCDEBFB, {10, 22, 36, 28, 1}},
        {OVAL, 0xFFE27A, 0xF7B531, {38, 29, 4, 4}}, {POLY, 0x4E9A56, 0x2C6B3A, {10, 50, 22, 33, 34, 50, -1, -1}}, {POLY, 0x6DBB6A, 0x3E8848, {24, 50, 34, 39, 46, 50, -1, -1}}},
    [ICON_CARDS] = {{BOX, 0xA0000000, 0xA0000000, {10, 9, 34, 48, 5}}, {BOX, 0x5AA6E8, 0x1D4F91, {7, 6, 34, 48, 5}}, {BOX, 0x90FFFFFF, 0xB0FFFFFF, {11, 10, 26, 40, 3}},
        {BOX, 0x8A98AA, 0x8A98AA, {22, 12, 36, 48, 5}}, {BOX, WHITE, 0xEEF2F7, {23, 13, 34, 46, 4}}, {POLY, 0xE24B3B, 0xB3261A, {40, 22, 50, 36, 40, 50, 30, 36, -1, -1}}},
    [ICON_BLOCKS] = {{BOX, 0x24456E, 0x0B1A2E, {4, 4, 56, 56, 7}}, {BOX, 0x7CCBF2, 0x2A8FC4, {24, 9, 15, 15, 3}}, {BOX, 0x7CCBF2, 0x2A8FC4, {24, 25, 15, 15, 3}}, {BOX, 0x7CCBF2, 0x2A8FC4, {40, 25, 15, 15, 3}},
        {BOX, 0xF5CF62, 0xD29A14, {8, 41, 15, 15, 3}}, {BOX, 0xF08078, 0xC0322B, {24, 41, 15, 15, 3}}, {BOX, 0xF08078, 0xC0322B, {40, 41, 15, 15, 3}}},
    [ICON_NOTES] = {{BOX, 0xA0000000, 0xA0000000, {12, 8, 46, 52, 3}}, {BOX, 0xE8C64A, 0xC79A1E, {8, 5, 46, 52, 3}}, {BOX, 0xFFF8CC, 0xF9E68C, {9, 6, 44, 50, 2}}, {BOX, 0xF3DA6C, 0xE9C84A, {9, 6, 44, 10, 2}},
        {BOX, 0x9C8430, 0x9C8430, {15, 23, 8, 8, 2}}, {BOX, 0xFFFBE4, 0xFFFBE4, {16.5f, 24.5f, 5, 5, 1}}, {LINE, 0x2FA85A, 0x1F7A3E, {17, 26, 20, 30, 2.6f}}, {LINE, 0x2FA85A, 0x1F7A3E, {20, 30, 26, 20, 2.6f}},
        {LINE, 0x9C8430, 0x9C8430, {29, 27, 46, 27, 2.4f}}, {BOX, 0x9C8430, 0x9C8430, {15, 39, 8, 8, 2}}, {BOX, 0xFFFBE4, 0xFFFBE4, {16.5f, 40.5f, 5, 5, 1}}, {LINE, 0x9C8430, 0x9C8430, {29, 43, 42, 43, 2.4f}}},
    [ICON_CALENDAR] = {{BOX, 0xA0000000, 0xA0000000, {7, 11, 54, 50, 5}}, {BOX, 0x9FB2C8, 0x6F8098, {5, 9, 54, 50, 5}}, {BOX, WHITE, 0xE4ECF5, {6, 10, 52, 48, 4}}, {BOX, 0xEE6A5A, 0xC23B2A, {6, 10, 52, 13, 4}},
        {BOX, 0x51657F, 0x24344D, {17, 4, 5, 12, 2}}, {BOX, 0x51657F, 0x24344D, {42, 4, 5, 12, 2}}, {BOX, 0xB9C7D8, 0xB9C7D8, {13, 29, 9, 7, 1}}, {BOX, 0xB9C7D8, 0xB9C7D8, {27, 29, 9, 7, 1}}, {BOX, 0xB9C7D8, 0xB9C7D8, {41, 29, 9, 7, 1}},
        {BOX, 0xB9C7D8, 0xB9C7D8, {13, 41, 9, 7, 1}}, {BOX, 0x5AA6E8, 0x1D4F91, {26, 40, 11, 9, 1}}, {BOX, 0xB9C7D8, 0xB9C7D8, {41, 41, 9, 7, 1}}},
    [ICON_CONTACTS] = {{BOX, 0xA0000000, 0xA0000000, {11, 7, 46, 54, 4}}, {BOX, 0x4F86C2, 0x1F4F8A, {9, 4, 46, 54, 4}}, {BOX, 0x24456E, 0x142A48, {9, 4, 8, 54, 3}}, {BOX, 0xF8FBFF, 0xDCE8F4, {21, 11, 28, 40, 3}},
        {OVAL, 0x7FA6CC, 0x4F7CA8, {35, 24, 6.5f, 7}}, {OVAL, 0x7FA6CC, 0x4F7CA8, {35, 41, 11, 7}}, {BOX, 0xF1F6FB, 0xE6EEF7, {23, 42, 24, 8, 0}},
        {BOX, 0xD9E3EE, 0x9FB2C8, {5, 12, 8, 4, 2}}, {BOX, 0xD9E3EE, 0x9FB2C8, {5, 29, 8, 4, 2}}, {BOX, 0xD9E3EE, 0x9FB2C8, {5, 46, 8, 4, 2}}},
    [ICON_DOOM] = {{BOX, 0xA0000000, 0xA0000000, {5, 6, 56, 56, 8}}, {BOX, 0x6E1A10, 0x2A0A06, {4, 4, 56, 56, 8}}, {BOX, 0xD2452A, 0x6E1A10, {6, 6, 52, 52, 6}},
        {POLY, 0xF7E3C0, 0xC79A5E, {17, 27, 11, 11, 27, 20, -1, -1}}, {POLY, 0xF7E3C0, 0xC79A5E, {47, 27, 53, 11, 37, 20, -1, -1}}, {OVAL, 0x8A5A3A, 0x4A2A18, {32, 34, 18, 19}}, {OVAL, 0xB8794E, 0x6B3F26, {32, 33, 16, 16}},
        {POLY, 0xFFE46A, 0xFF9A1E, {19, 28, 30, 33, 22, 35, -1, -1}}, {POLY, 0xFFE46A, 0xFF9A1E, {45, 28, 34, 33, 42, 35, -1, -1}}, {BOX, 0x2A0A06, 0x2A0A06, {22, 41, 20, 7, 3}},
        {POLY, WHITE, 0xE8DCC8, {24, 41, 28, 41, 26, 46, -1, -1}}, {POLY, WHITE, 0xE8DCC8, {36, 41, 40, 41, 38, 46, -1, -1}}},
    [ICON_SEARCH] = {{LINE, 0x5C6B80, 0x5C6B80, {40, 40, 55, 55, 9}}, {RING, 0x5C6B80, 0x5C6B80, {27, 27, 17, 6}}, {OVAL, 0xB0BFE3FB, 0xB0BFE3FB, {27, 27, 14, 14}}},
    [ICON_POWER] = {DISC(0xF58A76, 0xC02B1B, 0x8E1E12), {ARC, WHITE, WHITE, {32, 34, 13, 5, 0.45f}}, {LINE, WHITE, WHITE, {32, 16, 32, 31, 5}}, {OVAL, 0x80FFFFFF, 0xF8FFFFFF, {32, 19, 21, 11}}},
    [ICON_LOCK] = {{RING, 0x7E8EA3, 0x7E8EA3, {32, 24, 12, 6}}, {BOX, 0x7E8EA3, 0x7E8EA3, {17, 24, 6, 10, 0}}, {BOX, 0x7E8EA3, 0x7E8EA3, {41, 24, 6, 10, 0}}, {BOX, 0xB87A14, 0xB87A14, {12, 30, 40, 29, 4}},
        {BOX, 0xFFDF7E, 0xEAA326, {13, 31, 38, 27, 3}}, {OVAL, 0x7A4E0C, 0x7A4E0C, {32, 41, 4, 4}}, {LINE, 0x7A4E0C, 0x7A4E0C, {32, 42, 32, 50, 4}}},
    [ICON_LOG_OUT] = {{BOX, 0x4B7FB8, 0x2C5A93, {8, 6, 30, 52, 3}}, {BOX, 0xD9EAFB, 0x9CC5EC, {11, 9, 24, 46, 1}}, {LINE, 0x2B7D36, 0x2B7D36, {24, 32, 45, 32, 10}}, {POLY, 0x2B7D36, 0x2B7D36, {42, 19, 60, 32, 42, 45, -1, -1}},
        {LINE, 0x86DB80, 0x3FA24A, {25, 32, 45, 32, 6.5f}}, {POLY, 0x86DB80, 0x3FA24A, {44, 23, 57, 32, 44, 41, -1, -1}}},
    [ICON_RESTART] = {DISC(0x9BE08A, 0x3B9A45, 0x24702D), {ARC, WHITE, WHITE, {32, 33, 13, 5, 0.55f}}, {POLY, WHITE, WHITE, {37, 12, 52, 20, 38, 29, -1, -1}}, {OVAL, 0x90FFFFFF, 0xF8FFFFFF, {32, 19, 21, 11}}},
    [ICON_HELP] = {DISC(0x8FC9F7, 0x1E62B8, 0x174C92), {ARC, WHITE, WHITE, {32, 25, 8, 5, -0.4f}}, {LINE, WHITE, WHITE, {38, 30.5f, 32, 36, 5}}, {LINE, WHITE, WHITE, {32, 35, 32, 39, 5}}, {OVAL, WHITE, WHITE, {32, 47, 3.2f, 3.2f}},
        {OVAL, 0x90FFFFFF, 0xF8FFFFFF, {32, 19, 21, 11}}},
    [ICON_INFO] = {DISC(0x8FC9F7, 0x1E62B8, 0x174C92), {OVAL, WHITE, WHITE, {32, 18, 4, 4}}, {LINE, WHITE, WHITE, {32, 29, 32, 46, 7}}, {OVAL, 0x90FFFFFF, 0xF8FFFFFF, {32, 19, 21, 11}}},
    [ICON_WARNING] = {{POLY, 0xA0000000, 0xA0000000, {32, 8, 61, 59, 5, 59, -1, -1}}, {POLY, 0xB87A14, 0xB87A14, {32, 4, 61, 57, 3, 57, -1, -1}}, {POLY, 0xFFE98A, 0xF2AE22, {32, 8, 57.5f, 55, 6.5f, 55, -1, -1}},
        {LINE, 0x3A2A08, 0x3A2A08, {32, 24, 32, 39, 6}}, {OVAL, 0x3A2A08, 0x3A2A08, {32, 48, 3.4f, 3.4f}}},
    [ICON_LOG] = {PAPER, {OVAL, 0x3FA24A, 0x3FA24A, {19, 22, 2.6f, 2.6f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {25, 22, 46, 22, 2.2f}}, {OVAL, 0x3FA24A, 0x3FA24A, {19, 32, 2.6f, 2.6f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {25, 32, 42, 32, 2.2f}},
        {OVAL, 0xEE8A20, 0xEE8A20, {19, 42, 2.6f, 2.6f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {25, 42, 46, 42, 2.2f}}, {OVAL, 0xD8483A, 0xD8483A, {19, 52, 2.6f, 2.6f}}, {LINE, 0x9FB2C8, 0x9FB2C8, {25, 52, 38, 52, 2.2f}}},
    [ICON_NETWORK] = {{BOX, 0xA0000000, 0xA0000000, {7, 6, 38, 30, 3}}, {BOX, 0xDCE4ED, 0x8493A8, {5, 4, 38, 29, 3}}, {BOX, 0x7CC3F5, 0x1D5AA8, {8, 7, 32, 23, 1}}, {BOX, 0xA9B7CA, 0x76869C, {19, 33, 10, 5, 0}},
        {BOX, 0xDCE4ED, 0x8493A8, {13, 37, 22, 4, 1}}, {OVAL, 0xA0000000, 0xA0000000, {45, 46, 17, 16}}, {OVAL, 0x174C92, 0x174C92, {44, 44, 17, 17}}, {OVAL, 0x9AD9FC, 0x1E62B8, {44, 44, 16, 16}},
        {POLY, 0x9BE08A, 0x49A84E, {32, 38, 43, 31, 47, 39, 36, 46, -1, -1}}, {POLY, 0x7DD070, 0x3E9A48, {46, 46, 57, 42, 55, 52, 47, 57, -1, -1}}},
    [ICON_CHIP] = {{LINE, 0xC9A24A, 0xC9A24A, {8, 20, 56, 20, 4}}, {LINE, 0xC9A24A, 0xC9A24A, {8, 32, 56, 32, 4}}, {LINE, 0xC9A24A, 0xC9A24A, {8, 44, 56, 44, 4}}, {LINE, 0xC9A24A, 0xC9A24A, {20, 8, 20, 56, 4}},
        {LINE, 0xC9A24A, 0xC9A24A, {32, 8, 32, 56, 4}}, {LINE, 0xC9A24A, 0xC9A24A, {44, 8, 44, 56, 4}}, {BOX, 0x1E4D2B, 0x1E4D2B, {13, 13, 38, 38, 4}}, {BOX, 0x5DB673, 0x2E7D45, {14, 14, 36, 36, 3}},
        {BOX, 0x4B5568, 0x1C222D, {21, 21, 22, 22, 2}}, {LINE, 0x8D9AAF, 0x8D9AAF, {25, 28, 37, 28, 2}}, {LINE, 0x8D9AAF, 0x8D9AAF, {25, 33, 34, 33, 2}}},
    [ICON_USB] = {{BOX, 0xA0000000, 0xA0000000, {21, 24, 26, 38, 5}}, {BOX, 0x8493A8, 0x8493A8, {22, 4, 20, 22, 1}}, {BOX, 0xF1F5FA, 0xB9C5D4, {23, 5, 18, 20, 1}}, {BOX, 0x5C6B80, 0x5C6B80, {26, 10, 4, 6, 0}},
        {BOX, 0x5C6B80, 0x5C6B80, {34, 10, 4, 6, 0}}, {BOX, 0x174C92, 0x174C92, {18, 22, 28, 38, 5}}, {BOX, 0x7FB8EE, 0x2C6EC0, {19, 23, 26, 36, 4}}, {LINE, WHITE, WHITE, {32, 30, 32, 51, 2.6f}},
        {OVAL, WHITE, WHITE, {32, 52, 3.4f, 3.4f}}, {POLY, WHITE, WHITE, {32, 26, 36, 32, 28, 32, -1, -1}}, {LINE, WHITE, WHITE, {32, 46, 39, 41, 2.2f}}, {LINE, WHITE, WHITE, {39, 41, 39, 37, 2.2f}},
        {LINE, WHITE, WHITE, {32, 43, 25.5f, 39, 2.2f}}, {OVAL, WHITE, WHITE, {25.5f, 38, 2.4f, 2.4f}}},
    [ICON_DISK] = {{BOX, 0xA0000000, 0xA0000000, {6, 18, 55, 36, 5}}, {BOX, 0x7E8EA3, 0x5D6B80, {4, 14, 56, 37, 5}}, {POLY, 0xF4F8FC, 0xC3D0DE, {12, 15, 52, 15, 59, 35, 5, 35, -1, -1}}, {BOX, 0xD3DDE8, 0x93A5BA, {5, 34, 54, 16, 3}},
        {BOX, 0x5C6B80, 0x3A465A, {10, 40, 28, 4, 1}}, {OVAL, 0x9BF29A, 0x2F9A3C, {51, 42, 3.2f, 3.2f}}},
    [ICON_SCREEN] = {{BOX, 0xA0000000, 0xA0000000, {4, 9, 57, 40, 4}}, {BOX, 0x4A5567, 0x20262F, {3, 6, 58, 41, 4}}, {BOX, 0xF7A8C4, 0x5A6CE0, {6, 9, 52, 34, 2}}, {POLY, 0x7FE0D0, 0x2C8FC6, {6, 43, 6, 32, 24, 20, 44, 43, -1, -1}},
        {POLY, 0x9BE08A, 0x3E9A48, {26, 43, 46, 26, 58, 34, 58, 43, -1, -1}}, {OVAL, 0xFFF2C4, 0xFFD25A, {46, 18, 4.5f, 4.5f}}, {BOX, 0x5D6B80, 0x3A465A, {26, 47, 12, 7, 0}}, {BOX, 0x7E8EA3, 0x4A5567, {17, 53, 30, 5, 2}}},
    [ICON_MOUSE] = {{BOX, 0xA0000000, 0xA0000000, {4, 34, 46, 24, 4}}, {BOX, 0x7E8EA3, 0x5D6B80, {2, 31, 46, 24, 4}}, {BOX, 0xF1F5FA, 0xC3D0DE, {3, 32, 44, 22, 3}}, {LINE, 0x6F8098, 0x6F8098, {8, 38, 42, 38, 3}},
        {LINE, 0x6F8098, 0x6F8098, {8, 43.5f, 42, 43.5f, 3}}, {LINE, 0x6F8098, 0x6F8098, {15, 49, 35, 49, 3}}, {OVAL, 0xA0000000, 0xA0000000, {48, 28, 13, 19}}, {OVAL, 0x5D6B80, 0x3A465A, {47, 25, 13, 19}},
        {OVAL, WHITE, 0xB9C5D4, {47, 25, 12, 18}}, {LINE, 0x8493A8, 0x8493A8, {36, 22, 58, 22, 1.6f}}, {LINE, 0x8493A8, 0x8493A8, {47, 8, 47, 22, 1.6f}}, {LINE, 0x2C6EC0, 0x2C6EC0, {47, 12, 47, 18, 4}}},
    [ICON_CLOCK] = {DISC(0xDCE4ED, 0x7E8EA3, 0x5D6B80), {OVAL, WHITE, 0xE4ECF5, {32, 32, 21.5f, 21.5f}}, {LINE, 0x5D6B80, 0x5D6B80, {32, 13, 32, 16, 3}}, {LINE, 0x5D6B80, 0x5D6B80, {32, 48, 32, 51, 3}},
        {LINE, 0x5D6B80, 0x5D6B80, {13, 32, 16, 32, 3}}, {LINE, 0x5D6B80, 0x5D6B80, {48, 32, 51, 32, 3}}, {LINE, 0x1D3557, 0x1D3557, {32, 32, 32, 19, 3.6f}}, {LINE, 0x1D3557, 0x1D3557, {32, 32, 41, 37, 3.6f}},
        {LINE, 0xD8483A, 0xD8483A, {32, 32, 22, 42, 1.8f}}, {OVAL, 0xD8483A, 0xD8483A, {32, 32, 3, 3}}},
    [ICON_SPEAKER] = {{POLY, 0xA0000000, 0xA0000000, {9, 25, 20, 25, 36, 11, 36, 57, 20, 43, 9, 43}}, {POLY, 0x5D6B80, 0x3A465A, {6, 22, 18, 22, 35, 7, 35, 57, 18, 42, 6, 42}}, {POLY, 0xF1F5FA, 0x9FB2C8, {8, 24, 19, 24, 33, 11.5f, 33, 52.5f, 19, 40, 8, 40}},
        {LINE, 0x7E8EA3, 0x7E8EA3, {19, 24, 19, 40, 2}}, {LINE, 0x2C6EC0, 0x2C6EC0, {42, 24, 45, 32, 4}}, {LINE, 0x2C6EC0, 0x2C6EC0, {45, 32, 42, 40, 4}}, {LINE, 0x4A90DC, 0x4A90DC, {49, 17, 54, 32, 4}},
        {LINE, 0x4A90DC, 0x4A90DC, {54, 32, 49, 47, 4}}},
};

/* Is a point inside a shape? */
static int within(const Shape *s, float x, float y) {
    const float *p = s->p;
    switch (s->kind) {
    case BOX: {
        float dx = x < p[0] + p[4] ? p[0] + p[4] - x : x > p[0] + p[2] - p[4] ? x - p[0] - p[2] + p[4] : 0;
        float dy = y < p[1] + p[4] ? p[1] + p[4] - y : y > p[1] + p[3] - p[4] ? y - p[1] - p[3] + p[4] : 0;
        return dx * dx + dy * dy <= p[4] * p[4];
    }
    case OVAL: {
        float dx = (x - p[0]) / p[2], dy = (y - p[1]) / p[3];
        return dx * dx + dy * dy <= 1;
    }
    case RING:
    case ARC: {
        float dx = x - p[0], dy = y - p[1], d = dx * dx + dy * dy, in = p[2] - p[3] / 2, out = p[2] + p[3] / 2;
        if (d < in * in || d > out * out) return 0;
        if (s->kind == RING) return 1;
        if (p[4] < 0) return !(dy > 0 && dx < -p[4] * p[2]); /* (a question mark's hook: open at the bottom left) */
        return !(dy < 0 && dx < p[4] * p[2] && -dx < p[4] * p[2]);
    }
    case LINE: {
        float vx = p[2] - p[0], vy = p[3] - p[1], len = vx * vx + vy * vy, t = len > 0 ? ((x - p[0]) * vx + (y - p[1]) * vy) / len : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        float dx = x - p[0] - t * vx, dy = y - p[1] - t * vy;
        return dx * dx + dy * dy <= p[4] * p[4] / 4;
    }
    case POLY: {
        int n = 0, in = 0;
        while (n < 6 && p[2 * n] >= 0) n++;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            float xi = p[2 * i], yi = p[2 * i + 1], xj = p[2 * j], yj = p[2 * j + 1];
            if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
        }
        return in;
    }
    }
    return 0;
}

static void bounds(const Shape *s, float *x0, float *y0, float *x1, float *y1) {
    const float *p = s->p;
    if (s->kind == BOX) {
        *x0 = p[0], *y0 = p[1], *x1 = p[0] + p[2], *y1 = p[1] + p[3];
    } else if (s->kind == OVAL) {
        *x0 = p[0] - p[2], *y0 = p[1] - p[3], *x1 = p[0] + p[2], *y1 = p[1] + p[3];
    } else if (s->kind == RING || s->kind == ARC) {
        float r = p[2] + p[3] / 2;
        *x0 = p[0] - r, *y0 = p[1] - r, *x1 = p[0] + r, *y1 = p[1] + r;
    } else {
        int n = s->kind == LINE ? 2 : 6;
        *x0 = *y0 = 1000, *x1 = *y1 = -1000;
        for (int i = 0; i < n && p[2 * i] >= 0; i++) {
            float x = p[2 * i], y = p[2 * i + 1], half = s->kind == LINE ? p[4] / 2 : 0;
            if (x - half < *x0) *x0 = x - half;
            if (x + half > *x1) *x1 = x + half;
            if (y - half < *y0) *y0 = y - half;
            if (y + half > *y1) *y1 = y + half;
        }
    }
}

/* Paint a colour with some alpha onto a pixel that may be see-through
   itself (0xAARRGGBB, AA 255 solid). */
static unsigned paint_on(unsigned under, unsigned color, unsigned alpha) {
    unsigned ua = under >> 24, out = alpha + ua * (255 - alpha) / 255;
    if (!out) return 0;
    unsigned made = out << 24;
    for (int shift = 0; shift <= 16; shift += 8)
        made |= ((color >> shift & 255) * alpha + (under >> shift & 255) * ua * (255 - alpha) / 255) / out << shift;
    return made;
}

static void render_shapes(unsigned *out, int size, const Shape *list, int max) {
    float unit = 64.0f / (float)size;
    for (int k = 0; k < max && list[k].kind != END; k++) {
        const Shape *s = &list[k];
        float fx0, fy0, fx1, fy1;
        bounds(s, &fx0, &fy0, &fx1, &fy1);
        int x0 = (int)(fx0 / unit), y0 = (int)(fy0 / unit), x1 = (int)(fx1 / unit) + 1, y1 = (int)(fy1 / unit) + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > size) x1 = size;
        if (y1 > size) y1 = size;
        for (int y = y0; y < y1; y++) {
            float at = (((float)y + 0.5f) * unit - fy0) / (fy1 - fy0 > 0 ? fy1 - fy0 : 1);
            unsigned color = between(s->a, s->b, (int)((at < 0 ? 0 : at > 1 ? 1 : at) * 256), 256), alpha = 255 - (color >> 24);
            for (int x = x0; x < x1; x++) {
                int hits = 0;
                for (int j = 0; j < 4; j++)
                    for (int i = 0; i < 4; i++) hits += within(s, ((float)x + (float)i * 0.25f + 0.125f) * unit, ((float)y + (float)j * 0.25f + 0.125f) * unit);
                if (hits) out[y * size + x] = paint_on(out[y * size + x], color & 0xFFFFFF, alpha * (unsigned)hits / 16);
            }
        }
    }
}

/* ---- pictures from /Icons ---- */

#define ICON_FILES_MAX 48
static struct {
    char name[40];
    image picture; /* (no pixels: there is none) */
} own_icons[ICON_FILES_MAX];
static int own_count;

static int own_icon(const char *name) {
    for (int i = 0; i < own_count; i++)
        if (!strcmp(own_icons[i].name, name)) return own_icons[i].picture.pixels ? ICON_BUILT_IN + i : 0;
    if (own_count == ICON_FILES_MAX || strlen(name) >= sizeof(own_icons[0].name)) return 0;
    strcpy(own_icons[own_count].name, name);
    char path[80], error[100];
    snprintf(path, sizeof(path), "/Icons/%s.png", name);
    size_t len = 0;
    unsigned char *data = (unsigned char *)read_all(path, &len);
    image *made = &own_icons[own_count++].picture;
    if (!data) data = (unsigned char *)read_all(package_path(name, "icon.png"), &len); /* (an installed program's own) */
    if (!data || image_decode(data, len, made, error) != 0) made->pixels = NULL;
    free(data);
    return made->pixels ? ICON_BUILT_IN + own_count - 1 : 0;
}

int ui_icon_add(const char *name, const void *png, size_t len) {
    char error[100];
    if (own_count == ICON_FILES_MAX) return 0;
    snprintf(own_icons[own_count].name, sizeof(own_icons[0].name), "%s", name);
    if (image_decode(png, len, &own_icons[own_count].picture, error) != 0) return 0;
    return ICON_BUILT_IN + own_count++;
}

/* A picture made to fit size x size, each pixel the average of what it covers. */
static void render_picture(unsigned *out, int size, const image *img) {
    int most = img->width > img->height ? img->width : img->height, w = img->width * size / most, h = img->height * size / most;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    int left = (size - w) / 2, top = (size - h) / 2;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int sx0 = x * img->width / w, sx1 = (x + 1) * img->width / w, sy0 = y * img->height / h, sy1 = (y + 1) * img->height / h;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            u64 a = 0, r = 0, g = 0, b = 0, n = 0;
            for (int j = sy0; j < sy1; j++)
                for (int i = sx0; i < sx1; i++) {
                    unsigned p = img->pixels[(size_t)j * (size_t)img->width + (size_t)i], pa = p >> 24;
                    a += pa;
                    r += (p >> 16 & 255) * pa;
                    g += (p >> 8 & 255) * pa;
                    b += (p & 255) * pa;
                    n++;
                }
            if (a) out[(top + y) * size + left + x] = (unsigned)(a / n) << 24 | (unsigned)(r / a) << 16 | (unsigned)(g / a) << 8 | (unsigned)(b / a);
        }
    }
}

/* ---- drawn icons are kept, by size ---- */

#define KEPT_ICONS 192
static struct {
    int icon, size;
    unsigned *pixels;
} kept[KEPT_ICONS];
static int kept_next;

void ui_icons_forget(void) {
    for (int i = 0; i < KEPT_ICONS; i++) {
        free(kept[i].pixels);
        kept[i].pixels = NULL;
    }
    for (int i = 0; i < own_count; i++)
        if (own_icons[i].picture.pixels) image_free(&own_icons[i].picture);
    own_count = 0;
}

static const unsigned *icon_pixels(int icon, int size) {
    for (int i = 0; i < KEPT_ICONS; i++)
        if (kept[i].pixels && kept[i].icon == icon && kept[i].size == size) return kept[i].pixels;
    unsigned *made = calloc((size_t)size * (size_t)size, sizeof(unsigned));
    if (!made) return NULL;
    if (icon < ICON_BUILT_IN) render_shapes(made, size, SHAPES[icon], 24);
    else render_picture(made, size, &own_icons[icon - ICON_BUILT_IN].picture);
    free(kept[kept_next].pixels);
    kept[kept_next].icon = icon;
    kept[kept_next].size = size;
    kept[kept_next].pixels = made;
    kept_next = (kept_next + 1) % KEPT_ICONS;
    return made;
}

void ui_icon(canvas *c, int x, int y, int size, int icon) {
    if (size < 1 || size > 512 || icon <= ICON_NONE || icon >= ICON_BUILT_IN + own_count) return;
    if (x >= c->width || y >= c->height || x + size <= 0 || y + size <= 0) return;
    const unsigned *from = icon_pixels(icon, size);
    if (!from) return;
    for (int j = y < 0 ? -y : 0; j < size && y + j < c->height; j++) {
        unsigned *row = c->pixels + (size_t)(y + j) * (size_t)c->stride;
        for (int i = x < 0 ? -x : 0; i < size && x + i < c->width; i++) {
            unsigned p = from[j * size + i], a = p >> 24;
            if (a == 255) row[x + i] = p & 0xFFFFFF;
            else if (a) row[x + i] = over(row[x + i], p & 0xFFFFFF, a);
        }
    }
}

/* ---- which icon ---- */

static int ending_is(const char *s, const char *tail) {
    size_t n = strlen(s), m = strlen(tail);
    if (n < m) return 0;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s[n - m + i]) != tail[i]) return 0;
    return 1;
}

int ui_icon_for_command(const char *command) {
    static const struct { const char *name; int icon; } PROGRAMS[] = {
        {"terminal", ICON_TERMINAL}, {"files", ICON_FILES}, {"browser", ICON_BROWSER}, {"notepad", ICON_EDITOR}, {"paint", ICON_PAINT},
        {"calc", ICON_CALCULATOR}, {"mines", ICON_MINES}, {"monitor", ICON_MONITOR}, {"control", ICON_CONTROL}, {"settings", ICON_CONTROL},
        {"imgview", ICON_PICTURE}, {"logview", ICON_LOG}, {"desktop", ICON_RDX}, {"about", ICON_RDX}, {"play", ICON_SOUND}, {"volume", ICON_SOUND},
        {"media", ICON_VIDEO}, {"clock", ICON_CLOCK}, {"solitaire", ICON_CARDS}, {"blocks", ICON_BLOCKS}, {"doom", ICON_DOOM},
        {"notes", ICON_NOTES}, {"music", ICON_MUSIC}, {"calendar", ICON_CALENDAR}, {"contacts", ICON_CONTACTS}, {"pdf", ICON_PDF}, {"recorder", ICON_MICROPHONE}, {"sheet", ICON_TABLE}, {"writer", ICON_WRITER}, {"photos", ICON_PHOTOS}, {"keys", ICON_MOUSE}, {"usage", ICON_CLOCK}, {"space", ICON_DISK}, {"passwords", ICON_LOCK}, {"netwatch", ICON_NETWORK}, {"chess", ICON_CHESS}, {"snake", ICON_SNAKE}, {"2048", ICON_2048}, {"freecell", ICON_FREECELL},
        {"help", ICON_HELP}, {"tour", ICON_RDX}, {"run", ICON_TERMINAL}, {"crashlog", ICON_WARNING}, {"setup", ICON_PROGRAM}, {"copying", ICON_FOLDER},
    };
    char name[60];
    int n = 0;
    while (*command == '"' || *command == ' ') command++;
    for (; *command && *command != ' ' && *command != '"'; command++) {
        if (*command == '/') n = 0;
        else if (n < (int)sizeof(name) - 1) name[n++] = (char)tolower((unsigned char)*command);
    }
    name[n] = 0;
    if (ending_is(name, ".exe")) name[n - 4] = 0;
    int own = own_icon(name);
    if (own) return own;
    for (int i = 0; i < (int)(sizeof(PROGRAMS) / sizeof(PROGRAMS[0])); i++)
        if (!strcmp(PROGRAMS[i].name, name)) return PROGRAMS[i].icon;
    return ICON_CONSOLE;
}

int ui_icon_for_file(const char *path, int folder) {
    static const struct { const char *path; int icon; } PLACES[] = {
        {"~/Documents", ICON_DOCUMENTS}, {"~/Pictures", ICON_PICTURES}, {"~/Music", ICON_MUSIC}, {"~/Downloads", ICON_DOWNLOADS}, {"~/Trash", ICON_TRASH}, {"/", ICON_COMPUTER},
    };
    static const struct { const char *tail; int icon; } KINDS[] = {
        {".txt", ICON_TEXT}, {".ics", ICON_CALENDAR}, {".vcf", ICON_CONTACTS}, {".pdf", ICON_PDF}, {".xlsx", ICON_TABLE}, {".docx", ICON_WRITER}, {".ora", ICON_PAINT}, {".xlsm", ICON_TABLE}, {".csv", ICON_TABLE}, {".tsv", ICON_TABLE}, {".md", ICON_TEXT}, {".c", ICON_CODE}, {".h", ICON_CODE}, {".js", ICON_CODE}, {".css", ICON_CODE}, {".rx", ICON_SCRIPT}, {".rc", ICON_SCRIPT},
        {".png", ICON_PICTURE}, {".jpg", ICON_PICTURE}, {".jpeg", ICON_PICTURE}, {".gif", ICON_PICTURE}, {".bmp", ICON_PICTURE}, {".ppm", ICON_PICTURE}, {".webp", ICON_PICTURE},
        {".html", ICON_WEB}, {".htm", ICON_WEB}, {".wav", ICON_SOUND}, {".mp3", ICON_SOUND}, {".flac", ICON_SOUND}, {".ogg", ICON_SOUND}, {".oga", ICON_SOUND}, {".m3u", ICON_SOUND}, {".m4a", ICON_SOUND}, {".mov", ICON_VIDEO}, {".m4v", ICON_VIDEO}, {".mp4", ICON_VIDEO}, {".webm", ICON_VIDEO},
        {".ttf", ICON_FONT}, {".wad", ICON_DOOM}, {".wad.gz", ICON_DOOM}, {".cfg", ICON_SETTINGS_FILE}, {".theme", ICON_PAINT}, {".pem", ICON_CERTIFICATE}, {".log", ICON_LOG}, {".rdxapp", ICON_PROGRAM}, {".zip", ICON_FOLDER}, {".tar", ICON_FOLDER}, {".tgz", ICON_FOLDER}, {".gz", ICON_FOLDER},
    };
    if (folder) {
        for (int i = 0; i < (int)(sizeof(PLACES) / sizeof(PLACES[0])); i++)
            if (!strcmp(home_at(PLACES[i].path), path)) return PLACES[i].icon;
        return ICON_FOLDER;
    }
    if (ending_is(path, ".exe")) return ui_icon_for_command(path);
    for (int i = 0; i < (int)(sizeof(KINDS) / sizeof(KINDS[0])); i++)
        if (ending_is(path, KINDS[i].tail)) return KINDS[i].icon;
    return ICON_FILE;
}

/* ---------------------------------------------------------------- controls */

void ui_card(canvas *c, int x, int y, int w, int h) {
    ui_shadow(c, x, y, w, h, 9, 100);
    ui_surface(c, x, y, w, h, 6, 0xFFFFFF, 0xF1F5FA);
    ui_edge(c, x, y, w, h, 6, 0x7F95B0);
}

void ui_pick(canvas *c, int x, int y, int w, int h, int strong) {
    ui_surface(c, x, y, w, h, 3, strong ? 0xDDEEFC : 0xF6FAFE, strong ? 0xC1DFF8 : 0xE8F2FC);
    ui_edge(c, x, y, w, h, 3, strong ? 0x86B9E4 : 0xC3DDF3);
}

void ui_button(canvas *c, int x, int y, int w, int h, const char *label, int state) {
    int lit = state & UI_LIT, danger = state & UI_DANGER, off = state & UI_OFF, on = state & UI_ON;
    if (danger && !off) ui_surface(c, x, y, w, h, 3, 0xE4705F, 0xB93222);
    else if (on && !off) ui_box(c, x, y, w, h, 3, ui_accent(lit ? 0x6FB1EA : 0x5B9FDD), ui_accent(0x1D5FA8));
    else ui_surface(c, x, y, w, h, 3, off ? 0xF4F6F9 : lit ? 0xEAF6FD : 0xF9FBFD, off ? 0xECEFF4 : lit ? 0xB6DDF7 : 0xDBE4EE);
    ui_frame(c, x, y, w, h, 3, off ? ui_theme(0xC9D1DC) : danger ? 0x8E2317 : on ? ui_accent(0x174C85) : ui_theme(lit ? 0x3C7FB1 : 0x8D9DB2));
    int tw = ui_text_width(label, UI_SIZE, 0);
    ui_text_fit(c, x + (tw < w - 8 ? (w - tw) / 2 : 4), y + (h - 16) / 2, w - 8, label, UI_SIZE, 0, off ? ui_theme(0xA3AEBD) : danger || on ? 0xFFFFFF : UI_INK);
}

int ui_tick(canvas *c, int x, int y, const char *label, int on, int round, int state) {
    int lit = state & UI_LIT, off = state & UI_OFF, r = round ? 8 : 3;
    ui_surface(c, x, y + 1, 16, 16, r, lit ? 0xEAF6FD : 0xFFFFFF, lit ? 0xCDE8FA : 0xEDF2F8);
    ui_edge(c, x, y + 1, 16, 16, r, off ? 0xC9D1DC : lit ? 0x3C7FB1 : 0x7F90A6);
    unsigned mark = ui_theme(off ? 0xA3AEBD : 0x1D5FA8);
    if (on && round) ui_box(c, x + 4, y + 5, 8, 8, 4, off ? mark : ui_theme(0x5B9FDD), mark);
    if (on && !round) { /* a tick: down from the left, then up to the right */
        for (int i = 0; i < 4; i++) ui_box(c, x + 3 + i, y + 8 + i, 2, 3, 0, mark, mark);
        for (int i = 0; i < 6; i++) ui_box(c, x + 6 + i, y + 11 - i, 2, 3, 0, mark, mark);
    }
    return 24 + ui_text(c, x + 24, y + 1, label, UI_SIZE, 0, off ? ui_theme(0xA3AEBD) : UI_INK);
}

void ui_slider(canvas *c, int x, int y, int w, int at, int all, int state) {
    int off = state & UI_OFF, lit = state & UI_LIT;
    at = at < 0 || all <= 0 ? 0 : at > all ? all : at;
    int k = (w - 12) * at / (all > 0 ? all : 1);
    ui_surface(c, x, y + 7, w, 6, 3, 0xD5DEE9, 0xEDF2F8);
    ui_edge(c, x, y + 7, w, 6, 3, 0xA9BBD0);
    if (k > 0 && !off) ui_box(c, x + 1, y + 8, k + 4, 4, 2, ui_accent(0x7DB8EA), ui_accent(0x2C78C4));
    ui_surface(c, x + k, y, 12, 20, 3, off ? 0xF4F6F9 : lit ? 0xEAF6FD : 0xFFFFFF, off ? 0xECEFF4 : lit ? 0x9BD0F3 : 0xD3DEEA);
    ui_edge(c, x + k, y, 12, 20, 3, off ? 0xC9D1DC : lit ? 0x3C7FB1 : 0x7F90A6);
}

void ui_meter(canvas *c, int x, int y, int w, int h, u64 used, u64 all, unsigned color) {
    int full = all ? (int)((u64)(w - 2) * (used > all ? all : used) / all) : 0;
    ui_surface(c, x, y, w, h, 3, 0xDDE5EE, 0xF1F5FA);
    if (full > 2) ui_box(c, x + 1, y + 1, full, h - 2, 2, between(color, ui_accent(0xFFFFFF), 90, 256), color);
    ui_edge(c, x, y, w, h, 3, 0x9FB2C8);
}

int ui_paragraph(canvas *c, int x, int y, int room, const char *text, int size, unsigned color) {
    char line[256];
    while (*text) {
        int n = ui_text_break(text, room, size, 0);
        if (n < 1) break;
        if (n > (int)sizeof(line) - 1) n = (int)sizeof(line) - 1;
        memcpy(line, text, (size_t)n);
        line[n] = 0;
        ui_text(c, x, y, line, size, 0, color);
        y += 17 + ui_text_size();
        text += n;
        while (*text == ' ' || *text == '\n') text++;
    }
    return y;
}

void ui_graph(canvas *c, int x, int y, int w, int h, const int *history, int count, unsigned color, const char *title, const char *value) {
    ui_surface(c, x, y, w, h, 3, 0xFFFFFF, 0xF1F6FB);
    for (int k = 1; k < 4; k++) ui_surface(c, x, y + h * k / 4, w, 1, 0, 0xE1E8F0, 0xE1E8F0);
    for (int px = 1; px < w - 1; px++) { /* a filled line through the samples */
        int at = px * (count - 1) * 256 / (w - 2), i = at >> 8, part = at & 255;
        int v = i + 1 < count ? history[i] * (256 - part) + history[i + 1] * part : history[count - 1] * 256;
        int bh = 1 + v * (h - 30) / 25600;
        ui_box(c, x + px, y + h - 1 - bh, 1, bh, 0, 0x60000000 | color, 0xB0000000 | color);
        ui_box(c, x + px, y + h - 2 - bh, 1, 2, 0, color, color);
    }
    ui_edge(c, x, y, w, h, 3, 0x9FB2C8);
    int vw = ui_text_width(value, UI_SIZE, 1);
    ui_text_fit(c, x + 10, y + 6, w - vw - 30, title, UI_SIZE, 0, UI_INK);
    ui_text(c, x + w - 10 - vw, y + 6, value, UI_SIZE, 1, color);
}

void ui_toolbar(canvas *c, int x, int y, int w, int h) {
    ui_surface(c, x, y, w, h, 0, 0xF8FBFE, 0xDCE7F3);
    ui_surface(c, x, y + h - 1, w, 1, 0, 0xA9BBD0, 0xA9BBD0);
}

void ui_field(canvas *c, int x, int y, int w, int h, const char *text, int caret, const char *hint) {
    ui_surface(c, x, y, w, h, 3, 0xFFFFFF, 0xFFFFFF);
    ui_edge(c, x, y, w, h, 3, caret >= 0 ? 0x3C7FB1 : 0x9FB2C8);
    int ty = y + (h - 16) / 2, n = (int)strlen(text), from = 0, at = 0;
    char part[256];
    if (caret > n) caret = n;
    for (; caret >= 0; from++) { /* (the end of a long text, so that the caret shows) */
        int len = caret - from < 255 ? caret - from : 255;
        memcpy(part, text + from, (size_t)len);
        part[len] = 0;
        at = ui_text_width(part, UI_SIZE, 0);
        if (at <= w - 18 || from >= caret) break;
    }
    if (*text) ui_text_fit(c, x + 8, ty, w - 14, text + from, UI_SIZE, 0, UI_INK);
    else if (hint) ui_text_fit(c, x + 8, ty, w - 14, hint, UI_SIZE, 0, ui_theme(0x8394A9));
    if (caret >= 0) ui_box(c, x + 8 + at, ty, 1, 16, 0, UI_INK, UI_INK);
}

void ui_scrollbar(canvas *c, int x, int y, int w, int h, int at, int shown, int all) {
    if (all <= shown || shown <= 0) return;
    int size = (int)((i64)h * shown / all);
    if (size < 28) size = h < 28 ? h : 28;
    ui_surface(c, x, y, w, h, 0, 0xEFF3F8, 0xEFF3F8);
    int ty = y + (int)((i64)(h - size) * at / (all - shown));
    ui_surface(c, x + 1, ty, w - 2, size, 3, 0xC6D2E0, 0xACBCCF);
    ui_edge(c, x + 1, ty, w - 2, size, 3, 0x8FA2B9);
}

void ui_tip(canvas *c, int x, int y, const char *text) {
    char line[200];
    int w = 0, h = 8;
    for (int pass = 0; pass < 2; pass++) {
        int ly = y + 4;
        for (const char *p = text; *p; ly += 16) {
            int n = ui_text_break(p, 340, 12, 0);
            if (n > (int)sizeof(line) - 1) n = (int)sizeof(line) - 1;
            memcpy(line, p, (size_t)n);
            line[n] = 0;
            if (pass) ui_text(c, x + 8, ly, line, 12, 0, ui_theme(0x3C4A5E));
            else {
                int lw = ui_text_width(line, 12, 0);
                if (lw > w) w = lw;
                h += 16;
            }
            p += n;
            if (*p == '\n' || *p == ' ') p++;
        }
        if (pass) return;
        w += 16;
        int below = y + 22;
        x += 6;
        if (x + w > c->width - 4) x = c->width - 4 - w;
        if (x < 2) x = 2;
        y = below + h > c->height - 4 ? y - h - 6 : below;
        ui_shadow(c, x, y, w, h, 5, 80);
        ui_surface(c, x, y, w, h, 3, 0xFFFFFF, 0xE4EBF4);
        ui_edge(c, x, y, w, h, 3, 0x767F8C);
    }
}
