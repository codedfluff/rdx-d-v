/* web/print.c - a page on paper (Ctrl+P): laid out anew for the paper's
   width and @media print, and put into a PDF file page by page. Letters
   stay letters, plain boxes boxes, links links; what is more than that
   (pictures, round corners, shadows, gradients, controls) is painted twice,
   on white and on black, which gives its colours and how solid it is. Part
   of the browser. */

#pragma clang section bss="" data=""

#define PRINT_SHARP 200 /* percent: pictures have so many dots (100: 96 to the inch) */

typedef struct {
    const PrintJob *job;
    PdfOut *o;
    double k;               /* points for one of the page's pixels */
    int top, high, wide;    /* the part of the page that is on this sheet */
} Paper;

static double sheet_x(const Paper *s, double x) { return s->job->x + x * s->k; }
static double sheet_y(const Paper *s, double y) { return s->job->y + (y - s->top) * s->k; }

/* Paint one item into a picture and put that on the sheet. */
static void print_painted(const Paper *s, int order, const Item *it, int grow_by) {
    int x0 = it->x - grow_by, y0 = it->y - grow_by, x1 = it->x + it->w + grow_by, y1 = it->y + it->h + grow_by;
    if (it->clipped) {
        if (x0 < it->clip[0]) x0 = it->clip[0];
        if (y0 < it->clip[1]) y0 = it->clip[1];
        if (x1 > it->clip[2]) x1 = it->clip[2];
        if (y1 > it->clip[3]) y1 = it->clip[3];
    }
    if (x0 < 0) x0 = 0;
    if (y0 < s->top) y0 = s->top;
    if (x1 > s->wide) x1 = s->wide;
    if (y1 > s->top + s->high) y1 = s->top + s->high;
    if (x1 <= x0 || y1 <= y0) return;
    int zoom = page_zoom;
    page_zoom = PRINT_SHARP;
    int left = zoomed(x0), top = zoomed(y0), w = zoomed(x1) - left, h = zoomed(y1) - top;
    canvas white = canvas_new(w, h), black = canvas_new(w, h);
    if (white.pixels && black.pixels) {
        paint_only = order + 1, paint_under = 0xFFFFFF;
        paint_page(&white, 0, top, -left);
        paint_only = order + 1, paint_under = 0;
        paint_page(&black, 0, top, -left);
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
            unsigned a = white.pixels[i], b = black.pixels[i];
            int solid = 255 - ((int)(a >> 8 & 255) - (int)(b >> 8 & 255));
            if (solid > 255) solid = 255;
            if (solid <= 0) white.pixels[i] = 0;
            else {
                unsigned c = 0;
                for (int shift = 16; shift >= 0; shift -= 8) {
                    unsigned v = (b >> shift & 255) * 255 / (unsigned)solid;
                    c |= (v > 255 ? 255 : v) << shift;
                }
                white.pixels[i] = (unsigned)solid << 24 | c;
            }
        }
        pdfout_picture(s->o, white.pixels, w, w, h, 1, sheet_x(s, x0), sheet_y(s, y0), (x1 - x0) * s->k, (y1 - y0) * s->k);
    }
    free(white.pixels), free(black.pixels);
    page_zoom = zoom;
}

/* A plain box: only what is on the sheet and not cut off. */
static void print_box(const Paper *s, const Item *it, double x, double y, double w, double h, unsigned color) {
    double x1 = x + w, y1 = y + h, top = s->top, end = s->top + s->high;
    if (it->clipped) {
        if (x < it->clip[0]) x = it->clip[0];
        if (x1 > it->clip[2]) x1 = it->clip[2];
        if (top < it->clip[1]) top = it->clip[1];
        if (end > it->clip[3]) end = it->clip[3];
    }
    if (y < top) y = top;
    if (y1 > end) y1 = end;
    unsigned a = color_alpha(color);
    if (x1 > x && y1 > y && a) pdfout_box(s->o, sheet_x(s, x), sheet_y(s, y), (x1 - x) * s->k, (y1 - y) * s->k, (255 - a) << 24 | (color & 0xFFFFFF));
}

static unsigned print_ink(const Paper *s, unsigned color) { /* light letters are for dark backgrounds */
    int light = (int)((color >> 16 & 255) * 77 + (color >> 8 & 255) * 151 + (color & 255) * 28) >> 8;
    return s->job->backgrounds || light < 170 ? color : (color & 0xFF000000) | 0x505050;
}

