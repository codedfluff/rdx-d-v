/* music - the music player: everything in ~/Music by song, album and artist,
   playlists, an equalizer. Plays MP3, FLAC, Ogg Vorbis, M4A and WAV, one song
   after the other without a gap.

   music                 the player
   music FILE or FOLDER  play that (in the player that is open, if one is)
   music --list          only say what there is, as text

   Space pauses, Left and Right go 5 seconds, N and P to the next song and the
   one before, + and - make it louder and quieter, Ctrl+F searches. */
#include "gui.h"
#include "ui.h"
#include "image.h"
#include "oneline.h"
#include "music/engine.c"
#include "music/library.c"

void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *)); /* (libc.c) */

#define SIDE 196
#define BAR 88
#define HEAD 58
#define COLUMNS_H 24
#define ROW 26
#define TILE 158

enum { V_SONGS, V_ALBUMS, V_ARTISTS, V_QUEUE, V_NOW, V_SOUND, V_ALBUM, V_ARTIST, V_LIST }; /* V_LIST + i: a playlist */

static gui_window *win;
static int view, view_before = V_SONGS;
static const char *view_name = "", *view_artist = ""; /* which album or artist */
static int scroll, sort_by = 1, sort_down;
static oneline search;
static int searching, naming = -1;    /* naming: a playlist's name is being written */
static oneline new_name;
static int mouse_x = -1, mouse_y = -1, buttons, clicked, twice, right_click, mods_now;
static int held, held_from;           /* held: 1 the place in the song, 2 the volume, 3 the scroll bar, 4 songs that may be dragged, 5 that are, 10 + i a slider */
static u64 last_click;
static int last_click_row = -2;

/* what is shown */
static Song **shown;
static int shown_count, shown_room;
static char *picked;                  /* for each: chosen */
static int pick_at = -1;              /* the last one that was */
typedef struct { const char *name, *artist; Song *first; int count, seconds, year; } Group; /* an album, or an artist */
static Group *groups;
static int group_count;
static int dirty = 1;                 /* has to be gathered again */

/* what is played */
static List queue, plain;             /* plain: as it was before it was shuffled */
static int queue_at = -1, given_next; /* given_next: the id the engine was told to go on with */
static int shuffled, repeating;       /* repeating: 1 all, 2 this one */
static int volume = 70;
static EngineState now;
static char trouble[300];
static u64 trouble_until;
static int bad_in_a_row;

static int over(int x, int y, int w, int h) { return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h; }

/* ---------------------------------------------------------------- covers */

#define COVERS 240
#define COVER_SIZE 240
typedef struct { const char *album, *artist, *path; canvas small; int state; u64 used; } Cover; /* state: 0 free, 1 wanted, 2 being made, 3 there, 4 there is none */
static Cover covers[COVERS];
static mutex_t cover_lock;
static cond_t cover_wanted;
static volatile int cover_news, cover_quit;

static int cover_from(const unsigned char *data, size_t len, canvas *out) {
    image img;
    char why[96];
    if (image_decode(data, len, &img, why) != 0) return -1;
    int w = COVER_SIZE, h = COVER_SIZE;
    *out = canvas_new(w, h);
    if (out->pixels) {
        /* (filled: what is too long is cut off on both sides) */
        int iw = img.width > img.height ? (int)((i64)img.width * h / img.height) : w, ih = img.height > img.width ? (int)((i64)img.height * w / img.width) : h;
        fill_rect(out, 0, 0, w, h, 0xFFFFFF);
        image_draw(out, &img, (w - iw) / 2, (h - ih) / 2, iw, ih);
    }
    image_free(&img);
    return out->pixels ? 0 : -1;
}

static void cover_maker(void *unused) {
    (void)unused;
    static AudioInfo info;
    mutex_lock(&cover_lock);
    while (!cover_quit) {
        Cover *c = NULL;
        for (int i = 0; i < COVERS; i++) /* the one that was asked for last */
            if (covers[i].state == 1 && (!c || covers[i].used > c->used)) c = &covers[i];
        if (!c) {
            cond_wait_for(&cover_wanted, &cover_lock, 1000);
            continue;
        }
        c->state = 2;
        const char *path = c->path;
        mutex_unlock(&cover_lock);
        canvas made = {0};
        int bad = -1;
        if (audio_look(path, &info, 1) == 0 && info.cover) bad = cover_from(info.cover, info.cover_len, &made);
        audio_info_free(&info);
        static const char *const NAMES[] = {"cover.jpg", "folder.jpg", "cover.png", "folder.png", "Cover.jpg", "Folder.jpg", "front.jpg"};
        for (int i = 0; i < 7 && bad; i++) {
            char beside[420];
            snprintf(beside, sizeof(beside), "%s", path);
            char *slash = strrchr(beside, '/');
            if (!slash) break;
            snprintf(slash + 1, sizeof(beside) - (size_t)(slash + 1 - beside), "%s", NAMES[i]);
            if (file_stat(beside, NULL, NULL) != 0) continue;
            size_t len;
            char *data = read_all(beside, &len);
            if (data) bad = cover_from((unsigned char *)data, len, &made);
            free(data);
        }
        mutex_lock(&cover_lock);
        c->small = made;
        c->state = bad ? 4 : 3;
        cover_news = 1;
    }
    mutex_unlock(&cover_lock);
}

/* A song's cover, or a note on a colour of the album's own. */
static void draw_cover(const Song *s, int x, int y, int size, int round) {
    canvas *c = &win->pixels;
    Cover *found = NULL, *oldest = NULL;
    if (s) {
        mutex_lock(&cover_lock);
        for (int i = 0; i < COVERS; i++) {
            Cover *k = &covers[i];
            if (k->state && k->album == s->album && k->artist == s->album_artist && (s->album[0] || k->path == s->path)) {
                found = k;
                break;
            }
            if (k->state != 2 && (!oldest || k->used < oldest->used)) oldest = k;
        }
        if (!found && oldest) {
            free(oldest->small.pixels);
            *oldest = (Cover){s->album, s->album_artist, s->path, {0}, 1, 0};
            found = oldest;
            cond_wake(&cover_wanted);
        }
        if (found) found->used = uptime_ms();
        if (found && found->state == 3) {
            const canvas *p = &found->small;
            for (int j = 0; j < size; j++)
                for (int i = 0; i < size; i++) { /* the mean of what a pixel covers */
                    int px = x + i, py = y + j, alpha = round ? ui_corner(i, j, size, size, round) : 255;
                    if (px < 0 || py < 0 || px >= c->width || py >= c->height || !alpha) continue;
                    int x0 = i * p->width / size, x1 = (i + 1) * p->width / size, y0 = j * p->height / size, y1 = (j + 1) * p->height / size, n = 0;
                    unsigned r = 0, g = 0, b = 0;
                    if (x1 <= x0) x1 = x0 + 1;
                    if (y1 <= y0) y1 = y0 + 1;
                    for (int v = y0; v < y1; v++)
                        for (int u = x0; u < x1; u++, n++) {
                            unsigned q = p->pixels[v * p->stride + u];
                            r += q >> 16 & 255, g += q >> 8 & 255, b += q & 255;
                        }
                    unsigned under = c->pixels[py * c->stride + px], a = (unsigned)alpha, m = (unsigned)n;
                    r = (r / m * a + (under >> 16 & 255) * (255 - a)) / 255, g = (g / m * a + (under >> 8 & 255) * (255 - a)) / 255, b = (b / m * a + (under & 255) * (255 - a)) / 255;
                    c->pixels[py * c->stride + px] = r << 16 | g << 8 | b;
                }
            mutex_unlock(&cover_lock);
            return;
        }
        mutex_unlock(&cover_lock);
    }
    static const unsigned TOP[] = {0x6FA8DC, 0x8E7CC3, 0x76C48F, 0xE8A15B, 0xD9727F, 0x5FB6B8, 0xA9A46A, 0x7F8FA9};
    unsigned hash = 5;
    if (s)
        for (const char *p = s->album[0] ? s->album : s->path; *p; p++) hash = hash * 31 + (unsigned char)*p;
    unsigned top = TOP[hash % 8], low = (top >> 1 & 0x7F7F7F) + 0x101820;
    ui_box(c, x, y, size, size, round, top, low);
    ui_icon(c, x + size / 4, y + size / 4, size / 2, ICON_MUSIC);
}

/* ---------------------------------------------------------------- what is shown */

static int same_part(const char *text, const char *want) { /* want: in small letters */
    for (; *text; text += utf8_next(text, 8, 0)) {
        const char *a = text, *b = want;
        for (;;) {
            unsigned x, y;
            if (!*b) return 1;
            if (!*a) break;
            a += utf8_get(a, (i64)strlen(a), &x);
            b += utf8_get(b, (i64)strlen(b), &y);
            if (utf8_base(utf8_lower(x)) != utf8_base(utf8_lower(y))) break;
        }
    }
    return !*want;
}

/* Every word has to be somewhere in what the song says. */
static int wanted(const Song *s, const char *words) {
    char word[80];
    while (*words) {
        size_t n = 0;
        while (*words == ' ') words++;
        for (; *words && *words != ' '; words++)
            if (n < sizeof(word) - 1) word[n++] = *words;
        word[n] = 0;
        if (n && !same_part(s->title, word) && !same_part(s->artist, word) && !same_part(s->album, word) && !same_part(s->genre, word)) return 0;
    }
    return 1;
}

