/* sheet - a spreadsheet: tables that work things out, with charts. Opens and
   saves .xlsx and .csv.

     sheet [FILE]                     the window
     sheet --csv FILE [SHEET]         prints a sheet (its name or number)
     sheet --convert FROM TO          .xlsx to .csv, or the other way round
     sheet --calc "=PMT(4%/12,240,-200000)"   works out a formula

   Type into a cell; Enter goes down, Tab to the right. What begins with "="
   is a formula: =SUM(A1:A9)*1.2; while one is written a click on a cell puts
   its name in, F4 the $. The little square at the corner of what is chosen
   goes on with it: 1, 2 -> 3, 4, 5. F2 changes a cell, Ctrl+Z takes back,
   Ctrl+F finds, Ctrl+D fills down, Ctrl+P prints, Alt+= adds up what is
   above. A right click has the rest: rows, columns, sorting, charts. */
#include "cells.h"
#include "fileops.h"
#include "gui.h"
#include "libc/math.h"
#include "oneline.h"
#include "print.h"
#include "tools.h"
#include "ui.h"

#define BAR 38
#define LINE_H 30              /* the formula's line */
#define TOP (BAR + LINE_H)
#define HEAD_H 22              /* A, B, C */
#define FOOT 28
#define ROW_H 21
#define COL_W 80
#define SCROLL_W 12

static gui_window *win;
static canvas *cv, view;       /* view: only the cells, so that nothing is drawn beyond them */
static int W, H, SIDE = 44;    /* SIDE: where 1, 2, 3 stand */
static Book *book;
static int now;                /* the sheet */
static char path[PATH_ROOM];
static int saved_changes, untitled = 1;
static char said[200];         /* in the status line */
static u64 said_at;

/* For each sheet its place, so that one comes back to it. */
typedef struct { int row, col, to_row, to_col, top, left; } Place;
static Place places[256];
#define P places[now < 256 ? now : 255]

/* writing in a cell */
static int editing, edit_row, edit_col, edit_sheet, edit_new; /* edit_new: began by typing: the arrows leave it */
static char text[8192];
static int caret, chosen_from; /* the caret, and the other end of what is chosen in the text */
static int point_from, point_to; /* a reference that was put in by pointing: from..to in the text */
static CellArea pointed;

/* the mouse */
enum { HOLD_NONE, HOLD_CELLS, HOLD_ROWS, HOLD_COLS, HOLD_WIDTH, HOLD_HEIGHT, HOLD_FILL, HOLD_POINT, HOLD_BAR_V, HOLD_BAR_H, HOLD_CHART, HOLD_CHART_SIZE, HOLD_TEXT };
static int hold, hold_at, hold_x, hold_y, hold_size, mx = -1, my = -1;
static CellArea fill_to;
static int chart = -1;         /* the chosen one */

/* finding */
static int finding;
static oneline find_line;

/* what was copied, to move formulas along: only as long as the clipboard is ours */
static struct { int sheet, cut; CellArea a; unsigned serial; Book *book; } copied;

typedef struct { short x, w; int id; const char *tip; } Tool;
static Tool tools[40];
static int tool_count;
enum { T_NEW = 1, T_OPEN, T_SAVE, T_UNDO, T_REDO, T_BOLD, T_ITALIC, T_UNDERLINE, T_LEFT, T_MIDDLE, T_RIGHT, T_FORMAT, T_FILL, T_INK, T_EDGE, T_SUM, T_CHART, T_SORT_UP, T_SORT_DOWN, T_FUNCTION, T_PRINT };

static void draw(void);
static void say(const char *s) { snprintf(said, sizeof(said), "%s", s), said_at = uptime_ms(); }
static Sheet *sheet(void) { return &book->sheets[now]; }
static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }
static int abs(int a) { return a < 0 ? -a : a; }
static double fmin(double a, double b) { return a < b ? a : b; }
static double fmax(double a, double b) { return a > b ? a : b; }

static CellArea keep; /* what is chosen while Enter and Tab go round in it */
static int keeping;
static CellArea chosen(void) {
    Place *p = &P;
    if (keeping) return keep;
    return (CellArea){least(p->row, p->to_row), least(p->col, p->to_col), abs(p->row - p->to_row) + 1, abs(p->col - p->to_col) + 1};
}
/* A joined area is chosen as a whole. */
static CellArea chosen_whole(void) {
    CellArea a = chosen();
    const Sheet *s = sheet();
    for (int again = 1; again;) {
        again = 0;
        for (int i = 0; i < s->merged_count; i++) {
            const CellArea *m = &s->merged[i];
            if (m->row >= a.row + a.rows || m->row + m->rows <= a.row || m->col >= a.col + a.cols || m->col + m->cols <= a.col) continue;
            int r1 = most(a.row + a.rows, m->row + m->rows), c1 = most(a.col + a.cols, m->col + m->cols), r0 = least(a.row, m->row), c0 = least(a.col, m->col);
            CellArea b = {r0, c0, r1 - r0, c1 - c0};
            if (memcmp(&a, &b, sizeof(a))) a = b, again = 1;
        }
    }
    return a;
}
/* The same, but no further than there is something. */
static CellArea chosen_used(void) {
    CellArea a = chosen_whole();
    const Sheet *s = sheet();
    if (a.row + a.rows > s->rows) a.rows = most(1, s->rows - a.row);
    if (a.col + a.cols > s->cols) a.cols = most(1, s->cols - a.col);
    return a;
}

/* ---------------------------------------------------------------- where things are */

static int col_w(int c) { const Sheet *s = sheet(); return c < s->width_count && s->widths[c] ? s->widths[c] : COL_W; }
static int row_h(int r) { const Sheet *s = sheet(); return r < s->height_count && s->heights[r] ? s->heights[r] : ROW_H; }

static int frozen_w(void) { int w = 0; for (int c = 0; c < sheet()->freeze_cols; c++) w += col_w(c); return w; }
static int frozen_h(void) { int h = 0; for (int r = 0; r < sheet()->freeze_rows; r++) h += row_h(r); return h; }

/* From the view's corner; -1: it is not to be seen. */
static int col_x(int col) {
    int x = 0, f = sheet()->freeze_cols;
    if (col < f) { for (int c = 0; c < col; c++) x += col_w(c); return x; }
    if (col < P.left) return -1;
    x = frozen_w();
    for (int c = P.left; c < col; c++) if ((x += col_w(c)) > view.width) return -1;
    return x;
}
static int row_y(int row) {
    int y = 0, f = sheet()->freeze_rows;
    if (row < f) { for (int r = 0; r < row; r++) y += row_h(r); return y; }
    if (row < P.top) return -1;
    y = frozen_h();
    for (int r = P.top; r < row; r++) if ((y += row_h(r)) > view.height) return -1;
    return y;
}
static int col_at(int x) {
    int c = 0, f = sheet()->freeze_cols, at = 0;
    if (x < 0) return most(f, P.left - 1);
    for (; c < f; c++) if (x < (at += col_w(c))) return c;
    for (c = most(P.left, f); c < SHEET_COLS - 1; c++) if (x < (at += col_w(c))) return c;
    return c;
}
static int row_at(int y) {
    int r = 0, f = sheet()->freeze_rows, at = 0;
    if (y < 0) return most(f, P.top - 1);
    for (; r < f; r++) if (y < (at += row_h(r))) return r;
    for (r = most(P.top, f); r < SHEET_ROWS - 1; r++) if (y < (at += row_h(r))) return r;
    return r;
}

static void show_cell(int row, int col) {
    Place *p = &P;
    int fr = sheet()->freeze_rows, fc = sheet()->freeze_cols;
    if (row >= fr) {
        if (row < p->top) p->top = row;
        int room = view.height - frozen_h(), h = 0, first = row;
        for (h = row_h(row); first > fr && h + row_h(first - 1) <= room; first--) h += row_h(first - 1);
        if (p->top < first && row >= p->top) p->top = first;
    }
    if (col >= fc) {
        if (col < p->left) p->left = col;
        int room = view.width - frozen_w(), w = col_w(col), first = col;
        for (; first > fc && w + col_w(first - 1) <= room; first--) w += col_w(first - 1);
        if (p->left < first && col >= p->left) p->left = first;
    }
}

static int tab_from = -1; /* the column Tab was first pressed in: Enter goes back there */
static void go(int row, int col, int stretch) {
    Place *p = &P;
    tab_from = -1;
    row = row < 0 ? 0 : row >= SHEET_ROWS ? SHEET_ROWS - 1 : row, col = col < 0 ? 0 : col >= SHEET_COLS ? SHEET_COLS - 1 : col;
    p->to_row = row, p->to_col = col, keeping = 0;
    if (!stretch) {
        int m = sheet_merged(sheet(), row, col);
        if (m >= 0) row = sheet()->merged[m].row, col = sheet()->merged[m].col, p->to_row = row, p->to_col = col;
        p->row = row, p->col = col;
    }
    chart = -1;
    show_cell(row, col);
}

/* ---------------------------------------------------------------- the picture */

static const unsigned SERIES[] = {0x3B78C3, 0xE8833A, 0x4FA35B, 0xC94F4F, 0x8A67BE, 0xD9A92B, 0x3FA6B5, 0xB56A93};
static unsigned series_color(int i) { return SERIES[i % 8]; }

static void nice_scale(double *low, double *high, double *step, int lines) {
    if (*low > 0 && *low < *high * 0.8) *low = 0;
    if (*high < 0) *high = 0;
    if (*high <= *low) *high = *low + (*low ? fabs(*low) : 1);
    double raw = (*high - *low) / lines, p = pow(10, floor(log10(raw))), m = raw / p;
    *step = (m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5 ? 2.5 : m <= 5 ? 5 : 10) * p;
    *low = floor(*low / *step + 1e-9) * *step, *high = ceil(*high / *step - 1e-9) * *step;
}

static void thick_line(canvas *c, double x0, double y0, double x1, double y1, double w, unsigned color) {
    int left = (int)(fmin(x0, x1) - w - 1), right = (int)(fmax(x0, x1) + w + 2), top = (int)(fmin(y0, y1) - w - 1), bottom = (int)(fmax(y0, y1) + w + 2);
    double dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy;
    for (int y = most(top, 0); y < bottom && y < c->height; y++)
        for (int x = most(left, 0); x < right && x < c->width; x++) {
            double t = len > 0 ? ((x + 0.5 - x0) * dx + (y + 0.5 - y0) * dy) / len : 0;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            double px = x + 0.5 - x0 - t * dx, py = y + 0.5 - y0 - t * dy, d = w / 2 + 0.5 - sqrt(px * px + py * py);
            if (d > 0) ui_box(c, x, y, 1, 1, 0, (unsigned)(255 - (d > 1 ? 255 : (int)(d * 255))) << 24 | color, (unsigned)(255 - (d > 1 ? 255 : (int)(d * 255))) << 24 | color);
        }
}

static int on_paper; /* being printed: the light colours, whatever the theme */
static unsigned tone(unsigned c) { return on_paper ? c : ui_theme(c); }
static void axis_text(double v, char out[40]) { number_general(fabs(v) < 1e-12 ? 0 : v, 6, out); }

