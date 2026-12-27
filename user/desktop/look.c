/* desktop/look.c - how everything on the desktop looks (part of
   desktop.c): the backgrounds, the glass that the taskbar, title bars and
   start menu are made of, and the light cards that menus and panels are.

   The glass shows the background blurred through a tint. (Only the
   background, not the windows behind it: then any part of the screen can
   be drawn again without its surroundings.) */

#define UI_DARK ui_theme(0x1B2A41) /* text on cards */
#define UI_GREY ui_theme(0x66778F) /* and less important text */
#define UI_LIGHT 0xFFFFFF /* text on glass */
#define UI_PALE 0xC3D3E6
#define UI_LINE ui_theme(0xD3DDE9)
#define UI_ACCENT ui_theme(0x2C6CB5)

static canvas glass; /* the background, blurred */

static void text_at(canvas *v, int x, int y, const char *text, unsigned color) { ui_text(v, x, y, text, UI_SIZE, 0, color); }
static int text_w(const char *text) { return ui_text_width(text, UI_SIZE, 0); }
static void text_right(canvas *v, int right, int y, const char *text, unsigned color) { text_at(v, right - text_w(text), y, text, color); }
static void text_middle(canvas *v, int x, int w, int y, const char *text, unsigned color) { text_at(v, x + (w - text_w(text)) / 2, y, text, color); }

/* Text on glass or a picture: with a soft dark edge, to read on anything. */
static void text_on_glass(canvas *v, int x, int y, int room, const char *text, unsigned color) {
    ui_text_fit(v, x + 1, y + 1, room, text, UI_SIZE, 0, 0x50000000);
    ui_text_fit(v, x, y + 1, room, text, UI_SIZE, 0, 0xA0000000);
    ui_text_fit(v, x, y, room, text, UI_SIZE, 0, color);
}

/* ---- glass ---- */

/* A box of glass at (x, y) on the screen, fading from one tint to another
   (their TT: how much of the background shows). Corners: `r` pixels round,
   at the top, the bottom or both. */
enum { ROUND_TOP = 1, ROUND_BOTTOM = 2 };

static int glass_color, glass_clear = 50; /* what colour it is (ui_tint), and how clear: 0 to 100 */

/* A tint of the design's in the glass the person chose. */
static unsigned glass_tint(unsigned tint) {
    unsigned keep = tint >> 24, most = (tint >> 8 & 255) > 110 ? 150 : 225; /* (less on windows: their titles must be readable) */
    keep = glass_clear <= 50 ? keep * (unsigned)glass_clear / 50 : keep + (most - keep) * (unsigned)(glass_clear - 50) / 50;
    tint = ui_tint(tint & 0xFFFFFF, glass_color);
    if (ui_theme_dark()) {
        if ((tint >> 8 & 255) > 110) tint = ui_shade(tint);
        else tint = (tint >> 1 & 0x7F7F7F) + (tint >> 3 & 0x1F1F1F);
    }
    return keep << 24 | tint;
}

/* White light on glass, weaker in the dark. */
static unsigned gloss(unsigned white) {
    if (!ui_theme_dark()) return white;
    return (255 - (255 - (white >> 24)) * 2 / 5) << 24 | (white & 0xFFFFFF);
}

typedef struct {
    canvas *v;
    int x, y, w, h, ox, oy, r, corners, x0, x1;
    unsigned top, bottom;
} glass_rows;
static void glass_some(void *what, int y0, int y1);

static void draw_glass(canvas *v, int x, int y, int w, int h, int ox, int oy, int r, int corners, unsigned top, unsigned bottom) {
    top = glass_tint(top);
    bottom = glass_tint(bottom);
    int x0 = x + ox < 0 ? -ox : x, x1 = x + w + ox > v->width ? v->width - ox : x + w;
    int y0 = y + oy < 0 ? -oy : y, y1 = y + h + oy > v->height ? v->height - oy : y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > screen.width) x1 = screen.width;
    if (y1 > screen.height) y1 = screen.height;
    glass_rows g = {v, x, y, w, h, ox, oy, r, corners, x0, x1, top, bottom};
    gfx_rows(glass_some, &g, y0, y1, x1 - x0);
}

