/* textbox.c - text of several lines that is written into a window. */
#include "textbox.h"
#include "ui.h"

#define UNDO_MOST 100
#define INDENT 24 /* the box of a line to tick off */
#define MARKER 4  /* "[ ] " */

static int marker(const char *s) {
    if (s[0] != '[' || !s[1] || s[2] != ']' || s[3] != ' ') return 0;
    return s[1] == ' ' ? 1 : s[1] == 'x' || s[1] == 'X' ? 2 : 0;
}

/* ---- the text ---- */

static void forget_undo(textbox *t) {
    for (int i = 0; i < t->undo_count; i++) free(t->undo[i].text);
    t->undo_count = t->undo_at = 0;
}

static void remember(textbox *t) {
    if (!t->undo && !(t->undo = calloc(UNDO_MOST, sizeof(*t->undo)))) return;
    while (t->undo_count > t->undo_at + 1) free(t->undo[--t->undo_count].text); /* (what was taken back is gone) */
    if (t->undo_count == UNDO_MOST) {
        free(t->undo[0].text);
        memmove(&t->undo[0], &t->undo[1], sizeof(*t->undo) * (UNDO_MOST - 1));
        t->undo_count--;
    }
    char *copy = malloc((size_t)t->len + 1);
    if (!copy) return;
    memcpy(copy, t->text, (size_t)t->len + 1);
    t->undo[t->undo_count].text = copy;
    t->undo[t->undo_count].caret = t->caret;
    t->undo_at = t->undo_count++;
}

static int make_room(textbox *t, int len) {
    if (len < t->room) return 1;
    int room = len + len / 2 + 256;
    char *more = realloc(t->text, (size_t)room);
    if (!more) return 0;
    t->text = more;
    t->room = room;
    return 1;
}

void textbox_set(textbox *t, const char *text) {
    int len = (int)strlen(text);
    if (!make_room(t, len)) return;
    memcpy(t->text, text, (size_t)len + 1);
    t->len = len;
    t->caret = t->mark = t->scroll = t->typing = 0;
    t->goal = -1;
    t->changed++;
    forget_undo(t);
    remember(t);
}

void textbox_free(textbox *t) {
    forget_undo(t);
    free(t->undo);
    free(t->text);
    free(t->lines);
    memset(t, 0, sizeof(*t));
}

/* Put `n` bytes in the place of from..to. */
static int put(textbox *t, int from, int to, const char *s, int n) {
    if (!make_room(t, t->len - (to - from) + n)) return 0;
    memmove(t->text + from + n, t->text + to, (size_t)(t->len - to) + 1);
    memcpy(t->text + from, s, (size_t)n);
    t->len += n - (to - from);
    t->caret = t->mark = from + n;
    t->changed++;
    t->goal = -1;
    return 1;
}

static int put_chosen(textbox *t, const char *s, int n) {
    int from = t->caret < t->mark ? t->caret : t->mark, to = t->caret < t->mark ? t->mark : t->caret;
    return put(t, from, to, s, n);
}

int textbox_undo(textbox *t, int way) {
    int to = t->undo_at + way;
    if (to < 0 || to >= t->undo_count) return 0;
    if (!make_room(t, (int)strlen(t->undo[to].text))) return 0;
    strcpy(t->text, t->undo[to].text);
    t->len = (int)strlen(t->text);
    t->caret = t->mark = t->undo[to].caret;
    if (t->caret > t->len) t->caret = t->mark = t->len;
    t->undo_at = to;
    t->changed++;
    t->typing = 0;
    return 1;
}

/* ---- lines ---- */

static void line_add(textbox *t, int start, int end, int ticks) {
    if (t->line_count == t->line_room) {
        int room = t->line_room * 2 + 32;
        textbox_line *more = realloc(t->lines, sizeof(textbox_line) * (size_t)room);
        if (!more) return;
        t->lines = more;
        t->line_room = room;
    }
    t->lines[t->line_count++] = (textbox_line){start, end, ticks};
}

