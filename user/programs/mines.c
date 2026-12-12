/* mines - find the hidden mines.

   Click a square to uncover it: a number says how many of the eight
   squares around it hide a mine. Right click marks (or unmarks) a square
   you think has a mine. Clicking an uncovered number whose mines are all
   marked uncovers the squares around it. Uncover every square without a
   mine to win; the first click is never a mine.

   Keys: n or F2 a new game, 1 / 2 / 3 small, medium and large fields,
   q closes the window. */
#include "gui.h"

#define CELL 24
#define TOP 46
#define MARGIN 10
#define MAX_W 30
#define MAX_H 16

#define C_BG 0x1D2230
#define C_HIDDEN 0x8D9AB5
#define C_HIDDEN_LIGHT 0xB5C0D6
#define C_HIDDEN_DARK 0x5E6A84
#define C_OPEN 0xE4E8F0
#define C_GRID 0xC3CAD8
#define C_TEXT 0xE6E9EF
#define C_DIM 0x8A92A6
#define C_FLAG 0xE5484D
#define C_MINE 0x1A1D26
#define C_BOOM 0xF26D6D
#define C_BUTTON 0x3D5A99

static const struct {
    const char *name;
    int w, h, mines;
} LEVELS[3] = {{"small", 9, 9, 10}, {"medium", 16, 16, 40}, {"large", 30, 16, 99}};

static const unsigned NUMBER_COLORS[9] = {0, 0x2D5BD0, 0x2E8B57, 0xD03A3A, 0x1F2F8A, 0x8A2B2B, 0x1F8A8A, 0x222222, 0x666666};

static gui_window *win;
static int level = 0, fw, fh, mines;
static char mine[MAX_H][MAX_W], open_[MAX_H][MAX_W], flag[MAX_H][MAX_W];
static int placed, opened, flags, over; /* over: 0 playing, 1 won, -1 lost */
static int boom_x = -1, boom_y = -1;
static u64 started, finished;

static int width(void) { return fw * CELL + 2 * MARGIN; }
static int height(void) { return fh * CELL + TOP + MARGIN; }

static int around(int x, int y) {
    int n = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int ax = x + dx, ay = y + dy;
            if ((dx || dy) && ax >= 0 && ay >= 0 && ax < fw && ay < fh && mine[ay][ax]) n++;
        }
    return n;
}

static void new_game(void) {
    fw = LEVELS[level].w;
    fh = LEVELS[level].h;
    mines = LEVELS[level].mines;
    memset(mine, 0, sizeof(mine));
    memset(open_, 0, sizeof(open_));
    memset(flag, 0, sizeof(flag));
    placed = opened = flags = over = 0;
    boom_x = boom_y = -1;
    started = finished = 0;
}

/* The mines go down at the first click, away from it. */
static void place_mines(int sx, int sy) {
    int left = mines;
    while (left > 0) {
        unsigned r;
        getrandom(&r, sizeof(r));
        int x = (int)(r % (unsigned)fw), y = (int)((r / (unsigned)fw) % (unsigned)fh);
        int near = x >= sx - 1 && x <= sx + 1 && y >= sy - 1 && y <= sy + 1;
        if (mine[y][x] || near) continue;
        mine[y][x] = 1;
        left--;
    }
    placed = 1;
    started = uptime_ms();
}

static void finish(int how) {
    over = how;
    finished = uptime_ms();
    if (how == 1) {
        char text[80];
        snprintf(text, sizeof(text), "Mines: you cleared the %s field in %d seconds!", LEVELS[level].name,
                 (int)((finished - started) / 1000));
        gui_notify(text);
    }
}

