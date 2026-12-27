/* calc - a calculator: sums as one writes them, whole numbers for
   programmers, graphs and units.

     calc                       the window
     calc "2(3+4)^2 - 10%"      works it out in the terminal
     calc "5 km in miles"       units, too
     calc --base 16 "ff << 4"   whole numbers (64 bits)

   Type the sum or press the buttons; Enter works it out, Up brings the ones
   before back. sin cos tan ln log sqrt cbrt abs round min(a,b) gcd(a,b)
   choose(n,k) root(x,n) pi e are known, "ans" is the last result. Ctrl+1 to
   Ctrl+4 choose the page. In the graph the mouse pulls the paper and the
   wheel makes it bigger. Ctrl+C copies the result. */
#include "libc/math.h"
#include "gui.h"
#include "oneline.h"
#include "sums.h"
#include "ui.h"

#define TOP 40
#define DARK_RED ui_theme(0xB3261E)

enum { SUMS, PROGRAMMER, GRAPHS, UNITS_PAGE, PAGES };
static const char *const PAGE_NAME[PAGES] = {"Calculator", "Programmer", "Graphs", "Units"};
static gui_window *win;
static canvas *cv;
static int page, W, H, mouse_x = -1, mouse_y = -1, pressed = -1, degrees = 1;

/* Everything that can be pressed is noted down while drawing. */
typedef struct { short x, y, w, h; int id; } Spot;
static Spot spots[160];
static int spot_count;
enum { ID_PAGE = 1, ID_KEY = 10, ID_WHOLE = 100, ID_BIT = 200, ID_BASE = 270, ID_SIZE = 280, ID_HISTORY = 300, ID_FORGET = 340, ID_FIELD, ID_CURVE = 350, ID_GRAPH = 360, ID_NEARER, ID_FARTHER, ID_MIDDLE, ID_KIND = 400, ID_UNIT = 420 };

static int over(int x, int y, int w, int h) { return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h; }
static void spot(int x, int y, int w, int h, int id) {
    if (spot_count < 160) spots[spot_count++] = (Spot){(short)x, (short)y, (short)w, (short)h, id};
}
static int spot_at(int x, int y) {
    for (int i = spot_count - 1; i >= 0; i--) if (x >= spots[i].x && x < spots[i].x + spots[i].w && y >= spots[i].y && y < spots[i].y + spots[i].h) return spots[i].id;
    return -1;
}

/* A key: 0 a figure, 1 something else, 2 "=". */
static void draw_key(int x, int y, int w, int h, const char *label, int kind, int id, int on, int off) {
    int lit = !off && over(x, y, w, h), down = lit && pressed == id;
    unsigned top = kind == 2 ? (lit ? 0x6FB1EA : 0x5B9FDD) : lit ? 0xEAF6FD : kind ? 0xEEF3F9 : 0xFFFFFF, bottom = kind == 2 ? 0x1D5FA8 : lit ? 0xB6DDF7 : kind ? 0xD3DEEA : 0xEDF2F8;
    int size = strlen(label) > 5 || h < 30 ? 13 : 16;
    if (kind == 2) ui_box(cv, x, y, w, h, 4, ui_accent(down ? bottom : top), ui_accent(down ? top : bottom));
    else ui_surface(cv, x, y, w, h, 4, down || on ? 0xBFDDF4 : top, down || on ? 0xDCEEFA : bottom);
    ui_frame(cv, x, y, w, h, 4, kind == 2 ? ui_accent(0x174C85) : ui_theme(lit || on ? 0x3C7FB1 : 0x9DADC1));
    ui_text(cv, x + (w - ui_text_width(label, size, 0)) / 2, y + (h - size * 5 / 4) / 2 + down, label, size, 0, off ? UI_FAINT : kind == 2 ? 0xFFFFFF : kind ? UI_BLUE : UI_INK);
    if (!off) spot(x, y, w, h, id);
}

/* ---------------------------------------------------------------- the line one types into, larger than usual */

static oneline line[2];          /* the calculator's and the programmer's */
static int fresh[2];             /* it still shows what gave the result */

static void draw_typed(const oneline *o, int x, int y, int w, int size) {
    char before[sizeof(o->text)];
    snprintf(before, sizeof(before), "%.*s", o->caret, o->text);
    while (size > 13 && ui_text_width(o->text, size, 0) > w - 4) size--;
    int all = ui_text_width(o->text, size, 0), at = ui_text_width(before, size, 0), shift = all > w - 4 && at > w - 20 ? at - (w - 20) : 0;
    canvas part = {cv->pixels + (size_t)y * (size_t)cv->stride + x, w, size * 5 / 4 + 4, cv->stride};
    int from = all <= w - 4 ? w - 4 - all : -shift;
    ui_text(&part, from, 0, o->text, size, 0, UI_INK);
    fill_rect(&part, from + at, 1, 1, size * 5 / 4, UI_BLUE);
}

static void add_text(int which, const char *text) {
    oneline *o = &line[which];
    size_t n = strlen(text), have = strlen(o->text);
    if (fresh[which]) {
        int goes_on = strchr("+-*/^%!&|<>)", text[0]) || !strncmp(text, "\xC2\xB2", 2) || !strncmp(text, "mod", 3) || (which == 1 && text[0] == ' ');
        oneline_set(o, goes_on && which == 0 ? "ans" : ""); /* (the result, and on from there) */
        if (goes_on && which == 1) o->text[0] = 0, fresh[1] = 2;
        have = strlen(o->text);
    }
    if (which == 0) fresh[0] = 0;
    if (have + n >= sizeof(o->text) - 1) return;
    memmove(o->text + o->caret + n, o->text + o->caret, have - (size_t)o->caret + 1);
    memcpy(o->text + o->caret, text, n);
    o->caret += (int)n;
}

/* ---------------------------------------------------------------- the calculator */

typedef struct { char sum[200]; double value; } Done;
#define DONE 40
static Done done[DONE];
static int done_count, going_back = -1;
static double ans, memory;
static int has_memory;
static char result[64], trouble[80];

