/* media/mdct.c - the transform that MP3, Vorbis, Opus and AAC turn
   frequencies back into sound with. */
#include "libc/math.h"
#include "media/audio.h"

#define PI 3.14159265358979323846

int mdct_new(Mdct *m, int n) {
    int q = n / 4, left = q;
    memset(m, 0, sizeof(*m));
    m->n = n;
    while (left % 4 == 0) m->factors[m->stages++] = 4, left /= 4;
    while (left % 2 == 0) m->factors[m->stages++] = 2, left /= 2;
    while (left % 3 == 0) m->factors[m->stages++] = 3, left /= 3;
    while (left % 5 == 0) m->factors[m->stages++] = 5, left /= 5;
    if (left != 1) return -1;
    m->turn = malloc(sizeof(float) * 2 * (size_t)q);
    m->twist = malloc(sizeof(float) * 2 * (size_t)q);
    m->work = malloc(sizeof(float) * 4 * (size_t)q);
    if (!m->turn || !m->twist || !m->work) {
        mdct_free(m);
        return -1;
    }
    for (int i = 0; i < q; i++) {
        m->turn[2 * i] = (float)cos(2 * PI * i / q);
        m->turn[2 * i + 1] = (float)-sin(2 * PI * i / q);
        m->twist[2 * i] = (float)cos(2 * PI * (i + 0.125) / n);
        m->twist[2 * i + 1] = (float)-sin(2 * PI * (i + 0.125) / n);
    }
    return 0;
}

void mdct_free(Mdct *m) {
    free(m->turn);
    free(m->twist);
    free(m->work);
    memset(m, 0, sizeof(*m));
}

typedef struct { float r, i; } C;

static C mul(C a, C b) { return (C){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; }
static C add(C a, C b) { return (C){a.r + b.r, a.i + b.i}; }
static C sub(C a, C b) { return (C){a.r - b.r, a.i - b.i}; }

/* The Fourier transform, from `a` to `b` and back (so the result is in the
   one that is returned); no reordering is needed that way. */
static C *fourier(const Mdct *m, C *a, C *b) {
    int q = m->n / 4, done = 1;
    const C *turn = (const C *)m->turn;
    for (int s = 0; s < m->stages; s++) {
        int f = m->factors[s], rest = q / (done * f), step = q / f;
        for (int k = 0; k < done; k++) {
            C w[5];
            for (int j = 1; j < f; j++) w[j] = turn[(size_t)j * (size_t)k * (size_t)rest % (size_t)q];
            for (int r = 0; r < rest; r++) {
                C x[5];
                x[0] = a[k * f * rest + r];
                for (int j = 1; j < f; j++) x[j] = mul(a[(k * f + j) * rest + r], w[j]);
                C *out = b + k * rest + r;
                int far = done * rest;
                if (f == 2) out[0] = add(x[0], x[1]), out[far] = sub(x[0], x[1]);
                else if (f == 4) {
                    C p = add(x[0], x[2]), n = sub(x[0], x[2]), u = add(x[1], x[3]), v = sub(x[1], x[3]);
                    out[0] = add(p, u);
                    out[far] = (C){n.r + v.i, n.i - v.r};
                    out[2 * far] = sub(p, u);
                    out[3 * far] = (C){n.r - v.i, n.i + v.r};
                } else
                    for (int t = 0; t < f; t++) {
                        C sum = x[0];
                        for (int j = 1; j < f; j++) sum = add(sum, mul(x[j], turn[j * t % f * step]));
                        out[t * far] = sum;
                    }
            }
        }
        C *swap = a;
        a = b, b = swap;
        done *= f;
    }
    return a;
}

void mdct_inverse(Mdct *m, const float *in, int stride, float *out) {
    int n = m->n, h = n / 2, q = n / 4;
    C *a = (C *)m->work, *b = a + q;
    const C *twist = (const C *)m->twist;
    for (int k = 0; k < q; k++) a[k] = mul((C){in[(size_t)(2 * k) * (size_t)stride], in[(size_t)(h - 1 - 2 * k) * (size_t)stride]}, twist[k]);
    C *z = fourier(m, a, b);
    /* The middle half comes out of it; the outer quarters mirror that. */
    for (int k = 0; k < q; k++) z[k] = mul(z[k], twist[k]);
    for (int k = 0; k < q; k++) {
        out[q + 2 * k] = z[k].i;
        out[q + h - 1 - 2 * k] = -z[k].r;
    }
    for (int i = 0; i < q; i++) {
        out[i] = -out[h - 1 - i];
        out[n - 1 - i] = out[h + i];
    }
}
