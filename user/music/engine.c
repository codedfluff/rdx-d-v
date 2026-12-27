/* music/engine.c - plays songs one after the other without a gap (part of
   music.c). One thread decodes ahead into a ring of samples at the sound
   card's rate; another takes them from there through the equalizer to the
   card, so that a slow disk or a busy screen is not heard. */
#include "libc/math.h"
#include "media/audio.h"

#define RATE 48000
#define RING (1 << 18)       /* samples: more than 5 seconds, some of them already played (for the picture of the sound) */
#define AHEAD (RING / 2)
#define TAPS 32
#define PHASES 256
#define EQ_BANDS 10
#define PARTS 4

/* A song as it lies in the ring. */
typedef struct {
    u64 from;                /* the number of its first sample there */
    i64 start, frames;       /* that is this one of the song's; how many it has (at RATE) */
    int id;
    int turn;                /* counts them */
    int by_itself;           /* it followed the one before */
} Part;

static struct {
    mutex_t lock;
    cond_t change;
    float *ring;             /* RING * 2 */
    u64 written, taken;      /* all samples so far */
    Part parts[PARTS];       /* of `written` and before, the last one last */
    int part_count, turns;
    int playing, over;       /* over: nothing more comes */
    int quit;
    /* what the window wants */
    int orders;              /* counts them; the decoder looks again when it has changed */
    char path[400];          /* play this now (""): nothing) */
    int id;
    i64 at;                  /* from here (at RATE) */
    char next_path[400];     /* and then this */
    int next_id;
    char problem[200];       /* why the last one could not be played */
    int problem_id;
    /* how it sounds */
    float volume;            /* 0 to 1 */
    int eq_on, even;         /* even: as loud as the songs' tags say they should be */
    float eq[EQ_BANDS];      /* dB */
    int eq_changed;
    int card;
    int tid[2];
} engine;

static const int EQ_HZ[EQ_BANDS] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

/* ---------------------------------------------------------------- from any rate to the card's */

typedef struct {
    int from;                /* its rate */
    float *filter;           /* PHASES + 1 times TAPS */
    float past[2][TAPS + 4096];
    int have;                /* samples in past */
    double place;            /* of the next sample to make */
} Resampler;

static void resampler_set(Resampler *r, int from) {
    r->have = TAPS / 2 - 1; /* (silence before the first) */
    memset(r->past, 0, sizeof(r->past));
    r->place = 0;
    if (r->from == from && r->filter) return;
    r->from = from;
    if (!r->filter) r->filter = malloc(sizeof(float) * (PHASES + 1) * TAPS);
    if (!r->filter) return;
    double cut = from > RATE ? (double)RATE / from * 0.94 : 0.94;
    for (int p = 0; p <= PHASES; p++) {
        double sum = 0;
        float *f = r->filter + p * TAPS;
        for (int i = 0; i < TAPS; i++) {
            double x = i - (TAPS / 2 - 1) - (double)p / PHASES, w = x / (TAPS / 2), v;
            if (w <= -1 || w >= 1) v = 0;
            else {
                double y = 3.14159265358979 * x * cut;
                v = (x == 0 ? cut : sin(y) / (3.14159265358979 * x)) * (0.42 + 0.5 * cos(3.14159265358979 * w) + 0.08 * cos(2 * 3.14159265358979 * w));
            }
            f[i] = (float)v;
            sum += v;
        }
        for (int i = 0; i < TAPS; i++) f[i] = (float)(f[i] / sum);
    }
}