/* A chart into a box of any canvas. */
static void draw_chart(canvas *c, const Sheet *s, const CellChart *ch, int x, int y, int w, int h) {
    ChartData d;
    char t[200];
    ui_box(c, x, y, w, h, on_paper ? 0 : 4, tone(0xFFFFFF), tone(0xFFFFFF));
    ui_frame(c, x, y, w, h, on_paper ? 0 : 4, tone(0xB9C6D6));
    int top = y + 10, bottom = y + h - 10, left = x + 12, right = x + w - 12;
    if (ch->title[0]) {
        int room = least(w - 20, ui_text_width(ch->title, 15, 1));
        ui_text_fit(c, x + (w - room) / 2, top, w - 20, ch->title, 15, 1, tone(0x1B2A3D)), top += 26;
    }
    if (chart_data(book, s, ch, &d) != 0) { ui_text_fit(c, x + 12, y + h / 2, w - 24, "There are no numbers in the cells it shows.", UI_SIZE, 0, tone(0x66768C)); return; }
    int pie = ch->kind == CHART_PIE, legend = pie ? least(d.count, 40) : d.series > 1 ? d.series : 0, widest = 0;
    for (int i = 0; i < legend; i++) {
        cell_shown(book, pie ? chart_label(s, ch, &d, i) : chart_name(s, ch, &d, i), t, sizeof(t), NULL);
        if (!t[0]) snprintf(t, sizeof(t), "%s %d", pie ? "Part" : "Series", i + 1);
        widest = most(widest, ui_text_width(t, 12, 0));
    }
    if (legend) {
        widest = least(widest, w / 3);
        right -= widest + 22;
        int ly = most(top, (top + bottom - legend * 18) / 2);
        for (int i = 0; i < legend && ly + 16 <= y + h; i++, ly += 18) {
            cell_shown(book, pie ? chart_label(s, ch, &d, i) : chart_name(s, ch, &d, i), t, sizeof(t), NULL);
            if (!t[0]) snprintf(t, sizeof(t), "%s %d", pie ? "Part" : "Series", i + 1);
            ui_box(c, right + 8, ly + 3, 10, 10, 2, series_color(i), series_color(i));
            ui_text_fit(c, right + 22, ly, widest, t, 12, 0, tone(0x1B2A3D));
        }
    }
    if (pie) {
        double all = 0, size = least(right - left, bottom - top) / 2.0 - 4, mid_x = (left + right) / 2.0, mid_y = (top + bottom) / 2.0;
        for (int i = 0; i < d.count; i++) if (d.values[i] > 0) all += d.values[i];
        double *ends = malloc(sizeof(double) * (size_t)d.count), sum = 0;
        for (int i = 0; ends && i < d.count; i++) sum += d.values[i] > 0 ? d.values[i] : 0, ends[i] = sum / all;
        for (int py = (int)(mid_y - size); ends && all > 0 && py <= mid_y + size; py++)
            for (int px = (int)(mid_x - size); px <= mid_x + size; px++) {
                if (px < 0 || py < 0 || px >= c->width || py >= c->height) continue;
                double dx = px + 0.5 - mid_x, dy = py + 0.5 - mid_y, r = sqrt(dx * dx + dy * dy), cover = size + 0.5 - r;
                if (cover <= 0) continue;
                double turn = atan2(dx, -dy) / (2 * M_PI);
                if (turn < 0) turn += 1;
                int i = 0;
                while (i < d.count - 1 && turn >= ends[i]) i++;
                unsigned a = (unsigned)(255 - (cover > 1 ? 255 : (int)(cover * 255))) << 24;
                ui_box(c, px, py, 1, 1, 0, a | series_color(i), a | series_color(i));
            }
        for (int i = 0; ends && all > 0 && i < d.count; i++) {
            double from = i ? ends[i - 1] : 0, part = ends[i] - from, angle = (from + part / 2) * 2 * M_PI;
            if (d.count > 1) thick_line(c, mid_x, mid_y, mid_x + sin(ends[i] * 2 * M_PI) * size, mid_y - cos(ends[i] * 2 * M_PI) * size, 1.5, tone(0xFFFFFF));
            if (part < 0.05) continue;
            snprintf(t, sizeof(t), "%d%%", (int)(part * 100 + 0.5));
            ui_text(c, (int)(mid_x + sin(angle) * size * 0.68) - ui_text_width(t, 12, 1) / 2, (int)(mid_y - cos(angle) * size * 0.68) - 8, t, 12, 1, 0xFFFFFF);
        }
        free(ends), chart_data_free(&d);
        return;
    }
    double low = 0, high = 0, step, xlow = 0, xhigh = 0, xstep = 1;
    int any = 0, lying = ch->kind == CHART_BARS, points = ch->kind == CHART_POINTS;
    for (int i = 0; i < d.series * d.count; i++) {
        double v = d.values[i];
        if (v != v) continue;
        if (!any || v < low) low = v;
        if (!any || v > high) high = v;
        any = 1;
    }
    if (ch->kind == CHART_COLUMNS || lying) { if (low > 0) low = 0; }
    nice_scale(&low, &high, &step, most(2, (lying ? right - left : bottom - top) / 45));
    int text_w = 0;
    for (double v = low; !lying && v <= high + step / 2; v += step) axis_text(v, t), text_w = most(text_w, ui_text_width(t, 11, 0));
    for (int k = 0; lying && k < d.count; k++) { cell_shown(book, chart_label(s, ch, &d, k), t, sizeof(t), NULL); if (!t[0]) snprintf(t, sizeof(t), "%d", k + 1); text_w = most(text_w, ui_text_width(t, 11, 0)); }
    left += least(text_w, w / 3) + 6, bottom -= 18;
    if (right - left < 20 || bottom - top < 20) { chart_data_free(&d); return; }
    double *xs = points ? malloc(sizeof(double) * (size_t)d.count) : NULL;
    if (xs) {
        for (int k = 0; k < d.count; k++) {
            const Cell *cell = chart_label(s, ch, &d, k);
            xs[k] = !d.labelled ? k + 1 : cell && cell->v.kind == IS_NUMBER ? cell->v.n : NAN;
            if (xs[k] != xs[k]) continue;
            if (!k || xs[k] < xlow) xlow = xs[k];
            if (!k || xs[k] > xhigh) xhigh = xs[k];
        }
        nice_scale(&xlow, &xhigh, &xstep, most(2, (right - left) / 70));
    }
#define UP(v) (bottom - ((v) - low) / (high - low) * (bottom - top))
#define ALONG(v) (left + ((v) - low) / (high - low) * (right - left))
    for (double v = low; v <= high + step / 2; v += step) {
        axis_text(v, t);
        unsigned line = fabs(v) < step / 1000 ? tone(0x7F8FA3) : tone(0xDFE6EE);
        if (lying) {
            ui_box(c, (int)ALONG(v), top, 1, bottom - top, 0, line, line);
            ui_text(c, (int)ALONG(v) - ui_text_width(t, 11, 0) / 2, bottom + 3, t, 11, 0, tone(0x66768C));
        } else {
            ui_box(c, left, (int)UP(v), right - left, 1, 0, line, line);
            ui_text(c, left - 6 - ui_text_width(t, 11, 0), (int)UP(v) - 8, t, 11, 0, tone(0x66768C));
        }
    }
    double place = (double)(lying ? bottom - top : right - left) / d.count;
    if (points && xs) {
        for (double v = xlow; v <= xhigh + xstep / 2; v += xstep) {
            int px = (int)(left + (v - xlow) / (xhigh - xlow) * (right - left));
            axis_text(v, t);
            ui_text(c, px - ui_text_width(t, 11, 0) / 2, bottom + 3, t, 11, 0, tone(0x66768C));
        }
    } else {
        int free_from = 0;
        for (int k = 0; k < d.count; k++) {
            cell_shown(book, chart_label(s, ch, &d, k), t, sizeof(t), NULL);
            if (!t[0]) snprintf(t, sizeof(t), "%d", k + 1);
            if (lying) {
                int ty = (int)(top + place * (k + 0.5)) - 8, room = least(text_w, w / 3), tw = least(room, ui_text_width(t, 11, 0));
                if (ty < free_from) continue;
                ui_text_fit(c, left - 6 - tw, ty, room + 1, t, 11, 0, tone(0x66768C)), free_from = ty + 14;
            } else {
                int tw = least(ui_text_width(t, 11, 0), most((int)place - 2, 60)), tx = (int)(left + place * (k + 0.5)) - tw / 2;
                if (tx < free_from || tx + tw > right + 20) continue;
                ui_text_fit(c, tx, bottom + 3, tw + 1, t, 11, 0, tone(0x66768C)), free_from = tx + tw + 8;
            }
        }
    }
    double zero = low > 0 ? low : high < 0 ? high : 0;
    for (int i = 0; i < d.series; i++) {
        unsigned color = series_color(i);
        double last_x = 0, last_y = 0;
        int joined = 0;
        for (int k = 0; k < d.count; k++) {
            double v = d.values[i * d.count + k];
            if (v != v) { joined = 0; continue; }
            if (ch->kind == CHART_COLUMNS || lying) {
                double thick = place * 0.75 / d.series, at = (lying ? top : left) + place * (k + 0.125) + thick * i;
                int a = (int)at, size = most(1, (int)(at + thick) - a - (thick > 5));
                double p0 = lying ? ALONG(zero) : UP(zero), p1 = lying ? ALONG(v) : UP(v);
                int from = (int)fmin(p0, p1), len = most(1, (int)fabs(p1 - p0));
                if (lying) ui_box(c, from, a, len, size, 0, color, color);
                else ui_box(c, a, from, size, len, 0, color, color);
                continue;
            }
            double px = points ? xs && xs[k] == xs[k] ? left + (xs[k] - xlow) / (xhigh - xlow) * (right - left) : NAN : left + place * (k + 0.5), py = UP(v);
            if (px != px) continue;
            if (!points && joined) thick_line(c, last_x, last_y, px, py, 2.2, color);
            if (points || d.count <= 40) thick_line(c, px, py, px, py, points ? 7 : 5.5, color);
            last_x = px, last_y = py, joined = 1;
        }
    }
    free(xs), chart_data_free(&d);
}

/* One cell's text in its box. `spill`: how far to the right it may go on. */
static void draw_text_in(canvas *c, const Cell *cell, int x, int y, int w, int h, int spill) {
    char t[2000];
    unsigned color;
    const CellStyle *s = cell_style(book, cell);
    cell_shown(book, cell, t, sizeof(t), &color);
    if (!t[0]) return;
    int kind = cell->v.kind, align = s->align ? s->align : kind == IS_NUMBER ? ALIGN_RIGHT : kind == IS_BOOL || kind == IS_ERROR ? ALIGN_MIDDLE : ALIGN_LEFT;
    unsigned ink = color ? color & 0xFFFFFF : s->ink ? s->ink & 0xFFFFFF : kind == IS_ERROR ? 0xC02A20 : 0x1B2A3D;
    /* (a colour that was chosen for the text goes with one that was chosen behind it; otherwise it follows the theme) */
    ink = s->fill && !s->ink && !color ? 0x1B2A3D : s->fill ? ink : ui_theme(ink);
    int tw = ui_text_width(t, UI_SIZE, s->bold);
    if (kind == IS_NUMBER && tw > w - 6) {
        /* fewer decimals if the format leaves it open, or else ### */
        if (!s->format) for (int digits = 9; digits > 0 && tw > w - 6; digits--) number_general(cell->v.n, digits, t), tw = ui_text_width(t, UI_SIZE, s->bold);
        if (tw > w - 6) { int n = most(1, (w - 6) / 8); if (n > 100) n = 100; memset(t, '#', (size_t)n), t[n] = 0; tw = ui_text_width(t, UI_SIZE, s->bold); align = ALIGN_LEFT; }
    }
    canvas part = *c;
    int x0 = most(x, 0), y0 = most(y, 0), x1 = least(x + (spill > w ? spill : w) - 1, c->width), y1 = least(y + h, c->height);
    if (x1 <= x0 || y1 <= y0) return;
    part.pixels = c->pixels + (size_t)y0 * (size_t)c->stride + x0, part.width = x1 - x0, part.height = y1 - y0;
    x -= x0, y -= y0;
    if (s->wrap || strchr(t, '\n')) {
        int ty = y + 2;
        for (char *p = t; *p && ty < part.height;) {
            char *line = strchr(p, '\n');
            if (line) *line = 0;
            do {
                int n = s->wrap ? ui_text_break(p, w - 6, UI_SIZE, s->bold) : (int)strlen(p);
                char was = p[n];
                p[n] = 0;
                int lw = ui_text_width(p, UI_SIZE, s->bold);
                ui_text(&part, align == ALIGN_RIGHT ? x + w - 4 - lw : align == ALIGN_MIDDLE ? x + (w - lw) / 2 : x + 3, ty, p, UI_SIZE, s->bold, ink);
                p[n] = was, p += n, ty += 17;
                while (*p == ' ') p++;
            } while (*p && ty < part.height);
            if (!line) break;
            p = line + 1;
        }
        return;
    }
    int tx = align == ALIGN_RIGHT ? x + w - 4 - tw : align == ALIGN_MIDDLE ? x + (w - tw) / 2 : x + 3, ty = y + h - 18;
    if (h > 30) ty = y + (h - 16) / 2;
    ui_text(&part, tx, ty, t, UI_SIZE, s->bold, ink);
    if (s->italic) { /* (slanted by moving its rows: there is no italic in the windows' text) */
        for (int row = 0; row < 16; row++) {
            int py = ty + row, by = (12 - row) / 4;
            if (py < 0 || py >= part.height || by <= 0) continue;
            unsigned *px = part.pixels + (size_t)py * (size_t)part.stride;
            for (int k = least(tx + tw + by, part.width) - 1; k >= most(tx, 0) + by; k--) px[k] = px[k - by];
        }
    }
    if (s->underline) ui_box(&part, tx, ty + 15, tw, 1, 0, ink, ink);
}

static CellArea refs[16]; /* the cells the formula that is written means, on this sheet */
static int ref_count;
static void find_refs(void) {
    ref_count = 0;
    if (!editing || text[0] != '=') return;
    int quote = 0;
    for (int i = 1; text[i] && ref_count < 16; i++) {
        char b = text[i - 1];
        if (text[i] == '"') quote = !quote;
        if (quote || (b >= '0' && b <= '9') || ((b | 32) >= 'a' && (b | 32) <= 'z') || b == '_' || b == '.' || b == '$') continue;
        int n;
        if (b == '!') {
            char name[70];
            int k = i - 1, end = i - 1;
            if (k > 0 && text[k - 1] == '\'') { end = --k; while (k > 0 && text[k - 1] != '\'') k--; }
            else while (k > 0 && (text[k - 1] == '_' || text[k - 1] == '.' || (text[k - 1] & 0x80) || (text[k - 1] >= '0' && text[k - 1] <= '9') || ((text[k - 1] | 32) >= 'a' && (text[k - 1] | 32) <= 'z'))) k--;
            snprintf(name, sizeof(name), "%.*s", least(end - k, 69), text + k);
            if (sheet_find(book, name, (int)strlen(name)) != now) continue;
        } else if (now != edit_sheet) continue;
        if ((n = area_read(text + i, &refs[ref_count])) > 0) ref_count++, i += n - 1;
    }
}

static void outline(canvas *c, int x, int y, int w, int h, int thick, unsigned color) {
    ui_box(c, x, y, w, thick, 0, color, color), ui_box(c, x, y + h - thick, w, thick, 0, color, color);
    ui_box(c, x, y, thick, h, 0, color, color), ui_box(c, x + w - thick, y, thick, h, 0, color, color);
}
/* Where an area is on the view; 0: nowhere. */
static int area_box(CellArea a, int *x, int *y, int *w, int *h) {
    int fr = sheet()->freeze_rows, fc = sheet()->freeze_cols, r0 = a.row, c0 = a.col, r1 = a.row + a.rows, c1 = a.col + a.cols;
    if (r0 >= fr && r0 < P.top) r0 = P.top;
    if (c0 >= fc && c0 < P.left) c0 = P.left;
    if (r0 >= r1 || c0 >= c1 || (*x = col_x(c0)) < 0 || (*y = row_y(r0)) < 0) return 0;
    *w = *h = 0;
    for (int c = c0; c < c1 && *x + *w <= view.width + 4; c++) { if (c >= fc && c < P.left) { c = P.left - 1; continue; } *w += col_w(c); }
    for (int r = r0; r < r1 && *y + *h <= view.height + 4; r++) { if (r >= fr && r < P.top) { r = P.top - 1; continue; } *h += row_h(r); }
    return 1;
}

