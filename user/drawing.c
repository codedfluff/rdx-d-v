/* drawing.c - see drawing.h. */
#include "drawing.h"
#include "png.h"
#include "xml.h"
#include "zipfile.h"

const char *const DRAW_MODE_NAMES[DRAW_MODES] = {"Normal", "Multiply", "Screen", "Darken", "Lighten", "Add", "Difference", "Overlay"};
static const char *const ORA_MODES[DRAW_MODES] = {"svg:src-over", "svg:multiply", "svg:screen", "svg:darken", "svg:lighten", "svg:plus", "svg:difference", "svg:overlay"};

#define T DRAW_TILE
#ifndef MAX_PIXELS
#define MAX_PIXELS 16000000
#endif
#define MOST_TILES 3000 /* (48 MB) as many are kept for undoing */
#define MOST_STEPS 200

static int tiles_there;
int drawing_tiles(void) { return tiles_there; }

static float root(float v) { __asm__("sqrtss %0, %0" : "+x"(v)); return v; }
static float absolute(float v) { return v < 0 ? -v : v; }
static float between(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }
static unsigned div255(unsigned v) { return (v + 127) / 255; }
static int across(int w) { return (w + T - 1) / T; }

/* ---------------------------------------------------------------- tiles and states */

static void tile_release(DrawTile *t) {
    if (t && --t->refs == 0) free(t), tiles_there--;
}
static DrawTile *tile_new(const DrawTile *from) {
    DrawTile *t = malloc(sizeof(DrawTile));
    if (!t) return NULL;
    tiles_there++;
    if (from) memcpy(t, from, sizeof(*t));
    else memset(t, 0, sizeof(*t));
    t->refs = 1;
    return t;
}
static size_t tile_count(int w, int h) { return (size_t)across(w) * (size_t)across(h); }
static void layer_free(DrawLayer *l, int w, int h) {
    for (size_t i = 0; l->tiles && i < tile_count(w, h); i++) tile_release(l->tiles[i]);
    free(l->tiles);
    l->tiles = NULL;
}
static void state_free(DrawState *s) {
    for (int i = 0; i < s->count; i++) layer_free(&s->layers[i], s->w, s->h);
    free(s->chosen);
    s->chosen = NULL, s->count = 0;
}
static int layer_same(DrawLayer *to, const DrawLayer *from, int w, int h) { /* (sharing the tiles) */
    size_t n = tile_count(w, h);
    *to = *from;
    if (!(to->tiles = malloc(n * sizeof(DrawTile *)))) return -1;
    memcpy(to->tiles, from->tiles, n * sizeof(DrawTile *));
    for (size_t i = 0; i < n; i++) if (to->tiles[i]) to->tiles[i]->refs++;
    return 0;
}
static int state_same(DrawState *to, const DrawState *from) {
    *to = *from;
    to->count = 0, to->chosen = NULL;
    for (int i = 0; i < from->count; i++, to->count++)
        if (layer_same(&to->layers[i], &from->layers[i], from->w, from->h) != 0) { state_free(to); return -1; }
    if (from->chosen) {
        size_t n = (size_t)from->w * (size_t)from->h;
        if (!(to->chosen = malloc(n))) { state_free(to); return -1; }
        memcpy(to->chosen, from->chosen, n);
    }
    return 0;
}

/* Rows of a layer: `n` pixels from (x, y), which must lie in one tile. */
static const unsigned *row_read(const DrawLayer *l, int w, int x, int y) {
    const DrawTile *t = l->tiles[(size_t)(y / T) * (size_t)across(w) + (size_t)(x / T)];
    return t ? t->px + (y % T) * T + x % T : NULL;
}
static unsigned *row_write(DrawLayer *l, int w, int x, int y) { /* NULL: no memory */
    DrawTile **at = &l->tiles[(size_t)(y / T) * (size_t)across(w) + (size_t)(x / T)];
    if (!*at || (*at)->refs > 1) {
        DrawTile *own = tile_new(*at);
        if (!own) return NULL;
        tile_release(*at);
        *at = own;
    }
    return (*at)->px + (y % T) * T + x % T;
}

/* A whole layer as rows of w pixels, and back. */
static unsigned *layer_load(const DrawLayer *l, int w, int h) {
    unsigned *px = calloc((size_t)w * (size_t)h, 4);
    for (int y = 0; px && y < h; y++)
        for (int x = 0; x < w; x += T) {
            const unsigned *r = row_read(l, w, x, y);
            if (r) memcpy(px + (size_t)y * (size_t)w + x, r, (size_t)least(T, w - x) * 4);
        }
    return px;
}
static int layer_store(DrawLayer *l, const unsigned *px, int w, int h) { /* l->tiles: replaced */
    DrawTile **tiles = calloc(tile_count(w, h), sizeof(DrawTile *));
    if (!tiles) return -1;
    for (int ty = 0; ty < across(h); ty++)
        for (int tx = 0; tx < across(w); tx++) {
            int cols = least(T, w - tx * T), rows = least(T, h - ty * T), any = 0;
            for (int y = 0; y < rows && !any; y++) {
                const unsigned *r = px + (size_t)(ty * T + y) * (size_t)w + tx * T;
                for (int x = 0; x < cols; x++) if (r[x] >> 24) { any = 1; break; }
            }
            if (!any) continue;
            DrawTile *t = tile_new(NULL);
            if (!t) {
                for (size_t i = 0; i < tile_count(w, h); i++) tile_release(tiles[i]);
                free(tiles);
                return -1;
            }
            for (int y = 0; y < rows; y++) memcpy(t->px + y * T, px + (size_t)(ty * T + y) * (size_t)w + tx * T, (size_t)cols * 4);
            tiles[(size_t)ty * (size_t)across(w) + (size_t)tx] = t;
        }
    l->tiles = tiles;
    return 0;
}

int drawing_new(Drawing *d, int w, int h, unsigned paper) {
    memset(d, 0, sizeof(*d));
    if (w < 1 || h < 1 || w > DRAW_MOST || h > DRAW_MOST) return -1;
    d->s.w = w, d->s.h = h;
    DrawLayer *l = &d->s.layers[0];
    strcpy(l->name, paper ? "Paper" : "Layer 1");
    l->strength = 255;
    if (!(l->tiles = calloc(tile_count(w, h), sizeof(DrawTile *)))) return -1;
    d->s.count = 1;
    d->undo = calloc(MOST_STEPS + 1, sizeof(DrawState)), d->redo = calloc(MOST_STEPS + 1, sizeof(DrawState));
    if (!d->undo || !d->redo) { drawing_free(d); return -1; }
    DrawTile *one = NULL;
    for (size_t i = 0; paper && i < tile_count(w, h); i++) { /* (all of them the same one) */
        if (!one) {
            if (!(one = tile_new(NULL))) { drawing_free(d); return -1; }
            for (int k = 0; k < T * T; k++) one->px[k] = paper;
        } else one->refs++;
        l->tiles[i] = one;
    }
    drawing_touch(d, 0, 0, w, h);
    return 0;
}
void drawing_free(Drawing *d) {
    drawing_drop(d);
    state_free(&d->s);
    for (int i = 0; i < d->undo_count; i++) state_free(&d->undo[i]);
    for (int i = 0; i < d->redo_count; i++) state_free(&d->redo[i]);
    free(d->undo), free(d->redo), free(d->cover);
    memset(d, 0, sizeof(*d));
}
int drawing_from(Drawing *d, const image *img) {
    if (drawing_new(d, img->width, img->height, 0) != 0) return -1;
    free(d->s.layers[0].tiles);
    d->s.layers[0].tiles = NULL;
    if (layer_store(&d->s.layers[0], img->pixels, img->width, img->height) != 0) { drawing_free(d); return -1; }
    strcpy(d->s.layers[0].name, "Picture");
    return 0;
}

void drawing_touch(Drawing *d, int x, int y, int w, int h) {
    int x1 = least(x + w, d->s.w), y1 = least(y + h, d->s.h);
    x = most(x, 0), y = most(y, 0);
    if (x >= x1 || y >= y1) return;
    if (d->x1 <= d->x0) d->x0 = x, d->y0 = y, d->x1 = x1, d->y1 = y1;
    else d->x0 = least(d->x0, x), d->y0 = least(d->y0, y), d->x1 = most(d->x1, x1), d->y1 = most(d->y1, y1);
}
static void touch_all(Drawing *d) { drawing_touch(d, 0, 0, d->s.w, d->s.h); }

