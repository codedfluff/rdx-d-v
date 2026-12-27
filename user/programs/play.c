/* play - play sound files (MP3, FLAC, Ogg Vorbis, M4A, WAV), or a tone.

   play song.mp3 other.flac   one after the other; Ctrl+C ends it
   play -info song.mp3        only say what it is
   play -to new.wav song.mp3  turn it into a WAV file
   play -check song.mp3       go to many places in it and see that the same
                              is heard there as when all of it is played
   play -tone 440 500         440 Hz for 500 ms
   play -speed 150 ...        any of these, half as fast again (25 to 400
                              per cent; voices keep their pitch) */
#include "rdx.h"
#include "media/audio.h"
#include "media/stretch.h"

static int speed = 100;
static Stretch other; /* (for that) */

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

static int wrong(const char *path, const char *why) {
    eprintf("play: %s: %s\n", path, why);
    return 1;
}

static void describe(const char *path, const AudioInfo *a) {
    int s = (int)(a->frames / a->rate);
    printf("%s: %s, %d:%02d, %d Hz, %d channel%s\n", path, a->kind, s / 60, s % 60, a->rate, a->channels, a->channels == 1 ? "" : "s");
    if (a->title[0]) printf("  title   %s\n", a->title);
    if (a->artist[0]) printf("  artist  %s\n", a->artist);
    if (a->album[0]) printf("  album   %s%s%s%s\n", a->album, a->year[0] ? " (" : "", a->year, a->year[0] ? ")" : "");
    if (a->track) printf("  track   %d\n", a->track);
    if (a->genre[0]) printf("  genre   %s\n", a->genre);
    if (a->cover) printf("  cover   %d bytes\n", (int)a->cover_len);
}

static void to_shorts(const float *in, short *out, int n) {
    for (int i = 0; i < n; i++) {
        float v = in[i] * 32768;
        out[i] = (short)(v >= 32767 ? 32767 : v <= -32768 ? -32768 : v < 0 ? v - 0.5f : v + 0.5f);
    }
}

/* The next piece, at the speed that is wanted: frames in *out, 0 at the end. */
static int next_piece(Audio *a, const short **out) {
    static float sound[2048];
    static short plain[2048], made[STRETCH_MOST * 2];
    int n;
    while ((n = audio_read(a, sound, 1024)) > 0) {
        to_shorts(sound, plain, n * 2);
        *out = plain;
        if (speed == 100) return n;
        *out = made;
        if ((n = stretch(&other, plain, n, speed, made)) > 0) return n;
    }
    return 0;
}

static void put(unsigned char *p, unsigned v, int n) {
    for (int i = 0; i < n; i++) p[i] = (unsigned char)(v >> (8 * i));
}

/* Play a file, or write it to `to` (as WAV) if that is not NULL. */
static int one(const char *path, const char *to) {
    size_t len;
    const char *why;
    unsigned char *data = (unsigned char *)read_all(path, &len);
    if (!data) return wrong(path, "cannot be read");
    Audio *a = audio_open(data, len, &why);
    if (!a) return free(data), wrong(path, why);
    const AudioInfo *info = audio_info(a);
    describe(path, info);
    const short *out;
    int n, bad = 0;
    stretch_reset(&other);
    if (to) {
        int fd = open(to, OPEN_WRITE);
        unsigned char head[44] = "RIFF    WAVEfmt \20\0\0\0\1\0\2\0        \4\0\20\0data";
        if (fd < 0) return wrong(to, last_error());
        unsigned bytes = 0;
        u64 began = uptime_ms();
        put(head + 24, (unsigned)info->rate, 4);
        put(head + 28, (unsigned)info->rate * 4, 4);
        fd_write(fd, head, 44);
        while (!bad && (n = next_piece(a, &out)) > 0) {
            bad = fd_write(fd, out, (size_t)n * 4) < 0;
            bytes += (unsigned)n * 4;
        }
        put(head + 4, bytes + 36, 4);
        put(head + 40, bytes, 4);
        file_seek(fd, 0, SEEK_SET);
        fd_write(fd, head, 44);
        close(fd);
        u64 took = uptime_ms() - began;
        if (bad) wrong(to, last_error());
        else printf("written to %s, %d times as fast as it plays\n", to, (int)((u64)bytes / 4 * 1000 / (u64)info->rate / (took ? took : 1)));
    } else {
        int card = sound_open(info->rate);
        if (card < 0) bad = wrong(path, "there is no sound card RDX can use, or not at this rate (cat /proc/sound)");
        while (!bad && (n = next_piece(a, &out)) > 0) bad = feed(card, out, n) < 0;
        if (card >= 0) finish(card);
    }
    audio_free(a);
    free(data);
    return bad;
}

