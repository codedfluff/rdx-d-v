/* snake - eat, grow, do not bite yourself.

   The arrows (or W A S D) turn; Space stops for a while; N begins anew.
   1, 2 and 3 are how fast it goes. With "Walls" on they hurt; with them off
   it comes out on the other side. The best of each is kept. */
#include "gui.h"
#include "ui.h"

#define CELL 24
#define COLS 26
#define ROWS 20
#define TOP 44
#define W (COLS * CELL)
#define H (TOP + ROWS * CELL)

static gui_window *win;
static struct { signed char x, y; } body[COLS * ROWS + 1], food, extra;
static int length, dx, dy, turns[3][2], turn_count, state, score, eaten, extra_left; /* state: 0 waits, 1 goes, 2 stopped, 3 over, 4 won */
static int speed = 1, walls = 1, best[6], hot = -1;
static const int STEP_MS[3] = {150, 105, 70};

static int on_body(int x, int y, int from) { for (int i = from; i < length; i++) if (body[i].x == x && body[i].y == y) return 1; return 0; }
static int find_place(signed char *x, signed char *y) {
    if (length >= COLS * ROWS - 1) return 0;
    for (;;) {
        unsigned r;
        getrandom(&r, sizeof(r));
        int cx = (int)(r % COLS), cy = (int)(r / COLS % ROWS);
        if (on_body(cx, cy, 0) || (cx == food.x && cy == food.y)) continue;
        *x = (signed char)cx, *y = (signed char)cy;
        return 1;
    }
}
static void new_game(void) {
    length = 4, dx = 1, dy = 0, turn_count = score = eaten = extra_left = state = 0;
    for (int i = 0; i < length; i++) body[i].x = (signed char)(COLS / 2 - i), body[i].y = ROWS / 2;
    food.x = food.y = -1;
    find_place(&food.x, &food.y);
}
static void save(void) {
    char s[100];
    snprintf(s, sizeof(s), "%d %d %d %d %d %d %d %d", speed, walls, best[0], best[1], best[2], best[3], best[4], best[5]);
    gui_setting_set("snake", s);
}
static void finish(int how) {
    int *b = &best[speed + 3 * walls];
    state = how;
    if (score > *b) *b = score;
    save();
}
static void step(void) {
    if (turn_count) {
        if (turns[0][0] != -dx || turns[0][1] != -dy) dx = turns[0][0], dy = turns[0][1];
        turn_count--, memmove(turns[0], turns[1], sizeof(turns) - sizeof(turns[0]));
    }
    int x = body[0].x + dx, y = body[0].y + dy;
    if (walls && (x < 0 || y < 0 || x >= COLS || y >= ROWS)) { finish(3); return; }
    x = (x + COLS) % COLS, y = (y + ROWS) % ROWS;
    int ate = x == food.x && y == food.y;
    if (!ate) length--; /* (its end goes on, too: one may follow it) */
    if (on_body(x, y, 0)) { length += !ate; finish(3); return; }
    memmove(&body[1], &body[0], sizeof(body[0]) * (size_t)length);
    body[0].x = (signed char)x, body[0].y = (signed char)y, length++;
    if (ate) {
        score += 10 * (speed + 1);
        if (!find_place(&food.x, &food.y)) { finish(4); return; }
        if (++eaten % 6 == 0) extra_left = find_place(&extra.x, &extra.y) ? 45 : 0;
    }
    if (extra_left) {
        extra_left--;
        if (x == extra.x && y == extra.y) score += (extra_left + 5) * (speed + 1), extra_left = 0;
    }
}
static void turn(int x, int y) {
    if (state == 0) state = 1;
    if (state == 2) state = 1;
    int was_x = turn_count ? turns[turn_count - 1][0] : dx, was_y = turn_count ? turns[turn_count - 1][1] : dy;
    if (state != 1 || turn_count > 2 || (x == was_x && y == was_y) || (x == -was_x && y == -was_y)) return;
    turns[turn_count][0] = x, turns[turn_count++][1] = y;
}

