/* cards.h - playing cards, for the games with them. */
#pragma once
#include "rdx.h"

#define CARD_W 78
#define CARD_H 108
/* A card: suit * 13 + rank (0 the ace); suits: spades, hearts, clubs,
   diamonds, so that odd ones are red. +64: face down. */
#define DOWN 64
#define RANK(c) (((c) & 63) % 13)
#define SUIT(c) (((c) & 63) / 13)

void card_draw(canvas *c, int x, int y, int card);
