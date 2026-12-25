/* solitaire - the card game (Klondike).

   Build the four piles at the top right from ace to king, one for each
   suit. In the seven columns cards go on one of the other colour that is
   one higher; an empty column takes a king. Click the pack for new cards.
   Drag cards, or double-click one to send it to its pile; a right click
   sends up everything that can go. Ctrl+Z takes a move back, n deals
   again, d changes between one and three cards at a time. */
#include "gui.h"
#include "ui.h"

#define CARD_W 78
#define CARD_H 108
#define GAP 16
#define TOP 58
#define LOWER (TOP + CARD_H + 20)
#define W (7 * CARD_W + 8 * GAP)
#define H 590
#define FACE_STEP 26
#define BACK_STEP 10

/* A card: suit * 13 + rank (0 the ace); suits: spades, hearts, clubs,
   diamonds, so that odd ones are red. +64: face down. */
#define DOWN 64
#define RANK(c) (((c) & 63) % 13)
#define SUIT(c) (((c) & 63) / 13)

enum { PACK, WASTE, HOME, COLUMN = HOME + 4, PILES = COLUMN + 7 };

typedef struct {
    signed char card[PILES][52];
    signed char count[PILES];
    int moves;
} Table;

static gui_window *win;
static Table t, *undo;
static int undo_count, undo_from; /* the last UNDO_MAX tables, in a ring */
#define UNDO_MAX 200
static int three, won, games, wins;
static u64 started, took;      /* ms; 0: the first move is still to come */
static int drag_pile = -1, drag_at, drag_x, drag_y, grab_x, grab_y;
static int hot = -1;

static void save_score(void);

static void keep(void) {
    if (!undo) return;
    undo[(undo_from + undo_count) % UNDO_MAX] = t;
    if (undo_count < UNDO_MAX) undo_count++;
    else undo_from = (undo_from + 1) % UNDO_MAX;
    if (started) return;
    started = uptime_ms();
    games++;
    save_score();
}

static void take_back(void) {
    if (!undo_count || won) return;
    t = undo[(undo_from + --undo_count) % UNDO_MAX];
}

static void save_score(void) {
    char text[40];
    snprintf(text, sizeof(text), "%d %d %d", games, wins, three);
    gui_setting_set("solitaire", text);
}

static void deal(void) {
    static unsigned long long seed;
    if (!seed) seed = time_now() * 1000003 + uptime_ms();
    int pack[52];
    for (int i = 0; i < 52; i++) pack[i] = i;
    for (int i = 51; i > 0; i--) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        int k = (int)(seed % (unsigned long long)(i + 1)), was = pack[i];
        pack[i] = pack[k];
        pack[k] = was;
    }
    memset(&t, 0, sizeof(t));
    int n = 0;
    for (int c = 0; c < 7; c++)
        for (int k = 0; k <= c; k++) t.card[COLUMN + c][t.count[COLUMN + c]++] = (signed char)(pack[n++] | (k < c ? DOWN : 0));
    while (n < 52) t.card[PACK][t.count[PACK]++] = (signed char)(pack[n++] | DOWN);
    undo_count = undo_from = won = 0;
    started = took = 0;
}

/* Can `card` (alone, or with others on it) go on a pile? */
static int fits(int card, int pile, int alone) {
    int n = t.count[pile], top = n ? t.card[pile][n - 1] : -1;
    if (pile >= COLUMN) return n ? !(top & DOWN) && RANK(top) == RANK(card) + 1 && (SUIT(top) + SUIT(card)) % 2 == 1 : RANK(card) == 12;
    if (pile >= HOME) return alone && (n ? SUIT(top) == SUIT(card) && RANK(top) + 1 == RANK(card) : RANK(card) == 0);
    return 0;
}

static void move(int from, int at, int to) {
    keep();
    for (int i = at; i < t.count[from]; i++) t.card[to][t.count[to]++] = t.card[from][i];
    t.count[from] = (signed char)at;
    if (from >= COLUMN && at && (t.card[from][at - 1] & DOWN)) t.card[from][at - 1] &= ~DOWN; /* (the one under it turns over) */
    t.moves++;
    if (!won && t.count[HOME] + t.count[HOME + 1] + t.count[HOME + 2] + t.count[HOME + 3] == 52) {
        won = 1;
        took = uptime_ms() - started;
        wins++;
        save_score();
    }
}

