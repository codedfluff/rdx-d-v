/* chess - against the computer or somebody beside you.

     chess                      the window
     chess --count DEPTH [FEN]  how many ways there are to play so many half moves
     chess --best SECONDS FEN   the best move it finds

   Click a piece and where it goes, or drag it. Ctrl+Z takes back, F flips
   the board, H shows a good move, N begins anew. Ctrl+C copies the game as
   text (PGN), Ctrl+Shift+C only the position (FEN); Ctrl+V reads either.
   The game is there again the next time. */
#include "chess.h"
#include "gui.h"
#include "ui.h"

#define CELL 64
#define LEFT 28
#define TOP 48
#define SIDE (LEFT + 8 * CELL + 18)
#define W (SIDE + 226)
#define H (TOP + 8 * CELL + 34)
#define PLIES 2000

static gui_window *win;
static ChessBoard board[PLIES + 1]; /* after so many half moves */
static ChessMove moves[PLIES];
static char written[PLIES][12];
static int count, shown;            /* shown: which position is looked at (count: the last one) */
static int level = 3, human = 0, flipped; /* human: 0 white, 1 black, 2 both */
static int from = -1, held = -1, held_x, held_y, hot = -1, scrolled;
static ChessMove asking;            /* a pawn is at the end: into what? (from != to: yes) */
static ChessMove hint;
static char said[120];

static const struct { const char *name; int depth, ms, luck; } LEVELS[6] = {{"Beginner", 1, 200, 120}, {"Easy", 2, 300, 50}, {"Medium", 3, 600, 15}, {"Good", 6, 1200, 0}, {"Strong", 30, 2500, 0}, {"Very strong", 40, 8000, 0}};

/* The computer thinks in a thread of its own. */
static volatile int thinking, stop, done; /* thinking: 1 a move, 2 a hint */
static ChessAnswer answer;
static int think_thread, think_for;
static ChessBoard think_board;
static u64 think_past[PLIES];

static void think(void *arg) {
    (void)arg;
    int l = thinking == 2 ? 4 : level;
    chess_think(&think_board, think_past, think_for, LEVELS[l].depth, LEVELS[l].ms, &stop, &answer);
    if (thinking == 1 && LEVELS[l].luck) { /* not always the best one: one that is not much worse */
        ChessMove m[CHESS_MOVES];
        int n = chess_moves(&think_board, m), best = -100000;
        for (int i = 0; i < n && !stop; i++) {
            ChessBoard c = think_board;
            ChessAnswer a;
            unsigned r;
            chess_do(&c, m[i]);
            int score = !chess_think(&c, think_past, think_for, LEVELS[l].depth > 1 ? LEVELS[l].depth - 1 : 1, 200, &stop, &a) ? chess_check(&c) ? 30000 : 0 : -a.score;
            getrandom(&r, sizeof(r)), score += (int)(r % (unsigned)LEVELS[l].luck);
            if (score > best) best = score, answer.move = m[i];
        }
    }
    done = 1;
    thread_exit();
}
static void think_end(void) { /* whatever it was: no longer wanted */
    if (!thinking) return;
    stop = 1, thread_join(think_thread), thinking = done = stop = 0;
}
static void think_begin(int what) {
    think_end();
    think_board = board[count], think_for = count;
    for (int i = 0; i < count; i++) think_past[i] = board[i].key;
    thinking = what;
    if ((think_thread = thread_create(think, NULL)) < 0) thinking = 0, snprintf(said, sizeof(said), "There is no thread to think with.");
}

/* ---------------------------------------------------------------- the game */

