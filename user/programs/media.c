/* media - plays music and video: WAV files, and MP4 and M4A files with
   H.264 pictures and AAC sound.

   media [file or folder]   (without one: /Music)

   The list at the right has everything playable in the file's folder; one
   follows the other. Space pauses, Left and Right go 5 seconds back and on,
   Up and Down change the loudness, n and p go to the next and the one
   before, r repeats (all, one, nothing), l hides the list, o opens. [ and ]
   play slower and faster (half to double; voices keep their pitch).
   Subtitles are taken from a .srt or .vtt file with the same name beside the
   video (film.srt, film.en.srt); c hides and shows them. */
#include "gui.h"
#include "media/captions.h"
#include "media/player.h"
#include "media/stretch.h"
#include "ui.h"

#define BAR_H 74
#define LIST_W 210
#define ROW_H 26
#define ITEMS_MAX 300
#define KINDS " .wav .mp4 .m4a .m4v .mov"

static gui_window *win;
static char folder[256], (*items)[128];
static int item_count, item_now = -1, first, list_shown = 1;
static int volume = 80, repeat; /* repeat: 0 no, 1 all, 2 this one */
static int hot = -1, held;      /* held: 1 the place, 2 the volume */
static char error[120];
static Captions captions;
static int captions_shown = 1, speed = 100;

enum { PREVIOUS, PLAY, NEXT, REPEAT, LIST, OPEN, SPEED, TEXT, BUTTONS, PLACE, LOUDNESS, SCROLL, ROWS = 100 };

/* ---------------------------------------------------------------- what plays */

static unsigned char *data; /* the file */
static size_t data_len;
static Player *player;      /* an MP4, or: */
static struct {
    const unsigned char *sound;
    size_t frames, at; /* at: the next one to hand to the card */
    int rate, channels, bits, card, playing;
    Stretch other;                /* at another speed: */
    short made[STRETCH_MOST * 2]; /* what is ready for the card */
    int left, done;
} wav;

static long long mp4_read(void *ctx, long long at, void *buf, size_t len) {
    (void)ctx;
    if (at < 0 || (size_t)at >= data_len) return 0;
    if (len > data_len - (size_t)at) len = data_len - (size_t)at;
    memcpy(buf, data + at, len);
    return (long long)len;
}

static unsigned le(const unsigned char *p, int bytes) {
    unsigned v = 0;
    for (int i = 0; i < bytes; i++) v |= (unsigned)p[i] << (8 * i);
    return v;
}

static void stop(void) {
    if (player) player_free(player);
    player = NULL;
    if (wav.sound && wav.card >= 0) sound_close(wav.card);
    memset(&wav, 0, sizeof(wav));
    free(data);
    data = NULL;
    captions_free(&captions);
}

static const char *wav_open(void) {
    int kind = 0;
    if (data_len < 12 || memcmp(data + 8, "WAVE", 4)) return "This is not a sound file.";
    for (size_t at = 12; at + 8 <= data_len;) {
        size_t size = le(data + at + 4, 4), room = data_len - at - 8;
        const unsigned char *body = data + at + 8;
        if (!memcmp(data + at, "fmt ", 4) && size >= 16 && room >= 16) {
            kind = (int)le(body, 2);
            wav.channels = (int)le(body + 2, 2);
            wav.rate = (int)le(body + 4, 4);
            wav.bits = (int)le(body + 14, 2);
            if (kind == 0xFFFE && size >= 26 && room >= 26) kind = (int)le(body + 24, 2);
        } else if (!memcmp(data + at, "data", 4)) {
            if (kind != 1 || !wav.channels || wav.rate < 1 || (wav.bits != 8 && wav.bits != 16 && wav.bits != 24 && wav.bits != 32))
                return "Its sound is stored in a way that cannot be played.";
            wav.frames = (size < room ? size : room) / ((size_t)wav.bits / 8 * (size_t)wav.channels);
            wav.card = sound_open(wav.rate);
            wav.sound = body;
            wav.playing = wav.card >= 0;
            stretch_reset(&wav.other);
            return wav.card < 0 ? "There is no sound card RDX can use." : NULL;
        }
        if (size > room) break;
        at += 8 + size + (size & 1);
    }
    return "There is no sound in it.";
}