static void forget_first(DrawState *list, int *count) {
    state_free(&list[0]);
    memmove(list, list + 1, (size_t)--*count * sizeof(DrawState));
}
static int step(Drawing *d) {
    if (d->begun) drawing_end(d); /* (a stroke ends with whatever comes next) */
    while (d->redo_count) state_free(&d->redo[--d->redo_count]);
    while (d->undo_count && (d->undo_count >= MOST_STEPS || tiles_there > MOST_TILES)) forget_first(d->undo, &d->undo_count);
    d->changes++;
    if (state_same(&d->undo[d->undo_count], &d->s) != 0) return -1;
    d->undo_count++;
    return 0;
}
void drawing_step(Drawing *d) { step(d); }
static int step_over(Drawing *d, DrawState *from, int *from_count, DrawState *to, int *to_count) {
    if (d->begun) drawing_end(d);
    if (d->begun) drawing_end(d);
    drawing_drop(d);
    if (!*from_count) return 0;
    if (*to_count >= MOST_STEPS) forget_first(to, to_count);
    to[(*to_count)++] = d->s; /* (moved, not copied) */
    d->s = from[--*from_count];
    d->changes++;
    d->x0 = d->x1 = 0; /* (the size may be another one) */
    touch_all(d);
    return 1;
}
int drawing_undo(Drawing *d) { return step_over(d, d->undo, &d->undo_count, d->redo, &d->redo_count); }
int drawing_redo(Drawing *d) { return step_over(d, d->redo, &d->redo_count, d->undo, &d->undo_count); }

unsigned drawing_get(const DrawLayer *l, const DrawState *s, int x, int y) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return 0;
    const unsigned *r = row_read(l, s->w, x, y);
    return r ? *r : 0;
}
void drawing_set(Drawing *d, int layer, int x, int y, unsigned v) {
    if (x < 0 || y < 0 || x >= d->s.w || y >= d->s.h) return;
    unsigned *r = row_write(&d->s.layers[layer], d->s.w, x, y);
    if (r) *r = v;
}

/* ---------------------------------------------------------------- mixing */

/* A colour of strength a over another. */
static unsigned over(unsigned under, unsigned color, unsigned a) {
    unsigned ua = under >> 24;
    if (!a) return under;
    if (a == 255) return 0xFF000000 | (color & 0xFFFFFF);
    unsigned rest = div255(ua * (255 - a)), all = a + rest, out = all << 24;
    if (ua == 255) { /* (the usual case) */
        for (int s = 0; s < 24; s += 8) out |= div255((color >> s & 255) * a + (under >> s & 255) * (255 - a)) << s;
        return out;
    }
    for (int s = 0; s < 24; s += 8) out |= ((color >> s & 255) * a + (under >> s & 255) * rest + all / 2) / all << s;
    return out;
}
static unsigned weaker(unsigned v, unsigned a) { return div255((v >> 24) * a) << 24 | (v & 0xFFFFFF); }

static unsigned mixed(int mode, unsigned b, unsigned s) { /* one channel: b is under s */
    switch (mode) {
    case DRAW_MULTIPLY: return div255(b * s);
    case DRAW_SCREEN: return b + s - div255(b * s);
    case DRAW_DARKEN: return b < s ? b : s;
    case DRAW_LIGHTEN: return b > s ? b : s;
    case DRAW_ADD: return b + s > 255 ? 255 : b + s;
    case DRAW_DIFFERENCE: return b > s ? b - s : s - b;
    case DRAW_OVERLAY: return b < 128 ? div255(2 * b * s) : 255 - div255(2 * (255 - b) * (255 - s));
    }
    return s;
}
static unsigned over_mode(unsigned under, unsigned v, unsigned a, int mode) {
    unsigned ua = under >> 24;
    if (mode == DRAW_NORMAL || !ua || !a) return over(under, v, a);
    unsigned c = 0;
    for (int s = 0; s < 24; s += 8) {
        unsigned x = v >> s & 255;
        c |= div255(x * (255 - ua) + mixed(mode, under >> s & 255, x) * ua) << s;
    }
    return over(under, c, a);
}

void drawing_show(const Drawing *d, int x, int y, int w, int h, unsigned *to, int stride) {
    const DrawState *s = &d->s;
    for (int row = 0; row < h; row++) memset(to + (size_t)row * (size_t)stride, 0, (size_t)w * 4);
    for (int i = 0; i < s->count; i++) {
        const DrawLayer *l = &s->layers[i];
        if (l->hidden || !l->strength) continue;
        const unsigned *lift = i == s->now ? d->lshown : NULL;
        for (int row = most(0, -y); row < h && y + row < s->h; row++) {
            unsigned *out = to + (size_t)row * (size_t)stride;
            int py = y + row, floats = lift && py >= d->ly && py < d->ly + d->lshow_h;
            for (int px = most(x, 0), end; px < x + w && px < s->w; px = end) {
                end = least(least((px / T + 1) * T, s->w), x + w);
                const unsigned *r = row_read(l, s->w, px, py);
                if (!r && !floats) continue;
                for (int k = px; k < end; k++) {
                    unsigned v = r ? r[k - px] : 0;
                    if (floats && k >= d->lx && k < d->lx + d->lshow_w) {
                        unsigned f = lift[(size_t)(py - d->ly) * (size_t)d->lshow_w + (size_t)(k - d->lx)];
                        v = over(v, f, f >> 24);
                    }
                    if (!(v >> 24)) continue;
                    unsigned a = l->strength == 255 ? v >> 24 : div255((v >> 24) * (unsigned)l->strength);
                    out[k - x] = over_mode(out[k - x], v, a, l->mode);
                }
            }
        }
    }
}
int drawing_flat(const Drawing *d, image *out) {
    out->width = d->s.w, out->height = d->s.h;
    if (!(out->pixels = malloc((size_t)d->s.w * (size_t)d->s.h * 4))) return -1;
    drawing_show(d, 0, 0, d->s.w, d->s.h, out->pixels, d->s.w);
    return 0;
}

/* ---------------------------------------------------------------- painting */

static unsigned chosen_at(const DrawState *s, int x, int y) { return s->chosen ? s->chosen[(size_t)y * (size_t)s->w + (size_t)x] : 255; }

int drawing_begin(Drawing *d) {
    if (d->begun) drawing_end(d);
    drawing_put_down(d);
    if (d->s.layers[d->s.now].hidden) return -1;
    if (!(d->cover = calloc((size_t)d->s.w * (size_t)d->s.h, 1))) return -1;
    if (step(d) != 0) { free(d->cover), d->cover = NULL; return -1; }
    d->begun = 1;
    d->cx0 = d->cy0 = 1 << 30, d->cx1 = d->cy1 = 0;
    return 0;
}
void drawing_end(Drawing *d) {
    free(d->cover);
    d->cover = NULL, d->begun = 0;
}

/* The layer in this part: as it was at the beginning, with the colour as
   strong as `cover` says. */
static void paint_cover(Drawing *d, unsigned color, int erase, int x0, int y0, int x1, int y1) {
    DrawState *s = &d->s;
    const DrawLayer *was = &d->undo[d->undo_count - 1].layers[s->now];
    DrawLayer *l = &s->layers[s->now];
    x0 = most(x0, 0), y0 = most(y0, 0), x1 = least(x1, s->w), y1 = least(y1, s->h);
    unsigned strong = color >> 24;
    for (int y = y0; y < y1; y++)
        for (int x = x0, end; x < x1; x = end) {
            end = least((x / T + 1) * T, x1);
            const unsigned *old = row_read(was, s->w, x, y);
            const unsigned char *c = d->cover + (size_t)y * (size_t)s->w;
            int any = row_read(l, s->w, x, y) != old; /* (painted on already) */
            for (int k = x; k < end && !any; k++) any = c[k];
            if (!any) continue;
            unsigned *r = row_write(l, s->w, x, y);
            if (!r) return;
            for (int k = x; k < end; k++) {
                unsigned o = old ? old[k - x] : 0, a = c[k];
                if (a) a = div255(div255(a * strong) * chosen_at(s, k, y));
                r[k - x] = !a ? o : erase ? weaker(o, 255 - a) : over(o, color, a);
            }
        }
    drawing_touch(d, x0, y0, x1 - x0, y1 - y0);
}