static void look(void) { /* what the sum gives so far */
    const char *why = NULL;
    Sum *s = line[0].text[0] ? sum_read(line[0].text, &why, NULL) : NULL;
    if (fresh[0]) return;
    trouble[0] = 0;
    if (!line[0].text[0]) strcpy(result, "0");
    if (!s) return; /* (it is not finished: the last result stays) */
    SumWith with = {0, ans, memory, degrees};
    if (!sum_uses_x(s)) sum_number(sum_value(s, &with), result, sizeof(result), 12);
    sum_free(s);
}

static void work_it_out(void) {
    const char *why = NULL;
    int at = 0;
    if (!line[0].text[0] || fresh[0]) return;
    Sum *s = sum_read(line[0].text, &why, &at);
    going_back = -1;
    if (!s || sum_uses_x(s)) {
        snprintf(trouble, sizeof(trouble), "%s", s ? "x belongs to the graphs" : why);
        if (!s) line[0].caret = at;
        sum_free(s);
        return;
    }
    SumWith with = {0, ans, memory, degrees};
    double v = sum_value(s, &with);
    sum_free(s);
    sum_number(v, result, sizeof(result), 12);
    trouble[0] = 0;
    if (v != v || isinf(v)) return;
    if (done_count == DONE) memmove(done, done + 1, sizeof(Done) * (size_t)--done_count);
    snprintf(done[done_count].sum, sizeof(done[0].sum), "%s", line[0].text);
    done[done_count++].value = v;
    ans = v;
    fresh[0] = 1;
}

static const char *const KEYS[5][9] = {
    {"Deg", "(", ")", "mod", "n!", "C", "\xC2\xB1", "%", "\xC3\xB7"},
    {"sin", "cos", "tan", "\xCF\x80", "e", "7", "8", "9", "\xC3\x97"},
    {"asin", "acos", "atan", "x^y", "\xE2\x88\x9A", "4", "5", "6", "\xE2\x88\x92"},
    {"ln", "log", "exp", "x\xC2\xB2", "1/x", "1", "2", "3", "+"},
    {"MC", "MR", "M+", "M\xE2\x88\x92", "ans", "0", ".", "\xE2\x86\x90", "="},
};

static void sum_key(int r, int c) {
    static const char *const TYPES[5][9] = {
        {NULL, "(", ")", " mod ", "!", NULL, NULL, "%", "/"},
        {"sin(", "cos(", "tan(", "pi", "e", "7", "8", "9", "*"},
        {"asin(", "acos(", "atan(", "^", "sqrt(", "4", "5", "6", "-"},
        {"ln(", "log(", "exp(", "\xC2\xB2", NULL, "1", "2", "3", "+"},
        {NULL, "m", NULL, NULL, "ans", "0", ".", NULL, NULL},
    };
    char *t = line[0].text;
    if (TYPES[r][c]) add_text(0, TYPES[r][c]);
    else if (r == 0 && c == 0) degrees = !degrees, gui_setting_set("calc_degrees", degrees ? "1" : "0"), fresh[0] = 0;
    else if (r == 0 && c == 5) oneline_set(&line[0], ""), fresh[0] = 0;
    else if (r == 0 || r == 3) { /* the sign, 1/x: around all of it */
        char all[sizeof(line[0].text)];
        size_t n = strlen(t);
        const char *begin = r ? "1/(" : "-(";
        size_t k = strlen(begin);
        if (fresh[0]) strcpy(t, "ans"), n = 3, fresh[0] = 0;
        if (!n || n + k + 2 > sizeof(all)) return;
        if (n > k && !strncmp(t, begin, k) && t[n - 1] == ')') snprintf(all, sizeof(all), "%.*s", (int)(n - k - 1), t + k);
        else snprintf(all, sizeof(all), "%s%s)", begin, t);
        oneline_set(&line[0], all);
    } else if (c == 7) {
        if (fresh[0]) fresh[0] = 0;
        oneline_key(&line[0], '\b', 0);
    } else if (c == 8) work_it_out();
    else if (c == 0) memory = 0, has_memory = 0;
    else {
        work_it_out();
        if (fresh[0]) memory += c == 2 ? ans : -ans, has_memory = 1;
    }
    look();
}

static int is_figure(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'); }

static void number_grouped(const char *in, char *out, int group, char sep) { /* 1234567.89 -> 1 234 567.89 */
    int figures = 0, k = 0;
    const char *p = in;
    if (*p == '-') out[k++] = *p++;
    while (is_figure(p[figures]) && (group != 3 || (p[figures] >= '0' && p[figures] <= '9'))) figures++;
    for (int i = 0; i < figures; i++) {
        if (i && (figures - i) % group == 0) {
            if (sep == ' ' && group == 3) memcpy(out + k, "\xE2\x80\xAF", 3), k += 3; /* (a narrow space) */
            else out[k++] = sep;
        }
        out[k++] = p[i];
    }
    strcpy(out + k, p + figures);
}

static void draw_sums(void) {
    int side = W > 620 ? 210 : 0, w = W - side - 12, top = TOP + 8;
    char s[120];
    ui_surface(cv, 8, top, w - 4, 92, 4, 0xFFFFFF, 0xF1F7FD);
    ui_edge(cv, 8, top, w - 4, 92, 4, 0x9FB2C8);
    spot(8, top, w - 4, 36, ID_FIELD);
    draw_typed(&line[0], 18, top + 10, w - 24, 18);
    if (trouble[0]) ui_text(cv, 8 + w - 16 - ui_text_width(trouble, UI_SIZE, 0), top + 60, trouble, UI_SIZE, 0, DARK_RED);
    else {
        number_grouped(result, s, 3, ' ');
        int size = 32;
        while (size > 14 && ui_text_width(s, size, 0) > w - 60) size -= 2;
        ui_text(cv, 8 + w - 16 - ui_text_width(s, size, 0), top + 86 - size * 5 / 4, s, size, 0, fresh[0] ? UI_INK : UI_FAINT);
    }
    if (has_memory) ui_text(cv, 18, top + 68, "M", UI_SIZE, 1, UI_BLUE);
    int ky = top + 100, kh = (H - ky - 8 - 4 * 6) / 5, gap = 6, kw = (w - 4 - 8 * gap - 8) / 9;
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 9; c++) {
            const char *l = r == 0 && c == 0 ? (degrees ? "Deg" : "Rad") : KEYS[r][c];
            draw_key(8 + c * (kw + gap) + (c > 4 ? 8 : 0), ky + r * (kh + 6), kw, kh, l, r == 4 && c == 8 ? 2 : r > 0 && c > 4 && c < 8 && !(r == 4 && c == 7) ? 0 : 1, ID_KEY + r * 9 + c, 0,
                     r == 4 && c < 2 && !has_memory);
        }
    if (!side) return;
    /* What was worked out: a click takes the result. */
    int x = W - side + 4, y = TOP + 8, rows = (H - y - 40) / 40;
    ui_surface(cv, x, y, side - 12, H - y - 8, 4, 0xFFFFFF, 0xFFFFFF);
    ui_edge(cv, x, y, side - 12, H - y - 8, 4, 0xB4C1D0);
    if (!done_count) ui_text(cv, x + 12, y + 12, "What you work out is here", UI_SIZE, 0, UI_FAINT);
    for (int i = 0; i < rows && i < done_count; i++) {
        const Done *d = &done[done_count - 1 - i];
        int ry = y + 4 + i * 40;
        if (over(x, ry, side - 12, 40)) ui_pick(cv, x + 3, ry, side - 18, 39, 0);
        ui_text_fit(cv, x + 10, ry + 3, side - 32, d->sum, 12, 0, UI_FAINT);
        sum_number(d->value, s, sizeof(s), 12);
        ui_text(cv, x + side - 22 - ui_text_width(s, 15, 0), ry + 18, s, 15, 0, UI_INK);
        spot(x, ry, side - 12, 40, ID_HISTORY + i);
    }
    if (done_count) draw_key(x + side - 74, H - 36, 54, 22, "Clear", 1, ID_FORGET, 0, 0);
}