static void glass_some(void *what, int y0, int y1) {
    const glass_rows *q = what;
    canvas *v = q->v;
    int x = q->x, y = q->y, w = q->w, h = q->h, ox = q->ox, oy = q->oy, r = q->r, corners = q->corners, x0 = q->x0, x1 = q->x1;
    unsigned top = q->top, bottom = q->bottom;
    for (int j = y0; j < y1; j++) {
        int at = (j - y) * 256 / (h > 1 ? h - 1 : 1);
        unsigned keep = ((top >> 24) * (unsigned)(256 - at) + (bottom >> 24) * (unsigned)at) >> 8, rb = 0, g = 0;
        rb = ((top & 0xFF00FF) * (unsigned)(256 - at) >> 8 & 0xFF00FF) + ((bottom & 0xFF00FF) * (unsigned)at >> 8 & 0xFF00FF);
        g = ((top & 0x00FF00) * (unsigned)(256 - at) >> 8 & 0x00FF00) + ((bottom & 0x00FF00) * (unsigned)at >> 8 & 0x00FF00);
        rb *= 256 - keep;
        g *= 256 - keep;
        const unsigned *from = glass.pixels + (size_t)j * (size_t)glass.stride;
        unsigned *to = v->pixels + (size_t)(j + oy) * (size_t)v->stride;
        int round = (corners & ROUND_TOP && j - y < r) || (corners & ROUND_BOTTOM && j - y >= h - r);
        for (int i = x0; i < x1; i++) {
            unsigned c = from[i];
            c = (((c & 0xFF00FF) * keep + rb) >> 8 & 0xFF00FF) | (((c & 0x00FF00) * keep + g) >> 8 & 0x00FF00);
            if (round && (i - x < r || i - x >= w - r)) {
                unsigned a = (unsigned)ui_corner(i - x, j - y, w, h, r), under = to[i + ox];
                c = (((under & 0xFF00FF) * (255 - a) + (c & 0xFF00FF) * a) >> 8 & 0xFF00FF) | (((under & 0x00FF00) * (255 - a) + (c & 0x00FF00) * a) >> 8 & 0x00FF00);
            }
            to[i + ox] = c;
        }
    }
}

/* A light card with a shadow: what menus, panels and notifications are on.
   (Here (x, y) is on the canvas.) */
#define CARD_SHADOW 9
static void draw_card(canvas *v, int x, int y, int w, int h) { ui_card(v, x, y, w, h); }

static void touch_card(int x, int y, int w, int h) { touched(x - CARD_SHADOW, y - CARD_SHADOW, w + 2 * CARD_SHADOW, h + 2 * CARD_SHADOW); }

/* What is picked in a list on a card. */
static void draw_pick(canvas *v, int x, int y, int w, int h) { ui_pick(v, x, y, w, h, 1); }

/* A button on a card. */
static void draw_card_button(canvas *v, int x, int y, int w, int h, const char *label, int lit) {
    ui_surface(v, x, y, w, h, 3, lit ? 0xEAF6FD : 0xF7F9FB, lit ? 0xB6DDF7 : 0xDDE4EC);
    ui_edge(v, x, y, w, h, 3, lit ? 0x3C7FB1 : 0x8D9DB2);
    text_middle(v, x, w, y + (h - 16) / 2, label, UI_DARK);
}

/* Lit up on glass: the pointer is on it, or it is in use. */
static void draw_glow(canvas *v, int x, int y, int w, int h, int strong) {
    ui_box(v, x, y, w, h, 3, strong ? 0x70FFFFFF : 0xA8FFFFFF, strong ? 0xB8FFFFFF : 0xDCFFFFFF);
    ui_frame(v, x, y, w, h, 3, strong ? 0x50FFFFFF : 0x90FFFFFF);
}

/* ---- the backgrounds ---- */

/* A small picture stretched smoothly over the whole screen. */
static void stretch(canvas *to, const unsigned *from, int fw, int fh, int step) {
    for (int y = 0; y < to->height; y++) {
        int fy = y / step, ty = (y % step) * 256 / step;
        const unsigned *a = from + (size_t)(fy < fh ? fy : fh - 1) * (size_t)fw, *b = from + (size_t)(fy + 1 < fh ? fy + 1 : fh - 1) * (size_t)fw;
        unsigned *row = to->pixels + (size_t)y * (size_t)to->stride;
        for (int x = 0; x < to->width; x++) {
            int fx = x / step, fx1 = fx + 1 < fw ? fx + 1 : fw - 1;
            unsigned tx = (unsigned)(x % step * 256 / step), out = 0;
            for (int shift = 0; shift <= 16; shift += 8) {
                unsigned p = (a[fx] >> shift & 255) * (256 - tx) + (a[fx1] >> shift & 255) * tx, q = (b[fx] >> shift & 255) * (256 - tx) + (b[fx1] >> shift & 255) * tx;
                out |= (p * (unsigned)(256 - ty) + q * (unsigned)ty + 32768) >> 16 << shift;
            }
            row[x] = out;
        }
    }
}

/* Top, bottom, and the light in the middle. */
static const unsigned BACKGROUNDS[DESKTOP_BACKGROUNDS][3] = {
    {0x121830, 0x3A2262, 0x5A63C8}, /* midnight */
    {0x0F3B5F, 0x1C7C8C, 0x6FD6D8}, /* ocean */
    {0x13301F, 0x3E6B3A, 0xA6D86A}, /* forest */
    {0x3B1E40, 0xC2664A, 0xFFC27A}, /* sunset */
    {0x1E2024, 0x4A4F59, 0x9AA4B5}, /* graphite */
    {0x4C6EA8, 0xD9A9B8, 0xFFF0E6}, /* dawn */
    {0x0A3C78, 0x12609F, 0x8FE0FF}, /* harmony */
};
static int background;

static unsigned mix(unsigned a, unsigned b, int t) { /* t: 0..255 */
    unsigned out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int x = (int)(a >> shift & 255), y = (int)(b >> shift & 255);
        out |= (unsigned)(x + (y - x) * t / 255) << shift;
    }
    return out;
}

