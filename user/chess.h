/* chess.h - the game of chess without a board to look at: the rules, moves
   written as people do (Nf3, exd5, O-O), positions as FEN, and an opponent.

   Squares are 0 (a1) to 63 (h8), a1 b1 ... h1 a2 ...; pieces are
   CHESS_PAWN to CHESS_KING, white ones as they are, black ones + 8. */
#pragma once
#include "rdx.h"

enum { CHESS_NOTHING, CHESS_PAWN, CHESS_KNIGHT, CHESS_BISHOP, CHESS_ROOK, CHESS_QUEEN, CHESS_KING };
#define CHESS_BLACK 8
typedef struct {
    unsigned char at[64];
    unsigned char black;    /* is it black's turn? */
    unsigned char castle;   /* 1 white short, 2 white long, 4 black short, 8 black long */
    signed char passed;     /* the square a pawn just went over, or -1 */
    signed char king[2];
    short quiet;            /* half moves since a pawn moved or something was taken */
    short number;           /* of the move, from 1 */
    u64 key;                /* the same for the same position */
} ChessBoard;
typedef struct { unsigned char from, to, becomes; } ChessMove; /* becomes: what a pawn turns into, or 0 */
#define CHESS_MOVES 256

void chess_start(ChessBoard *b);
int chess_from_fen(ChessBoard *b, const char *fen); /* 0, or -1: it is none, or cannot be */
void chess_to_fen(const ChessBoard *b, char out[100]);
int chess_moves(const ChessBoard *b, ChessMove *out);  /* all that are allowed (at most CHESS_MOVES) */
void chess_do(ChessBoard *b, ChessMove m);
int chess_check(const ChessBoard *b);                  /* is the one whose turn it is in check? */
int chess_too_few(const ChessBoard *b);                /* neither can win any more */
void chess_write(const ChessBoard *before, ChessMove m, char out[12]); /* Nbd7+, e8=Q# */
int chess_read(const ChessBoard *b, const char *text, ChessMove *m);   /* that, or e2e4: 1 if it is an allowed move */
u64 chess_count(const ChessBoard *b, int depth);       /* all ways to play so many half moves (to check the rules) */

/* Look for a good move, for at most ms milliseconds and `depth` half moves.
   `past`: the keys of earlier positions (for repetition). *stop: set it from
   another thread to end the search. 1, or 0 if there is no move. */
typedef struct { ChessMove move; int score, depth; u64 looked_at; } ChessAnswer; /* score: hundredths of a pawn, for the one to move; 30000 - n: mate in n half moves */
int chess_think(const ChessBoard *b, const u64 *past, int past_count, int depth, int ms, volatile int *stop, ChessAnswer *out);