/* Why it is over, or NULL. */
static const char *over(void) {
    ChessMove m[CHESS_MOVES];
    const ChessBoard *b = &board[count];
    if (!chess_moves(b, m)) return !chess_check(b) ? "Stalemate: a draw" : b->black ? "Checkmate: white wins" : "Checkmate: black wins";
    if (b->quiet >= 100) return "50 moves with nothing new: a draw";
    if (chess_too_few(b)) return "Nobody can win any more: a draw";
    int times = 0;
    for (int i = count; i >= 0 && i >= count - b->quiet; i--) times += board[i].key == b->key;
    if (times >= 3) return "Three times the same: a draw";
    return count >= PLIES ? "The game is too long to go on" : NULL;
}
static int computers_turn(void) { return human != 2 && board[count].black != human && !over(); }

static int text_of_game(char *o, int max) { /* PGN */
    const char *end = over();
    const char *result = !end ? "*" : strstr(end, "white wins") ? "1-0" : strstr(end, "black wins") ? "0-1" : "1/2-1/2";
    char fen[100], first[100];
    ChessBoard usual;
    chess_start(&usual), chess_to_fen(&usual, first), chess_to_fen(&board[0], fen);
    int n = snprintf(o, (size_t)max, "[Event \"RDX\"]\n[White \"%s\"]\n[Black \"%s\"]\n[Result \"%s\"]\n", human == 1 ? "RDX" : "?", human == 0 ? "RDX" : "?", result), line = 0;
    if (strcmp(fen, first)) n += snprintf(o + n, (size_t)(max - n), "[SetUp \"1\"]\n[FEN \"%s\"]\n", fen);
    o[n++] = '\n';
    for (int i = 0; i < count && n < max - 40; i++) {
        char t[24];
        int k = !board[i].black ? snprintf(t, sizeof(t), "%d. %s", board[i].number, written[i]) : i == 0 ? snprintf(t, sizeof(t), "%d... %s", board[i].number, written[i]) : snprintf(t, sizeof(t), "%s", written[i]);
        if (line + k > 76) o[n++] = '\n', line = 0;
        else if (line) o[n++] = ' ', line++;
        memcpy(o + n, t, (size_t)k), n += k, line += k;
    }
    return n + snprintf(o + n, (size_t)(max - n), "%s%s\n", line ? " " : "", result);
}
static void save(void) {
    char *t = malloc(40000), s[20];
    if (!t) return;
    int n = text_of_game(t, 40000);
    file_write(home_path("chess.pgn"), t, (size_t)n), free(t);
    snprintf(s, sizeof(s), "%d %d %d", level, human, flipped), gui_setting_set("chess", s);
}

static void clear_marks(void) { from = held = -1, asking.from = asking.to = 0, hint.from = hint.to = 0, scrolled = 0; }
static void play(ChessMove m) {
    if (count >= PLIES) return;
    chess_write(&board[count], m, written[count]);
    moves[count] = m, board[count + 1] = board[count], chess_do(&board[count + 1], m);
    shown = ++count, clear_marks(), said[0] = 0;
}
static void go_on(void) { /* after a move or anything else changed */
    save();
    if (computers_turn()) think_begin(1);
}
static void new_game(void) {
    think_end(), clear_marks();
    chess_start(&board[0]), count = shown = 0, said[0] = 0;
    flipped = human == 1;
    go_on();
}
static void take_back(void) {
    think_end(), clear_marks(), said[0] = 0;
    if (count) count--;
    if (human != 2) while (count && board[count].black != human) count--;
    shown = count;
    go_on();
}

