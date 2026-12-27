/* desktop/sounds.c - the desktop's own sounds: soft bells for a
   notification, a warning and the start (part of desktop.c). They are
   worked out when needed; the "sounds" setting set to 0 keeps it quiet. */

#define SOUND_RATE 22050
#define SOUND_MOST (SOUND_RATE * 2)

enum { SOUND_NOTICE, SOUND_WARNING, SOUND_START };

static int sounds_on = 1, sound_stream = -1;
static short *sound_wave; /* one side: both ears hear the same */
static int sound_len, sound_at;

static void sound_play(int which) {
    static const struct { int from_ms, tone; } NOTES[3][5] = {
        {{0, 659}, {110, 988}}, {{0, 440}, {170, 330}}, {{0, 392}, {150, 523}, {300, 659}, {480, 784}}};
    if (!sounds_on || is_quiet() || sound_stream >= 0) return;
    if (!sound_wave && !(sound_wave = malloc(SOUND_MOST * sizeof(short)))) return;
    memset(sound_wave, 0, SOUND_MOST * sizeof(short));
    sound_len = 0;
    for (int k = 0; k < 5 && NOTES[which][k].tone; k++) {
        int from = NOTES[which][k].from_ms * SOUND_RATE / 1000, length = SOUND_RATE * 9 / 10;
        /* A sine by turning a point around a circle, a little each time; a
           weaker one twice as high makes it a bell. */
        float a = 6.2831853f * (float)NOTES[which][k].tone / SOUND_RATE, x = 1, y = 0, loud = 3200;
        float c = 1 - a * a / 2 + a * a * a * a / 24, s = a - a * a * a / 6 + a * a * a * a * a / 120;
        for (int i = 0; i < length && from + i < SOUND_MOST; i++) {
            float in = i < 60 ? (float)i / 60 : 1, out = i > length - 600 ? (float)(length - i) / 600 : 1;
            sound_wave[from + i] += (short)(loud * in * out * (y + 0.6f * x * y));
            float nx = x * c - y * s;
            y = x * s + y * c;
            x = nx;
            loud *= 0.99982f;
        }
        if (from + length > sound_len) sound_len = from + length;
    }
    if (sound_len > SOUND_MOST) sound_len = SOUND_MOST;
    sound_at = 0;
    sound_stream = sound_open(SOUND_RATE);
}

/* Hand on what the card has room for. Returns whether there is more to do soon. */
static int sound_tick(void) {
    if (sound_stream < 0) return 0;
    while (sound_at < sound_len) {
        short out[512];
        int n = sound_len - sound_at < 256 ? sound_len - sound_at : 256;
        for (int i = 0; i < n; i++) out[2 * i] = out[2 * i + 1] = sound_wave[sound_at + i];
        int took = sound_write(sound_stream, out, n);
        if (took < 0) sound_at = sound_len;
        if (took <= 0) break;
        sound_at += took;
        if (took < n) break;
    }
    if (sound_at < sound_len || sound_waiting(sound_stream) > 0) return 1;
    sound_close(sound_stream);
    sound_stream = -1;
    return 0;
}