static void break_lines(textbox *t, int width) {
    if (width < 40) width = 40;
    if (t->broken_width == width && t->broken_change == t->changed && t->lines) return;
    t->line_count = 0;
    char *part = malloc((size_t)t->len + 1);
    if (!part) return;
    for (int p = 0;;) {
        int end = p;
        while (end < t->len && t->text[end] != '\n') end++;
        int ticks = marker(t->text + p), at = ticks ? p + MARKER : p, first = 1;
        do {
            int len = end - at;
            memcpy(part, t->text + at, (size_t)len);
            part[len] = 0;
            int n = len ? ui_text_break(part, width - (ticks ? INDENT : 0), UI_SIZE, 0) : 0;
            if (len && n < 1) n = (int)utf8_next(part, len, 0);
            while (at + n < end && t->text[at + n] == ' ') n++; /* (spaces stay at the end of a line) */
            line_add(t, at, at + n, ticks ? first ? ticks : 3 : 0);
            at += n;
            first = 0;
        } while (at < end);
        if (end >= t->len) break;
        p = end + 1;
    }
    free(part);
    t->broken_width = width;
    t->broken_change = t->changed;
}

int textbox_lines(textbox *t, int width) {
    if (!t->text) return 1;
    break_lines(t, width);
    return t->line_count;
}

static int line_of(const textbox *t, int at) {
    int i = t->line_count - 1;
    while (i > 0 && t->lines[i].start > at) i--;
    return i < 0 ? 0 : i;
}

static int width_to(const textbox *t, const textbox_line *l, int to) {
    char part[1200];
    int n = to - l->start;
    if (n <= 0) return 0;
    if (n > (int)sizeof(part) - 1) n = (int)sizeof(part) - 1;
    memcpy(part, t->text + l->start, (size_t)n);
    part[n] = 0;
    return ui_text_width(part, UI_SIZE, 0);
}

/* The place in a line that is nearest to x (from where its words begin). */
static int place_at(const textbox *t, const textbox_line *l, int x) {
    int best = l->start, before = 0;
    for (int i = l->start; i < l->end;) {
        int next = (int)utf8_next(t->text, t->len, i), after = width_to(t, l, next);
        if (x <= (before + after) / 2) break;
        best = next;
        before = after;
        i = next;
    }
    /* (at the end of a line that goes on: before the space, or it would be on the next) */
    if (best == l->end && best < t->len && t->text[best] != '\n' && best > l->start) best = (int)utf8_prev(t->text, best);
    return best;
}

static void keep_in_view(textbox *t) {
    if (!t->height) return;
    break_lines(t, t->width);
    int y = line_of(t, t->caret) * TEXTBOX_LINE;
    if (y < t->scroll) t->scroll = y;
    if (y + TEXTBOX_LINE > t->scroll + t->height) t->scroll = y + TEXTBOX_LINE - t->height;
}

void textbox_wheel(textbox *t, int steps) {
    int most = t->line_count * TEXTBOX_LINE - t->height;
    t->scroll += steps * 3 * TEXTBOX_LINE;
    if (t->scroll > most) t->scroll = most;
    if (t->scroll < 0) t->scroll = 0;
}

/* ---- keys ---- */

static int paragraph_start(const textbox *t, int at) {
    while (at > 0 && t->text[at - 1] != '\n') at--;
    return at;
}

/* Not inside of the marker of a line to tick off. */
static int beside_marker(const textbox *t, int at, int way) {
    int start = paragraph_start(t, at);
    if (!marker(t->text + start) || at >= start + MARKER) return at;
    if (way < 0 && start > 0) return start - 1;
    return start + MARKER;
}

static int is_word(const textbox *t, int at) {
    unsigned code;
    if (at >= t->len) return 0;
    utf8_get(t->text + at, t->len - at, &code);
    return utf8_letter(code) || code == '_';
}

