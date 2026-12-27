/* media/stretch.c - see stretch.h. */
#include "media/stretch.h"

void stretch_reset(Stretch *s) { s->have = 0, s->at = 0, s->next = -1; }
int stretch_held(const Stretch *s) { return s->have > (int)s->at ? s->have - (int)s->at : 0; }

/* How well do the pieces at a and b fit? (every fourth frame is enough) */
static double alike(const Stretch *s, int a, int b) {
    double both = 0, power = 1;
    for (int i = 0; i < STRETCH_HOP; i += 4) {
        int x = s->in[a + i][0] + s->in[a + i][1], y = s->in[b + i][0] + s->in[b + i][1];
        both += (double)x * y, power += (double)y * y;
    }
    return both > 0 ? both * both / power : 0; /* (as the square: no root needed) */
}

int stretch(Stretch *s, const short *in, int n, int percent, short *out) {
    int made = 0;
    if (n > STRETCH_KEEP - s->have) n = STRETCH_KEEP - s->have; /* (cannot be: what is left over is short) */
    memcpy(s->in[s->have], in, (size_t)n * 4);
    s->have += n;
    while (made + STRETCH_HOP <= STRETCH_MOST) {
        int want = (int)s->at, best = want;
        if (want + STRETCH_LOOK + 2 * STRETCH_HOP > s->have || s->next + STRETCH_HOP > s->have) break;
        if (s->next >= 0) {
            double most = -1;
            for (int k = want > STRETCH_LOOK ? want - STRETCH_LOOK : 0; k <= want + STRETCH_LOOK; k += 4) {
                double fit = alike(s, s->next, k);
                if (fit > most) most = fit, best = k;
            }
        }
        for (int i = 0; i < STRETCH_HOP; i++) /* from what would have gone on to the new piece */
            for (int c = 0; c < 2; c++) {
                int fresh = s->in[best + i][c], old = s->next < 0 ? fresh : s->in[s->next + i][c];
                out[(made + i) * 2 + c] = (short)((old * (STRETCH_HOP - i) + fresh * i) / STRETCH_HOP);
            }
        made += STRETCH_HOP;
        s->next = best + STRETCH_HOP;
        s->at += STRETCH_HOP * percent / 100.0;
        /* what nobody looks at any more goes */
        int gone = (int)s->at - STRETCH_LOOK;
        if (gone > s->next) gone = s->next;
        if (gone > s->have) gone = s->have;
        if (gone > 0) {
            memmove(s->in[0], s->in[gone], (size_t)(s->have - gone) * 4);
            s->have -= gone, s->at -= gone, s->next -= gone;
        }
    }
    return made;
}
