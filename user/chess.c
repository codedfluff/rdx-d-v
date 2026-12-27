/* chess.c - see chess.h. The opponent looks ahead move by move (alpha-beta,
   deeper and deeper until the time is up), goes on along captures until it
   is quiet, and remembers positions it has seen. */
#include "chess.h"

#define KIND(p) ((p) & 7)
#define IS_BLACK(p) ((p) >> 3)
#define ROW(s) ((s) >> 3)
#define COL(s) ((s) & 7)

/* ---------------------------------------------------------------- positions */

static u64 mixed(u64 x) { /* a number that looks like chance, the same every time */
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9ull, x = (x ^ x >> 27) * 0x94D049BB133111EBull;
    return x ^ x >> 31;
}
static u64 KEYS[16][64], CASTLE_KEYS[16], PASSED_KEYS[64], TURN_KEY;
static void make_keys(void) {
    if (TURN_KEY) return;
    for (int p = 0; p < 16; p++) for (int s = 0; s < 64; s++) KEYS[p][s] = mixed((u64)(p * 64 + s + 1));
    for (int i = 0; i < 16; i++) CASTLE_KEYS[i] = mixed((u64)(5000 + i));
    for (int i = 0; i < 64; i++) PASSED_KEYS[i] = mixed((u64)(6000 + i));
    TURN_KEY = mixed(7000);
}

