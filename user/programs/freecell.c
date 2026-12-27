/* freecell - the card game in which every card lies open.

     freecell [NUMBER]          the window, with that deal
     freecell --deal NUMBER     prints a deal

   Build the four piles at the top right from ace to king, one for each
   suit. In the columns cards go on one of the other colour that is one
   higher; the four places at the top left hold any one card each. Several
   cards move together as far as there is room to do it one by one. Drag
   cards, or double-click one to send it up (or to a free place). Ctrl+Z
   takes a move back, n deals a new game, r the same one again. */
#include "cards.h"
#include "gui.h"
#include "oneline.h"
#include "ui.h"

#define GAP 14
#define TOP 58
#define LOWER (TOP + CARD_H + 20)
#define W (8 * CARD_W + 9 * GAP)
#define H 610
#define STEP 27

enum { CELL_, HOME = 4, COLUMN = 8, PILES = 16 };
typedef struct { signed char card[PILES][24], count[PILES]; int moves; } Table;

static gui_window *win;
static Table t, *undo;
#define UNDO_MAX 500
static int undo_count, undo_from, number, won, games, wins, hot = -1;
static int drag_pile = -1, drag_at, drag_x, drag_y, grab_x, grab_y;
static u64 started, took;

/* The numbers mean the same deals as in the well-known versions: a simple
   row of random numbers, cards taken from ace of clubs to king of spades. */
static void deal(int n) {
    static const int SUIT_OF[4] = {2, 3, 1, 0}; /* clubs, diamonds, hearts, spades: ours */
    unsigned seed = (unsigned)n;
    int pack[52];
    for (int i = 0; i < 52; i++) pack[i] = SUIT_OF[i % 4] * 13 + i / 4;
    memset(&t, 0, sizeof(t));
    for (int left = 52, i = 0; left; left--, i++) {
        seed = seed * 214013u + 2531011u;
        int k = (int)((seed >> 16 & 0x7FFF) % (unsigned)left), c = COLUMN + i % 8;
        t.card[c][t.count[c]++] = (signed char)pack[k];
        pack[k] = pack[left - 1];
    }
    number = n, undo_count = undo_from = won = 0, started = took = 0;
}
static void save_score(void) {
    char s[60];
    snprintf(s, sizeof(s), "%d %d %d", games, wins, number), gui_setting_set("freecell", s);
}
static void keep(void) {
    if (undo) {
        undo[(undo_from + undo_count) % UNDO_MAX] = t;
        if (undo_count < UNDO_MAX) undo_count++;
        else undo_from = (undo_from + 1) % UNDO_MAX;
    }
    if (!started) started = uptime_ms(), games++, save_score();
}
static void take_back(void) { if (undo_count && !won) t = undo[(undo_from + --undo_count) % UNDO_MAX]; }

static int follows(int lower, int upper) { return RANK(lower) == RANK(upper) + 1 && (SUIT(lower) + SUIT(upper)) % 2 == 1; }
/* Do the cards from `at` on belong together? */
static int row(int pile, int at) {
    for (int i = at; i + 1 < t.count[pile]; i++) if (!follows(t.card[pile][i], t.card[pile][i + 1])) return 0;
    return 1;
}
static int fits(int from, int at, int to) {
    int n = t.count[from] - at, last = t.count[to] ? t.card[to][t.count[to] - 1] : -1, card = t.card[from][at];
    if (to == from) return 0;
    if (to < HOME) return n == 1 && last < 0;
    if (to < COLUMN) return n == 1 && (last < 0 ? RANK(card) == 0 : SUIT(last) == SUIT(card) && RANK(card) == RANK(last) + 1);
    if (last >= 0 && !follows(last, card)) return 0;
    int room = 1, empty = 0;
    for (int i = CELL_; i < HOME; i++) room += !t.count[i];
    for (int i = COLUMN; i < PILES; i++) empty += !t.count[i] && i != to && i != from;
    return n <= room << empty;
}
static void put(int from, int at, int to) {
    for (int i = at; i < t.count[from]; i++) t.card[to][t.count[to]++] = t.card[from][i];
    t.count[from] = (signed char)at;
}
static int home_rank(int suit) { for (int i = HOME; i < COLUMN; i++) if (t.count[i] && SUIT(t.card[i][0]) == suit) return t.count[i]; return 0; } /* how many are up */
/* Cards nobody can need any more go up by themselves. */
static void tidy(void) {
    for (int again = 1; again;) {
        again = 0;
        for (int p = 0; p < PILES; p++) {
            if ((p >= HOME && p < COLUMN) || !t.count[p]) continue;
            int at = t.count[p] - 1, c = t.card[p][at], other = SUIT(c) & 1 ? 0 : 1;
            if (RANK(c) > 1 && (home_rank(other) < RANK(c) || home_rank(other + 2) < RANK(c))) continue;
            for (int h = HOME; h < COLUMN; h++) if (fits(p, at, h)) { put(p, at, h), again = 1; break; }
        }
    }
    int up = 0;
    for (int i = HOME; i < COLUMN; i++) up += t.count[i];
    if (up == 52 && !won) won = 1, took = uptime_ms() - started, wins++, save_score();
}
static void move(int from, int at, int to) { keep(), put(from, at, to), t.moves++, tidy(); }