static int compare_text(const char *a, const char *b) { /* without caring for capitals, accents and "The " */
    if (a == b) return 0;
    if (!strncasecmp(a, "the ", 4)) a += 4;
    if (!strncasecmp(b, "the ", 4)) b += 4;
    if (!*a != !*b) return *a ? -1 : 1; /* (nothing goes last) */
    while (*a && *b) {
        unsigned x, y;
        a += utf8_get(a, (i64)strlen(a), &x);
        b += utf8_get(b, (i64)strlen(b), &y);
        x = utf8_base(utf8_lower(x)), y = utf8_base(utf8_lower(y));
        if (x != y) return x < y ? -1 : 1;
    }
    return *a ? 1 : *b ? -1 : 0;
}

static int by_album(const Song *a, const Song *b) {
    int r = compare_text(a->album, b->album);
    if (!r) r = compare_text(a->album_artist, b->album_artist);
    if (!r) r = a->disc - b->disc;
    if (!r) r = a->track - b->track;
    return r ? r : compare_text(a->title, b->title);
}

static int by_column(const void *p, const void *q) {
    const Song *a = *(Song *const *)p, *b = *(Song *const *)q;
    int r = 0;
    if (sort_by == 1) r = compare_text(a->title, b->title);
    else if (sort_by == 2) r = compare_text(a->artist, b->artist);
    else if (sort_by == 4) r = a->seconds - b->seconds;
    if (!r) r = by_album(a, b);
    if (!r) r = a->id - b->id;
    return sort_down ? -r : r;
}

static int by_year(const void *p, const void *q) { /* an artist's albums: the newest first */
    const Song *a = *(Song *const *)p, *b = *(Song *const *)q;
    if (a->album != b->album && a->year != b->year) return b->year - a->year;
    int r = by_album(a, b);
    return r ? r : a->id - b->id;
}

static int by_place(const void *p, const void *q) {
    const Song *a = *(Song *const *)p, *b = *(Song *const *)q;
    int r = by_album(a, b);
    return r ? r : a->id - b->id;
}

static int by_name(const void *p, const void *q) {
    const Group *a = p, *b = q;
    int r = compare_text(a->name, b->name);
    return r ? r : compare_text(a->artist, b->artist);
}

static const char *artist_of(const Song *s) { return s->album_artist[0] ? s->album_artist : s->artist; }

static void gather(void) {
    char low[260];
    int n = 0;
    dirty = 0;
    for (const char *p = search.text; *p && n < 250;) {
        unsigned ch;
        p += utf8_get(p, (i64)strlen(p), &ch);
        n += utf8_put(low + n, utf8_lower(ch));
    }
    low[n] = 0;
    const List *list = view == V_QUEUE ? &queue : view >= V_LIST ? &lists[view - V_LIST] : NULL;
    int most = list ? list->count : song_count;
    if (most > shown_room) {
        shown_room = most + 256;
        free(shown), free(picked), free(groups);
        shown = malloc(sizeof(Song *) * (size_t)shown_room);
        picked = malloc((size_t)shown_room);
        groups = malloc(sizeof(Group) * (size_t)shown_room);
        if (!shown || !picked || !groups) shown_room = 0;
    }
    shown_count = group_count = 0;
    if (!shown_room) return;
    memset(picked, 0, (size_t)shown_room);
    pick_at = -1;
    if (list) { /* in their own order, and all: rows are places in it */
        memcpy(shown, list->song, sizeof(Song *) * (size_t)list->count);
        shown_count = list->count;
        return;
    }
    mutex_lock(&songs_lock);
    for (int i = 0; i < song_count && shown_count < shown_room; i++) {
        Song *s = songs[i];
        if (!s->here || !s->title[0]) continue;
        if (view == V_ALBUM && (s->album != view_name || artist_of(s) != view_artist)) continue;
        if (view == V_ARTIST && s->artist != view_name && s->album_artist != view_name) continue;
        if ((view <= V_ARTISTS) && !wanted(s, low)) continue;
        shown[shown_count++] = s;
    }
    mutex_unlock(&songs_lock);
    if (view == V_ALBUMS || view == V_ARTISTS) {
        /* Sorted by album, all of a group lie together (artists: they are
           sorted for themselves afterwards). */
        static int *table;
        if (!table) table = malloc(sizeof(int) * TABLE);
        if (!table) return;
        memset(table, -1, sizeof(int) * TABLE);
        for (int i = 0; i < shown_count; i++) {
            Song *s = shown[i];
            const char *name = view == V_ALBUMS ? s->album : artist_of(s), *artist = view == V_ALBUMS ? artist_of(s) : "";
            unsigned h = (unsigned)((size_t)name * 31 + (size_t)artist * 7) * 2654435761u >> 15;
            while (table[h & (TABLE - 1)] >= 0 && (groups[table[h & (TABLE - 1)]].name != name || groups[table[h & (TABLE - 1)]].artist != artist)) h++;
            int *g = &table[h & (TABLE - 1)];
            if (*g < 0) groups[*g = group_count++] = (Group){name, artist, s, 0, 0, s->year};
            Group *to = &groups[*g];
            to->count++;
            to->seconds += s->seconds;
            if (by_album(s, to->first) < 0) to->first = s;
        }
        qsort(groups, (size_t)group_count, sizeof(Group), by_name);
        return;
    }
    qsort(shown, (size_t)shown_count, sizeof(Song *), view == V_ALBUM ? by_place : view == V_ARTIST ? by_year : by_column);
}

static void go(int to) {
    if (to != view) view_before = view;
    view = to;
    scroll = 0;
    dirty = 1;
}

/* ---------------------------------------------------------------- the queue */

static Song *playing_song(void) { return queue_at >= 0 && queue_at < queue.count ? queue.song[queue_at] : NULL; }

static int place_after(int at) { /* which one comes next, or -1 */
    if (repeating == 2) return at;
    if (at + 1 < queue.count) return at + 1;
    return repeating && queue.count ? 0 : -1;
}

static void tell_next(void) {
    int at = place_after(queue_at);
    Song *s = queue_at >= 0 && at >= 0 ? queue.song[at] : NULL;
    given_next = s ? s->id : 0;
    engine_next(s ? s->path : NULL, given_next);
}

static void name_window(void) {
    const Song *s = playing_song();
    char title[100];
    if (s) snprintf(title, sizeof(title), "%s%s%s", s->title, s->artist[0] ? " - " : "", s->artist);
    gui_set_title(win, s ? title : "Music");
}

static void play_place(int at, i64 from, int playing) {
    if (at < 0 || at >= queue.count) {
        queue_at = -1;
        given_next = 0;
        engine_play(NULL, 0, 0, 0);
    } else {
        queue_at = at;
        engine_play(queue.song[at]->path, queue.song[at]->id, from, playing);
        tell_next();
    }
    if (view == V_QUEUE) dirty = 1;
    name_window();
}

static unsigned chance(unsigned below) {
    unsigned v;
    getrandom(&v, sizeof(v));
    return (unsigned)((u64)v * below >> 32);
}

static void copy_list(List *to, const List *from) {
    to->count = 0;
    for (int i = 0; i < from->count; i++) list_put(to, -1, from->song[i]);
}

/* The one that plays goes first, all others by chance. */
static void shuffle(void) {
    copy_list(&plain, &queue);
    if (queue_at > 0) {
        Song *s = queue.song[queue_at];
        queue.song[queue_at] = queue.song[0];
        queue.song[0] = s;
    }
    if (queue_at >= 0) queue_at = 0;
    for (int i = queue.count - 1, low = queue_at >= 0 ? 1 : 0; i > low; i--) {
        int k = low + (int)chance((unsigned)(i - low + 1));
        Song *s = queue.song[i];
        queue.song[i] = queue.song[k];
        queue.song[k] = s;
    }
}

static void set_shuffle(int on) {
    if (on == shuffled) return;
    shuffled = on;
    if (on) shuffle();
    else {
        Song *s = playing_song();
        /* (what was added meanwhile stays, at the end) */
        for (int i = 0; i < queue.count; i++) {
            int had = 0;
            for (int k = 0; k < plain.count && !had; k++) had = plain.song[k] == queue.song[i];
            if (!had) list_put(&plain, -1, queue.song[i]);
        }
        copy_list(&queue, &plain);
        for (int i = 0; s && i < queue.count; i++)
            if (queue.song[i] == s) {
                queue_at = i;
                break;
            }
    }
    if (queue_at >= 0) tell_next();
    if (view == V_QUEUE) dirty = 1;
}

/* Play these, beginning with one of them (-1: any, if shuffled). */
static void play_all(Song **list, int count, int first) {
    if (!count) return;
    List from = {.song = NULL};
    for (int i = 0; i < count; i++) list_put(&from, -1, list[i]); /* (it may be the queue itself) */
    copy_list(&queue, &from);
    free(from.song);
    queue_at = first >= 0 ? first : shuffled ? (int)chance((unsigned)count) : 0;
    if (shuffled) shuffle();
    bad_in_a_row = 0;
    play_place(queue_at, 0, 1);
}

static void add_to_queue(Song **list, int count, int next) {
    int empty = !queue.count;
    for (int i = 0; i < count; i++) list_put(&queue, next && queue_at >= 0 ? queue_at + 1 + i : -1, list[i]);
    if (empty) play_place(0, 0, 1);
    else if (queue_at >= 0) tell_next();
    if (view == V_QUEUE) dirty = 1;
}

