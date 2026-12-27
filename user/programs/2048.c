/* 2048 - push the numbers together.

   The arrows push all tiles to one side; two of the same become one of
   twice as much, and a new 2 or 4 appears. Make a 2048 (and go on, if you
   like). Ctrl+Z takes back, N begins anew. The game is there again the
   next time. */
#include "gui.h"
#include "ui.h"

#define TILE 96
#define GAP 12
#define TOP 60
#define SIZE (4 * TILE + 5 * GAP)
#define W (SIZE + 24)
#define H (TOP + SIZE + 12)

typedef struct { unsigned char at[16]; int score; } Board; /* at: 0, or the power of two */
static gui_window *win;
static Board b, undo[100], before;
static int undo_count, best, won, hot = -1, anim = 8, new_at = -1; /* anim: 0..7 the tiles move, 8: they stand */
static signed char came[16][2];                            /* where a tile came from: one or two */

static void add_one(void) {
    int free_[16], n = 0;
    unsigned r;
    for (int i = 0; i < 16; i++) if (!b.at[i]) free_[n++] = i;
    if (!n) return;
    getrandom(&r, sizeof(r));
    new_at = free_[r % (unsigned)n], b.at[new_at] = r >> 16 & 0xFF ? r >> 24 < 26 ? 2 : 1 : 1;
}
static void save(void) {
    char s[140];
    int n = snprintf(s, sizeof(s), "%d %d %d", best, b.score, won);
    for (int i = 0; i < 16; i++) n += snprintf(s + n, sizeof(s) - (size_t)n, " %d", b.at[i]);
    gui_setting_set("2048", s);
}
static void new_game(void) { memset(&b, 0, sizeof(b)), undo_count = won = 0, anim = 8, add_one(), add_one(), new_at = -1, save(); }

/* Push everything one way (0 left, 1 right, 2 up, 3 down). 1 if something moved. */
static int push(Board *to, const Board *from, int way, signed char path[16][2]) {
    int moved = 0;
    memset(to->at, 0, sizeof(to->at)), to->score = from->score;
    if (path) memset(path, -1, 32);
    for (int l = 0; l < 4; l++) {
        int put = 0, joined = 0;
#define AT(k) (way < 2 ? l * 4 + (way ? 3 - (k) : (k)) : ((way == 3 ? 3 - (k) : (k)) * 4 + l))
        for (int k = 0; k < 4; k++) {
            int v = from->at[AT(k)];
            if (!v) continue;
            if (put && !joined && to->at[AT(put - 1)] == v) {
                to->at[AT(put - 1)]++, to->score += 2 << v, joined = 1, moved = 1;
                if (path) path[AT(put - 1)][1] = (signed char)AT(k);
            } else {
                to->at[AT(put)] = (unsigned char)v, joined = 0, moved |= put != k;
                if (path) path[AT(put)][0] = (signed char)AT(k);
                put++;
            }
        }
    }
    return moved;
}
static int stuck(void) { Board c; for (int w = 0; w < 4; w++) if (push(&c, &b, w, NULL)) return 0; return 1; }
static void turn(int way) {
    Board c;
    if (!push(&c, &b, way, came)) return;
    if (undo_count == 100) memmove(undo, undo + 1, sizeof(undo) - sizeof(undo[0])), undo_count--;
    undo[undo_count++] = b, before = b, b = c, anim = 0;
    if (b.score > best) best = b.score;
    for (int i = 0; i < 16; i++) if (b.at[i] >= 11 && !won) won = 1;
    add_one(), save();
}

static void tile(canvas *c, int x, int y, int v, int size) { /* its middle */
    static const unsigned COLOR[12] = {0, 0xEEE4DA, 0xEDE0C8, 0xF2B179, 0xF59563, 0xF67C5F, 0xF65E3B, 0xEDCF72, 0xEDCC61, 0xEDC850, 0xEDC53F, 0xEDC22E};
    unsigned color = v < 12 ? COLOR[v] : v < 14 ? 0x5DA05A : 0x3C6E9E;
    char s[12];
    snprintf(s, sizeof(s), "%d", 1 << v);
    int big = (v < 7 ? 38 : v < 10 ? 32 : v < 14 ? 26 : 21) * size / TILE;
    ui_box(c, x - size / 2, y - size / 2, size, size, 6, color, color);
    if (big > 6) ui_text(c, x - ui_text_width(s, big, 1) / 2, y - big * 5 / 8, s, big, 1, v < 3 ? 0x776E65 : 0xFFFFFF);
}
static int mid_x(int i) { return 12 + GAP + (i & 3) * (TILE + GAP) + TILE / 2; }
static int mid_y(int i) { return TOP + GAP + (i >> 2) * (TILE + GAP) + TILE / 2; }

