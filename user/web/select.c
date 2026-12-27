/* web/select.c - choosing text: on the page, by dragging, to copy it as
   plain and as formatted text; and in the fields of forms, with a caret.
   Part of the browser. */

static void resolve_url(const char *base, const char *ref, char *out, size_t max); /* (fetch.c) */
static const char *page_base(void); /* (browser.c) */
static int far_from(int a, int b) { return a > b ? a - b : b - a; }

/* ---------------------------------------------------------------- on the page */

/* An end of the selection: a place in a piece of text. The page may be laid
   out anew meanwhile, so it is kept as "the so-many-th piece of this
   element"; the pointer is only compared, never followed. */
typedef struct {
    const Node *node;
    int nth, off;
    int item; /* as things are now */
} SelEnd;

static SelEnd sel_a, sel_b; /* where it was begun, and the other end */
static int sel_on, sel_pass, sel_drag, sel_px, sel_py;

static void sel_set(SelEnd *e, int item, int off) {
    e->node = items[item].node;
    e->nth = 0;
    e->off = off;
    e->item = item;
    for (int i = 0; i < item; i++) e->nth += items[i].kind == IT_TEXT && items[i].node == e->node;
    sel_pass = layout_pass;
}

static int sel_find(SelEnd *e) {
    int nth = e->nth;
    for (int i = 0; i < item_count; i++)
        if (items[i].kind == IT_TEXT && items[i].node == e->node && !nth--) {
            e->item = i;
            return e->off <= items[i].len;
        }
    return 0;
}

/* The selection in the order of the page. 0: there is none (any more). */
static int sel_ends(SelEnd *from, SelEnd *to) {
    if (!sel_on) return 0;
    if (sel_pass != layout_pass) {
        sel_on = sel_find(&sel_a) && sel_find(&sel_b);
        sel_pass = layout_pass;
        if (!sel_on) return 0;
    }
    int turned = sel_a.item > sel_b.item || (sel_a.item == sel_b.item && sel_a.off > sel_b.off);
    *from = turned ? sel_b : sel_a;
    *to = turned ? sel_a : sel_b;
    return from->item != to->item || from->off != to->off;
}

/* Which part of piece `i` is chosen; 0: nothing. */
static int sel_part(const SelEnd *from, const SelEnd *to, int i, int *a, int *b) {
    if (i < from->item || i > to->item) return 0;
    *a = i == from->item ? from->off : 0;
    *b = i == to->item ? to->off : items[i].len;
    return *b > *a;
}

static int item_text_w(const Item *it, int len) { return font_width(it->face, it->bold, it->italic, it->size, pool + it->text, len); }

/* (called while the page is drawn, before the letters) */
static void sel_paint(canvas *v, const SelEnd *from, const SelEnd *to, int i, int x, int y) {
    int a, b;
    if (!sel_part(from, to, i, &a, &b)) return;
    const Item *it = &items[i];
    int x0 = item_text_w(it, a), x1 = b == it->len && i < to->item ? it->w : item_text_w(it, b), gap = 0;
    if (b == it->len && i < to->item) { /* on to the next word of the line */
        const Item *next = &items[i + 1];
        if (next->kind == IT_TEXT && next->y < it->y + it->h && next->y + next->h > it->y && next->x > it->x + it->w && next->x - it->x - it->w < it->size / 64) gap = next->x - it->x - it->w;
    }
    unsigned keep = paint_opacity;
    paint_opacity = 255;
    paint_fill(v, x + zoomed(x0), y, zoomed(x1 + gap) - zoomed(x0), zoomed(it->h), 0x8C3390FF);
    paint_opacity = keep;
}

/* The piece of text at page point (px, py), or the nearest; -1: there is none. */
static int sel_at(int px, int py, int at, int *off, int *near) {
    int best = -1;
    long long least = 1LL << 60;
    for (int i = 0; i < item_count; i++) {
        const Item *it = &items[i];
        if (it->kind != IT_TEXT || !it->len || it->w <= 0) continue;
        if (it->node && it->node->type == NODE_ELEMENT && (!it->node->style.alpha || it->node->style.hidden)) continue;
        int y = py - (it->node ? seen_moved(it->node, at) : 0);
        if (it->clipped && (it->x >= it->clip[2] || it->x + it->w <= it->clip[0] || it->y >= it->clip[3] || it->y + it->h <= it->clip[1])) continue;
        long long dx = px < it->x ? it->x - px : px > it->x + it->w ? px - it->x - it->w : 0;
        long long dy = y < it->y ? it->y - y : y > it->y + it->h ? y - it->y - it->h : 0;
        long long far = dy * 10000 + dx;
        if (far < least) least = far, best = i;
    }
    if (best < 0) return -1;
    const Item *it = &items[best];
    const char *t = pool + it->text;
    *near = least < 12;
    *off = 0;
    for (int k = 0; k < it->len;) { /* the gap between two letters that is nearest */
        int next = (int)utf8_next(t, it->len, k), a = item_text_w(it, k), b = item_text_w(it, next);
        if (px - it->x < (a + b) / 2) break;
        *off = k = next;
    }
    return best;
}

