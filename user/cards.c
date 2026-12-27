/* cards.c - see cards.h. */
#include "cards.h"
#include "ui.h"

static const char *RANKS[] = {"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
static const char *SUITS[] = {"\xE2\x99\xA0", "\xE2\x99\xA5", "\xE2\x99\xA3", "\xE2\x99\xA6"};

void card_draw(canvas *c, int x, int y, int card) {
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