/* ---------------------------------------------------------------- for programmers */

static const int BASES[4] = {16, 10, 8, 2};
static const char *const BASE_NAME[4] = {"HEX", "DEC", "OCT", "BIN"};
static int base = 1, bits = 64;
static i64 whole;
static char whole_trouble[60];
static const char *const WHOLE_KEYS[4][10] = {
    {"A", "B", "and", "<<", "(", ")", "7", "8", "9", "/"},
    {"C", "D", "or", ">>", "%", "\xE2\x86\x90", "4", "5", "6", "*"},
    {"E", "F", "xor", "not", "neg", "AC", "1", "2", "3", "-"},
    {"", "", "", "", "", "", "0", "", "=", "+"},
};

static void whole_look(void) {
    const char *why = NULL;
    i64 v;
    whole_trouble[0] = 0;
    if (!line[1].text[0]) whole = 0;
    else if (sum_whole(line[1].text, BASES[base], bits, &v, &why) == 0) whole = v;
}

static void whole_show(void) { /* the number itself in the line */
    char s[80];
    sum_in_base(whole, BASES[base], bits, s);
    oneline_set(&line[1], s);
    fresh[1] = 1;
}

static void whole_add(const char *text) {
    if (fresh[1]) { /* a figure begins anew, a sign goes on */
        int figure = (text[0] >= '0' && text[0] <= '9') || (text[0] >= 'A' && text[0] <= 'F') || (text[0] >= 'a' && text[0] <= 'f' && !text[1]) || text[0] == '(';
        if (figure) oneline_set(&line[1], "");
        fresh[1] = 0;
    }
    oneline *o = &line[1];
    size_t n = strlen(text), have = strlen(o->text);
    if (have + n >= sizeof(o->text) - 1) return;
    memmove(o->text + o->caret + n, o->text + o->caret, have - (size_t)o->caret + 1);
    memcpy(o->text + o->caret, text, n);
    o->caret += (int)n;
}

static void whole_done(void) {
    const char *why = NULL;
    i64 v;
    if (!line[1].text[0]) return;
    if (sum_whole(line[1].text, BASES[base], bits, &v, &why) != 0) {
        snprintf(whole_trouble, sizeof(whole_trouble), "%s", why);
        return;
    }
    whole = v;
    whole_show();
}

static void whole_key(int r, int c) {
    const char *l = WHOLE_KEYS[r][c];
    char s[12];
    if (l[0] == '=') whole_done();
    else if (!strcmp(l, "AC")) oneline_set(&line[1], ""), fresh[1] = 0;
    else if (!strcmp(l, "\xE2\x86\x90")) fresh[1] = 0, oneline_key(&line[1], '\b', 0);
    else if (!strcmp(l, "not") || !strcmp(l, "neg")) {
        whole_done();
        if (whole_trouble[0]) return;
        whole = l[2] == 't' ? ~whole : (i64)(0 - (u64)whole);
        whole = bits == 64 ? whole : (i64)((u64)whole << (64 - bits)) >> (64 - bits);
        whole_show();
    } else {
        snprintf(s, sizeof(s), strlen(l) > 1 || strchr("+-*/%", l[0]) ? " %s " : "%s", l);
        whole_add(s);
    }
    whole_look();
}

