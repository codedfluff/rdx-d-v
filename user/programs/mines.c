/* mines - find the hidden mines.

   Click a square to uncover it: a number says how many of the eight
   squares around it hide a mine. Right click marks (or unmarks) a square
   you think has a mine. Clicking an uncovered number whose mines are all
   marked uncovers the squares around it. Uncover every square without a
   mine to win; the first click is never a mine.

   The best time of each field is kept in /mines.cfg.

   Keys: n or F2 a new game, 1 / 2 / 3 small, medium and large fields,
   q closes the window. */
#include "gui.h"
#include "ui.h"

#define CELL (level == 2 ? 25 : 28)
#define TOP 52
#define BOTTOM 44
#define MARGIN 12
#define MAX_W 30
#define MAX_H 16

#define C_FLAG 0xD93A3F
#define C_MINE ui_theme(0x1A1D26)
#define BEST_FILE home_path("mines.cfg")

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
static int best[3]; /* seconds; 0: not won yet */

/* What the pointer is over: the big button, a field's size, or a square. */
enum { ON_NOTHING, ON_NEW, ON_LEVEL = 10, ON_CELL = 100 };
static int hot;

static int width(void) { return fw * CELL + 2 * MARGIN; }
static int height(void) { return fh * CELL + TOP + BOTTOM; }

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
        char text[100];
        int seconds = (int)((finished - started) / 1000), record = !best[level] || seconds < best[level];
        if (record) {
            best[level] = seconds ? seconds : 1;
            snprintf(text, sizeof(text), "%d %d %d\n", best[0], best[1], best[2]);
            file_write(BEST_FILE, text, strlen(text));
        }
        snprintf(text, sizeof(text), "Mines: you cleared the %s field in %d seconds!%s", LEVELS[level].name, seconds,
                 record ? " Your best time so far." : "");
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
    draw_line(c, cx - 8, cy, cx + 8, cy, 2, C_MINE);
    draw_line(c, cx, cy - 8, cx, cy + 8, 2, C_MINE);
    draw_line(c, cx - 5, cy - 5, cx + 5, cy + 5, 2, C_MINE);
    draw_line(c, cx - 5, cy + 5, cx + 5, cy - 5, 2, C_MINE);
    ui_surface(c, cx - 6, cy - 6, 13, 13, 6, 0x59637A, 0x12151C);
    ui_surface(c, cx - 3, cy - 4, 4, 4, 2, 0xE8EDF5, 0xE8EDF5);
}

static void draw_flag(canvas *c, int x, int y) {
    int px = x + CELL / 2 - 4, py = y + CELL / 2 - 8;
    ui_surface(c, px - 3, py + 14, 10, 3, 1, 0x1B2A3D, 0x1B2A3D); /* its foot */
    ui_surface(c, px + 1, py, 2, 15, 0, 0x1B2A3D, 0x1B2A3D);      /* the pole */
    for (int i = 0; i < 9; i++) {
        int w = i < 5 ? 2 + 2 * i : 2 + 2 * (8 - i);
        ui_box(c, px + 3, py + i, w, 1, 0, C_FLAG, C_FLAG);
    }
}

static void draw_cell(canvas *c, int x, int y) {
    int px = MARGIN + x * CELL, py = TOP + y * CELL, size = CELL;
    int lost = over == -1;
    if (open_[y][x] || (lost && mine[y][x] && !flag[y][x])) {
        unsigned color = x == boom_x && y == boom_y ? ui_theme(0xF7A09A) : ui_theme(0xF6F9FC);
        fill_rect(c, px, py, size, size, color);
        fill_rect(c, px, py, size, 1, UI_RULE);
        fill_rect(c, px, py, 1, size, UI_RULE);
        if (mine[y][x]) {
            draw_mine(c, px, py);
        } else {
            int n = around(x, y);
            char s[2] = {(char)('0' + n), 0};
            if (n) ui_text(c, px + (size - ui_text_width(s, 17, 1)) / 2 + 1, py + (size - 20) / 2, s, 17, 1, ui_theme(NUMBER_COLORS[n]));
        }
        return;
    }
    int lit = hot == ON_CELL + y * MAX_W + x && !over;
    fill_rect(c, px, py, size, size, ui_theme(0xE4ECF5));
    ui_surface(c, px + 1, py + 1, size - 1, size - 1, 3, lit ? 0xD6ECFB : 0xB9D7F1, lit ? 0x8FC6EE : 0x6FA3D6);
    ui_edge(c, px + 1, py + 1, size - 1, size - 1, 3, lit ? 0x3C7FB1 : 0x4F7FB0);
    if (flag[y][x]) {
        draw_flag(c, px, py);
        if (lost && !mine[y][x]) { /* a wrong mark */
            draw_line(c, px + 5, py + 5, px + size - 5, py + size - 5, 2, ui_theme(0x1B2A3D));
            draw_line(c, px + 5, py + size - 5, px + size - 5, py + 5, 2, ui_theme(0x1B2A3D));
        }
    }
}

static int button_x(void) { return width() / 2 - 44; }
static int level_x(int i) { return width() - MARGIN - (3 - i) * 62 + 4; }