static float brush_cover(const DrawBrush *b, float far) { /* far: from the middle of the stroke */
    float r = b->size / 2.0f;
    if (!b->soft) return between(r - far + 0.5f, 0, 1);
    float edge = r * b->soft / 100 + 1, t = between((r + 0.5f - far) / edge, 0, 1);
    return t * t * (3 - 2 * t);
}

static void cover_put(Drawing *d, int x, int y, float c) {
    unsigned char *at = &d->cover[(size_t)y * (size_t)d->s.w + (size_t)x], v = (unsigned char)(c * 255 + 0.5f);
    if (v > *at) *at = v;
}
static void capsule(Drawing *d, const DrawBrush *b, float x0, float y0, float x1, float y1, int *box) {
    float reach = b->size / 2.0f + 1.5f, dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy;
    int ax = most((int)between((x0 < x1 ? x0 : x1) - reach, 0, 1e6f), 0), bx = least((int)between((x0 < x1 ? x1 : x0) + reach, 0, 1e6f) + 1, d->s.w);
    int ay = most((int)between((y0 < y1 ? y0 : y1) - reach, 0, 1e6f), 0), by = least((int)between((y0 < y1 ? y1 : y0) + reach, 0, 1e6f) + 1, d->s.h);
    for (int y = ay; y < by; y++)
        for (int x = ax; x < bx; x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0, t = len > 0 ? between((px * dx + py * dy) / len, 0, 1) : 0;
            px -= t * dx, py -= t * dy;
            float far = px * px + py * py;
            if (far >= reach * reach) continue;
            float c = brush_cover(b, root(far));
            if (c > 0) cover_put(d, x, y, c);
        }
    box[0] = least(box[0], ax), box[1] = least(box[1], ay), box[2] = most(box[2], bx), box[3] = most(box[3], by);
}
static void covered(Drawing *d, const int *box) {
    d->cx0 = least(d->cx0, box[0]), d->cy0 = least(d->cy0, box[1]), d->cx1 = most(d->cx1, box[2]), d->cy1 = most(d->cy1, box[3]);
}

void drawing_line(Drawing *d, const DrawBrush *b, float x0, float y0, float x1, float y1) {
    int box[4] = {1 << 30, 1 << 30, 0, 0};
    if (!d->begun) return;
    capsule(d, b, x0, y0, x1, y1, box);
    covered(d, box);
    paint_cover(d, b->color, b->erase, box[0], box[1], box[2], box[3]);
}

/* How far outside a shape in the box (0, 0, w, h) a point is (inside: < 0). */
static float outside(int shape, float px, float py, float w, float h) {
    float a = w / 2, b = h / 2, x = absolute(px - a), y = absolute(py - b);
    if (shape == DRAW_ELLIPSE) {
        if (a < 0.01f || b < 0.01f) return 1e6f;
        float f = root(x * x / (a * a) + y * y / (b * b)), g = root(x * x / (a * a * a * a) + y * y / (b * b * b * b));
        return g > 0 ? f * (f - 1) / g : -(a < b ? a : b);
    }
    float r = shape == DRAW_ROUND ? (a < b ? a : b) * 0.4f : 0, qx = x - a + r, qy = y - b + r;
    float in = qx > qy ? qx : qy, ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    return (in < 0 ? in : 0) + root(ox * ox + oy * oy) - r;
}

void drawing_shape(Drawing *d, const DrawBrush *b, int shape, int filled, float x0, float y0, float x1, float y1) {
    if (!d->begun) return;
    int was[4] = {d->cx0, d->cy0, d->cx1, d->cy1}, box[4] = {1 << 30, 1 << 30, 0, 0};
    for (int y = was[1]; y < was[3]; y++) if (was[2] > was[0]) memset(d->cover + (size_t)y * (size_t)d->s.w + was[0], 0, (size_t)(was[2] - was[0]));
    if (shape == DRAW_LINE) capsule(d, b, x0, y0, x1, y1, box);
    else if (shape == DRAW_ARROW) {
        float dx = x1 - x0, dy = y1 - y0, far = root(dx * dx + dy * dy), head = 10 + b->size * 3.0f;
        if (far >= 1) {
            if (head > far) head = far;
            dx /= far, dy /= far;
            float bx = x1 - dx * head, by = y1 - dy * head;
            if (far > head) capsule(d, b, x0, y0, bx + dx * head / 4, by + dy * head / 4, box);
            int ax = (int)between(x1 - head * 1.5f, 0, 1e6f), ay = (int)between(y1 - head * 1.5f, 0, 1e6f), ex = least((int)between(x1 + head * 1.5f, 0, 1e6f) + 1, d->s.w), ey = least((int)between(y1 + head * 1.5f, 0, 1e6f) + 1, d->s.h);
            for (int y = ay; y < ey; y++)
                for (int x = ax; x < ex; x++) {
                    float mx = x + 0.5f - bx, my = y + 0.5f - by, along = mx * dx + my * dy, off = absolute(mx * dy - my * dx);
                    float c = between(((head - along) * 0.5f - off) * 0.894f + 0.5f, 0, 1) * between(along + 0.5f, 0, 1);
                    if (c > 0) cover_put(d, x, y, c);
                }
            box[0] = least(box[0], ax), box[1] = least(box[1], ay), box[2] = most(box[2], ex), box[3] = most(box[3], ey);
        }
    } else {
        float lx = x0 < x1 ? x0 : x1, ly = y0 < y1 ? y0 : y1, w = absolute(x1 - x0), h = absolute(y1 - y0);
        int ax = (int)between(lx - 1, 0, 1e6f), ay = (int)between(ly - 1, 0, 1e6f), ex = least((int)between(lx + w + 2, 0, 1e6f), d->s.w), ey = least((int)between(ly + h + 2, 0, 1e6f), d->s.h);
        for (int y = ay; y < ey; y++)
            for (int x = ax; x < ex; x++) {
                float o = outside(shape, x + 0.5f - lx, y + 0.5f - ly, w, h), c = between(0.5f - o, 0, 1);
                if (!filled) c *= between(o + b->size + 0.5f, 0, 1);
                if (c > 0) cover_put(d, x, y, c);
            }
        box[0] = ax, box[1] = ay, box[2] = ex, box[3] = ey;
    }
    d->cx0 = box[0], d->cy0 = box[1], d->cx1 = box[2], d->cy1 = box[3];
    paint_cover(d, b->color, b->erase, least(was[0], box[0]), least(was[1], box[1]), most(was[2], box[2]), most(was[3], box[3]));
}

void drawing_gradient(Drawing *d, unsigned from, unsigned to, int round, float x0, float y0, float x1, float y1) {
    if (!d->begun) return;
    DrawState *s = &d->s;
    const DrawLayer *was = &d->undo[d->undo_count - 1].layers[s->now];
    float dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy, far = root(len);
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x += T) {
            int end = least(T, s->w - x);
            const unsigned *old = row_read(was, s->w, x, y);
            unsigned *r = row_write(&s->layers[s->now], s->w, x, y);
            if (!r) return;
            for (int k = 0; k < end; k++) {
                float px = x + k + 0.5f - x0, py = y + 0.5f - y0;
                float t = len <= 0 ? 1 : between(round ? root(px * px + py * py) / far : (px * dx + py * dy) / len, 0, 1);
                float fa = (from >> 24) * (1 - t), ta = (to >> 24) * t, a = fa + ta;
                unsigned v = 0;
                for (int c = 0; c < 24 && a > 0; c += 8) v |= (unsigned)(((from >> c & 255) * fa + (to >> c & 255) * ta) / a + 0.5f) << c;
                unsigned o = old ? old[k] : 0;
                r[k] = over(o, v, div255((unsigned)(a + 0.5f) * chosen_at(s, x + k, y)));
            }
        }
    touch_all(d);
}