/* n (at most 1024) new samples in; out: room for n * RATE / from + 2. */
static int resample(Resampler *r, const float *in, int n, float *out) {
    if (r->from == RATE || !r->filter) {
        memcpy(out, in, sizeof(float) * 2 * (size_t)n);
        return n;
    }
    for (int i = 0; i < n; i++) r->past[0][r->have + i] = in[2 * i], r->past[1][r->have + i] = in[2 * i + 1];
    r->have += n;
    double step = (double)r->from / RATE;
    int made = 0;
    while ((int)r->place + TAPS <= r->have) {
        int whole = (int)r->place;
        double part = (r->place - whole) * PHASES;
        int phase = (int)part;
        float mix = (float)(part - phase), l = 0, q = 0;
        const float *f = r->filter + phase * TAPS, *g = f + TAPS, *a = r->past[0] + whole, *b = r->past[1] + whole;
        for (int i = 0; i < TAPS; i++) {
            float w = f[i] + (g[i] - f[i]) * mix;
            l += a[i] * w, q += b[i] * w;
        }
        out[2 * made] = l, out[2 * made + 1] = q;
        made++;
        r->place += step;
    }
    int gone = (int)r->place < r->have ? (int)r->place : r->have;
    for (int c = 0; c < 2; c++) memmove(r->past[c], r->past[c] + gone, sizeof(float) * (size_t)(r->have - gone));
    r->have -= gone;
    r->place -= gone;
    return made;
}

/* ---------------------------------------------------------------- the decoder's thread */

static void decoder(void *unused) {
    (void)unused;
    static Resampler rate;
    static float in[2048], out[2 * (1024 * 12 + 8)]; /* (from 4000 a second up) */
    int seen = 0, id = 0;
    Audio *a = NULL;
    unsigned char *data = NULL;
    float gain = 1;
    mutex_lock(&engine.lock);
    while (!engine.quit) {
        char path[400] = "";
        i64 at = 0;
        int fresh = engine.orders != seen;
        if (fresh) {
            seen = engine.orders;
            strcpy(path, engine.path);
            id = engine.id;
            at = engine.at;
        } else if (!a && engine.next_path[0]) {
            strcpy(path, engine.next_path);
            id = engine.next_id;
            engine.next_path[0] = 0;
        } else if (!a || engine.written - engine.taken >= AHEAD) {
            if (!a && !engine.over) engine.over = 1;
            cond_wait_for(&engine.change, &engine.lock, 200);
            continue;
        }
        mutex_unlock(&engine.lock);
        if (fresh || path[0]) {
            const char *why = "it cannot be read";
            size_t len = 0;
            if (a) audio_free(a);
            free(data);
            a = NULL;
            data = path[0] ? (unsigned char *)read_all(path, &len) : NULL;
            if (data) a = audio_open(data, len, &why);
            if (a) {
                const AudioInfo *info = audio_info(a);
                /* (An album's next song goes on in the middle of a wave.) */
                if (fresh || rate.from != info->rate) resampler_set(&rate, info->rate);
                if (at) audio_seek(a, at * info->rate / RATE);
                gain = info->gain ? (float)pow(10, info->gain / 20) : 1;
                if (gain > 2) gain = 2;
            }
            mutex_lock(&engine.lock);
            if (engine.orders != seen) continue; /* (something else is wanted by now) */
            if (a) {
                if (engine.part_count == PARTS) memmove(engine.parts, engine.parts + 1, sizeof(Part) * (size_t)--engine.part_count);
                engine.parts[engine.part_count++] = (Part){engine.written, at, audio_info(a)->frames * RATE / audio_info(a)->rate, id, ++engine.turns, !fresh};
                engine.over = 0;
            } else if (path[0]) {
                snprintf(engine.problem, sizeof(engine.problem), "%s", why);
                engine.problem_id = id;
                engine.over = 1;
            }
            continue;
        }
        int n = audio_read(a, in, 1024), made = 0;
        if (n > 0) {
            if (engine.even)
                for (int i = 0; i < 2 * n; i++) in[i] *= gain;
            made = resample(&rate, in, n, out);
        } else {
            audio_free(a);
            free(data);
            a = NULL;
            data = NULL;
        }
        mutex_lock(&engine.lock);
        if (engine.orders != seen) continue;
        for (int i = 0; i < made; i++) {
            size_t to = (size_t)((engine.written + (u64)i) & (RING - 1)) * 2;
            engine.ring[to] = out[2 * i], engine.ring[to + 1] = out[2 * i + 1];
        }
        engine.written += (u64)made;
        cond_wake(&engine.change);
    }
    mutex_unlock(&engine.lock);
    if (a) audio_free(a);
    free(data);
}

/* ---------------------------------------------------------------- the card's thread */

typedef struct { float b0, b1, b2, a1, a2, x[2][2], y[2][2]; } Band;