static void draw_programmer(void) {
    int w = W - 16, top = TOP + 8;
    char s[80], g[120];
    ui_surface(cv, 8, top, w, 40, 4, 0xFFFFFF, 0xF1F7FD);
    ui_edge(cv, 8, top, w, 40, 4, 0x9FB2C8);
    spot(8, top, w, 40, ID_FIELD);
    draw_typed(&line[1], 18, top + 8, w - 20, 18);
    if (whole_trouble[0]) ui_text(cv, 8 + w - ui_text_width(whole_trouble, UI_SIZE, 0), top + 44, whole_trouble, UI_SIZE, 0, DARK_RED);
    int y = top + 48;
    for (int i = 0; i < 4; i++, y += 26) {
        int on = i == base;
        if (on) ui_pick(cv, 8, y, w - 90, 25, 1);
        else if (over(8, y, w - 90, 25)) ui_pick(cv, 8, y, w - 90, 25, 0);
        ui_text(cv, 18, y + 4, BASE_NAME[i], UI_SIZE, 1, on ? UI_BLUE : UI_FAINT);
        sum_in_base(whole, BASES[i], bits, s);
        number_grouped(s, g, i == 1 ? 3 : i == 2 ? 3 : 4, ' ');
        int size = 15;
        while (size > 9 && ui_text_width(g, size, 0) > w - 160) size--;
        ui_text(cv, 64, y + 12 - size * 5 / 8, g, size, 0, UI_INK);
        spot(8, y, w - 90, 25, ID_BASE + i);
    }
    for (int i = 0; i < 4; i++) {
        char label[12];
        snprintf(label, sizeof(label), "%d bits", 8 << i);
        draw_key(W - 84, top + 48 + i * 26, 76, 23, label, 1, ID_SIZE + i, bits == 8 << i, 0);
    }
    /* Every bit, to be turned over by a click. */
    y += 6;
    int cell = (w - 8 - 24) / 32;
    if (cell > 20) cell = 20;
    for (int i = 0; i < 64; i++) {
        int bit = 63 - i, col = i % 32, x = 12 + col * cell + col / 4 * 3, by = y + i / 32 * 32;
        int off = bit >= bits, on = !off && (whole >> bit & 1);
        if (!off && over(x, by, cell, 18)) ui_pick(cv, x, by, cell, 18, 0);
        ui_text(cv, x + (cell - 8) / 2, by + 1, on ? "1" : "0", UI_SIZE, on, off ? ui_theme(0xC9D2DD) : on ? UI_BLUE : UI_FAINT);
        if (!off) spot(x, by, cell, 18, ID_BIT + bit);
        if (bit % 8 == 0) {
            snprintf(s, sizeof(s), "%d", bit);
            ui_text(cv, x + (cell - ui_text_width(s, 9, 0)) / 2, by + 17, s, 9, 0, UI_FAINT);
        }
    }
    y += 70;
    int kh = (H - y - 8 - 18) / 4, kw = (w - 9 * 6) / 10;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 10; c++) {
            const char *l = WHOLE_KEYS[r][c];
            if (!l[0]) continue;
            int figure = l[1] ? -1 : l[0] >= '0' && l[0] <= '9' ? l[0] - '0' : l[0] >= 'A' && l[0] <= 'F' ? l[0] - 'A' + 10 : -1, wide = r == 3 && c == 6;
            draw_key(8 + c * (kw + 6), y + r * (kh + 6), wide ? 2 * kw + 6 : kw, kh, l, l[0] == '=' ? 2 : figure >= 0 && c > 5 ? 0 : 1, ID_WHOLE + r * 10 + c, 0, figure >= BASES[base]);
        }
}

/* ---------------------------------------------------------------- graphs */

#define CURVES 4
#define PANEL 210
static const unsigned CURVE_COLOR[CURVES] = {0x1F6FC4, 0xD2452F, 0x2F9447, 0x8A4FC0};
static oneline curve_text[CURVES];
static Sum *curve[CURVES];
static const char *curve_why[CURVES];
static int curve_now;
static double mid_x, mid_y, unit_px = 50; /* pixels for 1 */
static int pulling, pull_x, pull_y;
typedef struct { double x, y; int curve, kind; } Point; /* kind: 0 zero, 1 highest, 2 lowest, 3 two curves meet */
static Point points[60];
static int point_count, points_old = 1;

static double at_x(int i, double x) {
    SumWith with = {x, ans, memory, 0};
    return sum_value(curve[i], &with);
}

static void curve_read(int i) {
    sum_free(curve[i]);
    const char *t = curve_text[i].text;
    while (*t == ' ') t++;
    if (t[0] == 'y' || t[0] == 'f') { /* y = ..., f(x) = ... */
        const char *is = strchr(t, '=');
        if (is) t = is + 1;
    }
    curve_why[i] = NULL;
    curve[i] = *t ? sum_read(t, &curve_why[i], NULL) : NULL;
    points_old = 1;
}

static int graph_w(void) { return W - PANEL - 8; }
static int graph_h(void) { return H - TOP - 8; }
static double to_x(double px) { return mid_x + (px - graph_w() / 2.0) / unit_px; }
static double from_x(double x) { return (x - mid_x) * unit_px + graph_w() / 2.0; }
static double from_y(double y) { return graph_h() / 2.0 - (y - mid_y) * unit_px; }

static double curve_or_difference(int i, int j, double x) { return j < 0 ? at_x(i, x) : at_x(i, x) - at_x(j, x); }

static void add_point(double x, double y, int i, int kind) {
    for (int k = 0; k < point_count; k++) if (points[k].kind == kind && fabs(points[k].x - x) * unit_px < 3 && fabs(points[k].y - y) * unit_px < 3) return;
    if (point_count < 60) points[point_count++] = (Point){fabs(x) < 1e-9 ? 0 : x, fabs(y) < 1e-9 ? 0 : y, i, kind};
}

/* Where curves cross the axis or each other, and their highest and lowest
   places, as far as they are to be seen. */
static void find_points(void) {
    int w = graph_w();
    point_count = 0;
    points_old = 0;
    for (int i = 0; i < CURVES; i++)
        for (int j = -1; j < i; j++) {
            if (!curve[i] || (j >= 0 && !curve[j])) continue;
            double a = NAN, b = NAN;
            for (int k = -1; k <= 2 * w + 1; k++) {
                double x = to_x(k / 2.0), c = curve_or_difference(i, j, x), step_x = 0.5 / unit_px;
                if (c == 0 && b != 0) add_point(x, j < 0 ? 0 : at_x(i, x), i, j < 0 ? 0 : 3);
                else if (b == b && c == c && ((b < 0 && c > 0) || (b > 0 && c < 0))) {
                    double lo = x - step_x, hi = x, fl = b;
                    for (int n = 0; n < 60; n++) {
                        double m = (lo + hi) / 2, f = curve_or_difference(i, j, m);
                        if ((f < 0) == (fl < 0)) lo = m;
                        else hi = m;
                    }
                    double f = curve_or_difference(i, j, (lo + hi) / 2);
                    if (fabs(f) < (fabs(b) + fabs(c)) * 0.5 + 1e-300 && fabs(f) * unit_px < 1) add_point((lo + hi) / 2, j < 0 ? 0 : at_x(i, lo), i, j < 0 ? 0 : 3); /* (1/x jumps over the axis) */
                }
                if (j < 0 && a == a && b == b && c == c && ((b > a && b > c) || (b < a && b < c))) {
                    double lo = x - 2 * step_x, hi = x, up = b > a ? 1 : -1;
                    for (int n = 0; n < 80; n++) { /* in thirds */
                        double m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
                        if (up * at_x(i, m1) < up * at_x(i, m2)) lo = m1;
                        else hi = m2;
                    }
                    double y = at_x(i, (lo + hi) / 2);
                    if (fabs(y - b) * unit_px < 3) add_point(round((lo + hi) / 2 * 1e6) / 1e6, y, i, up > 0 ? 1 : 2);
                }
                a = b, b = c;
            }
        }
}