/* ---- what hangs together ---- */

static int apart(unsigned a, unsigned b) { /* 0 to 255; nothing at all is like nothing at all, whatever its colour */
    unsigned aa = a >> 24, ba = b >> 24;
    int d = aa > ba ? (int)(aa - ba) : (int)(ba - aa);
    for (int s = 0; s < 24; s += 8) {
        int x = (int)div255((a >> s & 255) * aa) - (int)div255((b >> s & 255) * ba);
        d = most(d, x < 0 ? -x : x);
    }
    return d;
}

/* 255 where it is, in a new w * h; NULL: no memory, or outside. */
static unsigned char *together(const Drawing *d, int x, int y, int near, int all) {
    int w = d->s.w, h = d->s.h, top = 0, room = 1024;
    if (x < 0 || y < 0 || x >= w || y >= h) return NULL;
    unsigned *px;
    if (all) {
        image flat;
        if (drawing_flat(d, &flat) != 0) return NULL;
        px = flat.pixels;
    } else px = layer_load(&d->s.layers[d->s.now], w, h);
    unsigned char *mask = calloc((size_t)w * (size_t)h, 1);
    int *todo = malloc((size_t)room * sizeof(int));
    if (!px || !mask || !todo) { free(px), free(mask), free(todo); return NULL; }
    unsigned is = px[(size_t)y * (size_t)w + (size_t)x];
    todo[top++] = y * w + x;
    while (top) { /* whole runs along a row */
        int at = todo[--top], cy = at / w, a = at % w, b = a;
        unsigned *row = px + (size_t)cy * (size_t)w;
        unsigned char *m = mask + (size_t)cy * (size_t)w;
        if (m[a]) continue;
        while (a > 0 && !m[a - 1] && apart(row[a - 1], is) <= near) a--;
        while (b + 1 < w && !m[b + 1] && apart(row[b + 1], is) <= near) b++;
        memset(m + a, 255, (size_t)(b - a + 1));
        for (int ny = cy - 1; ny <= cy + 1; ny += 2) {
            if (ny < 0 || ny >= h) continue;
            for (int k = a, in = 0; k <= b; k++) {
                int ok = !mask[(size_t)ny * (size_t)w + (size_t)k] && apart(px[(size_t)ny * (size_t)w + (size_t)k], is) <= near;
                if (ok && !in) {
                    if (top == room) {
                        int *more = realloc(todo, (size_t)(room *= 2) * sizeof(int));
                        if (!more) { free(px), free(mask), free(todo); return NULL; }
                        todo = more;
                    }
                    todo[top++] = ny * w + k;
                }
                in = ok;
            }
        }
    }
    free(px), free(todo);
    return mask;
}

void drawing_fill(Drawing *d, int x, int y, unsigned color, int near, int all) {
    drawing_put_down(d);
    unsigned char *mask = together(d, x, y, near, all);
    if (!mask) return;
    if (drawing_begin(d) == 0) {
        memcpy(d->cover, mask, (size_t)d->s.w * (size_t)d->s.h);
        paint_cover(d, color, 0, 0, 0, d->s.w, d->s.h);
        drawing_end(d);
    }
    free(mask);
}
void drawing_stencil(Drawing *d, const unsigned char *cover, int w, int h, int x, int y, unsigned color) {
    if (drawing_begin(d) != 0) return;
    for (int r = most(0, -y); r < h && y + r < d->s.h; r++)
        for (int k = most(0, -x); k < w && x + k < d->s.w; k++) d->cover[(size_t)(y + r) * (size_t)d->s.w + (size_t)(x + k)] = cover[(size_t)r * (size_t)w + (size_t)k];
    paint_cover(d, color, 0, x, y, x + w, y + h);
    drawing_end(d);
}

/* ---------------------------------------------------------------- choosing */

static void choose(Drawing *d, int how, unsigned char *mask) { /* takes the mask */
    DrawState *s = &d->s;
    size_t n = (size_t)s->w * (size_t)s->h, some = 0;
    if (!mask) return;
    if (how == CHOOSE_MORE && s->chosen) for (size_t i = 0; i < n; i++) mask[i] = mask[i] > s->chosen[i] ? mask[i] : s->chosen[i];
    if (how == CHOOSE_LESS)
        for (size_t i = 0; i < n; i++) {
            unsigned char had = s->chosen ? s->chosen[i] : 255, left = (unsigned char)(255 - mask[i]);
            mask[i] = had < left ? had : left;
        }
    for (size_t i = 0; i < n; i++) some += mask[i] != 0;
    free(s->chosen);
    s->chosen = mask;
    if (!some) free(mask), s->chosen = NULL;
    touch_all(d);
}
static unsigned char *mask_new(const Drawing *d) { return calloc((size_t)d->s.w * (size_t)d->s.h, 1); }

void drawing_choose_shape(Drawing *d, int how, int shape, int x0, int y0, int x1, int y1) {
    drawing_put_down(d);
    unsigned char *mask = mask_new(d);
    int lx = least(x0, x1), ly = least(y0, y1), w = most(x0, x1) - lx, h = most(y0, y1) - ly;
    for (int y = most(ly, 0); mask && y < ly + h && y < d->s.h; y++)
        for (int x = most(lx, 0); x < lx + w && x < d->s.w; x++)
            mask[(size_t)y * (size_t)d->s.w + (size_t)x] = shape != DRAW_ELLIPSE ? 255 : (unsigned char)(between(0.5f - outside(DRAW_ELLIPSE, x + 0.5f - lx, y + 0.5f - ly, w, h), 0, 1) * 255);
    choose(d, how, mask);
}

void drawing_choose_around(Drawing *d, int how, const float *xy, int points) {
    drawing_put_down(d);
    int w = d->s.w, h = d->s.h;
    unsigned char *mask = mask_new(d);
    float *cross = malloc((size_t)(points + 1) * sizeof(float));
    unsigned short *sum = malloc((size_t)(w + 1) * 2);
    for (int y = 0; mask && cross && sum && points > 2 && y < h; y++) {
        memset(sum, 0, (size_t)(w + 1) * 2);
        for (int sub = 0; sub < 4; sub++) {
            float at = y + 0.125f + sub * 0.25f;
            int n = 0;
            for (int i = 0; i < points; i++) {
                const float *a = xy + 2 * i, *b = xy + 2 * ((i + 1) % points);
                if ((a[1] <= at) == (b[1] <= at)) continue;
                float x = a[0] + (at - a[1]) * (b[0] - a[0]) / (b[1] - a[1]);
                int k = n++;
                for (; k > 0 && cross[k - 1] > x; k--) cross[k] = cross[k - 1];
                cross[k] = x;
            }
            for (int i = 0; i + 1 < n; i += 2) {
                float a = between(cross[i], 0, w), b = between(cross[i + 1], 0, w);
                for (int x = (int)a; x < w && x < b; x++) {
                    float l = a > x ? a : x, r = b < x + 1 ? b : x + 1;
                    if (r > l) sum[x] = (unsigned short)(sum[x] + (r - l) * 63.75f + 0.5f);
                }
            }
        }
        for (int x = 0; x < w; x++) mask[(size_t)y * (size_t)w + (size_t)x] = (unsigned char)least(sum[x], 255);
    }
    int ok = cross && sum;
    free(cross), free(sum);
    if (!ok) free(mask);
    else choose(d, how, mask);
}
void drawing_choose_alike(Drawing *d, int how, int x, int y, int near, int all) {
    drawing_put_down(d);
    choose(d, how, together(d, x, y, near, all));
}
void drawing_choose_all(Drawing *d) {
    drawing_put_down(d);
    unsigned char *mask = mask_new(d);
    if (mask) memset(mask, 255, (size_t)d->s.w * (size_t)d->s.h);
    choose(d, CHOOSE_NEW, mask);
}
void drawing_choose_none(Drawing *d) {
    drawing_put_down(d);
    free(d->s.chosen), d->s.chosen = NULL;
    touch_all(d);
}
void drawing_choose_others(Drawing *d) {
    if (!d->s.chosen) { drawing_choose_all(d); return; }
    size_t n = (size_t)d->s.w * (size_t)d->s.h, some = 0;
    for (size_t i = 0; i < n; i++) some += (d->s.chosen[i] = (unsigned char)(255 - d->s.chosen[i])) != 0;
    if (!some) free(d->s.chosen), d->s.chosen = NULL;
    touch_all(d);
}
int drawing_chosen_box(const Drawing *d, int *x, int *y, int *w, int *h) {
    int W = d->s.w, H = d->s.h, x0 = W, y0 = H, x1 = 0, y1 = 0;
    *x = *y = 0, *w = W, *h = H;
    if (!d->s.chosen) return 0;
    for (int r = 0; r < H; r++) {
        const unsigned char *m = d->s.chosen + (size_t)r * (size_t)W;
        int a = 0, b = W;
        while (a < W && !m[a]) a++;
        if (a == W) continue;
        while (!m[b - 1]) b--;
        x0 = least(x0, a), x1 = most(x1, b), y0 = least(y0, r), y1 = r + 1;
    }
    *x = x0, *y = y0, *w = x1 - x0, *h = y1 - y0;
    return 1;
}