/* The nearest element around a piece of text that is a block of its own. */
static const Node *sel_block(const Node *n) {
    while (n && n->parent && (n->type != NODE_ELEMENT || n->style.display == D_INLINE)) n = n->parent;
    return n;
}

typedef struct {
    char *s;
    int len, cap;
} Grown;
static void put_n(Grown *g, const char *s, int n) {
    if (!grow((void **)&g->s, &g->cap, g->len + n + 1, 1)) return;
    memcpy(g->s + g->len, s, (size_t)n);
    g->s[g->len += n] = 0;
}
static void put_s(Grown *g, const char *s) { put_n(g, s, (int)strlen(s)); }
static void put_html(Grown *g, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        if (s[i] == '<') put_s(g, "&lt;");
        else if (s[i] == '&') put_s(g, "&amp;");
        else if (s[i] == '"') put_s(g, "&quot;");
        else put_n(g, s + i, 1);
    }
}

/* What is chosen, as plain text and (html not NULL) as simple HTML. */
static char *sel_text(Grown *html) {
    SelEnd from, to;
    Grown out = {0};
    if (!sel_ends(&from, &to)) return NULL;
    const Item *last = NULL;
    const Node *block = NULL;
    const char *tag = NULL;
    for (int i = from.item; i <= to.item; i++) {
        int a, b;
        const Item *it = &items[i];
        if (it->kind != IT_TEXT || !sel_part(&from, &to, i, &a, &b)) continue;
        if (it->node && it->node->type == NODE_ELEMENT && it->node->style.hidden) continue;
        const Node *in = sel_block(it->node);
        int same_line = last && it->y < last->y + last->h && it->y + it->h > last->y;
        int apart = last && (!same_line || it->x - last->x - item_text_w(last, last->len) > 1);
        if (last && in != block) put_s(&out, same_line ? "\t" : "\n");
        else if (apart) put_s(&out, " ");
        put_n(&out, pool + it->text + a, b - a);
        if (html) {
            if (in != block) {
                if (tag) put_s(html, "</"), put_s(html, tag), put_s(html, ">\n");
                tag = "p";
                static const char *const KNOWN[] = {"h1", "h2", "h3", "h4", "h5", "h6", "li", "pre"};
                for (int k = 0; in && in->type == NODE_ELEMENT && k < 8; k++)
                    if (is(in->tag, KNOWN[k])) tag = KNOWN[k];
                put_s(html, "<"), put_s(html, tag), put_s(html, ">");
            } else if (apart) {
                put_s(html, " ");
            }
            int link = it->link >= 0 && it->link < link_count, bold = it->bold && tag && tag[0] != 'h';
            if (link) {
                static char full[2048];
                resolve_url(page_base(), links[it->link], full, sizeof(full));
                put_s(html, "<a href=\""), put_html(html, full, (int)strlen(full)), put_s(html, "\">");
            }
            if (bold) put_s(html, "<b>");
            if (it->italic) put_s(html, "<i>");
            put_html(html, pool + it->text + a, b - a);
            if (it->italic) put_s(html, "</i>");
            if (bold) put_s(html, "</b>");
            if (link) put_s(html, "</a>");
        }
        block = in;
        last = it;
    }
    if (html && tag) put_s(html, "</"), put_s(html, tag), put_s(html, ">\n");
    return out.s;
}

/* 1 if there was something to copy. */
static int sel_copy(void) {
    Grown html = {0};
    char *text = sel_text(&html);
    if (text) gui_clipboard_set_formatted(text, (int)strlen(text), html.s);
    free(html.s);
    free(text);
    return text != NULL;
}

static void sel_all(void) {
    int first = -1, last = -1;
    for (int i = 0; i < item_count; i++)
        if (items[i].kind == IT_TEXT && items[i].len) {
            if (first < 0) first = i;
            last = i;
        }
    if (first < 0) return;
    sel_set(&sel_a, first, 0);
    sel_set(&sel_b, last, items[last].len);
    sel_on = 1;
}