static void draw_cells(void) {
    const Sheet *s = sheet();
    CellArea sel = chosen_whole();
    unsigned rule = ui_theme(0xDCE3EB);
    view = *cv;
    view.pixels = cv->pixels + (size_t)(TOP + HEAD_H) * (size_t)cv->stride + SIDE, view.width = W - SIDE - SCROLL_W, view.height = H - TOP - HEAD_H - FOOT - SCROLL_W;
    if (view.width < 10 || view.height < 10) return;
    ui_box(&view, 0, 0, view.width, view.height, 0, UI_PAPER, UI_PAPER);
    /* which rows and columns there are to see */
    static int cols[600], xs[601], rows[600], ys[601];
    int nc = 0, nr = 0, at = 0;
    for (int c = s->freeze_cols ? 0 : P.left; nc < 600 && at < view.width && c < SHEET_COLS; c++) { if (c == s->freeze_cols && c < P.left) c = P.left; cols[nc] = c, xs[nc++] = at, at += col_w(c); }
    xs[nc] = at, at = 0;
    for (int r = s->freeze_rows ? 0 : P.top; nr < 600 && at < view.height && r < SHEET_ROWS; r++) { if (r == s->freeze_rows && r < P.top) r = P.top; rows[nr] = r, ys[nr++] = at, at += row_h(r); }
    ys[nr] = at;
    /* what is behind: colours, lines, what is chosen */
    for (int i = 0; i < nr; i++)
        for (int k = 0; k < nc; k++) {
            const Cell *c = cell_at(s, rows[i], cols[k]);
            unsigned fill = cell_style(book, c)->fill;
            int x = xs[k], y = ys[i], w = xs[k + 1] - x, h = ys[i + 1] - y;
            if (fill) ui_box(&view, x, y, w, h, 0, fill & 0xFFFFFF, fill & 0xFFFFFF);
            else ui_box(&view, x + w - 1, y, 1, h, 0, rule, rule), ui_box(&view, x, y + h - 1, w, 1, 0, rule, rule);
        }
    for (int m = 0; m < s->merged_count; m++) {
        int x, y, w, h;
        if (!area_box(s->merged[m], &x, &y, &w, &h)) continue;
        unsigned fill = cell_style(book, cell_at(s, s->merged[m].row, s->merged[m].col))->fill;
        ui_box(&view, x, y, w - 1, h - 1, 0, fill ? fill & 0xFFFFFF : UI_PAPER, fill ? fill & 0xFFFFFF : UI_PAPER);
    }
    if (chart < 0 && (sel.rows > 1 || sel.cols > 1)) {
        int x, y, w, h, fx, fy, fw, fh;
        unsigned tint = 0xD0000000 | (ui_accent(0x3C7FB1) & 0xFFFFFF);
        int first = area_box((CellArea){P.row, P.col, 1, 1}, &fx, &fy, &fw, &fh);
        if (area_box(sel, &x, &y, &w, &h)) {
            if (!first) fx = fy = fw = fh = 0;
            for (int i = 0; i < nr; i++)
                for (int k = 0; k < nc; k++)
                    if (rows[i] >= sel.row && rows[i] < sel.row + sel.rows && cols[k] >= sel.col && cols[k] < sel.col + sel.cols && !(rows[i] == P.row && cols[k] == P.col)) ui_box(&view, xs[k], ys[i], xs[k + 1] - xs[k], ys[i + 1] - ys[i], 0, tint, tint);
        }
    }
    /* texts: one that is too long goes on over the empty cells beside it */
    for (int i = 0; i < nr; i++) {
        for (int k = -1; k < nc; k++) {
            int col = k < 0 ? -1 : cols[k], x = k < 0 ? 0 : xs[k];
            if (k < 0) { /* one that begins left of what is to be seen */
                if (!nc || s->freeze_cols) continue;
                for (col = cols[0] - 1; col >= 0 && col > cols[0] - 30 && !cell_at(s, rows[i], col);) x -= col_w(col--);
                if (col < 0 || col <= cols[0] - 30) continue;
                x -= col_w(col);
            }
            const Cell *c = cell_at(s, rows[i], col);
            if (!c || c->v.kind == IS_EMPTY || (editing && edit_sheet == now && rows[i] == edit_row && col == edit_col)) continue;
            int m = s->merged_count ? sheet_merged(s, rows[i], col) : -1, w = col_w(col), h = ys[i + 1] - ys[i], spill = w;
            if (m >= 0) continue; /* (below) */
            if (c->v.kind == IS_TEXT && cell_style(book, c)->align < ALIGN_MIDDLE && !cell_style(book, c)->wrap)
                for (int n = col + 1; n < SHEET_COLS && x + spill < view.width; n++) {
                    const Cell *next = cell_at(s, rows[i], n);
                    if ((next && next->v.kind != IS_EMPTY) || (s->merged_count && sheet_merged(s, rows[i], n) >= 0)) break;
                    spill += col_w(n);
                }
            draw_text_in(&view, c, x, ys[i], w, h, spill);
        }
    }
    for (int m = 0; m < s->merged_count; m++) {
        const CellArea *a = &s->merged[m];
        const Cell *c = cell_at(s, a->row, a->col);
        int x, y, w, h;
        if (c && area_box(*a, &x, &y, &w, &h)) draw_text_in(&view, c, x, y, w, h, w);
    }
    unsigned dark = ui_theme(0x34465C);
    for (int i = 0; i < nr; i++)
        for (int k = 0; k < nc; k++) {
            const Cell *c = cell_at(s, rows[i], cols[k]);
            int e = c ? cell_style(book, c)->edges : 0, x = xs[k], y = ys[i], w = xs[k + 1] - x, h = ys[i + 1] - y;
            if (!e) continue;
            if (e & EDGE_TOP) ui_box(&view, x - 1, y - 1, w + 1, 1, 0, dark, dark);
            if (e & EDGE_BOTTOM) ui_box(&view, x - 1, y + h - 1, w + 1, 1, 0, dark, dark);
            if (e & EDGE_LEFT) ui_box(&view, x - 1, y - 1, 1, h + 1, 0, dark, dark);
            if (e & EDGE_RIGHT) ui_box(&view, x + w - 1, y - 1, 1, h + 1, 0, dark, dark);
        }
    if (s->freeze_cols) ui_box(&view, frozen_w() - 1, 0, 1, view.height, 0, ui_theme(0x8A9BB0), ui_theme(0x8A9BB0));
    if (s->freeze_rows) ui_box(&view, 0, frozen_h() - 1, view.width, 1, 0, ui_theme(0x8A9BB0), ui_theme(0x8A9BB0));
    int x, y, w, h;
    if (copied.book == book && copied.sheet == now && copied.serial == gui_clipboard_serial() && area_box(copied.a, &x, &y, &w, &h))
        for (int i = 0; i < w + h; i += 6) { /* a dashed line around what was copied */
            if (i < w) ui_box(&view, x + i, y, least(4, w - i), 1, 0, UI_BLUE, UI_BLUE), ui_box(&view, x + i, y + h - 1, least(4, w - i), 1, 0, UI_BLUE, UI_BLUE);
            if (i < h) ui_box(&view, x, y + i, 1, least(4, h - i), 0, UI_BLUE, UI_BLUE), ui_box(&view, x + w - 1, y + i, 1, least(4, h - i), 0, UI_BLUE, UI_BLUE);
        }
    find_refs();
    for (int i = 0; i < ref_count; i++) if (area_box(refs[i], &x, &y, &w, &h)) {
        ui_box(&view, x, y, w, h, 0, 0xD8000000 | series_color(i), 0xD8000000 | series_color(i));
        outline(&view, x - 1, y - 1, w + 1, h + 1, 1, series_color(i));
    }
    if (chart < 0 && !(editing && edit_sheet != now) && area_box(sel, &x, &y, &w, &h)) {
        unsigned color = ui_accent(0x2F74B5);
        outline(&view, x - 1, y - 1, w + 1, h + 1, 2, color);
        if (!editing) ui_box(&view, x + w - 4, y + h - 4, 7, 7, 0, UI_PAPER, UI_PAPER), ui_box(&view, x + w - 3, y + h - 3, 5, 5, 0, color, color);
    }
    if (hold == HOLD_FILL && area_box(fill_to, &x, &y, &w, &h)) outline(&view, x - 1, y - 1, w + 1, h + 1, 1, ui_theme(0x66768C));
    for (int i = 0; i < s->chart_count; i++) {
        const CellChart *c = &s->charts[i];
        /* (its corner may be above or left of what is to be seen) */
        int cx = 0, cy = 0;
        if (c->col < P.left && c->col >= s->freeze_cols) for (int k = c->col; k < P.left && cx > -4000; k++) cx -= col_w(k);
        if (c->row < P.top && c->row >= s->freeze_rows) for (int k = c->row; k < P.top && cy > -4000; k++) cy -= row_h(k);
        if (cx) cx += frozen_w();
        else if ((cx = col_x(c->col)) < 0) continue;
        if (cy) cy += frozen_h();
        else if ((cy = row_y(c->row)) < 0) continue;
        if (cx + c->w < 0 || cy + c->h < 0) continue;
        draw_chart(&view, s, c, cx, cy, c->w, c->h);
        if (i == chart) {
            outline(&view, cx - 1, cy - 1, c->w + 2, c->h + 2, 2, ui_accent(0x2F74B5));
            ui_box(&view, cx + c->w - 6, cy + c->h - 6, 9, 9, 0, ui_accent(0x2F74B5), ui_accent(0x2F74B5));
        }
    }
    /* the cell that is written in */
    if (editing && edit_sheet == now && area_box((CellArea){edit_row, edit_col, 1, 1}, &x, &y, &w, &h)) {
        int tw = ui_text_width(text, UI_SIZE, 0) + 10, wide = least(most(w, tw), view.width - x);
        ui_box(&view, x, y, wide, h, 0, UI_PAPER, UI_PAPER);
        outline(&view, x - 1, y - 1, wide + 1, h + 1, 2, ui_accent(0x2F74B5));
        char t[8192];
        memcpy(t, text, (size_t)caret), t[caret] = 0;
        int cx = ui_text_width(t, UI_SIZE, 0), off = tw > wide ? most(0, cx - wide + 14) : 0;
        canvas in = view;
        in.pixels += (size_t)y * (size_t)view.stride + x + 1, in.width = least(wide - 2, view.width - x - 1), in.height = least(h - 1, view.height - y);
        if (in.width > 0 && in.height > 0) {
            if (chosen_from != caret) {
                int a = least(chosen_from, caret), b = most(chosen_from, caret);
                memcpy(t, text, (size_t)b), t[b] = 0;
                int xb = ui_text_width(t, UI_SIZE, 0);
                t[a] = 0;
                int xa = ui_text_width(t, UI_SIZE, 0);
                ui_box(&in, 2 + xa - off, 1, xb - xa, h - 3, 0, ui_theme(0xB9D6F2), ui_theme(0xB9D6F2));
            }
            ui_text(&in, 2 - off, h - 18, text, UI_SIZE, 0, UI_INK);
            ui_box(&in, 2 + cx - off, 2, 1, h - 5, 0, UI_INK, UI_INK);
        }
    }
    /* A, B, C and 1, 2, 3 */
    canvas head = *cv;
    ui_surface(cv, 0, TOP, W, HEAD_H, 0, 0xF4F7FB, 0xE6ECF3);
    ui_surface(cv, 0, TOP + HEAD_H, SIDE, view.height + SCROLL_W, 0, 0xF1F5FA, 0xF1F5FA);
    head.width = W - SCROLL_W, head.height = TOP + HEAD_H + view.height;
    for (int k = 0; k < nc; k++) {
        char n[8];
        int in = cols[k] >= sel.col && cols[k] < sel.col + sel.cols && chart < 0;
        column_name(cols[k], n);
        if (in) ui_surface(&head, SIDE + xs[k], TOP, xs[k + 1] - xs[k], HEAD_H, 0, 0xCFE2F5, 0xBBD5EE);
        ui_text(&head, SIDE + (xs[k] + xs[k + 1] - ui_text_width(n, 12, in)) / 2, TOP + 3, n, 12, in, in ? UI_INK : UI_FAINT);
        ui_box(&head, SIDE + xs[k + 1] - 1, TOP + 3, 1, HEAD_H - 6, 0, UI_RULE, UI_RULE);
    }
    for (int i = 0; i < nr; i++) {
        char n[12];
        int in = rows[i] >= sel.row && rows[i] < sel.row + sel.rows && chart < 0;
        snprintf(n, sizeof(n), "%d", rows[i] + 1);
        int y0 = TOP + HEAD_H + ys[i], h0 = least(ys[i + 1] - ys[i], head.height - y0);
        if (in) ui_surface(&head, 0, y0, SIDE, h0, 0, 0xCFE2F5, 0xCFE2F5);
        ui_text(&head, (SIDE - ui_text_width(n, 12, in)) / 2, y0 + (ys[i + 1] - ys[i] - 16) / 2, n, 12, in, in ? UI_INK : UI_FAINT);
        ui_box(&head, 4, y0 + h0 - 1, SIDE - 8, 1, 0, UI_RULE, UI_RULE);
    }
    ui_box(cv, SIDE - 1, TOP, 1, HEAD_H + view.height, 0, ui_theme(0xB3C0CF), ui_theme(0xB3C0CF));
    ui_box(cv, 0, TOP + HEAD_H - 1, W, 1, 0, ui_theme(0xB3C0CF), ui_theme(0xB3C0CF));
}

/* How far one can scroll: a bit beyond what is used. */
static int all_rows(void) { return least(SHEET_ROWS, most(sheet()->rows + 20, P.top + 60)); }
static int all_cols(void) { return least(SHEET_COLS, most(sheet()->cols + 5, P.left + 20)); }

static int tool(int x, int w, int id, const char *label, const char *tip, int state) {
    int lit = my >= 5 && my < BAR - 5 && mx >= x && mx < x + w;
    ui_button(cv, x, 6, w, BAR - 12, label, state | (lit && !(state & UI_OFF) ? UI_LIT : 0));
    if (tool_count < 40) tools[tool_count++] = (Tool){(short)x, (short)w, id, tip};
    return x + w + 3;
}

/* What is written about the function the caret is in. */
static int function_hint(char *out, size_t max, char *begun) {
    int depth = 0, i = caret - 1;
    begun[0] = 0;
    if (!editing || text[0] != '=') return 0;
    /* a name that is being typed? */
    int k = caret;
    while (k > 1 && (((text[k - 1] | 32) >= 'a' && (text[k - 1] | 32) <= 'z') || text[k - 1] == '.')) k--;
    const char *name, *says;
    if (caret - k >= 1 && !(text[caret] >= '0' && text[caret] <= '9') && !(k > 1 && text[k - 1] >= '0' && text[k - 1] <= '9')) {
        int n = 0;
        out[0] = 0;
        for (int f = 0; formula_function(f, &name, &says); f++) {
            if (strncasecmp(name, text + k, (size_t)(caret - k))) continue;
            const char *bar = strchr(says, '|');
            if (!n) snprintf(begun, 32, "%s", name);
            if (n < 7) snprintf(out + strlen(out), max - strlen(out), "%s%s(%.*s)  %s", n ? "\n" : "", name, (int)(bar - says), says, bar + 1);
            n++;
        }
        if (n) return 1;
    }
    for (; i > 0; i--) {
        if (text[i] == ')') depth++;
        if (text[i] == '(' && depth-- == 0) break;
    }
    if (i <= 0) return 0;
    k = i;
    while (k > 1 && (((text[k - 1] | 32) >= 'a' && (text[k - 1] | 32) <= 'z') || text[k - 1] == '.' || (text[k - 1] >= '0' && text[k - 1] <= '9'))) k--;
    for (int f = 0; formula_function(f, &name, &says); f++)
        if ((int)strlen(name) == i - k && !strncasecmp(name, text + k, (size_t)(i - k))) {
            const char *bar = strchr(says, '|');
            snprintf(out, max, "%s(%.*s)\n%s", name, (int)(bar - says), says, bar + 1);
            return 1;
        }
    return 0;
}