static int under(int x, int y) {
    if (y >= 12 && y < 40 && x >= button_x() && x < button_x() + 88) return ON_NEW;
    if (y >= height() - 34 && y < height() - 8)
        for (int i = 0; i < 3; i++)
            if (x >= level_x(i) && x < level_x(i) + 58) return ON_LEVEL + i;
    if (x >= MARGIN && y >= TOP && x < MARGIN + fw * CELL && y < TOP + fh * CELL) return ON_CELL + (y - TOP) / CELL * MAX_W + (x - MARGIN) / CELL;
    return ON_NOTHING;
}

static void draw(void) {
    canvas *c = &win->pixels;
    int W = width(), bottom = height() - BOTTOM;
    ui_surface(c, 0, 0, W, TOP, 0, 0xF8FBFE, 0xDCE7F3);
    ui_surface(c, 0, bottom, W, BOTTOM, 0, 0xF1F5FA, 0xDCE7F3);
    fill_rect(c, 0, TOP, W, bottom - TOP, ui_theme(0xDCE7F3));
    /* The top: mines left, the new-game button, the time. */
    char text[32];
    ui_icon(c, MARGIN, 14, 24, ICON_MINES);
    snprintf(text, sizeof(text), "%d", mines - flags);
    ui_text(c, MARGIN + 30, 15, text, 18, 1, UI_INK);
    u64 end = finished ? finished : uptime_ms();
    int seconds = started ? (int)((end - started) / 1000) : 0;
    snprintf(text, sizeof(text), "%d", seconds > 999 ? 999 : seconds);
    ui_icon(c, W - MARGIN - 24, 14, 24, ICON_CLOCK);
    ui_text(c, W - MARGIN - 30 - ui_text_width(text, 18, 1), 15, text, 18, 1, UI_INK);
    ui_button(c, button_x(), 12, 88, 28, over == 1 ? "You won!" : over == -1 ? "Try again" : "New game", (over ? UI_ON : 0) | (hot == ON_NEW ? UI_LIT : 0));
    for (int y = 0; y < fh; y++)
        for (int x = 0; x < fw; x++) draw_cell(c, x, y);
    ui_edge(c, MARGIN - 1, TOP - 1, fw * CELL + 2, fh * CELL + 2, 0, 0x7F95B0);
    /* The bottom: the best time, and the sizes. */
    static const char *SIZES[3] = {"Small", "Medium", "Large"};
    snprintf(text, sizeof(text), best[level] ? "Best %d s" : "", best[level]);
    ui_text_fit(c, MARGIN, bottom + 15, level_x(0) - MARGIN - 6, text, 12, 0, UI_FAINT);
    for (int i = 0; i < 3; i++) ui_button(c, level_x(i), height() - 34, 58, 26, SIZES[i], (i == level ? UI_ON : 0) | (hot == ON_LEVEL + i ? UI_LIT : 0));
    gui_update(win, 0, 0, W, height());
}

/* The pointer moved: light up what is under it now. */
static void hover(int on) {
    int was = hot;
    hot = on;
    if (on == was) return;
    if ((on < ON_CELL && on != ON_NOTHING) || (was < ON_CELL && was != ON_NOTHING)) {
        draw();
        return;
    }
    for (int i = 0; i < 2; i++) { /* only the two squares */
        int cell = (i ? on : was) - ON_CELL, x = cell % MAX_W, y = cell / MAX_W;
        if (cell < 0 || x >= fw || y >= fh) continue;
        draw_cell(&win->pixels, x, y);
        gui_update(win, MARGIN + x * CELL, TOP + y * CELL, CELL, CELL);
    }
}

static int open_window(void) {
    if (win) gui_window_close(win);
    char title[40];
    snprintf(title, sizeof(title), "Mines - %s", LEVELS[level].name);
    win = gui_window_new(width(), height(), title);
    hot = ON_NOTHING;
    if (win) gui_want_hover(win);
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
    size_t len;
    char *text = read_all(BEST_FILE, &len);
    for (char *p = text; p && *p && *p != '\n';) {
        static int at;
        if (at < 3) best[at++] = atoi(p);
        while (*p && *p != ' ' && *p != '\n') p++;
        while (*p == ' ') p++;
    }
    free(text);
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
        if (m.type == MSG_THEME) draw();
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            int k = m.a;
            if (k == 'q' || k == CTRL('Q') || k == KEY_ESCAPE) break;
            if (k == 'n' || k == 'N' || k == ' ' || k == KEY_F1 + 1) new_game();
            else if (k >= '1' && k <= '3' && !set_level(k - '1')) return 1;
            draw();
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c;
            int on = under(m.a, m.b);
            if (!pressed) {
                hover(on);
                continue;
            }
            hot = on;
            if (on >= ON_CELL) {
                int x = (on - ON_CELL) % MAX_W, y = (on - ON_CELL) / MAX_W;
                if (pressed & MOUSE_RIGHT) toggle_flag(x, y);
                else click(x, y);
            } else if (pressed & MOUSE_LEFT) {
                if (on == ON_NEW) new_game();
                if (on >= ON_LEVEL && !set_level(on - ON_LEVEL)) return 1;
            }
            draw();
        }
    }
    gui_window_close(win);
    return 0;
}