/* The button went down at (px, py) of the page. 1: what is seen changes. */
static int sel_press(int px, int py, int at, int extend) {
    static u64 when;
    static int wx, wy;
    int off, near, was = sel_on, i = sel_at(px, py, at, &off, &near);
    int twice = uptime_ms() - when < 450 && far_from(px, wx) < 5 && far_from(py, wy) < 5;
    when = uptime_ms(), wx = px, wy = py;
    sel_drag = i >= 0;
    sel_px = px, sel_py = py;
    if (i < 0) return 0;
    if (extend && was) {
        sel_set(&sel_b, i, off);
        return 1;
    }
    sel_on = 0;
    sel_set(&sel_a, i, off);
    if (twice && near) { /* a double click: the word */
        const char *t = pool + items[i].text;
        int a = off, b = off;
#define IN_WORD(c) (((c) >= '0' && (c) <= '9') || (((c) | 32) >= 'a' && ((c) | 32) <= 'z') || (c) == '_' || ((c) & 0x80))
        while (a > 0 && IN_WORD(t[a - 1])) a--;
        while (b < items[i].len && IN_WORD(t[b])) b++;
#undef IN_WORD
        sel_set(&sel_a, i, a);
        sel_set(&sel_b, i, b);
        sel_on = b > a;
        sel_drag = 0;
        when = 0;
        return 1;
    }
    return was;
}

/* The pointer moved on with the button down. */
static int sel_move(int px, int py, int at) {
    int off, near;
    if (!sel_drag || (!sel_on && far_from(px, sel_px) < 4 && far_from(py, sel_py) < 4)) return 0;
    if (sel_pass != layout_pass && !sel_find(&sel_a)) return sel_drag = sel_on = 0;
    int i = sel_at(px, py, at, &off, &near);
    if (i < 0 || (sel_on && sel_pass == layout_pass && sel_b.item == i && sel_b.off == off)) return 0;
    sel_set(&sel_b, i, off);
    return sel_on = 1;
}

/* ---------------------------------------------------------------- in a field */

static const Node *field_node;           /* the field these are about */
static int field_at, field_from, field_len; /* the caret; the other end of what is chosen, or -1; how long the text was */
static int field_drag;

static void field_look(const Node *n) {
    int len = n->value ? (int)strlen(n->value) : 0;
    if (field_node != n || len != field_len) { /* another one, or a script wrote into it */
        field_node = n;
        field_at = len;
        field_from = -1;
    }
    field_len = len;
}

static int field_chosen(int *a, int *b) {
    if (field_from < 0 || field_from == field_at) return 0;
    *a = field_from < field_at ? field_from : field_at;
    *b = field_from < field_at ? field_at : field_from;
    return 1;
}

/* Going through the letters of a text area as they are laid out in `width`:
   where offset `at` is; or, at < 0, which offset is nearest to (*row, *x). */
static int area_walk(const Node *n, int width, int at, int *row, int *x) {
    const char *t = n->value ? n->value : "";
    int len = (int)strlen(t), r = 0, col = 0;
    for (int i = 0;;) {
        if (at >= 0 && i == at) {
            *row = r, *x = col;
            return i;
        }
        if (i >= len) return len;
        int next = (int)utf8_next(t, len, i), w = t[i] == '\n' ? 0 : text_w(&n->style, t + i, next - i);
        if (t[i] != '\n' && col + w > width && col) {
            r++;
            col = 0;
            if (at >= 0 && i == at) continue;
        }
        if (at < 0 && (r > *row || (r == *row && (t[i] == '\n' || *x < col + w / 2)))) return i;
        if (t[i] == '\n') r++, col = 0;
        else col += w;
        i = next;
    }
}

static int area_first_row(const Node *n, int width, int rows) { /* so that the caret is seen */
    int row = 0, x;
    if (n != focused_node) return 0;
    field_look(n);
    area_walk(n, width, field_at, &row, &x);
    return row >= rows ? row - rows + 1 : 0;
}

/* What a one-line field shows: where it begins in the text, and its end. */
static int field_first(const Node *n, const char *t, int len, int width, int *end) {
    int from = 0, caret = n == focused_node ? field_at : 0;
    if (caret > len) caret = len;
    if (caret > 400) from = (int)utf8_prev(t, caret - 400);
    while (from < caret && text_w(&n->style, t + from, caret - from) > width - 2) from = (int)utf8_next(t, len, from);
    *end = len - from > 600 ? (int)utf8_next(t, len, from + 600) : len;
    while (*end > caret && *end > from && text_w(&n->style, t + from, *end - from) > width) *end = (int)utf8_prev(t, *end);
    return from;
}

/* A click (or, more: dragging, or Shift) at (px, py) of the page, in a field. */
static void field_click(const Node *n, int px, int py, int more) {
    const Item *it = NULL;
    for (int i = 0; i < item_count && !it; i++)
        if (items[i].kind == IT_CONTROL && items[i].node == n) it = &items[i];
    if (!it) return;
    field_look(n);
    const char *t = n->value ? n->value : "";
    int to, end, x = px - it->x, lh = line_metrics(&n->style, NULL);
    if (is(n->tag, "textarea")) {
        int row = (py - it->y) / (lh > 0 ? lh : 1) + area_first_row(n, it->w, it->h / (lh > 0 ? lh : 1));
        if (row < 0) row = 0;
        to = area_walk(n, it->w, -1, &row, &x);
    } else {
        to = field_first(n, t, field_len, it->w, &end);
        for (int from = to; to < end;) {
            int next = (int)utf8_next(t, end, to);
            if (x < (text_w(&n->style, t + from, to - from) + text_w(&n->style, t + from, next - from)) / 2) break;
            to = next;
        }
    }
    if (!more) field_from = -1;
    else if (field_from < 0) field_from = field_at;
    field_at = to;
}