static int word_way(const textbox *t, int at, int way) {
    if (way > 0) {
        while (at < t->len && !is_word(t, at)) at = (int)utf8_next(t->text, t->len, at);
        while (at < t->len && is_word(t, at)) at = (int)utf8_next(t->text, t->len, at);
    } else {
        while (at > 0 && !is_word(t, (int)utf8_prev(t->text, at))) at = (int)utf8_prev(t->text, at);
        while (at > 0 && is_word(t, (int)utf8_prev(t->text, at))) at = (int)utf8_prev(t->text, at);
    }
    return at;
}

static int done(textbox *t, int typed) {
    if (!typed || !t->typing) remember(t);
    else if (t->undo_at < t->undo_count && t->undo_at > 0) { /* (letters in a row are taken back at once) */
        while (t->undo_count > t->undo_at + 1) free(t->undo[--t->undo_count].text);
        char *copy = malloc((size_t)t->len + 1);
        if (copy) {
            memcpy(copy, t->text, (size_t)t->len + 1);
            free(t->undo[t->undo_at].text);
            t->undo[t->undo_at].text = copy;
            t->undo[t->undo_at].caret = t->caret;
        }
    }
    t->typing = typed;
    keep_in_view(t);
    return 2;
}

static int move_to(textbox *t, int at, int mods, int way) {
    t->caret = beside_marker(t, at, way);
    if (!(mods & MOD_SHIFT)) t->mark = t->caret;
    t->typing = 0;
    keep_in_view(t);
    return 1;
}

void textbox_make_list(textbox *t) {
    int from = t->caret < t->mark ? t->caret : t->mark, to = t->caret < t->mark ? t->mark : t->caret;
    int start = paragraph_start(t, from), all = 1;
    for (int p = start; p <= to; p++) {
        if (p == start || t->text[p - 1] == '\n') all &= marker(t->text + p) != 0;
        if (p >= t->len) break;
    }
    for (int p = start; p <= to;) {
        int has = marker(t->text + p), by = 0;
        if (all) put(t, p, p + MARKER, "", 0), by = -MARKER;
        else if (!has) put(t, p, p, "[ ] ", MARKER), by = MARKER;
        to += by;
        while (p < t->len && t->text[p] != '\n') p++;
        if (p >= t->len) break;
        p++;
    }
    if (to > t->len) to = t->len;
    t->caret = t->mark = beside_marker(t, to < start ? start : to, 1);
    done(t, 0);
}