/* Lift or lower the tones around `hz`, an octave wide. */
static void band_set(Band *b, int hz, float db) {
    double a = pow(10, db / 40), w = 2 * 3.14159265358979 * hz / RATE, alpha = sin(w) / (2 * 1.41), c = cos(w), a0 = 1 + alpha / a;
    b->b0 = (float)((1 + alpha * a) / a0);
    b->b1 = b->a1 = (float)(-2 * c / a0);
    b->b2 = (float)((1 - alpha * a) / a0);
    b->a2 = (float)((1 - alpha / a) / a0);
}

static float softly(float v) { /* what is too loud bends instead of breaking */
    float m = v < 0 ? -v : v;
    if (m <= 0.9f) return v;
    m = 0.9f + 0.1f * (m - 0.9f) / (m - 0.9f + 0.1f);
    return v < 0 ? -m : m;
}

static void speaker(void *unused) {
    (void)unused;
    static Band bands[EQ_BANDS];
    float volume = engine.volume, before = 1;
    int paused = 0, orders = 0;
    mutex_lock(&engine.lock);
    while (!engine.quit) {
        if (engine.eq_changed) {
            float most = 0;
            engine.eq_changed = 0;
            for (int i = 0; i < EQ_BANDS; i++) {
                float db = engine.eq_on ? engine.eq[i] : 0;
                band_set(&bands[i], EQ_HZ[i], db);
                if (db > most) most = db;
            }
            before = (float)pow(10, -most / 40); /* (half of it: the rest is seldom all needed) */
        }
        if (orders != engine.orders) {
            orders = engine.orders;
            sound_clear(engine.card);
            for (int i = 0; i < EQ_BANDS; i++) memset(bands[i].x, 0, sizeof(bands[i].x)), memset(bands[i].y, 0, sizeof(bands[i].y));
        }
        if (paused != !engine.playing) sound_pause(engine.card, paused = !engine.playing);
        int n = (int)(engine.written - engine.taken < 480 ? engine.written - engine.taken : 480);
        if (!engine.playing || !n) {
            cond_wait_for(&engine.change, &engine.lock, engine.playing ? 20 : 500);
            continue;
        }
        float s[960];
        short out[960];
        for (int i = 0; i < 2 * n; i++) s[i] = engine.ring[(size_t)((engine.taken + (u64)(i / 2)) & (RING - 1)) * 2 + (size_t)(i & 1)];
        float to = engine.volume;
        int eq = engine.eq_on, card = engine.card;
        mutex_unlock(&engine.lock);
        if (eq)
            for (int k = 0; k < EQ_BANDS; k++) {
                Band *b = &bands[k];
                for (int i = 0; i < 2 * n; i++) {
                    int c = i & 1;
                    float x = s[i], y = b->b0 * x + b->b1 * b->x[c][0] + b->b2 * b->x[c][1] - b->a1 * b->y[c][0] - b->a2 * b->y[c][1];
                    b->x[c][1] = b->x[c][0], b->x[c][0] = x;
                    b->y[c][1] = b->y[c][0], b->y[c][0] = y > 1e-20f || y < -1e-20f ? y : 0;
                    s[i] = y;
                }
            }
        for (int i = 0; i < n; i++) {
            volume += (to - volume) * 0.004f; /* (no clicks when it is moved) */
            for (int c = 0; c < 2; c++) out[2 * i + c] = (short)(softly(s[2 * i + c] * (eq ? before : 1)) * volume * 32767);
        }
        /* All of it, unless something else is to be played. */
        int done = 0, dead = 0;
        while (done < n && !dead && engine.orders == orders && !engine.quit) {
            int took = card < 0 ? n - done : sound_write(card, out + 2 * done, n - done);
            if (card < 0) sleep_ms(10); /* (without a sound card it is played silently) */
            if (took < 0) dead = 1;
            else done += took;
            if (done < n) sleep_ms(8);
        }
        mutex_lock(&engine.lock);
        if (dead) engine.card = -1;
        if (engine.orders == orders) engine.taken += (u64)n;
        if (engine.written - engine.taken < AHEAD) cond_wake(&engine.change);
    }
    mutex_unlock(&engine.lock);
}

