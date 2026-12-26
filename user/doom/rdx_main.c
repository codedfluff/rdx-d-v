/* rdx_main.c - Doom as a program of RDX: finding the games there are, the
   window, keys, mouse, clock and sound. Written for RDX.

   doom                 play (asks which, if there are several games)
   doom FILE.wad        that game, or that set of levels
   doom ... -option     Doom's own options (-warp 1 3, -skill 4, -timedemo demo1...)
   and -nogui           problems only go to the console */
#include "gui.h"
#include "inflate.h"
#include "rdx_port.h"
#include "ui.h"

int atexit(void (*function)(void)); /* (libc.c; its headers and rdx.h do not mix) */

extern unsigned *DG_ScreenBuffer; /* 320 x 200 pixels */
void doomgeneric_Create(int argc, char **argv);
void doomgeneric_Tick(void);

#define HOME home_path("Games/Doom") /* settings and saved games */

char port_save_dir[128];
static gui_window *window;
static int focused = 1, picture_waits, quiet, playing;
static u64 started, slept, pictures;

u64 port_us(void) { return time_us(); }

/* ---------------------------------------------------------------- files */

static int ends_in(const char *s, const char *end) {
    size_t n = strlen(s), k = strlen(end);
    return n >= k && !strncasecmp(s + n - k, end, k);
}

unsigned char *port_read_file(const char *path, int *size) {
    size_t n = 0, out_n = 0;
    unsigned char *data = (unsigned char *)read_all(path, &n), *out = NULL;
    if (!data) return NULL;
    if (ends_in(path, ".gz")) {
        int bad = gzip_decompress(data, n, &out, &out_n, 512u << 20);
        free(data);
        if (bad) return NULL;
        data = out;
        n = out_n;
    }
    *size = (int)n;
    return data;
}

/* ---------------------------------------------------------------- the games there are */

typedef struct {
    char path[160], name[64], about[96];
    int two; /* levels are called MAP01..., not E1M1... */
} Game;

#define GAMES 12
static Game games[GAMES];
static int game_count;

static const struct { const char *file, *name, *about; int two; } KNOWN[] = {
    {"freedoom1.wad", "Freedoom: Phase 1", "Four episodes of nine levels. Free, made by volunteers.", 0},
    {"freedoom2.wad", "Freedoom: Phase 2", "32 levels in one long episode. Free, made by volunteers.", 1},
    {"freedm.wad", "FreeDM", "Levels for playing against each other", 1},
    {"doom.wad", "Doom", "Your own copy", 0},
    {"doomu.wad", "The Ultimate Doom", "Your own copy", 0},
    {"doom1.wad", "Doom (shareware)", "The first episode", 0},
    {"doom2.wad", "Doom II: Hell on Earth", "Your own copy", 1},
    {"tnt.wad", "Final Doom: TNT Evilution", "Your own copy", 1},
    {"plutonia.wad", "Final Doom: The Plutonia Experiment", "Your own copy", 1},
};