static int wav_sample(size_t frame, int side) {
    if (frame >= wav.frames) return 0;
    size_t width = (size_t)wav.bits / 8;
    const unsigned char *p = wav.sound + frame * width * (size_t)wav.channels + (side && wav.channels > 1 ? width : 0);
    return wav.bits == 8 ? (p[0] - 128) * 256 : (short)le(p + width - 2, 2);
}

/* Keep the card's queue full (it holds a fifth of a second). */
static void wav_feed(void) {
    while (speed != 100 && wav.sound && wav.card >= 0 && wav.playing && (wav.at < wav.frames || wav.left)) {
        if (!wav.left) {
            short in[2048];
            int n = 0;
            for (; n < 1024 && wav.at + (size_t)n < wav.frames; n++)
                for (int side = 0; side < 2; side++) in[n * 2 + side] = (short)(wav_sample(wav.at + (size_t)n, side) * volume / 100);
            wav.left = stretch(&wav.other, in, n, speed, wav.made), wav.done = 0, wav.at += (size_t)n;
            continue;
        }
        int took = sound_write(wav.card, wav.made + wav.done * 2, wav.left);
        if (took <= 0) return;
        wav.done += took, wav.left -= took;
    }
    while (speed == 100 && wav.sound && wav.card >= 0 && wav.playing && wav.at < wav.frames) {
        short out[1024];
        int n = 0;
        for (; n < 512 && wav.at + (size_t)n < wav.frames; n++)
            for (int side = 0; side < 2; side++) out[n * 2 + side] = (short)(wav_sample(wav.at + (size_t)n, side) * volume / 100);
        int took = sound_write(wav.card, out, n);
        if (took <= 0) return;
        wav.at += (size_t)took;
        if (took < n) return;
    }
}

typedef struct {
    long long time, duration; /* microseconds */
    int playing, ended, picture;
} Now;

static size_t wav_heard(void) {
    int waiting = wav.card >= 0 ? sound_waiting(wav.card) : 0;
    if (waiting < 0) waiting = 0;
    if (speed != 100) waiting = (waiting + wav.left) * speed / 100 + (wav.at < wav.frames ? stretch_held(&wav.other) : 0);
    return wav.at > (size_t)waiting ? wav.at - (size_t)waiting : 0;
}

static Now now_playing(void) {
    Now n;
    memset(&n, 0, sizeof(n));
    if (player) {
        PlayerState s;
        player_state(player, &s);
        n.time = s.time;
        n.duration = s.duration > 0 ? s.duration : 0;
        n.playing = s.playing;
        n.ended = s.ended;
        n.picture = s.width > 0;
        if (s.error) snprintf(error, sizeof(error), "%s", s.error);
    } else if (wav.sound) {
        n.time = (long long)(wav_heard() * 1000 / (size_t)wav.rate) * 1000;
        n.duration = (long long)(wav.frames * 1000 / (size_t)wav.rate) * 1000;
        n.playing = wav.playing;
        n.ended = wav.at >= wav.frames && !wav.left && sound_waiting(wav.card) <= 0;
    }
    return n;
}

static void play(int on) {
    if (player) {
        player_play(player, on);
    } else if (wav.sound && wav.card >= 0) {
        if (on && wav.at >= wav.frames) wav.at = 0;
        wav.playing = on;
        sound_pause(wav.card, !on);
    }
}