/* Is square s attacked by that side? */
static int attacked(const ChessBoard *b, int s, int by_black) {
    static const signed char KNIGHT[8][2] = {{1, 2}, {2, 1}, {-1, 2}, {-2, 1}, {1, -2}, {2, -1}, {-1, -2}, {-2, -1}};
    static const signed char WAY[8][2] = {{0, 1}, {1, 0}, {0, -1}, {-1, 0}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    int r = ROW(s), c = COL(s), side = by_black ? CHESS_BLACK : 0, pr = by_black ? r + 1 : r - 1;
    if (pr >= 0 && pr < 8) {
        if (c > 0 && b->at[pr * 8 + c - 1] == (side | CHESS_PAWN)) return 1;
        if (c < 7 && b->at[pr * 8 + c + 1] == (side | CHESS_PAWN)) return 1;
    }
    for (int i = 0; i < 8; i++) {
        int y = r + KNIGHT[i][0], x = c + KNIGHT[i][1];
        if (y >= 0 && y < 8 && x >= 0 && x < 8 && b->at[y * 8 + x] == (side | CHESS_KNIGHT)) return 1;
    }
    for (int i = 0; i < 8; i++)
        for (int n = 1;; n++) {
            int y = r + WAY[i][0] * n, x = c + WAY[i][1] * n;
            if (y < 0 || y > 7 || x < 0 || x > 7) break;
            int p = b->at[y * 8 + x];
            if (!p) continue;
            if (IS_BLACK(p) != by_black) break;
            int k = KIND(p);
            if (k == CHESS_QUEEN || k == (i < 4 ? CHESS_ROOK : CHESS_BISHOP) || (k == CHESS_KING && n == 1)) return 1;
            break;
        }
    return 0;
}
int chess_check(const ChessBoard *b) { return attacked(b, b->king[b->black], !b->black); }

static int may_pass(const ChessBoard *b) { /* does a pawn stand so that it can take in passing? (only then it matters) */
    if (b->passed < 0) return 0;
    int r = ROW(b->passed) + (b->black ? 1 : -1), c = COL(b->passed), pawn = CHESS_PAWN | (b->black ? CHESS_BLACK : 0);
    return (c > 0 && b->at[r * 8 + c - 1] == pawn) || (c < 7 && b->at[r * 8 + c + 1] == pawn);
}
static u64 key_of(const ChessBoard *b) {
    u64 k = CASTLE_KEYS[b->castle] ^ (b->black ? TURN_KEY : 0) ^ (may_pass(b) ? PASSED_KEYS[b->passed] : 0);
    for (int s = 0; s < 64; s++) if (b->at[s]) k ^= KEYS[b->at[s]][s];
    return k;
}

void chess_start(ChessBoard *b) { chess_from_fen(b, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"); }

static const char LETTERS[] = " PNBRQK  pnbrqk";
int chess_from_fen(ChessBoard *b, const char *s) {
    int r = 7, c = 0, kings[2] = {0, 0};
    make_keys();
    memset(b, 0, sizeof(*b));
    b->passed = -1, b->number = 1;
    while (*s == ' ') s++;
    for (; *s && *s != ' '; s++) {
        if (*s == '/') { if (c != 8 || --r < 0) return -1; c = 0; continue; }
        if (*s >= '1' && *s <= '8') { if ((c += *s - '0') > 8) return -1; continue; }
        const char *p = strchr(LETTERS + 1, *s);
        if (!p || c > 7) return -1;
        int piece = (int)(p - LETTERS);
        if (KIND(piece) == CHESS_KING) b->king[IS_BLACK(piece)] = (signed char)(r * 8 + c), kings[IS_BLACK(piece)]++;
        if (KIND(piece) == CHESS_PAWN && (r == 0 || r == 7)) return -1;
        b->at[r * 8 + c++] = (unsigned char)piece;
    }
    if (r || c != 8 || kings[0] != 1 || kings[1] != 1) return -1;
    while (*s == ' ') s++;
    if (*s != 'w' && *s != 'b') return -1;
    b->black = *s++ == 'b';
    while (*s == ' ') s++;
    for (; *s && *s != ' '; s++) b->castle |= *s == 'K' ? 1 : *s == 'Q' ? 2 : *s == 'k' ? 4 : *s == 'q' ? 8 : 0;
    /* only where king and rook are at home */
    if (b->at[4] != CHESS_KING) b->castle &= 12;
    if (b->at[60] != (CHESS_KING | CHESS_BLACK)) b->castle &= 3;
    if (b->at[7] != CHESS_ROOK) b->castle &= 14;
    if (b->at[0] != CHESS_ROOK) b->castle &= 13;
    if (b->at[63] != (CHESS_ROOK | CHESS_BLACK)) b->castle &= 11;
    if (b->at[56] != (CHESS_ROOK | CHESS_BLACK)) b->castle &= 7;
    while (*s == ' ') s++;
    if (s[0] >= 'a' && s[0] <= 'h' && s[1] == (b->black ? '3' : '6')) {
        int p = (s[1] - '1') * 8 + s[0] - 'a', pawn = p + (b->black ? 8 : -8);
        if (!b->at[p] && b->at[pawn] == (CHESS_PAWN | (b->black ? 0 : CHESS_BLACK))) b->passed = (signed char)p;
    }
    while (*s && *s != ' ') s++;
    while (*s == ' ') s++;
    if (*s >= '0' && *s <= '9') { int n = atoi(s); b->quiet = (short)(n > 200 ? 200 : n); }
    while (*s && *s != ' ') s++;
    while (*s == ' ') s++;
    if (*s >= '1' && *s <= '9') { int n = atoi(s); b->number = (short)(n > 9999 ? 9999 : n); }
    if (attacked(b, b->king[!b->black], b->black)) return -1; /* (the king could be taken) */
    b->key = key_of(b);
    return 0;
}
void chess_to_fen(const ChessBoard *b, char *o) {
    int n = 0;
    for (int r = 7; r >= 0; r--) {
        int empty = 0;
        for (int c = 0; c < 8; c++) {
            int p = b->at[r * 8 + c];
            if (!p) { empty++; continue; }
            if (empty) o[n++] = (char)('0' + empty), empty = 0;
            o[n++] = LETTERS[p];
        }
        if (empty) o[n++] = (char)('0' + empty);
        if (r) o[n++] = '/';
    }
    o[n++] = ' ', o[n++] = b->black ? 'b' : 'w', o[n++] = ' ';
    if (!b->castle) o[n++] = '-';
    for (int i = 0; i < 4; i++) if (b->castle >> i & 1) o[n++] = "KQkq"[i];
    o[n++] = ' ';
    if (b->passed < 0) o[n++] = '-';
    else o[n++] = (char)('a' + COL(b->passed)), o[n++] = (char)('1' + ROW(b->passed));
    snprintf(o + n, (size_t)(100 - n), " %d %d", b->quiet, b->number);
}

/* ---------------------------------------------------------------- moves */

static void put(ChessBoard *b, int s, int p) {
    if (b->at[s]) b->key ^= KEYS[b->at[s]][s];
    if ((b->at[s] = (unsigned char)p)) b->key ^= KEYS[p][s];
}
void chess_do(ChessBoard *b, ChessMove m) {
    int p = b->at[m.from], black = b->black, taken = b->at[m.to];
    b->key ^= CASTLE_KEYS[b->castle] ^ (may_pass(b) ? PASSED_KEYS[b->passed] : 0) ^ TURN_KEY;
    if (KIND(p) == CHESS_PAWN && m.to == b->passed && COL(m.from) != COL(m.to)) put(b, m.to + (black ? 8 : -8), 0);
    b->passed = -1;
    if (KIND(p) == CHESS_PAWN && (m.to - m.from == 16 || m.from - m.to == 16)) b->passed = (signed char)((m.from + m.to) / 2);
    put(b, m.from, 0), put(b, m.to, m.becomes ? m.becomes | (black ? CHESS_BLACK : 0) : p);
    if (KIND(p) == CHESS_KING) {
        b->king[black] = (signed char)m.to;
        if (m.to - m.from == 2) put(b, m.to - 1, b->at[m.to + 1]), put(b, m.to + 1, 0);
        if (m.from - m.to == 2) put(b, m.to + 1, b->at[m.to - 2]), put(b, m.to - 2, 0);
        b->castle &= black ? 3 : 12;
    }
    static const unsigned char CORNER[4] = {7, 0, 63, 56};
    for (int i = 0; i < 4; i++) if (m.from == CORNER[i] || m.to == CORNER[i]) b->castle &= (unsigned char)~(1 << i);
    b->quiet = KIND(p) == CHESS_PAWN || taken ? 0 : (short)(b->quiet + 1);
    b->number = (short)(b->number + black), b->black = !black;
    b->key ^= CASTLE_KEYS[b->castle] ^ (may_pass(b) ? PASSED_KEYS[b->passed] : 0);
}

/* All moves, also those that leave the king in check. captures: only those (and new queens). */
static int all_moves(const ChessBoard *b, ChessMove *o, int captures) {
    static const signed char KNIGHT[8][2] = {{1, 2}, {2, 1}, {-1, 2}, {-2, 1}, {1, -2}, {2, -1}, {-1, -2}, {-2, -1}};
    static const signed char WAY[8][2] = {{0, 1}, {1, 0}, {0, -1}, {-1, 0}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    int n = 0, black = b->black;
#define ADD(f, t, x) o[n++] = (ChessMove){(unsigned char)(f), (unsigned char)(t), (unsigned char)(x)}
    for (int s = 0; s < 64; s++) {
        int p = b->at[s], k = KIND(p), r = ROW(s), c = COL(s);
        if (!p || IS_BLACK(p) != black) continue;
        if (k == CHESS_PAWN) {
            int up = black ? -8 : 8, last = r == (black ? 1 : 6), t = s + up;
            if (!b->at[t] && (last || !captures)) {
                if (last) { ADD(s, t, CHESS_QUEEN); if (!captures) { ADD(s, t, CHESS_KNIGHT); ADD(s, t, CHESS_ROOK); ADD(s, t, CHESS_BISHOP); } }
                else { ADD(s, t, 0); if (r == (black ? 6 : 1) && !b->at[t + up]) ADD(s, t + up, 0); }
            }
            for (int d = -1; d <= 1; d += 2) {
                if (c + d < 0 || c + d > 7) continue;
                t = s + up + d;
                if (!(b->at[t] ? IS_BLACK(b->at[t]) != black : t == b->passed)) continue;
                if (last) { ADD(s, t, CHESS_QUEEN); if (!captures) { ADD(s, t, CHESS_KNIGHT); ADD(s, t, CHESS_ROOK); ADD(s, t, CHESS_BISHOP); } }
                else ADD(s, t, 0);
            }
            continue;
        }
        int from = k == CHESS_BISHOP ? 4 : 0, to = k == CHESS_ROOK ? 4 : 8;
        for (int i = from; i < to; i++)
            for (int m = 1; m < (k == CHESS_KNIGHT || k == CHESS_KING ? 2 : 8); m++) {
                int y = r + (k == CHESS_KNIGHT ? KNIGHT : WAY)[i][0] * m, x = c + (k == CHESS_KNIGHT ? KNIGHT : WAY)[i][1] * m;
                if (y < 0 || y > 7 || x < 0 || x > 7) break;
                int t = b->at[y * 8 + x];
                if (t ? IS_BLACK(t) != black : !captures) ADD(s, y * 8 + x, 0);
                if (t) break;
            }
        if (k == CHESS_KING && !captures && (b->castle >> (black * 2) & 3) && !attacked(b, s, !black)) {
            if ((b->castle >> (black * 2) & 1) && !b->at[s + 1] && !b->at[s + 2] && !attacked(b, s + 1, !black)) ADD(s, s + 2, 0);
            if ((b->castle >> (black * 2) & 2) && !b->at[s - 1] && !b->at[s - 2] && !b->at[s - 3] && !attacked(b, s - 1, !black)) ADD(s, s - 2, 0);
        }
    }
    return n;
}
static int allowed(const ChessBoard *after) { return !attacked(after, after->king[!after->black], after->black); }

int chess_moves(const ChessBoard *b, ChessMove *out) {
    int n = all_moves(b, out, 0), k = 0;
    for (int i = 0; i < n; i++) {
        ChessBoard c = *b;
        chess_do(&c, out[i]);
        if (allowed(&c)) out[k++] = out[i];
    }
    return k;
}
u64 chess_count(const ChessBoard *b, int depth) {
    ChessMove m[CHESS_MOVES];
    int n = chess_moves(b, m);
    u64 all = 0;
    if (depth <= 1) return depth == 1 ? (u64)n : 1;
    for (int i = 0; i < n; i++) { ChessBoard c = *b; chess_do(&c, m[i]), all += chess_count(&c, depth - 1); }
    return all;
}
int chess_too_few(const ChessBoard *b) {
    int light = 0, bishops[2] = {0, 0}, knights = 0;
    for (int s = 0; s < 64; s++) {
        int k = KIND(b->at[s]);
        if (k == CHESS_PAWN || k == CHESS_ROOK || k == CHESS_QUEEN) return 0;
        if (k == CHESS_KNIGHT) light++, knights++;
        if (k == CHESS_BISHOP) light++, bishops[(ROW(s) + COL(s)) & 1]++;
    }
    return light <= 1 || (!knights && (!bishops[0] || !bishops[1]));
}

/* ---------------------------------------------------------------- moves in writing */

static int same(ChessMove a, ChessMove b) { return a.from == b.from && a.to == b.to && a.becomes == b.becomes; }
void chess_write(const ChessBoard *b, ChessMove m, char *o) {
    ChessMove all[CHESS_MOVES];
    int n = chess_moves(b, all), k = KIND(b->at[m.from]), at = 0, takes = b->at[m.to] || (k == CHESS_PAWN && COL(m.from) != COL(m.to));
    if (k == CHESS_KING && (m.to - m.from == 2 || m.from - m.to == 2)) at = snprintf(o, 12, m.to > m.from ? "O-O" : "O-O-O");
    else {
        if (k == CHESS_PAWN) { if (takes) o[at++] = (char)('a' + COL(m.from)); }
        else {
            int others = 0, col = 0, row = 0;
            o[at++] = LETTERS[k];
            for (int i = 0; i < n; i++) if (all[i].to == m.to && all[i].from != m.from && b->at[all[i].from] == b->at[m.from]) others = 1, col |= COL(all[i].from) == COL(m.from), row |= ROW(all[i].from) == ROW(m.from);
            if (others && (!col || row)) o[at++] = (char)('a' + COL(m.from));
            if (others && col) o[at++] = (char)('1' + ROW(m.from));
        }
        if (takes) o[at++] = 'x';
        o[at++] = (char)('a' + COL(m.to)), o[at++] = (char)('1' + ROW(m.to));
        if (m.becomes) o[at++] = '=', o[at++] = LETTERS[m.becomes];
    }
    ChessBoard c = *b;
    chess_do(&c, m);
    if (chess_check(&c)) o[at++] = chess_moves(&c, all) ? '+' : '#';
    o[at] = 0;
}
int chess_read(const ChessBoard *b, const char *text, ChessMove *m) {
    ChessMove all[CHESS_MOVES];
    char t[12], w[12];
    int n = chess_moves(b, all), k = 0;
    for (; *text && *text != ' ' && k < 11; text++) if (!strchr("+#!?=", *text)) t[k++] = *text == '0' ? 'O' : *text;
    t[k] = 0;
    for (int i = 0; i < n; i++) {
        int j = 0;
        chess_write(b, all[i], w);
        for (char *p = w; *p; p++) if (!strchr("+#=", *p)) w[j++] = *p;
        w[j] = 0;
        if (!strcmp(w, t)) { *m = all[i]; return 1; }
        snprintf(w, sizeof(w), "%c%c%c%c", 'a' + COL(all[i].from), '1' + ROW(all[i].from), 'a' + COL(all[i].to), '1' + ROW(all[i].to));
        if (all[i].becomes) w[4] = (char)(LETTERS[all[i].becomes] | 32), w[5] = 0;
        if (!strcmp(w, t)) { *m = all[i]; return 1; }
    }
    return 0;
}

/* ---------------------------------------------------------------- how good is it? */

/* What a piece is worth, and where it stands well: for white, a8 first, in
   the middle of the game; the king has one more for the end. */
static const short WORTH[7] = {0, 100, 320, 330, 500, 900, 0};
static const signed char PLACES[8][64] = {
    {0},
    {0, 0, 0, 0, 0, 0, 0, 0, 50, 50, 50, 50, 50, 50, 50, 50, 10, 10, 20, 30, 30, 20, 10, 10, 5, 5, 10, 25, 25, 10, 5, 5, 0, 0, 0, 22, 22, 0, 0, 0, 5, -5, -10, 0, 0, -10, -5, 5, 5, 10, 10, -22, -22, 10, 10, 5, 0, 0, 0, 0, 0, 0, 0, 0},
    {-50, -40, -30, -30, -30, -30, -40, -50, -40, -20, 0, 0, 0, 0, -20, -40, -30, 0, 10, 15, 15, 10, 0, -30, -30, 5, 15, 20, 20, 15, 5, -30, -30, 0, 15, 20, 20, 15, 0, -30, -30, 5, 10, 15, 15, 10, 5, -30, -40, -20, 0, 5, 5, 0, -20, -40, -50, -40, -30, -30, -30, -30, -40, -50},
    {-20, -10, -10, -10, -10, -10, -10, -20, -10, 0, 0, 0, 0, 0, 0, -10, -10, 0, 5, 10, 10, 5, 0, -10, -10, 5, 5, 10, 10, 5, 5, -10, -10, 0, 10, 10, 10, 10, 0, -10, -10, 10, 10, 10, 10, 10, 10, -10, -10, 5, 0, 0, 0, 0, 5, -10, -20, -10, -10, -10, -10, -10, -10, -20},
    {0, 0, 0, 0, 0, 0, 0, 0, 5, 10, 10, 10, 10, 10, 10, 5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, 0, 0, 0, 5, 5, 0, 0, 0},
    {-20, -10, -10, -5, -5, -10, -10, -20, -10, 0, 0, 0, 0, 0, 0, -10, -10, 0, 5, 5, 5, 5, 0, -10, -5, 0, 5, 5, 5, 5, 0, -5, 0, 0, 5, 5, 5, 5, 0, -5, -10, 5, 5, 5, 5, 5, 0, -10, -10, 0, 5, 0, 0, 0, 0, -10, -20, -10, -10, -5, -5, -10, -10, -20},
    {-30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30, -20, -30, -30, -40, -40, -30, -30, -20, -10, -20, -20, -20, -20, -20, -20, -10, 20, 20, 0, 0, 0, 0, 20, 20, 20, 30, 10, 0, 0, 10, 30, 20},
    {-50, -40, -30, -20, -20, -30, -40, -50, -30, -20, -10, 0, 0, -10, -20, -30, -30, -10, 20, 30, 30, 20, -10, -30, -30, -10, 30, 40, 40, 30, -10, -30, -30, -10, 30, 40, 40, 30, -10, -30, -30, -10, 20, 30, 30, 20, -10, -30, -30, -30, 0, 0, 0, 0, -30, -30, -50, -30, -30, -30, -30, -30, -30, -50},
};

static int judge(const ChessBoard *b) {
    int sum[2] = {0, 0}, heavy = 0, bishops[2] = {0, 0}, pawns[2][8] = {{0}}, first[2][8], open;
    for (int c = 0; c < 8; c++) first[0][c] = 7, first[1][c] = 0; /* white's hindmost, black's hindmost pawn */
    for (int s = 0; s < 64; s++) {
        int p = b->at[s], k = KIND(p), side = IS_BLACK(p);
        if (!p) continue;
        if (k != CHESS_KING) sum[side] += WORTH[k] + PLACES[k][side ? s : s ^ 56];
        if (k == CHESS_KNIGHT || k == CHESS_BISHOP) heavy++;
        if (k == CHESS_ROOK) heavy += 2;
        if (k == CHESS_QUEEN) heavy += 4;
        if (k == CHESS_BISHOP) bishops[side]++;
        if (k == CHESS_PAWN) {
            pawns[side][COL(s)]++;
            if (side ? ROW(s) > first[1][COL(s)] : ROW(s) < first[0][COL(s)]) first[side][COL(s)] = ROW(s);
        }
    }
    if (heavy > 24) heavy = 24;
    for (int side = 0; side < 2; side++) {
        int k = b->king[side], at = side ? k : k ^ 56, c = COL(k);
        sum[side] += (PLACES[6][at] * heavy + PLACES[7][at] * (24 - heavy)) / 24;
        if (bishops[side] > 1) sum[side] += 30;
        for (int i = 0; i < 8; i++) {
            if (pawns[side][i] > 1) sum[side] -= 14 * (pawns[side][i] - 1);
            if (pawns[side][i] && !(i && pawns[side][i - 1]) && !(i < 7 && pawns[side][i + 1])) sum[side] -= 12;
        }
        for (int i = c ? c - 1 : 0; i <= (c < 7 ? c + 1 : 7); i++) if (!pawns[side][i]) sum[side] -= heavy; /* (an open way to the king) */
    }
    for (int s = 0; s < 64; s++) { /* passed pawns, rooks on open lines */
        int p = b->at[s], k = KIND(p), side = IS_BLACK(p), c = COL(s), r = ROW(s);
        if (k == CHESS_ROOK) { open = !pawns[side][c] + !pawns[!side][c], sum[side] += !pawns[side][c] ? open * 9 : 0; }
        if (k != CHESS_PAWN) continue;
        int free = 1;
        for (int i = c ? c - 1 : 0; i <= (c < 7 ? c + 1 : 7) && free; i++)
            for (int y = side ? r - 1 : r + 1; y > 0 && y < 7; y += side ? -1 : 1) if (b->at[y * 8 + i] == (CHESS_PAWN | (side ? 0 : CHESS_BLACK))) { free = 0; break; }
        if (free) { int way = side ? 7 - r : r; sum[side] += way * way * (48 - heavy) / 24; }
    }
    return (b->black ? sum[1] - sum[0] : sum[0] - sum[1]) + 8;
}

/* ---------------------------------------------------------------- looking ahead */

#define MATE 30000
#define DEEP 60
#define SEEN_COUNT (1 << 17)
typedef struct { u64 key; short score; ChessMove move; signed char depth; unsigned char kind; } Seen; /* kind: 1 exact, 2 at least, 3 at most */
typedef struct {
    Seen *seen;
    u64 past[1024];     /* the positions of the game and of this line */
    int past_count;
    ChessMove killer[DEEP + 8][2];
    int history[16][64];
    u64 nodes, until;
    volatile int *stop;
    int over;
} Search;

static int out_of_time(Search *s) {
    if (!(++s->nodes & 1023) && ((s->stop && *s->stop) || uptime_ms() >= s->until)) s->over = 1;
    return s->over;
}
static void rate(const Search *s, const ChessBoard *b, const ChessMove *m, int *points, int n, ChessMove best, int ply) {
    for (int i = 0; i < n; i++) {
        int taken = KIND(b->at[m[i].to]), piece = b->at[m[i].from];
        if (same(m[i], best)) points[i] = 1 << 28;
        else if (taken || m[i].becomes) points[i] = (1 << 26) + WORTH[taken] * 16 + WORTH[m[i].becomes] * 16 - WORTH[KIND(piece)];
        else if (ply < DEEP && same(m[i], s->killer[ply][0])) points[i] = (1 << 25) + 1;
        else if (ply < DEEP && same(m[i], s->killer[ply][1])) points[i] = 1 << 25;
        else points[i] = s->history[piece][m[i].to];
    }
}
static void next_best(ChessMove *m, int *points, int i, int n) {
    int k = i;
    for (int j = i + 1; j < n; j++) if (points[j] > points[k]) k = j;
    ChessMove x = m[i];
    int p = points[i];
    m[i] = m[k], m[k] = x, points[i] = points[k], points[k] = p;
}

/* Only captures, until nothing hangs any more. */
static int calm(Search *s, const ChessBoard *b, int low, int high, int ply) {
    ChessMove m[CHESS_MOVES];
    int points[CHESS_MOVES], score = judge(b);
    if (out_of_time(s)) return 0;
    if (score >= high || ply >= DEEP) return score;
    if (score > low) low = score;
    int n = all_moves(b, m, 1), stand = score;
    rate(s, b, m, points, n, (ChessMove){0, 0, 0}, DEEP);
    for (int i = 0; i < n; i++) {
        next_best(m, points, i, n);
        if (stand + WORTH[KIND(b->at[m[i].to])] + 200 < low && !m[i].becomes) continue; /* (would not help) */
        ChessBoard c = *b;
        chess_do(&c, m[i]);
        if (!allowed(&c)) continue;
        score = -calm(s, &c, -high, -low, ply + 1);
        if (s->over) return 0;
        if (score > low) low = score;
        if (low >= high) break;
    }
    return low;
}

static int look(Search *s, const ChessBoard *b, int depth, int low, int high, int ply, int may_skip) {
    ChessMove m[CHESS_MOVES], best = {0, 0, 0};
    int points[CHESS_MOVES], check = chess_check(b), was_low = low, count = 0, top = -MATE;
    if (ply) {
        if (b->quiet >= 100 || chess_too_few(b)) return 0;
        for (int i = s->past_count - 2, k = 0; i >= 0 && k <= b->quiet; i--, k++) if (s->past[i] == b->key) return 0; /* (seen before: a draw) */
        if (low < -MATE + ply) low = -MATE + ply;
        if (high > MATE - ply - 1) high = MATE - ply - 1;
        if (low >= high) return low;
    }
    if (check && ply < DEEP / 2) depth++;
    if (depth <= 0 || ply >= DEEP) return calm(s, b, low, high, ply);
    if (out_of_time(s)) return 0;
    Seen *e = &s->seen[b->key & (SEEN_COUNT - 1)];
    if (e->key == b->key && e->kind) {
        best = e->move;
        int score = e->score > MATE - 200 ? e->score - ply : e->score < -MATE + 200 ? e->score + ply : e->score;
        if (ply && e->depth >= depth && (e->kind == 1 || (e->kind == 2 && score >= high) || (e->kind == 3 && score <= low))) return score;
    }
    if (may_skip && !check && depth >= 3 && ply && high < MATE - 200) { /* so good that even doing nothing is enough? */
        int pieces = 0;
        for (int i = 0; i < 64; i++) pieces += KIND(b->at[i]) > CHESS_PAWN && KIND(b->at[i]) < CHESS_KING && IS_BLACK(b->at[i]) == b->black;
        if (pieces > 1 && judge(b) >= high) { /* (with fewer, having to move is often what loses) */
            ChessBoard c = *b;
            c.black = !c.black, c.passed = -1, c.quiet = 0, c.key = key_of(&c);
            int score = -look(s, &c, depth - 3, -high, -high + 1, ply + 1, 0);
            if (s->over) return 0;
            if (score >= high) return high;
        }
    }
    int n = all_moves(b, m, 0);
    rate(s, b, m, points, n, best, ply);
    if (s->past_count < 1024) s->past[s->past_count] = b->key;
    s->past_count++;
    for (int i = 0; i < n; i++) {
        next_best(m, points, i, n);
        ChessBoard c = *b;
        int quiet = !b->at[m[i].to] && !m[i].becomes, score;
        chess_do(&c, m[i]);
        if (!allowed(&c)) continue;
        count++;
        if (count == 1) score = -look(s, &c, depth - 1, -high, -low, ply + 1, 1);
        else {
            int less = count > 4 && depth >= 3 && quiet && !check && points[i] < 1 << 25; /* (unlikely moves less deep, first) */
            score = -look(s, &c, depth - 1 - less, -low - 1, -low, ply + 1, 1);
            if (!s->over && score > low && (less || score < high)) score = -look(s, &c, depth - 1, -high, -low, ply + 1, 1);
        }
        if (s->over) { s->past_count--; return 0; }
        if (score > top) top = score, best = m[i];
        if (score > low) low = score;
        if (low >= high) {
            if (quiet && ply < DEEP) {
                if (!same(s->killer[ply][0], m[i])) s->killer[ply][1] = s->killer[ply][0], s->killer[ply][0] = m[i];
                int *h = &s->history[b->at[m[i].from]][m[i].to];
                if ((*h += depth * depth) > 1 << 24) for (int p = 0; p < 16; p++) for (int q = 0; q < 64; q++) s->history[p][q] /= 2;
            }
            break;
        }
    }
    s->past_count--;
    if (!count) return check ? -MATE + ply : 0;
    if (e->key != b->key || depth >= e->depth || e->kind != 1)
        *e = (Seen){b->key, (short)(top > MATE - 200 ? top + ply : top < -MATE + 200 ? top - ply : top), best, (signed char)depth, (unsigned char)(top >= high ? 2 : top > was_low ? 1 : 3)};
    return top;
}

int chess_think(const ChessBoard *b, const u64 *past, int past_count, int depth, int ms, volatile int *stop, ChessAnswer *out) {
    ChessMove m[CHESS_MOVES];
    int n = chess_moves(b, m);
    memset(out, 0, sizeof(*out));
    if (!n) return 0;
    out->move = m[0];
    Search *s = calloc(1, sizeof(*s));
    if (s) s->seen = calloc(SEEN_COUNT, sizeof(Seen));
    if (!s || !s->seen) { free(s); return 1; }
    int keep = past_count > 800 ? 800 : past_count;
    if (keep) memcpy(s->past, past + past_count - keep, sizeof(u64) * (size_t)keep);
    s->past_count = keep, s->stop = stop, s->until = uptime_ms() + (u64)ms;
    if (depth > DEEP - 10) depth = DEEP - 10;
    for (int d = 1; d <= depth; d++) {
        int score = look(s, b, d, -MATE, MATE, 0, 0);
        if (s->over) break;
        const Seen *e = &s->seen[b->key & (SEEN_COUNT - 1)];
        if (e->key == b->key) for (int i = 0; i < n; i++) if (same(m[i], e->move)) out->move = e->move;
        out->score = score, out->depth = d;
        if (score > MATE - 200 || score < -MATE + 200) break; /* (it will not get any better) */
        if (uptime_ms() + (u64)ms / 2 > s->until) break; /* (the next one would not be done in time) */
        if (n == 1) break;
    }
    out->looked_at = s->nodes;
    free(s->seen), free(s);
    return 1;
}