/* ---------------------------------------------------------------- other sizes */

/* From sw x sh to dw x dh: the mean of what a pixel covers, or between the
   nearest when it gets larger. Transparent pixels do not colour the others. */
typedef struct { int from, count; float *weight; } Reach;
static Reach *reaches(int from, int to, float **weights) {
    Reach *r = malloc((size_t)to * sizeof(Reach));
    float scale = (float)from / to, half = scale > 1 ? scale / 2 + 0.5f : 1;
    int room = (int)(2 * half) + 3;
    float *w = *weights = malloc((size_t)to * (size_t)room * sizeof(float));
    if (!r || !w) { free(r), free(w); return NULL; }
    for (int i = 0; i < to; i++, w += room) {
        float middle = (i + 0.5f) * scale, sum = 0;
        int a = most((int)between(middle - half - 0.5f, 0, 1e6f), 0), n = 0;
        r[i].from = a, r[i].weight = w;
        for (; n < room && a + n < from; n++) {
            float c = a + n + 0.5f, v;
            if (scale > 1) { /* how much of the source pixel is covered */
                float lo = middle - scale / 2, hi = middle + scale / 2;
                v = (c + 0.5f < hi ? c + 0.5f : hi) - (c - 0.5f > lo ? c - 0.5f : lo);
            } else v = 1 - absolute(c - middle);
            if (v < 0) v = 0;
            if (v == 0 && c > middle) break;
            w[n] = v, sum += v;
        }
        r[i].count = n;
        for (int k = 0; k < n; k++) w[k] /= sum > 0 ? sum : 1;
    }
    return r;
}
static unsigned *resized(const unsigned *px, int sw, int sh, int dw, int dh) {
    float *wx, *wy;
    Reach *rx = reaches(sw, dw, &wx), *ry = reaches(sh, dh, &wy);
    float *half = malloc((size_t)dw * (size_t)sh * 16);
    unsigned *out = malloc((size_t)dw * (size_t)dh * 4);
    if (rx && ry && half && out) {
        for (int y = 0; y < sh; y++)
            for (int x = 0; x < dw; x++) {
                float a = 0, r = 0, g = 0, b = 0;
                const unsigned *p = px + (size_t)y * (size_t)sw + rx[x].from;
                for (int k = 0; k < rx[x].count; k++) {
                    float w = rx[x].weight[k] * (p[k] >> 24);
                    a += w, r += w * (p[k] >> 16 & 255), g += w * (p[k] >> 8 & 255), b += w * (p[k] & 255);
                }
                float *h = half + ((size_t)y * (size_t)dw + (size_t)x) * 4;
                h[0] = a, h[1] = r, h[2] = g, h[3] = b;
            }
        for (int y = 0; y < dh; y++)
            for (int x = 0; x < dw; x++) {
                float s[4] = {0};
                for (int k = 0; k < ry[y].count; k++) {
                    const float *h = half + ((size_t)(ry[y].from + k) * (size_t)dw + (size_t)x) * 4, w = ry[y].weight[k];
                    for (int c = 0; c < 4; c++) s[c] += w * h[c];
                }
                unsigned v = (unsigned)(s[0] + 0.5f);
                if (v) v = v << 24 | (unsigned)between(s[1] / s[0] + 0.5f, 0, 255) << 16 | (unsigned)between(s[2] / s[0] + 0.5f, 0, 255) << 8 | (unsigned)between(s[3] / s[0] + 0.5f, 0, 255);
                out[(size_t)y * (size_t)dw + (size_t)x] = v;
            }
    } else free(out), out = NULL;
    if (rx) free(rx), free(wx);
    if (ry) free(ry), free(wy);
    free(half);
    return out;
}

/* ---------------------------------------------------------------- what floats */

static void touch_lift(Drawing *d) { drawing_touch(d, d->lx, d->ly, d->lshow_w, d->lshow_h); }
void drawing_drop(Drawing *d) {
    if (!d->lift) return;
    touch_lift(d);
    if (d->lshown != d->lift) free(d->lshown);
    free(d->lift);
    d->lift = d->lshown = NULL;
}
static void floats(Drawing *d, unsigned *px, int w, int h, int x, int y) {
    drawing_drop(d);
    d->lift = d->lshown = px;
    d->lw = d->lshow_w = w, d->lh = d->lshow_h = h, d->lx = x, d->ly = y;
    touch_lift(d);
}
int drawing_lift_size(Drawing *d, int w, int h) {
    if (!d->lift || w < 1 || h < 1 || w > DRAW_MOST || h > DRAW_MOST) return -1;
    if (w == d->lshow_w && h == d->lshow_h) return 0;
    unsigned *px = w == d->lw && h == d->lh ? d->lift : resized(d->lift, d->lw, d->lh, w, h);
    if (!px) return -1;
    touch_lift(d);
    if (d->lshown != d->lift) free(d->lshown);
    d->lshown = px, d->lshow_w = w, d->lshow_h = h;
    touch_lift(d);
    return 0;
}
void drawing_put_down(Drawing *d) {
    if (!d->lift) return;
    DrawState *s = &d->s;
    for (int y = most(0, -d->ly); y < d->lshow_h && d->ly + y < s->h; y++)
        for (int x = most(0, -d->lx); x < d->lshow_w && d->lx + x < s->w; x++) {
            unsigned v = d->lshown[(size_t)y * (size_t)d->lshow_w + (size_t)x];
            if (!(v >> 24)) continue;
            unsigned *r = row_write(&s->layers[s->now], s->w, d->lx + x, d->ly + y);
            if (r) *r = over(*r, v, v >> 24);
        }
    drawing_drop(d);
}