static void seek(long long to) {
    Now n = now_playing();
    if (to < 0) to = 0;
    if (n.duration && to > n.duration) to = n.duration;
    if (player) player_seek(player, to);
    else if (wav.sound && wav.card >= 0) {
        sound_clear(wav.card);
        stretch_reset(&wav.other), wav.left = 0;
        wav.at = (size_t)(to / 1000) * (size_t)wav.rate / 1000;
    }
}

static void set_speed(int to) {
    size_t heard = wav.sound ? wav_heard() : 0;
    if (wav.sound && wav.card >= 0) sound_clear(wav.card), wav.at = heard, stretch_reset(&wav.other), wav.left = 0;
    speed = to;
    if (player) player_speed(player, speed);
}
static void change_speed(int by) { /* the next step up or down; 0: round and round */
    static const int S[] = {50, 75, 100, 125, 150, 175, 200};
    int i = 0;
    while (i < 6 && S[i] < speed) i++;
    i = by ? i + by : (i + 1) % 7;
    if (i >= 0 && i < 7) set_speed(S[i]);
}

static void set_volume(int to) {
    volume = to < 0 ? 0 : to > 100 ? 100 : to;
    if (player) player_volume(player, volume);
}

/* ---------------------------------------------------------------- the list */

static int is_kind(const char *name) {
    size_t n = strlen(name);
    static const char *TAILS[] = {".wav", ".mp4", ".m4a", ".m4v", ".mov"};
    for (int i = 0; i < 5; i++) {
        size_t k = strlen(TAILS[i]);
        if (n > k && !strncasecmp(name + n - k, TAILS[i], k)) return 1;
    }
    return 0;
}

static void list_folder(void) {
    char name[128];
    i64 size;
    item_count = first = 0;
    if (!items) items = malloc(ITEMS_MAX * sizeof(items[0]));
    if (!items || chdir(folder) != 0) return;
    for (int i = 0; item_count < ITEMS_MAX && (size = file_list(i, name, sizeof(name))) != -1; i++) {
        if (size < 0 || !is_kind(name)) continue;
        int k = item_count++;
        for (; k > 0 && strcmp(name, items[k - 1]) < 0; k--) strcpy(items[k], items[k - 1]);
        strcpy(items[k], name);
    }
}

static int rows(void) { return (win->height - BAR_H - 34) / ROW_H; }

static void start(int which) {
    if (which < 0 || which >= item_count) return;
    stop();
    error[0] = 0;
    item_now = which;
    if (which < first) first = which;
    if (which >= first + rows()) first = which - rows() + 1;
    char path[400], title[40];
    snprintf(path, sizeof(path), "%s/%s", strcmp(folder, "/") ? folder : "", items[which]);
    snprintf(title, sizeof(title), "%s", items[which]);
    gui_set_title(win, title);
    data = (unsigned char *)read_all(path, &data_len);
    if (!data) {
        strcpy(error, "It cannot be read.");
        return;
    }
    gui_recent_add(path);
    if (data_len > 12 && !memcmp(data, "RIFF", 4)) {
        const char *why = wav_open();
        if (why) strcpy(error, why);
        return;
    }
    player = player_new();
    if (!player) {
        strcpy(error, "Not enough memory.");
        return;
    }
    player_open(player, mp4_read, NULL);
    player_volume(player, volume);
    player_speed(player, speed);
    captions_for(&captions, items[which]);
    player_play(player, 1);
}

/* Go to a file (or a folder): its folder becomes the list. */
static void go_to(const char *path) {
    char full[256];
    if (path[0] == '/') snprintf(full, sizeof(full), "%s", path);
    else {
        char here[200];
        getcwd(here, sizeof(here));
        snprintf(full, sizeof(full), "%s%s%s", here, here[1] ? "/" : "", path);
    }
    const char *name = "";
    if (file_stat(full, NULL, NULL) != 1) {
        char *slash = strrchr(full, '/');
        name = slash + 1;
        snprintf(folder, slash == full ? 2 : (size_t)(slash - full) + 1, "%s", full);
    } else {
        strcpy(folder, full);
    }
    list_folder();
    item_now = -1;
    if (!name[0]) return;
    for (int i = 0; i < item_count; i++)
        if (!strcmp(items[i], name)) start(i);
    if (item_now < 0) snprintf(error, sizeof(error), "%s: there is no such music or video.", name);
}