static const struct { const char *label; int x, w; } BUTTONS[] = {{"New", 8, 46}, {"Slow", 66, 50}, {"Usual", 119, 54}, {"Fast", 176, 50}, {"Walls", 238, 56}};
static void draw(void) {
    canvas *c = &win->pixels;
    char s[80];
    ui_toolbar(c, 0, 0, W, TOP);
    for (int i = 0; i < 5; i++) ui_button(c, BUTTONS[i].x, 8, BUTTONS[i].w, 28, BUTTONS[i].label, (hot == i ? UI_LIT : 0) | ((i && i < 4 && speed == i - 1) || (i == 4 && walls) ? UI_ON : 0));
    snprintf(s, sizeof(s), "%d     Best: %d", score, best[speed + 3 * walls]);
    ui_text(c, W - 14 - ui_text_width(s, 16, 1), 12, s, 16, 1, UI_INK);
    for (int y = 0; y < ROWS; y++) for (int x = 0; x < COLS; x++) { unsigned g = (x + y) & 1 ? 0x24523A : 0x285A40; fill_rect(c, x * CELL, TOP + y * CELL, CELL, CELL, g); }
    if (walls) for (int i = 0; i < 3; i++) ui_frame(c, i, TOP + i, W - 2 * i, H - TOP - 2 * i, 0, 0xC8703C);
    ui_box(c, food.x * CELL + 3, TOP + food.y * CELL + 4, CELL - 6, CELL - 6, 9, 0xF47A68, 0xC22E22);
    ui_box(c, food.x * CELL + CELL / 2, TOP + food.y * CELL + 1, 3, 5, 1, 0x7ACB5C, 0x7ACB5C);
    if (extra_left && (extra_left > 12 || extra_left & 1)) ui_box(c, extra.x * CELL + 1, TOP + extra.y * CELL + 1, CELL - 2, CELL - 2, 11, 0xFFE27A, 0xE8A81E);
    for (int i = length - 1; i >= 0; i--) {
        int x = body[i].x * CELL, y = TOP + body[i].y * CELL;
        unsigned a = state == 3 ? 0xA9B0A6 : i ? 0x9BE07A : 0xC4F5A6, b = state == 3 ? 0x7D867A : i ? 0x5DB54E : 0x7BD062;
        ui_box(c, x + 2, y + 2, CELL - 4, CELL - 4, 7, a, b);
        if (i) { /* joined with the one before it */
            int nx = body[i - 1].x - body[i].x, ny = body[i - 1].y - body[i].y;
            if (nx * nx + ny * ny == 1) ui_box(c, x + (nx < 0 ? -6 : nx > 0 ? CELL - 6 : 5), y + (ny < 0 ? -6 : ny > 0 ? CELL - 6 : 5), nx ? 12 : CELL - 10, ny ? 12 : CELL - 10, 2, a, b);
        }
    }
    int ex = body[0].x * CELL + CELL / 2, ey = TOP + body[0].y * CELL + CELL / 2;
    for (int i = -1; i <= 1; i += 2) ui_box(c, ex + dx * 3 + dy * 4 * i - 2, ey + dy * 3 + dx * 4 * i - 2, 5, 5, 2, 0x10261A, 0x10261A);
    const char *title = state == 0 ? "Snake" : state == 2 ? "Stopped" : state == 3 ? "Ouch!" : state == 4 ? "It is everywhere: you won!" : NULL;
    if (title) {
        const char *say = state == 0 ? "An arrow key starts it" : state == 2 ? "Space goes on" : "Space or N begins again";
        ui_card(c, W / 2 - 150, H / 2 - 70, 300, 96);
        ui_text(c, (W - ui_text_width(title, 22, 1)) / 2, H / 2 - 56, title, 22, 1, UI_BLUE);
        ui_text(c, (W - ui_text_width(say, UI_SIZE, 0)) / 2, H / 2 - 14, say, UI_SIZE, 0, UI_INK);
    }
    gui_update(win, 0, 0, W, H);
}
static void does(int i) {
    if (i == 0) new_game();
    else if (i < 4) speed = i - 1, new_game();
    else walls = !walls, new_game();
    save();
}

int main(void) {
    GUI_PROGRAM();
    win = gui_window_new(W, H, "Snake");
    if (!win) { eprintf("snake: the desktop is not running\n"); return 1; }
    gui_want_hover(win);
    char s[100];
    if (gui_setting("snake", s, sizeof(s)) == 0) {
        int v[8] = {1, 1}, k = 0;
        for (char *p = s; *p && k < 8;) { v[k++] = atoi(p); while (*p && *p != ' ') p++; while (*p == ' ') p++; }
        speed = v[0] < 0 || v[0] > 2 ? 1 : v[0], walls = v[1] != 0;
        for (int i = 0; i < 6; i++) best[i] = v[2 + i];
    }
    new_game(), draw();
    int buttons = 0;
    u64 next = 0;
    gui_message m;
    for (;;) {
        u64 now = uptime_ms();
        int got = gui_next(&m, state == 1 ? next > now ? (int)(next - now) : 0 : -1), was = state;
        if (got < 0) break;
        if (got) {
            if (m.type == MSG_CLOSE) break;
            if (m.type == MSG_FOCUS && !m.a && state == 1) state = 2;
            if (m.type == MSG_KEY) {
                int k = m.a | (m.a < 128 && m.a >= 'A' && m.a <= 'Z' ? 32 : 0);
                if (k == KEY_LEFT || k == 'a') turn(-1, 0);
                else if (k == KEY_RIGHT || k == 'd') turn(1, 0);
                else if (k == KEY_UP || k == 'w') turn(0, -1);
                else if (k == KEY_DOWN || k == 's') turn(0, 1);
                else if (k == 'n') new_game();
                else if (k >= '1' && k <= '3') does(k - '0');
                else if (k == ' ' || k == 'p') { if (state >= 3) new_game(); else state = state == 1 ? 2 : 1; }
            }
            if (m.type == MSG_MOUSE) {
                int pressed = m.c & ~buttons & MOUSE_LEFT, before = hot;
                buttons = m.c, hot = -1;
                for (int i = 0; i < 5; i++) if (m.b >= 8 && m.b < 36 && m.a >= BUTTONS[i].x && m.a < BUTTONS[i].x + BUTTONS[i].w) hot = i;
                if (pressed && hot >= 0) does(hot);
                else if (before == hot) continue;
            }
        }
        now = uptime_ms();
        if (state == 1 && was != 1) next = now + (u64)STEP_MS[speed];
        if (state == 1 && now >= next) {
            step();
            next += (u64)STEP_MS[speed];
            if (next < now) next = now + (u64)STEP_MS[speed]; /* (it was held up: no hurry after that) */
        } else if (!got) continue;
        draw();
    }
    save(), gui_window_close(win);
    return 0;
}