static const char *last_part(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* 'I': a whole game, 'P': levels for one, 0: neither. `two`: how its levels
   are called. (A packed file is only known by its name.) */
static int wad_kind(const char *path, int *two) {
    unsigned char head[12], entry[16];
    int fd = open(path, OPEN_READ), kind = 0;
    if (fd < 0) return 0;
    if (read(fd, head, 12) == 12 && !memcmp(head + 1, "WAD", 3) && (head[0] == 'I' || head[0] == 'P')) {
        kind = head[0];
        int n = *(int *)(head + 4), at = *(int *)(head + 8);
        if (two && n > 0 && n < 100000 && file_seek(fd, at, SEEK_SET) == at) {
            unsigned char *all = malloc((size_t)n * 16);
            size_t have = 0;
            i64 got;
            while (all && have < (size_t)n * 16 && (got = read(fd, all + have, (size_t)n * 16 - have)) > 0) have += (size_t)got;
            for (size_t i = 0; i + 16 <= have; i += 16) {
                memcpy(entry, all + i, 16);
                if (!memcmp(entry + 8, "MAP", 3) && entry[11] >= '0' && entry[11] <= '9') *two = 1;
                if (entry[8] == 'E' && entry[10] == 'M' && entry[12] == 0) *two = 0;
            }
            free(all);
        }
    }
    close(fd);
    return kind;
}

static void look_in(const char *dir) {
    char was[256], name[128];
    if (getcwd(was, sizeof(was)) < 0 || chdir(dir) < 0) return;
    for (int i = 0; game_count < GAMES; i++) {
        i64 size = file_list(i, name, sizeof(name));
        if (size == -1) break;
        if (size < 1000 || (!ends_in(name, ".wad") && !ends_in(name, ".wad.gz")) || strlen(name) > 90) continue;
        char bare[128];
        strcpy(bare, name);
        if (ends_in(bare, ".gz")) bare[strlen(bare) - 3] = 0;
        int known = -1, two = 0;
        for (int k = 0; k < (int)(sizeof(KNOWN) / sizeof(KNOWN[0])); k++)
            if (strlen(KNOWN[k].file) == strlen(bare) && ends_in(bare, KNOWN[k].file)) known = k;
        if (ends_in(name, ".gz") ? known < 0 : wad_kind(name, &two) != 'I') continue;
        int there = 0;
        for (int k = 0; k < game_count; k++) {
            const char *other = last_part(games[k].path);
            there |= !strncasecmp(other, bare, strlen(bare));
        }
        if (there) continue;
        Game *g = &games[game_count++];
        snprintf(g->path, sizeof(g->path), "%s/%s", strcmp(dir, "/") ? dir : "", name);
        snprintf(g->name, sizeof(g->name), "%s", known >= 0 ? KNOWN[known].name : bare);
        snprintf(g->about, sizeof(g->about), "%s", known >= 0 ? KNOWN[known].about : g->path);
        g->two = known >= 0 ? KNOWN[known].two : two;
    }
    chdir(was);
}

static void find_games(void) {
    const char *PLACES[] = {"/Games", home_path("Games"), "/Games/Doom", HOME, home_path("Documents"), home_path("Downloads"), "/", "/bin"};
    for (int i = 0; i < (int)(sizeof(PLACES) / sizeof(PLACES[0])); i++) look_in(PLACES[i]);
}

/* ---------------------------------------------------------------- a page of text and choices */

static void draw_page(const char *title, const char *text, int count, int at) {
    canvas *c = &window->pixels;
    int w = window->width, h = window->height, left = w > 640 ? (w - 600) / 2 : 20, room = w - 2 * left;
    ui_box(c, 0, 0, w, h, 0, 0x3A1512, 0x120606);
    ui_icon(c, left, 24, 48, ICON_DOOM);
    ui_text(c, left + 64, 32, title, 24, 1, 0xF3E3CF);
    int y = 92 + ui_paragraph(c, left, 92, room, text, UI_SIZE, 0xD9C4B0) + 14;
    for (int i = 0; i < count; i++, y += 54) {
        ui_box(c, left, y, room, 46, 5, i == at ? 0xB5402A : 0x4E2520, i == at ? 0x7E2415 : 0x35160F);
        ui_frame(c, left, y, room, 46, 5, i == at ? 0xF0A070 : 0x6E3A30);
        ui_text_fit(c, left + 14, y + 6, room - 28, games[i].name, 15, 1, 0xFFF4E4);
        ui_text_fit(c, left + 14, y + 25, room - 28, games[i].about, 12, 0, 0xE0C8B4);
    }
    if (count) ui_text(c, left, y + 6, "Enter or a click plays, the arrow keys choose, Esc leaves", 12, 0, 0xA08878);
    else ui_text(c, left, y + 6, "Press Enter or Esc to close", 12, 0, 0xA08878);
    gui_update(window, 0, 0, w, h);
}

/* Which one was chosen, or -1. With no choices it only waits. */
static int ask_page(const char *title, const char *text, int count, int at) {
    canvas scratch = canvas_new(16, 16);
    gui_full(window, 0);
    gui_grab(window, 0);
    gui_want_hover(window);
    int press = 0;
    draw_page(title, text, count, at);
    for (;;) {
        gui_message m;
        if (gui_next(&m, -1) < 0 || m.type == MSG_CLOSE) return -1;
        int was = at;
        if (m.type == MSG_RESIZED && gui_resized(window, &m) == 0) was = -2;
        if (m.type == MSG_KEY) {
            if (m.a == '\n' || m.a == ' ') return count ? at : -1;
            if (m.a == KEY_ESCAPE) return -1;
            if (m.a == KEY_UP && at > 0) at--;
            if (m.a == KEY_DOWN && at < count - 1) at++;
        }
        if (m.type == MSG_MOUSE && count) {
            int w = window->width, left = w > 640 ? (w - 600) / 2 : 20;
            int y = 92 + ui_paragraph(&scratch, left, 92, w - 2 * left, text, UI_SIZE, 0) + 14;
            int over = m.b >= y && m.a >= left && m.a < w - left ? (m.b - y) / 54 : -1;
            if (over >= 0 && over < count) {
                at = over;
                if (press && !(m.c & MOUSE_LEFT)) return at;
                press = m.c & MOUSE_LEFT;
            } else {
                press = 0;
            }
        }
        if (was != at) draw_page(title, text, count, at);
    }
}

void port_problem(const char *text) {
    if (!strncmp(text, "timed ", 6)) { /* (how -timedemo ends) */
        game_result();
        return;
    }
    flush();
    if (!quiet && window) ask_page("Doom had to stop", text, 0, 0);
}

/* ---------------------------------------------------------------- sound */

static int stream = -1;
static volatile int ending;
static mutex_t audio;

void port_lock(void) { mutex_lock(&audio); }
void port_unlock(void) { mutex_unlock(&audio); }
int port_has_sound(void) { return stream >= 0; }

static void sound_thread(void *unused) {
    static short piece[2 * 256];
    (void)unused;
    while (!ending) {
        if (sound_queued(stream) > 1100) { /* (25 ms) */
            sleep_ms(3);
            continue;
        }
        port_lock();
        audio_mix(piece, 256);
        port_unlock();
        if (sound_write(stream, piece, 256) < 0) sleep_ms(20);
    }
}

/* ---------------------------------------------------------------- the picture */

/* 320 x 200 in the window, in the shape a screen had then (4 to 3, so that
   the pixels are a little high). Every pixel of the window takes what lies
   under it: sharp, and all pixels look the same size. */
static void draw_picture(void) {
    canvas *c = &window->pixels;
    static int width, height;
    static unsigned short *from;   /* for each column: the pixel, */
    static unsigned char *share;   /* and how much of the next one, in 255ths */
    int w = c->width, h = w * 3 / 4;
    if (h > c->height) h = c->height, w = h * 4 / 3;
    if (w < 4 || h < 3) return;
    int left = (c->width - w) / 2, top = (c->height - h) / 2;
    if (w != width || h != height) {
        free(from);
        free(share);
        from = malloc((size_t)w * 2);
        share = malloc((size_t)w);
        if (!from || !share) return;
        for (int x = 0; x < w; x++) {
            i64 a = (i64)x * 320 * 256 / w, b = (i64)(x + 1) * 320 * 256 / w; /* from a to b, in 256ths */
            int k = (int)(a >> 8), over = (int)(b - (i64)(k + 1) * 256);
            from[x] = (unsigned short)k;
            share[x] = (unsigned char)(over > 0 && k < 319 && b > a ? (over >= b - a ? 255 : over * 255 / (b - a)) : 0);
        }
        width = w;
        height = h;
        fill_rect(c, 0, 0, c->width, c->height, 0);
    }
    if (left) {
        fill_rect(c, 0, 0, left, c->height, 0);
        fill_rect(c, left + w, 0, c->width - left - w, c->height, 0);
    }
    if (top) {
        fill_rect(c, 0, 0, c->width, top, 0);
        fill_rect(c, 0, top + h, c->width, c->height - top - h, 0);
    }
    static unsigned lines[2][4096]; /* the two lines of Doom's in use, as wide as the window */
    static int has[2];
    has[0] = has[1] = -1;
    if (w > 4096) w = 4096;
    for (int y = 0; y < h; y++) {
        i64 a = (i64)y * 200 * 256 / h, b = (i64)(y + 1) * 200 * 256 / h;
        int k = (int)(a >> 8), over = (int)(b - (i64)(k + 1) * 256);
        unsigned part = (unsigned)(over > 0 && k < 199 && b > a ? (over >= b - a ? 256 : over * 256 / (b - a)) : 0);
        for (int i = 0; i < (part ? 2 : 1); i++) {
            int row = k + i;
            unsigned *line = lines[row & 1];
            if (has[row & 1] == row) continue;
            has[row & 1] = row;
            const unsigned *in = DG_ScreenBuffer + 320 * row;
            for (int x = 0; x < w; x++) {
                unsigned p = in[from[x]], s = share[x];
                if (s) {
                    unsigned q = in[from[x] + 1];
                    unsigned rb = ((p & 0xFF00FF) * (255 - s) + (q & 0xFF00FF) * s + 0x800080) >> 8 & 0xFF00FF;
                    unsigned g = ((p & 0xFF00) * (255 - s) + (q & 0xFF00) * s + 0x8000) >> 8 & 0xFF00;
                    p = rb | g;
                }
                line[x] = p;
            }
        }
        unsigned *out = c->pixels + (size_t)(top + y) * (size_t)c->stride + left;
        const unsigned *one = lines[k & 1], *two = lines[(k + 1) & 1];
        if (!part) {
            memcpy(out, one, (size_t)w * 4);
            continue;
        }
        for (int x = 0; x < w; x++) {
            unsigned p = one[x], q = two[x];
            out[x] = ((p & 0xFF00FF) * (256 - part) + (q & 0xFF00FF) * part) >> 8 & 0xFF00FF;
            out[x] |= ((p & 0xFF00) * (256 - part) + (q & 0xFF00) * part) >> 8 & 0xFF00;
        }
    }
}

static void show_picture(void) {
    if (!gui_frame_ready(window)) return; /* the last one is still being shown: as soon as it is */
    picture_waits = 0;
    draw_picture();
    gui_frame(window);
    pictures++;
}

void DG_DrawFrame(void) {
    picture_waits = 1;
    gui_waiting(); /* (takes in what has come) */
    show_picture();
}

/* ---------------------------------------------------------------- keys and mouse */

static unsigned char held[256]; /* by the key's name: what was sent for it */

/* The arrow keys and Ctrl as they were in 1993, and W A S D, E and the
   mouse as in games since. */
static int doom_key(int key) {
    switch (key) {
    case 'w': return DK_UP;
    case 's': return DK_DOWN;
    case 'a': return ',';
    case 'd': return '.';
    case 'e': return ' ';
    case '\n': return DK_ENTER;
    case '\b': return DK_BACKSPACE;
    case '\t': return DK_TAB;
    case KEY_ESCAPE: return DK_ESC;
    case KEY_UP: return DK_UP;
    case KEY_DOWN: return DK_DOWN;
    case KEY_LEFT: return DK_LEFT;
    case KEY_RIGHT: return DK_RIGHT;
    case KEY_HOME: return DK_HOME;
    case KEY_END: return DK_END;
    case KEY_PAGE_UP: return DK_PGUP;
    case KEY_PAGE_DOWN: return DK_PGDN;
    case KEY_DELETE: return DK_DEL;
    case RAW_SHIFT: case RAW_SHIFT + 1: return DK_SHIFT;
    case RAW_CTRL: case RAW_CTRL + 1: return DK_CTRL;
    case RAW_ALT: case RAW_ALT + 1: return DK_ALT;
    case RAW_PAD + 8: return DK_UP;
    case RAW_PAD + 2: return DK_DOWN;
    case RAW_PAD + 4: return DK_LEFT;
    case RAW_PAD + 6: return DK_RIGHT;
    case RAW_PAD + 10: return DK_ENTER;
    case RAW_PAD + 11: return '=';
    case RAW_PAD + 12: return '-';
    }
    if (key == KEY_F1 + 11) return DK_F11; /* (F11 is the whole screen here) */
    if (key >= KEY_F1 && key < KEY_F1 + 10) return DK_F1 + key - KEY_F1;
    return key >= 32 && key < 127 ? key : 0;
}

static void let_all_go(void) {
    for (int i = 0; i < 256; i++) {
        if (held[i]) game_key(0, held[i], 0);
        held[i] = 0;
    }
    game_mouse(0, 0);
}

static void take(const gui_message *m) {
    switch (m->type) {
    case MSG_CLOSE:
        game_quit();
        break;
    case MSG_RESIZED:
        if (gui_resized(window, m) == 0) picture_waits = 1;
        break;
    case MSG_FOCUS:
        focused = m->a;
        if (!focused) let_all_go();
        game_away(!focused);
        break;
    case MSG_RAWKEY: {
        int key = m->a, slot = key & 255; /* (an arrow and a letter never have the same) */
        if (m->b && (key == KEY_F1 + 10 || (key == '\n' && (held[RAW_ALT] || held[RAW_ALT + 1])))) {
            gui_full(window, !window->full);
            break;
        }
        int as = doom_key(key);
        if (!as || !m->b == !held[slot]) break;
        held[slot] = (unsigned char)(m->b ? as : 0);
        int other = 0; /* two keys for the same: up only when both are */
        for (int i = 0; i < 256 && !m->b; i++) other |= held[i] == as;
        if (!other) game_key(m->b, as, m->b ? (m->c == '\n' ? DK_ENTER : m->c == '\b' ? DK_BACKSPACE : m->c < 127 ? m->c : 0) : 0);
        break;
    }
    case MSG_MOVED:
        game_mouse(m->c & 7, m->a);
        break;
    case MSG_WHEEL:
        if (m->c) game_key_wheel(-m->c);
        break;
    }
}

void port_events(void) {
    gui_message m;
    int got;
    while ((got = gui_next(&m, 0)) > 0) take(&m);
    if (got < 0) game_quit();
    gui_grab(window, focused && game_wants_mouse());
}

/* ---------------------------------------------------------------- time */

#define STEP_US(n) ((n) * 1000000 / 35)

void DG_SleepMs(unsigned ms) {
    u64 now = time_us(), until = now + (u64)ms * 1000, begin = now;
    /* "A little" means until the game's next step: straight to it. */
    if (ms <= 1) until = started + STEP_US((now - started) * 35 / 1000000 + 1);
    while ((now = time_us()) < until) {
        gui_message m;
        if (until - now < 1500) {
            sleep_until_us(until);
            break;
        }
        int got = gui_next(&m, (int)((until - now) / 1000));
        if (got > 0) take(&m);
        if (got < 0) game_quit();
        if (picture_waits) show_picture();
    }
    slept += time_us() - begin;
}

unsigned DG_GetTicksMs(void) { return (unsigned)((time_us() - started) / 1000); }
int I_GetTime(void) { return (int)((time_us() - started) * 35 / 1000000); }

void DG_SetWindowTitle(const char *title) { gui_set_title(window, title && title[0] ? title : "Doom"); }
void DG_Init(void) {}

static void at_end(void) {
    ending = 1;
    u64 us = time_us() - started;
    if (playing) printf("doom: %llu pictures in %llu ms, %llu%% of the time at work\n", pictures, us / 1000, (us - slept) * 100 / (us ? us : 1));
    if (stream >= 0) sound_close(stream);
}

/* ---------------------------------------------------------------- start */

static const char NO_GAME[] =
    "Doom needs the levels, pictures and sounds of a game: a file that ends in .wad. None was found.\n\n"
    "If you have Doom, copy its DOOM.WAD or DOOM2.WAD into the folder /Games, then start this again.\n\n"
    "Freedoom is a free game made for Doom: freedoom1.wad and freedoom2.wad from freedoom.github.io do the same.";

int main(int argc, char **argv) {
    GUI_PROGRAM();
    static char *args[32];
    static char levels[200];
    int n = 0, own_game = 0;
    const char *game = NULL;
    args[n++] = "doom";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-nogui")) quiet = 1;
        if (!strcmp(argv[i], "-iwad")) own_game = 1;
        if (i == 1 && argv[i][0] != '-') {
            snprintf(levels, sizeof(levels), "%s", argv[i]);
            continue;
        }
        if (n < 26) args[n++] = argv[i];
    }
    if (gui_connect() < 0) {
        printf("doom: needs the desktop\n");
        return 1;
    }
    window = gui_window_new_resizable(800, 600, "Doom");
    if (!window) return 1;
    find_games();
    if (levels[0]) {
        int two = 0, kind = ends_in(levels, ".gz") ? 'I' : wad_kind(levels, &two);
        if (!kind) {
            char text[300];
            snprintf(text, sizeof(text), "%s is not a file with a game or levels for Doom.", levels);
            printf("doom: %s\n", text);
            if (!quiet) ask_page("Doom", text, 0, 0);
            return 1;
        }
        if (kind == 'I') {
            game = levels;
        } else {
            for (int i = 0; i < game_count && !game; i++)
                if (games[i].two == two) game = games[i].path;
            args[n++] = "-file";
            args[n++] = levels;
        }
        gui_session(levels);
    }
    if (!game && !own_game) {
        if (!game_count) {
            printf("doom: no game found\n");
            if (!quiet) ask_page("Doom", NO_GAME, 0, 0);
            return 1;
        }
        int at = 0;
        if (game_count > 1 && !quiet) {
            char last[200] = "";
            i64 got = file_read(home_path("Games/Doom/last"), last, sizeof(last) - 1);
            last[got > 0 ? got : 0] = 0;
            for (int i = 0; i < game_count; i++)
                if (!strcmp(games[i].path, last)) at = i;
            at = ask_page("Doom", "Which game?", game_count, at);
            if (at < 0) return 0;
        }
        game = games[at].path;
    }
    mkdir(home_path("Games"));
    mkdir(HOME);
    if (game) {
        if (!levels[0] && !quiet) file_write(home_path("Games/Doom/last"), game, strlen(game));
        args[n++] = "-iwad";
        args[n++] = (char *)game;
    }
    /* Each game, and each set of levels, has its own saved games. */
    char name[64];
    snprintf(name, sizeof(name), "%s", last_part(levels[0] ? levels : game ? game : "other"));
    char *dot = strchr(name, '.');
    if (dot) *dot = 0;
    snprintf(port_save_dir, sizeof(port_save_dir), "%s/%s", HOME, name);
    mkdir(port_save_dir);
    strcat(port_save_dir, "/");

    canvas *c = &window->pixels;
    fill_rect(c, 0, 0, c->width, c->height, 0);
    ui_text(c, 20, 20, "Loading...", 15, 0, 0xC0A080);
    gui_update(window, 0, 0, c->width, c->height);

    gui_want_keys(window);
    stream = sound_open(PORT_RATE);
    atexit(at_end);
    game_prepare();
    started = time_us();
    if (stream >= 0) thread_create(sound_thread, NULL);
    doomgeneric_Create(n, args);
    printf("doom: ready after %llu ms\n", (time_us() - started) / 1000);
    playing = 1;
    slept = pictures = 0;
    for (;;) doomgeneric_Tick();
}