/* How much of each pixel the curve covers: first all of it, then drawn at once. */
static void draw_curve(canvas *c, int i) {
    static unsigned char *cover;
    static int cover_size;
    int w = c->width, h = c->height;
    if (w * h > cover_size) {
        free(cover);
        cover = malloc((size_t)(w * h));
        cover_size = cover ? w * h : 0;
    }
    if (!cover) return;
    memset(cover, 0, (size_t)(w * h));
    double lx = 0, ly = NAN;
    for (int k = -1; k <= 2 * w + 1; k++) {
        double px = k / 2.0, v = at_x(i, to_x(px)), y = v == v && !isinf(v) ? from_y(v) : NAN;
        if (y == y && ly == ly && !((y < -h && ly > 2 * h) || (y > 2 * h && ly < -h)) && !((y < 0 && ly < 0) || (y > h && ly > h))) {
            /* A jump is not a line: in its middle the curve is somewhere else. */
            double my = fabs(y - ly) > h / 4.0 ? from_y(at_x(i, to_x(px - 0.25))) : (y + ly) / 2, top = y < ly ? y : ly, end = y < ly ? ly : y;
            if (my == my && my >= top - 1 && my <= end + 1) {
                double dx = px - lx, dy = y - ly, len = dx * dx + dy * dy;
                int y0 = (int)(top < 0 ? 0 : top) - 2, y1 = (int)(end > h ? h : end) + 2;
                for (int qy = y0 < 0 ? 0 : y0; qy <= y1 && qy < h; qy++)
                    for (int qx = (int)px - 2; qx <= (int)px + 2; qx++) {
                        if (qx < 0 || qx >= w) continue;
                        double t = ((qx - lx) * dx + (qy - ly) * dy) / len;
                        t = t < 0 ? 0 : t > 1 ? 1 : t;
                        double ax = qx - lx - t * dx, ay = qy - ly - t * dy, d = sqrt(ax * ax + ay * ay), a = 1.6 - d;
                        int full = a <= 0 ? 0 : a >= 1 ? 255 : (int)(a * 255);
                        unsigned char *q = &cover[qy * w + qx];
                        if (full > *q) *q = (unsigned char)full;
                    }
            }
        }
        lx = px, ly = y;
    }
    unsigned color = CURVE_COLOR[i];
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            unsigned a = cover[y * w + x], *p = &c->pixels[(size_t)y * (size_t)c->stride + x];
            if (!a) continue;
            unsigned r = ((color >> 16 & 255) * a + (*p >> 16 & 255) * (255 - a)) / 255, g = ((color >> 8 & 255) * a + (*p >> 8 & 255) * (255 - a)) / 255, b = ((color & 255) * a + (*p & 255) * (255 - a)) / 255;
            *p = r << 16 | g << 8 | b;
        }
}

static void draw_paper(canvas *c) {
    int w = c->width, h = c->height;
    double step = 1; /* between the lines: 1, 2 or 5 times a power of ten, 45 to 110 pixels */
    while (step * unit_px < 45) step *= 10;
    while (step * unit_px >= 450) step /= 10;
    if (step * unit_px > 225) step /= 5;
    else if (step * unit_px > 110) step /= 2;
    fill_rect(c, 0, 0, w, h, UI_PAPER);
    double ax = from_x(0), ay = from_y(0);
    for (int thick = 0; thick < 2; thick++) {
        double by = thick ? step : step / 5;
        unsigned color = ui_theme(thick ? 0xD3DCE7 : 0xEEF2F7);
        for (double k = floor(to_x(0) / by); k * by <= to_x(w); k++) fill_rect(c, (int)floor(from_x(k * by) + 0.5), 0, 1, h, color);
        double low = mid_y - h / 2.0 / unit_px;
        for (double k = floor(low / by); k * by <= low + h / unit_px; k++) fill_rect(c, 0, (int)floor(from_y(k * by) + 0.5), w, 1, color);
    }
    if (ax >= 0 && ax < w) fill_rect(c, (int)floor(ax + 0.5), 0, 1, h, ui_theme(0x55657A));
    if (ay >= 0 && ay < h) fill_rect(c, 0, (int)floor(ay + 0.5), w, 1, ui_theme(0x55657A));
    char s[40];
    int ly = ay < 2 ? 2 : ay > h - 18 ? h - 18 : (int)ay + 3;
    for (double k = floor(to_x(0) / step); k * step <= to_x(w); k++) {
        if (k == 0) continue;
        sum_number(k * step, s, sizeof(s), 6);
        ui_text(c, (int)from_x(k * step) - ui_text_width(s, 11, 0) / 2, ly, s, 11, 0, UI_FAINT);
    }
    double low = mid_y - h / 2.0 / unit_px;
    for (double k = floor(low / step); k * step <= low + h / unit_px; k++) {
        if (k == 0) continue;
        sum_number(k * step, s, sizeof(s), 6);
        int tw = ui_text_width(s, 11, 0), lx = ax < tw + 6 ? 4 : ax > w ? w - tw - 4 : (int)ax - tw - 5;
        ui_text(c, lx, (int)from_y(k * step) - 7, s, 11, 0, UI_FAINT);
    }
}