static void draw(void) {
    canvas *c = &win->pixels;
    char s[60];
    ui_box(c, 0, 0, W, H, 0, UI_PANEL, UI_PANEL);
    ui_button(c, 12, 15, 52, 30, "New", hot == 0 ? UI_LIT : 0);
    ui_button(c, 68, 15, 84, 30, "Take back", (hot == 1 ? UI_LIT : 0) | (undo_count ? 0 : UI_OFF));
    snprintf(s, sizeof(s), "%d", b.score);
    ui_text(c, W - 150 - ui_text_width(s, 24, 1), 15, s, 24, 1, UI_INK);
    snprintf(s, sizeof(s), "Best: %d", best);
    ui_text(c, W - 12 - ui_text_width(s, 15, 0), 21, s, 15, 0, UI_FAINT);
    ui_box(c, 12, TOP, SIZE, SIZE, 8, 0xBBADA0, 0xBBADA0);
    for (int i = 0; i < 16; i++) ui_box(c, mid_x(i) - TILE / 2, mid_y(i) - TILE / 2, TILE, TILE, 6, 0xCDC1B4, 0xCDC1B4);
    if (anim < 5) {
        for (int i = 0; i < 16; i++) for (int k = 0; k < 2; k++) if (came[i][k] >= 0) {
            int f = came[i][k];
            tile(c, mid_x(f) + (mid_x(i) - mid_x(f)) * (anim + 1) / 5, mid_y(f) + (mid_y(i) - mid_y(f)) * (anim + 1) / 5, before.at[f], TILE);
        }
    } else for (int i = 0; i < 16; i++) {
        if (!b.at[i]) continue;
        int size = TILE;
        if (anim < 8 && i == new_at) size = TILE * (anim - 4) / 4;
        else if (anim < 8 && came[i][1] >= 0) size = TILE + (anim == 5 ? 6 : anim == 6 ? 10 : 5);
        tile(c, mid_x(i), mid_y(i), b.at[i], size);
    }
    const char *title = anim < 8 ? NULL : stuck() ? "Nothing moves any more" : won == 1 ? "2048!" : NULL;
    if (title) {
        const char *say = won == 1 && !stuck() ? "You made it. An arrow goes on." : "N begins anew, Ctrl+Z takes back";
        ui_card(c, W / 2 - 150, H / 2 - 40, 300, 96);
        ui_text(c, (W - ui_text_width(title, 22, 1)) / 2, H / 2 - 26, title, 22, 1, UI_BLUE);
        ui_text(c, (W - ui_text_width(say, UI_SIZE, 0)) / 2, H / 2 + 16, say, UI_SIZE, 0, UI_INK);
    }
    gui_update(win, 0, 0, W, H);
}
static void does(int i) {
    if (i == 0) new_game();
    else if (undo_count) b = undo[--undo_count], anim = 8, save();
}

int main(void) {
    GUI_PROGRAM();
    win = gui_window_new(W, H, "2048");
    if (!win) { eprintf("2048: the desktop is not running\n"); return 1; }
    gui_want_hover(win);
    char s[140];
    int v[19] = {0}, k = 0, tiles = 0;
    if (gui_setting("2048", s, sizeof(s)) == 0) for (char *p = s; *p && k < 19;) { v[k++] = atoi(p); while (*p && *p != ' ') p++; while (*p == ' ') p++; }
    best = v[0];
    if (k == 19) { b.score = v[1], won = v[2]; for (int i = 0; i < 16; i++) b.at[i] = (unsigned char)(v[3 + i] > 0 && v[3 + i] < 18 ? v[3 + i] : 0), tiles += b.at[i] != 0; }
    if (tiles < 2) new_game();
    draw();
    int buttons = 0;
    gui_message m;
    for (;;) {
        int got = gui_next(&m, anim < 8 ? 16 : -1);
        if (got < 0) break;
        if (!got) { anim++, draw(); continue; }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            int a = m.a, way = a == KEY_LEFT || a == 'a' ? 0 : a == KEY_RIGHT || a == 'd' ? 1 : a == KEY_UP || a == 'w' ? 2 : a == KEY_DOWN || a == 's' ? 3 : -1;
            if (way >= 0) { if (won == 1) won = 2; anim = 8, turn(way); }
            if (a == 'n' || a == 'N') does(0);
            if (a == 26 || a == 'u') does(1);
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons & MOUSE_LEFT, was = hot;
            buttons = m.c, hot = m.b >= 15 && m.b < 45 ? m.a >= 12 && m.a < 64 ? 0 : m.a >= 68 && m.a < 152 ? 1 : -1 : -1;
            if (pressed && hot >= 0) does(hot);
            else if (was == hot) continue;
        } else if (m.type != MSG_THEME) continue;
        draw();
    }
    gui_window_close(win);
    return 0;
}