static int tab_x[260], in_menu;
static void draw(void) {
    cv = &win->pixels, W = win->width, H = win->height;
    char t[8300], n[44];
    CellArea a = chosen();
    const Cell *cell = cell_at(sheet(), P.row, P.col);
    const CellStyle *st = cell_style(book, cell);
    SIDE = most(44, ui_text_width("0", 12, 1) * (P.top > 99900 ? 7 : P.top > 9900 ? 6 : 5) + 6);
    ui_box(cv, 0, 0, W, H, 0, UI_PANEL, UI_PANEL);
    ui_toolbar(cv, 0, 0, W, BAR);
    gui_pointer(win, SIDE, TOP + HEAD_H, W - SIDE - SCROLL_W, H - TOP - HEAD_H - FOOT - SCROLL_W, POINT_CROSS);
    tool_count = 0;
    int x = 8;
    x = tool(x, 44, T_NEW, "New", "A new, empty one (Ctrl+N)", 0);
    x = tool(x, 48, T_OPEN, "Open", "Open a file (Ctrl+O)", 0);
    x = tool(x, 46, T_SAVE, "Save", "Save (Ctrl+S; with Shift: under another name)", 0) + 7;
    x = tool(x, 28, T_UNDO, "\xE2\x86\xB6", "Take back (Ctrl+Z)", book->undo || (book->step) ? 0 : UI_OFF);
    x = tool(x, 28, T_REDO, "\xE2\x86\xB7", "Do again (Ctrl+Y)", book->redo ? 0 : UI_OFF) + 7;
    x = tool(x, 26, T_BOLD, "B", "Bold (Ctrl+B)", st->bold ? UI_ON : 0);
    x = tool(x, 26, T_ITALIC, "I", "Slanted (Ctrl+I)", st->italic ? UI_ON : 0);
    x = tool(x, 26, T_UNDERLINE, "U", "Underlined (Ctrl+U)", st->underline ? UI_ON : 0) + 7;
    static const char *const ALIGN[] = {"", "On the left", "In the middle", "On the right"};
    for (int i = 1; i < 4; i++) {
        int at = x;
        x = tool(x, 28, T_LEFT + i - 1, "", ALIGN[i], st->align == i ? UI_ON : 0);
        for (int k = 0; k < 4; k++) { int w = k & 1 ? 8 : 14; ui_box(cv, i == 1 ? at + 7 : i == 2 ? at + 14 - w / 2 : at + 21 - w, 13 + k * 4, w, 1, 0, st->align == i ? 0xFFFFFF : UI_INK, st->align == i ? 0xFFFFFF : UI_INK); }
    }
    x += 7;
    x = tool(x, 66, T_FORMAT, "Format \xE2\x96\xBE", "How numbers and dates are shown", 0);
    int at = x;
    x = tool(x, 44, T_FILL, "Fill", "The colour behind it", 0);
    ui_box(cv, at + 8, BAR - 13, 28, 3, 1, st->fill ? st->fill & 0xFFFFFF : 0xFFE680, st->fill ? st->fill & 0xFFFFFF : 0xFFE680);
    at = x;
    x = tool(x, 44, T_INK, "Text", "The colour of the text", 0);
    ui_box(cv, at + 8, BAR - 13, 28, 3, 1, st->ink ? st->ink & 0xFFFFFF : 0xC02A20, st->ink ? st->ink & 0xFFFFFF : 0xC02A20);
    x = tool(x, 52, T_EDGE, "Lines", "Lines around cells", 0) + 7;
    x = tool(x, 28, T_SUM, "\xCE\xA3", "Add up what is above or beside it (Alt+=)", 0);
    x = tool(x, 50, T_CHART, "Chart", "Draw the chosen cells as a chart", 0);
    x = tool(x, 38, T_SORT_UP, "A\xE2\x86\x93Z", "Sort by this column, the smallest first", 0);
    x = tool(x, 38, T_SORT_DOWN, "Z\xE2\x86\x93" "A", "Sort by this column, the largest first", 0);
    x = tool(x, 46, T_PRINT, "Print", "Print (Ctrl+P)", 0);
    /* the name and the formula */
    if (a.rows == 1 && a.cols == 1) cell_name(P.row, P.col, n);
    else snprintf(n, sizeof(n), "%d x %d", a.rows, a.cols);
    ui_surface(cv, 6, BAR + 3, 88, 24, 3, 0xFFFFFF, 0xFFFFFF), ui_edge(cv, 6, BAR + 3, 88, 24, 3, 0x9FB2C8);
    ui_text(cv, 50 - ui_text_width(n, UI_SIZE, 1) / 2, BAR + 7, n, UI_SIZE, 1, UI_INK);
    ui_button(cv, 98, BAR + 3, 30, 24, "fx", my >= BAR + 3 && my < TOP - 3 && mx >= 98 && mx < 128 ? UI_LIT : 0);
    if (editing) snprintf(t, sizeof(t), "%s", text);
    else cell_typed(book, cell, t, sizeof(t));
    for (char *p = t; *p; p++) if (*p == '\n') *p = ' ';
    if (finding) ui_field(cv, 132, BAR + 3, W - 138, 24, find_line.text, find_line.caret, "Find in this sheet; Enter: the next one, Esc: enough");
    else {
        ui_surface(cv, 132, BAR + 3, W - 138, 24, 3, 0xFFFFFF, 0xFFFFFF), ui_edge(cv, 132, BAR + 3, W - 138, 24, 3, editing ? 0x3C7FB1 : 0x9FB2C8);
        int off = 0, cx = 0;
        if (editing) {
            char was = t[caret];
            t[caret] = 0, cx = ui_text_width(t, UI_SIZE, 0), t[caret] = was;
            off = most(0, cx - (W - 160));
        }
        canvas in = *cv;
        in.pixels += (size_t)(BAR + 4) * (size_t)cv->stride + 138, in.width = W - 150, in.height = 22;
        ui_text(&in, -off, 3, t, UI_SIZE, 0, UI_INK);
        if (editing) ui_box(&in, cx - off, 3, 1, 16, 0, UI_INK, UI_INK);
    }
    draw_cells();
    /* scroll bars */
    ui_scrollbar(cv, W - SCROLL_W, TOP + HEAD_H, SCROLL_W, view.height, P.top, most(1, row_at(view.height - 1) - P.top), all_rows());
    ui_scrollbar(cv, SIDE, TOP + HEAD_H + view.height, view.width, SCROLL_W, P.left, most(1, col_at(view.width - 1) - P.left), all_cols());
    /* the sheets */
    int fy = H - FOOT;
    ui_box(cv, 0, fy, W, FOOT, 0, UI_PANEL, UI_PANEL), ui_box(cv, 0, fy, W, 1, 0, UI_RULE, UI_RULE);
    x = 8;
    for (int i = 0; i < book->count && i < 256; i++) {
        tab_x[i] = x;
        if (book->sheets[i].hidden) { tab_x[i + 1] = x; continue; }
        int w = least(ui_text_width(book->sheets[i].name, UI_SIZE, i == now), 160) + 20;
        if (i == now) ui_surface(cv, x, fy, w, FOOT - 4, 3, 0xFFFFFF, 0xFFFFFF), ui_edge(cv, x, fy - 3, w, FOOT - 1, 3, 0xB3C0CF);
        else if (my >= fy && mx >= x && mx < x + w) ui_pick(cv, x, fy + 2, w, FOOT - 6, 0);
        ui_text_fit(cv, x + 10, fy + 4, 160, book->sheets[i].name, UI_SIZE, i == now, i == now ? UI_BLUE : UI_INK);
        x += w + 2, tab_x[i + 1] = x;
    }
    ui_button(cv, x + 2, fy + 4, 24, 20, "+", my >= fy && mx >= x + 2 && mx < x + 26 ? UI_LIT : 0);
    x += 40;
    /* what is chosen, added up */
    t[0] = 0;
    if (said[0] && uptime_ms() - said_at < 6000) snprintf(t, sizeof(t), "%s", said);
    else if (a.rows > 1 || a.cols > 1) {
        CellArea u = chosen_used();
        double sum = 0;
        int numbers = 0, all = 0;
        for (int c = 0; c < u.cols; c++) for (int r = 0; r < u.rows; r++) {
            const Cell *k = cell_at(sheet(), u.row + r, u.col + c);
            if (!k || k->v.kind == IS_EMPTY) continue;
            all++;
            if (k->v.kind == IS_NUMBER) sum += k->v.n, numbers++;
        }
        char s1[40], s2[40];
        number_general(sum, 10, s1), number_general(numbers ? sum / numbers : 0, 8, s2);
        if (numbers > 0) snprintf(t, sizeof(t), "Sum: %s    Average: %s    Count: %d", s1, s2, all);
        else if (all) snprintf(t, sizeof(t), "Count: %d", all);
    }
    int tw = least(ui_text_width(t, UI_SIZE, 0), most(0, W - x - 12));
    ui_text_fit(cv, W - tw - 12, fy + 5, tw + 1, t, UI_SIZE, 0, UI_FAINT);
    /* hints */
    char begun[40], hint[900];
    int cx, cy, cw, ch;
    if (function_hint(hint, sizeof(hint), begun) && edit_sheet == now && area_box((CellArea){edit_row, edit_col, 1, 1}, &cx, &cy, &cw, &ch)) ui_tip(cv, SIDE + cx - 8, TOP + HEAD_H + cy + ch - 14, hint);
    else if (hold == HOLD_NONE && my >= 5 && my < BAR - 5) for (int i = 0; i < tool_count; i++) if (mx >= tools[i].x && mx < tools[i].x + tools[i].w && !in_menu) ui_tip(cv, mx, my, tools[i].tip);
    /* the title */
    char title[GUI_TEXT];
    const char *name = strrchr(path, '/');
    snprintf(title, sizeof(title), "%s%s - Spreadsheet", book->changes != saved_changes ? "*" : "", path[0] ? name ? name + 1 : path : "Untitled");
    if (strcmp(title, win->title)) gui_set_title(win, title);
    gui_unsaved(win, book->changes != saved_changes);
    gui_update(win, 0, 0, W, H);
}

/* ---------------------------------------------------------------- writing in cells */

