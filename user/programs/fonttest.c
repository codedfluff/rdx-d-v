/* fonttest - draws every letter of the font for Chinese, Japanese and Korean
   at the sizes programs use, and says which come out wrong: none may crash,
   and none may be blank or a box with a number.
   Usage: fonttest */
#include "rdx.h"
#include "inflate.h"
#pragma clang diagnostic ignored "-Wunused-function"
static unsigned char *woff2_to_sfnt(const unsigned char *d, size_t len, size_t *out_len) { /* (only for fonts from pages) */
    (void)d, (void)len, (void)out_len;
    return NULL;
}
#include "web/font.c"

int main(void) {
    static const unsigned RANGES[][2] = {{0x3041, 0x3096}, {0x30A1, 0x30FA}, {0x3400, 0x4DB5}, {0x4E00, 0x9FA5}, {0xAC00, 0xD7A3}, {0xFF01, 0xFF5E}};
    static const int SIZES[] = {13, 16, 24, 32};
    static unsigned pixels[64 * 64];
    canvas c = {pixels, 64, 64, 64};
    int drawn = 0, blank = 0, missing = 0;
    Font *plain = font_get(FACE_SANS, 0, 0);
    for (size_t r = 0; plain && r < sizeof(RANGES) / sizeof(RANGES[0]); r++)
        for (unsigned code = RANGES[r][0]; code <= RANGES[r][1]; code++) {
            unsigned glyph, advance;
            font_char(plain, code, &glyph, &advance);
            if (glyph & MISSING) {
                missing++;
                continue;
            }
            char text[4] = {(char)(0xE0 | code >> 12), (char)(0x80 | (code >> 6 & 63)), (char)(0x80 | (code & 63)), 0};
            int size = SIZES[code % 4];
            memset(pixels, 0, sizeof(pixels));
            font_draw(&c, 8 + (int)(code % 3), 44, text, 3, FACE_SANS, 0, 0, size * 64 + (int)(code % 7) * 8, 0xFFFFFF);
            int seen = 0;
            for (size_t i = 0; i < 64 * 64 && !seen; i++) seen = pixels[i] != 0;
            blank += !seen;
            drawn++;
        }
    printf("fonttest: %d letters drawn, %d blank, %d missing: %s\n", drawn, blank, missing, drawn > 38000 && !blank && !missing ? "all good" : "WRONG");
    return !(drawn > 38000 && !blank && !missing);
}