static void step(int by) {
    if (!queue.count) return;
    int at = queue_at + by;
    if (by < 0 && now.at > 3 * RATE) at = queue_at;
    if (at < 0) at = repeating ? queue.count - 1 : 0;
    if (at >= queue.count) at = 0;
    bad_in_a_row = 0;
    play_place(at, 0, now.playing || now.ended);
}

static void toggle(void) {
    if (queue_at < 0) {
        if (queue.count) play_place(0, 0, 1);
        else if (shown_count && view != V_QUEUE) play_all(shown, shown_count, -1);
        else {
            /* (everything) */
            int was = view;
            view = V_SONGS;
            gather();
            play_all(shown, shown_count, -1);
            view = was;
            dirty = 1;
        }
    } else if (now.ended) play_place(queue_at, 0, 1);
    else engine_pause(!now.playing);
}

static void seek_to(i64 at) {
    const Song *s = playing_song();
    if (!s) return;
    if (at > now.frames - RATE / 4) at = now.frames - RATE / 4;
    engine_play(s->path, s->id, at < 0 ? 0 : at, now.playing);
    tell_next();
}

static void say_trouble(const char *what, const char *why) {
    snprintf(trouble, sizeof(trouble), "%s: %s", what, why);
    trouble_until = uptime_ms() + 6000;
}

/* What has happened in the engine since the last look. */
static int follow(void) {
    int was = now.turn, changed = 0;
    engine_look(&now);
    if (now.problem) {
        const Song *s = song_by_id(now.problem);
        say_trouble(s ? s->title : "This song", now.why);
        changed = 1;
        /* On to the next one, unless none can be played. */
        if (++bad_in_a_row <= queue.count && bad_in_a_row < 20) {
            int at = queue_at;
            if (now.problem == given_next && now.id) at = place_after(queue_at); /* (it was the one after what plays now) */
            if (repeating == 2) at = -1;
            else if (at + 1 < queue.count) at++;
            else at = repeating ? 0 : -1;
            if (now.id && now.last && now.problem == given_next) { /* let this one end first */
                Song *next = at >= 0 ? queue.song[at] : NULL;
                given_next = next ? next->id : 0;
                engine_next(next ? next->path : NULL, given_next);
            } else if (at >= 0) play_place(at, 0, 1);
        }
        return 1;
    }
    if (now.turn != was) {
        bad_in_a_row = 0;
        if (now.by_itself && queue.count) { /* It has gone on: to which one? */
            int from = queue_at < 0 ? 0 : queue_at;
            for (int i = repeating == 2 ? 0 : 1; i <= queue.count; i++)
                if (queue.song[(from + i) % queue.count]->id == now.id) {
                    queue_at = (from + i) % queue.count;
                    break;
                }
            tell_next();
            name_window();
            if (view == V_QUEUE) dirty = 1;
        }
        changed = 1;
    }
    return changed;
}

/* ---------------------------------------------------------------- drawing */

static void clock_words(int s, char *out, size_t max) {
    if (s >= 3600) snprintf(out, max, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, max, "%d:%02d", s / 60, s % 60);
}

static void how_much(int count, i64 seconds, char *out, size_t max) {
    if (seconds >= 3600) snprintf(out, max, "%d song%s, %d h %d min", count, count == 1 ? "" : "s", (int)(seconds / 3600), (int)(seconds / 60 % 60));
    else snprintf(out, max, "%d song%s, %d min", count, count == 1 ? "" : "s", (int)((seconds + 30) / 60));
}

static void triangle(canvas *c, int x, int y, int size, int left, unsigned color) {
    for (int i = 0; i < size; i++) fill_rect(c, left ? x + size - 1 - i : x + i, y + i, 1, (size - i) * 2 - 1, color);
}

static int button(int x, int y, int w, int h, const char *label, int state) {
    int lit = over(x, y, w, h);
    ui_button(&win->pixels, x, y, w, h, label, state | (lit ? UI_LIT : 0));
    return clicked && lit && !(state & UI_OFF);
}

static int side_row(int y, int icon, const char *label, int to, int *drop) {
    canvas *c = &win->pixels;
    int lit = over(6, y, SIDE - 13, 26);
    if (view == to || lit) ui_pick(c, 6, y, SIDE - 13, 26, view == to);
    ui_icon(c, 14, y + 5, 16, icon);
    ui_text_fit(c, 38, y + 5, SIDE - 52, label, UI_SIZE, view == to, UI_INK);
    if (lit && drop) *drop = to;
    return lit && clicked;
}

static int drop_on = -1, drop_row = -1;  /* where songs that are dragged would go */
static int menu_for = -1;                /* a playlist whose menu is wanted */

static void draw_side(void) {
    canvas *c = &win->pixels;
    int h = win->height - BAR;
    ui_surface(c, 0, 0, SIDE, h, 0, 0xF3F7FC, 0xE7EEF7);
    ui_surface(c, SIDE - 1, 0, 1, h, 0, 0xB4C5D8, 0xB4C5D8);
    ui_field(c, 8, 10, SIDE - 17, 26, search.text, searching ? search.caret : -1, "Search");
    if (clicked && over(8, 10, SIDE - 17, 26)) {
        searching = 1;
        oneline_click(&search, mouse_x - 14);
        if (view > V_ARTISTS) go(V_SONGS);
    } else if (clicked) searching = 0;
    int y = 46;
    static const struct { const char *label; int view, icon; } ROWS[] = {
        {"Songs", V_SONGS, ICON_MUSIC}, {"Albums", V_ALBUMS, ICON_PICTURES}, {"Artists", V_ARTISTS, ICON_USER}, {"Playing now", V_NOW, ICON_SOUND}, {"What comes next", V_QUEUE, ICON_LOG}, {"Equalizer", V_SOUND, ICON_CONTROL}};
    for (int i = 0; i < 6; i++, y += 27)
        if (side_row(y, ROWS[i].icon, ROWS[i].label, ROWS[i].view, ROWS[i].view == V_QUEUE ? &drop_on : NULL)) go(ROWS[i].view);
    y += 8;
    ui_text(c, 14, y, "PLAYLISTS", 11, 1, UI_FAINT);
    y += 20;
    for (int i = 0; i < list_count && y + 27 < h - 30; i++, y += 27) {
        if (naming == i) {
            ui_field(c, 8, y, SIDE - 17, 26, new_name.text, new_name.caret, "Name");
            continue;
        }
        if (side_row(y, ICON_NOTES, lists[i].name, V_LIST + i, &drop_on)) go(V_LIST + i);
        if (right_click && over(6, y, SIDE - 13, 26)) menu_for = i;
    }
    if (list_count < LISTS_MOST && button(12, h - 34, SIDE - 26, 26, "New playlist", 0)) menu_for = -2;
}

static int rows_top(void) { return HEAD + COLUMNS_H; }
static int rows_shown(void) { return (win->height - BAR - rows_top()) / ROW; }

static void column_places(int *x, int *w) { /* number, title, artist, album, time */
    int left = SIDE + 8, room = win->width - left - 20 - 40 - 56;
    x[0] = left, w[0] = 34;
    x[1] = left + 40, w[1] = room * 42 / 100;
    x[2] = x[1] + w[1] + 6, w[2] = room * 28 / 100 - 6;
    x[3] = x[2] + w[2] + 6, w[3] = room - w[1] - w[2] - 18;
    x[4] = win->width - 20 - 52, w[4] = 48;
}

static int menu_row = -1;