static void step(int by, int by_itself) {
    if (!item_count) return;
    if (by_itself && repeat == 2) {
        start(item_now);
        return;
    }
    int to = item_now + by;
    if (to < 0) to = repeat ? item_count - 1 : 0;
    if (to >= item_count) {
        if (!repeat && by_itself) {
            play(0);
            return;
        }
        to = 0;
    }
    start(to);
}

/* ---------------------------------------------------------------- the picture of the sound */

#define FFT 512
#define BANDS 32

static double root(double v) {
    double x = v > 1 ? v : 1;
    if (v <= 0) return 0;
    for (int i = 0; i < 40; i++) x = (x + v / x) / 2;
    return x;
}

/* How strong each band of tones is at `frame`, 0 to 100. */
static void spectrum(size_t frame, int *out) {
    static float cosine[FFT], sine[FFT], re[FFT], im[FFT];
    if (cosine[0] == 0) { /* cos and sin of i/FFT of a turn, by turning a little at a time */
        double c = 0.99992470183914450, s = 0.01227153828571993, x = 1, y = 0;
        for (int i = 0; i < FFT; i++) {
            cosine[i] = (float)x;
            sine[i] = (float)y;
            double nx = x * c - y * s;
            y = x * s + y * c;
            x = nx;
        }
    }
    for (int i = 0; i < FFT; i++) {
        int r = 0;
        for (int b = 0; b < 9; b++) r |= (i >> b & 1) << (8 - b);
        float window = 0.5f - 0.5f * cosine[i];
        re[r] = (float)(wav_sample(frame + (size_t)i, 0) + wav_sample(frame + (size_t)i, 1)) * 0.5f * window;
        im[r] = 0;
    }
    for (int size = 2; size <= FFT; size *= 2)
        for (int from = 0; from < FFT; from += size)
            for (int k = 0; k < size / 2; k++) {
                int a = from + k, b = a + size / 2, t = k * (FFT / size);
                float xr = re[b] * cosine[t] + im[b] * sine[t], xi = im[b] * cosine[t] - re[b] * sine[t];
                re[b] = re[a] - xr;
                im[b] = im[a] - xi;
                re[a] += xr;
                im[a] += xi;
            }
    double edge = 1; /* (each band is a little wider than the one before) */
    for (int i = 0; i < BANDS; i++) {
        double next = edge * 1.17 + 0.3;
        float most = 0;
        for (int k = (int)edge; k < (int)next + 1 && k < FFT / 2; k++) {
            float p = re[k] * re[k] + im[k] * im[k];
            if (p > most) most = p;
        }
        int level = (int)(root(root(root((double)most))) * 5.2) - 12;
        out[i] = level < 0 ? 0 : level > 100 ? 100 : level;
        edge = next;
    }
}

/* ---------------------------------------------------------------- drawing */

static void triangle(canvas *c, int x, int y, int size, int left, unsigned color) {
    for (int i = 0; i < size; i++) {
        int h = (size - i) * 2 - 1;
        fill_rect(c, left ? x + size - 1 - i : x + i, y + i, 1, h, color);
    }
}

static int stage_w(void) { return win->width - (list_shown && win->width > 420 ? LIST_W : 0); }

static void button_rect(int i, int *x, int *y, int *w, int *h) {
    static const int X[] = {14, 56, 106}, FROM_RIGHT[] = {292, 224, 172, 350, 402};
    *h = i == PLAY ? 40 : 30;
    *y = win->height - BAR_H + 26 + (40 - *h) / 2;
    *w = i == PLAY ? 44 : i < REPEAT ? 36 : i == REPEAT ? 62 : i == SPEED ? 52 : 46;
    if ((i == SPEED && win->width < 510) || (i == TEXT && (win->width < 562 || !captions.count))) *w = 0; /* (no room, or no use) */
    *x = i < REPEAT ? X[i] : win->width - FROM_RIGHT[i - REPEAT];
}