/* A game as PGN, or a position as FEN. 1 if it was one. */
static int read_game(const char *t) {
    static ChessBoard was[PLIES + 1];
    ChessBoard first;
    ChessMove m;
    int n = 0, had = count;
    char fen[128];
    if (chess_from_fen(&first, t) == 0) { think_end(), clear_marks(), board[0] = first, count = shown = 0; return 1; }
    chess_start(&first);
    const char *f = strstr(t, "[FEN \"");
    if (f) {
        int k = 0;
        for (f += 6; *f && *f != '"' && k < 127; f++) fen[k++] = *f;
        fen[k] = 0;
        if (chess_from_fen(&first, fen) != 0) return 0;
    }
    static ChessMove read[PLIES];
    was[0] = first;
    for (int deep = 0; *t && n < PLIES;) {
        if (*t == '[' && !deep) { while (*t && *t != '\n') t++; continue; }
        if (*t == '{') { while (*t && *t != '}') t++; if (*t) t++; continue; }
        if (*t == ';') { while (*t && *t != '\n') t++; continue; }
        if (*t == '(') deep++;
        if (*t == ')' && deep) deep--;
        if (deep || (unsigned char)*t <= ' ' || *t == ')' || *t == '.') { t++; continue; }
        char word[12];
        int k = 0;
        while ((unsigned char)*t > ' ' && !strchr(".(){;", *t)) { if (k < 11) word[k++] = *t; t++; }
        word[k] = 0;
        if (*t == '.' || word[0] == '$' || !strcmp(word, "*") || !strcmp(word, "1-0") || !strcmp(word, "0-1") || !strcmp(word, "1/2-1/2")) continue;
        if (!chess_read(&was[n], word, &m)) { if (!n) return 0; break; }
        read[n] = m, was[n + 1] = was[n], chess_do(&was[n + 1], m), n++;
    }
    (void)had;
    if (!n && !f) return 0;
    think_end(), clear_marks(), board[0] = first, count = shown = 0;
    for (int i = 0; i < n; i++) play(read[i]);
    return 1;
}

/* ---------------------------------------------------------------- drawing */

static int square_x(int s) { return LEFT + (flipped ? 7 - (s & 7) : s & 7) * CELL; }
static int square_y(int s) { return TOP + (flipped ? s >> 3 : 7 - (s >> 3)) * CELL; }
static int square_at(int x, int y) {
    if (x < LEFT || y < TOP || x >= LEFT + 8 * CELL || y >= TOP + 8 * CELL) return -1;
    int c = (x - LEFT) / CELL, r = 7 - (y - TOP) / CELL;
    return flipped ? (7 - r) * 8 + 7 - c : r * 8 + c;
}

static void draw_piece(canvas *c, int x, int y, int piece, int size) { /* the middle of its square */
    char full[4], line[4];
    static const int SIGN[7] = {0, 5, 4, 3, 2, 1, 0}; /* (king, queen, rook, bishop, knight, pawn) */
    int kind = SIGN[piece & 7], black = piece >> 3;
    full[utf8_put(full, 0x265Au + (unsigned)kind)] = 0, line[utf8_put(line, 0x2654u + (unsigned)kind)] = 0;
    int base = y + size * 37 / 100, left = x - size * 42 / 100;
    if (black) {
        for (int i = 0; i < 4; i++) ui_letters(c, left + (i & 1 ? 1 : -1), base + (i & 2 ? 1 : -1), full, 3, 3, size * 64, 0xE8EDF3);
        ui_letters(c, left, base, full, 3, 3, size * 64, 0x23272E);
    } else {
        ui_letters(c, left + 1, base + 2, full, 3, 3, size * 64, 0x9A8A70); /* its shadow */
        ui_letters(c, left, base, full, 3, 3, size * 64, 0xFDFCF8);
        ui_letters(c, left, base, line, 3, 3, size * 64, 0x23272E);
    }
}

enum { B_NEW = 100, B_BACK, B_HINT, B_FLIP, B_LEVEL, B_WHO, B_FIRST, B_BEFORE, B_NEXT, B_LAST, B_ASK = 200, B_MOVE = 1000 };
static struct { short x, y, w, h; int id; } spots[2100];
static int spot_count;
static void spot(int x, int y, int w, int h, int id) {
    if (spot_count < 2100) spots[spot_count].x = (short)x, spots[spot_count].y = (short)y, spots[spot_count].w = (short)w, spots[spot_count].h = (short)h, spots[spot_count++].id = id;
}
static int button(int x, int y, int w, int id, const char *label, int state) {
    ui_button(&win->pixels, x, y, w, 28, label, state | (hot == id && !(state & UI_OFF) ? UI_LIT : 0));
    if (!(state & UI_OFF)) spot(x, y, w, 28, id);
    return x + w + 4;
}