/* Uncover a square, and everything around it while there is nothing near. */
static void uncover(int x, int y) {
    static short stack[MAX_W * MAX_H * 2];
    int top = 0;
    stack[top++] = (short)x;
    stack[top++] = (short)y;
    while (top) {
        int cy = stack[--top], cx = stack[--top];
        if (cx < 0 || cy < 0 || cx >= fw || cy >= fh || open_[cy][cx] || flag[cy][cx]) continue;
        open_[cy][cx] = 1;
        opened++;
        if (mine[cy][cx]) {
            boom_x = cx;
            boom_y = cy;
            finish(-1);
            return;
        }
        if (around(cx, cy) == 0)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if ((dx || dy) && top + 2 <= (int)(sizeof(stack) / sizeof(stack[0]))) {
                        stack[top++] = (short)(cx + dx);
                        stack[top++] = (short)(cy + dy);
                    }
    }
    if (opened == fw * fh - mines) {
        finish(1);
        for (int yy = 0; yy < fh; yy++) /* every mine gets its mark */
            for (int xx = 0; xx < fw; xx++)
                if (mine[yy][xx]) flag[yy][xx] = 1;
        flags = mines;
    }
}

static void click(int x, int y) {
    if (over) return;
    if (!placed) place_mines(x, y);
    if (flag[y][x]) return;
    if (!open_[y][x]) {
        uncover(x, y);
        return;
    }
    /* An uncovered number with as many marks around it: uncover the rest. */
    int marked = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int ax = x + dx, ay = y + dy;
            if (ax >= 0 && ay >= 0 && ax < fw && ay < fh && flag[ay][ax]) marked++;
        }
    if (marked != around(x, y)) return;
    for (int dy = -1; dy <= 1 && !over; dy++)
        for (int dx = -1; dx <= 1 && !over; dx++) uncover(x + dx, y + dy);
}

static void toggle_flag(int x, int y) {
    if (over || open_[y][x]) return;
    flag[y][x] = !flag[y][x];
    flags += flag[y][x] ? 1 : -1;
}

/* ---------------------------------------------------------------- drawing */

static void draw_mine(canvas *c, int x, int y) {
    int cx = x + CELL / 2, cy = y + CELL / 2;
    fill_rect(c, cx - 5, cy - 3, 11, 7, C_MINE);
    fill_rect(c, cx - 3, cy - 5, 7, 11, C_MINE);
    fill_rect(c, cx - 4, cy - 4, 9, 9, C_MINE);
    draw_line(c, cx - 7, cy, cx + 7, cy, 1, C_MINE);
    draw_line(c, cx, cy - 7, cx, cy + 7, 1, C_MINE);
    fill_rect(c, cx - 2, cy - 2, 2, 2, 0xFFFFFF);
}

static void draw_flag(canvas *c, int x, int y) {
    int px = x + 8, py = y + 5;
    fill_rect(c, px + 1, py, 2, 14, C_MINE);       /* the pole */
    fill_rect(c, px - 2, py + 13, 10, 2, C_MINE);  /* its foot */
    for (int i = 0; i < 7; i++) fill_rect(c, px + 3, py + i, 9 - i, 1, C_FLAG);
    for (int i = 0; i < 2; i++) fill_rect(c, px + 3, py + 7 + i, 2, 1, C_FLAG);
}

static void draw_cell(canvas *c, int x, int y) {
    int px = MARGIN + x * CELL, py = TOP + y * CELL;
    int lost = over == -1;
    if (open_[y][x] || (lost && mine[y][x] && !flag[y][x])) {
        fill_rect(c, px, py, CELL, CELL, x == boom_x && y == boom_y ? C_BOOM : C_OPEN);
        fill_rect(c, px, py, CELL, 1, C_GRID);
        fill_rect(c, px, py, 1, CELL, C_GRID);
        if (mine[y][x]) {
            draw_mine(c, px, py);
        } else {
            int n = around(x, y);
            if (n) {
                char s[2] = {(char)('0' + n), 0};
                int tx = px + (CELL - CHAR_WIDTH) / 2, ty = py + (CELL - CHAR_HEIGHT) / 2;
                draw_text(c, tx, ty, s, NUMBER_COLORS[n]);
                draw_text(c, tx + 1, ty, s, NUMBER_COLORS[n]); /* (bold) */
            }
        }
        return;
    }
    fill_rect(c, px, py, CELL, CELL, C_HIDDEN);
    fill_rect(c, px, py, CELL, 2, C_HIDDEN_LIGHT);
    fill_rect(c, px, py, 2, CELL, C_HIDDEN_LIGHT);
    fill_rect(c, px, py + CELL - 2, CELL, 2, C_HIDDEN_DARK);
    fill_rect(c, px + CELL - 2, py, 2, CELL, C_HIDDEN_DARK);
    if (flag[y][x]) {
        draw_flag(c, px, py);
        if (lost && !mine[y][x]) draw_line(c, px + 4, py + 4, px + CELL - 5, py + CELL - 5, 2, C_FLAG); /* a wrong mark */
    }
}