static void draw_graphs(void) {
    int x = 8, y = TOP + 8, gw = graph_w(), gh = graph_h();
    char s[120], a[40], b[40];
    for (int i = 0; i < CURVES; i++, y += 46) {
        ui_box(cv, x, y + 6, 10, 10, 5, CURVE_COLOR[i], CURVE_COLOR[i]);
        ui_field(cv, x + 16, y, PANEL - 28, 25, curve_text[i].text, i == curve_now ? curve_text[i].caret : -1, i ? "" : "sin(x)  or  x^2 - 2");
        spot(x + 16, y, PANEL - 28, 25, ID_CURVE + i);
        if (curve_why[i] && i != curve_now) ui_text_fit(cv, x + 18, y + 27, PANEL - 30, curve_why[i], 11, 0, DARK_RED);
    }
    draw_key(x, y, 36, 26, "+", 1, ID_NEARER, 0, 0);
    draw_key(x + 42, y, 36, 26, "\xE2\x88\x92", 1, ID_FARTHER, 0, 0);
    draw_key(x + 84, y, 92, 26, "The middle", 1, ID_MIDDLE, 0, 0);
    y += 38;
    if (!curve[0] && !curve[1] && !curve[2] && !curve[3]) ui_paragraph(cv, x, y, PANEL - 16, "Write a sum with x in it. The mouse pulls the paper, the wheel makes it bigger; x is in radians.", 12, UI_FAINT);
    /* The paper is drawn on its own part of the window. */
    canvas c = {cv->pixels + (size_t)(TOP) * (size_t)cv->stride + PANEL, gw, gh, cv->stride};
    if (gw < 50 || gh < 50) return;
    draw_paper(&c);
    for (int i = 0; i < CURVES; i++) if (curve[i]) draw_curve(&c, i);
    if (points_old && !pulling) find_points();
    int near = -1;
    double near_d = 12;
    for (int i = 0; i < point_count && !pulling; i++) {
        double px = from_x(points[i].x), py = from_y(points[i].y);
        if (px < 0 || py < 0 || px >= gw || py >= gh) continue;
        ui_box(&c, (int)(px + 0.5) - 3, (int)(py + 0.5) - 3, 7, 7, 3, UI_PAPER, UI_PAPER);
        ui_frame(&c, (int)(px + 0.5) - 3, (int)(py + 0.5) - 3, 7, 7, 3, CURVE_COLOR[points[i].curve]);
        double d = fabs(px - (mouse_x - PANEL)) + fabs(py - (mouse_y - TOP));
        if (d < near_d) near_d = d, near = i;
    }
    static const char *const KIND[] = {"Zero", "Highest", "Lowest", "They meet"};
    if (near >= 0) {
        sum_number(points[near].x, a, sizeof(a), 7), sum_number(points[near].y, b, sizeof(b), 7);
        snprintf(s, sizeof(s), "%s\nx = %s\ny = %s", KIND[points[near].kind], a, b);
        ui_tip(&c, mouse_x - PANEL, mouse_y - TOP, s);
    } else if (over(PANEL, TOP, gw, gh) && !pulling) { /* along the curve under the pointer */
        int best = -1;
        double vx = to_x(mouse_x - PANEL), best_d = 40;
        for (int i = 0; i < CURVES; i++) {
            double v = curve[i] ? at_x(i, vx) : NAN, d = v == v ? fabs(from_y(v) - (mouse_y - TOP)) : 1e9;
            if (d < best_d) best_d = d, best = i;
        }
        if (best >= 0) {
            double v = at_x(best, vx);
            int py = (int)from_y(v);
            ui_box(&c, mouse_x - PANEL - 4, py - 4, 9, 9, 4, CURVE_COLOR[best], CURVE_COLOR[best]);
            sum_number(round(vx * 1e4) / 1e4, a, sizeof(a), 6), sum_number(v, b, sizeof(b), 6);
            snprintf(s, sizeof(s), "x = %s\ny = %s", a, b);
            ui_tip(&c, mouse_x - PANEL, mouse_y - TOP, s);
        }
    }
    /* The same as a list. */
    int shown = 0;
    for (int i = 0; i < point_count && y < H - 20; i++) {
        double px = from_x(points[i].x), py = from_y(points[i].y);
        if (px < 0 || py < 0 || px >= gw || py >= gh) continue;
        sum_number(points[i].x, a, sizeof(a), 6), sum_number(points[i].y, b, sizeof(b), 6);
        snprintf(s, sizeof(s), points[i].kind ? "%s: %s, %s" : "%s: %s", KIND[points[i].kind], a, b);
        ui_box(cv, x + 2, y + 5, 6, 6, 3, CURVE_COLOR[points[i].curve], CURVE_COLOR[points[i].curve]);
        ui_text_fit(cv, x + 14, y, PANEL - 26, s, 12, 0, UI_INK);
        y += 17;
        shown++;
    }
    if (shown) return;
}

static void zoom(double by, double px, double py) { /* the place under the pointer stays */
    double to = unit_px * by;
    if (to < 1e-6 || to > 1e9) return;
    double x = to_x(px), y = mid_y + (graph_h() / 2.0 - py) / unit_px;
    unit_px = to;
    mid_x = x - (px - graph_w() / 2.0) / to;
    mid_y = y - (graph_h() / 2.0 - py) / to;
    points_old = 1;
}

/* ---------------------------------------------------------------- units */

static int kind_now, unit_now, unit_top;
static oneline amount;

static double amount_value(void) {
    Sum *s = sum_read(amount.text, NULL, NULL);
    SumWith with = {0, ans, memory, degrees};
    double v = s ? sum_value(s, &with) : NAN;
    sum_free(s);
    return v;
}

static void choose_kind(int k) {
    kind_now = k;
    unit_top = 0;
    for (unit_now = 0; UNITS[unit_now].kind != k;) unit_now++;
}