int textbox_key(textbox *t, int key, int mods) {
    if (!t->text) textbox_set(t, "");
    break_lines(t, t->width ? t->width : 200);
    int from = t->caret < t->mark ? t->caret : t->mark, to = t->caret < t->mark ? t->mark : t->caret, some = to > from;
    int row = line_of(t, t->caret);
    const textbox_line *l = &t->lines[row];
    if (!t->line_count) return 0;
    switch (key) {
    case KEY_LEFT:
        t->goal = -1;
        if (some && !(mods & MOD_SHIFT)) return move_to(t, from, mods, -1);
        return move_to(t, mods & MOD_CTRL ? word_way(t, t->caret, -1) : t->caret > 0 ? (int)utf8_prev(t->text, t->caret) : 0, mods, -1);
    case KEY_RIGHT:
        t->goal = -1;
        if (some && !(mods & MOD_SHIFT)) return move_to(t, to, mods, 1);
        return move_to(t, mods & MOD_CTRL ? word_way(t, t->caret, 1) : t->caret < t->len ? (int)utf8_next(t->text, t->len, t->caret) : t->len, mods, 1);
    case KEY_UP: case KEY_DOWN: case KEY_PAGE_UP: case KEY_PAGE_DOWN: {
        int by = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : (t->height / TEXTBOX_LINE - 1) * (key == KEY_PAGE_UP ? -1 : 1);
        if (t->goal < 0) t->goal = width_to(t, l, t->caret) + (l->ticks ? INDENT : 0);
        int goal = t->goal, next = row + by;
        if (next < 0) return move_to(t, 0, mods, 1);
        if (next >= t->line_count) return move_to(t, t->len, mods, 1);
        move_to(t, place_at(t, &t->lines[next], goal - (t->lines[next].ticks ? INDENT : 0)), mods, 1);
        t->goal = goal;
        return 1;
    }
    case KEY_HOME:
        t->goal = -1;
        return move_to(t, mods & MOD_CTRL ? 0 : l->start, mods, 1);
    case KEY_END:
        t->goal = -1;
        return move_to(t, mods & MOD_CTRL ? t->len : l->end < t->len && t->text[l->end] != '\n' && l->end > l->start ? (int)utf8_prev(t->text, l->end) : l->end, mods, 1);
    case CTRL('A'):
        t->mark = 0;
        t->caret = t->len;
        return 1;
    case CTRL('C'): case CTRL('X'):
        if (!some) return 1;
        gui_clipboard_set(t->text + from, to - from);
        if (key == CTRL('C')) return 1;
        put_chosen(t, "", 0);
        return done(t, 0);
    case CTRL('V'): {
        char *clip = malloc(GUI_CLIPBOARD_MAX);
        if (!clip) return 1;
        int n = gui_clipboard_get(clip, GUI_CLIPBOARD_MAX);
        int k = 0;
        for (int i = 0; i < n; i++)
            if ((unsigned char)clip[i] >= ' ' || clip[i] == '\n' || clip[i] == '\t') clip[k++] = clip[i];
        int ok = k > 0 && put_chosen(t, clip, k);
        free(clip);
        return ok ? done(t, 0) : 1;
    }
    case CTRL('Z'): return textbox_undo(t, mods & MOD_SHIFT ? 1 : -1) ? (keep_in_view(t), 2) : 1;
    case CTRL('Y'): return textbox_undo(t, 1) ? (keep_in_view(t), 2) : 1;
    case '\r': case '\n': {
        int start = paragraph_start(t, from), has = marker(t->text + start);
        if (has && !some && from == start + MARKER && (from == t->len || t->text[from] == '\n')) { /* an empty one ends the list */
            put(t, start, start + MARKER, "", 0);
            return done(t, 0);
        }
        if (!put_chosen(t, has ? "\n[ ] " : "\n", has ? 1 + MARKER : 1)) return 1;
        return done(t, 0);
    }
    case '\b': case 127: case KEY_DELETE:
        if (!some) {
            int start = paragraph_start(t, t->caret);
            if (key != KEY_DELETE) {
                if (!t->caret) return 1;
                if (marker(t->text + start) && t->caret == start + MARKER) from = start; /* the box first */
                else from = mods & MOD_CTRL ? word_way(t, t->caret, -1) : (int)utf8_prev(t->text, t->caret);
            } else {
                if (t->caret >= t->len) return 1;
                to = mods & MOD_CTRL ? word_way(t, t->caret, 1) : (int)utf8_next(t->text, t->len, t->caret);
                if (t->text[t->caret] == '\n' && marker(t->text + to)) to += MARKER; /* (two lines become one) */
            }
        }
        put(t, from, to, "", 0);
        return done(t, 0);
    }
    if (key == '\t' && !(mods & (MOD_CTRL | MOD_ALT))) {
        put_chosen(t, "    ", 4);
        return done(t, 1);
    }
    if (!key_types(key) || key < ' ') return 0;
    char typed[4];
    int n = utf8_put(typed, (unsigned)key);
    if (!put_chosen(t, typed, n)) return 1;
    /* "[] " or "- [ ] " at the beginning of a line is the short way to a box */
    int start = paragraph_start(t, t->caret);
    if (key == ' ' && t->caret == start + 3 && !strncmp(t->text + start, "[] ", 3)) put(t, start, start + 3, "[ ] ", MARKER);
    return done(t, 1);
}

/* ---- the mouse ---- */

