/* play - play a sound file (WAV: 8, 16, 24 or 32 bits, one channel or more),
   or a tone.

   play music.wav
   play -tone 440 500     440 Hz for 500 ms */
#include "rdx.h"

/* Hand samples to the sound card, waiting while it has enough. */
static int feed(int card, const short *samples, int count) {
    while (count > 0) {
        int n = sound_write(card, samples, count);
        if (n < 0) return -1;
        samples += n * 2;
        count -= n;
        if (count) sleep_ms(20);
    }
    return 0;
}

/* Let what was written be heard, then let go of the card. */
static void finish(int card) {
    while (sound_waiting(card) > 0) sleep_ms(10);
    sound_close(card);
}

static int tone(int hz, int ms) {
    if (hz < 20 || hz > 20000 || ms < 1 || ms > 60000) {
        eprintf("play: a tone is 20 to 20000 Hz, for 1 to 60000 ms\n");
        return 1;
    }
    int card = sound_open(48000);
    if (card < 0) {
        eprintf("play: there is no sound card RDX can use (cat /proc/sound)\n");
        return 1;
    }
    /* A sine by rotation: each step turns (x, y) by the same small angle. */
    double angle = 6.283185307179586 * hz / 48000, s = 0, term = angle, c = 1;
    for (int i = 1; i < 12; i++) {
        s += term;
        term *= -angle * angle / ((2 * i) * (2 * i + 1));
    }
    term = 1;
    for (int i = 1; i < 12; i++) {
        term *= -angle * angle / ((2 * i - 1) * (2 * i));
        c += term;
    }
    double x = 0, y = 1;
    int total = 48 * ms, edge = total < 960 ? total / 2 : 480; /* (fades in and out: no click) */
    short out[960];
    for (int at = 0; at < total;) {
        int n = 0;
        for (; n < 480 && at < total; n++, at++) {
            int near = at < total - at ? at : total - at;
            double level = near < edge ? 12000.0 * near / edge : 12000.0;
            out[n * 2] = out[n * 2 + 1] = (short)(x * level);
            double nx = x * c + y * s;
            y = y * c - x * s;
            x = nx;
        }
        if (feed(card, out, n) < 0) return 1;
    }
    finish(card);
    return 0;
}

static unsigned le(const unsigned char *p, int bytes) {
    unsigned v = 0;
    for (int i = 0; i < bytes; i++) v |= (unsigned)p[i] << (8 * i);
    return v;
}

static int wrong(const char *path, const char *why) {
    eprintf("play: %s: %s\n", path, why);
    return 1;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "-tone")) return tone(atoi(argv[2]), atoi(argv[3]));
    if (argc != 2) {
        eprintf("usage: play <file.wav>\n       play -tone <hz> <milliseconds>\n");
        return 1;
    }
    size_t len;
    unsigned char *data = (unsigned char *)read_all(argv[1], &len);
    if (!data) return wrong(argv[1], "cannot be read");
    if (len < 12 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4)) return wrong(argv[1], "is not a WAV file");
    int kind = 0, channels = 0, rate = 0, bits = 0;
    const unsigned char *sound = NULL;
    size_t bytes = 0;
    for (size_t at = 12; at + 8 <= len;) {
        size_t size = le(data + at + 4, 4), room = len - at - 8;
        const unsigned char *body = data + at + 8;
        if (!memcmp(data + at, "fmt ", 4) && size >= 16 && room >= 16) {
            kind = (int)le(body, 2);
            channels = (int)le(body + 2, 2);
            rate = (int)le(body + 4, 4);
            bits = (int)le(body + 14, 2);
            if (kind == 0xFFFE && size >= 26 && room >= 26) kind = (int)le(body + 24, 2);
        } else if (!memcmp(data + at, "data", 4)) {
            sound = body;
            bytes = size < room ? size : room;
            break;
        }
        if (size > room) break;
        at += 8 + size + (size & 1);
    }
    if (!sound || !channels) return wrong(argv[1], "has no sound in it");
    if (kind != 1 || (bits != 8 && bits != 16 && bits != 24 && bits != 32)) return wrong(argv[1], "is compressed in a way play does not know");
    int card = sound_open(rate);
    if (card < 0) return wrong(argv[1], "there is no sound card RDX can use, or not at this rate (cat /proc/sound)");
    size_t width = (size_t)bits / 8, frame = width * (size_t)channels, frames = bytes / frame;
    int seconds = (int)(frames / (size_t)rate);
    printf("%s: %d:%02d, %d Hz, %d bits, %d channel%s\n", argv[1], seconds / 60, seconds % 60, rate, bits, channels, channels == 1 ? "" : "s");
    short out[1024];
    for (size_t at = 0; at < frames;) {
        int n = 0;
        for (; n < 512 && at < frames; n++, at++) {
            for (int side = 0; side < 2; side++) {
                const unsigned char *p = sound + at * frame + (side && channels > 1 ? width : 0);
                out[n * 2 + side] = bits == 8 ? (short)((p[0] - 128) * 256) : (short)le(p + width - 2, 2);
            }
        }
        if (feed(card, out, n) < 0) return 1;
    }
    finish(card);
    return 0;
}