static int stuck(void) {
    for (int p = 0; p < PILES; p++) {
        if ((p >= HOME && p < COLUMN) || !t.count[p]) continue;
        for (int at = t.count[p] - 1; at >= 0 && row(p, at); at--) for (int to = 0; to < PILES; to++) if (fits(p, at, to)) return 0;
    }
    return 1;
}

static void place(int pile, int at, int *x, int *y) {
    if (pile < COLUMN) { *x = pile < HOME ? GAP + pile * (CARD_W + 6) : W - GAP - CARD_W - (COLUMN - 1 - pile) * (CARD_W + 6), *y = TOP; return; }
    int n = t.count[pile], step = STEP, room = H - 12 - LOWER - CARD_H;
    if (n > 1 && (n - 1) * step > room) step = room / (n - 1);
    *x = GAP + (pile - COLUMN) * (CARD_W + GAP), *y = LOWER + at * step;
}
static int pile_at(int px, int py, int *at) {
    int x, y;
    for (int p = 0; p < PILES; p++) {
        for (int i = t.count[p] - 1; i >= 0; i--) {
            place(p, i, &x, &y);
            if (px >= x && px < x + CARD_W && py >= y && py < y + CARD_H) { *at = i; return p; }
            if (p < COLUMN) break;
        }
        place(p, 0, &x, &y), *at = -1;
        if (!t.count[p] && px >= x && px < x + CARD_W && py >= y && py < y + CARD_H) return p;
    }
    return -1;
}

static const struct { const char *label; int x, w; } BUTTONS[] = {{"New game", 14, 86}, {"The same again", 106, 116}, {"Number...", 228, 80}, {"Undo", 314, 60}};
static int asking;
static oneline asked;

static void draw(void) {
    canvas *c = &win->pixels;
    char s[90];
    int x, y;
    ui_box(c, 0, 0, W, H, 0, 0x2C7F86, 0x124449);
    ui_toolbar(c, 0, 0, W, 42);
    for (int i = 0; i < 4; i++) ui_button(c, BUTTONS[i].x, 8, BUTTONS[i].w, 26, BUTTONS[i].label, (hot == i ? UI_LIT : 0) | (i == 3 && (!undo_count || won) ? UI_OFF : 0) | (i == 2 && asking ? UI_ON : 0));
    u64 sec = (won ? took : started ? uptime_ms() - started : 0) / 1000;
    if (asking) ui_field(c, 384, 8, 200, 26, asked.text, asked.caret, "A number, then Enter");
    else {
        snprintf(s, sizeof(s), "Game %d     %d:%02d     Moves: %d     Won: %d", number, (int)(sec / 60), (int)(sec % 60), t.moves, wins);
        ui_text(c, W - 14 - ui_text_width(s, UI_SIZE, 0), 14, s, UI_SIZE, 0, UI_INK);
    }
    for (int p = 0; p < PILES; p++) {
        place(p, 0, &x, &y);
        ui_box(c, x, y, CARD_W, CARD_H, 6, 0xD8000000, 0xE4000000), ui_frame(c, x, y, CARD_W, CARD_H, 6, 0xA0FFFFFF);
        if (p >= HOME && p < COLUMN) ui_text(c, x + (CARD_W - ui_text_width("A", 36, 1)) / 2, y + 32, "A", 36, 1, 0xB0FFFFFF);
        int n = p == drag_pile ? drag_at : t.count[p];
        for (int i = p < COLUMN && n ? n - 1 : 0; i < n; i++) place(p, i, &x, &y), card_draw(c, x, y, t.card[p][i]);
    }
    if (drag_pile >= 0) for (int i = drag_at; i < t.count[drag_pile]; i++) {
        int cy = drag_y - grab_y + (i - drag_at) * STEP;
        ui_shadow(c, drag_x - grab_x, cy, CARD_W, CARD_H, 8, 90), card_draw(c, drag_x - grab_x, cy, t.card[drag_pile][i]);
    }
    const char *title = won ? "You won!" : drag_pile < 0 && stuck() ? "No move is left" : NULL;
    if (title) {
        ui_card(c, W / 2 - 160, 280, 320, 100);
        ui_text(c, (W - ui_text_width(title, 24, 1)) / 2, 294, title, 24, 1, UI_BLUE);
        if (won) snprintf(s, sizeof(s), "In %d:%02d, with %d moves. n deals a new game.", (int)(took / 60000), (int)(took / 1000 % 60), t.moves);
        else snprintf(s, sizeof(s), "Ctrl+Z takes back, r begins it again.");
        ui_text(c, (W - ui_text_width(s, UI_SIZE, 0)) / 2, 340, s, UI_SIZE, 0, UI_INK);
    }
    gui_update(win, 0, 0, W, H);
}