static void draw_songs(void) {
    canvas *c = &win->pixels;
    int x[5], w[5], top = rows_top(), rows = rows_shown(), numbered = view >= V_ALBUM || view == V_QUEUE;
    const Song *current = playing_song();
    column_places(x, w);
    static const char *const NAMES[] = {"", "Title", "Artist", "Album", "Time"};
    ui_surface(c, SIDE, HEAD, win->width - SIDE, COLUMNS_H, 0, 0xFBFCFE, 0xEAF0F7);
    ui_surface(c, SIDE, HEAD + COLUMNS_H - 1, win->width - SIDE, 1, 0, 0xC9D5E3, 0xC9D5E3);
    for (int i = 1; i < 5; i++) {
        int lit = view == V_SONGS && over(x[i] - 4, HEAD, w[i] + 8, COLUMNS_H);
        if (lit) ui_pick(c, x[i] - 4, HEAD + 1, w[i] + 8, COLUMNS_H - 3, 0);
        int wide = ui_text(c, x[i], HEAD + 4, NAMES[i], 12, view == V_SONGS && sort_by == i, UI_FAINT);
        if (view == V_SONGS && sort_by == i)
            for (int k = 0; k < 4; k++) fill_rect(c, x[i] + wide + 6 + k, HEAD + (sort_down ? 10 + k : 13 - k), 7 - 2 * k, 1, UI_FAINT);
        if (lit && clicked) {
            sort_down = sort_by == i && !sort_down;
            sort_by = i;
            scroll = 0;
            dirty = 1;
        }
    }
    if (scroll > shown_count - rows) scroll = shown_count - rows;
    if (scroll < 0) scroll = 0;
    drop_row = -1;
    for (int r = 0; r <= rows && scroll + r < shown_count; r++) {
        int i = scroll + r, y = top + r * ROW, lit = over(SIDE, y, win->width - SIDE - 16, ROW) && mouse_y < win->height - BAR;
        const Song *s = shown[i];
        int is = view == V_QUEUE ? i == queue_at : s == current;
        if (y + ROW > win->height - BAR + 6) break;
        if (r & 1) ui_surface(c, SIDE, y, win->width - SIDE, ROW, 0, 0xF7FAFD, 0xF7FAFD);
        if (picked[i] || lit) ui_pick(c, SIDE + 3, y, win->width - SIDE - 20, ROW, picked[i]);
        if (lit) drop_row = mouse_y > y + ROW / 2 ? i + 1 : i;
        char text[24];
        unsigned ink = is ? UI_BLUE : UI_INK;
        if (is) {
            if (now.playing && !now.ended)
                for (int k = 0; k < 3; k++) { /* small bars that move */
                    int tall = 4 + (int)((uptime_ms() / (90 + 25 * (u64)k) + (u64)k * 3) % 9);
                    fill_rect(c, x[0] + 14 + k * 4, y + 19 - tall, 3, tall, UI_BLUE);
                }
            else triangle(c, x[0] + 15, y + 8, 6, 0, UI_BLUE);
        } else {
            int number = view == V_ALBUM && s->track ? s->track : numbered ? i + 1 : 0;
            if (number) {
                snprintf(text, sizeof(text), "%d", number);
                ui_text(c, x[0] + 28 - ui_text_width(text, 12, 0), y + 6, text, 12, 0, UI_FAINT);
            }
        }
        ui_text_fit(c, x[1], y + 5, w[1], s->title, UI_SIZE, is, ink);
        ui_text_fit(c, x[2], y + 5, w[2], s->artist, UI_SIZE, 0, UI_FAINT);
        ui_text_fit(c, x[3], y + 5, w[3], s->album, UI_SIZE, 0, UI_FAINT);
        clock_words(s->seconds, text, sizeof(text));
        if (s->seconds) ui_text(c, x[4] + w[4] - 4 - ui_text_width(text, 12, 0), y + 6, text, 12, 0, UI_FAINT);
        if (lit && clicked) {
            int shift = mods_now & MOD_SHIFT, ctrl = mods_now & MOD_CTRL;
            searching = 0;
            if (shift && pick_at >= 0) {
                memset(picked, 0, (size_t)shown_count);
                for (int k = i < pick_at ? i : pick_at; k <= (i > pick_at ? i : pick_at); k++) picked[k] = 1;
            } else if (ctrl) picked[i] ^= 1, pick_at = i;
            else {
                if (!picked[i]) memset(picked, 0, (size_t)shown_count);
                picked[i] = 1, pick_at = i;
                held = 4, held_from = mouse_x << 16 | (mouse_y & 0xFFFF); /* (perhaps they are dragged) */
            }
            if (twice && !shift && !ctrl) {
                held = 0;
                if (view == V_QUEUE) play_place(i, 0, 1);
                else play_all(shown, shown_count, i);
                return;
            }
        }
        if (lit && right_click) {
            if (!picked[i]) memset(picked, 0, (size_t)shown_count), picked[i] = 1;
            pick_at = i;
            menu_row = i;
        }
    }
    if (shown_count > rows) ui_scrollbar(c, win->width - 14, top, 12, rows * ROW, scroll, rows, shown_count);
    if (held == 5 && (view == V_QUEUE || view >= V_LIST) && over(SIDE, HEAD, win->width - SIDE, win->height - BAR - HEAD)) {
        if (drop_row < 0) drop_row = shown_count;
        int y = top + (drop_row - scroll) * ROW;
        fill_rect(c, SIDE + 6, y - 1, win->width - SIDE - 24, 2, UI_BLUE);
    }
    if (!shown_count) {
        const char *text = view == V_QUEUE ? "Nothing is waiting to be played." : view >= V_LIST ? "Drag songs here, or right-click one and choose Add to a playlist."
                           : search.text[0] ? "No song is like that."
                           : library_busy ? "Looking for music..." : "There is no music yet. Put MP3, FLAC, Ogg, M4A or WAV files into the folder Music, or drop them here.";
        ui_paragraph(c, SIDE + 40, top + 40, win->width - SIDE - 80, text, 14, UI_FAINT);
    }
}

static void draw_tiles(void) {
    canvas *c = &win->pixels;
    int left = SIDE + 14, room = win->width - left - 20, across = room / TILE, artists = view == V_ARTISTS, top = HEAD + 6;
    int tall = TILE + 34, shown_h = win->height - BAR - top;
    if (across < 1) across = 1;
    int wide = room / across, size = TILE - 18, lines = (group_count + across - 1) / across, most = lines * tall - shown_h;
    if (scroll > most) scroll = most;
    if (scroll < 0) scroll = 0;
    for (int i = scroll / tall * across; i < group_count; i++) {
        int y = top + i / across * tall - scroll, x = left + i % across * wide;
        const Group *g = &groups[i];
        if (y >= win->height - BAR) break;
        int lit = over(x, y, wide - 6, tall - 4) && mouse_y >= top && mouse_y < win->height - BAR;
        if (lit) ui_pick(c, x - 5, y - 4, size + 10, tall - 4, 0);
        ui_shadow(c, x, y, size, size, 5, 50);
        draw_cover(g->first, x, y, size, artists ? size / 2 : 5);
        char under[80];
        if (artists) how_much(g->count, g->seconds, under, sizeof(under));
        else snprintf(under, sizeof(under), "%s", g->artist[0] ? g->artist : "Unknown artist");
        const char *name = g->name[0] ? g->name : artists ? "Unknown artist" : "Without an album";
        ui_text_fit(c, x, y + size + 6, size, name, UI_SIZE, 1, UI_INK);
        ui_text_fit(c, x, y + size + 23, size, under, 12, 0, UI_FAINT);
        if (lit && !artists && over(x + size - 42, y + size - 42, 36, 36)) { /* the button to play it at once */
            ui_box(c, x + size - 42, y + size - 42, 36, 36, 18, ui_accent(0x3E8EDE), ui_accent(0x1D5FA8));
            triangle(c, x + size - 28, y + size - 32, 8, 0, 0xFFFFFF);
            if (clicked) {
                view_name = g->name, view_artist = g->artist;
                go(V_ALBUM);
                gather();
                play_all(shown, shown_count, shuffled ? -1 : 0);
                return;
            }
        } else if (lit && !artists) ui_box(c, x + size - 42, y + size - 42, 36, 36, 18, 0x40000000 | (ui_accent(0x3E8EDE) & 0xFFFFFF), 0x40000000 | (ui_accent(0x1D5FA8) & 0xFFFFFF)), triangle(c, x + size - 28, y + size - 32, 8, 0, 0xFFFFFF);
        if (lit && clicked) {
            view_name = g->name, view_artist = g->artist;
            go(artists ? V_ARTIST : V_ALBUM);
            return;
        }
    }
    if (most > 0) ui_scrollbar(c, win->width - 14, top, 12, shown_h, scroll, shown_h, lines * tall);
    if (!group_count) ui_paragraph(c, SIDE + 40, HEAD + 60, win->width - SIDE - 80, search.text[0] ? "Nothing is like that." : library_busy ? "Looking for music..." : "There is no music yet.", 14, UI_FAINT);
}

/* The strength of 40 bands of tones, 0 to 100. */
#define FFT 2048
#define BANDS 40
static void spectrum(int *out) {
    static float turn[FFT * 2], shape[FFT], in[FFT], re[FFT], im[FFT];
    if (turn[0] == 0)
        for (int i = 0; i < FFT; i++) {
            double a = 2 * 3.14159265358979 * i / FFT;
            turn[2 * i] = (float)cos(a), turn[2 * i + 1] = (float)sin(a);
            shape[i] = (float)(0.5 - 0.5 * cos(a));
        }
    engine_samples(now.heard, in, FFT);
    for (int i = 0; i < FFT; i++) {
        int r = 0;
        for (int b = 0; b < 11; b++) r |= (i >> b & 1) << (10 - b);
        re[r] = in[i] * shape[i];
        im[r] = 0;
    }
    for (int size = 2; size <= FFT; size *= 2)
        for (int from = 0; from < FFT; from += size)
            for (int k = 0; k < size / 2; k++) {
                int a = from + k, b = a + size / 2, t = k * (FFT / size) * 2;
                float xr = re[b] * turn[t] + im[b] * turn[t + 1], xi = im[b] * turn[t] - re[b] * turn[t + 1];
                re[b] = re[a] - xr, im[b] = im[a] - xi;
                re[a] += xr, im[a] += xi;
            }
    for (int i = 0; i < BANDS; i++) { /* from 40 to 16000 Hz, each as much wider as it is higher */
        int low = (int)(40 * pow(400, (double)i / BANDS) * FFT / RATE), high = (int)(40 * pow(400, (double)(i + 1) / BANDS) * FFT / RATE);
        float most = 0;
        if (low < 1) low = 1;
        for (int k = low; k <= high && k < FFT / 2; k++) {
            float p = re[k] * re[k] + im[k] * im[k];
            if (p > most) most = p;
        }
        double db = most > 0 ? 10 * log10((double)most / (FFT / 4.0 * (FFT / 4.0))) + i * 0.35 : -100; /* (high tones are weaker in all music) */
        int level = (int)((db + 62) * 100 / 58);
        out[i] = level < 0 ? 0 : level > 100 ? 100 : level;
    }
}