/* Links: words of one, side by side, become one place to click. */
static struct { int link, x, y, w, h; } print_link;
static void print_link_end(const Paper *s) {
    char url[URL_MAX];
    int l = print_link.link - 1;
    print_link.link = 0;
    if (l < 0 || l >= link_count || !links[l]) return;
    resolve_url(base_url, links[l], url, sizeof(url));
    if (!strncasecmp(url, "http", 4) || !strncasecmp(url, "mailto:", 7)) pdfout_link(s->o, sheet_x(s, print_link.x), sheet_y(s, print_link.y), print_link.w * s->k, print_link.h * s->k, url);
}

static void print_item(const Paper *s, int order, int *odd_rows) {
    Item *it = &items[paint_order[order]];
    Node *n = it->node;
    int element = n && n->type == NODE_ELEMENT;
    int moved = seen_moved(n, 0), y = it->y + moved;
    if (y >= s->top + s->high || y + it->h <= s->top || it->w <= 0) {
        if (!(element && it->kind == IT_RECT && n->style.has_shadow)) return;
    }
    if (it->clipped && (it->clip[2] <= it->clip[0] || it->clip[3] <= it->clip[1])) return;
    paint_opacity = element ? n->style.alpha : 255;
    if (!paint_opacity) return;
    Item at = *it;
    at.y = y;
    if (moved && at.clipped) at.clip[1] += moved, at.clip[3] += moved;
    Radii radii;
    int round = element && (it->kind == IT_RECT || it->kind == IT_BORDER) && radii_for(&n->style, it->w, it->h, &radii);
    switch (it->kind) {
    case IT_RECT: {
        int plain = !round && !(element && (n->style.blur || n->style.mask_image || n->style.bg_image || (n->style.has_shadow && n->bg_item == paint_order[order])));
        if (!s->job->backgrounds && it->h > 4 && it->w > 4 && !(element && (n->style.mask_image || is(n->tag, "hr")))) return;
        if (plain) print_box(s, &at, it->x, y, it->w, it->h, it->color);
        else {
            const short *sh = n->style.shadow;
            int more = 0;
            if (n->style.has_shadow) for (int i = 0; i < 4; i++) more += (sh[i] < 0 ? -sh[i] : sh[i]) * (i == 2 ? 2 : 1);
            print_painted(s, order, &at, more + 4 * n->style.blur);
        }
        break;
    }
    case IT_BORDER:
        if (round) {
            print_painted(s, order, &at, 0);
            break;
        }
        for (int e = 0; e < 4; e++) {
            int b = it->border[e];
            if (!b || it->border_color[e] == BORDER_INVISIBLE) continue;
            print_box(s, &at, e == 1 ? it->x + it->w - b : it->x, e == 2 ? y + it->h - b : y, e & 1 ? b : it->w, e & 1 ? it->h : b, it->border_color[e]);
        }
        break;
    case IT_TEXT:
    case IT_MARKER: {
        unsigned color = print_ink(s, it->color), solid = color_alpha(color);
        int base = y + it->base, odd = 0, cut = it->clipped && (it->x < at.clip[0] || it->x + it->w > at.clip[2] + 1 || y < at.clip[1] - 2 || y + it->h > at.clip[3] + 2);
        if (!solid) break;
        if (cut) pdfout_clip(s->o, sheet_x(s, at.clip[0]), sheet_y(s, at.clip[1]), (at.clip[2] - at.clip[0]) * s->k, (at.clip[3] - at.clip[1]) * s->k);
        font_to_pdf(s->o, sheet_x(s, it->x), sheet_y(s, base), pool + it->text, it->len, it->face, it->bold, it->italic, it->size / 64.0 * s->k, (255 - solid) << 24 | (color & 0xFFFFFF), &odd);
        if (cut) pdfout_unclip(s->o);
        if (odd) print_painted(s, order, &at, 0), ++*odd_rows;
        double thick = it->size >= 24 * 64 ? 2 : 1;
        if (it->underline) print_box(s, &at, it->x, base + (it->size / 64 + 8) / 10, it->w, thick, color);
        if (it->strike) print_box(s, &at, it->x, base - it->base * 3 / 10, it->w, thick, color);
        if (it->link < 0) break;
        if (print_link.link == it->link + 1 && print_link.y == y && it->x >= print_link.x && it->x < print_link.x + print_link.w + it->h) print_link.w = it->x + it->w - print_link.x;
        else {
            print_link_end(s);
            print_link.link = it->link + 1, print_link.x = it->x, print_link.y = y, print_link.w = it->w, print_link.h = it->h;
        }
        break;
    }
    default: print_painted(s, order, &at, 0);
    }
}

/* Where the sheet that begins at `top` has to end, so that no line of text
   and no picture that would fit is cut in two. */