static void edit_begin(const char *with, int new_text) {
    edit_row = P.row, edit_col = P.col, edit_sheet = now, edit_new = new_text;
    if (!keeping && (P.to_row != P.row || P.to_col != P.col)) keep = chosen(), keeping = 1;
    if (with) snprintf(text, sizeof(text), "%s", with);
    else cell_typed(book, cell_at(sheet(), P.row, P.col), text, sizeof(text));
    caret = chosen_from = (int)strlen(text), point_from = -1, editing = 1, chart = -1;
    show_cell(P.row, P.col);
}
static void edit_put(const char *s, int n) {
    int a = least(caret, chosen_from), b = most(caret, chosen_from), len = (int)strlen(text);
    if (len - (b - a) + n >= (int)sizeof(text)) return;
    memmove(text + a + n, text + b, (size_t)(len - b + 1));
    memcpy(text + a, s, (size_t)n);
    caret = chosen_from = a + n, point_from = -1;
}
/* Take what was written. 0: it cannot be, and is still being written. */
static int edit_done(void) {
    if (!editing) return 1;
    const char *why = NULL;
    /* =SUM(A1:A3 gets the brackets that are missing */
    if (text[0] == '=' && text[1]) {
        int open = 0, quote = 0;
        for (char *p = text; *p; p++) { if (*p == '"') quote = !quote; if (!quote) open += (*p == '(') - (*p == ')'); }
        while (!quote && open-- > 0 && strlen(text) + 1 < sizeof(text)) strcat(text, ")");
        Formula *f = formula_read(book, edit_sheet, text, &why);
        if (!f) { say(why ? why : "This formula cannot be read."); return 0; }
        formula_free(f);
        /* sum(a1) is written SUM(A1) */
        for (char *p = text, in = 0; *p; p++) {
            if (*p == '"' || *p == '\'') in = in ? in == *p ? 0 : in : *p;
            if (!in && *p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
        }
    }
    char old[8192];
    cell_typed(book, cell_at(&book->sheets[edit_sheet], edit_row, edit_col), old, sizeof(old));
    editing = 0, now = edit_sheet;
    if (strcmp(old, text)) {
        book_step(book, 0);
        cell_type(book, edit_sheet, edit_row, edit_col, text);
        book_work_out(book);
        const Cell *c = cell_at(sheet(), edit_row, edit_col);
        if (c && c->v.kind == IS_ERROR && c->v.error == ERR_LOOP) say("This formula needs its own result: it goes round in circles.");
    }
    return 1;
}
static void edit_leave(void) { editing = 0, now = edit_sheet; }

/* Would a reference fit where the caret is? */
static int can_point(void) {
    if (!editing || text[0] != '=' || caret != chosen_from) return 0;
    if (point_from >= 0 && caret == point_to) return 1;
    char b = caret > 0 ? text[caret - 1] : 0;
    int k = caret - 1;
    while (k > 0 && text[k] == ' ') k--;
    b = text[k];
    return strchr("=(,;+-*/^&<>:", b) != NULL;
}
static void point_at(CellArea a) {
    char n[44], whole[120];
    area_name(a, n);
    if (now != edit_sheet) {
        const char *s = sheet()->name;
        int plain = 1;
        for (const char *p = s; *p; p++) if (!((*p | 32) >= 'a' && (*p | 32) <= 'z') && *p != '_') plain = 0;
        snprintf(whole, sizeof(whole), plain ? "%s!%s" : "'%s'!%s", s, n);
    } else snprintf(whole, sizeof(whole), "%s", n);
    if (point_from >= 0 && caret == point_to) chosen_from = point_from;
    int from = least(caret, chosen_from);
    edit_put(whole, (int)strlen(whole));
    point_from = from, point_to = caret, pointed = a;
}
/* F4: A1 -> $A$1 -> A$1 -> $A1 -> A1 */
static void turn_dollars(void) {
    int from = caret;
    while (from > 0 && (text[from - 1] == '$' || (text[from - 1] >= '0' && text[from - 1] <= '9') || ((text[from - 1] | 32) >= 'a' && (text[from - 1] | 32) <= 'z'))) from--;
    CellArea a;
    int n = area_read(text + from, &a);
    char *colon = n ? strchr(text + from, ':') : NULL;
    if (colon && colon < text + from + n) { n = (int)(colon - text) - from; }
    if (!n) return;
    int col = text[from] == '$', row = 0, k = from + col;
    char letters[8] = "", t[40];
    for (int i = 0; ((text[k] | 32) >= 'a' && (text[k] | 32) <= 'z') && i < 6; k++, i++) letters[i] = text[k], letters[i + 1] = 0;
    if (text[k] == '$') row = 1, k++;
    int next = col && row ? 1 : row ? 2 : col ? 0 : 3; /* 3: both, 1: row, 2: column */
    snprintf(t, sizeof(t), "%s%s%s%.*s", next == 3 || next == 2 ? "$" : "", letters, next == 3 || next == 1 ? "$" : "", from + n - k, text + k);
    chosen_from = from, caret = from + n;
    edit_put(t, (int)strlen(t));
}

/* ---------------------------------------------------------------- doing things with the chosen cells */

static void each_style(void (*change)(CellStyle *s, int row, int col, int value), int value) {
    CellArea a = chosen_whole();
    /* Whole columns are done as far as there is something, and a little further. */
    if (a.rows > 20000) a.rows = most(sheet()->rows - a.row, 100);
    if (a.cols > 2000) a.cols = most(sheet()->cols - a.col, 30);
    book_step(book, 0);
    for (int r = a.row; r < a.row + a.rows; r++)
        for (int c = a.col; c < a.col + a.cols; c++) {
            CellStyle s = *cell_style(book, cell_at(sheet(), r, c)), was = s;
            change(&s, r - a.row + (r == a.row ? 0 : r == a.row + a.rows - 1 ? 1 << 20 : 0), c, value);
            if (memcmp(&s, &was, sizeof(s))) cell_set_style(book, now, r, c, book_style(book, &s));
        }
}
static void set_bold(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->bold = (unsigned char)v; }
static void set_italic(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->italic = (unsigned char)v; }
static void set_underline(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->underline = (unsigned char)v; }
static void set_align(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->align = (unsigned char)v; }
static void set_wrap(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->wrap = (unsigned char)v; }
static void set_format(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->format = (short)v; }
static void set_fill(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->fill = (unsigned)v; }
static void set_ink(CellStyle *s, int r, int c, int v) { (void)r, (void)c, s->ink = (unsigned)v; }
static CellArea edges_of;
static void set_edges(CellStyle *s, int r, int c, int v) {
    int row = edges_of.row + (r & 0xFFFFF);
    if (v == 0) s->edges = 0;
    if (v == 1) s->edges = 15;
    if (v == 2) s->edges |= (unsigned char)((row == edges_of.row ? EDGE_TOP : 0) | (row == edges_of.row + edges_of.rows - 1 ? EDGE_BOTTOM : 0) | (c == edges_of.col ? EDGE_LEFT : 0) | (c == edges_of.col + edges_of.cols - 1 ? EDGE_RIGHT : 0));
    if (v == 3 && row == edges_of.row + edges_of.rows - 1) s->edges |= EDGE_BOTTOM;
    if (v == 4 && row == edges_of.row) s->edges |= EDGE_TOP;
}

static void clear_cells(void) {
    CellArea a = chosen_used();
    book_step(book, 0);
    for (int r = a.row; r < a.row + a.rows; r++) for (int c = a.col; c < a.col + a.cols; c++) { const Cell *x = cell_at(sheet(), r, c); if (x && (x->typed || x->v.kind != IS_EMPTY)) cell_type(book, now, r, c, ""); }
    book_work_out(book);
}

static void copy(int cut) {
    CellArea a = chosen_used();
    if ((i64)a.rows * a.cols > 2000000) { say("That is too much to copy."); return; }
    size_t room = 65536, len = 0;
    char *all = malloc(room), t[2000];
    for (int r = 0; all && r < a.rows; r++)
        for (int c = 0; c < a.cols; c++) {
            const Cell *x = cell_at(sheet(), a.row + r, a.col + c);
            if (x && x->v.kind == IS_NUMBER && !cell_style(book, x)->format) number_general(x->v.n, 15, t);
            else cell_shown(book, x, t, sizeof(t), NULL);
            for (char *p = t; *p; p++) if (*p == '\t' || *p == '\n') *p = ' ';
            size_t n = strlen(t);
            if (len + n + 2 > room) { char *p = realloc(all, room = (len + n) * 2 + 2); if (!p) { free(all); return; } all = p; }
            memcpy(all + len, t, n), len += n;
            all[len++] = c + 1 < a.cols ? '\t' : '\n';
        }
    if (!all) return;
    if (gui_clipboard_set(all, len > GUI_CLIPBOARD_MAX - 1 ? GUI_CLIPBOARD_MAX - 1 : (int)len) == 0) copied.sheet = now, copied.cut = cut, copied.a = a, copied.serial = gui_clipboard_serial(), copied.book = book;
    free(all);
}

static void paste(int values) {
    CellArea a = chosen();
    book_step(book, 0);
    if (copied.book == book && copied.serial == gui_clipboard_serial() && copied.sheet < book->count) {
        CellArea f = copied.a;
        /* Into a place several times as large: again and again. */
        int down = a.rows % f.rows == 0 && a.rows < 100000 ? a.rows / f.rows : 1, across = a.cols % f.cols == 0 && a.cols < 1000 ? a.cols / f.cols : 1;
        if ((i64)f.rows * f.cols * down * across > 5000000) { say("That is too much."); return; }
        if (copied.cut) down = across = 1;
        /* (they may lie over each other: first all are read) */
        Book *from = book_new();
        if (!from) return;
        for (int r = 0; r < f.rows; r++) for (int c = 0; c < f.cols; c++) {
            const Cell *x = cell_at(&book->sheets[copied.sheet], f.row + r, f.col + c);
            if (!x) continue;
            /* styles by number: they are the same book's */
            if (x->typed && !values) { cell_set_formula(from, 0, r, c, x->typed); }
            else cell_set_value(from, 0, r, c, &x->v);
            Cell *y = cell_at(&from->sheets[0], r, c);
            if (!y && x->style) { cell_set_number(from, 0, r, c, 0); y = cell_at(&from->sheets[0], r, c); y->v.kind = IS_EMPTY; }
            if (y) y->style = x->style;
        }
        if (copied.cut) for (int r = 0; r < f.rows; r++) for (int c = 0; c < f.cols; c++) if (cell_at(&book->sheets[copied.sheet], f.row + r, f.col + c)) cell_type(book, copied.sheet, f.row + r, f.col + c, ""), cell_set_style(book, copied.sheet, f.row + r, f.col + c, 0);
        for (int i = 0; i < down; i++) for (int k = 0; k < across; k++)
            for (int r = 0; r < f.rows; r++) for (int c = 0; c < f.cols; c++) {
                const Cell *x = cell_at(&from->sheets[0], r, c);
                int tr = a.row + i * f.rows + r, tc = a.col + k * f.cols + c;
                if (tr >= SHEET_ROWS || tc >= SHEET_COLS) continue;
                if (!x) { if (cell_at(sheet(), tr, tc)) cell_type(book, now, tr, tc, ""), cell_set_style(book, now, tr, tc, 0); continue; }
                if (x->typed) {
                    char *moved = copied.cut ? NULL : formula_moved(x->typed, tr - (f.row + r), tc - (f.col + c));
                    cell_set_formula(book, now, tr, tc, moved ? moved : x->typed);
                    free(moved);
                } else cell_set_value(book, now, tr, tc, &x->v);
                if (!values) cell_set_style(book, now, tr, tc, x->style);
            }
        P.row = a.row, P.col = a.col, P.to_row = a.row + f.rows * down - 1, P.to_col = a.col + f.cols * across - 1;
        book_free(from);
        if (copied.cut) copied.book = NULL;
    } else {
        char *all = malloc(GUI_CLIPBOARD_MAX);
        int len = all ? gui_clipboard_get(all, GUI_CLIPBOARD_MAX) : 0, row = 0, col = 0, wide = 0;
        for (char *p = all; len > 0 && *p;) {
            char *q = p;
            while (*q && *q != '\t' && *q != '\n' && *q != '\r') q++;
            char end = *q;
            *q = 0;
            cell_type(book, now, a.row + row, a.col + col, p[0] == '=' ? p : p);
            wide = most(wide, col);
            p = q + (end != 0);
            if (end == '\t') col++;
            else if (end) { if (end == '\r' && *p == '\n') p++; if (*p) row++, col = 0; }
        }
        P.row = a.row, P.col = a.col, P.to_row = a.row + row, P.to_col = a.col + wide;
        free(all);
    }
    book_work_out(book);
}

/* The best width for a column. */
static void fit_column(int col) {
    const Sheet *s = sheet();
    int w = 30;
    char t[600];
    for (int r = 0; r < s->rows; r++) {
        const Cell *c = cell_at(s, r, col);
        if (!c || c->v.kind == IS_EMPTY || (s->merged_count && sheet_merged(s, r, col) >= 0)) continue;
        cell_shown(book, c, t, sizeof(t), NULL);
        w = most(w, ui_text_width(t, UI_SIZE, cell_style(book, c)->bold) + 10);
    }
    sheet_set_width(sheet(), col, least(w, 500)), book->changes++;
}

static int there(int r, int c) { const Cell *x = cell_at(sheet(), r, c); return x && x->v.kind != IS_EMPTY; }
#define THERE(r, c) there(r, c)
/* The table around a cell: as far as something is beside it. */
static CellArea table_around(int row, int col) {
    const Sheet *s = sheet();
    int r0 = row, r1 = row, c0 = col, c1 = col;
    for (int again = 1; again;) {
        again = 0;
        int any = 0;
        for (int c = most(c0 - 1, 0); r0 > 0 && c <= c1 + 1; c++) any |= THERE(r0 - 1, c);
        if (any) r0--, again = 1;
        any = 0;
        for (int c = most(c0 - 1, 0); r1 + 1 < s->rows && c <= c1 + 1; c++) any |= THERE(r1 + 1, c);
        if (any) r1++, again = 1;
        any = 0;
        for (int r = most(r0 - 1, 0); c0 > 0 && r <= r1 + 1; r++) any |= THERE(r, c0 - 1);
        if (any) c0--, again = 1;
        any = 0;
        for (int r = most(r0 - 1, 0); c1 + 1 < s->cols && r <= r1 + 1; r++) any |= THERE(r, c1 + 1);
        if (any) c1++, again = 1;
    }
    return (CellArea){r0, c0, r1 - r0 + 1, c1 - c0 + 1};
}

static void sort(int down) {
    CellArea a = chosen_used();
    if (a.rows < 2) {
        a = table_around(P.row, P.col);
        /* A first row of names stays where it is. */
        int names = 1, numbers = 0;
        for (int c = 0; c < a.cols; c++) { const Cell *x = cell_at(sheet(), a.row, a.col + c), *y = cell_at(sheet(), a.row + 1, a.col + c); names &= x && x->v.kind == IS_TEXT && !x->typed; numbers |= y && y->v.kind != IS_TEXT && y->v.kind != IS_EMPTY; }
        if ((names && numbers) || a.row < sheet()->freeze_rows) a.row++, a.rows--;
    }
    if (a.rows < 2) { say("There is nothing to sort here."); return; }
    for (int m = 0; m < sheet()->merged_count; m++) if (sheet()->merged[m].row + sheet()->merged[m].rows > a.row && sheet()->merged[m].row < a.row + a.rows) { say("Joined cells cannot be sorted."); return; }
    book_step(book, 0);
    sheet_sort(book, now, a, P.col, down);
    book_work_out(book);
    char n[44], t[100];
    area_name(a, n), snprintf(t, sizeof(t), "%s is sorted.", n), say(t);
}

static void add_up(void) {
    const Sheet *s = sheet();
    CellArea a = chosen();
    char t[60], n[44];
    if (a.rows > 1 || a.cols > 1) { /* below what is chosen, or beside a single row */
        book_step(book, 0);
        CellArea u = chosen_used();
        if (a.rows == 1) {
            area_name(u, n), snprintf(t, sizeof(t), "=SUM(%s)", n), cell_type(book, now, u.row, u.col + u.cols, t);
        } else for (int c = 0; c < u.cols; c++) {
            const Cell *last = cell_at(s, u.row + u.rows - 1, u.col + c);
            int in = !last || last->v.kind == IS_EMPTY; /* (an empty row at the end is the place for it) */
            area_name((CellArea){u.row, u.col + c, u.rows - in, 1}, n), snprintf(t, sizeof(t), "=SUM(%s)", n);
            cell_type(book, now, u.row + u.rows - in, u.col + c, t);
        }
        book_work_out(book);
        return;
    }
    int from = P.row;
#define NUMBER(r, c) (cell_at(s, r, c) && cell_at(s, r, c)->v.kind == IS_NUMBER)
    while (from > 0 && NUMBER(from - 1, P.col)) from--;
    if (from < P.row) a = (CellArea){from, P.col, P.row - from, 1};
    else {
        for (from = P.col; from > 0 && NUMBER(P.row, from - 1);) from--;
        a = from < P.col ? (CellArea){P.row, from, 1, P.col - from} : (CellArea){0};
    }
    if (a.rows) area_name(a, n);
    else n[0] = 0;
    snprintf(t, sizeof(t), "=SUM(%s)", n);
    edit_begin(t, 1);
    caret = chosen_from = (int)strlen(text) - 1;
    if (a.rows) point_from = 5, point_to = caret;
}

static void new_chart(void) {
    CellArea a = chosen();
    if (a.rows == 1 && a.cols == 1) a = table_around(P.row, P.col);
    CellChart c = {.kind = CHART_COLUMNS, .from = a, .w = 460, .h = 280};
    ChartData d;
    if (a.row + a.rows > sheet()->rows) c.from.rows = a.rows = sheet()->rows - a.row;
    if (a.col + a.cols > sheet()->cols) c.from.cols = a.cols = sheet()->cols - a.col;
    if (a.rows < 1 || a.cols < 1 || chart_data(book, sheet(), &c, &d) != 0) { say("Choose cells with numbers first."); return; }
    if (d.count > 24) c.kind = CHART_LINES;
    if (d.series == 1) { cell_shown(book, chart_name(sheet(), &c, &d, 0), c.title, sizeof(c.title), NULL); utf8_trim(c.title); }
    chart_data_free(&d);
    c.row = a.row, c.col = a.col + a.cols + (a.cols > 0);
    if (col_x(c.col) < 0 || col_x(c.col) + 200 > view.width) c.col = most(P.left, a.col), c.row = a.row + a.rows + 1;
    book_step(book, 1);
    CellChart *p = realloc(sheet()->charts, sizeof(c) * (size_t)(sheet()->chart_count + 1));
    if (!p) return;
    sheet()->charts = p, p[sheet()->chart_count] = c, chart = sheet()->chart_count++, book->changes++;
}

static void find_next(void) {
    const Sheet *s = sheet();
    char t[2000], want[260];
    int n = 0;
    for (const char *p = find_line.text; *p && n < 250;) { unsigned u; p += utf8_get(p, (i64)strlen(p), &u), n += utf8_put(want + n, utf8_lower(u)); }
    want[n] = 0;
    if (!n || !s->rows || !s->cols) return;
    for (i64 i = 1; i <= (i64)s->rows * s->cols; i++) {
        i64 at = ((i64)P.row * s->cols + least(P.col, s->cols - 1) + i) % ((i64)s->rows * s->cols);
        const Cell *c = cell_at(s, (int)(at / s->cols), (int)(at % s->cols));
        if (!c || c->v.kind == IS_EMPTY) continue;
        cell_shown(book, c, t, sizeof(t), NULL);
        char low[4000];
        int k = 0;
        for (const char *p = t; *p;) { unsigned u; p += utf8_get(p, (i64)strlen(p), &u), k += utf8_put(low + k, utf8_lower(u)); }
        low[k] = 0;
        if (strstr(low, want)) { go(c->row, c->col, 0); return; }
    }
    say("It is nowhere in this sheet.");
}

/* ---------------------------------------------------------------- files */

static void resized(void) { draw(); }

/* A small window with a question and up to three answers, or a line to fill in. */
static int question(const char *title, const char *what, const char *const *answers, int count, oneline *line) {
    gui_window *w = gui_window_new(420, line ? 134 : 124, title);
    if (!w) return -1;
    gui_want_hover(w);
    int x = -1, y = -1, picked = -2, down = 0;
    while (picked == -2) {
        canvas *c = &w->pixels;
        ui_box(c, 0, 0, w->width, w->height, 0, UI_PANEL, UI_PANEL);
        ui_paragraph(c, 18, 16, w->width - 36, what, UI_SIZE, UI_INK);
        if (line) ui_field(c, 18, 44, w->width - 36, 28, line->text, line->caret, "");
        int bx = w->width - 14;
        int left[4];
        for (int i = count - 1; i >= 0; i--) {
            int bw = ui_text_width(answers[i], UI_SIZE, 0) + 34;
            left[i] = bx -= bw;
            ui_button(c, bx, w->height - 42, bw - 8, 28, answers[i], (i == 0 ? UI_ON : 0) | (y >= w->height - 42 && y < w->height - 14 && x >= bx && x < bx + bw - 8 ? UI_LIT : 0));
        }
        gui_update(w, 0, 0, w->width, w->height);
        gui_message m;
        if (gui_next(&m, -1) < 0) break;
        if (m.window != w->id) { if (m.type == MSG_RESIZED && m.window == win->id) gui_resized(win, &m), draw(); if (m.type == MSG_CLOSE) gui_raise(w); continue; }
        if (m.type == MSG_CLOSE) picked = -1;
        if (m.type == MSG_KEY && m.a == KEY_ESCAPE) picked = -1;
        else if (m.type == MSG_KEY && (m.a == '\n' || m.a == '\r')) picked = 0;
        else if (m.type == MSG_KEY && line) oneline_key(line, m.a, m.d);
        if (m.type == MSG_MOUSE) {
            x = m.a, y = m.b;
            if ((m.c & MOUSE_LEFT) && !down && y >= w->height - 42 && y < w->height - 14) for (int i = 0; i < count; i++) if (x >= left[i] && x < left[i] + ui_text_width(answers[i], UI_SIZE, 0) + 26) picked = i;
            down = m.c & MOUSE_LEFT;
        }
    }
    gui_window_close(w);
    return picked < 0 ? -1 : picked;
}

static int save(int other_name) {
    char to[PATH_ROOM];
    if (!edit_done()) return 0;
    snprintf(to, sizeof(to), "%s", path);
    if (other_name || !path[0]) {
        if (!path[0]) snprintf(to, sizeof(to), "%s/Table.xlsx", home_path("Documents"));
        if (!gui_choose_file(win, resized, 1, " .xlsx .csv .tsv", to, sizeof(to))) return 0;
    }
    size_t n = strlen(to);
    int csv = n > 4 && (!strncasecmp(to + n - 4, ".csv", 5) || !strncasecmp(to + n - 4, ".tsv", 5));
    if (csv && strcmp(to, path)) {
        static const char *const A[] = {"Save as .csv", "Give up"};
        if (question("Spreadsheet", "A .csv file holds only what the cells of this one sheet show: no formulas, colours, charts or other sheets.", A, 2, NULL) != 0) return 0;
    }
    if (!csv && book->lost[0] && !strcmp(to, path)) {
        char t[400];
        static const char *const A[] = {"Save as another file", "Save all the same", "Give up"};
        snprintf(t, sizeof(t), "The file has something RDX does not know and cannot keep: %s. Save under another name?", book->lost);
        int k = question("Spreadsheet", t, A, 3, NULL);
        if (k == 0) { book->lost[0] = 0; return save(1); }
        if (k != 1) return 0;
    }
    if (book_save(book, to, now) != 0) { char t[220]; snprintf(t, sizeof(t), "It could not be saved: %s", book->trouble), say(t); return 0; }
    snprintf(path, sizeof(path), "%s", to);
    book->lost[0] = 0, untitled = 0, saved_changes = book->changes;
    gui_recent_add(path), gui_session(path);
    char t[300];
    snprintf(t, sizeof(t), "Saved: %s", path), say(t);
    return 1;
}

/* May what is open go? */
static int may_leave(void) {
    if (editing) edit_done();
    if (book->changes == saved_changes) return 1;
    static const char *const A[] = {"Save", "Do not save", "Give up"};
    char t[360];
    const char *name = strrchr(path, '/');
    snprintf(t, sizeof(t), "Save the changes to %s?", path[0] ? name ? name + 1 : path : "this new table");
    int k = question("Spreadsheet", t, A, 3, NULL);
    return k == 0 ? save(0) : k == 1;
}

static void take(Book *b, const char *from) {
    if (book) book_free(book);
    book = b, now = 0, editing = 0, chart = -1, finding = 0, copied.book = NULL;
    memset(places, 0, sizeof(places));
    while (now + 1 < b->count && b->sheets[now].hidden) now++;
    for (int i = 0; i < b->count && i < 256; i++) places[i].top = b->sheets[i].freeze_rows, places[i].left = b->sheets[i].freeze_cols;
    snprintf(path, sizeof(path), "%s", from ? from : "");
    saved_changes = b->changes;
}
static int open_file(const char *from) {
    const char *why = NULL;
    Book *b = book_open(from, &why);
    if (!b) { char t[300]; snprintf(t, sizeof(t), "%s: %s", path_name(from), why), say(t); return 0; }
    take(b, from);
    said[0] = 0;
    if (b->trouble[0]) say(b->trouble);
    else if (b->lost[0]) { char t[300]; snprintf(t, sizeof(t), "Not shown here: %s", b->lost), say(t); }
    gui_recent_add(from), gui_session(from);
    return 1;
}

/* ---------------------------------------------------------------- printing */

static void print_pages(PdfOut *o, const PrintJob *j, const Sheet *s) {
    int rows = 0, cols = 0, page = 0;
    for (int c = 0; c < s->cols; c++) for (int r = 0; r < s->rows; r++) { const Cell *x = cell_at(s, r, c); if (x && (x->v.kind != IS_EMPTY || cell_style(book, x)->fill || cell_style(book, x)->edges)) rows = most(rows, r + 1), cols = most(cols, c + 1); }
    for (int i = 0; i < s->chart_count; i++) {
        int w = 0, h = 0, c = s->charts[i].col, r = s->charts[i].row;
        while (w < s->charts[i].w) w += col_w(c++);
        while (h < s->charts[i].h) h += row_h(r++);
        cols = most(cols, c), rows = most(rows, r);
    }
    /* So small that all columns fit, but not below six tenths: then pages stand beside each other. */
    double all = 0, k = 0.72;
    for (int c = 0; c < cols; c++) all += col_w(c);
    if (all * k > j->wide) k = fmax(j->wide / all, 0.45);
    for (int c0 = 0; c0 < cols;) {
        int c1 = c0;
        for (double w = 0; c1 < cols && (c1 == c0 || w + col_w(c1) * k <= j->wide + 0.01); c1++) w += col_w(c1) * k;
        for (int r0 = 0; r0 < rows;) {
            int r1 = r0;
            for (double h = 0; r1 < rows && (r1 == r0 || h + row_h(r1) * k <= j->high + 0.01); r1++) h += row_h(r1) * k;
            pdfout_page(o, j->w, j->h);
            print_foot(j, o, ++page);
            double y = j->y;
            for (int r = r0; r < r1; y += row_h(r++) * k) {
                double x = j->x;
                for (int c = c0; c < c1; x += col_w(c++) * k) {
                    const Cell *cell = cell_at(s, r, c);
                    double w = col_w(c) * k, h = row_h(r) * k;
                    int m = s->merged_count ? sheet_merged(s, r, c) : -1;
                    if (m >= 0) {
                        if (s->merged[m].row != r || s->merged[m].col != c) continue;
                        w = h = 0;
                        for (int i = 0; i < s->merged[m].cols; i++) w += col_w(c + i) * k;
                        for (int i = 0; i < s->merged[m].rows; i++) h += row_h(r + i) * k;
                    }
                    if (!cell) continue;
                    const CellStyle *st = cell_style(book, cell);
                    char t[2000];
                    unsigned color;
                    if (st->fill) pdfout_box(o, x, y, w, h, st->fill & 0xFFFFFF);
                    if (st->edges & EDGE_TOP) pdfout_line(o, x, y, x + w, y, 0.6, 0);
                    if (st->edges & EDGE_BOTTOM) pdfout_line(o, x, y + h, x + w, y + h, 0.6, 0);
                    if (st->edges & EDGE_LEFT) pdfout_line(o, x, y, x, y + h, 0.6, 0);
                    if (st->edges & EDGE_RIGHT) pdfout_line(o, x + w, y, x + w, y + h, 0.6, 0);
                    cell_shown(book, cell, t, sizeof(t), &color);
                    if (!t[0]) continue;
                    int style = PDFOUT_SANS | (st->bold ? PDFOUT_BOLD : 0) | (st->italic ? PDFOUT_ITALIC : 0), align = st->align ? st->align : cell->v.kind == IS_NUMBER ? ALIGN_RIGHT : cell->v.kind == IS_TEXT ? ALIGN_LEFT : ALIGN_MIDDLE;
                    double size = 13 * k, spill = w;
                    unsigned ink = color ? color & 0xFFFFFF : st->ink ? st->ink & 0xFFFFFF : 0;
                    if (cell->v.kind == IS_TEXT && align == ALIGN_LEFT && !st->wrap && m < 0) for (int n = c + 1; n < c1; n++) { const Cell *next = cell_at(s, r, n); if (next && next->v.kind != IS_EMPTY) break; spill += col_w(n) * k; }
                    pdfout_clip(o, x, y, spill, h);
                    double ty = st->wrap ? y + 13 * k : y + h - 5 * k;
                    for (char *p = t; *p;) {
                        int n = st->wrap ? pdfout_text_break(p, (int)strlen(p), w - 6 * k, style, size) : (int)strlen(p);
                        double tw = pdfout_text_width(p, n, style, size);
                        double tx = align == ALIGN_RIGHT ? x + w - 4 * k - tw : align == ALIGN_MIDDLE ? x + (w - tw) / 2 : x + 3 * k;
                        pdfout_text(o, tx, ty, p, n, style, size, ink);
                        if (st->underline) pdfout_line(o, tx, ty + 1.5 * k, tx + tw, ty + 1.5 * k, 0.6 * k, ink);
                        p += n, ty += 17 * k;
                        while (*p == ' ') p++;
                    }
                    pdfout_unclip(o);
                }
            }
            for (int i = 0; i < s->chart_count; i++) { /* on the page its corner is on */
                const CellChart *c = &s->charts[i];
                if (c->row < r0 || c->row >= r1 || c->col < c0 || c->col >= c1) continue;
                double x = j->x;
                y = j->y;
                for (int n = c0; n < c->col; n++) x += col_w(n) * k;
                for (int n = r0; n < c->row; n++) y += row_h(n) * k;
                canvas big = {.width = c->w, .height = c->h, .stride = c->w, .pixels = malloc((size_t)c->w * (size_t)c->h * 4)};
                if (!big.pixels) continue;
                on_paper = 1, draw_chart(&big, s, c, 0, 0, c->w, c->h), on_paper = 0;
                pdfout_picture(o, big.pixels, c->w, c->w, c->h, 0, x, y, c->w * k, c->h * k);
                free(big.pixels);
            }
            r0 = r1;
        }
        c0 = c1;
    }
    if (!page) pdfout_page(o, j->w, j->h);
}
static void print(void) {
    PrintJob j;
    const char *name = path[0] ? path_name(path) : "Table";
    if (!edit_done() || !print_ask(win, resized, name, 0, &j)) return;
    PdfOut *o = pdfout_new(j.title, "RDX Spreadsheet");
    if (o) print_pages(o, &j, sheet()), print_finish(&j, o);
}

/* ---------------------------------------------------------------- menus */

typedef struct { const char *name; unsigned color; } Color;
static const Color FILLS[] = {{"Yellow", 0xFFF2A8}, {"Orange", 0xFBD5B0}, {"Red", 0xF6C1BD}, {"Green", 0xCDE8C4}, {"Blue", 0xC7DDF4}, {"Purple", 0xDDD0EE}, {"Grey", 0xE1E5EA}, {"Dark blue", 0x24476F}};
static const Color INKS[] = {{"Red", 0xC02A20}, {"Orange", 0xC76A12}, {"Green", 0x2C7A36}, {"Blue", 0x1D5FA8}, {"Purple", 0x6A3FA0}, {"Grey", 0x66768C}, {"White", 0xFFFFFF}, {"Black", 0x000000}};
static void color_menu(int x, int ink) {
    static unsigned own = 0x1D5FA8;
    gui_menu_item items[12] = {{.label = ink ? "As usual" : "None"}, {0}};
    const Color *c = ink ? INKS : FILLS;
    for (int i = 0; i < 8; i++) items[i + 2] = (gui_menu_item){.label = c[i].name};
    items[11] = (gui_menu_item){.label = "Another colour..."};
    int k = gui_menu(win, x, BAR - 4, items, 12);
    if (k == 11) {
        if (gui_choose_color(win, resized, ink ? "The colour of the text" : "The colour behind the cells", &own, 0)) each_style(ink ? set_ink : set_fill, (int)(COLOR_SET | (own & 0xFFFFFF)));
    } else if (k >= 0) each_style(ink ? set_ink : set_fill, k == 0 ? 0 : (int)(COLOR_SET | c[k - 2].color));
}
static void format_menu(int x) {
    static const char *const F[][2] = {{"As it is", "General"}, {"1235", "0"}, {"1234.50", "0.00"}, {"1,235", "#,##0"}, {"1,234.50", "#,##0.00"}, {"12%", "0%"}, {"12.35%", "0.00%"}, {"$1,234.50", "$#,##0.00"}, {"1,234.50 \xE2\x82\xAC", "#,##0.00 \xE2\x82\xAC"}, {"\xC2\xA3" "1,234.50", "\xC2\xA3#,##0.00"},
        {"1.23E+03", "0.00E+00"}, {"1 1/4", "# ?\?/?\?"}, {"2026-12-31", "yyyy-mm-dd"}, {"31.12.2026", "dd.mm.yyyy"}, {"12/31/2026", "m/d/yyyy"}, {"31 Dec 2026", "d mmm yyyy"}, {"Thursday, December 31", "dddd, mmmm d"}, {"14:30", "h:mm"}, {"2:30 PM", "h:mm AM/PM"}, {"26:30 hours", "[h]:mm"}, {"Text", "@"}};
    enum { N = sizeof(F) / sizeof(F[0]) };
    gui_menu_item items[N + 1];
    for (int i = 0; i < (int)N; i++) items[i] = (gui_menu_item){.label = F[i][0]};
    items[N] = (gui_menu_item){.label = "Another one..."};
    int k = gui_menu(win, x, BAR - 4, items, N + 1);
    if (k == N) {
        oneline line;
        static const char *const A[] = {"Use it", "Give up"};
        oneline_set(&line, book->formats[cell_style(book, cell_at(sheet(), P.row, P.col))->format]);
        if (question("Format", "The format, such as 0.0 \"kg\" or #,##0;[Red]-#,##0", A, 2, &line) == 0 && line.text[0]) each_style(set_format, book_format(book, line.text));
    } else if (k >= 0) each_style(set_format, book_format(book, F[k][1]));
}
static void edge_menu(int x) {
    static const gui_menu_item I[] = {{.label = "All of them"}, {.label = "Around it"}, {.label = "Below it"}, {.label = "Above it"}, {0}, {.label = "None"}};
    int k = gui_menu(win, x, BAR - 4, I, 6);
    edges_of = chosen_whole();
    if (k >= 0) each_style(set_edges, k == 5 ? 0 : k + 1);
}

static void shift(int columns, int at, int count) {
    book_step(book, 1);
    sheet_shift(book, now, columns, at, count);
    book_work_out(book);
}
static void rename_sheet(int i) {
    oneline line;
    static const char *const A[] = {"Rename", "Give up"};
    oneline_set(&line, book->sheets[i].name);
    if (question("Rename the sheet", "Its new name:", A, 2, &line) != 0 || !strcmp(line.text, book->sheets[i].name)) return;
    book_step(book, 1);
    if (sheet_rename(book, i, line.text) != 0) say(book->trouble);
}
static void remove_sheet(int i) {
    int shown = 0;
    for (int k = 0; k < book->count; k++) shown += !book->sheets[k].hidden;
    if (shown < 2) { say("One sheet has to stay."); return; }
    book_step(book, 1);
    sheet_remove(book, i);
    memmove(places + i, places + i + 1, sizeof(Place) * (size_t)(255 - i));
    if (now >= book->count || now > i) now--;
    while (book->sheets[now].hidden) now = (now + 1) % book->count;
    book_work_out(book);
    say("The sheet is gone; Ctrl+Z brings it back.");
}
static void tab_menu(int x, int y, int i) {
    int hidden = 0;
    for (int k = 0; k < book->count; k++) hidden += book->sheets[k].hidden;
    gui_menu_item items[] = {{.label = "Rename..."}, {.label = "New sheet"}, {.label = "Move to the left", .off = i == 0}, {.label = "Move to the right", .off = i == book->count - 1}, {0}, {.label = "Show hidden sheets", .off = !hidden}, {.label = "Remove"}};
    int k = gui_menu(win, x, y, items, 7);
    if (k == 0) rename_sheet(i);
    if (k == 1) { book_step(book, 1); int n = sheet_add(book, NULL, i + 1); if (n >= 0 && n < 256) memmove(places + n + 1, places + n, sizeof(Place) * (size_t)(255 - n)), memset(&places[n], 0, sizeof(Place)), now = n; }
    if (k == 2 || k == 3) {
        int j = i + (k == 2 ? -1 : 1);
        book_step(book, 1);
        sheet_swap(book, i, j);
        Place p = places[i];
        places[i] = places[j], places[j] = p;
        if (now == i) now = j;
        else if (now == j) now = i;
    }
    if (k == 5) { for (int n = 0; n < book->count; n++) book->sheets[n].hidden = 0; book->changes++; }
    if (k == 6) remove_sheet(i);
}

static void chart_menu(int x, int y) {
    static const gui_menu_item I[] = {{.label = "Columns"}, {.label = "Bars"}, {.label = "Lines"}, {.label = "Pie"}, {.label = "Points"}, {0}, {.label = "Title..."}, {.label = "Show the chosen cells instead"}, {.label = "Remove", .keys = "Delete"}};
    int i = chart, k = gui_menu(win, x, y, I, 9);
    if (k < 0 || i < 0) return;
    CellChart *c = &sheet()->charts[i];
    if (k == 6) {
        oneline line;
        static const char *const A[] = {"Use it", "Give up"};
        oneline_set(&line, c->title);
        if (question("Chart", "The title (empty: none):", A, 2, &line) != 0) return;
        book_step(book, 1);
        c = &sheet()->charts[i];
        snprintf(c->title, sizeof(c->title), "%s", line.text), utf8_trim(c->title);
    } else {
        book_step(book, 1);
        c = &sheet()->charts[i];
        if (k < 5) c->kind = k;
        else if (k == 7) c->from = chosen_used();
        else if (k == 8) sheet()->charts[i] = sheet()->charts[--sheet()->chart_count], chart = -1;
    }
    book->changes++;
}

static void cell_menu(int x, int y) {
    CellArea a = chosen();
    const Sheet *s = sheet();
    int frozen = s->freeze_rows || s->freeze_cols, joined = sheet_merged(s, P.row, P.col) >= 0, wrap = cell_style(book, cell_at(s, P.row, P.col))->wrap;
    char r[40], c[40], dr[40], dc[40];
    snprintf(r, sizeof(r), a.rows > 1 ? "Insert %d rows above" : "Insert a row above", a.rows), snprintf(c, sizeof(c), a.cols > 1 ? "Insert %d columns before" : "Insert a column before", a.cols);
    snprintf(dr, sizeof(dr), a.rows > 1 ? "Delete %d rows" : "Delete the row", a.rows), snprintf(dc, sizeof(dc), a.cols > 1 ? "Delete %d columns" : "Delete the column", a.cols);
    gui_menu_item items[] = {{.label = "Cut", .keys = "Ctrl+X"}, {.label = "Copy", .keys = "Ctrl+C"}, {.label = "Paste", .keys = "Ctrl+V"}, {.label = "Paste only the values"}, {.label = "Empty", .keys = "Delete"}, {0},
        {.label = r, .off = a.rows > 100000}, {.label = c, .off = a.cols > 1000}, {.label = dr}, {.label = dc}, {0},
        {.label = "Sort, the smallest first"}, {.label = "Sort, the largest first"}, {.label = "Chart"}, {0},
        {.label = joined ? "Take the cells apart" : "Join the cells", .off = !joined && a.rows * (i64)a.cols < 2}, {.label = wrap ? "Text in one line" : "Text in several lines"}, {.label = frozen ? "Let everything scroll" : "Keep the rows above and columns before in sight", .off = !frozen && !P.row && !P.col}, {.label = "Best column width"}};
    switch (gui_menu(win, x, y, items, (int)(sizeof(items) / sizeof(items[0])))) {
    case 0: copy(1); break;
    case 1: copy(0); break;
    case 2: paste(0); break;
    case 3: paste(1); break;
    case 4: clear_cells(); break;
    case 6: shift(0, a.row, a.rows); break;
    case 7: shift(1, a.col, a.cols); break;
    case 8: shift(0, a.row, -a.rows), P.to_row = P.row = a.row; break;
    case 9: shift(1, a.col, -a.cols), P.to_col = P.col = a.col; break;
    case 11: sort(0); break;
    case 12: sort(1); break;
    case 13: new_chart(); break;
    case 15: book_step(book, 1), sheet_merge(book, now, a, !joined), go(a.row, a.col, 0); break;
    case 16: each_style(set_wrap, !wrap); break;
    case 17:
        sheet()->freeze_rows = frozen || P.row - P.top > 60 ? 0 : P.row, sheet()->freeze_cols = frozen || P.col - P.left > 30 ? 0 : P.col;
        P.top = most(P.top, sheet()->freeze_rows), P.left = most(P.left, sheet()->freeze_cols), book->changes++;
        break;
    case 18: for (int k = a.col; k < a.col + a.cols && k < sheet()->cols; k++) fit_column(k); break;
    default: break;
    }
}

static void function_menu(int x, int y) {
    static const char *const OFTEN[] = {"SUM", "AVERAGE", "COUNT", "MIN", "MAX", "IF", "SUMIF", "COUNTIF", "VLOOKUP", "XLOOKUP", "ROUND", "TEXT", "TODAY", "DATEDIF", "PMT"};
    enum { N = sizeof(OFTEN) / sizeof(OFTEN[0]) };
    static char labels[N][120];
    gui_menu_item items[N];
    const char *name, *says;
    for (int i = 0; i < (int)N; i++)
        for (int f = 0; formula_function(f, &name, &says); f++) if (!strcmp(name, OFTEN[i])) snprintf(labels[i], sizeof(labels[i]), "%s: %s", name, strchr(says, '|') + 1), items[i] = (gui_menu_item){.label = labels[i]};
    int k = gui_menu(win, x, y, items, N);
    if (k < 0) return;
    if (!editing) edit_begin("=", 1);
    if (text[0] != '=') caret = chosen_from = 0, edit_put("=", 1);
    edit_put(OFTEN[k], (int)strlen(OFTEN[k])), edit_put("(", 1);
}

static void tool_does(int id, int x);
static void do_tool(int id, int x) {
    if (x) in_menu = 1, draw(), in_menu = 0; /* (without its tip: a menu may open there) */
    tool_does(id, x);
}
static void tool_does(int id, int x) {
    const CellStyle s = *cell_style(book, cell_at(sheet(), P.row, P.col));
    if (id != T_FUNCTION && !edit_done()) return;
    if (id == T_UNDO || id == T_REDO || id == T_NEW || id == T_OPEN) keeping = 0;
    switch (id) {
    case T_NEW: if (may_leave()) { Book *b = book_new(); if (b) take(b, NULL); } break;
    case T_OPEN: {
        char from[PATH_ROOM];
        snprintf(from, sizeof(from), "%s", path);
        if (may_leave() && gui_choose_file(win, resized, 0, " .xlsx .xlsm .csv .tsv .txt", from, sizeof(from))) open_file(from);
        break;
    }
    case T_SAVE: save(0); break;
    case T_UNDO: case T_REDO:
        if (book_undo(book, id == T_UNDO ? -1 : 1)) { if (now >= book->count) now = book->count - 1; if (chart >= sheet()->chart_count) chart = -1; book_work_out(book); }
        break;
    case T_BOLD: each_style(set_bold, !s.bold); break;
    case T_ITALIC: each_style(set_italic, !s.italic); break;
    case T_UNDERLINE: each_style(set_underline, !s.underline); break;
    case T_LEFT: case T_MIDDLE: case T_RIGHT: each_style(set_align, s.align == id - T_LEFT + 1 ? 0 : id - T_LEFT + 1); break;
    case T_FORMAT: format_menu(x); break;
    case T_FILL: color_menu(x, 0); break;
    case T_INK: color_menu(x, 1); break;
    case T_EDGE: edge_menu(x); break;
    case T_SUM: add_up(); break;
    case T_CHART: new_chart(); break;
    case T_SORT_UP: sort(0); break;
    case T_SORT_DOWN: sort(1); break;
    case T_PRINT: print(); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- keys */

/* Ctrl and an arrow: to the end of what is there, or to the next thing. */
static int jump(int row, int col, int dr, int dc) {
    const Sheet *s = sheet();
    int end = dr ? (dr > 0 ? s->rows : 0) : dc > 0 ? s->cols : 0, at = dr ? row : col, step = dr + dc;
#define FULL(i) (dr ? THERE(i, col) : THERE(row, i))
    if (step > 0 && at + 1 >= end) return dr ? SHEET_ROWS - 1 : SHEET_COLS - 1;
    if (step < 0 && at == 0) return 0;
    if (FULL(at) && FULL(at + step)) { while (at + step >= 0 && (step < 0 || at + step < end) && FULL(at + step)) at += step; return at; }
    for (at += step; at > 0 && (step < 0 || at < end - 1) && !FULL(at);) at += step;
    return at < 0 ? 0 : at;
}

static void key(int k, int mods);
static void edit_key(int k, int mods) {
    int len = (int)strlen(text), shift_ = mods & MOD_SHIFT, ctrl = mods & MOD_CTRL;
    char begun[40], hint[900];
    int dr = k == KEY_DOWN ? 1 : k == KEY_UP ? -1 : 0, dc = k == KEY_RIGHT ? 1 : k == KEY_LEFT ? -1 : 0;
    if (k == KEY_ESCAPE) { edit_leave(); return; }
    if ((dr || dc) && (can_point() || (edit_new && text[0] != '=') || (dr && edit_new))) {
        if (can_point()) { /* the arrows choose a cell for the formula */
            static int end_row, end_col;
            int again = point_from >= 0 && caret == point_to;
            if (!again) end_row = edit_sheet == now ? edit_row : P.row, end_col = edit_sheet == now ? edit_col : P.col;
            else if (!shift_) end_row = pointed.row, end_col = pointed.col;
            end_row = most(0, least(SHEET_ROWS - 1, end_row + dr)), end_col = most(0, least(SHEET_COLS - 1, end_col + dc));
            static int from_row, from_col;
            if (!shift_ || !again) from_row = end_row, from_col = end_col;
            point_at((CellArea){least(from_row, end_row), least(from_col, end_col), abs(from_row - end_row) + 1, abs(from_col - end_col) + 1});
            show_cell(end_row, end_col);
            return;
        }
        if (edit_done()) go(P.row + dr, P.col + dc, 0);
        return;
    }
    if (k == '\n' || k == '\r') {
        if (mods & MOD_ALT) { edit_put("\n", 1); return; }
        if (edit_done()) { key(k, mods); }
    } else if (k == '\t') {
        if (function_hint(hint, sizeof(hint), begun) && begun[0]) { /* the name that was begun */
            while (caret > 1 && (((text[caret - 1] | 32) >= 'a' && (text[caret - 1] | 32) <= 'z') || text[caret - 1] == '.')) { memmove(text + caret - 1, text + caret, strlen(text + caret) + 1); caret--; }
            chosen_from = caret;
            edit_put(begun, (int)strlen(begun)), edit_put("(", 1);
        } else if (edit_done()) { key(k, mods); }
    } else if (k == KEY_F1 + 1) edit_new = 0;
    else if (k == KEY_F1 + 3) turn_dollars();
    else if (k == '\b' || k == 127 || k == KEY_DELETE) {
        if (caret == chosen_from) { if (k == KEY_DELETE) caret = (int)utf8_next(text, len, caret); else caret = (int)utf8_prev(text, caret); }
        edit_put("", 0);
    } else if (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_HOME || k == KEY_END || k == KEY_UP || k == KEY_DOWN) {
        if (k == KEY_LEFT) caret = (int)utf8_prev(text, caret);
        if (k == KEY_RIGHT) caret = (int)utf8_next(text, len, caret);
        if (k == KEY_HOME || k == KEY_UP) caret = 0;
        if (k == KEY_END || k == KEY_DOWN) caret = len;
        if (!shift_) chosen_from = caret;
        point_from = -1;
    } else if (k == 1 && ctrl) chosen_from = 0, caret = len;
    else if ((k == 3 || k == 24) && ctrl) {
        int a = least(caret, chosen_from), b = most(caret, chosen_from);
        if (a < b) gui_clipboard_set(text + a, b - a);
        if (k == 24) edit_put("", 0);
    } else if (k == 22) {
        char *t = malloc(sizeof(text));
        int n = t ? gui_clipboard_get(t, sizeof(text)) : 0;
        while (n > 0 && (t[n - 1] == '\n' || t[n - 1] == '\r')) n--;
        for (int i = 0; i < n; i++) if (t[i] == '\t' || t[i] == '\r' || t[i] == '\n') t[i] = ' ';
        if (n > 0) edit_put(t, n);
        free(t);
    } else if (k >= ' ' && k < KEY_SPECIAL && !ctrl && !(mods & MOD_ALT)) {
        char t[5];
        edit_put(t, utf8_put(t, (unsigned)k));
    }
}

static void key(int k, int mods) {
    int shift_ = mods & MOD_SHIFT, ctrl = mods & MOD_CTRL, alt = mods & MOD_ALT;
    CellArea a = chosen();
    if (finding) {
        if (k == KEY_ESCAPE) finding = 0;
        else if (k == '\n' || k == '\r') find_next();
        else oneline_key(&find_line, k, mods);
        return;
    }
    if (ctrl && k == 19) { save(shift_ != 0); return; }
    if (editing) { edit_key(k, mods); return; }
    if (chart >= 0) {
        if (k == KEY_DELETE || k == '\b' || k == 127) { book_step(book, 1); sheet()->charts[chart] = sheet()->charts[--sheet()->chart_count], chart = -1, book->changes++; return; }
        if (k == KEY_ESCAPE) { chart = -1; return; }
    }
    int fr = P.to_row, fc = P.to_col, dr = k == KEY_DOWN ? 1 : k == KEY_UP ? -1 : 0, dc = k == KEY_RIGHT ? 1 : k == KEY_LEFT ? -1 : 0;
    if (dr || dc) {
        if (!shift_) fr = P.row, fc = P.col;
        int m = shift_ ? -1 : sheet_merged(sheet(), fr, fc);
        if (ctrl) { if (dr) fr = jump(fr, fc, dr, 0); else fc = jump(fr, fc, 0, dc); }
        else if (m >= 0) { const CellArea *j = &sheet()->merged[m]; if (dr) fr = dr > 0 ? j->row + j->rows : j->row - 1; else fc = dc > 0 ? j->col + j->cols : j->col - 1; }
        else fr += dr, fc += dc;
        go(fr, fc, shift_);
        return;
    }
    int page = most(1, row_at(view.height - 1) - P.top - 1);
    if (alt && k == '=') add_up();
    else if (k == KEY_HOME) go(ctrl ? 0 : fr, 0, shift_);
    else if (k == KEY_END) go(ctrl ? most(0, sheet()->rows - 1) : fr, most(0, sheet()->cols - 1), shift_);
    else if ((k == KEY_PAGE_UP || k == KEY_PAGE_DOWN) && ctrl) {
        for (int n = 0, step = k == KEY_PAGE_UP ? book->count - 1 : 1; n < book->count; n++) { now = (now + step) % book->count; if (!book->sheets[now].hidden) break; }
        chart = -1;
    } else if (k == KEY_PAGE_UP) P.top = most(sheet()->freeze_rows, P.top - page), go(fr - page, fc, shift_);
    else if (k == KEY_PAGE_DOWN) P.top = least(SHEET_ROWS - 1, P.top + page), go(fr + page, fc, shift_);
    else if (k == '\n' || k == '\r' || k == '\t') {
        int down = k != '\t', way = shift_ ? -1 : 1;
        if (a.rows > 1 || a.cols > 1) { /* around within what is chosen */
            int r = P.row, c = P.col;
            if (down) { r += way; if (r >= a.row + a.rows) r = a.row, c++; if (r < a.row) r = a.row + a.rows - 1, c--; }
            else { c += way; if (c >= a.col + a.cols) c = a.col, r++; if (c < a.col) c = a.col + a.cols - 1, r--; }
            if (c >= a.col + a.cols) c = a.col;
            if (c < a.col) c = a.col + a.cols - 1;
            if (r >= a.row + a.rows) r = a.row;
            if (r < a.row) r = a.row + a.rows - 1;
            P.row = r, P.col = c, keep = a, keeping = 1;
            show_cell(r, c);
        } else {
            int first = tab_from < 0 ? P.col : tab_from;
            go(P.row + (down ? way : 0), down ? first : P.col + way, 0);
            if (!down) tab_from = first;
        }
    } else if (k == KEY_DELETE || k == '\b' || k == 127) clear_cells();
    else if (k == KEY_F1 + 1) edit_begin(NULL, 0);
    else if (k == KEY_ESCAPE) copied.book = NULL, go(P.row, P.col, 0);
    else if (ctrl && k == 1) P.row = P.col = 0, P.to_row = most(0, sheet()->rows - 1), P.to_col = most(0, sheet()->cols - 1);
    else if (ctrl && k == 2) do_tool(T_BOLD, 0);
    else if (ctrl && k == 9) do_tool(T_ITALIC, 0);
    else if (ctrl && k == 21) do_tool(T_UNDERLINE, 0);
    else if (ctrl && k == 3) copy(0);
    else if (ctrl && k == 24) copy(1);
    else if (k == 22) paste(shift_ != 0);
    else if (ctrl && k == 26) do_tool(shift_ ? T_REDO : T_UNDO, 0);
    else if (ctrl && k == 25) do_tool(T_REDO, 0);
    else if (ctrl && k == 14) do_tool(T_NEW, 0);
    else if (ctrl && k == 15) do_tool(T_OPEN, 0);
    else if (ctrl && k == 16) print();
    else if (ctrl && k == 6) finding = 1, oneline_set(&find_line, find_line.text);
    else if (ctrl && (k == 4 || k == 18)) { /* down, to the right */
        CellArea f = a;
        if (k == 4) f.rows = 1; else f.cols = 1;
        if ((k == 4 ? a.rows : a.cols) > 1) {
            book_step(book, 0);
            for (int r = a.row; r < a.row + a.rows; r++) for (int c = a.col; c < a.col + a.cols; c++) if (k == 4 ? r > a.row : c > a.col) cell_copy(book, now, k == 4 ? a.row : r, k == 4 ? c : a.col, now, r, c);
            book_work_out(book);
        } else if (k == 4 ? a.row : a.col) book_step(book, 0), cell_copy(book, now, a.row - (k == 4), a.col - (k != 4), now, a.row, a.col), book_work_out(book);
    } else if (ctrl && k == ';') { char t[24]; format_time(local_time(), t), t[10] = 0, edit_begin(t, 1); }
    else if (k >= ' ' && k < KEY_SPECIAL && !ctrl && !alt) { char t[5]; t[utf8_put(t, (unsigned)k)] = 0, edit_begin(t, 1); }
}

/* ---------------------------------------------------------------- the mouse */

static int chart_at(int x, int y, int *corner_x, int *corner_y) {
    for (int i = sheet()->chart_count - 1; i >= 0; i--) {
        const CellChart *c = &sheet()->charts[i];
        int cx = 0, cy = 0;
        if (c->col < P.left && c->col >= sheet()->freeze_cols) { for (int k = c->col; k < P.left && cx > -4000; k++) cx -= col_w(k); cx += frozen_w(); }
        else if ((cx = col_x(c->col)) < 0) continue;
        if (c->row < P.top && c->row >= sheet()->freeze_rows) { for (int k = c->row; k < P.top && cy > -4000; k++) cy -= row_h(k); cy += frozen_h(); }
        else if ((cy = row_y(c->row)) < 0) continue;
        if (x >= cx && x < cx + c->w + 3 && y >= cy && y < cy + c->h + 3) { *corner_x = cx, *corner_y = cy; return i; }
    }
    return -1;
}

static void press(int x, int y, int twice, int mods) {
    int vx = x - SIDE, vy = y - TOP - HEAD_H, in = vx >= 0 && vx < view.width && vy >= 0 && vy < view.height;
    hold = HOLD_NONE;
    if (y >= TOP) keeping = 0;
    if (y < BAR) {
        for (int i = 0; i < tool_count; i++) if (x >= tools[i].x && x < tools[i].x + tools[i].w) { do_tool(tools[i].id, tools[i].x); return; }
        return;
    }
    if (y < TOP) {
        if (x >= 98 && x < 128) { function_menu(98, TOP - 4); return; }
        if (x >= 132 && !finding) {
            if (!editing) edit_begin(NULL, 0);
            edit_new = 0;
            int best = 0;
            char t[8192];
            for (int i = 0, len = (int)strlen(text); i <= len;) { /* where in the text? */
                memcpy(t, text, (size_t)i), t[i] = 0;
                if (ui_text_width(t, UI_SIZE, 0) <= x - 138 + 3) best = i; else break;
                if (i == len) break;
                i = (int)utf8_next(text, len, i);
            }
            caret = chosen_from = best, point_from = -1;
        }
        return;
    }
    if (y >= H - FOOT) {
        for (int i = 0; i < book->count && i < 256; i++) if (x >= tab_x[i] && x < tab_x[i + 1]) {
            if (editing && text[0] == '=' && can_point()) { now = i; return; } /* (a formula may mean cells of another sheet) */
            if (!edit_done()) return;
            if (twice && now == i) rename_sheet(i);
            now = i, chart = -1;
            return;
        }
        int end = tab_x[least(book->count, 256)];
        if (x >= end + 2 && x < end + 26 && edit_done()) { book_step(book, 1); int n = sheet_add(book, NULL, book->count); if (n >= 0 && n < 256) memset(&places[n], 0, sizeof(Place)), now = n, chart = -1; }
        return;
    }
    if (x >= W - SCROLL_W && vy >= 0) { hold = HOLD_BAR_V, hold_y = y, hold_at = P.top; return; }
    if (vy >= view.height && vx >= 0) { hold = HOLD_BAR_H, hold_x = x, hold_at = P.left; return; }
    if (y < TOP + HEAD_H && vx >= 0) { /* A, B, C */
        int c = col_at(vx), edge = col_x(c) + col_w(c);
        if (vx > edge - 5 || (vx < col_x(c) + 4 && c > 0)) {
            if (vx < col_x(c) + 4) c--;
            if (twice) { fit_column(c); return; }
            hold = HOLD_WIDTH, hold_at = c, hold_x = x, hold_size = col_w(c);
            return;
        }
        if (can_point()) { point_at((CellArea){0, c, SHEET_ROWS, 1}); char n[8], t[20]; column_name(c, n), snprintf(t, sizeof(t), "%s:%s", n, n), chosen_from = point_from, edit_put(t, (int)strlen(t)); return; }
        if (!edit_done()) return;
        if (!(mods & MOD_SHIFT)) P.row = 0, P.col = c;
        P.to_row = SHEET_ROWS - 1, P.to_col = c, hold = HOLD_COLS, chart = -1;
        return;
    }
    if (x < SIDE && vy >= 0) {
        int r = row_at(vy), edge = row_y(r) + row_h(r);
        if (vy > edge - 4 && !editing) {
            if (twice) { sheet_set_height(sheet(), r, 0), book->changes++; return; }
            hold = HOLD_HEIGHT, hold_at = r, hold_y = y, hold_size = row_h(r);
            return;
        }
        if (!edit_done()) return;
        if (!(mods & MOD_SHIFT)) P.row = r, P.col = 0;
        P.to_row = r, P.to_col = SHEET_COLS - 1, hold = HOLD_ROWS, chart = -1;
        return;
    }
    if (x < SIDE && y < TOP + HEAD_H) { if (edit_done()) P.row = P.col = 0, P.to_row = SHEET_ROWS - 1, P.to_col = SHEET_COLS - 1; return; }
    if (!in) return;
    int cx, cy, i = chart_at(vx, vy, &cx, &cy);
    if (i >= 0 && !can_point()) {
        if (!edit_done()) return;
        if (chart != i) book_step(book, 1);
        chart = i;
        const CellChart *c = &sheet()->charts[i];
        hold = vx > cx + c->w - 14 && vy > cy + c->h - 14 ? HOLD_CHART_SIZE : HOLD_CHART;
        hold_x = vx - cx, hold_y = vy - cy, hold_size = c->w * 10000 + c->h;
        return;
    }
    int r = row_at(vy), c = col_at(vx);
    if (can_point()) {
        if (mods & MOD_SHIFT && point_from >= 0) point_at((CellArea){least(pointed.row, r), least(pointed.col, c), abs(pointed.row - r) + 1, abs(pointed.col - c) + 1});
        else point_at((CellArea){r, c, 1, 1});
        hold = HOLD_POINT, hold_x = c, hold_y = r;
        return;
    }
    int bx, by, bw, bh;
    if (!editing && area_box(chosen_whole(), &bx, &by, &bw, &bh) && abs(vx - (bx + bw - 1)) <= 5 && abs(vy - (by + bh - 1)) <= 5) {
        CellArea a = chosen_used();
        if (twice) { /* down as far as the column beside goes */
            int end = a.row + a.rows, side = a.col > 0 && THERE(end, a.col - 1) ? a.col - 1 : a.col + a.cols;
            while (end < sheet()->rows && THERE(end, side)) end++;
            if (end > a.row + a.rows) {
                CellArea to = {a.row, a.col, end - a.row, a.cols};
                book_step(book, 0), sheet_fill(book, now, a, to), book_work_out(book);
                P.row = a.row, P.col = a.col, P.to_row = end - 1, P.to_col = a.col + a.cols - 1;
            }
            return;
        }
        hold = HOLD_FILL, fill_to = a;
        return;
    }
    if (editing) {
        if (now == edit_sheet && r == edit_row && c == edit_col) { edit_new = 0; return; }
        if (!edit_done()) return;
    }
    if (twice && r == P.row && c == P.col) { edit_begin(NULL, 0); return; }
    go(r, c, mods & MOD_SHIFT);
    hold = HOLD_CELLS;
}

static void drag(int x, int y) {
    int vx = x - SIDE, vy = y - TOP - HEAD_H, r = row_at(vy < 0 ? -1 : least(vy, view.height + 4)), c = col_at(vx < 0 ? -1 : least(vx, view.width + 4));
    switch (hold) {
    case HOLD_CELLS: if (r != P.to_row || c != P.to_col) go(r, c, 1); break;
    case HOLD_POINT: point_at((CellArea){least(hold_y, r), least(hold_x, c), abs(hold_y - r) + 1, abs(hold_x - c) + 1}); break;
    case HOLD_COLS: P.to_col = c; break;
    case HOLD_ROWS: P.to_row = r; break;
    case HOLD_WIDTH: sheet_set_width(sheet(), hold_at, most(12, hold_size + x - hold_x)), book->changes++; break;
    case HOLD_HEIGHT: sheet_set_height(sheet(), hold_at, most(10, hold_size + y - hold_y)), book->changes++; break;
    case HOLD_BAR_V: P.top = most(sheet()->freeze_rows, least(SHEET_ROWS - 2, hold_at + (int)((i64)(y - hold_y) * all_rows() / most(1, view.height)))); break;
    case HOLD_BAR_H: P.left = most(sheet()->freeze_cols, least(SHEET_COLS - 2, hold_at + (x - hold_x) * all_cols() / most(1, view.width))); break;
    case HOLD_FILL: {
        CellArea a = chosen_used();
        int down = r >= a.row + a.rows ? r - (a.row + a.rows) + 1 : r < a.row ? r - a.row : 0, right = c >= a.col + a.cols ? c - (a.col + a.cols) + 1 : c < a.col ? c - a.col : 0;
        fill_to = a;
        if (abs(down) * ROW_H >= abs(right) * COL_W / 2) { if (down > 0) fill_to.rows += down; else fill_to.row += down, fill_to.rows -= down; }
        else if (right > 0) fill_to.cols += right;
        else fill_to.col += right, fill_to.cols -= right;
        break;
    }
    case HOLD_CHART: {
        CellChart *k = &sheet()->charts[chart];
        int nr = row_at(most(0, vy - hold_y)), nc = col_at(most(0, vx - hold_x));
        if (nr != k->row || nc != k->col) k->row = nr, k->col = nc, book->changes++;
        break;
    }
    case HOLD_CHART_SIZE: {
        CellChart *k = &sheet()->charts[chart];
        k->w = most(160, least(1600, hold_size / 10000 + vx - hold_x)), k->h = most(110, least(1200, hold_size % 10000 + vy - hold_y)), book->changes++;
        break;
    }
    default: break;
    }
}
static void let_go(void) {
    if (hold == HOLD_FILL) {
        CellArea a = chosen_used();
        if (memcmp(&a, &fill_to, sizeof(a))) {
            book_step(book, 0), sheet_fill(book, now, a, fill_to), book_work_out(book);
            P.row = fill_to.row, P.col = fill_to.col, P.to_row = fill_to.row + fill_to.rows - 1, P.to_col = fill_to.col + fill_to.cols - 1;
        }
    }
    hold = HOLD_NONE;
}

/* ---------------------------------------------------------------- without a window */

static int in_terminal(int argc, char **argv) {
    const char *why = NULL;
    if (!strcmp(argv[1], "--calc") && argc > 2) {
        Book *b = book_new();
        CellValue v;
        char t[33000], one[8192];
        if (!b) return 1;
        snprintf(one, sizeof(one), "%s%s", argv[2][0] == '=' ? "" : "=", argv[2]);
        formula_free(formula_read(b, 0, one, &why));
        if (why) { eprintf("sheet: %s\n", why); return 1; }
        formula_value(b, 0, 0, 0, one, &v);
        if (v.kind == IS_NUMBER) number_general(v.n, 15, t);
        else number_format("General", &v, 0, t, sizeof(t), NULL);
        printf("%s\n", t);
        return v.kind == IS_ERROR;
    }
    if ((strcmp(argv[1], "--csv") && strcmp(argv[1], "--convert")) || argc < 3 || (argv[1][3] == 'o' && argc < 4)) {
        eprintf("usage: sheet [FILE], sheet --csv FILE [SHEET], sheet --convert FROM TO, sheet --calc FORMULA\n");
        return 2;
    }
    Book *b = book_open(argv[2], &why);
    if (!b) { eprintf("sheet: %s: %s\n", argv[2], why); return 1; }
    if (argv[1][3] == 'o') {
        if (b->lost[0]) eprintf("sheet: not kept: %s\n", b->lost);
        if (book_save(b, argv[3], 0) != 0) { eprintf("sheet: %s: %s\n", argv[3], b->trouble); return 1; }
        return 0;
    }
    int n = argc > 3 ? sheet_find(b, argv[3], (int)strlen(argv[3])) : 0;
    if (n < 0) n = atoi(argv[3]) - 1;
    if (n < 0 || n >= b->count) { eprintf("sheet: there is no sheet %s\n", argv[3]); return 1; }
    size_t len;
    char *t = book_to_csv(b, n, ',', &len);
    if (t) fd_write(1, t, len);
    return !t;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (argc > 1 && argv[1][0] == '-') return in_terminal(argc, argv);
    win = gui_window_new_resizable(1060, 640, "Spreadsheet");
    if (!win) { eprintf("sheet: the desktop is not running\n"); return 1; }
    gui_want_hover(win), gui_want_files(win, "Open here");
    Book *b = book_new();
    if (!b) return 1;
    take(b, NULL);
    if (argc > 1) {
        char whole[PATH_ROOM], here[PATH_ROOM];
        if (argv[1][0] == '/') snprintf(whole, sizeof(whole), "%s", argv[1]);
        else getcwd(here, sizeof(here)), snprintf(whole, sizeof(whole), "%s/%s", strcmp(here, "/") ? here : "", argv[1]);
        if (!open_file(whole) && file_stat(whole, NULL, NULL) < 0) snprintf(path, sizeof(path), "%s", whole), say("A new file.");
    }
    draw();
    int buttons = 0, last_x = 0, last_y = 0;
    u64 last = 0;
    gui_message m;
    for (;;) {
        int got = gui_next(&m, said[0] ? 1000 : -1);
        if (got < 0) break;
        if (!got) { if (uptime_ms() - said_at >= 6000) said[0] = 0, draw(); continue; }
        if (m.type == MSG_CLOSE) { if (may_leave()) break; gui_stay(win); }
        else if (m.type == MSG_RESIZED) gui_resized(win, &m);
        else if (m.type == MSG_KEY) key(m.a, m.d);
        else if (m.type == MSG_WHEEL) {
            if (m.d & MOD_SHIFT) P.left = most(sheet()->freeze_cols, least(SHEET_COLS - 2, P.left + m.c));
            else P.top = most(sheet()->freeze_rows, least(SHEET_ROWS - 2, P.top + m.c * 3));
        } else if (m.type == MSG_DROP) {
            char from[PATH_ROOM];
            if (gui_dropped_file(from, sizeof(from)) == 0 && may_leave()) open_file(from);
        } else if (m.type == MSG_MOUSE) {
            int left = m.c & ~buttons & MOUSE_LEFT, right = m.c & ~buttons & MOUSE_RIGHT, were = mx, wy = my;
            mx = m.a, my = m.b;
            buttons = m.c;
            if (left) {
                int twice = uptime_ms() - last < 400 && abs(m.a - last_x) < 4 && abs(m.b - last_y) < 4;
                last = twice ? 0 : uptime_ms(), last_x = m.a, last_y = m.b;
                press(m.a, m.b, twice, m.d);
            } else if (right) {
                int vx = mx - SIDE, vy = my - TOP - HEAD_H, cx, cy;
                if (my >= H - FOOT) { for (int i = 0; i < book->count && i < 256; i++) if (mx >= tab_x[i] && mx < tab_x[i + 1] && edit_done()) { now = i, tab_menu(mx, my, i); break; } }
                else if (my >= TOP && edit_done()) {
                    int i = vx >= 0 && vy >= 0 ? chart_at(vx, vy, &cx, &cy) : -1;
                    if (i >= 0) chart = i, chart_menu(mx, my);
                    else {
                        int r = vy < 0 ? P.row : row_at(vy), c = vx < 0 ? P.col : col_at(vx);
                        CellArea a = chosen();
                        if (vy < 0 && !(c >= a.col && c < a.col + a.cols && a.rows == SHEET_ROWS)) P.row = 0, P.col = P.to_col = c, P.to_row = SHEET_ROWS - 1;
                        else if (vx < 0 && !(r >= a.row && r < a.row + a.rows && a.cols == SHEET_COLS)) P.col = 0, P.row = P.to_row = r, P.to_col = SHEET_COLS - 1;
                        else if (vx >= 0 && vy >= 0 && !(r >= a.row && r < a.row + a.rows && c >= a.col && c < a.col + a.cols)) go(r, c, 0);
                        cell_menu(mx, my);
                    }
                }
                buttons = 0;
            } else if (hold && (m.c & MOUSE_LEFT)) drag(m.a, m.b);
            else if (hold) let_go();
            else if (were == mx && wy == my) continue;
            else if (my >= TOP && wy >= TOP && my < H - FOOT && wy < H - FOOT) continue; /* (over the cells nothing lights up) */
        } else if (m.type != MSG_THEME && m.type != MSG_FOCUS) continue;
        if (!gui_waiting()) draw();
    }
    return 0;
}