/* Send a pile's last card up. 1 if it went. */
static int send_up(int from) {
    int n = t.count[from];
    if (!n || (from >= HOME && from < COLUMN) || from == PACK || (t.card[from][n - 1] & DOWN)) return 0;
    for (int h = HOME; h < HOME + 4; h++)
        if (fits(t.card[from][n - 1], h, 1)) {
            move(from, n - 1, h);
            return 1;
        }
    return 0;
}

static void turn_pack(void) {
    if (!t.count[PACK] && !t.count[WASTE]) return;
    keep();
    if (!t.count[PACK]) { /* the used ones, turned over again */
        while (t.count[WASTE]) t.card[PACK][t.count[PACK]++] = (signed char)(t.card[WASTE][--t.count[WASTE]] | DOWN);
    } else {
        for (int i = 0; i < (three ? 3 : 1) && t.count[PACK]; i++) t.card[WASTE][t.count[WASTE]++] = t.card[PACK][--t.count[PACK]] & ~DOWN;
    }
    t.moves++;
}

/* ---------------------------------------------------------------- where things are */

static int column_x(int c) { return GAP + c * (CARD_W + GAP); }

/* Where card `at` of a pile is. */
static void card_place(int pile, int at, int *x, int *y) {
    *y = TOP;
    if (pile == PACK) {
        *x = column_x(0);
    } else if (pile == WASTE) {
        int n = t.count[WASTE], shown = three ? (n < 3 ? n : 3) : 1, k = at - (n - shown);
        *x = column_x(1) + (k > 0 ? k * 20 : 0);
    } else if (pile < COLUMN) {
        *x = column_x(3 + pile - HOME);
    } else {
        *x = column_x(pile - COLUMN);
        int down = 0, up = 0, n = t.count[pile];
        for (int i = 0; i < n; i++) down += (t.card[pile][i] & DOWN) != 0;
        up = n - down;
        int step = FACE_STEP, room = H - 12 - LOWER - CARD_H - down * BACK_STEP;
        if (up > 1 && (up - 1) * step > room) step = room / (up - 1);
        *y = LOWER + (at < down ? at * BACK_STEP : down * BACK_STEP + (at - down) * step);
    }
}

/* The pile and card at a point; -1 for none. An empty pile gives card -1. */
static int pile_at(int px, int py, int *at) {
    int x, y;
    for (int p = 0; p < PILES; p++) {
        *at = -1;
        for (int i = t.count[p] - 1; i >= 0; i--) {
            card_place(p, i, &x, &y);
            if (px >= x && px < x + CARD_W && py >= y && py < y + CARD_H) {
                *at = i;
                return p;
            }
            if (p < COLUMN) break; /* (only the top one can be reached) */
        }
        card_place(p, 0, &x, &y);
        if (!t.count[p] && px >= x && px < x + CARD_W && py >= y && py < y + CARD_H) return p;
    }
    return -1;
}

/* ---------------------------------------------------------------- drawing */

