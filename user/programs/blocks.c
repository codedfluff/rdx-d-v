/* blocks - falling blocks: fill whole rows to clear them.

   Left and Right move the piece, Up turns it (z the other way), Down
   makes it fall faster, space drops it, c keeps it for later (once for
   each piece), p pauses, n starts again. Every ten rows it gets faster.
   The best score is kept. */
#include "gui.h"
#include "ui.h"

#define COLS 10
#define ROWS 20
#define CELL 26
#define PAD 14
#define SIDE_W 150
#define W (2 * PAD + COLS * CELL + SIDE_W)
#define H (2 * PAD + ROWS * CELL)

/* Each piece in a square of `size`, a bit for each cell, row after row. */
static const struct { int size; unsigned cells, color; } PIECES[7] = {
    {4, 0x00F0, 0x35A7DE}, {2, 0x000F, 0xE8B72C}, {3, 0x003A, 0x9A5BD0}, {3, 0x001E, 0x4DB257},
    {3, 0x0033, 0xDB4B45}, {3, 0x0039, 0x3F6FD8}, {3, 0x003C, 0xE6852E}};

static gui_window *win;
static unsigned char board[ROWS][COLS]; /* 0, or the piece's number + 1 */
static int piece, turned, px, py, next[3], kept, kept_now;
static int score, rows_done, best, over, paused;
static int flash_rows[4], flash_count; /* rows being cleared */
static u64 flash_until, fall_at;

/* Is there a cell at (x, y) of the piece, turned a number of quarters? */
static int cell_of(int which, int quarter, int x, int y) {
    int n = PIECES[which].size;
    if (x < 0 || y < 0 || x >= n || y >= n) return 0;
    for (int i = 0; i < (quarter & 3); i++) { /* (look where the cell came from) */
        int was = x;
        x = y;
        y = n - 1 - was;
    }
    return PIECES[which].cells >> (y * n + x) & 1;
}

static int fits(int which, int quarter, int at_x, int at_y) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            if (!cell_of(which, quarter, x, y)) continue;
            int bx = at_x + x, by = at_y + y;
            if (bx < 0 || bx >= COLS || by >= ROWS || (by >= 0 && board[by][bx])) return 0;
        }
    return 1;
}

/* All seven in a random order, then again: no long waits for one. */
static int deal(void) {
    static int bag[7], left;
    static unsigned long long seed;
    if (!seed) seed = time_now() * 1000003 + uptime_ms();
    if (!left)
        for (int i = 0; i < 7; i++) bag[i] = i, left = 7;
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    int k = (int)(seed % (unsigned long long)left), out = bag[k];
    bag[k] = bag[--left];
    return out;
}

static int level(void) { return rows_done / 10 + 1; }

static u64 fall_ms(void) {
    static const int MS[] = {800, 680, 570, 470, 380, 300, 235, 185, 145, 115, 95, 80, 70, 60, 50};
    int l = level() - 1;
    return (u64)MS[l > 14 ? 14 : l];
}

static void enter(int which) {
    piece = which;
    turned = 0;
    px = (COLS - PIECES[which].size) / 2;
    py = which == 0 ? -1 : 0;
    fall_at = uptime_ms() + fall_ms();
    if (fits(piece, turned, px, py)) return;
    over = 1;
    if (score > best) {
        char text[16];
        best = score;
        snprintf(text, sizeof(text), "%d", best);
        gui_setting_set("blocks_best", text);
    }
}

static void next_piece(void) {
    int which = next[0];
    next[0] = next[1];
    next[1] = next[2];
    next[2] = deal();
    kept_now = 0;
    enter(which);
}

static void new_game(void) {
    memset(board, 0, sizeof(board));
    score = rows_done = over = paused = flash_count = 0;
    kept = -1;
    for (int i = 0; i < 3; i++) next[i] = deal();
    next_piece();
}

static void land(void) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (cell_of(piece, turned, x, y) && py + y >= 0) board[py + y][px + x] = (unsigned char)(piece + 1);
    flash_count = 0;
    for (int y = 0; y < ROWS; y++) {
        int full = 1;
        for (int x = 0; x < COLS; x++) full &= board[y][x] != 0;
        if (full) flash_rows[flash_count++] = y;
    }
    if (flash_count) flash_until = uptime_ms() + 180;
    else next_piece();
}