static void number_text(char *out, int v) {
    char digits[12];
    int n = 0, neg = v < 0;
    if (neg) v = -v;
    do digits[n++] = (char)('0' + v % 10);
    while (v /= 10);
    int k = 0;
    if (neg) out[k++] = '-';
    while (n < 3 && !neg) digits[n++] = '0';
    while (n) out[k++] = digits[--n];
    out[k] = 0;
}

static int button_x(void) { return width() / 2 - 40; }

static void draw(void) {
    canvas *c = &win->pixels;
    int W = width();
    fill_rect(c, 0, 0, W, height(), C_BG);
    /* The top: mines left, the new-game button, the time. */
    char left[16], time[16];
    number_text(left, mines - flags);
    u64 end = finished ? finished : uptime_ms();
    int seconds = started ? (int)((end - started) / 1000) : 0;
    number_text(time, seconds > 999 ? 999 : seconds);
    fill_rect(c, MARGIN, 9, 64, 28, 0x11141C);
    draw_text_scaled(c, MARGIN + 6, 11, left, 2, C_FLAG);
    fill_rect(c, W - MARGIN - 64, 9, 64, 28, 0x11141C);
    draw_text_scaled(c, W - MARGIN - 58, 11, time, 2, 0xF5D90A);
    const char *label = over == 1 ? "You won!" : over == -1 ? "Again" : "New";
    fill_rect(c, button_x(), 9, 80, 28, over == 1 ? 0x30A46C : over == -1 ? 0xC4505B : C_BUTTON);
    draw_text(c, button_x() + (80 - (int)strlen(label) * CHAR_WIDTH) / 2, 15, label, C_TEXT);
    for (int y = 0; y < fh; y++)
        for (int x = 0; x < fw; x++) draw_cell(c, x, y);
    gui_update(win, 0, 0, W, height());
}

static int open_window(void) {
    if (win) gui_window_close(win);
    char title[40];
    snprintf(title, sizeof(title), "Mines - %s", LEVELS[level].name);
    win = gui_window_new(width(), height(), title);
    return win != NULL;
}

static int set_level(int l) {
    if (l == level) {
        new_game();
        return 1;
    }
    level = l;
    new_game();
    return open_window();
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("mines: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    if (argc > 1 && argv[1][0] >= '1' && argv[1][0] <= '3') level = argv[1][0] - '1';
    new_game();
    if (!open_window()) return 1;
    draw();
    int buttons = 0;
    for (;;) {
        gui_message m;
        /* While a game runs, wake once a second for the clock. */
        int got = gui_next(&m, placed && !over ? 1000 : -1);
        if (got < 0) return 0;
        if (got == 0) {
            draw();
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            int k = m.a;
            if (k == 'q' || k == CTRL('Q') || k == KEY_ESCAPE) break;
            if (k == 'n' || k == 'N' || k == ' ') new_game();
            else if (k >= '1' && k <= '3' && !set_level(k - '1')) return 1;
            draw();
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c;
            if (!pressed) continue;
            int mx = m.a, my = m.b;
            if (my < TOP) {
                if ((pressed & MOUSE_LEFT) && mx >= button_x() && mx < button_x() + 80) new_game();
            } else {
                int x = (mx - MARGIN) / CELL, y = (my - TOP) / CELL;
                if (mx < MARGIN || x >= fw || y >= fh) continue;
                if (pressed & MOUSE_LEFT) click(x, y);
                else if (pressed & MOUSE_RIGHT) toggle_flag(x, y);
                else if (pressed & MOUSE_MIDDLE) click(x, y);
            }
            draw();
        }
    }
    gui_window_close(win);
    return 0;
}