static int print_break(int top, int high) {
    int end = top + high;
    for (int again = 1, round = 0; again && round < 50; round++) {
        again = 0;
        for (int i = 0; i < item_count; i++) {
            const Item *it = &items[i];
            if (it->kind != IT_TEXT && it->kind != IT_MARKER && it->kind != IT_IMAGE && it->kind != IT_CONTROL) continue;
            int y = it->y, b = it->y + it->h;
            if (it->clipped && (y >= it->clip[3] || b <= it->clip[1])) continue;
            if (y >= end || b <= end || y <= top + high / 3 || it->w <= 0) continue;
            end = y;
            again = 1;
        }
    }
    return end;
}

/* The page is laid out for the paper: all of it. */
static PdfOut *print_sheets(const PrintJob *job, int width, int high, double k) {
    PdfOut *o = pdfout_new(page_title[0] ? page_title : current_url, "RDX, web browser");
    if (!o) return NULL;
    Paper s = {job, o, k, 0, 0, width};
    int bottom = 0, sheet = 0, odd = 0;
    seen_moved(document, 0);
    for (int i = 0; i < item_count; i++) {
        int b = items[i].y + items[i].h;
        if (items[i].clipped && b > items[i].clip[3]) b = items[i].clip[3];
        if ((items[i].kind != IT_RECT || job->backgrounds) && b > bottom) bottom = b;
    }
    if (bottom > page_height) bottom = page_height;
    const Node *named = NULL;
    while ((s.top < bottom || !sheet) && sheet < 2000) {
        int end = print_break(s.top, high);
        s.high = end - s.top;
        pdfout_page(o, job->w, job->h);
        if (job->backgrounds && (page_bg & 0xFFFFFF) != 0xFFFFFF) pdfout_box(o, job->x, job->y, job->wide, high * k, page_bg & 0xFFFFFF);
        for (int i = 0; i < paint_count; i++) print_item(&s, i, &odd);
        print_link_end(&s);
        /* Headings, for the table of contents. */
        for (int i = 0; i < item_count; i++) {
            const Item *it = &items[i];
            if (it->kind != IT_TEXT || it->y < s.top || it->y >= end) continue;
            const Node *n = it->node;
            while (n && n != document && !(n->type == NODE_ELEMENT && n->tag[0] == 'h' && n->tag[1] >= '1' && n->tag[1] <= '3' && !n->tag[2])) n = n->parent;
            if (!n || n == document || n == named) continue;
            named = n;
            char title[200] = "";
            size_t have = 0;
            for (const Node *d = n; d; d = next_in_tree((Node *)d, (Node *)n))
                for (int c = 0; d->type == NODE_TEXT && c < d->text_len && have < sizeof(title) - 1; c++) {
                    char ch = is_space(d->text[c]) ? ' ' : d->text[c];
                    if (ch != ' ' || (have && title[have - 1] != ' ')) title[have++] = ch, title[have] = 0;
                }
            utf8_trim(title);
            pdfout_heading(o, title, n->tag[1] - '1', sheet_y(&s, it->y));
        }
        print_foot(job, o, ++sheet);
        s.top = end;
    }
    paint_opacity = 255;
    return o;
}

/* Lay it out for the paper, print, and lay it out for the window again. */
static int print_run(const PrintJob *job) {
    int was_w = layout_viewport_w, was_h = layout_viewport_h, dark = css_dark, zoom = page_zoom, width = (int)(job->wide * 96 / 72), had = width;
    double k = 72 / 96.0;
    printing = 1;
    css_dark = 0;
    page_zoom = 100;
    for (int round = 0; round < 2; round++) {
        layout_viewport_w = width;
        layout_viewport_h = (int)(job->high / k);
        sheets_again = 1;
        relayout();
        int right = 0; /* too wide for the paper: everything smaller */
        for (int i = 0; i < item_count; i++) {
            const Item *it = &items[i];
            int r = it->x + it->w;
            if (it->clipped && r > it->clip[2]) r = it->clip[2];
            if (it->kind != IT_RECT && r > right) right = r;
        }
        if (round || right <= width + 4) break;
        width = right < had * 2 ? right : had * 2;
        k = job->wide / width;
    }
    int bad = print_finish(job, print_sheets(job, width, (int)(job->high / k), k));
    printing = 0;
    css_dark = dark;
    page_zoom = zoom;
    layout_viewport_w = was_w, layout_viewport_h = was_h;
    sheets_again = 1;
    relayout();
    return bad;
}

static void print_page(void) {
    PrintJob job;
    if (!document || !win) return;
    if (!print_ask(win, NULL, page_title[0] ? page_title : "Page", 1, &job)) {
        draw();
        return;
    }
    strcpy(status_text, "Printing...");
    draw_status();
    gui_update(win, 0, H - STATUS, W, STATUS);
    int bad = print_run(&job);
    snprintf(status_text, sizeof(status_text), bad ? "Not printed" : "Printed: %s", job.path);
    if (scroll > max_scroll()) scroll = max_scroll();
    draw();
}