static void draw_now(void) {
    canvas *c = &win->pixels;
    int x = SIDE, w = win->width - SIDE, h = win->height - BAR;
    ui_box(c, x, 0, w, h, 0, 0x22405F, 0x0A1420);
    const Song *s = playing_song();
    if (!s) {
        ui_text(c, x + w / 2 - ui_text_width("Nothing is playing", 16, 0) / 2, h / 2 - 10, "Nothing is playing", 16, 0, 0xB9CCE0);
        return;
    }
    int size = h * 45 / 100;
    if (size > w / 2) size = w / 2;
    if (size > COVER_SIZE * 3 / 2) size = COVER_SIZE * 3 / 2;
    int cx = x + 40, cy = 40, tx = cx + size + 28, room = x + w - tx - 20;
    ui_shadow(c, cx, cy, size, size, 14, 140);
    draw_cover(s, cx, cy, size, 6);
    int y = cy + size / 2 - 50;
    ui_text_fit(c, tx, y, room, s->title, 24, 1, 0xFFFFFF);
    ui_text_fit(c, tx, y + 36, room, s->artist, 17, 0, 0xCFE0F2);
    char line[300];
    snprintf(line, sizeof(line), "%s", s->album);
    if (s->year) snprintf(line + strlen(line), sizeof(line) - strlen(line), "%s%d", line[0] ? ", " : "", s->year);
    ui_text_fit(c, tx, y + 64, room, line, 14, 0, 0x93AEC9);
    static int level[BANDS], peak[BANDS];
    int fresh[BANDS] = {0}, top = cy + size + 24, base = h - 26, tall = base - top, step_w = (w - 80) / BANDS;
    if (now.playing && !now.ended) spectrum(fresh);
    for (int i = 0; i < BANDS && tall > 20; i++) {
        level[i] = fresh[i] > level[i] ? fresh[i] : level[i] > 4 ? level[i] - 4 : 0;
        peak[i] = level[i] >= peak[i] ? level[i] : peak[i] - 1;
        int bh = level[i] * tall / 100, bx = x + 40 + i * step_w;
        ui_box(c, bx, base - bh, step_w - 3, bh + 2, 2, ui_accent(0x7FC4FF), ui_accent(0x2A6DB8));
        fill_rect(c, bx, base - peak[i] * tall / 100 - 4, step_w - 3, 2, 0xCFE6FF);
    }
}

/* ---- the equalizer ---- */

static const struct { const char *name; signed char db[EQ_BANDS]; } PRESETS[] = {
    {"Flat", {0}}, {"More bass", {6, 6, 5, 3, 1, 0, 0, 0, 0, 0}}, {"Less bass", {-6, -5, -4, -2, 0, 0, 0, 0, 0, 0}}, {"More treble", {0, 0, 0, 0, 0, 1, 3, 4, 5, 6}},
    {"Rock", {5, 4, 2, -1, -2, -1, 1, 3, 4, 5}}, {"Pop", {-1, 1, 3, 4, 4, 2, 0, -1, -1, -1}}, {"Classical", {3, 3, 2, 1, 0, 0, 0, 2, 3, 3}}, {"Jazz", {3, 2, 1, 2, -1, -1, 0, 1, 2, 3}},
    {"Voices", {-4, -3, -1, 1, 4, 5, 4, 2, 0, -2}}, {"Quiet hours", {4, 3, 2, 0, 0, 1, 2, 2, 3, 3}}};
#define PRESET_COUNT (int)(sizeof(PRESETS) / sizeof(PRESETS[0]))

static void sound_changed(void) {
    char text[120];
    int n = snprintf(text, sizeof(text), "%d %d", engine.eq_on, engine.even);
    for (int i = 0; i < EQ_BANDS; i++) n += snprintf(text + n, sizeof(text) - (size_t)n, " %d", (int)(engine.eq[i] * 2 + (engine.eq[i] < 0 ? -0.5f : 0.5f)));
    gui_setting_set("music_sound", text);
}

static void sound_load(void) {
    char text[120];
    engine.even = 1;
    if (gui_setting("music_sound", text, sizeof(text)) != 0) return;
    int v[2 + EQ_BANDS] = {0}, n = 0;
    for (char *p = text; *p && n < 2 + EQ_BANDS; n++) {
        v[n] = atoi(p);
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
    }
    engine.eq_on = v[0], engine.even = v[1];
    for (int i = 0; i < EQ_BANDS; i++) engine.eq[i] = v[2 + i] < -24 || v[2 + i] > 24 ? 0 : (float)v[2 + i] / 2;
    engine.eq_changed = 1;
}

static void draw_sound(void) {
    canvas *c = &win->pixels;
    int x = SIDE + 30, y = HEAD + 20, h = win->height - BAR - y - 130, w = win->width - SIDE - 60;
    if (h > 260) h = 260;
    if (h < 60) h = 60;
    int wide = ui_tick(c, x, y, "Use the equalizer", engine.eq_on, 0, over(x, y, 160, 18) ? UI_LIT : 0);
    if (clicked && over(x, y, wide, 18)) engine.eq_on = !engine.eq_on, engine.eq_changed = 1, sound_changed();
    int x2 = x + wide + 40;
    wide = ui_tick(c, x2, y, "All songs equally loud (if their tags say how loud they are)", engine.even, 0, over(x2, y, 380, 18) ? UI_LIT : 0);
    if (clicked && over(x2, y, wide, 18)) engine.even = !engine.even, sound_changed();
    y += 40;
    int each = (w - 40) / EQ_BANDS, mid = y + h / 2;
    ui_text(c, x, y - 7, "+12", 11, 0, UI_FAINT);
    ui_text(c, x, mid - 7, "0", 11, 0, UI_FAINT);
    ui_text(c, x, y + h - 7, "-12", 11, 0, UI_FAINT);
    for (int i = 0; i < 5; i++) fill_rect(c, x + 30, y + i * h / 4, w - 40, 1, UI_RULE);
    int last_x = 0, last_y = 0;
    for (int i = 0; i < EQ_BANDS; i++) {
        int bx = x + 40 + i * each + each / 2, by = mid - (int)(engine.eq[i] * (float)(h / 2) / 12), lit = held == 10 + i || (!held && over(bx - each / 2, y - 10, each, h + 20));
        unsigned color = engine.eq_on ? ui_accent(0x2F7CC8) : UI_FAINT;
        if (i) draw_line(c, last_x, last_y, bx, by, 2, color);
        last_x = bx, last_y = by;
        ui_box(c, bx - 2, y, 4, h, 2, ui_theme(0xD5DFEA), ui_theme(0xD5DFEA));
        ui_box(c, bx - 2, by < mid ? by : mid, 4, by < mid ? mid - by : by - mid, 1, color, color);
        ui_button(c, bx - 11, by - 7, 22, 14, "", lit ? UI_LIT : 0);
        char text[16];
        if (EQ_HZ[i] < 1000) snprintf(text, sizeof(text), "%d", EQ_HZ[i]);
        else snprintf(text, sizeof(text), "%dk", EQ_HZ[i] / 1000);
        ui_text(c, bx - ui_text_width(text, 11, 0) / 2, y + h + 10, text, 11, 0, UI_FAINT);
        if (lit) {
            int half = (int)(engine.eq[i] * 2);
            snprintf(text, sizeof(text), "%s%d%s dB", half > 0 ? "+" : half < 0 ? "-" : "", (half < 0 ? -half : half) / 2, half & 1 ? ".5" : "");
            ui_text(c, bx - ui_text_width(text, 11, 1) / 2, y + h + 26, text, 11, 1, UI_INK);
        }
        if (clicked && lit) held = 10 + i;
        if (held == 10 + i) {
            int half = (mid - mouse_y) * 24 / (h / 2);
            half = half > 24 ? 24 : half < -24 ? -24 : half;
            if ((float)half / 2 != engine.eq[i]) engine.eq[i] = (float)half / 2, engine.eq_on = 1, engine.eq_changed = 1;
        }
    }
    y += h + 50;
    int px = x;
    for (int i = 0; i < PRESET_COUNT; i++) {
        int bw = ui_text_width(PRESETS[i].name, UI_SIZE, 0) + 24, same = 1;
        for (int k = 0; k < EQ_BANDS; k++) same &= engine.eq[k] == (float)PRESETS[i].db[k];
        if (px + bw > x + w) px = x, y += 32;
        if (button(px, y, bw, 26, PRESETS[i].name, same ? UI_ON : 0)) {
            for (int k = 0; k < EQ_BANDS; k++) engine.eq[k] = (float)PRESETS[i].db[k];
            engine.eq_on = 1, engine.eq_changed = 1;
            sound_changed();
        }
        px += bw + 6;
    }
}