/* ---------------------------------------------------------------- for the window */

static int engine_start(void) {
    engine.ring = calloc(RING * 2, sizeof(float));
    engine.card = sound_open(RATE);
    engine.over = 1;
    engine.eq_changed = 1;
    if (!engine.ring) return -1;
    engine.tid[0] = thread_create(decoder, NULL);
    engine.tid[1] = thread_create(speaker, NULL);
    return engine.tid[0] < 0 || engine.tid[1] < 0 ? -1 : 0;
}

static void engine_stop(void) {
    mutex_lock(&engine.lock);
    engine.quit = 1;
    engine.orders++;
    cond_wake(&engine.change);
    mutex_unlock(&engine.lock);
    for (int i = 0; i < 2; i++)
        if (engine.tid[i] >= 0) thread_join(engine.tid[i]);
    if (engine.card >= 0) sound_close(engine.card);
}

/* Play this at once, from `at` (NULL: stop). */
static void engine_play(const char *path, int id, i64 at, int playing) {
    mutex_lock(&engine.lock);
    snprintf(engine.path, sizeof(engine.path), "%s", path ? path : "");
    engine.id = id;
    engine.at = at;
    engine.next_path[0] = 0;
    engine.taken = engine.written;
    engine.part_count = 0;
    engine.problem[0] = 0;
    engine.playing = playing;
    engine.over = !path;
    engine.orders++;
    cond_wake(&engine.change);
    mutex_unlock(&engine.lock);
}

/* What comes after the song that is decoded now. If that is over already
   it begins right away. */
static void engine_next(const char *path, int id) {
    mutex_lock(&engine.lock);
    snprintf(engine.next_path, sizeof(engine.next_path), "%s", path ? path : "");
    engine.next_id = id;
    if (path) engine.over = 0;
    cond_wake(&engine.change);
    mutex_unlock(&engine.lock);
}

static void engine_pause(int playing) {
    mutex_lock(&engine.lock);
    engine.playing = playing;
    cond_wake(&engine.change);
    mutex_unlock(&engine.lock);
}

typedef struct {
    int id;                  /* what is heard now; 0: nothing */
    i64 at, frames;          /* at RATE */
    int playing, ended;
    u64 heard;               /* the ring's sample that is heard */
    int turn, by_itself;     /* of what is heard (see Part) */
    int last;                /* nothing else is in the ring yet */
    int problem;             /* id of the song that could not be played, 0: none */
    char why[200];
} EngineState;

static void engine_look(EngineState *s) {
    memset(s, 0, sizeof(*s));
    int waiting = engine.card >= 0 ? sound_waiting(engine.card) : 0;
    mutex_lock(&engine.lock);
    s->playing = engine.playing;
    s->heard = engine.taken > (u64)(waiting > 0 ? waiting : 0) ? engine.taken - (u64)(waiting > 0 ? waiting : 0) : 0;
    for (int i = 0; i < engine.part_count; i++) {
        const Part *p = &engine.parts[i];
        if (i && p->from > s->heard) break;
        s->id = p->id;
        s->at = p->start + (s->heard > p->from ? (i64)(s->heard - p->from) : 0);
        s->frames = p->frames;
        s->turn = p->turn;
        s->by_itself = p->by_itself;
        s->last = i == engine.part_count - 1;
    }
    s->ended = engine.over && engine.written == engine.taken && waiting <= 0 && !engine.next_path[0];
    if (engine.problem[0]) {
        s->problem = engine.problem_id;
        strcpy(s->why, engine.problem);
        engine.problem[0] = 0;
    }
    mutex_unlock(&engine.lock);
}

/* The samples that are heard now, left and right together, for a picture. */
static void engine_samples(u64 heard, float *out, int n) {
    mutex_lock(&engine.lock);
    for (int i = 0; i < n; i++) {
        size_t at = (size_t)((heard + (u64)i) & (RING - 1)) * 2;
        out[i] = heard + (u64)i < engine.written ? (engine.ring[at] + engine.ring[at + 1]) / 2 : 0;
    }
    mutex_unlock(&engine.lock);
}

static void engine_volume(int percent) { engine.volume = (float)(percent * percent) / 10000; }