/* The full rows go, and those above come down. */
static void clear_rows(void) {
    static const int POINTS[] = {0, 100, 300, 500, 800};
    for (int i = 0; i < flash_count; i++) {
        memmove(board[1], board[0], (size_t)flash_rows[i] * COLS);
        memset(board[0], 0, COLS);
    }
    score += POINTS[flash_count] * level();
    rows_done += flash_count;
    flash_count = 0;
    next_piece();
}

static void turn(int by) {
    static const int TRY[][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {-1, -1}, {1, -1}, {-2, 0}, {2, 0}}; /* (beside a wall or a block) */
    int to = (turned + by) & 3;
    for (int i = 0; i < 8; i++)
        if (fits(piece, to, px + TRY[i][0], py + TRY[i][1])) {
            turned = to;
            px += TRY[i][0];
            py += TRY[i][1];
            return;
        }
}

static void fall(void) {
    fall_at = uptime_ms() + fall_ms();
    if (fits(piece, turned, px, py + 1)) py++;
    else land();
}

static void key(int k) {
    if (k == 'n') new_game();
    if (over) return;
    if (k == 'p') {
        paused = !paused;
        fall_at = uptime_ms() + fall_ms();
    }
    if (paused || flash_count) return;
    if (k == KEY_LEFT && fits(piece, turned, px - 1, py)) px--;
    if (k == KEY_RIGHT && fits(piece, turned, px + 1, py)) px++;
    if (k == KEY_UP || k == 'x') turn(1);
    if (k == 'z') turn(3);
    if (k == KEY_DOWN) {
        score += fits(piece, turned, px, py + 1);
        fall();
    }
    if (k == ' ') {
        while (fits(piece, turned, px, py + 1)) py++, score += 2;
        land();
    }
    if (k == 'c' && !kept_now) {
        int was = kept;
        kept = piece;
        if (was < 0) next_piece();
        else enter(was);
        kept_now = 1;
    }
}

/* ---------------------------------------------------------------- drawing */

static unsigned shade(unsigned color, int by) { /* by: -100 to 100, darker or lighter */
    unsigned out = 0;
    for (int s = 0; s <= 16; s += 8) {
        int v = (int)(color >> s & 255);
        v += by > 0 ? (255 - v) * by / 100 : v * by / 100;
        out |= (unsigned)v << s;
    }
    return out;
}

static void draw_cell(int x, int y, int size, int which) {
    canvas *c = &win->pixels;
    unsigned color = PIECES[which].color;
    ui_box(c, x + 1, y + 1, size - 2, size - 2, 4, shade(color, 35), shade(color, -15));
    ui_frame(c, x + 1, y + 1, size - 2, size - 2, 4, shade(color, -45));
    ui_box(c, x + 4, y + 3, size - 8, size / 4, 2, 0x90FFFFFF, 0xE0FFFFFF);
}

/* A piece in the middle of a small box. */
static void draw_waiting(int which, int x, int y, int w, int h) {
    int size = 20, n = PIECES[which].size, x0 = 4, x1 = -1, y0 = 4, y1 = -1;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++)
            if (cell_of(which, 0, i, j)) {
                if (i < x0) x0 = i;
                if (i > x1) x1 = i;
                if (j < y0) y0 = j;
                if (j > y1) y1 = j;
            }
    int left = x + (w - (x1 - x0 + 1) * size) / 2, top = y + (h - (y1 - y0 + 1) * size) / 2;
    for (int j = y0; j <= y1; j++)
        for (int i = x0; i <= x1; i++)
            if (cell_of(which, 0, i, j)) draw_cell(left + (i - x0) * size, top + (j - y0) * size, size, which);
}

static void draw_number(int y, const char *label, int value) {
    char text[16];
    int x = 2 * PAD + COLS * CELL;
    snprintf(text, sizeof(text), "%d", value);
    ui_text(&win->pixels, x, y, label, 12, 0, 0x9DB6D3);
    ui_text(&win->pixels, x, y + 15, text, 18, 1, 0xFFFFFF);
}