static void draw_head(void) {
    canvas *c = &win->pixels;
    char title[200], under[120] = "";
    i64 seconds = 0;
    ui_surface(c, SIDE, 0, win->width - SIDE, HEAD, 0, 0xFFFFFF, 0xF4F8FC);
    for (int i = 0; i < shown_count; i++) seconds += shown[i]->seconds;
    int x = SIDE + 16, right = win->width - 16, many = 1;
    if (view == V_ALBUM || view == V_ARTIST) {
        if (button(x, 16, 30, 26, "", 0)) return go(view_before < V_NOW || view_before == V_ARTIST ? view_before : V_ALBUMS);
        triangle(c, x + 11, 23, 7, 1, UI_INK);
        x += 40;
        if (view == V_ALBUM && shown_count) draw_cover(shown[0], x, 6, 46, 4), x += 56;
    }
    snprintf(title, sizeof(title), "%s", view == V_SONGS ? "Songs" : view == V_ALBUMS ? "Albums" : view == V_ARTISTS ? "Artists" : view == V_QUEUE ? "What comes next" : view == V_SOUND ? "Equalizer"
                                         : view >= V_LIST ? lists[view - V_LIST].name : view_name[0] ? view_name : view == V_ALBUM ? "Without an album" : "Unknown artist");
    if (view == V_ALBUMS || view == V_ARTISTS) snprintf(under, sizeof(under), "%d", group_count), many = 0;
    else if (view == V_SOUND) many = 0;
    else {
        char amount[60];
        how_much(shown_count, seconds, amount, sizeof(amount));
        snprintf(under, sizeof(under), "%s%s%s", view == V_ALBUM ? view_artist : "", view == V_ALBUM && view_artist[0] ? ", " : "", amount);
    }
    int room = right - x - (many ? 210 : 0);
    ui_text_fit(c, x, 9, room, title, 18, 1, UI_INK);
    if (under[0]) ui_text_fit(c, x, 34, room, under, 12, 0, UI_FAINT);
    if (library_busy && view <= V_ARTISTS) ui_text(c, x + ui_text_width(under, 12, 0) + 12, 34, "looking for new music...", 12, 0, UI_FAINT);
    if (many && view == V_QUEUE) {
        if (button(right - 100, 16, 100, 26, "Empty it", shown_count ? 0 : UI_OFF)) {
            queue.count = plain.count = 0;
            play_place(-1, 0, 0);
        }
    } else if (many) {
        if (button(right - 200, 16, 96, 26, "Play all", shown_count ? 0 : UI_OFF)) set_shuffle(0), play_all(shown, shown_count, 0);
        if (button(right - 98, 16, 98, 26, "Shuffle", shown_count ? 0 : UI_OFF)) shuffled = 1, play_all(shown, shown_count, -1);
    }
}

static void draw_bar(void) {
    canvas *c = &win->pixels;
    int y = win->height - BAR, w = win->width;
    const Song *s = playing_song();
    char text[24];
    ui_surface(c, 0, y, w, BAR, 0, 0xF8FBFE, 0xD6E2EF);
    ui_surface(c, 0, y, w, 1, 0, 0x9DB2C9, 0x9DB2C9);
    if (s) {
        int names = w < 780 ? 90 : 150;
        draw_cover(s, 10, y + 12, 64, 4);
        int lit = over(10, y + 12, 60 + names, 64);
        ui_text_fit(c, 84, y + 24, names, s->title, UI_SIZE, 1, lit ? UI_BLUE : UI_INK);
        ui_text_fit(c, 84, y + 43, names, s->artist, 12, 0, UI_FAINT);
        if (lit && clicked) go(V_NOW);
    }
    if (uptime_ms() < trouble_until) ui_text_fit(c, 84, y + 62, w - 100, trouble, 12, 0, ui_theme(0xB03A2E));
    /* The buttons in the middle, the place in the song under them. */
    /* (In a small window the names get less room, then the words go.) */
    int tight = w < 780, names = tight ? 90 : 150, half = tight ? 66 : 142;
    int mid = tight ? 84 + names + 12 + half : w / 2 + 20, by = y + 10;
    if (button(mid - 22, by, 44, 36, "", UI_ON)) toggle();
    if (now.playing && !now.ended && s) fill_rect(c, mid - 7, by + 11, 5, 14, 0xFFFFFF), fill_rect(c, mid + 2, by + 11, 5, 14, 0xFFFFFF);
    else triangle(c, mid - 4, by + 9, 9, 0, 0xFFFFFF);
    unsigned dark = ui_theme(0x3A5270);
    if (button(mid - 66, by + 4, 36, 28, "", 0)) step(-1);
    triangle(c, mid - 50, by + 12, 7, 1, dark), fill_rect(c, mid - 55, by + 12, 3, 13, dark);
    if (button(mid + 30, by + 4, 36, 28, "", 0)) step(1);
    triangle(c, mid + 43, by + 12, 7, 0, dark), fill_rect(c, mid + 52, by + 12, 3, 13, dark);
    if (!tight && button(mid - 142, by + 5, 68, 26, "Shuffle", shuffled ? UI_ON : 0)) set_shuffle(!shuffled);
    if (!tight && button(mid + 74, by + 5, 68, 26, repeating == 2 ? "Again: 1" : "Repeat", repeating ? UI_ON : 0)) {
        repeating = (repeating + 1) % 3;
        if (queue_at >= 0) tell_next();
    }
    int room = w > 1000 ? 420 : tight ? w - 84 - names - 100 : w - 580, px = tight ? 84 + names + 50 : mid - room / 2, py = y + 56, all = (int)(now.frames / (RATE / 10)), at = (int)(now.at / (RATE / 10));
    int lit = over(px - 6, py - 2, room + 12, 24);
    if (held == 1) at = (mouse_x - px) * all / room, at = at < 0 ? 0 : at > all ? all : at;
    clock_words(at / 10, text, sizeof(text));
    ui_text(c, px - 10 - ui_text_width(text, 12, 0), py + 3, text, 12, 0, UI_INK);
    clock_words(all / 10, text, sizeof(text));
    ui_text(c, px + room + 10, py + 3, text, 12, 0, UI_FAINT);
    ui_slider(c, px, py, room, at, all ? all : 1, !all ? UI_OFF : lit || held == 1 ? UI_LIT : 0);
    if (lit && clicked && all) held = 1;
    ui_icon(c, w - 138, y + 21, 16, ICON_SPEAKER);
    lit = over(w - 122, y + 16, 114, 26);
    ui_slider(c, w - 114, y + 19, 98, volume, 100, lit || held == 2 ? UI_LIT : 0);
    if (lit && clicked) held = 2;
    if (held == 2) {
        volume = (mouse_x - (w - 114)) * 100 / 98;
        volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
        engine_volume(volume);
    }
}

static void draw(void) {
    drop_on = -1;
    if (view >= V_LIST + list_count) go(V_SONGS);
    if (dirty) gather();
    int was = view;
    if (view == V_NOW) draw_now();
    else {
        fill_rect(&win->pixels, SIDE, HEAD, win->width - SIDE, win->height - HEAD - BAR, UI_PAPER);
        if (view == V_SOUND) draw_sound();
        else if (view == V_ALBUMS || view == V_ARTISTS) draw_tiles();
        else draw_songs();
        if (view == was) draw_head();
    }
    draw_side();
    draw_bar();
    if (held == 5) { /* the songs that are dragged */
        int n = 0;
        for (int i = 0; i < shown_count; i++) n += picked[i];
        char text[60];
        snprintf(text, sizeof(text), "%d song%s", n, n == 1 ? "" : "s");
        ui_tip(&win->pixels, mouse_x, mouse_y, text);
    }
    gui_update(win, 0, 0, win->width, win->height);
}

/* ---------------------------------------------------------------- using it */

static Song **chosen(int *count) { /* the picked ones, in a list of their own */
    static Song **out;
    free(out);
    out = malloc(sizeof(Song *) * (size_t)(shown_count + 1));
    *count = 0;
    for (int i = 0; out && i < shown_count; i++)
        if (picked[i]) out[(*count)++] = shown[i];
    return out;
}

static int new_list(void) {
    if (list_count >= LISTS_MOST) return -1;
    int i = list_count++;
    memset(&lists[i], 0, sizeof(List));
    naming = i;
    oneline_set(&new_name, "");
    searching = 0;
    return i;
}

static void name_done(int keep_it) {
    char from[400], to[400], name[80];
    int i = naming, n = 0;
    naming = -1;
    for (const char *p = new_name.text; *p && n < 70; p++)
        if ((unsigned char)*p >= 32 && *p != '/' && *p != '\\') name[n++] = *p;
    while (n && name[n - 1] == ' ') n--;
    name[n] = 0;
    utf8_trim(name);
    if (keep_it && name[0] == '.') keep_it = 0;
    for (int k = 0; k < list_count && keep_it; k++)
        if (k != i && !strcmp(lists[k].name, name)) keep_it = 0, say_trouble(name, "there is a playlist of that name already");
    if (!keep_it || !name[0]) { /* a new one without a name goes again, unless there are songs in it */
        if (lists[i].name[0]) return;
        if (!lists[i].count) {
            list_count--;
            if (view >= V_LIST) go(V_SONGS);
            return;
        }
        snprintf(name, sizeof(name), "Playlist %d", i + 1);
    }
    list_path(lists[i].name, from, sizeof(from));
    list_path(name, to, sizeof(to));
    if (lists[i].name[0] && strcmp(from, to)) file_rename(from, to);
    strcpy(lists[i].name, name);
    list_save(&lists[i]);
}

static void drop_list(int i) {
    char path[400], trash[400];
    list_path(lists[i].name, path, sizeof(path));
    snprintf(trash, sizeof(trash), "%s/%s.m3u", home_path("Trash"), lists[i].name);
    if (lists[i].name[0] && file_rename(path, trash) != 0) { /* (one of that name is in the trash already) */
        snprintf(trash, sizeof(trash), "%s/%s %d.m3u", home_path("Trash"), lists[i].name, (int)(uptime_ms() / 1000));
        if (file_rename(path, trash) != 0) return say_trouble(lists[i].name, "it could not be put in the trash");
    }
    free(lists[i].song);
    memmove(&lists[i], &lists[i + 1], sizeof(List) * (size_t)(list_count - i - 1));
    list_count--;
    if (view >= V_LIST + i) go(view == V_LIST + i ? V_SONGS : view - 1);
}

static void add_to_list(int i, Song **list, int count, int at) {
    for (int k = 0; k < count; k++) list_put(&lists[i], at < 0 ? -1 : at + k, list[k]);
    if (lists[i].name[0]) list_save(&lists[i]);
    if (view == V_LIST + i) dirty = 1;
}

