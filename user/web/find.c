/* web/find.c - finding words on the page (Ctrl+F): a small card at the top
   right of the page, and every place marked. Part of the browser.

   All text that can be seen is put into one long string in small letters,
   with a space where words are apart and a line end between blocks, and
   for each byte of it where it came from. */

#pragma clang section bss="" data=""

typedef struct {
    int item, off;   /* where it begins: a piece of text, a byte in it */
    int last, end;   /* the piece it ends in, and the byte after it there */
} Found;

static int find_open, find_typing; /* the card is there; the keys go to it */
static char find_words[200];
static int find_caret, find_hot;
static Found *finds;
static int find_count, find_cap, find_now;
static int find_pass = -1, find_realm; /* the layout these are of */

typedef struct {
    int item;
    int off;
} FindFrom;

static void find_look(void) {
    char *all = NULL;
    FindFrom *from = NULL;
    int len = 0, cap = 0, from_cap = 0, last = -1;
    const Node *block = NULL;
    char want[2 * sizeof(find_words)];
    int want_len = 0;
    find_count = 0;
    find_pass = layout_pass;
    find_realm = realm_now;
    for (int i = 0, n = (int)strlen(find_words); i < n;) {
        unsigned code;
        i += utf8_get(find_words + i, n - i, &code);
        want_len += utf8_put(want + want_len, utf8_lower(code));
    }
    if (!want_len) return;
    for (int i = 0; i < item_count; i++) {
        const Item *it = &items[i];
        if (it->kind != IT_TEXT || !it->len) continue;
        if (it->node && it->node->type == NODE_ELEMENT && (it->node->style.hidden || !it->node->style.alpha)) continue;
        if (!grow((void **)&all, &cap, len + it->len * 4 + 8, 1) || !grow((void **)&from, &from_cap, len + it->len * 4 + 8, sizeof(FindFrom))) break;
        const Node *in = sel_block(it->node);
        if (last >= 0) {
            const Item *was = &items[last];
            int same_line = it->y < was->y + was->h && it->y + it->h > was->y;
            if (in != block || !same_line || it->x - was->x - was->w > 1) {
                from[len] = (FindFrom){last, was->len};
                all[len++] = in != block ? '\n' : ' ';
            }
        }
        block = in;
        last = i;
        const char *t = pool + it->text;
        for (int at = 0, next; at < it->len; at = next) {
            unsigned code;
            char out[8];
            next = at + utf8_get(t + at, it->len - at, &code);
            int n = code == 0xA0 ? 1 : utf8_put(out, utf8_lower(code));
            if (code == 0xA0) out[0] = ' ';
            for (int k = 0; k < n; k++) {
                from[len] = (FindFrom){i, at};
                all[len++] = out[k];
            }
        }
    }
    for (int at = 0; at + want_len <= len; at++) {
        if (all[at] != want[0] || memcmp(all + at, want, (size_t)want_len)) continue;
        if (!grow((void **)&finds, &find_cap, find_count + 1, sizeof(Found))) break;
        FindFrom a = from[at], z = from[at + want_len - 1];
        int to = z.off < items[z.item].len ? (int)utf8_next(pool + items[z.item].text, items[z.item].len, z.off) : z.off;
        finds[find_count++] = (Found){a.item, a.off, z.item, to};
        at += want_len - 1;
    }
    free(all);
    free(from);
    if (find_now >= find_count) find_now = find_count ? find_count - 1 : 0;
}

static void find_fresh(void) {
    if (find_open && (find_pass != layout_pass || find_realm != realm_now)) find_look();
}

/* (called while the page is drawn, before the letters) */
static void find_paint(canvas *v, int i, int x, int y) {
    int low = 0, high = find_count;
    while (low < high) { /* the first that ends here or later */
        int mid = (low + high) / 2;
        if (finds[mid].last < i) low = mid + 1;
        else high = mid;
    }
    const Item *it = &items[i];
    for (; low < find_count && finds[low].item <= i; low++) {
        const Found *f = &finds[low];
        int a = f->item == i ? f->off : 0, b = f->last == i ? f->end : it->len;
        if (b <= a) continue;
        int x0 = zoomed(item_text_w(it, a)), x1 = b == it->len ? zoomed(it->w) : zoomed(item_text_w(it, b));
        unsigned keep = paint_opacity;
        paint_opacity = 255;
        paint_fill(v, x + x0, y, x1 - x0, zoomed(it->h), low == find_now ? 0x40FF8A00 : 0x80FFD21E);
        paint_opacity = keep;
    }
}

/* Bring the present one into sight. */
static void find_show(void) {
    find_fresh();
    if (!find_count) return;
    const Node *n = items[finds[find_now].item].node;
    for (Node *a = n ? n->parent : NULL; a && a != document; a = a->parent) { /* the scrolling boxes around it first */
        const Item *it = &items[finds[find_now].item];
        int in_h = a->h - a->style.border[0] - a->style.border[2], y = it->y - a->y - a->style.border[0];
        if (a->type != NODE_ELEMENT || !cuts_off(a) || a->scroll_h <= in_h || (y >= 0 && y + it->h <= in_h)) continue;
        if (scroll_element(a, a->scroll_left, a->scroll_top + y - in_h / 3)) {
            relayout();
            find_look();
            if (!find_count) return;
        }
    }
    const Item *it = &items[finds[find_now].item];
    int y = it->y + (it->node ? seen_moved(it->node, scroll) : 0) - scroll;
    if (y < 50 || y + it->h > view_height() - 10) {
        scroll = it->y - view_height() / 3;
        if (scroll > max_scroll()) scroll = max_scroll();
        if (scroll < 0) scroll = 0;
        page_scroll_y = scroll;
        page_scrolled = 1;
    }
}

