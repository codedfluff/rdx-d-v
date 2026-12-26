/* rdx_music.c - plays Doom's music. Written for RDX.

   A score (a MIDI file) says which notes to play on which instruments; a
   game's data has the instruments as settings for the sound chip of its
   time (the lump GENMIDI): two or four waves, of which one bends the other.
   This is a synthesizer that sounds the way that chip does, made from what
   its data sheet says: every voice has two operators with a wave, a loudness
   that rises, falls and holds, and a feedback. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "rdx_port.h"

/* ---------------------------------------------------------------- instruments */

typedef struct {
    unsigned char flags, attack_decay, sustain_release, wave, scale, level;
} Op;

typedef struct {
    Op ops[2]; /* the one that bends, the one that is heard */
    unsigned char feedback;
    short base;
} Half;

typedef struct {
    int fixed, two; /* always the same note; both halves sound */
    int fine, note;
    Half halves[2];
} Instrument;

static Instrument instruments[175];
static int loaded;

static float waves[4][1024], gain_of[1025]; /* (by loudness in steps of 1/8 dB down) */

int music_load(const unsigned char *data, int size) {
    if (size < 8 + 175 * 36 || memcmp(data, "#OPL_II#", 8)) return -1;
    for (int i = 0; i < 175; i++) {
        const unsigned char *p = data + 8 + 36 * i;
        Instrument *in = &instruments[i];
        in->fixed = p[0] & 1;
        in->two = p[0] >> 2 & 1;
        in->fine = p[2];
        in->note = p[3];
        for (int h = 0; h < 2; h++) {
            const unsigned char *q = p + 4 + 16 * h;
            memcpy(&in->halves[h].ops[0], q, 6);
            in->halves[h].feedback = q[6];
            memcpy(&in->halves[h].ops[1], q + 7, 6);
            in->halves[h].base = (short)(q[14] | q[15] << 8);
        }
    }
    for (int i = 0; i < 1024; i++) {
        float s = (float)sin((i + 0.5) * M_PI / 512);
        waves[0][i] = s;
        waves[1][i] = s > 0 ? s : 0;
        waves[2][i] = fabsf(s);
        waves[3][i] = i & 256 ? 0 : fabsf(s);
    }
    for (int i = 0; i <= 1024; i++) gain_of[i] = i >= 768 ? 0 : (float)pow(10, -i / 160.0);
    loaded = 1;
    return 0;
}

/* ---------------------------------------------------------------- voices */

#define VOICES 32
#define STEP 16 /* samples between two looks at the loudness */
enum { SILENT, ATTACK, DECAY, SUSTAIN, RELEASE };

typedef struct {
    const Op *op;
    int stage;
    float down;           /* how far below full, in dB: 0 to 96 */
    float attack, decay, release; /* the share left, and dB down, per STEP */
    float hold;           /* where DECAY ends, dB down */
    float fixed_down;     /* level and scaling, dB */
    float amp, amp_step;
    unsigned phase, turn; /* 2^32 is once around */
    const float *wave;
} Running;

typedef struct {
    int used, channel, key, held; /* held: the key is up, but the pedal is down */
    unsigned age;
    const Instrument *instrument;
    const Half *half;
    int second;
    float loudness;       /* of the key, dB down */
    Running ops[2];
    float back[2];        /* the last two of the first operator */
    float left, right;
} Voice;

static Voice voices[VOICES];
static unsigned ages;

typedef struct {
    int program, volume, expression, pan, bend, range, pedal, rpn;
} Channel;
static Channel midi[16];

static float master = 0.5f;
static unsigned lfo;      /* samples since the start, for the trembling */

/* How long the loudness takes from one end to the other, from the rate in
   the registers (0 to 15) and how high the note is. */
static double seconds(int rate, int offset, double slowest) {
    if (!rate) return 1e9;
    int r = rate * 4 + offset;
    if (r > 63) r = 63;
    return slowest / (double)(1 << (r / 4 - 1)) * 4 / (4 + r % 4);
}