int textbox_mouse(textbox *t, int x, int y, int press, int mods) {
    if (!t->text) textbox_set(t, "");
    break_lines(t, t->width ? t->width : 200);
    if (!t->line_count) return 0;
    int row = (y + t->scroll) / TEXTBOX_LINE;
    if (y + t->scroll < 0) row = 0;
    int below = row >= t->line_count;
    if (below) row = t->line_count - 1;
    const textbox_line *l = &t->lines[row];
    if (press && !below && x < INDENT && (l->ticks == 1 || l->ticks == 2)) {
        t->text[l->start - MARKER + 1] = l->ticks == 1 ? 'x' : ' ';
        t->changed++;
        return done(t, 0);
    }
    int at = place_at(t, l, x - (l->ticks ? INDENT : 0));
    t->goal = -1;
    if (press == 2) {
        t->mark = at;
        t->caret = at;
        while (t->mark > l->start && is_word(t, (int)utf8_prev(t->text, t->mark))) t->mark = (int)utf8_prev(t->text, t->mark);
        while (t->caret < l->end && is_word(t, t->caret)) t->caret = (int)utf8_next(t->text, t->len, t->caret);
        return 1;
    }
    t->caret = at;
    if (press && !(mods & MOD_SHIFT)) t->mark = at;
    t->typing = 0;
    keep_in_view(t);
    return 1;
}

/* ---- how it looks ---- */

void textbox_draw(textbox *t, canvas *c, int x, int y, int w, int h, int focus) {
    if (!t->text) textbox_set(t, "");
    t->width = w;
    t->height = h;
    break_lines(t, w);
    int most = t->line_count * TEXTBOX_LINE - h;
    if (t->scroll > most) t->scroll = most;
    if (t->scroll < 0) t->scroll = 0;
    int left = x < 0 ? 0 : x, top = y < 0 ? 0 : y;
    int right = x + w + 4 > c->width ? c->width : x + w + 4, bottom = y + h > c->height ? c->height : y + h;
    if (right <= left || bottom <= top) return;
    canvas v = {c->pixels + (size_t)top * (size_t)c->stride + left, right - left, bottom - top, c->stride};
    x -= left;
    y -= top;
    unsigned ink = t->ink ? t->ink : UI_INK, faint = t->faint ? t->faint : UI_FAINT;
    int from = t->caret < t->mark ? t->caret : t->mark, to = t->caret < t->mark ? t->mark : t->caret, caret = line_of(t, t->caret), done_one = 0;
    for (int i = 0; i < t->line_count; i++) {
        const textbox_line *l = &t->lines[i];
        int ly = y + i * TEXTBOX_LINE - t->scroll, lx = x + (l->ticks ? INDENT : 0);
        if (l->ticks != 3) done_one = l->ticks == 2;
        if (ly + TEXTBOX_LINE <= 0 || ly >= v.height) continue;
        if (l->ticks == 1 || l->ticks == 2) {
            ui_box(&v, x + 1, ly + 1, 15, 15, 3, 0x40FFFFFF, 0x40FFFFFF);
            ui_frame(&v, x + 1, ly + 1, 15, 15, 3, faint);
            if (l->ticks == 2)
                for (int k = 0; k < 8; k++) {
                    int px = x + 4 + k, py = ly + (k < 3 ? 8 + k : 13 - k);
                    ui_box(&v, px, py, 2, 2, 0, ink, ink);
                }
        }
        if (focus && to > from && l->end >= from && l->start < to) {
            int a = from > l->start ? width_to(t, l, from) : 0, b = width_to(t, l, to < l->end ? to : l->end);
            if (to > l->end) b += 5; /* (the line's end is chosen, too) */
            ui_box(&v, lx + a, ly, b - a, TEXTBOX_LINE, 0, ui_accent(0xA6CDF2), ui_accent(0xA6CDF2));
        }
        char part[1200];
        int n = l->end - l->start;
        if (n > (int)sizeof(part) - 1) n = (int)sizeof(part) - 1;
        memcpy(part, t->text + l->start, (size_t)n);
        part[n] = 0;
        int wide = ui_text(&v, lx, ly + 1, part, UI_SIZE, 0, done_one ? faint : ink);
        if (done_one && n) ui_box(&v, lx, ly + 10, wide, 1, 0, faint, faint);
        if (focus && i == caret) {
            int cx = lx + width_to(t, l, t->caret);
            ui_box(&v, cx, ly, 1, TEXTBOX_LINE - 1, 0, ink, ink);
        }
    }
}
