/* recorder - records sound: from the microphone, or what the computer plays.

     recorder                                 the window
     recorder --seconds N [--playing] [FILE]  records without a window, into
                                              FILE (.flac or .wav)

   Recordings are FLAC files in ~/Documents/Recordings. Space starts and ends
   one, Enter plays the chosen one, F2 gives it another name, Delete puts it
   into the Trash. A part marked in the picture of the sound can be saved by
   itself. */
#include "gui.h"
#include "ui.h"
#include "fileops.h"
#include "oneline.h"
#include "media/audio.h"
#include "media/flacwrite.h"

#define RATE 48000
#define FOLDER home_path("Documents/Recordings")

/* ---------------------------------------------------------------- recording, in a thread of its own */

#define PEAKS_EACH 1200          /* samples for one bar of the picture: 40 a second */
#define PEAKS (1 << 20)

static struct {
    mutex_t lock;
    int on, paused, quit, microphone;
    int card;
    FlacWriter *file;
    i64 frames;                  /* so far */
    unsigned char *peaks;        /* PEAKS of them, the last ones: how loud each bit was (0 to 255) */
    int peak_count, bit, bit_most;
    int level;                   /* just now */
    int problem;                 /* the disk is full */
    char path[PATH_ROOM];
} rec;

static void recorded(const short *s, int n) {
    static short one[4096];
    for (int i = 0; i < n; i++) {
        int l = s[2 * i], r = s[2 * i + 1], a = l < 0 ? -l : l, b = r < 0 ? -r : r;
        if (b > a) a = b;
        if (a > rec.bit_most) rec.bit_most = a;
        if (++rec.bit == PEAKS_EACH) {
            rec.level = rec.bit_most * 255 / 32768;
            rec.peaks[rec.peak_count++ % PEAKS] = (unsigned char)rec.level;
            rec.bit = rec.bit_most = 0;
        }
        if (rec.microphone) one[i] = (short)((l + r) / 2);
    }
    if (flac_write_samples(rec.file, rec.microphone ? one : s, n) != 0) rec.problem = 1;
    rec.frames += n;
}

static void listener(void *unused) {
    (void)unused;
    static short part[2 * 4096];
    for (;;) {
        mutex_lock(&rec.lock);
        if (rec.quit) break;
        int n = 0;
        while (rec.on && (n = sound_take(rec.card, part, 4096)) > 0)
            if (!rec.paused) recorded(part, n);
        mutex_unlock(&rec.lock);
        sleep_ms(rec.on ? 20 : 60);
    }
    mutex_unlock(&rec.lock);
    thread_exit();
}

/* NULL, or what the matter is. */
static const char *record_start(int microphone, const char *path) {
    const char *name = path_name(path), *dot = strrchr(name, '.');
    char title[120];
    snprintf(title, sizeof(title), "%.*s", dot ? (int)(dot - name) : 100, name);
    if (!rec.peaks && !(rec.peaks = malloc(PEAKS))) return "There is not enough memory.";
    int card = sound_record(microphone);
    if (card < 0) return microphone ? "RDX finds no microphone." : "There is no sound card that RDX can use.";
    FlacWriter *f = flac_write(path, RATE, microphone ? 1 : 2, title);
    if (!f) {
        sound_close(card);
        return "The file could not be written.";
    }
    mutex_lock(&rec.lock);
    rec.card = card, rec.file = f, rec.microphone = microphone;
    rec.frames = rec.peak_count = rec.bit = rec.bit_most = rec.level = rec.problem = rec.paused = 0;
    snprintf(rec.path, sizeof(rec.path), "%s", path);
    rec.on = 1;
    mutex_unlock(&rec.lock);
    return NULL;
}

static int record_stop(void) {
    static short rest[2 * 4096];
    int n;
    mutex_lock(&rec.lock);
    rec.on = 0;
    while (!rec.paused && (n = sound_take(rec.card, rest, 4096)) > 0) recorded(rest, n);
    sound_close(rec.card);
    int bad = flac_write_end(rec.file) != 0 || rec.problem;
    rec.file = NULL;
    mutex_unlock(&rec.lock);
    return bad ? -1 : 0;
}

/* ---------------------------------------------------------------- without a window */

static volatile int over;
static void on_signal(int n) {
    (void)n;
    over = 1;
}