/* What is chosen of the layer (or of all together), as wide as it is. */
static unsigned *cut_out(const Drawing *d, int all, int *x, int *y, int *w, int *h) {
    const DrawState *s = &d->s;
    if (!drawing_chosen_box(d, x, y, w, h) && !all) { /* everything: what there is on the layer */
        int x0 = s->w, y0 = s->h, x1 = 0, y1 = 0;
        for (int r = 0; r < s->h; r++)
            for (int c = 0; c < s->w; c++) {
                if (c % T == 0 && !row_read(&s->layers[s->now], s->w, c, r)) { c += T - 1; continue; }
                if (drawing_get(&s->layers[s->now], s, c, r) >> 24) x0 = least(x0, c), x1 = most(x1, c + 1), y0 = least(y0, r), y1 = r + 1;
            }
        if (x1 <= x0) return NULL;
        *x = x0, *y = y0, *w = x1 - x0, *h = y1 - y0;
    }
    unsigned *px = malloc((size_t)*w * (size_t)*h * 4);
    if (!px) return NULL;
    if (all) drawing_show(d, *x, *y, *w, *h, px, *w);
    for (int r = 0; r < *h; r++)
        for (int c = 0; c < *w; c++) {
            unsigned *p = &px[(size_t)r * (size_t)*w + (size_t)c], v = all ? *p : drawing_get(&s->layers[s->now], s, *x + c, *y + r);
            *p = weaker(v, chosen_at(s, *x + c, *y + r));
        }
    return px;
}
static void rub_out_chosen(Drawing *d) {
    DrawState *s = &d->s;
    int x, y, w, h;
    drawing_chosen_box(d, &x, &y, &w, &h);
    for (int r = y; r < y + h; r++)
        for (int c = x; c < x + w; c++) {
            unsigned m = chosen_at(s, c, r);
            const unsigned *old = m ? row_read(&s->layers[s->now], s->w, c, r) : NULL;
            unsigned *p = old && *old >> 24 ? row_write(&s->layers[s->now], s->w, c, r) : NULL;
            if (p) *p = weaker(*p, 255 - m);
        }
    drawing_touch(d, x, y, w, h);
}
int drawing_lift(Drawing *d, int copy) {
    int x, y, w, h;
    if (d->lift) return 0;
    unsigned *px = cut_out(d, 0, &x, &y, &w, &h);
    if (!px) return -1;
    drawing_step(d);
    if (!copy) rub_out_chosen(d);
    free(d->s.chosen), d->s.chosen = NULL;
    touch_all(d);
    floats(d, px, w, h, x, y);
    return 0;
}
int drawing_paste(Drawing *d, const image *img, int x, int y) {
    size_t n = (size_t)img->width * (size_t)img->height * 4;
    unsigned *px = malloc(n);
    if (!px) return -1;
    memcpy(px, img->pixels, n);
    if (drawing_layer_add(d, "Pasted") != 0) { free(px); return -1; }
    free(d->s.chosen), d->s.chosen = NULL;
    floats(d, px, img->width, img->height, x, y);
    return 0;
}
int drawing_copy(const Drawing *d, int all, image *out) {
    int x, y;
    if (d->lift && !all) {
        size_t n = (size_t)d->lshow_w * (size_t)d->lshow_h * 4;
        out->width = d->lshow_w, out->height = d->lshow_h;
        if (!(out->pixels = malloc(n))) return -1;
        memcpy(out->pixels, d->lshown, n);
        return 0;
    }
    out->pixels = cut_out(d, all, &x, &y, &out->width, &out->height);
    return out->pixels ? 0 : -1;
}
void drawing_erase(Drawing *d) {
    if (d->lift) { drawing_drop(d); return; } /* (taking it out was the step) */
    drawing_step(d);
    rub_out_chosen(d);
}

/* ---------------------------------------------------------------- layers */

int drawing_layer_add(Drawing *d, const char *name) {
    drawing_put_down(d);
    DrawState *s = &d->s;
    if (s->count == DRAW_LAYERS) return -1;
    DrawTile **tiles = calloc(tile_count(s->w, s->h), sizeof(DrawTile *));
    if (!tiles) return -1;
    drawing_step(d);
    int at = s->now + 1;
    memmove(&s->layers[at + 1], &s->layers[at], (size_t)(s->count - at) * sizeof(DrawLayer));
    DrawLayer *l = &s->layers[at];
    memset(l, 0, sizeof(*l));
    if (name) snprintf(l->name, sizeof(l->name), "%s", name);
    else
        for (int n = s->count + 1, taken = 1; taken; n++) { /* a number no other has */
            snprintf(l->name, sizeof(l->name), "Layer %d", n);
            taken = 0;
            for (int i = 0; i <= s->count; i++) taken |= i != at && !strcmp(s->layers[i].name, l->name);
        }
    l->strength = 255, l->tiles = tiles;
    s->count++, s->now = at;
    return 0;
}
int drawing_layer_copy(Drawing *d) {
    drawing_put_down(d);
    DrawState *s = &d->s;
    DrawLayer copy;
    if (s->count == DRAW_LAYERS || layer_same(&copy, &s->layers[s->now], s->w, s->h) != 0) return -1;
    drawing_step(d);
    int at = s->now + 1;
    memmove(&s->layers[at + 1], &s->layers[at], (size_t)(s->count - at) * sizeof(DrawLayer));
    copy.name[30] = 0;
    size_t n = strlen(copy.name);
    while (n > 0 && ((unsigned char)copy.name[n - 1] & 0xC0) == 0x80) n--; /* (no half letter at the end) */
    if (strlen(copy.name) == 30 && n && (unsigned char)copy.name[n - 1] >= 0xC0) copy.name[n - 1] = 0;
    s->layers[at] = copy;
    snprintf(s->layers[at].name, sizeof(copy.name), "%s copy", copy.name);
    s->count++, s->now = at;
    touch_all(d);
    return 0;
}
void drawing_layer_remove(Drawing *d) {
    drawing_put_down(d);
    DrawState *s = &d->s;
    if (s->count < 2) return;
    drawing_step(d);
    layer_free(&s->layers[s->now], s->w, s->h);
    memmove(&s->layers[s->now], &s->layers[s->now + 1], (size_t)(--s->count - s->now) * sizeof(DrawLayer));
    if (s->now >= s->count) s->now = s->count - 1;
    else if (s->now) s->now--;
    touch_all(d);
}
void drawing_layer_move(Drawing *d, int by) {
    drawing_put_down(d);
    DrawState *s = &d->s;
    int to = s->now + by;
    if (to < 0 || to >= s->count || !by) return;
    drawing_step(d);
    DrawLayer l = s->layers[s->now];
    for (int i = s->now; i != to; i += by > 0 ? 1 : -1) s->layers[i] = s->layers[i + (by > 0 ? 1 : -1)];
    s->layers[to] = l;
    s->now = to;
    touch_all(d);
}
static int join(DrawState *s, int upper) { /* with the one below it, which keeps its name, strength and mode */
    DrawLayer *u = &s->layers[upper], *l = &s->layers[upper - 1];
    unsigned *a = layer_load(l, s->w, s->h), *b = layer_load(u, s->w, s->h);
    int ok = a && b;
    if (ok && !u->hidden)
        for (size_t i = 0; i < (size_t)s->w * (size_t)s->h; i++) a[i] = over_mode(a[i], b[i], div255((b[i] >> 24) * (unsigned)u->strength), u->mode);
    DrawTile **old = l->tiles;
    ok = ok && layer_store(l, a, s->w, s->h) == 0;
    free(a), free(b);
    if (!ok) return -1;
    DrawLayer gone = {.tiles = old};
    layer_free(&gone, s->w, s->h);
    layer_free(u, s->w, s->h);
    memmove(u, u + 1, (size_t)(--s->count - upper) * sizeof(DrawLayer));
    if (s->now >= upper) s->now--;
    return 0;
}
int drawing_layer_join(Drawing *d) {
    drawing_put_down(d);
    if (!d->s.now) return -1;
    drawing_step(d);
    touch_all(d);
    return join(&d->s, d->s.now);
}
void drawing_join_all(Drawing *d) {
    drawing_put_down(d);
    DrawState *s = &d->s;
    image flat;
    if (s->count < 2 || drawing_flat(d, &flat) != 0) return;
    drawing_step(d);
    DrawLayer one = s->layers[0];
    if (layer_store(&one, flat.pixels, s->w, s->h) == 0) {
        for (int i = 0; i < s->count; i++) layer_free(&s->layers[i], s->w, s->h);
        one.hidden = one.mode = 0, one.strength = 255;
        s->layers[0] = one;
        s->count = 1, s->now = 0;
    }
    image_free(&flat);
    touch_all(d);
}

/* ---------------------------------------------------------------- the whole */