/* Take the picked ones out of the playlist or the queue. */
static void take_out(void) {
    if (view == V_QUEUE) {
        for (int i = shown_count - 1; i >= 0; i--)
            if (picked[i] && i != queue_at) {
                list_take(&queue, i);
                if (i < queue_at) queue_at--;
            }
        if (queue_at >= 0) tell_next();
    } else if (view >= V_LIST) {
        for (int i = shown_count - 1; i >= 0; i--)
            if (picked[i]) list_take(&lists[view - V_LIST], i);
        list_save(&lists[view - V_LIST]);
    } else return;
    dirty = 1;
}

/* What was dragged is let go. */
static void dropped(void) {
    int n, to = drop_on, at = drop_row;
    Song **list = chosen(&n);
    if (!list || !n) return;
    if (to == V_QUEUE && view != V_QUEUE) add_to_queue(list, n, 0);
    else if (to >= V_LIST && to != view) add_to_list(to - V_LIST, list, n, -1);
    else if (to < 0 && at >= 0 && (view == V_QUEUE || view >= V_LIST) && mouse_x >= SIDE) { /* moved in the list itself */
        List *l = view == V_QUEUE ? &queue : &lists[view - V_LIST];
        Song *current = playing_song();
        int before = 0, mine = view == V_QUEUE && queue_at >= 0 && picked[queue_at], rank = 0, low = 0;
        for (int i = 0; i < shown_count; i++) {
            before += picked[i] && i < at;
            if (view == V_QUEUE && i < queue_at) rank += picked[i], low += !picked[i];
        }
        for (int i = shown_count - 1; i >= 0; i--)
            if (picked[i]) list_take(l, i);
        at -= before;
        for (int k = 0; k < n; k++) list_put(l, at + k, list[k]);
        if (view == V_QUEUE && current) {
            queue_at = mine ? at + rank : low >= at ? low + n : low;
            tell_next();
        } else if (view >= V_LIST) list_save(l);
        dirty = 1;
    }
}

static void song_menu(void) {
    int n, mine = view >= V_LIST || view == V_QUEUE;
    menu_row = -1;
    int x = mouse_x, y = mouse_y;
    Song **list = chosen(&n);
    if (!n) return;
    const gui_menu_item ITEMS[] = {{"Play", "Enter", ICON_MUSIC, 0}, {"Play next", NULL, 0, 0}, {"Play after all others", NULL, 0, 0}, {NULL, NULL, 0, 0}, {"Add to a playlist...", NULL, ICON_NOTES, 0},
                                   {view == V_QUEUE ? "Take it out" : "Take it out of the playlist", "Delete", 0, !mine}, {NULL, NULL, 0, 0}, {"Go to the album", NULL, 0, !list[0]->album[0]}, {"Go to the artist", NULL, 0, !artist_of(list[0])[0]}, {"Show the file", NULL, ICON_FOLDER, 0}};
    int what = gui_menu(win, x, y, ITEMS, 10);
    list = chosen(&n); /* (the list may have been made anew) */
    if (what < 0 || !n) return;
    if (what == 0) {
        if (view == V_QUEUE) play_place(pick_at, 0, 1);
        else if (n > 1) play_all(list, n, -1);
        else play_all(shown, shown_count, pick_at);
    } else if (what == 1 || what == 2) add_to_queue(list, n, what == 1);
    else if (what == 4) {
        gui_menu_item names[LISTS_MOST + 2];
        for (int i = 0; i < list_count; i++) names[i] = (gui_menu_item){lists[i].name, NULL, ICON_NOTES, 0};
        names[list_count] = (gui_menu_item){NULL, NULL, 0, 0};
        names[list_count + 1] = (gui_menu_item){"A new playlist", NULL, 0, list_count >= LISTS_MOST};
        int first = !list_count, to = gui_menu(win, x, y, names + first, list_count + 2 - first);
        if (to < 0) return;
        to += first;
        list = chosen(&n);
        if (to == list_count + 1) to = new_list();
        if (to >= 0) add_to_list(to, list, n, -1);
    } else if (what == 5) take_out();
    else if (what == 7) view_name = list[0]->album, view_artist = artist_of(list[0]), go(V_ALBUM);
    else if (what == 8) view_name = artist_of(list[0]), go(V_ARTIST);
    else if (what == 9) {
        char command[420];
        snprintf(command, sizeof(command), "files \"%s", list[0]->path);
        char *slash = strrchr(command, '/');
        if (slash) strcpy(slash, "\"");
        gui_launch(command);
    }
}

static void list_menu(void) {
    int i = menu_for;
    menu_for = -1;
    if (i == -2) {
        new_list();
        return;
    }
    static const gui_menu_item ITEMS[] = {{"Play", NULL, ICON_MUSIC, 0}, {"Play after all others", NULL, 0, 0}, {NULL, NULL, 0, 0}, {"Another name", NULL, 0, 0}, {"Put it in the trash", NULL, ICON_TRASH, 0}};
    int what = gui_menu(win, mouse_x, mouse_y, ITEMS, 5);
    if (what < 0 || i >= list_count) return;
    if (what == 0) play_all(lists[i].song, lists[i].count, -1);
    if (what == 1) add_to_queue(lists[i].song, lists[i].count, 0);
    if (what == 3) naming = i, oneline_set(&new_name, lists[i].name);
    if (what == 4) drop_list(i);
}

/* A file or folder from outside: into the queue. */
static int gather_file(List *to, const char *path, int depth) {
    size_t n = strlen(path);
    if (file_stat(path, NULL, NULL) == 1) {
        char name[256], inside[400];
        char **names = NULL;
        int count = 0, most = 0;
        for (int busy = 200; library_busy && busy; busy--) sleep_ms(20); /* (it uses the working directory) */
        if (depth > 8 || chdir(path) != 0) return 0;
        for (int i = 0; file_list(i, name, sizeof(name)) != -1; i++) {
            if (count == most) {
                char **more = realloc(names, sizeof(char *) * (size_t)(most = most ? 2 * most : 32));
                if (!more) break;
                names = more;
            }
            if (!(names[count] = malloc(strlen(name) + 1))) break;
            strcpy(names[count++], name);
        }
        for (int i = 0; i < count; i++) {
            snprintf(inside, sizeof(inside), "%s/%s", strcmp(path, "/") ? path : "", names[i]);
            if (names[i][0] != '.') gather_file(to, inside, depth + 1);
            free(names[i]);
        }
        free(names);
    } else if (n > 4 && !strncasecmp(path + n - 4, ".m3u", 4)) list_read(to, path);
    else if (audio_is_name(path)) list_put(to, -1, song_for(path));
    return to->count;
}

static void open_paths(const char *lines, int add) { /* full paths, one to a line */
    List found = {.song = NULL};
    char path[400];
    while (*lines) {
        size_t n = 0;
        while (lines[n] && lines[n] != '\n') n++;
        if (n && n < sizeof(path)) {
            memcpy(path, lines, n);
            path[n] = 0;
            gather_file(&found, path, 0);
        }
        lines += n + (lines[n] == '\n');
    }
    if (!found.count) say_trouble("That", "there is no music in it that can be played");
    else if (add) add_to_queue(found.song, found.count, 0);
    else play_all(found.song, found.count, shuffled ? -1 : 0);
    free(found.song);
}

/* ---- what is remembered from one time to the next ---- */

static void remember(void) {
    char number_text[16], mode[16];
    snprintf(number_text, sizeof(number_text), "%d", volume);
    snprintf(mode, sizeof(mode), "%d%d", shuffled, repeating);
    const char *names[] = {"music_volume", "music_mode"}, *values[] = {number_text, mode};
    gui_settings_set(names, values, 2);
    sound_changed();
    size_t room = 100, n;
    for (int i = 0; i < queue.count; i++) room += strlen(queue.song[i]->path) + 1;
    char *text = malloc(room);
    if (!text) return;
    n = (size_t)snprintf(text, room, "%d %d\n", queue_at, (int)(now.at / RATE));
    for (int i = 0; i < queue.count; i++) n += (size_t)snprintf(text + n, room - n, "%s\n", queue.song[i]->path);
    file_write(home_path("music-queue.cfg"), text, n);
    free(text);
}

static void recall(int with_queue) {
    char text[16];
    if (gui_setting("music_volume", text, sizeof(text)) == 0) volume = atoi(text);
    if (volume < 0 || volume > 100) volume = 70;
    if (gui_setting("music_mode", text, sizeof(text)) == 0 && text[0]) shuffled = text[0] == '1', repeating = text[1] == '1' ? 1 : text[1] == '2' ? 2 : 0;
    engine_volume(volume);
    sound_load();
    size_t len;
    char *all = with_queue ? read_all(home_path("music-queue.cfg"), &len) : NULL, *line = all ? strchr(all, '\n') : NULL;
    if (!line) return free(all);
    int at = atoi(all), second = strchr(all, ' ') ? atoi(strchr(all, ' ') + 1) : 0;
    for (line++; *line;) {
        char *end = strchr(line, '\n');
        if (!end) break;
        *end = 0;
        if (file_stat(line, NULL, NULL) == 0) list_put(&queue, -1, song_for(line));
        else if (queue.count <= at) at--;
        line = end + 1;
    }
    free(all);
    copy_list(&plain, &queue);
    if (at >= 0 && at < queue.count) play_place(at, (i64)second * RATE, 0);
}

/* ---- as text ---- */