#define PLACE_X 62
static int place_w(void) { return win->width - 2 * PLACE_X; }

static void clock_words(long long us, char *out, size_t max) {
    int s = (int)(us / 1000000);
    if (s >= 3600) snprintf(out, max, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, max, "%d:%02d", s / 60, s % 60);
}

static void draw_bar(const Now *n) {
    canvas *c = &win->pixels;
    int y = win->height - BAR_H, x, by, w, h;
    ui_surface(c, 0, y, win->width, BAR_H, 0, 0xF8FBFE, 0xD6E2EF);
    ui_surface(c, 0, y, win->width, 1, 0, 0x9DB2C9, 0x9DB2C9);
    char text[24];
    clock_words(n->time, text, sizeof(text));
    ui_text(c, PLACE_X - 10 - ui_text_width(text, 12, 0), y + 8, text, 12, 0, UI_INK);
    clock_words(n->duration, text, sizeof(text));
    ui_text(c, win->width - PLACE_X + 10, y + 8, text, 12, 0, UI_FAINT);
    int all = (int)(n->duration / 1000);
    ui_slider(c, PLACE_X, y + 5, place_w(), all ? (int)(n->time / 1000) : 0, all ? all : 1, !all ? UI_OFF : hot == PLACE || held == 1 ? UI_LIT : 0);
    for (int i = 0; i < BUTTONS; i++) {
        button_rect(i, &x, &by, &w, &h);
        if (!w) continue;
        char fast[12];
        snprintf(fast, sizeof(fast), speed % 100 == 0 ? "%dx" : speed % 10 ? "%d.%02dx" : "%d.%dx", speed / 100, speed % 10 ? speed % 100 : speed % 100 / 10);
        const char *label = i == SPEED ? fast : i == TEXT ? "Text" : i == REPEAT ? (repeat == 2 ? "Again: 1" : "Repeat") : i == LIST ? "List" : i == OPEN ? "Open" : "";
        int on = (i == REPEAT && repeat) || (i == LIST && list_shown) || (i == SPEED && speed != 100) || (i == TEXT && captions_shown) || i == PLAY;
        ui_button(c, x, by, w, h, label, (hot == i ? UI_LIT : 0) | (on ? UI_ON : 0));
        int mx = x + w / 2, my = by + h / 2;
        if (i == PLAY && n->playing && !n->ended) {
            fill_rect(c, mx - 7, my - 8, 5, 16, 0xFFFFFF);
            fill_rect(c, mx + 2, my - 8, 5, 16, 0xFFFFFF);
        } else if (i == PLAY) {
            triangle(c, mx - 4, my - 9, 10, 0, 0xFFFFFF);
        } else if (i == NEXT) {
            triangle(c, mx - 6, my - 6, 7, 0, ui_theme(0x3A5270));
            fill_rect(c, mx + 3, my - 6, 3, 13, ui_theme(0x3A5270));
        } else if (i == PREVIOUS) {
            triangle(c, mx - 1, my - 6, 7, 1, ui_theme(0x3A5270));
            fill_rect(c, mx - 6, my - 6, 3, 13, ui_theme(0x3A5270));
        }
    }
    ui_icon(c, win->width - 118, y + 38, 16, ICON_SPEAKER);
    ui_slider(c, win->width - 98, y + 36, 84, volume, 100, hot == LOUDNESS || held == 2 ? UI_LIT : 0);
}