/* Each layer made anew, w x h, by `make` (a new buffer, or NULL). */
typedef unsigned *(*Maker)(const unsigned *px, int w, int h, int to_w, int to_h, const int *how);
static int make_anew(Drawing *d, int w, int h, Maker make, const int *how) {
    DrawState *s = &d->s, now = *s;
    if (w < 1 || h < 1 || w > DRAW_MOST || h > DRAW_MOST) return -1;
    drawing_step(d);
    now.count = 0, now.chosen = NULL, now.w = w, now.h = h;
    for (int i = 0; i < s->count; i++) {
        unsigned *px = layer_load(&s->layers[i], s->w, s->h), *to = px ? make(px, s->w, s->h, w, h, how) : NULL;
        now.layers[i] = s->layers[i];
        int ok = to && layer_store(&now.layers[i], to, w, h) == 0;
        free(px), free(to);
        if (!ok) { state_free(&now); return -1; }
        now.count++;
    }
    state_free(s);
    *s = now;
    d->x0 = d->x1 = 0;
    touch_all(d);
    return 0;
}
static unsigned *turned(const unsigned *px, int w, int h, int to_w, int to_h, const int *how) {
    unsigned *to = malloc((size_t)w * (size_t)h * 4);
    for (int y = 0; to && y < to_h; y++)
        for (int x = 0; x < to_w; x++) {
            int sx = *how == DRAW_TURN_RIGHT ? y : *how == DRAW_TURN_LEFT ? w - 1 - y : *how == DRAW_UPSIDE ? x : w - 1 - x;
            int sy = *how == DRAW_TURN_RIGHT ? h - 1 - x : *how == DRAW_TURN_LEFT ? x : *how == DRAW_MIRROR ? y : h - 1 - y;
            to[(size_t)y * (size_t)to_w + (size_t)x] = px[(size_t)sy * (size_t)w + (size_t)sx];
        }
    return to;
}
static unsigned *scaled(const unsigned *px, int w, int h, int to_w, int to_h, const int *how) { return (void)how, resized(px, w, h, to_w, to_h); }
static unsigned *moved(const unsigned *px, int w, int h, int to_w, int to_h, const int *how) {
    unsigned *to = malloc((size_t)to_w * (size_t)to_h * 4);
    for (size_t i = 0; to && i < (size_t)to_w * (size_t)to_h; i++) to[i] = (unsigned)how[2];
    for (int y = most(0, -how[1]); to && y < h && y + how[1] < to_h; y++) {
        int x = most(0, -how[0]), n = least(w, to_w - how[0]) - x;
        if (n > 0) memcpy(to + (size_t)(y + how[1]) * (size_t)to_w + x + how[0], px + (size_t)y * (size_t)w + x, (size_t)n * 4);
    }
    return to;
}
int drawing_turn(Drawing *d, int how) {
    int side = how == DRAW_TURN_RIGHT || how == DRAW_TURN_LEFT;
    if (!d->lift) return make_anew(d, side ? d->s.h : d->s.w, side ? d->s.w : d->s.h, turned, &how);
    int w = side ? d->lh : d->lw, h = side ? d->lw : d->lh, show_w = side ? d->lshow_h : d->lshow_w, show_h = side ? d->lshow_w : d->lshow_h;
    int x = d->lx + (d->lshow_w - show_w) / 2, y = d->ly + (d->lshow_h - show_h) / 2; /* (around its middle) */
    unsigned *px = turned(d->lift, d->lw, d->lh, w, h, &how);
    if (!px) return -1;
    floats(d, px, w, h, x, y);
    return drawing_lift_size(d, show_w, show_h);
}
int drawing_scale(Drawing *d, int w, int h) { return drawing_put_down(d), make_anew(d, w, h, scaled, NULL); }
int drawing_paper(Drawing *d, int w, int h, int x, int y) {
    int how[3] = {x, y, 0};
    return drawing_put_down(d), make_anew(d, w, h, moved, how);
}
int drawing_crop(Drawing *d) {
    int x, y, w, h;
    drawing_put_down(d);
    if (!drawing_chosen_box(d, &x, &y, &w, &h)) return -1;
    return drawing_paper(d, w, h, -x, -y);
}

/* ---------------------------------------------------------------- looks */

/* One pass of a mean over 2 * r + 1 pixels, of numbers with the colour
   multiplied, every `step` one of `n`. */
static void mean_pass(const unsigned short *in, unsigned short *out, int n, size_t step, int r) {
    for (int c = 0; c < 4; c++) {
        u64 sum = 0;
        unsigned all = (unsigned)(2 * r + 1);
        for (int i = -r; i <= r; i++) sum += i >= 0 && i < n ? in[(size_t)i * step * 4 + (size_t)c] : 0;
        for (int i = 0; i < n; i++) {
            out[(size_t)i * step * 4 + (size_t)c] = (unsigned short)((sum + all / 2) / all);
            if (i + r + 1 < n) sum += in[(size_t)(i + r + 1) * step * 4 + (size_t)c];
            if (i - r >= 0) sum -= in[(size_t)(i - r) * step * 4 + (size_t)c];
        }
    }
}
static unsigned *blurred(const unsigned *px, int w, int h, int amount) {
    size_t n = (size_t)w * (size_t)h;
    unsigned short *a = malloc(n * 8), *b = malloc(n * 8), *t;
    unsigned *out = malloc(n * 4);
    if (!a || !b || !out) { free(a), free(b), free(out); return NULL; }
    for (size_t i = 0; i < n; i++) {
        unsigned al = px[i] >> 24;
        a[i * 4 + 3] = (unsigned short)(al * 255);
        for (int c = 0; c < 3; c++) a[i * 4 + (size_t)c] = (unsigned short)((px[i] >> 8 * c & 255) * al);
    }
    for (int pass = 0; pass < 3; pass++) { /* (three of them look like the real thing) */
        for (int y = 0; y < h; y++) mean_pass(a + (size_t)y * (size_t)w * 4, b + (size_t)y * (size_t)w * 4, w, 1, amount);
        t = a, a = b, b = t;
        for (int x = 0; x < w; x++) mean_pass(a + (size_t)x * 4, b + (size_t)x * 4, h, (size_t)w, amount);
        t = a, a = b, b = t;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned al = a[i * 4 + 3], v = div255(al) << 24;
        for (int c = 0; c < 3 && al; c++) v |= (unsigned)least(255, (int)((a[i * 4 + (size_t)c] * 255u + al / 2) / al)) << 8 * c;
        out[i] = v;
    }
    free(a), free(b);
    return out;
}
static float sine(float x) { /* degrees */
    x = x * 0.01745329252f;
    float x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
}

int drawing_look(Drawing *d, int look, int amount) {
    drawing_put_down(d);
    DrawState *s = &d->s;
    DrawLayer *l = &s->layers[s->now];
    size_t n = (size_t)s->w * (size_t)s->h;
    unsigned *px = layer_load(l, s->w, s->h), *soft = NULL;
    if (!px) return -1;
    if (look == DRAW_BLUR) amount = most(1, least(50, amount));
    if (look == DRAW_BLUR || look == DRAW_SHARPEN) {
        if (!(soft = blurred(px, s->w, s->h, look == DRAW_BLUR ? amount : 1))) { free(px); return -1; }
    }
    float a = between(amount, look == DRAW_HUE ? -180 : -100, look == DRAW_HUE ? 180 : 100), k = 1;
    if (look == DRAW_CONTRAST) k = a < 0 ? 1 + a / 100 : 1 + a * a / 2500 + a / 100; /* (0 to 6 times) */
    if (look == DRAW_COLOR) k = 1 + a / (a < 0 ? 100 : 50);
    float turn_s = sine(a), turn_c = absolute(a) <= 90 ? sine(90 - absolute(a)) : -sine(absolute(a) - 90);
    for (size_t i = 0; i < n; i++) {
        unsigned v = px[i], m = s->chosen ? s->chosen[i] : 255;
        if (!m || (!(v >> 24) && look != DRAW_BLUR)) continue;
        float r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255, y = 0.299f * r + 0.587f * g + 0.114f * b;
        unsigned alpha = v >> 24;
        switch (look) {
        case DRAW_INVERT: r = 255 - r, g = 255 - g, b = 255 - b; break;
        case DRAW_GREY: r = g = b = y; break;
        case DRAW_LIGHT: r += a * 1.28f, g += a * 1.28f, b += a * 1.28f; break;
        case DRAW_CONTRAST: r = (r - 128) * k + 128, g = (g - 128) * k + 128, b = (b - 128) * k + 128; break;
        case DRAW_COLOR: r = y + (r - y) * k, g = y + (g - y) * k, b = y + (b - y) * k; break;
        case DRAW_HUE: { /* turned around the greys, as bright as before */
            float p = 0.596f * r - 0.274f * g - 0.322f * b, q = 0.211f * r - 0.523f * g + 0.312f * b;
            float p2 = p * turn_c + q * turn_s, q2 = q * turn_c - p * turn_s;
            r = y + 0.956f * p2 + 0.621f * q2, g = y - 0.272f * p2 - 0.647f * q2, b = y - 1.106f * p2 + 1.703f * q2;
            break;
        }
        case DRAW_BLUR: alpha = soft[i] >> 24, r = soft[i] >> 16 & 255, g = soft[i] >> 8 & 255, b = soft[i] & 255; break;
        case DRAW_SHARPEN: r += (r - (soft[i] >> 16 & 255)) * a / 33, g += (g - (soft[i] >> 8 & 255)) * a / 33, b += (b - (soft[i] & 255)) * a / 33; break;
        }
        unsigned to = alpha << 24 | (unsigned)between(r + 0.5f, 0, 255) << 16 | (unsigned)between(g + 0.5f, 0, 255) << 8 | (unsigned)between(b + 0.5f, 0, 255);
        if (m < 255) { /* (between the two, where it is only chosen a little) */
            unsigned va = v >> 24, wa = div255(va * (255 - m)), ta = div255(alpha * m), all = wa + ta, mix = all << 24;
            for (int c = 0; c < 24 && all; c += 8) mix |= ((v >> c & 255) * wa + (to >> c & 255) * ta + all / 2) / all << c;
            to = mix;
        }
        px[i] = to;
    }
    free(soft);
    drawing_step(d);
    DrawTile **old = l->tiles;
    int bad = layer_store(l, px, s->w, s->h);
    free(px);
    if (bad) return -1;
    DrawLayer gone = {.tiles = old};
    layer_free(&gone, s->w, s->h);
    touch_all(d);
    return 0;
}