static void draw_units(void) {
    int x = 164, w = W - x - 8, top = TOP + 8;
    char s[80], name[40];
    ui_surface(cv, 8, top, 148, H - top - 8, 4, 0xFFFFFF, 0xFFFFFF);
    ui_edge(cv, 8, top, 148, H - top - 8, 4, 0xB4C1D0);
    for (int k = 0; k < UNIT_KIND_COUNT; k++) {
        int y = top + 4 + k * 27;
        if (k == kind_now || over(8, y, 148, 27)) ui_pick(cv, 11, y, 142, 26, k == kind_now);
        ui_text(cv, 22, y + 5, UNIT_KINDS[k], UI_SIZE, k == kind_now, UI_INK);
        spot(8, y, 148, 27, ID_KIND + k);
    }
    ui_field(cv, x, top, 170, 30, amount.text, amount.caret, "How much");
    spot(x, top, 170, 30, ID_FIELD);
    unit_name(&UNITS[unit_now], 1, name, sizeof(name));
    ui_text(cv, x + 182, top + 6, name, 15, 1, UI_BLUE);
    double v = amount_value();
    int y = top + 40, rows = (H - y - 10) / 27, all = 0;
    ui_surface(cv, x, y, w, H - y - 8, 4, 0xFFFFFF, 0xFFFFFF);
    ui_edge(cv, x, y, w, H - y - 8, 4, 0xB4C1D0);
    for (int i = 0; i < UNIT_COUNT; i++) all += UNITS[i].kind == kind_now;
    if (unit_top > all - rows) unit_top = all - rows;
    if (unit_top < 0) unit_top = 0;
    for (int i = 0, n = 0; i < UNIT_COUNT; i++) {
        if (UNITS[i].kind != kind_now) continue;
        int ry = y + 2 + (n - unit_top) * 27;
        if (n++ < unit_top || n > unit_top + rows) continue;
        if (i == unit_now || over(x, ry, w, 27)) ui_pick(cv, x + 3, ry, w - 6, 26, i == unit_now);
        if (v == v) sum_number(unit_convert(v, &UNITS[unit_now], &UNITS[i]), s, sizeof(s), 9);
        else strcpy(s, "-");
        int middle = x + w / 2;
        ui_text(cv, middle - 10 - ui_text_width(s, 15, 0), ry + 4, s, 15, 0, UI_INK);
        unit_name(&UNITS[i], 0, name, sizeof(name));
        ui_text(cv, middle, ry + 5, name, UI_SIZE, 1, UI_BLUE);
        unit_name(&UNITS[i], 1, name, sizeof(name));
        ui_text_fit(cv, middle + 60, ry + 5, x + w - middle - 66, name, UI_SIZE, 0, UI_FAINT);
        spot(x, ry, w, 27, ID_UNIT + i);
    }
}

/* ---------------------------------------------------------------- the window */

static void draw(void) {
    cv = &win->pixels, W = win->width, H = win->height;
    spot_count = 0;
    ui_surface(cv, 0, 0, W, H, 0, 0xF1F5FA, 0xDCE5F0);
    ui_toolbar(cv, 0, 0, W, TOP);
    for (int i = 0, x = 8; i < PAGES; i++) {
        int w = ui_text_width(PAGE_NAME[i], UI_SIZE, 0) + 26;
        ui_button(cv, x, 6, w, 27, PAGE_NAME[i], (page == i ? UI_ON : 0) | (over(x, 6, w, 27) ? UI_LIT : 0));
        spot(x, 6, w, 27, ID_PAGE + i);
        x += w + 4;
    }
    if (page == SUMS) draw_sums();
    else if (page == PROGRAMMER) draw_programmer();
    else if (page == GRAPHS) draw_graphs();
    else draw_units();
    gui_update(win, 0, 0, W, H);
}

static void show_page(int to) {
    static const char *const WORD[PAGES] = {"0", "1", "2", "3"};
    page = to;
    gui_setting_set("calc_page", WORD[to]);
}

static void press(int id) {
    if (id >= ID_PAGE && id < ID_PAGE + PAGES) show_page(id - ID_PAGE);
    else if (id >= ID_KEY && id < ID_KEY + 45) sum_key((id - ID_KEY) / 9, (id - ID_KEY) % 9);
    else if (id >= ID_WHOLE && id < ID_WHOLE + 40) whole_key((id - ID_WHOLE) / 10, (id - ID_WHOLE) % 10);
    else if (id >= ID_BIT && id < ID_BIT + 64) {
        whole ^= (i64)(1ull << (id - ID_BIT));
        whole = bits == 64 ? whole : (i64)((u64)whole << (64 - bits)) >> (64 - bits);
        whole_show();
    } else if (id >= ID_BASE && id < ID_BASE + 4) whole_done(), base = id - ID_BASE, whole_show();
    else if (id >= ID_SIZE && id < ID_SIZE + 4) {
        whole_done();
        bits = 8 << (id - ID_SIZE);
        whole = bits == 64 ? whole : (i64)((u64)whole << (64 - bits)) >> (64 - bits);
        whole_show();
    } else if (id >= ID_HISTORY && id < ID_HISTORY + DONE) {
        char s[40];
        sum_number(done[done_count - 1 - (id - ID_HISTORY)].value, s, sizeof(s), 15);
        add_text(0, s);
        look();
    } else if (id == ID_FORGET) done_count = 0;
    else if (id >= ID_CURVE && id < ID_CURVE + CURVES) curve_now = id - ID_CURVE;
    else if (id == ID_NEARER) zoom(1.5, graph_w() / 2.0, graph_h() / 2.0);
    else if (id == ID_FARTHER) zoom(1 / 1.5, graph_w() / 2.0, graph_h() / 2.0);
    else if (id == ID_MIDDLE) mid_x = mid_y = 0, unit_px = 50, points_old = 1;
    else if (id >= ID_KIND && id < ID_KIND + UNIT_KIND_COUNT) choose_kind(id - ID_KIND);
    else if (id >= ID_UNIT && id < ID_UNIT + UNIT_COUNT) {
        double v = amount_value(); /* that one is what it is given in now */
        if (v == v) {
            char s[40];
            sum_number(unit_convert(v, &UNITS[unit_now], &UNITS[id - ID_UNIT]), s, sizeof(s), 12);
            oneline_set(&amount, s);
        }
        unit_now = id - ID_UNIT;
    }
}

static int types(int k) { return k >= ' ' && k < 0x110000 && !(k >= 127 && k < 160); }