static void draw(void) {
    canvas *c = &win->pixels;
    const ChessBoard *b = &board[shown];
    ChessMove all[CHESS_MOVES];
    char t[60];
    const char *end = over();
    int n = chess_moves(b, all), x = 8;
    spot_count = 0;
    ui_box(c, 0, 0, W, H, 0, UI_PANEL, UI_PANEL);
    ui_toolbar(c, 0, 0, W, 40);
    x = button(x, 6, 84, B_NEW, "New game", 0);
    x = button(x, 6, 80, B_BACK, "Take back", count ? 0 : UI_OFF);
    x = button(x, 6, 50, B_HINT, "Hint", end || computers_turn() ? UI_OFF : thinking == 2 ? UI_ON : 0);
    x = button(x, 6, 50, B_FLIP, "Turn", 0) + 8;
    snprintf(t, sizeof(t), "%s \xE2\x96\xBE", human == 0 ? "You are white" : human == 1 ? "You are black" : "Two people");
    x = button(x, 6, 128, B_WHO, t, 0);
    snprintf(t, sizeof(t), "%s \xE2\x96\xBE", LEVELS[level].name);
    x = button(x, 6, 110, B_LEVEL, t, human == 2 ? UI_OFF : 0);
    /* the board */
    ui_shadow(c, LEFT, TOP, 8 * CELL, 8 * CELL, 5, 60);
    for (int s = 0; s < 64; s++) {
        int px = square_x(s), py = square_y(s), light = ((s >> 3) + (s & 7)) & 1;
        unsigned color = light ? 0xF0DFC0 : 0xB58A63;
        if (shown && (moves[shown - 1].from == s || moves[shown - 1].to == s)) color = light ? 0xE9E08C : 0xC2B04E;
        if (hint.from != hint.to && (hint.from == s || hint.to == s)) color = light ? 0xA9D3F2 : 0x5C9ACB;
        if (s == from) color = 0x8DBB6A;
        if (b->king[b->black] == s && chess_check(b)) color = 0xE2705F;
        ui_box(c, px, py, CELL, CELL, 0, color, color);
        for (int i = 0; from >= 0 && i < n; i++) if (all[i].from == from && all[i].to == s) {
            if (b->at[s]) ui_frame(c, px + 2, py + 2, CELL - 4, CELL - 4, 6, 0x4E8A2C), ui_frame(c, px + 3, py + 3, CELL - 6, CELL - 6, 5, 0x4E8A2C);
            else ui_box(c, px + CELL / 2 - 8, py + CELL / 2 - 8, 17, 17, 8, 0x5E9A3A, 0x5E9A3A);
            break;
        }
        if (b->at[s] && s != held) draw_piece(c, px + CELL / 2, py + CELL / 2, b->at[s], 54);
    }
    for (int i = 0; i < 8; i++) {
        t[0] = (char)('a' + (flipped ? 7 - i : i)), t[1] = 0;
        ui_text(c, LEFT + i * CELL + CELL / 2 - 4, TOP + 8 * CELL + 5, t, 12, 0, UI_FAINT);
        t[0] = (char)('8' - (flipped ? 7 - i : i));
        ui_text(c, 12, TOP + i * CELL + CELL / 2 - 8, t, 12, 0, UI_FAINT);
    }
    if (held >= 0) draw_piece(c, held_x, held_y, b->at[held], 60);
    if (asking.from != asking.to) { /* what the pawn becomes */
        static const unsigned char INTO[4] = {CHESS_QUEEN, CHESS_ROOK, CHESS_BISHOP, CHESS_KNIGHT};
        int px = LEFT + 2 * CELL, py = TOP + 3 * CELL + CELL / 2;
        ui_card(c, px - 10, py - 10, 4 * CELL + 20, CELL + 20);
        for (int i = 0; i < 4; i++) {
            if (hot == B_ASK + INTO[i]) ui_pick(c, px + i * CELL, py, CELL, CELL, 1);
            draw_piece(c, px + i * CELL + CELL / 2, py + CELL / 2, INTO[i] | (b->black ? CHESS_BLACK : 0), 54);
            spot(px + i * CELL, py, CELL, CELL, B_ASK + INTO[i]);
        }
    }
    /* beside it: who is to move, what was taken, the moves */
    int y = TOP;
    const char *now = shown < count ? "An earlier position" : end ? end : thinking == 1 ? "RDX is thinking..." : board[count].black ? "Black to move" : "White to move";
    ui_paragraph(c, SIDE, y, 208, now, UI_SIZE, end && shown == count ? UI_BLUE : UI_INK), y += 36;
    static const int VALUE[7] = {0, 1, 3, 3, 5, 9, 0};
    int left[16] = {0}, worth = 0;
    for (int s = 0; s < 64; s++) left[b->at[s]]++, worth += b->at[s] & 8 ? -VALUE[b->at[s] & 7] : VALUE[b->at[s] & 7];
    for (int side = 0; side < 2; side++) { /* what each has taken */
        static const int FIRST[7] = {0, 8, 2, 2, 2, 1, 1};
        int px = SIDE, lost = side ? 0 : 8;
        for (int k = CHESS_QUEEN; k >= CHESS_PAWN; k--) for (int i = left[lost | k]; i < FIRST[k]; i++) draw_piece(c, px + 8, y + 9, lost | k, 20), px += k == CHESS_PAWN ? 10 : 14;
        int more = side ? -worth : worth;
        if (more > 0) snprintf(t, sizeof(t), "+%d", more), ui_text(c, px + 8, y + 1, t, 12, 0, UI_FAINT);
        y += 22;
    }
    y += 6;
    int rows = (H - 76 - y) / 20, all_rows = (count + (board[0].black ? 1 : 0) + 1) / 2, first = all_rows > rows ? all_rows - rows - scrolled : 0;
    if (first < 0) first = 0, scrolled = all_rows > rows ? all_rows - rows : 0;
    ui_surface(c, SIDE, y, 208, rows * 20 + 8, 3, 0xFFFFFF, 0xFFFFFF), ui_edge(c, SIDE, y, 208, rows * 20 + 8, 3, 0xB3C0CF);
    for (int r = first; r < all_rows && r < first + rows; r++) {
        int py = y + 5 + (r - first) * 20;
        snprintf(t, sizeof(t), "%d.", board[0].number + r);
        ui_text(c, SIDE + 8, py, t, 12, 0, UI_FAINT);
        for (int side = 0; side < 2; side++) {
            int i = r * 2 + side - (board[0].black ? 1 : 0), px = SIDE + 44 + side * 80;
            if (i < 0 || i >= count) continue;
            if (shown == i + 1) ui_pick(c, px - 4, py - 2, 76, 20, 1);
            ui_text(c, px, py, written[i], UI_SIZE, 0, UI_INK), spot(px - 4, py - 2, 76, 20, B_MOVE + i);
        }
    }
    y = H - 62;
    x = button(SIDE, y, 49, B_FIRST, "|<", shown ? 0 : UI_OFF), x = button(x, y, 49, B_BEFORE, "<", shown ? 0 : UI_OFF);
    x = button(x, y, 49, B_NEXT, ">", shown < count ? 0 : UI_OFF), button(x, y, 49, B_LAST, ">|", shown < count ? 0 : UI_OFF);
    ui_text_fit(c, SIDE, H - 26, 210, said, 12, 0, UI_FAINT);
    gui_update(win, 0, 0, W, H);
}