/* ---------------------------------------------------------------- files */

unsigned char *drawing_ora(const Drawing *d, size_t *len) {
    const DrawState *s = &d->s;
    ZipOut z = {0};
    XmlOut x = {0};
    char name[60];
    image flat, small = {0};
    size_t n;
    if (drawing_flat(d, &flat) != 0) return NULL;
    zip_put(&z, "mimetype", "image/openraster", 16);
    xml_put(&x, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<image version=\"0.0.3\" w=\"%d\" h=\"%d\">\n<stack>\n", s->w, s->h);
    int failed = 0;
    for (int i = s->count - 1; i >= 0; i--) {
        const DrawLayer *l = &s->layers[i];
        unsigned *px = layer_load(l, s->w, s->h);
        unsigned char *png = px ? png_encode(px, s->w, s->h, s->w, 1, &n) : NULL;
        snprintf(name, sizeof(name), "data/layer%d.png", i);
        if (png) zip_put(&z, name, png, n);
        else failed = 1;
        free(px), free(png);
        xml_put(&x, "<layer name=\""), xml_escaped(&x, l->name);
        xml_put(&x, "\" src=\"%s\" x=\"0\" y=\"0\" opacity=\"%d.%03d\" visibility=\"%s\" composite-op=\"%s\"%s/>\n", name, l->strength / 255, l->strength == 255 ? 0 : (l->strength * 1000 + 127) / 255, l->hidden ? "hidden" : "visible",
                ORA_MODES[l->mode], i == s->now ? " selected=\"true\"" : "");
    }
    xml_put(&x, "</stack>\n</image>\n");
    if (x.s) zip_put(&z, "stack.xml", x.s, x.len);
    failed |= x.failed || !x.s;
    free(x.s);
    unsigned char *png = png_encode(flat.pixels, flat.width, flat.height, flat.width, 1, &n);
    if (png) zip_put(&z, "mergedimage.png", png, n);
    failed |= !png;
    free(png);
    int big = most(s->w, s->h), tw = big > 256 ? most(1, s->w * 256 / big) : s->w, th = big > 256 ? most(1, s->h * 256 / big) : s->h;
    small.pixels = resized(flat.pixels, s->w, s->h, tw, th);
    png = small.pixels ? png_encode(small.pixels, tw, th, tw, 1, &n) : NULL;
    if (png) zip_put(&z, "Thumbnails/thumbnail.png", png, n);
    free(png), free(small.pixels), image_free(&flat);
    unsigned char *all = zip_done(&z, len);
    if (failed) free(all), all = NULL;
    return all;
}

int drawing_from_ora(Drawing *d, const unsigned char *data, size_t len, char *error) {
    Xml x;
    size_t n, size;
    int read = 0, now = -1, w = 0, h = 0;
    memset(d, 0, sizeof(*d));
    char *xml = (char *)zip_get(data, len, "stack.xml", &n, 1 << 20), value[200], src[200];
    strcpy(error, "it is not a layered picture (.ora)");
    if (!xml) return -1;
    xml_begin(&x, xml, n);
    DrawLayer found[DRAW_LAYERS]; /* the topmost first */
    for (int what; (what = xml_next(&x)) != XML_END;) {
        if (what != XML_OPEN) continue;
        if (xml_is(&x, "image") && !w) {
            w = xml_number(&x, "w", 0), h = xml_number(&x, "h", 0);
            if (w < 1 || h < 1 || w > DRAW_MOST || h > DRAW_MOST || (i64)w * h > MAX_PIXELS) { strcpy(error, "it is too large"); break; }
        }
        if (!xml_is(&x, "layer") || !w || !xml_attribute(&x, "src", src, sizeof(src))) continue;
        if (read == DRAW_LAYERS) { strcpy(error, "it has too many layers"); goto bad; }
        unsigned char *png = zip_get(data, len, src, &size, 100 << 20);
        image img;
        char why[96];
        if (!png || image_decode(png, size, &img, why) != 0) { free(png); strcpy(error, "one of its layers cannot be read"); goto bad; }
        free(png);
        DrawLayer *l = &found[read];
        memset(l, 0, sizeof(*l));
        l->strength = 255;
        if (xml_attribute(&x, "name", value, sizeof(value))) {
            size_t k = strlen(value) < sizeof(l->name) ? strlen(value) : sizeof(l->name) - 1;
            while (k && k < strlen(value) && ((unsigned char)value[k] & 0xC0) == 0x80) k--;
            memcpy(l->name, value, k);
        }
        if (!l->name[0]) snprintf(l->name, sizeof(l->name), "Layer");
        if (xml_attribute(&x, "opacity", value, sizeof(value))) { /* 0.0 to 1.0 */
            int part = 0, digits = 0;
            const char *p = value;
            while (*p >= '0' && *p <= '9') part = part * 10 + *p++ - '0';
            if (part > 1) part = 1;
            if (*p == '.') for (p++; *p >= '0' && *p <= '9' && digits < 4; p++, digits++) part = part * 10 + *p - '0';
            for (; digits < 4; digits++) part *= 10;
            l->strength = least(255, (part * 255 + 5000) / 10000);
        }
        if (xml_attribute(&x, "visibility", value, sizeof(value))) l->hidden = !strcmp(value, "hidden");
        if (xml_attribute(&x, "composite-op", value, sizeof(value))) for (int m = 0; m < DRAW_MODES; m++) if (!strcmp(value, ORA_MODES[m])) l->mode = m;
        if (now < 0 && xml_attribute(&x, "selected", value, sizeof(value)) && !strcmp(value, "true")) now = read;
        int how[3] = {(int)between(xml_number(&x, "x", 0), -DRAW_MOST, DRAW_MOST), (int)between(xml_number(&x, "y", 0), -DRAW_MOST, DRAW_MOST), 0};
        unsigned *px = moved(img.pixels, img.width, img.height, w, h, how);
        int ok = px && layer_store(l, px, w, h) == 0;
        free(px), image_free(&img);
        if (!ok) { strcpy(error, "there is not enough memory"); goto bad; }
        read++;
    }
    free(xml), xml = NULL;
    if (!read) return -1;
    if (drawing_new(d, w, h, 0) != 0) { strcpy(error, "there is not enough memory"); goto bad; }
    layer_free(&d->s.layers[0], w, h);
    for (int i = 0; i < read; i++) d->s.layers[i] = found[read - 1 - i];
    d->s.count = read, d->s.now = now < 0 ? read - 1 : read - 1 - now;
    return 0;
bad:
    for (int i = 0; i < read; i++) layer_free(&found[i], w, h);
    free(xml);
    return -1;
}