static void draw(void) {
    canvas *c = &win->pixels;
    int bx = PAD, by = PAD, sx = 2 * PAD + COLS * CELL, sw = SIDE_W - PAD;
    ui_box(c, 0, 0, W, H, 0, 0x24456E, 0x0B1A2E);
    ui_box(c, bx - 2, by - 2, COLS * CELL + 4, ROWS * CELL + 4, 4, 0x0A1422, 0x101F33);
    ui_frame(c, bx - 2, by - 2, COLS * CELL + 4, ROWS * CELL + 4, 4, 0x5C7FA8);
    for (int x = 1; x < COLS; x++) fill_rect(c, bx + x * CELL, by, 1, ROWS * CELL, 0x17283F);
    for (int y = 1; y < ROWS; y++) fill_rect(c, bx, by + y * CELL, COLS * CELL, 1, 0x17283F);
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++)
            if (board[y][x]) draw_cell(bx + x * CELL, by + y * CELL, CELL, board[y][x] - 1);
    if (!over && !flash_count) {
        int ground = py;
        while (fits(piece, turned, px, ground + 1)) ground++;
        for (int pass = 0; pass < 2; pass++) /* where it would land, then the piece */
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++) {
                    int row = (pass ? py : ground) + y;
                    if (!cell_of(piece, turned, x, y) || row < 0) continue;
                    if (pass) draw_cell(bx + (px + x) * CELL, by + row * CELL, CELL, piece);
                    else ui_frame(c, bx + (px + x) * CELL + 2, by + row * CELL + 2, CELL - 4, CELL - 4, 4, 0x40000000 | PIECES[piece].color);
                }
    }
    for (int i = 0; i < flash_count; i++) ui_box(c, bx, by + flash_rows[i] * CELL, COLS * CELL, CELL, 0, 0x20FFFFFF, 0x50FFFFFF);

    ui_text(c, sx, by, "Next", 12, 0, 0x9DB6D3);
    ui_box(c, sx, by + 18, sw, 168, 5, 0xC8000000, 0xC8000000);
    for (int i = 0; i < 3; i++) draw_waiting(next[i], sx, by + 22 + i * 54, sw, 52);
    ui_text(c, sx, by + 198, "Kept (c)", 12, 0, 0x9DB6D3);
    ui_box(c, sx, by + 216, sw, 60, 5, 0xC8000000, 0xC8000000);
    if (kept >= 0) draw_waiting(kept, sx, by + 216, sw, 60);
    draw_number(by + 292, "Score", score);
    draw_number(by + 336, "Rows", rows_done);
    draw_number(by + 380, "Level", level());
    draw_number(by + 424, "Best", best > score ? best : score);
    ui_text(c, sx, H - PAD - 34, "p: pause", 12, 0, 0x9DB6D3);
    ui_text(c, sx, H - PAD - 17, "n: new game", 12, 0, 0x9DB6D3);
    if (over || paused) {
        const char *title = over ? "Game over" : "Paused", *more = over ? "n starts again" : "p goes on";
        int cx = bx + COLS * CELL / 2;
        ui_card(c, cx - 95, by + 200, 190, 84);
        ui_text(c, cx - ui_text_width(title, 20, 1) / 2, by + 216, title, 20, 1, UI_BLUE);
        ui_text(c, cx - ui_text_width(more, UI_SIZE, 0) / 2, by + 250, more, UI_SIZE, 0, UI_INK);
    }
    gui_update(win, 0, 0, W, H);
}

int main(void) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        eprintf("blocks: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new(W, H, "Blocks");
    if (!win) return 1;
    char text[16];
    if (gui_setting("blocks_best", text, sizeof(text)) == 0) best = atoi(text);
    new_game();
    for (;;) {
        draw();
        u64 now = uptime_ms(), until = flash_count ? flash_until : fall_at;
        gui_message m;
        int got = gui_next(&m, over || paused ? -1 : until > now ? (int)(until - now) : 0);
        if (got < 0) break;
        if (got > 0) {
            if (m.type == MSG_CLOSE) break;
            if (m.type == MSG_FOCUS && !m.a && !over) paused = 1; /* (another window: it waits) */
            if (m.type == MSG_KEY) {
                if (m.a == 'q' || m.a == KEY_ESCAPE) break;
                key(m.a);
            }
        }
        if (over || paused) continue;
        now = uptime_ms();
        if (flash_count) {
            if (now >= flash_until) clear_rows();
        } else if (now >= fall_at) {
            fall();
        }
    }
    gui_window_close(win);
    return 0;
}
