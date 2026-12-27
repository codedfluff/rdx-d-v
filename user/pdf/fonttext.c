/* pdf/fonttext.c - a line of text as web/font.c draws it, into a PDF file
   (pdfout.h). Included after web/font.c, by pdfout.c and by the browser.

   Everything is in points; `y` is the baseline. Returns where the line ends.
   `odd` (or NULL) is set to 1 if a letter was left out, because its font
   cannot be put into a PDF file. */
static double font_to_pdf(PdfOut *o, double x, double y, const char *s, int len, int face, int bold, int italic, double size, unsigned color, int *odd) {
    Font *f = font_get(face, bold, italic);
    if (!f) {
        if (odd) *odd = 1;
        return x;
    }
    for (int i = 0; i < len;) {
        unsigned adv, g, code, layer = 0;
        const Font *used = font_next_glyph(f, s, len, &i, &code, &g, &adv);
        double wide = (double)adv / used->units;
        if (g >= (unsigned)used->num_glyphs) { /* (the box with its number) */
            if (odd) *odd = 1;
        } else if (g) {
            int font = pdfout_font(o, used->d, used->len);
            unsigned count = used->colr ? font_layers(used, g, &layer) : 0;
            if (font < 0) {
                if (odd) *odd = 1;
            } else if (!count) pdfout_glyph(o, font, g, code, wide * 1000, x, y, size, color);
            else for (unsigned k = 0; k < count && k < 64; k++) {
                unsigned at = layer + k * 4;
                pdfout_glyph(o, font, ft_u16(used, at), k ? 0x200B : code, k + 1 < count ? 0 : wide * 1000, x, y, size, font_palette(used, ft_u16(used, at + 2), color));
            }
        }
        x += wide * size;
    }
    return x;
}