/* A key for a field. 0: it does not know it; 1: only the caret moved; 2:
   the text is another. */
static int field_key(Node *n, int k, int mods) {
    field_look(n);
    int area = is(n->tag, "textarea"), a, b, len = field_len;
    int moves = k == KEY_LEFT || k == KEY_RIGHT || k == KEY_HOME || k == KEY_END || (area && (k == KEY_UP || k == KEY_DOWN));
    if (k == CTRL('A')) {
        field_from = 0;
        field_at = len;
        return 1;
    }
    if (moves) {
        const Item *it = NULL;
        for (int i = 0; i < item_count && !it; i++)
            if (items[i].kind == IT_CONTROL && items[i].node == n) it = &items[i];
        int had = field_chosen(&a, &b);
        if (mods & MOD_SHIFT) {
            if (field_from < 0) field_from = field_at;
        } else {
            field_from = -1;
            if (had && (k == KEY_LEFT || k == KEY_RIGHT)) {
                field_at = k == KEY_LEFT ? a : b;
                return 1;
            }
        }
        const char *t = n->value ? n->value : "";
        if (k == KEY_LEFT) field_at = (int)utf8_prev(t, field_at);
        else if (k == KEY_RIGHT) field_at = (int)utf8_next(t, len, field_at);
        else if (!area) field_at = k == KEY_HOME ? 0 : len;
        else if (it) {
            int row = 0, x = 0;
            area_walk(n, it->w, field_at, &row, &x);
            if (k == KEY_UP) row--;
            if (k == KEY_DOWN) row++;
            if (k == KEY_HOME) x = 0;
            if (k == KEY_END) x = 1 << 20;
            if (row < 0) field_at = 0;
            else field_at = area_walk(n, it->w, -1, &row, &x);
        }
        return 1;
    }
    char typed[5] = "\n", *put = NULL;
    int put_len = 0;
    if (k == CTRL('C') || k == CTRL('X')) {
        char type[16] = "";
        attr(n, "type", type, sizeof(type));
        if (!field_chosen(&a, &b) || !strcasecmp_word(type, "password")) return 1;
        gui_clipboard_set(n->value + a, b - a);
        if (k == CTRL('C')) return 1;
    } else if (k == CTRL('V')) {
        if (!(put = malloc(GUI_CLIPBOARD_MAX + 1))) return 1;
        int got = gui_clipboard_get(put, GUI_CLIPBOARD_MAX + 1);
        for (int i = 0; i < got; i++)
            if ((unsigned char)put[i] >= 32 || (area && (put[i] == '\n' || put[i] == '\t'))) put[put_len++] = put[i];
            else if (put[i] == '\n' && put_len && i + 1 < got) put[put_len++] = ' ';
        if (!put_len) {
            free(put);
            return 1;
        }
    } else if (key_types(k) || (k == '\n' && area)) {
        put_len = k == '\n' ? 1 : key_text(k, typed);
    } else if (k == CTRL('U')) {
        field_from = 0;
        field_at = len;
    } else if (k != 8 && k != KEY_DELETE) {
        return 0;
    }
    if (!field_chosen(&a, &b)) {
        a = b = field_at;
        if (k == 8 && a > 0) a = (int)utf8_prev(n->value, a);
        if (k == KEY_DELETE && b < len) b = (int)utf8_next(n->value, len, b);
    }
    if (a == b && !put_len) return 1;
    char most[12] = "";
    if (put_len && attr(n, "maxlength", most, sizeof(most)) && atoi(most) > 0) {
        int room = atoi(most) - (len - (b - a));
        const char *from = put ? put : typed;
        while (put_len > 0 && put_len > room) put_len = (int)utf8_prev(from, put_len);
    }
    char *now = malloc((size_t)(len - (b - a) + put_len + 1));
    if (now) {
        if (n->value) memcpy(now, n->value, (size_t)a);
        memcpy(now + a, put ? put : typed, (size_t)put_len);
        memcpy(now + a + put_len, n->value ? n->value + b : "", (size_t)(len - b));
        field_len = len - (b - a) + put_len;
        now[field_len] = 0;
        free(n->value);
        n->value = now;
        field_at = a + put_len;
        field_from = -1;
    }
    free(put);
    return 2;
}