static int check(const char *path) {
    size_t len;
    const char *why;
    unsigned char *data = (unsigned char *)read_all(path, &len);
    if (!data) return wrong(path, "cannot be read");
    Audio *a = audio_open(data, len, &why);
    if (!a) return free(data), wrong(path, why);
    i64 all = 0, room = audio_info(a)->frames + 65536, said = audio_info(a)->frames;
    float *whole = malloc(sizeof(float) * 2 * (size_t)room), some[2048];
    int n, bad = !whole;
    while (!bad && all + 1024 <= room && (n = audio_read(a, whole + 2 * all, 1024)) > 0) all += n;
    double energy = 0;
    for (i64 i = 0; i < 2 * all; i++) energy += (double)whole[i] * whole[i];
    unsigned at = 12345;
    for (int turn = 0; turn < 60 && !bad && all > 2048; turn++) {
        at = at * 1103515245 + 12345;
        i64 to = turn == 0 ? 0 : turn == 1 ? all - 1000 : (i64)((u64)at * (u64)(all - 1024) >> 32);
        audio_seek(a, to);
        int got = 0;
        while (got < 1000 && (n = audio_read(a, some, 1000 - got)) > 0) {
            for (int i = 0; i < 2 * n; i++) {
                float off = some[i] - whole[2 * (to + got) + i];
                if ((off > 0.0002f || off < -0.0002f) && !bad) {
                    printf("%s: %d samples after going to %d it is not the same (off by %d of 32768)\n", path, got + i / 2, (int)to, (int)(off * 32768));
                    bad = 1;
                }
            }
            got += n;
        }
        if (got < 1000 && !bad) bad = printf("%s: only %d samples after going to %d of %d\n", path, got, (int)to, (int)all) > 0;
    }
    if (!bad && said && (said - all > 2000 || all - said > 2000)) bad = printf("%s: %d samples, not %d as it says\n", path, (int)all, (int)said) > 0;
    if (!bad) printf("%s: %s, %d samples, loudness %d: all right\n", path, audio_info(a)->kind, (int)all, (int)(energy * 100000 / (double)(2 * all)));
    audio_free(a);
    free(whole);
    free(data);
    return bad;
}

int main(int argc, char **argv) {
    int bad = 0;
    if (argc > 3 && !strcmp(argv[1], "-speed")) {
        speed = atoi(argv[2]);
        if (speed < 25 || speed > 400) return wrong(argv[2], "the speed is 25 to 400 (per cent)");
        argv += 2, argc -= 2;
    }
    if (argc == 4 && !strcmp(argv[1], "-tone")) return tone(atoi(argv[2]), atoi(argv[3]));
    if (argc == 4 && !strcmp(argv[1], "-to")) return one(argv[3], argv[2]);
    if (argc > 2 && !strcmp(argv[1], "-check")) {
        for (int i = 2; i < argc; i++) bad |= check(argv[i]);
        return bad;
    }
    if (argc > 2 && !strcmp(argv[1], "-info")) {
        for (int i = 2; i < argc; i++) {
            AudioInfo info;
            if (audio_look(argv[i], &info, 1)) bad = wrong(argv[i], "this is not a sound file that is known here");
            else describe(argv[i], &info), audio_info_free(&info);
        }
        return bad;
    }
    if (argc < 2 || argv[1][0] == '-') {
        eprintf("usage: play <files>\n       play -info <files>\n       play -to <new.wav> <file>\n       play -check <files>\n       play -tone <hz> <milliseconds>\n       play -speed <25 to 400> <files>\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) bad |= one(argv[i], NULL);
    return bad;
}