/* ---------------------------------------------------------------- what the person does */

static void try_move(int a, int z) {
    ChessMove all[CHESS_MOVES];
    int n = chess_moves(&board[count], all);
    from = -1;
    for (int i = 0; i < n; i++)
        if (all[i].from == a && all[i].to == z) {
            if (all[i].becomes) { asking = all[i]; return; }
            think_end(), play(all[i]), go_on();
            return;
        }
}
static int mine(int s) { const ChessBoard *b = &board[count]; return shown == count && !over() && !computers_turn() && s >= 0 && b->at[s] && (b->at[s] >> 3) == b->black; }

static void copy(int position) {
    char *t = malloc(40000);
    if (!t) return;
    if (position) chess_to_fen(&board[shown], t);
    gui_clipboard_set(t, position ? (int)strlen(t) : text_of_game(t, 40000));
    snprintf(said, sizeof(said), position ? "The position is on the clipboard." : "The game is on the clipboard.");
    free(t);
}
static void paste(void) {
    char *t = malloc(40000);
    int n = t ? gui_clipboard_get(t, 40000) : 0;
    if (n > 0 && read_game(t)) { snprintf(said, sizeof(said), "This is from the clipboard."), go_on(); }
    else snprintf(said, sizeof(said), "There is no game on the clipboard.");
    free(t);
}