/* Plain samples behind 44 bytes that say what they are. */
static int wav_from(const char *flac, const char *wav) {
    size_t len;
    const char *why;
    unsigned char *d = (unsigned char *)read_all(flac, &len);
    Audio *a = d ? audio_open(d, len, &why) : NULL;
    int bad = -1, fd = a ? open(wav, OPEN_WRITE) : -1;
    if (fd >= 0) {
        static float in[2 * 2048];
        static short out[2 * 2048];
        const AudioInfo *info = audio_info(a);
        int channels = info->channels, n;
        unsigned bytes = (unsigned)(info->frames * channels * 2), rate = RATE;
        unsigned char h[44] = "RIFF....WAVEfmt \x10\0\0\0\x01\0";
        unsigned v[] = {4, bytes + 36, 24, rate, 28, rate * (unsigned)channels * 2, 40, bytes};
        h[22] = (unsigned char)channels, h[32] = (unsigned char)(channels * 2), h[34] = 16;
        memcpy(h + 36, "data", 4);
        for (int i = 0; i < 8; i += 2) memcpy(h + v[i], &v[i + 1], 4);
        bad = fd_write(fd, h, 44) != 44;
        while (!bad && (n = audio_read(a, in, 2048)) > 0) {
            for (int i = 0; i < n; i++)
                for (int c = 0; c < channels; c++) {
                    float s = in[2 * i + c] * 32768;
                    out[i * channels + c] = (short)(s > 32767 ? 32767 : s < -32768 ? -32768 : s < 0 ? s - 0.5f : s + 0.5f);
                }
            bad = fd_write(fd, out, (size_t)(n * channels) * 2) != (i64)(n * channels) * 2;
        }
        if (bad) file_abandon(fd);
        if (close(fd) != 0) bad = 1;
    }
    if (a) audio_free(a);
    free(d);
    return bad ? -1 : 0;
}

static void fresh_name(char *path) {
    char now[20];
    format_time(local_time(), now);
    now[13] = now[16] = '.';
    snprintf(path, PATH_ROOM, "%s/Recording %s.flac", FOLDER, now);
    folders_for(path);
    path_make_free(path);
}