static const char *RANKS[] = {"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
static const char *SUITS[] = {"\xE2\x99\xA0", "\xE2\x99\xA5", "\xE2\x99\xA3", "\xE2\x99\xA6"};

static void draw_card(int x, int y, int card) {
    canvas *c = &win->pixels;
    if (card & DOWN) {
        ui_box(c, x, y, CARD_W, CARD_H, 6, 0xFFFFFF, 0xF1F4F8);
        ui_frame(c, x, y, CARD_W, CARD_H, 6, 0x51657F);
        ui_box(c, x + 5, y + 5, CARD_W - 10, CARD_H - 10, 4, 0x3F8CD6, 0x1D4F91);
        for (int j = 0; j < 7; j++)
            for (int i = 0; i < 5; i++) ui_box(c, x + 10 + i * 12 + (j & 1) * 4, y + 11 + j * 13, 6, 6, 3, 0xA0FFFFFF, 0xC8FFFFFF);
        return;
    }
    unsigned ink = SUIT(card) & 1 ? 0xC5281C : 0x1A2430;
    const char *rank = RANKS[RANK(card)], *suit = SUITS[SUIT(card)];
    ui_box(c, x, y, CARD_W, CARD_H, 6, 0xFFFFFF, 0xF4F6FA);
    ui_frame(c, x, y, CARD_W, CARD_H, 6, 0x6C7F96);
    ui_text(c, x + 6, y + 4, rank, 17, 1, ink);
    ui_text(c, x + 8 + ui_text_width(rank, 17, 1), y + 5, suit, 16, 0, ink);
    int size = RANK(card) >= 10 ? 30 : 44;
    if (RANK(card) >= 10) { /* a frame with the letter, for the people */
        ui_box(c, x + 16, y + 34, CARD_W - 32, CARD_H - 46, 4, SUIT(card) & 1 ? 0xFDEDE9 : 0xE9F0F8, SUIT(card) & 1 ? 0xF6CFC7 : 0xC8D8EA);
        ui_frame(c, x + 16, y + 34, CARD_W - 32, CARD_H - 46, 4, ink);
        ui_text(c, x + (CARD_W - ui_text_width(rank, 26, 1)) / 2, y + 36, rank, 26, 1, ink);
        ui_text(c, x + (CARD_W - ui_text_width(suit, size, 0)) / 2, y + 60, suit, size, 0, ink);
    } else {
        ui_text(c, x + (CARD_W - ui_text_width(suit, size, 0)) / 2, y + 40, suit, size, 0, ink);
    }
}

static const struct { const char *label; int x, w; } BUTTONS[] = {{"New game", 16, 86}, {"Undo", 110, 60}, {"Three at a time", 178, 120}};

static void draw(void) {
    canvas *c = &win->pixels;
    ui_box(c, 0, 0, W, H, 0, 0x2F8F5B, 0x14522F);
    ui_toolbar(c, 0, 0, W, 42);
    for (int i = 0; i < 3; i++)
        ui_button(c, BUTTONS[i].x, 8, BUTTONS[i].w, 26, BUTTONS[i].label, (hot == i ? UI_LIT : 0) | (i == 1 && (!undo_count || won) ? UI_OFF : 0) | (i == 2 && three ? UI_ON : 0));
    char text[80];
    u64 s = (won ? took : started ? uptime_ms() - started : 0) / 1000;
    snprintf(text, sizeof(text), "%d:%02d     Moves: %d     Won: %d", (int)(s / 60), (int)(s % 60), t.moves, wins);
    ui_text(c, W - 16 - ui_text_width(text, UI_SIZE, 0), 14, text, UI_SIZE, 0, UI_INK);

    int x, y;
    for (int p = 0; p < PILES; p++) {
        card_place(p, 0, &x, &y);
        if (p == WASTE) x = column_x(1);
        ui_box(c, x, y, CARD_W, CARD_H, 6, 0xD8000000, 0xE4000000);
        ui_frame(c, x, y, CARD_W, CARD_H, 6, 0xA0FFFFFF);
        if (p >= HOME && p < COLUMN) ui_text(c, x + (CARD_W - ui_text_width("A", 36, 1)) / 2, y + 32, "A", 36, 1, 0xB0FFFFFF);
        if (p == PACK && !t.count[PACK]) ui_icon(c, x + (CARD_W - 32) / 2, y + (CARD_H - 32) / 2, 32, ICON_RESTART);
        int n = p == drag_pile ? drag_at : t.count[p], from = p >= COLUMN ? 0 : p == WASTE && three ? n - 3 : n - 1;
        if (p == WASTE && p == drag_pile && three) from = n - 2;
        for (int i = from < 0 ? 0 : from; i < n; i++) {
            card_place(p, i, &x, &y);
            draw_card(x, y, t.card[p][i]);
        }
    }
    if (drag_pile >= 0)
        for (int i = drag_at; i < t.count[drag_pile]; i++) {
            int cy = drag_y - grab_y + (i - drag_at) * FACE_STEP;
            ui_shadow(c, drag_x - grab_x, cy, CARD_W, CARD_H, 8, 90);
            draw_card(drag_x - grab_x, cy, t.card[drag_pile][i]);
        }
    if (won) {
        ui_card(c, W / 2 - 150, 260, 300, 110);
        ui_text(c, (W - ui_text_width("You won!", 24, 1)) / 2, 276, "You won!", 24, 1, UI_BLUE);
        snprintf(text, sizeof(text), "In %d:%02d, with %d moves. n deals again.", (int)(took / 60000), (int)(took / 1000 % 60), t.moves);
        ui_text(c, (W - ui_text_width(text, UI_SIZE, 0)) / 2, 324, text, UI_SIZE, 0, UI_INK);
    }
    gui_update(win, 0, 0, W, H);
}

/* ---------------------------------------------------------------- playing */

/* Let go of the dragged cards: onto the pile they cover most. */
static void drop(void) {
    int from = drag_pile, at = drag_at, best = -1, most = 0, x, y;
    int left = drag_x - grab_x, top = drag_y - grab_y;
    drag_pile = -1;
    for (int p = HOME; p < PILES; p++) {
        if (p == from || !fits(t.card[from][at], p, at == t.count[from] - 1)) continue;
        card_place(p, t.count[p] ? t.count[p] - 1 : 0, &x, &y);
        int w = CARD_W - (left > x ? left - x : x - left), h = CARD_H - (top > y ? top - y : y - top);
        if (w > 0 && h > 0 && w * h > most) most = w * h, best = p;
    }
    if (best >= 0) move(from, at, best);
}

static void button(int i) {
    if (i == 0) deal();
    if (i == 1) take_back();
    if (i == 2) {
        three = !three;
        save_score();
        deal();
    }
}

int main(void) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("solitaire: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new(W, H, "Solitaire");
    if (!win) return 1;
    gui_want_hover(win);
    char text[40];
    if (gui_setting("solitaire", text, sizeof(text)) == 0) {
        char *p = text;
        games = atoi(p);
        if ((p = strchr(p, ' ')) != NULL) wins = atoi(++p);
        if (p && (p = strchr(p, ' ')) != NULL) three = atoi(p + 1) != 0;
    }
    undo = malloc(UNDO_MAX * sizeof(Table));
    deal();
    int buttons = 0, last_pile = -1;
    u64 last_click = 0;
    for (;;) {
        draw();
        gui_message m;
        int got = gui_next(&m, started && !won ? 1000 : -1);
        if (got < 0) break;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            if (m.a == 'q' || m.a == KEY_ESCAPE) break;
            if (m.a == 'n') button(0);
            if (m.a == CTRL('Z') || m.a == 'u') button(1);
            if (m.a == 'd') button(2);
            if (m.a == ' ' && !won) turn_pack();
        }
        if (m.type != MSG_MOUSE) continue;
        int pressed = m.c & ~buttons, released = buttons & ~m.c, at;
        buttons = m.c;
        drag_x = m.a;
        drag_y = m.b;
        hot = -1;
        for (int i = 0; i < 3; i++)
            if (m.b >= 8 && m.b < 34 && m.a >= BUTTONS[i].x && m.a < BUTTONS[i].x + BUTTONS[i].w) hot = i;
        if (drag_pile >= 0) {
            if (released & MOUSE_LEFT) drop();
            continue;
        }
        if ((pressed & MOUSE_LEFT) && hot >= 0) {
            button(hot);
            continue;
        }
        if (won || !pressed) continue;
        if (pressed & MOUSE_RIGHT) { /* up with all that can go */
            for (int again = 1; again;) {
                again = 0;
                for (int p = WASTE; p < PILES; p++) again |= send_up(p);
            }
            continue;
        }
        int pile = pile_at(m.a, m.b, &at);
        if (pile == PACK) {
            turn_pack();
        } else if (pile >= 0 && at >= 0 && !(t.card[pile][at] & DOWN)) {
            int twice = pile == last_pile && uptime_ms() - last_click < 450;
            last_click = twice ? 0 : uptime_ms();
            last_pile = pile;
            if (twice && at == t.count[pile] - 1 && send_up(pile)) continue;
            int x, y;
            card_place(pile, at, &x, &y);
            drag_pile = pile;
            drag_at = at;
            grab_x = m.a - x;
            grab_y = m.b - y;
        }
    }
    gui_window_close(win);
    return 0;
}