static void draw_list(void) {
    canvas *c = &win->pixels;
    int x = stage_w(), h = win->height - BAR_H;
    if (x == win->width) return;
    ui_surface(c, x, 0, LIST_W, h, 0, 0xF6F9FC, 0xEEF3F9);
    ui_surface(c, x, 0, 1, h, 0, 0xB4C5D8, 0xB4C5D8);
    ui_icon(c, x + 10, 8, 18, ICON_MUSIC);
    ui_text_fit(c, x + 34, 9, LIST_W - 44, folder, UI_SIZE, 1, UI_BLUE);
    if (!item_count) ui_paragraph(c, x + 12, 40, LIST_W - 24, "No music or videos here. Open finds them anywhere; WAV, MP4 and M4A files can be played.", UI_SIZE, UI_FAINT);
    for (int i = 0; i < rows() && first + i < item_count; i++) {
        int at = first + i, y = 34 + i * ROW_H;
        if (at == item_now || hot == ROWS + at) ui_pick(c, x + 4, y, LIST_W - 8 - (item_count > rows() ? 12 : 0), ROW_H - 1, at == item_now);
        ui_icon(c, x + 10, y + 5, 16, ui_icon_for_file(items[at], 0));
        ui_text_fit(c, x + 32, y + 5, LIST_W - 52, items[at], UI_SIZE, at == item_now, UI_INK);
    }
    if (item_count > rows()) ui_scrollbar(c, x + LIST_W - 13, 34, 11, rows() * ROW_H, first, rows(), item_count);
}

/* The words at the bottom of the picture, on a dark strip for each line;
   lines that are too long are broken at a space. */
static void draw_caption(canvas *c, int w, int h, const char *say) {
    int size = h / 18 < 13 ? 13 : h / 18 > 30 ? 30 : h / 18, high = size * 3 / 2, count = 0;
    char line[8][240];
    for (const char *p = say; *p && count < 8;) {
        int n = 0, space = 0;
        while (*p == ' ') p++;
        for (;;) {
            if (!p[n] || p[n] == '\n' || n > 230) break;
            int more = n + (int)utf8_next(p + n, (i64)strlen(p + n), 0);
            memcpy(line[count], p, (size_t)more), line[count][more] = 0;
            if (n && ui_text_width(line[count], size, 1) > w - 40) { if (space) n = space; break; }
            n = more;
            if (p[n] == ' ') space = n;
        }
        line[count][n] = 0;
        p += n;
        if (*p == '\n') p++;
        if (n) count++;
    }
    for (int i = 0; i < count; i++) {
        int wide = ui_text_width(line[i], size, 1), y = h - 14 - (count - i) * high;
        ui_box(c, (w - wide) / 2 - 8, y, wide + 16, high, 0, 0x50000000, 0x50000000);
        ui_text(c, (w - wide) / 2, y + (high - size) / 2 - 1, line[i], size, 1, 0xFFFFFF);
    }
}