static int print_all(void) {
    char time_text[24];
    library_open();
    library_scan();
    thread_join(scanner);
    int n = 0;
    i64 seconds = 0;
    sort_by = 3;
    gather();
    for (int i = 0; i < shown_count; i++) {
        const Song *s = shown[i];
        clock_words(s->seconds, time_text, sizeof(time_text));
        printf("%s / %s / %d / %s  %s\n", s->artist[0] ? s->artist : "?", s->album[0] ? s->album : "?", s->track, s->title, time_text);
        n++;
        seconds += s->seconds;
    }
    how_much(n, seconds, trouble, sizeof(trouble));
    printf("%s\n", trouble);
    return 0;
}

static void full_path(const char *path, char *out, size_t max) {
    char here[256];
    if (path[0] == '/') snprintf(out, max, "%s", path);
    else {
        getcwd(here, sizeof(here));
        snprintf(out, max, "%s/%s", strcmp(here, "/") ? here : "", path);
    }
}

static void pick_only(int i) {
    if (!shown_count) return;
    i = i < 0 ? 0 : i >= shown_count ? shown_count - 1 : i;
    memset(picked, 0, (size_t)shown_count);
    picked[i] = 1;
    pick_at = i;
    if (i < scroll) scroll = i;
    if (i >= scroll + rows_shown()) scroll = i - rows_shown() + 1;
}

static int key(int k, int mods) { /* 0: close */
    int songs_view = view != V_NOW && view != V_SOUND && view != V_ALBUMS && view != V_ARTISTS;
    if (naming >= 0) {
        if (k == '\r' || k == '\n') name_done(1);
        else if (k == KEY_ESCAPE) name_done(0);
        else oneline_key(&new_name, k, mods);
        return 1;
    }
    if (k == CTRL('F')) {
        if (view > V_ARTISTS) go(V_SONGS);
        searching = 1;
        return 1;
    }
    if (searching && k != KEY_UP && k != KEY_DOWN && k != '\r' && k != '\n' && k != KEY_ESCAPE) {
        if (oneline_key(&search, k, mods)) scroll = 0, dirty = 1;
        return 1;
    }
    if (k == KEY_ESCAPE) {
        if (search.text[0]) oneline_set(&search, ""), dirty = 1;
        else if (!searching && (view == V_ALBUM || view == V_ARTIST)) go(view_before < V_NOW ? view_before : V_ALBUMS);
        searching = 0;
    } else if (k == ' ') toggle();
    else if ((k == '\r' || k == '\n') && songs_view && shown_count) {
        int at = pick_at < 0 ? 0 : pick_at;
        searching = 0;
        if (view == V_QUEUE) play_place(at, 0, 1);
        else play_all(shown, shown_count, at);
    } else if (k == KEY_UP && songs_view) pick_only(pick_at - 1);
    else if (k == KEY_DOWN && songs_view) searching = 0, pick_only(pick_at + 1);
    else if (k == KEY_LEFT) seek_to(now.at - 5 * RATE);
    else if (k == KEY_RIGHT) seek_to(now.at + 5 * RATE);
    else if (k == KEY_DELETE) take_out();
    else if (k == KEY_HOME) scroll = 0;
    else if (k == KEY_END) scroll = 1 << 28;
    else if (k == CTRL('A') && songs_view) memset(picked, 1, (size_t)shown_count);
    else if (k == 'n') step(1);
    else if (k == 'p') step(-1);
    else if (k == 's') set_shuffle(!shuffled);
    else if (k == '+' || k == '=' || k == '-') {
        volume += k == '-' ? -5 : 5;
        volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
        engine_volume(volume);
    } else if (k == CTRL('Q')) return 0;
    return 1;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    char given[400] = "", door_name[60];
    if (argc > 1 && !strcmp(argv[1], "--list")) return print_all();
    if (argc > 1) full_path(argv[1], given, sizeof(given));
    /* Another one that is open already plays it. */
    snprintf(door_name, sizeof(door_name), "music-%d", user_id());
    int other = local_connect(door_name);
    if (other >= 0) {
        fd_write(other, given[0] ? given : "\n", given[0] ? strlen(given) : 1);
        close(other);
        if (given[0]) return 0;
        return 0;
    }
    if (gui_connect() < 0) {
        printf("music: the desktop is not running (play plays sound files without it)\n");
        return 1;
    }
    win = gui_window_new_resizable(980, 620, "Music");
    if (!win) return 1;
    int door = local_listen(door_name);
    gui_want_hover(win);
    gui_want_files(win, "Play here");
    library_open();
    lists_load();
    if (engine_start() != 0) return 1;
    recall(!given[0]);
    if (given[0]) open_paths(given, 0);
    thread_create(cover_maker, NULL);
    library_scan();
    int watch = file_watch(music_folder, 1), seen = library_changes, again = 0, seen_done = 0;
    int fds[2] = {door, watch};
    gui_also(fds, 2);
    u64 moved = 0, saved = uptime_ms();
    draw();
    for (;;) {
        gui_message m;
        int moving = now.playing && !now.ended && queue_at >= 0;
        int got = gui_next(&m, view == V_NOW && moving ? 33 : moving ? 120 : library_busy || cover_news ? 100 : 700);
        if (got < 0) break;
        int changed = follow();
        clicked = twice = right_click = 0;
        if (library_changes != seen || library_done != seen_done) seen = library_changes, seen_done = library_done, dirty = changed = 1;
        if (cover_news) cover_news = 0, changed = 1;
        if (again && !library_busy && uptime_ms() > moved + 1500) again = 0, library_scan(), changed = 1;
        if (uptime_ms() > saved + 60000) saved = uptime_ms(), remember();
        if (got == 2) {
            pollfd p[2] = {{door, POLLIN, 0}, {watch, POLLIN, 0}};
            char text[1024];
            if (poll(p, 2, 0) > 0) {
                if (p[1].revents) {
                    if (read(watch, text, sizeof(text)) > 0) again = 1, moved = uptime_ms(); /* (when it has been quiet for a while) */
                }
                if (p[0].revents) {
                    int from = local_accept(door);
                    i64 n = from >= 0 && local_peer(from) == user_id() ? read(from, text, sizeof(text) - 1) : 0;
                    if (from >= 0) close(from);
                    if (n > 0) gui_raise(win);
                    if (n > 1) text[n] = 0, open_paths(text, 0);
                }
            }
            draw();
            continue;
        }
        if (got == 0) {
            if (changed || moving || library_busy || trouble_until) draw();
            if (uptime_ms() > trouble_until) trouble_until = 0;
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        if (m.type == MSG_KEY && !key(m.a, m.d)) break;
        if (m.type == MSG_DROP) {
            char *paths = gui_dropped_files();
            if (paths) open_paths(paths, queue.count > 0);
            free(paths);
        }
        if (m.type == MSG_WHEEL) {
            if (m.b >= win->height - BAR) volume -= m.c * 5, volume = volume < 0 ? 0 : volume > 100 ? 100 : volume, engine_volume(volume);
            else scroll += m.c * (view == V_ALBUMS || view == V_ARTISTS ? 64 : 3);
        }
        if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons, let_go = buttons & ~m.c;
            buttons = m.c;
            mouse_x = m.a, mouse_y = m.b;
            mods_now = m.d;
            clicked = (pressed & MOUSE_LEFT) != 0;
            right_click = (pressed & MOUSE_RIGHT) != 0;
            if (clicked) {
                int row = view == V_NOW ? -1 : mouse_y / 8 * 4096 + mouse_x / 32;
                twice = uptime_ms() - last_click < 450 && row == last_click_row;
                last_click = twice ? 0 : uptime_ms();
                last_click_row = row;
                if (naming >= 0) name_done(1);
                int top = view == V_ALBUMS || view == V_ARTISTS ? HEAD + 6 : rows_top();
                if (mouse_x >= win->width - 16 && mouse_y >= top && mouse_y < win->height - BAR && view != V_NOW && view != V_SOUND) held = 3, clicked = 0;
            }
            if (held == 3) {
                int tiles = view == V_ALBUMS || view == V_ARTISTS, top = tiles ? HEAD + 6 : rows_top(), h = win->height - BAR - top;
                int across = (win->width - SIDE - 34) / TILE, all = tiles ? (group_count + (across > 0 ? across : 1) - 1) / (across > 0 ? across : 1) * (TILE + 34) : shown_count, seen_now = tiles ? h : rows_shown();
                scroll = (int)((i64)(mouse_y - top) * all / (h > 0 ? h : 1)) - seen_now / 2;
            }
            if (held == 4 && (mouse_x - (held_from >> 16) > 6 || (held_from >> 16) - mouse_x > 6 || mouse_y - (short)held_from > 6 || (short)held_from - mouse_y > 6)) held = 5;
            if (let_go & MOUSE_LEFT) {
                int was = held;
                if (was == 1 && now.frames) {
                    int room = win->width > 1000 ? 420 : win->width - 580, px = win->width / 2 + 20 - room / 2, at = mouse_x - px;
                    at = at < 0 ? 0 : at > room ? room : at;
                    seek_to(now.frames / room * at);
                }
                if (was == 4 && pick_at >= 0 && pick_at < shown_count) pick_only(pick_at); /* (a click on one of several chosen ones) */
                if (was == 5) {
                    draw(); /* (finds what is under the pointer) */
                    dropped();
                }
                if (was >= 10) sound_changed();
                held = 0;
            }
        }
        draw();
        clicked = twice = right_click = 0;
        if (menu_row >= 0) song_menu(), draw();
        if (menu_for != -1) list_menu(), draw();
    }
    remember();
    library_stop = 1;
    engine_stop();
    gui_window_close(win);
    return 0;
}