static void does(int id) {
    if (id >= B_MOVE) { shown = id - B_MOVE + 1, from = -1; return; }
    if (id > B_ASK) { ChessMove m = asking; m.becomes = (unsigned char)(id - B_ASK); think_end(), play(m), go_on(); return; }
    if (id != B_HINT) asking.from = asking.to = 0;
    switch (id) {
    case B_NEW: new_game(); break;
    case B_BACK: take_back(); break;
    case B_HINT: if (!over() && !computers_turn()) shown = count, think_begin(2); break;
    case B_FLIP: flipped = !flipped, save(); break;
    case B_FIRST: shown = 0, from = -1; break;
    case B_BEFORE: if (shown) shown--; from = -1; break;
    case B_NEXT: if (shown < count) shown++; from = -1; break;
    case B_LAST: shown = count, from = -1; break;
    case B_LEVEL: {
        gui_menu_item items[6];
        for (int i = 0; i < 6; i++) items[i] = (gui_menu_item){.label = LEVELS[i].name};
        int k = gui_menu(win, 422, 34, items, 6);
        if (k >= 0) { think_end(), level = k, go_on(); }
        break;
    }
    case B_WHO: {
        static const gui_menu_item items[] = {{.label = "You are white"}, {.label = "You are black"}, {.label = "Two people"}};
        int k = gui_menu(win, 290, 34, items, 3);
        if (k >= 0) { think_end(), human = k, clear_marks(); if (k < 2) flipped = k; go_on(); }
        break;
    }
    default: break;
    }
}