static int alone(int seconds, int microphone, const char *to) {
    char path[PATH_ROOM], final[PATH_ROOM];
    if (to) snprintf(path, sizeof(path), "%s", to);
    else fresh_name(path);
    size_t n = strlen(path);
    int wav = n > 4 && path[n - 4] == '.' && tolower(path[n - 3]) == 'w' && tolower(path[n - 2]) == 'a' && tolower(path[n - 1]) == 'v';
    strcpy(final, path);
    if (wav) snprintf(path + n - 4, sizeof(path) - n + 4, ".flac~");
    const char *problem = record_start(microphone, path);
    if (problem) {
        eprintf("recorder: %s\n", problem);
        return 1;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    static short part[2 * 4096];
    int got;
    while (!over && rec.frames < (i64)seconds * RATE) {
        while ((got = sound_take(rec.card, part, 4096)) > 0) {
            if (got > (i64)seconds * RATE - rec.frames) got = (int)((i64)seconds * RATE - rec.frames);
            recorded(part, got);
        }
        sleep_ms(20);
    }
    rec.paused = 1; /* (what came after that is not wanted) */
    int bad = record_stop();
    if (wav) {
        if (!bad) bad = wav_from(path, final);
        file_delete(path);
    }
    if (bad) {
        eprintf("recorder: %s could not be written\n", final);
        return 1;
    }
    int most = 0;
    for (int i = 0; i < rec.peak_count && i < PEAKS; i++) if (rec.peaks[i] > most) most = rec.peaks[i];
    printf("%s: %d.%d seconds, at most %d%% loud\n", final, (int)(rec.frames / RATE), (int)(rec.frames % RATE * 10 / RATE), (most * 100 + 127) / 255);
    return 0;
}

/* ---------------------------------------------------------------- playing */

static struct {
    mutex_t lock;
    int on, quit;
    Audio *sound;
    unsigned char *data;
    i64 at, end, frames;         /* end: stop there */
    int rate;
    unsigned char *shape;        /* the picture of the sound: SHAPE bars */
    int shaped, wanted;          /* how many are done; counts the files */
    char path[PATH_ROOM];
} play;
#define SHAPE 2000

static void player(void *unused) {
    (void)unused;
    static float in[2 * 1024];
    static short out[2 * 1024];
    int card = -1, rate = 0;
    for (;;) {
        mutex_lock(&play.lock);
        if (play.quit) break;
        int n = 0;
        if (play.on && play.sound) {
            if (card >= 0 && rate != play.rate) sound_close(card), card = -1;
            if (card < 0) card = sound_open(rate = play.rate);
            if (card < 0) play.on = 0;
            else if (sound_queued(card) < rate / 10) {
                n = audio_read(play.sound, in, 1024);
                if (n > play.end - play.at) n = (int)(play.end - play.at);
                if (n <= 0) play.on = n = 0;
                play.at += n;
            }
        } else if (card >= 0 && !sound_waiting(card)) sound_close(card), card = -1;
        mutex_unlock(&play.lock);
        for (int i = 0; i < 2 * n; i++) {
            float s = in[i] * 32767;
            out[i] = (short)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
        }
        for (int done = 0; done < n;) {
            int took = sound_write(card, out + 2 * done, n - done);
            if (took < 0) break;
            done += took;
            if (!took) sleep_ms(5);
        }
        if (!n) sleep_ms(card >= 0 ? 10 : 40);
    }
    mutex_unlock(&play.lock);
    if (card >= 0) sound_close(card);
    thread_exit();
}

/* The picture of the sound, made beside everything else (a file may be an hour long). */
static void shaper(void *unused) {
    (void)unused;
    static float in[2 * 1024];
    int done = 0;
    while (!play.quit) {
        if (play.wanted == done) {
            sleep_ms(50);
            continue;
        }
        char path[PATH_ROOM];
        mutex_lock(&play.lock);
        done = play.wanted;
        strcpy(path, play.path);
        i64 frames = play.frames;
        mutex_unlock(&play.lock);
        size_t len;
        const char *why;
        unsigned char *d = path[0] ? (unsigned char *)read_all(path, &len) : NULL;
        Audio *a = d ? audio_open(d, len, &why) : NULL;
        i64 at = 0;
        float most = 0;
        int bar = 0, n;
        while (a && done == play.wanted && !play.quit && (n = audio_read(a, in, 1024)) > 0)
            for (int i = 0; i < n; i++, at++) {
                int b = (int)(at * SHAPE / (frames > 0 ? frames : 1));
                if (b != bar) {
                    mutex_lock(&play.lock);
                    for (; bar < b && bar < SHAPE; bar++) if (done == play.wanted) play.shape[bar] = (unsigned char)(most > 1 ? 255 : most * 255), play.shaped = bar + 1;
                    mutex_unlock(&play.lock);
                    most = 0;
                }
                float l = in[2 * i] < 0 ? -in[2 * i] : in[2 * i], r = in[2 * i + 1] < 0 ? -in[2 * i + 1] : in[2 * i + 1];
                if (l > most) most = l;
                if (r > most) most = r;
            }
        if (a) audio_free(a);
        free(d);
    }
    thread_exit();
}

static void play_load(const char *path) {
    size_t len;
    const char *why;
    mutex_lock(&play.lock);
    play.on = 0;
    if (play.sound) audio_free(play.sound);
    free(play.data);
    play.sound = NULL;
    play.data = path ? (unsigned char *)read_all(path, &len) : NULL;
    if (play.data) play.sound = audio_open(play.data, len, &why);
    snprintf(play.path, sizeof(play.path), "%s", play.sound ? path : "");
    play.frames = play.sound ? audio_info(play.sound)->frames : 0;
    play.rate = play.sound ? audio_info(play.sound)->rate : RATE;
    play.at = 0, play.end = play.frames, play.shaped = 0, play.wanted++;
    mutex_unlock(&play.lock);
}

static void play_from(i64 at, i64 end) {
    mutex_lock(&play.lock);
    if (play.sound) {
        if (at >= play.frames) at = 0;
        audio_seek(play.sound, at);
        play.at = at, play.end = end, play.on = 1;
    }
    mutex_unlock(&play.lock);
}

/* ---------------------------------------------------------------- the list */

typedef struct {
    char name[128];
    u64 changed;
    i64 size;
    int seconds;                 /* -1: not known */
} Item;
#define MOST 1000
static Item *items;
static int item_count, chosen = -1, first;
static gui_window *win;

static int add_item(const char *path, int is_folder, void *unused) {
    (void)unused;
    if (is_folder || !audio_is_name(path) || item_count >= MOST || strlen(path_name(path)) >= sizeof(items[0].name)) return 0;
    if (rec.on && !strcmp(path, rec.path)) return 0;
    Item *it = &items[item_count++];
    AudioInfo info;
    strcpy(it->name, path_name(path));
    file_stat(path, &it->size, &it->changed);
    it->seconds = audio_look(path, &info, 0) == 0 && info.rate ? (int)(info.frames / info.rate) : -1;
    return 0;
}

static void path_of(int i, char *out) { snprintf(out, PATH_ROOM, "%s/%s", FOLDER, items[i].name); }

static void refresh(const char *choose) {
    item_count = 0;
    folder_each(FOLDER, add_item, NULL);
    for (int i = 1; i < item_count; i++) { /* the newest first */
        Item it = items[i];
        int k = i;
        for (; k > 0 && items[k - 1].changed < it.changed; k--) items[k] = items[k - 1];
        items[k] = it;
    }
    chosen = -1;
    for (int i = 0; i < item_count; i++) if (choose && !strcmp(items[i].name, choose)) chosen = i;
}

/* ---------------------------------------------------------------- the window */

#define WAVE_X 12
#define WAVE_Y 12
#define WAVE_H 128
#define KNOBS (WAVE_Y + WAVE_H + 12)
#define LIST_Y (KNOBS + 76)
#define ROW 30

enum { B_NONE, B_RECORD, B_PAUSE, B_PLAY, B_MICROPHONE, B_PLAYING, B_CUT };
static struct { int x, y, w, h, id; } button[12];
static int buttons, source = 1, pointer_x = -1, pointer_y = -1, held;
static i64 mark_from = -1, mark_to; /* a part of the sound that is marked */
static oneline naming;
static int is_naming;
static char message[120];

static int over_box(int x, int y, int w, int h) { return pointer_x >= x && pointer_x < x + w && pointer_y >= y && pointer_y < y + h; }
static int list_rows(void) { return (win->height - LIST_Y - 6) / ROW; }
static int wave_w(void) { return win->width - 2 * WAVE_X; }

static void button_at(int x, int y, int w, int h, int id) {
    if (buttons < 12) button[buttons].x = x, button[buttons].y = y, button[buttons].w = w, button[buttons].h = h, button[buttons++].id = id;
}

static void put_button(int x, int y, int w, const char *label, int id, int state) {
    ui_button(&win->pixels, x, y, w, 30, label, state | (over_box(x, y, w, 30) ? UI_LIT : 0));
    if (!(state & UI_OFF)) button_at(x, y, w, 30, id);
}

static void clock_text(char *out, size_t size, i64 frames, int rate, int tenths) {
    i64 t = frames * 10 / (rate ? rate : 1);
    int s = (int)(t / 10);
    if (s >= 3600) snprintf(out, size, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, size, "%d:%02d", s / 60, s % 60);
    if (tenths) snprintf(out + strlen(out), size - strlen(out), ".%d", (int)(t % 10));
}

static void draw_wave(void) {
    canvas *c = &win->pixels;
    int w = wave_w(), mid = WAVE_Y + WAVE_H / 2;
    ui_surface(c, WAVE_X, WAVE_Y, w, WAVE_H, 4, 0xFFFFFF, 0xF4F8FC);
    ui_edge(c, WAVE_X, WAVE_Y, w, WAVE_H, 4, 0xB4C1D0);
    fill_rect(c, WAVE_X + 1, mid, w - 2, 1, UI_RULE);
    if (rec.on) { /* it comes in at the right */
        unsigned color = rec.paused ? UI_FAINT : ui_theme(0xC8322B);
        mutex_lock(&rec.lock);
        int bars = (w - 8) / 3, n = rec.peak_count < bars ? rec.peak_count : bars;
        for (int i = 0; i < n; i++) {
            int h = 1 + rec.peaks[(rec.peak_count - 1 - i) % PEAKS] * (WAVE_H / 2 - 8) / 255;
            fill_rect(c, WAVE_X + w - 6 - 3 * i, mid - h, 2, 2 * h, color);
        }
        mutex_unlock(&rec.lock);
        return;
    }
    if (!play.sound) {
        const char *say = message[0] ? message : item_count ? "Choose a recording, or start a new one" : "Press the red button to start a recording";
        ui_text(c, WAVE_X + (w - ui_text_width(say, UI_SIZE, 0)) / 2, mid - 26, say, UI_SIZE, 0, message[0] ? ui_theme(0xB3261E) : UI_FAINT);
        return;
    }
    mutex_lock(&play.lock);
    int inner = w - 8, at = play.frames ? (int)(play.at * inner / play.frames) : 0;
    if (mark_from >= 0 && mark_to != mark_from && play.frames) {
        i64 a = mark_from < mark_to ? mark_from : mark_to, b = mark_from < mark_to ? mark_to : mark_from;
        int xa = (int)(a * inner / play.frames), xb = (int)(b * inner / play.frames);
        fill_rect(c, WAVE_X + 4 + xa, WAVE_Y + 2, xb - xa + 1, WAVE_H - 4, ui_theme(0xD3E6F7));
    }
    for (int x = 0; x < inner; x++) {
        int from = x * SHAPE / inner, to = (x + 1) * SHAPE / inner, most = 0;
        if (from >= play.shaped) break;
        for (int i = from; i <= to && i < play.shaped && (i < to || to == from); i++) if (play.shape[i] > most) most = play.shape[i];
        int h = 1 + most * (WAVE_H / 2 - 8) / 255;
        fill_rect(c, WAVE_X + 4 + x, mid - h, 1, 2 * h, x < at ? UI_BLUE : ui_theme(0x9DB4CC));
    }
    fill_rect(c, WAVE_X + 4 + at, WAVE_Y + 2, 2, WAVE_H - 4, ui_theme(0xC8322B));
    mutex_unlock(&play.lock);
}

static void draw(void) {
    canvas *c = &win->pixels;
    char s[80], t[40];
    int w = win->width;
    buttons = 0;
    fill_rect(c, 0, 0, w, win->height, UI_PANEL);
    draw_wave();
    /* The red button. */
    int bx = 16, by = KNOBS + 2, lit = over_box(bx, by, 52, 52);
    ui_box(c, bx, by, 52, 52, 26, ui_theme(0xFFFFFF), ui_theme(0xE3E9F0));
    if (rec.on) ui_box(c, bx + 16, by + 16, 20, 20, 3, lit ? 0xE8544C : 0xD63A32, 0xB3261E);
    else ui_box(c, bx + 9, by + 9, 34, 34, 17, lit ? 0xF0645C : 0xDE453C, 0xB3261E);
    ui_edge(c, bx, by, 52, 52, 26, 0x8FA2B9);
    button_at(bx, by, 52, 52, B_RECORD);
    /* The time. */
    if (rec.on) clock_text(s, sizeof(s), rec.frames, RATE, 1);
    else {
        clock_text(s, sizeof(s), play.at, play.rate, 1);
        clock_text(t, sizeof(t), play.frames, play.rate, 0);
    }
    ui_text(c, 84, KNOBS, s, 26, 0, UI_INK);
    if (rec.on) snprintf(s, sizeof(s), rec.paused ? "Paused" : rec.microphone ? "Recording the microphone" : "Recording what is played");
    else snprintf(s, sizeof(s), play.sound ? "of %s" : "Record from:", t);
    ui_text(c, 86, KNOBS + 36, s, UI_SIZE, 0, UI_FAINT);
    if (rec.on) {
        put_button(w - 104, KNOBS + 12, 92, rec.paused ? "Go on" : "Pause", B_PAUSE, 0);
        int room = w - 104 - 270 - 20, level = rec.paused ? 0 : rec.level;
        if (room > 40) ui_meter(c, 270, KNOBS + 22, room, 10, (u64)level, 255, level > 250 ? 0xC8322B : 0x3C9A46);
    } else {
        int x = 270;
        button_at(x, KNOBS + 4, 20 + 90, 20, B_MICROPHONE);
        ui_tick(c, x, KNOBS + 4, "The microphone", source == 1, 1, over_box(x, KNOBS + 4, 110, 20) ? UI_LIT : 0);
        button_at(x, KNOBS + 30, 20 + 110, 20, B_PLAYING);
        ui_tick(c, x, KNOBS + 30, "What the computer plays", source == 0, 1, over_box(x, KNOBS + 30, 130, 20) ? UI_LIT : 0);
        int marked = mark_from >= 0 && mark_to != mark_from && play.sound;
        put_button(w - 104, KNOBS + 12, 92, play.on ? "Stop" : "Play", B_PLAY, play.sound ? 0 : UI_OFF);
        if (marked) put_button(w - 104, WAVE_Y + WAVE_H - 38, 84, "Save part", B_CUT, 0);
    }
    /* The list. */
    fill_rect(c, 0, LIST_Y - 1, w, 1, UI_RULE);
    fill_rect(c, 0, LIST_Y, w, win->height - LIST_Y, UI_PAPER);
    int rows = list_rows();
    if (first > item_count - rows) first = item_count - rows;
    if (first < 0) first = 0;
    for (int i = first; i < item_count && i < first + rows; i++) {
        Item *it = &items[i];
        int y = LIST_Y + 4 + (i - first) * ROW, right = w - 24;
        char when[20];
        if (i == chosen) ui_pick(c, 6, y, w - 12 - 14, ROW - 2, 1);
        else if (over_box(6, y, w - 26, ROW)) ui_pick(c, 6, y, w - 12 - 14, ROW - 2, 0);
        ui_icon(c, 14, y + 4, 20, ICON_SOUND);
        if (it->seconds >= 0) clock_text(s, sizeof(s), it->seconds, 1, 0);
        else strcpy(s, "-");
        ui_text(c, right - 6 - ui_text_width(s, UI_SIZE, 0), y + 6, s, UI_SIZE, 0, UI_INK);
        format_time(it->changed + (local_time() - time_now()), when);
        when[16] = 0;
        ui_text(c, right - 180, y + 6, when, UI_SIZE, 0, UI_FAINT);
        if (is_naming && i == chosen) ui_field(c, 38, y + 1, right - 180 - 48, 25, naming.text, naming.caret, NULL);
        else ui_text_fit(c, 42, y + 6, right - 180 - 54, it->name, UI_SIZE, 0, UI_INK);
    }
    ui_scrollbar(c, w - 15, LIST_Y + 1, 14, win->height - LIST_Y - 2, first, rows, item_count);
    gui_update(win, 0, 0, w, win->height);
}

static void choose(int i) {
    char path[PATH_ROOM];
    if (i < 0 || i >= item_count || rec.on) return;
    if (i == chosen && play.sound) return;
    is_naming = 0;
    chosen = i;
    mark_from = -1;
    message[0] = 0;
    if (i < first) first = i;
    if (i >= first + list_rows()) first = i - list_rows() + 1;
    path_of(i, path);
    play_load(path);
    if (!play.sound) snprintf(message, sizeof(message), "This recording cannot be read");
}

static void toggle_play(void) {
    if (play.on) {
        play.on = 0;
        return;
    }
    if (chosen < 0) choose(0);
    int marked = mark_from >= 0 && mark_to != mark_from;
    if (marked) play_from(mark_from < mark_to ? mark_from : mark_to, mark_from < mark_to ? mark_to : mark_from);
    else play_from(play.at, play.frames);
}

static void toggle_record(void) {
    char path[PATH_ROOM];
    message[0] = 0;
    is_naming = 0;
    if (rec.on) {
        int bad = record_stop();
        gui_unsaved(win, 0);
        if (!bad && rec.frames < RATE / 3) { /* (only a slip of the finger) */
            file_delete(rec.path);
            refresh(NULL);
            return;
        }
        refresh(path_name(rec.path));
        int i = chosen;
        chosen = -1;
        choose(i);
        if (bad) play_load(NULL), snprintf(message, sizeof(message), "The disk is full: only the beginning was saved");
        return;
    }
    play_load(NULL);
    mark_from = -1;
    chosen = -1;
    fresh_name(path);
    const char *problem = record_start(source, path);
    if (problem) snprintf(message, sizeof(message), "%s", problem);
    else gui_unsaved(win, 1);
}

/* The marked part as a recording of its own. */
static void save_part(void) {
    char path[PATH_ROOM], from[PATH_ROOM];
    if (chosen < 0 || !play.sound || mark_from < 0 || mark_from == mark_to) return;
    i64 a = mark_from < mark_to ? mark_from : mark_to, b = mark_from < mark_to ? mark_to : mark_from;
    path_of(chosen, from);
    char *dot = strrchr(from, '.');
    if (dot) *dot = 0;
    snprintf(path, sizeof(path), "%.200s, part.flac", from);
    path_make_free(path);
    static float in[2 * 1024];
    static short out[2 * 1024];
    mutex_lock(&play.lock);
    play.on = 0;
    int channels = audio_info(play.sound)->channels > 1 ? 2 : 1, n, bad = 1;
    char title[128];
    snprintf(title, sizeof(title), "%s", path_name(from));
    FlacWriter *f = flac_write(path, play.rate, channels, title);
    if (f) {
        bad = 0;
        audio_seek(play.sound, a);
        while (a < b && (n = audio_read(play.sound, in, 1024)) > 0) {
            if (n > b - a) n = (int)(b - a);
            for (int i = 0; i < n; i++)
                for (int c = 0; c < channels; c++) {
                    float s = in[2 * i + c] * 32768;
                    out[i * channels + c] = (short)(s > 32767 ? 32767 : s < -32768 ? -32768 : s < 0 ? s - 0.5f : s + 0.5f);
                }
            if (flac_write_samples(f, out, n) != 0) break;
            a += n;
        }
        bad = flac_write_end(f) != 0;
    }
    mutex_unlock(&play.lock);
    refresh(path_name(path));
    int i = chosen;
    chosen = -1;
    if (bad) snprintf(message, sizeof(message), "The part could not be saved"), play_load(NULL);
    else choose(i);
}

static void name_begin(void) {
    if (chosen < 0 || rec.on) return;
    char name[128];
    strcpy(name, items[chosen].name);
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;
    oneline_set(&naming, name);
    is_naming = 1;
}

static void name_end(void) {
    char from[PATH_ROOM], to[PATH_ROOM];
    const char *dot = strrchr(items[chosen].name, '.');
    is_naming = 0;
    path_of(chosen, from);
    if (!naming.text[0] || strchr(naming.text, '/')) return;
    snprintf(to, sizeof(to), "%s/%.110s%s", FOLDER, naming.text, dot ? dot : "");
    if (!strcmp(from, to)) return;
    if (file_stat(to, NULL, NULL) >= 0) snprintf(message, sizeof(message), "There is one with that name already");
    else if (file_rename(from, to) != 0) snprintf(message, sizeof(message), "It could not be renamed: %s", last_error());
    if (message[0]) {
        play_load(NULL);
        chosen = -1;
        return;
    }
    refresh(path_name(to));
    if (chosen >= 0) snprintf(play.path, sizeof(play.path), "%s", to);
}

static void throw_away(void) {
    char path[PATH_ROOM];
    if (chosen < 0 || rec.on) return;
    int i = chosen;
    path_of(i, path);
    play_load(NULL);
    trash_put(path, NULL);
    refresh(NULL);
    choose(i < item_count ? i : item_count - 1);
}

static void menu(int x, int y) {
    char path[PATH_ROOM], line[PATH_ROOM + 20];
    const gui_menu_item list[] = {{"Play", "Enter", 0, 0}, {"Open in Music", NULL, ICON_MUSIC, 0}, {NULL, NULL, 0, 0}, {"Rename", "F2", 0, 0}, {"Show in Files", NULL, ICON_FOLDER, 0}, {"Move to the Trash", "Del", ICON_TRASH, 0}};
    path_of(chosen, path);
    int pick = gui_menu(win, x, y, list, 6);
    if (pick == 0) play_from(0, play.frames);
    if (pick == 1) snprintf(line, sizeof(line), "music \"%s\"", path), gui_launch(line);
    if (pick == 3) name_begin();
    if (pick == 4) snprintf(line, sizeof(line), "files \"%s\"", FOLDER), gui_launch(line);
    if (pick == 5) throw_away();
}

static void press(int id) {
    switch (id) {
    case B_RECORD: toggle_record(); break;
    case B_PAUSE: rec.paused = !rec.paused; break;
    case B_PLAY: toggle_play(); break;
    case B_MICROPHONE: source = 1; break;
    case B_PLAYING: source = 0; break;
    case B_CUT: save_part(); break;
    }
    if (id == B_MICROPHONE || id == B_PLAYING) gui_setting_set("recorder_source", source ? "1" : "0");
}

static void key(int k, int mods) {
    if (is_naming) {
        if (k == '\r' || k == '\n') name_end();
        else if (k == KEY_ESCAPE) is_naming = 0;
        else oneline_key(&naming, k, mods);
        return;
    }
    i64 step = play.rate * 5;
    switch (k) {
    case ' ': case CTRL('R'): toggle_record(); break;
    case '\r': case '\n': if (!rec.on) toggle_play(); break;
    case 'p': if (rec.on) rec.paused = !rec.paused; break;
    case KEY_UP: choose(chosen - 1); break;
    case KEY_DOWN: choose(chosen + 1); break;
    case KEY_F1 + 1: name_begin(); break;
    case KEY_DELETE: throw_away(); break;
    case KEY_LEFT: case KEY_RIGHT:
        if (play.sound && !rec.on) {
            i64 at = play.at + (k == KEY_LEFT ? -step : step);
            int on = play.on;
            play_from(at < 0 ? 0 : at >= play.frames ? play.frames - 1 : at, play.frames);
            play.on = on;
        }
        break;
    case KEY_ESCAPE: mark_from = -1; break;
    }
}

static i64 frame_at(int x) {
    i64 at = (i64)(x - WAVE_X - 4) * play.frames / (wave_w() - 8);
    return at < 0 ? 0 : at > play.frames ? play.frames : at;
}

static void mouse(const gui_message *m) {
    static int was;
    static u64 last;
    int down = m->c & ~was;
    pointer_x = m->a, pointer_y = m->b;
    was = m->c;
    if (held && !(m->c & MOUSE_LEFT)) {
        held = 0;
        if (mark_from == mark_to) { /* only a click: go there */
            int on = play.on;
            play_from(mark_from >= play.frames ? 0 : mark_from, play.frames);
            play.on = on;
            mark_from = -1;
        }
    } else if (held) mark_to = frame_at(m->a);
    if (!down) return;
    if (is_naming && !(m->b >= LIST_Y && first + (m->b - LIST_Y - 4) / ROW == chosen)) name_end();
    if (down & MOUSE_LEFT)
        for (int i = buttons - 1; i >= 0; i--) if (over_box(button[i].x, button[i].y, button[i].w, button[i].h)) {
            press(button[i].id);
            return;
        }
    if (m->b >= LIST_Y + 4 && m->a < win->width - 16) {
        int i = first + (m->b - LIST_Y - 4) / ROW, twice = i == chosen && uptime_ms() - last < 400;
        last = uptime_ms();
        if (i >= item_count || is_naming) return;
        choose(i);
        if (down & MOUSE_RIGHT) menu(m->a, m->b);
        else if (twice) play_from(0, play.frames);
    } else if ((down & MOUSE_LEFT) && play.sound && !rec.on && over_box(WAVE_X, WAVE_Y, wave_w(), WAVE_H)) {
        held = 1;
        mark_from = mark_to = frame_at(m->a);
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    int seconds = 0, microphone = 1;
    const char *to = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--playing")) microphone = 0;
        else if (argv[i][0] != '-') to = argv[i];
        else {
            eprintf("usage: recorder [--seconds N [--playing] [FILE.flac or FILE.wav]]\n");
            return 1;
        }
    }
    if (seconds > 0) return alone(seconds, microphone, to);
    win = gui_window_new_resizable(560, 480, "Sound recorder");
    if (!win) {
        eprintf("recorder: the desktop is not running (recorder --seconds N works without it)\n");
        return 1;
    }
    char text[8];
    if (gui_setting("recorder_source", text, sizeof(text)) == 0) source = text[0] != '0';
    items = calloc(MOST, sizeof(Item));
    play.shape = malloc(SHAPE);
    if (!items || !play.shape) return 1;
    play.rate = RATE;
    gui_want_hover(win);
    refresh(NULL);
    thread_create(listener, NULL);
    thread_create(player, NULL);
    thread_create(shaper, NULL);
    draw();
    gui_message m;
    int drawn = 0;
    for (;;) {
        int busy = rec.on || play.on || (play.sound && drawn != play.shaped);
        int got = gui_next(&m, busy ? 50 : -1);
        if (got < 0) break;
        if (got > 0) {
            if (m.type == MSG_CLOSE) break;
            if (m.type == MSG_RESIZED) gui_resized(win, &m);
            else if (m.type == MSG_KEY) key(m.a, m.d);
            else if (m.type == MSG_MOUSE) mouse(&m);
            else if (m.type == MSG_WHEEL) first += m.c;
            else if (m.type == MSG_FOCUS && m.a && !rec.on && !is_naming) {
                char name[128] = "";
                if (chosen >= 0) strcpy(name, items[chosen].name);
                refresh(name);
            } else if (m.type != MSG_THEME) continue;
        }
        if (rec.on && rec.problem) toggle_record();
        drawn = play.shaped;
        if (!gui_waiting()) draw();
    }
    if (rec.on) record_stop();
    play.quit = rec.quit = 1;
    return 0;
}