static void set_pitch(Voice *v) {
    const Channel *c = &midi[v->channel];
    const Instrument *in = v->instrument;
    int note = in->fixed ? in->note : v->key;
    if (!in->fixed) note += v->half->base;
    while (note < 0) note += 12;
    while (note > 95) note -= 12;
    double tone = note + (c->bend - 8192) / 8192.0 * c->range;
    if (v->second) tone += (in->fine / 2 - 64) / 32.0;
    double hertz = 16.3516 * pow(2, tone / 12);
    /* As the chip would hold it: an octave and ten bits. */
    int block = 0;
    double number = hertz * 1048576 / 49716;
    while (number >= 1023 && block < 7) number /= 2, block++;
    if (number > 1023) number = 1023;
    static const float SCALE[16] = {0, 24, 30, 33.75f, 36, 38.25f, 39.75f, 41.25f, 42, 43.5f, 44.25f, 45, 45.75f, 46.5f, 47.25f, 48};
    static const float PER_OCTAVE[4] = {0, 0.5f, 0.25f, 1};
    int high = block * 2 + ((int)number >> 9 & 1);
    for (int i = 0; i < 2; i++) {
        Running *o = &v->ops[i];
        const Op *op = o->op;
        static const double TIMES[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
        o->turn = (unsigned)(hertz * TIMES[op->flags & 15] / PORT_RATE * 4294967296.0);
        int offset = op->flags & 0x10 ? high : high / 4;
        float scale = SCALE[(int)number >> 6 & 15] - (float)(8 - block) * 6;
        o->fixed_down = (float)(op->level & 63) * 0.75f + (scale > 0 ? scale * PER_OCTAVE[op->scale >> 6] : 0);
        double a = seconds(op->attack_decay >> 4, offset, 2.82624);
        int fast = (op->attack_decay >> 4) * 4 + offset >= 60 && op->attack_decay >> 4;
        o->attack = fast ? 0 : (float)exp(-6.3 * STEP / (a * PORT_RATE));
        o->decay = (float)(96.0 * STEP / (seconds(op->attack_decay & 15, offset, 39.28064) * PORT_RATE));
        o->release = (float)(96.0 * STEP / (seconds(op->sustain_release & 15, offset, 39.28064) * PORT_RATE));
        int hold = op->sustain_release >> 4;
        o->hold = hold == 15 ? 93 : hold * 3.0f;
        o->wave = waves[op->wave & 3];
    }
}

static float quieter(int value) { return value ? (float)(-30 * log10(value / 127.0)) : 96; }

/* How loud its channel is, on either side. */
static void set_loudness(Voice *v) {
    const Channel *c = &midi[v->channel];
    float side = (float)c->pan / 127, out = (float)pow(10, -(quieter(c->volume) + quieter(c->expression)) / 20);
    v->left = out * (float)cos(side * M_PI_2) * 1.2f;
    v->right = out * (float)sin(side * M_PI_2) * 1.2f;
}

static Voice *free_voice(void) {
    Voice *best = NULL;
    float quietest = -1;
    for (int i = 0; i < VOICES; i++) {
        Voice *v = &voices[i];
        if (!v->used) return v;
        /* The one that will be missed least: let go already, quiet, old. */
        float score = v->ops[1].down + (v->ops[1].stage == RELEASE ? 100 : 0) + (float)(ages - v->age) * 0.05f + (float)v->second * 5;
        if (score > quietest) quietest = score, best = v;
    }
    return best;
}

static void start(int channel, int key, int velocity) {
    const Instrument *in;
    if (channel == 9) {
        if (key < 35 || key > 81) return;
        in = &instruments[128 + key - 35];
    } else {
        in = &instruments[midi[channel].program & 127];
    }
    for (int h = 0; h <= in->two; h++) {
        Voice *v = free_voice();
        memset(v, 0, sizeof(*v));
        v->used = 1;
        v->channel = channel;
        v->key = key;
        v->age = ages++;
        v->instrument = in;
        v->half = &in->halves[h];
        v->second = h;
        for (int i = 0; i < 2; i++) {
            v->ops[i].op = &v->half->ops[i];
            v->ops[i].stage = ATTACK;
            v->ops[i].down = 96;
        }
        set_pitch(v);
        set_loudness(v);
        v->loudness = quieter(velocity);
    }
}

static void let_go(Voice *v) {
    v->held = 0;
    for (int i = 0; i < 2; i++)
        if (v->ops[i].stage) v->ops[i].stage = RELEASE;
}

static void stop_key(int channel, int key) {
    for (int i = 0; i < VOICES; i++) {
        Voice *v = &voices[i];
        if (!v->used || v->channel != channel || v->key != key || v->held || v->ops[1].stage == RELEASE) continue;
        if (midi[channel].pedal) v->held = 1;
        else let_go(v);
    }
}

static void all_off(int channel, int at_once) {
    for (int i = 0; i < VOICES; i++) {
        if (!voices[i].used || voices[i].channel != channel) continue;
        if (at_once) voices[i].used = 0;
        else let_go(&voices[i]);
    }
}

/* The loudness of one operator, STEP samples on. */
static void advance(Running *o, float more_down, float tremble) {
    const Op *op = o->op;
    switch (o->stage) {
    case ATTACK:
        o->down = o->down * o->attack - 0.05f;
        if (o->down <= 0 || !o->attack) o->down = 0, o->stage = DECAY;
        break;
    case DECAY:
        o->down += o->decay;
        if (o->down >= o->hold) {
            if (o->decay > 0) o->down = o->hold > o->down - o->decay ? o->hold : o->down;
            o->stage = SUSTAIN;
        }
        break;
    case SUSTAIN:
        if (!(op->flags & 0x20)) o->down += o->release; /* (some fade while the key is still down) */
        break;
    case RELEASE:
        o->down += o->release;
        break;
    }
    if (o->down >= 96) {
        o->down = 96;
        if (o->stage != ATTACK) o->stage = SILENT;
    }
    float down = o->down + o->fixed_down + more_down + (op->flags & 0x80 ? tremble : 0);
    int k = (int)(down * 8);
    float to = o->down >= 96 ? 0 : gain_of[k > 1024 ? 1024 : k < 0 ? 0 : k];
    o->amp_step = (to - o->amp) / STEP;
}

static void sound(Voice *v, float *out, int frames) {
    Running *m = &v->ops[0], *c = &v->ops[1];
    int adds = v->half->feedback & 1, fb = v->half->feedback >> 1 & 7;
    float feedback = fb ? 7.977f / (float)(1 << (9 - fb)) * 4294967296.0f : 0;
    float left = v->left * master * 0.25f, right = v->right * master * 0.25f;
    for (int at = 0; at < frames; at += STEP) {
        unsigned now = lfo + (unsigned)at;
        float t = (float)(now % 11919) / 11919; /* 3.7 Hz */
        float tremble = t < 0.5f ? 2 * t : 2 - 2 * t;
        advance(m, adds ? v->loudness : 0, tremble);
        advance(c, v->loudness, tremble);
        if (!c->stage && (!adds || !m->stage) && c->amp < 1e-5f) {
            v->used = 0;
            return;
        }
        float w = (float)(now % 6891) / 6891; /* 6.4 Hz, 7 cents */
        w = (w < 0.5f ? 4 * w - 1 : 3 - 4 * w) * 0.00405f;
        unsigned mt = m->op->flags & 0x40 ? m->turn + (unsigned)(int)((float)m->turn * w) : m->turn;
        unsigned ct = c->op->flags & 0x40 ? c->turn + (unsigned)(int)((float)c->turn * w) : c->turn;
        for (int i = 0; i < STEP; i++) {
            unsigned bent = m->phase + (unsigned)(long long)((v->back[0] + v->back[1]) * feedback);
            float a = m->wave[bent >> 22] * m->amp;
            v->back[1] = v->back[0];
            v->back[0] = a;
            unsigned p = adds ? c->phase : c->phase + (unsigned)(long long)(a * (3.988f * 4294967296.0f));
            float b = c->wave[p >> 22] * c->amp;
            if (adds) b += a;
            out[2 * (at + i)] += b * left;
            out[2 * (at + i) + 1] += b * right;
            m->phase += mt;
            c->phase += ct;
            m->amp += m->amp_step;
            c->amp += c->amp_step;
        }
    }
}

/* ---------------------------------------------------------------- the score */

#define TRACKS 64
typedef struct {
    const unsigned char *start, *end, *at;
    long long next; /* when its next event is, in ticks; -1 at its end */
    int status;
} Track;

static unsigned char *score;
static Track tracks[TRACKS];
static int track_count, looping, paused, playing;
static double samples_per_tick, until; /* until: samples to the next event */
static int division;
static long long tick;

static unsigned number(Track *t) {
    unsigned v = 0;
    while (t->at < t->end) {
        unsigned char c = *t->at++;
        v = v << 7 | (c & 127);
        if (!(c & 128)) break;
    }
    return v;
}

static void tempo(int us_per_beat) {
    if (division & 0x8000) samples_per_tick = (double)PORT_RATE / ((256 - (division >> 8)) * (division & 255));
    else samples_per_tick = us_per_beat / 1e6 * PORT_RATE / division;
}

static void rewind_score(void) {
    tick = 0;
    until = 0;
    tempo(500000);
    for (int i = 0; i < track_count; i++) {
        Track *t = &tracks[i];
        t->at = t->start;
        t->status = 0;
        t->next = t->at < t->end ? number(t) : -1;
    }
    for (int i = 0; i < 16; i++) midi[i] = (Channel){0, 100, 127, 64, 8192, 2, 0, 0x3FFF};
}

static void control(int channel, int what, int value) {
    Channel *c = &midi[channel];
    switch (what) {
    case 6: if (c->rpn == 0 && value <= 24) c->range = value; break;
    case 7: c->volume = value; break;
    case 10: c->pan = value; break;
    case 11: c->expression = value; break;
    case 64:
        c->pedal = value >= 64;
        for (int i = 0; !c->pedal && i < VOICES; i++)
            if (voices[i].used && voices[i].channel == channel && voices[i].held) let_go(&voices[i]);
        return;
    case 98: case 99: c->rpn = 0x3FFF; return;
    case 100: c->rpn = (c->rpn & ~127) | value; return;
    case 101: c->rpn = (c->rpn & 127) | value << 7; return;
    case 120: all_off(channel, 1); return;
    case 121:
        c->expression = 127;
        c->bend = 8192;
        c->pedal = 0;
        break;
    case 123: all_off(channel, 0); return;
    default: return;
    }
    for (int i = 0; i < VOICES; i++) {
        if (!voices[i].used || voices[i].channel != channel) continue;
        set_loudness(&voices[i]);
        if (what == 121 || what == 6) set_pitch(&voices[i]);
    }
}

static void event(Track *t) {
    int c = t->at < t->end ? *t->at : 0xFF;
    if (c & 128) {
        t->at++;
        if (c < 0xF0) t->status = c;
    } else {
        c = t->status;
    }
    if (c == 0xFF) {
        int kind = t->at < t->end ? *t->at++ : 0x2F;
        unsigned n = number(t);
        if (kind == 0x2F || n > (size_t)(t->end - t->at)) {
            t->next = -1;
            return;
        }
        if (kind == 0x51 && n == 3) tempo(t->at[0] << 16 | t->at[1] << 8 | t->at[2]);
        t->at += n;
        return;
    }
    if (c >= 0xF0) {
        unsigned n = number(t);
        t->at = n > (size_t)(t->end - t->at) ? t->end : t->at + n;
        return;
    }
    int channel = c & 15, need = c >> 4 == 0xC || c >> 4 == 0xD ? 1 : 2;
    if (c < 128 || t->end - t->at < need) {
        t->next = -1;
        return;
    }
    int a = t->at[0] & 127, b = need == 2 ? t->at[1] & 127 : 0;
    t->at += need;
    switch (c >> 4) {
    case 0x9:
        if (b) {
            start(channel, a, b);
            break;
        } /* (no force: the key goes up) */
        /* fall through */
    case 0x8: stop_key(channel, a); break;
    case 0xB: control(channel, a, b); break;
    case 0xC: midi[channel].program = a; break;
    case 0xE:
        midi[channel].bend = a | b << 7;
        for (int i = 0; i < VOICES; i++)
            if (voices[i].used && voices[i].channel == channel) set_pitch(&voices[i]);
        break;
    }
}

/* Everything that is due now; then how long until the next. */
static void play_due(void) {
    for (;;) {
        long long next = -1;
        for (int i = 0; i < track_count; i++) {
            Track *t = &tracks[i];
            while (t->next >= 0 && t->next <= tick) {
                event(t);
                if (t->next >= 0) t->next = t->at < t->end ? t->next + number(t) : -1;
            }
            if (t->next >= 0 && (next < 0 || t->next < next)) next = t->next;
        }
        if (next >= 0) {
            until += (double)(next - tick) * samples_per_tick;
            tick = next;
            return;
        }
        for (int i = 0; i < 16; i++) all_off(i, 0);
        if (!looping || !tick) {
            playing = 0;
            return;
        }
        rewind_score();
    }
}

static unsigned big(const unsigned char *p, int n) {
    unsigned v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}

void music_stop(void) {
    playing = 0;
    memset(voices, 0, sizeof(voices));
    free(score);
    score = NULL;
}

int music_play(const unsigned char *data, int size, int loop) {
    music_stop();
    if (!loaded || size < 14 || memcmp(data, "MThd", 4)) return -1;
    score = malloc((size_t)size);
    if (!score) return -1;
    memcpy(score, data, (size_t)size);
    division = (int)big(score + 12, 2);
    track_count = 0;
    const unsigned char *p = score + 8 + big(score + 4, 4), *end = score + size;
    while (end - p >= 8 && p > score && track_count < TRACKS) {
        unsigned n = big(p + 4, 4);
        int is_track = !memcmp(p, "MTrk", 4);
        p += 8;
        if (n > (size_t)(end - p)) n = (unsigned)(end - p);
        if (is_track) tracks[track_count++] = (Track){p, p + n, p, 0, 0};
        p += n;
    }
    if (!track_count || !division) {
        music_stop();
        return -1;
    }
    looping = loop;
    paused = 0;
    rewind_score();
    playing = 1;
    return 0;
}

void music_pause(int on) { paused = on; }
void music_volume(int v) { master = (float)v / 127; }
int music_playing(void) { return playing; }

/* `frames` is a multiple of STEP. */
void music_mix(float *stereo, int frames) {
    if (paused || !loaded) return;
    for (int at = 0; at < frames; at += STEP) {
        if (playing) {
            until -= STEP;
            while (playing && until <= 0) play_due();
        }
        for (int i = 0; i < VOICES; i++)
            if (voices[i].used) sound(&voices[i], stereo + 2 * at, STEP);
        lfo += STEP;
    }
}