/* 0: close the window. */
static int key(int k, int mods) {
    if (k == CTRL('Q')) return 0;
    if ((mods & MOD_CTRL) && k >= '1' && k < '1' + PAGES) {
        show_page(k - '1');
        return 1;
    }
    if (k == CTRL('C') && page != GRAPHS) {
        char s[80];
        if (page == SUMS) snprintf(s, sizeof(s), "%s", result);
        else if (page == PROGRAMMER) sum_in_base(whole, BASES[base], bits, s);
        else snprintf(s, sizeof(s), "%s", amount.text);
        gui_clipboard_set(s, (int)strlen(s));
        return 1;
    }
    if (page == GRAPHS) {
        if (k == '\t' || k == '\n' || k == '\r' || k == KEY_DOWN) curve_now = (curve_now + 1) % CURVES;
        else if (k == KEY_UP) curve_now = (curve_now + CURVES - 1) % CURVES;
        else if (oneline_key(&curve_text[curve_now], k, mods)) curve_read(curve_now);
        return 1;
    }
    if (page == UNITS_PAGE) {
        if (k == KEY_DOWN && kind_now + 1 < UNIT_KIND_COUNT) choose_kind(kind_now + 1);
        else if (k == KEY_UP && kind_now) choose_kind(kind_now - 1);
        else oneline_key(&amount, k, mods);
        return 1;
    }
    int which = page;
    if (k == '\n' || k == '\r' || k == '=') {
        if (which == 0) work_it_out();
        else whole_done();
        return 1;
    }
    if (k == KEY_ESCAPE) {
        oneline_set(&line[which], "");
        fresh[which] = 0;
    } else if (which == 0 && (k == KEY_UP || k == KEY_DOWN)) { /* the ones before */
        int to = k == KEY_UP ? (going_back < 0 ? done_count - 1 : going_back - 1) : going_back < 0 ? -1 : going_back + 1;
        if (k == KEY_UP && to < 0) return 1;
        going_back = to >= done_count ? -1 : to;
        oneline_set(&line[0], going_back < 0 ? "" : done[going_back].sum);
        fresh[0] = 0;
    } else if (types(k)) {
        char s[8];
        int n = k == ',' && which == 0 && !strchr(line[0].text, '(') ? (s[0] = '.', 1) : utf8_put(s, (unsigned)k); /* (a comma as people have it on their keypad) */
        s[n] = 0;
        if (which == 0) add_text(0, s);
        else whole_add(s);
    } else {
        if (k == CTRL('V') && fresh[which]) oneline_set(&line[which], "");
        fresh[which] = 0; /* (Backspace, the arrows: what is there is changed) */
        oneline_key(&line[which], k, mods);
    }
    trouble[0] = 0;
    if (which == 0) look();
    else whole_look();
    return 1;
}

static int in_terminal(int argc, char **argv) {
    char text[400] = "", out[100];
    int in = 0, first = 1;
    const char *why = NULL;
    if (!strcmp(argv[1], "--base") && argc > 3) in = atoi(argv[2]), first = 3;
    for (int i = first; i < argc; i++) snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s%s", i > first ? " " : "", argv[i]);
    if (in) {
        i64 v;
        if (in != 2 && in != 8 && in != 10 && in != 16) why = "The base is 2, 8, 10 or 16";
        else if (sum_whole(text, in, 64, &v, &why) == 0) {
            sum_in_base(v, in, 64, out);
            printf("%s\n", out);
            return 0;
        }
    } else {
        int at = 0;
        if (unit_question(text, out, sizeof(out)) || sum_question(text, out, sizeof(out))) {
            printf("%s\n", out);
            return 0;
        }
        Sum *s = sum_read(text, &why, &at);
        if (s) {
            SumWith with = {0, 0, 0, 1};
            if (sum_uses_x(s)) why = "There is no x here";
            else sum_number(sum_value(s, &with), out, sizeof(out), 12), printf("%s\n", out);
            sum_free(s);
            if (!why) return 0;
        }
    }
    eprintf("calc: %s\n", why);
    return 1;
}

int main(int argc, char **argv) {
    char s[8];
    GUI_PROGRAM();
    if (argc > 1) return in_terminal(argc, argv);
    if (gui_connect() < 0) {
        eprintf("calc: the desktop is not running (calc \"2+3\" works without it)\n");
        return 1;
    }
    win = gui_window_new_resizable(720, 440, "Calculator");
    if (!win) return 1;
    gui_want_hover(win);
    if (gui_setting("calc_degrees", s, sizeof(s)) == 0) degrees = s[0] != '0';
    if (gui_setting("calc_page", s, sizeof(s)) == 0 && s[0] >= '0' && s[0] < '0' + PAGES) page = s[0] - '0';
    strcpy(result, "0");
    choose_kind(0);
    oneline_set(&amount, "1");
    draw();
    int buttons = 0;
    gui_message m;
    for (;;) {
        int got = gui_next(&m, -1);
        if (got < 0) return 0;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED) gui_resized(win, &m), points_old = 1;
        else if (m.type == MSG_KEY) {
            if (!key(m.a, m.d)) break;
        } else if (m.type == MSG_WHEEL) {
            if (page == GRAPHS && m.a >= PANEL && m.b >= TOP) zoom(m.c < 0 ? 1.25 : 0.8, m.a - PANEL, m.b - TOP);
            else if (page == UNITS_PAGE) unit_top += m.c;
        } else if (m.type == MSG_MOUSE) {
            int down = m.c & ~buttons, up = buttons & ~m.c, id = spot_at(m.a, m.b);
            mouse_x = m.a, mouse_y = m.b;
            buttons = m.c;
            if (pulling) {
                mid_x -= (m.a - pull_x) / unit_px, mid_y += (m.b - pull_y) / unit_px;
                pull_x = m.a, pull_y = m.b;
                points_old = 1;
                if (up & MOUSE_LEFT) pulling = 0;
            } else if (down & MOUSE_LEFT) {
                pressed = id;
                if (id < 0 && page == GRAPHS && m.a >= PANEL && m.b >= TOP) pulling = 1, pull_x = m.a, pull_y = m.b;
            } else if (up & MOUSE_LEFT) {
                if (id >= 0 && id == pressed) press(id);
                pressed = -1;
            }
        } else if (m.type != MSG_THEME) continue;
        if (!gui_waiting()) draw();
    }
    gui_window_close(win);
    return 0;
}