static int in_terminal(int argc, char **argv) {
    ChessBoard b;
    char t[200] = "";
    int count_it = !strcmp(argv[1], "--count"), at = 3;
    if ((!count_it && strcmp(argv[1], "--best")) || argc < (count_it ? 3 : 4)) { eprintf("usage: chess, chess --count DEPTH [FEN], chess --best SECONDS FEN\n"); return 2; }
    for (; at < argc && strlen(t) + strlen(argv[at]) + 2 < sizeof(t); at++) { if (t[0]) strcat(t, " "); strcat(t, argv[at]); }
    if (!t[0]) chess_start(&b);
    else if (chess_from_fen(&b, t) != 0) { eprintf("chess: this is no position: %s\n", t); return 1; }
    int n = atoi(argv[2]);
    if (count_it) { printf("%llu\n", (unsigned long long)chess_count(&b, n < 0 ? 0 : n > 9 ? 9 : n)); return 0; }
    ChessAnswer a;
    if (!chess_think(&b, NULL, 0, 50, (n < 1 ? 1 : n > 3600 ? 3600 : n) * 1000, NULL, &a)) { printf("The game is over.\n"); return 0; }
    chess_write(&b, a.move, t);
    if (a.score > 29000) printf("%s (mate in %d)\n", t, (30000 - a.score + 1) / 2);
    else printf("%s (%s%d.%02d, %d half moves deep)\n", t, a.score < 0 ? "-" : "+", (a.score < 0 ? -a.score : a.score) / 100, (a.score < 0 ? -a.score : a.score) % 100, a.depth);
    return 0;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (argc > 1 && argv[1][0] == '-') return in_terminal(argc, argv);
    win = gui_window_new(W, H, "Chess");
    if (!win) { eprintf("chess: the desktop is not running\n"); return 1; }
    gui_want_hover(win);
    char s[20];
    if (gui_setting("chess", s, sizeof(s)) == 0 && strlen(s) >= 5) level = s[0] - '0', human = s[2] - '0', flipped = s[4] == '1';
    if (level < 0 || level > 5) level = 3;
    if (human < 0 || human > 2) human = 0;
    chess_start(&board[0]);
    size_t len;
    char *t = read_all(home_path("chess.pgn"), &len);
    if (t && read_game(t) && over()) chess_start(&board[0]), count = shown = 0;
    free(t);
    go_on(), draw();
    int buttons = 0, moved = 0;
    gui_message m;
    for (;;) {
        int got = gui_next(&m, thinking ? 30 : -1);
        if (got < 0) break;
        if (thinking && done) {
            int what = thinking;
            thread_join(think_thread), thinking = done = 0;
            if (what == 1) play(answer.move), go_on();
            else hint = answer.move;
            draw();
        }
        if (!got) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            int k = m.a;
            if (k == 'n' || k == 'N' || k == KEY_F1 + 1) does(B_NEW);
            else if (k == 26 || k == '\b') does(B_BACK);
            else if (k == 'h' || k == 'H') does(B_HINT);
            else if (k == 'f' || k == 'F') does(B_FLIP);
            else if (k == KEY_LEFT) does(B_BEFORE);
            else if (k == KEY_RIGHT) does(B_NEXT);
            else if (k == KEY_HOME) does(B_FIRST);
            else if (k == KEY_END) does(B_LAST);
            else if (k == 3) copy(m.d & MOD_SHIFT);
            else if (k == 22) paste();
            else if (k == KEY_ESCAPE) from = -1, asking.from = asking.to = 0;
        } else if (m.type == MSG_WHEEL) scrolled = scrolled - m.c < 0 ? 0 : scrolled - m.c;
        else if (m.type == MSG_MOUSE) {
            int down = m.c & ~buttons & MOUSE_LEFT, up = buttons & ~m.c & MOUSE_LEFT, was = hot, sq = square_at(m.a, m.b);
            buttons = m.c, hot = -1;
            for (int i = 0; i < spot_count; i++) if (m.a >= spots[i].x && m.b >= spots[i].y && m.a < spots[i].x + spots[i].w && m.b < spots[i].y + spots[i].h) hot = spots[i].id;
            if (down && hot >= 0) does(hot);
            else if (down && asking.from != asking.to) asking.from = asking.to = 0;
            else if (down && sq >= 0) {
                if (mine(sq)) { moved = from == sq; from = held = sq, held_x = m.a, held_y = m.b; }
                else if (from >= 0) try_move(from, sq);
                else if (shown != count) shown = count;
            } else if (up && held >= 0) {
                int a = held;
                held = -1;
                if (sq >= 0 && sq != a) try_move(a, sq);
                else if (moved) from = -1; /* (clicked a second time) */
            } else if (held >= 0 && (m.c & MOUSE_LEFT)) held_x = m.a, held_y = m.b;
            else if (was == hot) continue;
        } else if (m.type != MSG_THEME) continue;
        if (!gui_waiting()) draw();
    }
    think_end();
    return 0;
}