static void draw_stage(const Now *n) {
    canvas *c = &win->pixels;
    int w = stage_w(), h = win->height - BAR_H;
    if (n->picture) {
        PlayerState s;
        player_state(player, &s);
        int pw = w, ph = s.height * w / s.width;
        if (ph > h) ph = h, pw = s.width * h / s.height;
        if (pw < 1) pw = 1;
        if (ph < 1) ph = 1;
        int x = (w - pw) / 2, y = (h - ph) / 2;
        fill_rect(c, 0, 0, w, y, 0);
        fill_rect(c, 0, y + ph, w, h - y - ph, 0);
        fill_rect(c, 0, y, x, ph, 0);
        fill_rect(c, x + pw, y, w - x - pw, ph, 0);
        player_size(player, pw, ph);
        if (!player_draw(player, c->pixels, c->stride, x, y, pw, ph, 0, 0, w, h)) fill_rect(c, x, y, pw, ph, 0);
        const char *say = captions_shown ? captions_at(&captions, n->time) : NULL;
        if (say) draw_caption(c, w, h, say);
        return;
    }
    ui_box(c, 0, 0, w, h, 0, 0x1C3A5E, 0x07111F);
    if (error[0]) {
        ui_icon(c, w / 2 - 20, h / 2 - 50, 40, ICON_WARNING);
        ui_text_fit(c, 20, h / 2 + 4, w - 40, error, 14, 0, 0xFFFFFF);
        return;
    }
    if (item_now < 0) {
        ui_icon(c, w / 2 - 48, h / 2 - 70, 96, ICON_MUSIC);
        static const char hint[] = "Choose something from the list, or press Open";
        ui_text_fit(c, (w - ui_text_width(hint, 14, 0)) / 2, h / 2 + 40, w, hint, 14, 0, 0xC5D8EC);
        return;
    }
    int title = ui_text_width(items[item_now], 18, 1);
    ui_text_fit(c, title < w - 40 ? (w - title) / 2 : 20, 24, w - 40, items[item_now], 18, 1, 0xFFFFFF);
    if (!wav.sound) {
        ui_icon(c, w / 2 - 56, h / 2 - 46, 112, ICON_MUSIC);
        return;
    }
    static int level[BANDS];
    int fresh[BANDS] = {0}, base = h - 40, tall = h - 120, step = (w - 40) / BANDS, left = (w - step * BANDS) / 2;
    if (wav.playing && !n->ended) spectrum(wav_heard(), fresh);
    for (int i = 0; i < BANDS; i++) {
        level[i] = fresh[i] > level[i] ? fresh[i] : level[i] > 6 ? level[i] - 6 : 0;
        int bh = level[i] * tall / 100;
        ui_box(c, left + i * step + 1, base - bh, step - 3, bh + 3, 2, 0x7FD0FF, 0x2A6DB8);
        ui_box(c, left + i * step + 1, base + 5, step - 3, bh / 5, 2, 0xB07FD0FF, 0xF82A6DB8); /* (mirrored in the floor) */
    }
}

static void draw(int all) {
    Now n = now_playing();
    draw_stage(&n);
    draw_bar(&n);
    if (all) draw_list();
    if (all) gui_update(win, 0, 0, win->width, win->height);
    else {
        gui_update(win, 0, 0, stage_w(), win->height - BAR_H);
        gui_update(win, 0, win->height - BAR_H, win->width, BAR_H);
    }
}

/* ---------------------------------------------------------------- using it */

static int under(int px, int py) {
    int x, y, w, h;
    for (int i = 0; i < BUTTONS; i++) {
        button_rect(i, &x, &y, &w, &h);
        if (px >= x && px < x + w && py >= y && py < y + h) return i;
    }
    if (py >= win->height - BAR_H) {
        if (py < win->height - BAR_H + 28) return px >= PLACE_X - 6 && px < win->width - PLACE_X + 6 ? PLACE : -1;
        return px >= win->width - 104 ? LOUDNESS : -1;
    }
    if (px >= stage_w() && py >= 34) {
        if (item_count > rows() && px >= win->width - 14) return SCROLL;
        int at = first + (py - 34) / ROW_H;
        return (py - 34) / ROW_H < rows() && at < item_count ? ROWS + at : -1;
    }
    return -1;
}

static void resized(void) { draw(1); }

static void press(int what) {
    Now n = now_playing();
    char path[256];
    switch (what) {
    case PREVIOUS:
        if (n.time > 3000000) seek(0); /* (first back to its start) */
        else step(-1, 0);
        break;
    case PLAY:
        if (item_now < 0) start(0);
        else if (n.ended) seek(0), play(1);
        else play(!n.playing);
        break;
    case NEXT: step(1, 0); break;
    case REPEAT: repeat = (repeat + 1) % 3; break;
    case LIST: list_shown = !list_shown; break;
    case SPEED: change_speed(0); break;
    case TEXT: captions_shown = !captions_shown; break;
    case OPEN:
        snprintf(path, sizeof(path), "%s/", strcmp(folder, "/") ? folder : "");
        if (gui_choose_file(win, resized, 0, KINDS, path, sizeof(path))) go_to(path);
        hot = -1;
        break;
    }
    if (what >= ROWS) start(what - ROWS);
}