/* The background without icons, and the glass made from it. A light in the
   middle, and bands of light sweeping across it, worked out for every
   eighth pixel each way (they are smooth) and stretched. */
#define COARSE 8
/* A picture of the user's own instead (the "wallpaper" setting): it covers
   the screen, and what does not fit is left out evenly. Read again only
   when the setting names another one. */
static char own_path[200], own_shown[200];
static canvas own_picture;

static void load_own_picture(void) {
    if (!strcmp(own_path, own_shown)) return;
    strcpy(own_shown, own_path);
    free(own_picture.pixels);
    own_picture.pixels = NULL;
    if (!own_path[0]) return;
    size_t len;
    char why[120];
    image img;
    char *data = read_all(own_path, &len);
    if (data && image_decode((unsigned char *)data, len, &img, why) == 0) {
        own_picture = canvas_new(screen.width, screen.height);
        int w = screen.width, h = (int)((i64)img.height * w / img.width);
        if (h < screen.height) h = screen.height, w = (int)((i64)img.width * h / img.height);
        if (own_picture.pixels) {
            fill_rect(&own_picture, 0, 0, screen.width, screen.height, 0x1D4F91);
            image_draw(&own_picture, &img, (screen.width - w) / 2, (screen.height - h) / 2, w, h);
        }
        image_free(&img);
    }
    free(data);
}

static void make_background(canvas *to) {
    int fw = screen.width / COARSE + 2, fh = screen.height / COARSE + 2;
    unsigned *small = malloc(sizeof(unsigned) * (size_t)fw * (size_t)fh * 2);
    if (!small) return;
    const unsigned *bg = BACKGROUNDS[background];
    for (int y = 0; y < fh; y++) {
        for (int x = 0; x < fw; x++) {
            float px = (float)x / (float)fw * 2 - 1, py = (float)y / (float)fh * 2 - 1; /* -1 to 1 */
            float light = 0.62f / (1 + 3.2f * (px * px + (py + 0.05f) * (py + 0.05f) * 1.6f));
            static const float BANDS[][4] = {{0.10f, 0.75f, -0.55f, 0.20f}, {-0.25f, -0.60f, 0.35f, 0.16f}, {0.35f, 0.30f, 0.40f, 0.13f}, {-0.05f, -0.20f, -0.85f, 0.10f}};
            for (int k = 0; k < 4; k++) { /* y = a + b x + c x^2: bright along one side of it, fading on the other */
                float d = py - (BANDS[k][0] + BANDS[k][1] * px + BANDS[k][2] * px * px);
                if (d > 0) light += BANDS[k][3] * (d < 0.7f ? 1 - d / 0.7f : 0) * (1 - 0.6f * px * px);
                else if (d > -0.03f) light += BANDS[k][3] * (1 + d / 0.03f) * (1 - 0.6f * px * px);
            }
            float edge = 1 - 0.28f * (px * px * px * px + py * py * py * py); /* (darker into the corners) */
            int t = (int)(light * 200);
            unsigned c = mix(mix(bg[0], bg[1], y * 255 / fh), bg[2], t > 235 ? 235 : t < 0 ? 0 : t);
            small[y * fw + x] = mix(0, c, (int)(edge * 255));
        }
    }
    load_own_picture();
    if (own_picture.pixels) { /* (and the small one is made from it) */
        blit(to, 0, 0, &own_picture, 0, 0, screen.width, screen.height);
        for (int y = 0; y < fh; y++)
            for (int x = 0; x < fw; x++) {
                int sx = x * COARSE, sy = y * COARSE;
                if (sx >= screen.width) sx = screen.width - 1;
                if (sy >= screen.height) sy = screen.height - 1;
                small[y * fw + x] = own_picture.pixels[(size_t)sy * (size_t)own_picture.stride + sx] & 0xFFFFFF;
            }
    } else {
        stretch(to, small, fw, fh, COARSE);
    }
    /* The same blurred, for the glass (twice over 5 x 5 of the small picture). */
    unsigned *other = small + (size_t)fw * (size_t)fh;
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < fh; y++) {
            for (int x = 0; x < fw; x++) {
                unsigned r = 0, g = 0, b = 0;
                for (int j = -2; j <= 2; j++)
                    for (int i = -2; i <= 2; i++) {
                        int sx = x + i < 0 ? 0 : x + i >= fw ? fw - 1 : x + i, sy = y + j < 0 ? 0 : y + j >= fh ? fh - 1 : y + j;
                        unsigned p = small[sy * fw + sx];
                        r += p >> 16 & 255;
                        g += p >> 8 & 255;
                        b += p & 255;
                    }
                other[y * fw + x] = r / 25 << 16 | g / 25 << 8 | b / 25;
            }
        }
        memcpy(small, other, sizeof(unsigned) * (size_t)fw * (size_t)fh);
    }
    if (!glass.pixels) glass = canvas_new(screen.width, screen.height);
    if (glass.pixels) stretch(&glass, small, fw, fh, COARSE);
    free(small);
}