static void does(int i) {
    unsigned r;
    asking = 0;
    if (i == 0) getrandom(&r, sizeof(r)), deal((int)(r % 32000) + 1);
    if (i == 1) deal(number);
    if (i == 2) asking = 1, oneline_set(&asked, "");
    if (i == 3) take_back();
}
static void drop(void) {
    int from = drag_pile, best = -1, most = 0, x, y, left = drag_x - grab_x, top = drag_y - grab_y;
    drag_pile = -1;
    for (int p = 0; p < PILES; p++) {
        if (!fits(from, drag_at, p)) continue;
        place(p, t.count[p] ? t.count[p] - 1 : 0, &x, &y);
        int w = CARD_W - (left > x ? left - x : x - left), h = CARD_H - (top > y ? top - y : y - top);
        if (w > 0 && h > 0 && w * h > most) most = w * h, best = p;
    }
    if (best >= 0) move(from, drag_at, best);
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (argc > 1 && !strcmp(argv[1], "--deal")) {
        deal(argc > 2 ? atoi(argv[2]) : 1);
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 8; c++) if (r < t.count[COLUMN + c]) printf("%s%c%c", c ? " " : "", "A23456789TJQK"[RANK(t.card[COLUMN + c][r])], "SHCD"[SUIT(t.card[COLUMN + c][r])]);
            printf("\n");
        }
        return 0;
    }
    win = gui_window_new(W, H, "FreeCell");
    if (!win) { eprintf("freecell: the desktop is not running\n"); return 1; }
    gui_want_hover(win);
    char s[60];
    if (gui_setting("freecell", s, sizeof(s)) == 0) {
        char *p = strchr(s, ' ');
        games = atoi(s);
        if (p) wins = atoi(p + 1);
    }
    undo = malloc(UNDO_MAX * sizeof(Table));
    if (argc > 1 && atoi(argv[1]) > 0) deal(atoi(argv[1]));
    else does(0);
    int buttons = 0, last_pile = -1;
    u64 last = 0;
    for (;;) {
        draw();
        gui_message m;
        int got = gui_next(&m, started && !won ? 1000 : -1);
        if (got < 0) break;
        if (!got) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            if (asking) {
                if (m.a == KEY_ESCAPE) asking = 0;
                else if (m.a == '\n' || m.a == '\r') { int n = atoi(asked.text); asking = 0; if (n > 0) deal(n); }
                else oneline_key(&asked, m.a, m.d);
                continue;
            }
            if (m.a == 'n') does(0);
            if (m.a == 'r') does(1);
            if (m.a == 26 || m.a == 'u') does(3);
        }
        if (m.type != MSG_MOUSE) continue;
        int pressed = m.c & ~buttons & MOUSE_LEFT, released = buttons & ~m.c & MOUSE_LEFT, at;
        buttons = m.c, drag_x = m.a, drag_y = m.b, hot = -1;
        for (int i = 0; i < 4; i++) if (m.b >= 8 && m.b < 34 && m.a >= BUTTONS[i].x && m.a < BUTTONS[i].x + BUTTONS[i].w) hot = i;
        if (drag_pile >= 0) { if (released) drop(); continue; }
        if (!pressed) continue;
        if (hot >= 0) { does(hot); continue; }
        int p = won ? -1 : pile_at(m.a, m.b, &at);
        if (p < 0 || at < 0 || (p >= HOME && p < COLUMN) || !row(p, at)) continue;
        int twice = p == last_pile && uptime_ms() - last < 450;
        last = twice ? 0 : uptime_ms(), last_pile = p;
        if (twice && at == t.count[p] - 1) { /* up, or to a free place */
            int to = -1;
            for (int h = COLUMN - 1; h >= 0; h--) if (fits(p, at, h) && (h >= HOME || p >= COLUMN)) { if (to < HOME) to = h; if (h >= HOME) break; }
            if (to >= 0) { move(p, at, to); continue; }
        }
        int x, y;
        place(p, at, &x, &y);
        drag_pile = p, drag_at = at, grab_x = m.a - x, grab_y = m.b - y;
    }
    gui_window_close(win);
    return 0;
}