static void find_step(int by) {
    find_fresh();
    if (find_count) find_now = (find_now + by + find_count) % find_count;
    find_show();
    draw();
}

static void find_begin(void) {
    SelEnd a, b;
    if (sel_ends(&a, &b) && a.item == b.item && b.off - a.off < (int)sizeof(find_words)) { /* what is chosen is looked for */
        memcpy(find_words, pool + items[a.item].text + a.off, (size_t)(b.off - a.off));
        find_words[b.off - a.off] = 0;
    }
    editing = 0;
    focused_node = NULL;
    find_open = find_typing = 1;
    find_caret = (int)strlen(find_words);
    find_now = 0;
    find_look();
    /* the first one from here on */
    while (find_now < find_count && items[finds[find_now].item].y < scroll) find_now++;
    if (find_now >= find_count) find_now = 0;
    find_show();
    draw();
}

static void find_end(void) {
    find_fresh();
    if (find_open && find_count) { /* the last one stays chosen: it can be copied */
        const Found *f = &finds[find_now];
        sel_set(&sel_a, f->item, f->off);
        sel_set(&sel_b, f->last, f->end);
        sel_on = 1;
    }
    find_open = find_typing = find_count = 0;
    find_pass = -1;
    draw();
}

/* ---- the card ---- */

#define FIND_W 366
#define FIND_H 42
static int find_x(void) { return PAGE_W - FIND_W - 14; }

/* 1 the field, 2 back, 3 on, 4 close; 0: beside the card, 5: on it. */
static int find_at(int x, int y) {
    x -= find_x();
    y -= BAR + 6;
    if (!find_open || x < 0 || y < 0 || x >= FIND_W || y >= FIND_H) return 0;
    if (y >= 7 && y < 35) {
        if (x >= 8 && x < 198) return 1;
        for (int i = 0; i < 3; i++)
            if (x >= FIND_W - 98 + i * 31 && x < FIND_W - 98 + i * 31 + 28) return 2 + i;
    }
    return 5;
}

static void find_draw(void) {
    static const char *const SIGNS[3] = {"\xE2\x96\xB2", "\xE2\x96\xBC", "\xC3\x97"};
    if (!find_open) return;
    canvas *c = &win->pixels;
    int x = find_x(), y = BAR + 6;
    ui_card(c, x, y, FIND_W, FIND_H);
    ui_field(c, x + 8, y + 7, 190, 28, find_words, find_typing ? find_caret : -1, "Find on this page");
    char text[40] = "";
    if (find_words[0]) {
        if (find_count) snprintf(text, sizeof(text), "%d of %d", find_now + 1, find_count);
        else strcpy(text, "nothing");
    }
    ui_text_fit(c, x + 204, y + 13, 62, text, 12, 0, find_words[0] && !find_count ? ui_theme(0xB02A1E) : UI_FAINT);
    for (int i = 0; i < 3; i++) {
        int off = i < 2 && !find_count, size = i == 2 ? 16 : 11, bx = x + FIND_W - 98 + i * 31;
        ui_button(c, bx, y + 7, 28, 28, "", off ? UI_OFF : find_hot == i + 2 ? UI_LIT : 0);
        ui_text(c, bx + (28 - ui_text_width(SIGNS[i], size, 0)) / 2, y + 7 + (28 - size * 5 / 4) / 2, SIGNS[i], size, 0, off ? ui_theme(0xA3AEBD) : UI_BLUE);
    }
}

static void find_press(int x, int y) {
    int on = find_at(x, y);
    find_typing = on != 4;
    if (on == 1) { /* the caret goes where the click was */
        char part[sizeof(find_words)];
        strcpy(part, find_words);
        find_caret = (int)strlen(part);
        while (find_caret > 0 && ui_text_width(part, UI_SIZE, 0) > x - find_x() - 13) {
            find_caret = (int)utf8_prev(part, find_caret);
            part[find_caret] = 0;
        }
        draw();
    }
    if (on == 2) find_step(-1);
    if (on == 3) find_step(1);
    if (on == 4) find_end();
}

/* A key while the card has them. 0: it is not for it. */
static int find_key(int k, int mods) {
    if (!find_open || !find_typing || editing) return 0;
    if (k == KEY_ESCAPE) {
        find_end();
        return 1;
    }
    if (k == '\n' || k == KEY_DOWN || k == KEY_UP) {
        find_step(k == KEY_UP || (mods & MOD_SHIFT) ? -1 : 1);
        return 1;
    }
    if (k == KEY_PAGE_DOWN || k == KEY_PAGE_UP) return 0;
    if (k == CTRL('V')) {
        char clip[sizeof(find_words)];
        int got = gui_clipboard_get(clip, sizeof(clip)), n = (int)strlen(find_words), kept = 0;
        for (int i = 0; i < got && clip[i] != '\n'; i++)
            if ((unsigned char)clip[i] >= 32) clip[kept++] = clip[i];
        if (n + kept < (int)sizeof(find_words)) {
            memmove(find_words + find_caret + kept, find_words + find_caret, (size_t)(n - find_caret + 1));
            memcpy(find_words + find_caret, clip, (size_t)kept);
            find_caret += kept;
        }
    } else if (k == CTRL('U') || k == CTRL('A')) {
        find_words[find_caret = 0] = 0;
    } else if (!text_edit(find_words, sizeof(find_words), &find_caret, k)) {
        return k < ' ' || k >= KEY_SPECIAL ? 0 : 1;
    }
    find_now = 0;
    find_look();
    while (find_now < find_count && items[finds[find_now].item].y < scroll) find_now++;
    if (find_now >= find_count) find_now = 0;
    find_show();
    draw();
    return 1;
}