static void drag(int px, int py) {
    if (held == 1) {
        Now n = now_playing();
        int at = px - PLACE_X;
        if (at < 0) at = 0;
        if (at > place_w()) at = place_w();
        if (n.duration) seek(n.duration / place_w() * at);
    } else if (held == 2) {
        set_volume((px - (win->width - 98)) * 100 / 84);
    } else if (held == 3) {
        int most = item_count - rows();
        first = (py - 34) * item_count / (rows() * ROW_H) - rows() / 2;
        if (first > most) first = most;
        if (first < 0) first = 0;
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("media: the desktop is not running (play plays WAV files without it)\n");
        return 1;
    }
    win = gui_window_new_resizable(720, 460, "Media player");
    if (!win) return 1;
    gui_want_hover(win);
    gui_want_files(win, "Play here");
    char text[8];
    if (gui_setting("media_volume", text, sizeof(text)) == 0) set_volume(atoi(text));
    int was_volume = volume;
    snprintf(folder, sizeof(folder), "%s", home_path("Music"));
    if (argc > 1) go_to(argv[1]);
    else {
        mkdir(folder);
        list_folder();
    }
    draw(1);
    int buttons = 0;
    for (;;) {
        wav_feed();
        Now n = now_playing();
        int busy = n.playing && !n.ended;
        gui_message m;
        int got = gui_next(&m, busy ? 33 : player ? 100 : -1);
        if (got < 0) break;
        if (got == 0) {
            if (n.ended && n.playing) step(1, 1), draw(1);
            else if (!player || player_new_picture(player) || busy) draw(0);
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        char given[256];
        if (m.type == MSG_DROP && gui_dropped_file(given, sizeof(given)) == 0) go_to(given);
        if (m.type == MSG_KEY) {
            int k = m.a;
            if (k == 'q' || k == KEY_ESCAPE) break;
            if (k == ' ') press(PLAY);
            if (k == KEY_LEFT) seek(n.time - 5000000);
            if (k == KEY_RIGHT) seek(n.time + 5000000);
            if (k == KEY_UP) set_volume(volume + 5);
            if (k == KEY_DOWN) set_volume(volume - 5);
            if (k == 'n') press(NEXT);
            if (k == 'p') press(PREVIOUS);
            if (k == 'r') press(REPEAT);
            if (k == 'l') press(LIST);
            if (k == 'c') press(TEXT);
            if (k == '[' || k == ']') change_speed(k == '[' ? -1 : 1);
            if (k == 'o' || k == CTRL('O')) press(OPEN);
        }
        if (m.type == MSG_WHEEL) {
            if (m.a >= stage_w() && m.b < win->height - BAR_H) {
                first += m.c * 2;
                if (first > item_count - rows()) first = item_count - rows();
                if (first < 0) first = 0;
            } else {
                set_volume(volume - m.c * 5);
            }
        }
        if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons, was = hot;
            buttons = m.c;
            if (!(buttons & MOUSE_LEFT)) held = 0;
            hot = under(m.a, m.b);
            if (pressed & MOUSE_LEFT) {
                held = hot == PLACE ? 1 : hot == LOUDNESS ? 2 : hot == SCROLL ? 3 : 0;
                if (!held) press(hot);
                if (hot < 0) buttons = 0;
            }
            if (held) drag(m.a, m.b);
            else if (!pressed && hot == was) continue;
        }
        draw(1);
    }
    stop();
    if (volume != was_volume) {
        snprintf(text, sizeof(text), "%d", volume);
        gui_setting_set("media_volume", text);
    }
    gui_window_close(win);
    return 0;
}
