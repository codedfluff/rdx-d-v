/* desktop/living.c - backgrounds that move (part of desktop.c). The setting
   living: 1 the bands of light of the drawn backgrounds drift slowly, 2 stars
   twinkle over them, 3 snow falls (these two also over a picture).

   Only what no window covers is drawn, a few times a second, and more seldom
   if that takes long on this computer; nothing at all while the screen is
   locked or dark or a window covers it. */

enum { LIVING_NOT, LIVING_LIGHT, LIVING_STARS, LIVING_SNOW, LIVINGS };

static float swing(float t) { /* about sin(2 pi t) */
    t -= (float)(int)t;
    if (t < 0) t += 1;
    float x = t < 0.5f ? t * 4 - 1 : 3 - t * 4, y = 1 - x * x;
    return t < 0.5f ? y : -y;
}
static unsigned lot(unsigned n) { /* the n-th of a row of numbers without order */
    n = (n ^ 61) ^ n >> 16, n *= 9, n ^= n >> 4, n *= 0x27d4eb2d;
    return n ^ n >> 15;
}
static void glow(canvas *c, int x, int y, int alpha) { /* one pixel nearer to white */
    if (x < 0 || y < 0 || x >= c->width || y >= c->height || alpha <= 0) return;
    unsigned *p = &c->pixels[(size_t)y * (size_t)c->stride + (size_t)x];
    *p = mix(*p, 0xFFFFFF, alpha > 255 ? 255 : alpha);
}

/* What moves, `t` seconds after it began. */
static void living_over(canvas *c, float t) {
    int count = c->width * c->height / 5000;
    if (living == LIVING_STARS)
        for (int i = 0; i < count; i++) {
            unsigned r = lot((unsigned)i * 7 + 1), q = lot(r);
            int x = (int)(r % (unsigned)c->width), y = (int)(q % (unsigned)c->height), big = i % 9 == 0;
            float phase = (float)(q >> 20) / 4096;
            int a = (int)((big ? 170 : 90) + (big ? 80 : 60) * swing(t / (3 + (float)(r >> 28)) + phase));
            glow(c, x, y, a);
            if (big) glow(c, x - 1, y, a / 3), glow(c, x + 1, y, a / 3), glow(c, x, y - 1, a / 3), glow(c, x, y + 1, a / 3);
        }
    if (living == LIVING_SNOW)
        for (int i = 0; i < count; i++) {
            unsigned r = lot((unsigned)i * 5 + 3), q = lot(r);
            int size = 1 + i % 3;
            float fall = (float)(14 + 13 * size) * t + (float)(q % (unsigned)(c->height + 20));
            int y = (int)fall % (c->height + 20) - 10, x = (int)((float)(r % (unsigned)c->width) + 14 * swing(t / (6 + (float)(r >> 29)) + (float)(q >> 20) / 4096));
            for (int j = -size; j <= size; j++)
                for (int k = -size; k <= size; k++) {
                    int d = j * j + k * k, all = size * size + 1;
                    if (d < all) glow(c, x + k, y + j, (110 + 45 * size) * (all - d) / all);
                }
        }
}

/* The parts of the background that show: asked for again. Returns how many pixels. */
static i64 living_touch(Area a, int below, int really) {
    if (a.x1 <= a.x0 || a.y1 <= a.y0) return 0;
    for (int i = below - 1; i >= 0; i--) {
        const Window *w = &windows[order[i]];
        if (!shown(w) || in_flight(order[i]) || appearing[order[i]].since || !w->content.pixels) continue;
        int cw = w->w < w->content.width ? w->w : w->content.width, ch = w->h < w->content.height ? w->h : w->content.height;
        Area in = {w->x > a.x0 ? w->x : a.x0, w->y > a.y0 ? w->y : a.y0, w->x + cw < a.x1 ? w->x + cw : a.x1, w->y + ch < a.y1 ? w->y + ch : a.y1};
        if (in.x1 <= in.x0 || in.y1 <= in.y0) continue;
        return living_touch((Area){a.x0, a.y0, a.x1, in.y0}, i, really) + living_touch((Area){a.x0, in.y1, a.x1, a.y1}, i, really) +
               living_touch((Area){a.x0, in.y0, in.x0, in.y1}, i, really) + living_touch((Area){in.x1, in.y0, a.x1, in.y1}, i, really);
    }
    if (really) touched(a.x0, a.y0, a.x1 - a.x0, a.y1 - a.y0);
    return area_size(&a);
}

static u64 living_next;
static void living_tick(int busy) {
    u64 now = uptime_ms();
    if (!living || locked || blanked || see_through || busy || now < living_next) return;
    if (living == LIVING_LIGHT && own_picture.pixels) return; /* (a picture has no bands) */
    Area all = {0, bar_there() && bar_first ? TASKBAR_H : 0, screen.width, low_end()};
    if (living_touch(all, window_count, 0) < area_size(&all) / 25) { living_next = now + 500; return; }
    draw_wallpaper((float)(now % 100000000) / 1000);
    living_touch(all, window_count, 1);
    u64 took = uptime_ms() - now;
    living_next = now + (took * 8 > 80 ? took * 8 : 80); /* (an eighth of one processor at most) */
}
/* How long until the next picture (for poll), `most` at the most. */
static int living_wait(int most) {
    if (!living || locked || blanked || (living == LIVING_LIGHT && own_picture.pixels)) return most;
    u64 now = uptime_ms();
    int left = living_next > now ? (int)(living_next - now) : 1;
    return left < most ? left : most;
}
