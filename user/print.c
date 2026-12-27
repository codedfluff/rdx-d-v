/* print.c - printing into PDF files (see print.h). */
#include "print.h"
#include "ui.h"

static const struct { const char *name; double w, h; } PAPERS[] = {{"A4", 595.28, 841.89}, {"Letter", 612, 792}, {"A5", 419.53, 595.28}, {"A3", 841.89, 1190.55}};
static const struct { const char *name; double points; } MARGINS[] = {{"None", 0}, {"Narrow", 28}, {"Usual", 51}, {"Wide", 85}};
static int paper, sideways, margin = 2, with_backgrounds, with_numbers = 1, open_after = 1;

static void lay(PrintJob *j) {
    double m = MARGINS[margin].points;
    j->w = sideways ? PAPERS[paper].h : PAPERS[paper].w, j->h = sideways ? PAPERS[paper].w : PAPERS[paper].h;
    j->x = j->y = m, j->wide = j->w - 2 * m, j->high = j->h - 2 * m;
    j->backgrounds = with_backgrounds, j->numbers = with_numbers && m > 0, j->open = open_after;
}

void print_usual(PrintJob *j, const char *title, const char *path) {
    paper = sideways = with_backgrounds = 0, margin = 2, with_numbers = 1, open_after = 0;
    snprintf(j->title, sizeof(j->title), "%s", title), snprintf(j->path, sizeof(j->path), "%s", path);
    utf8_trim(j->title);
    lay(j);
}

/* A name for the file, from the title, that is not there yet. */
static void name_for(const char *title, char *path, size_t max) {
    char name[90];
    int n = 0;
    for (const char *s = title; *s && n < 80; s++) name[n++] = (unsigned char)*s < 32 || strchr("/\\:*?\"<>|", *s) ? ' ' : *s;
    while (n && name[n - 1] == ' ') n--;
    name[n] = 0;
    utf8_trim(name);
    char *dot = strrchr(name, '.');
    if (dot && dot > name && strlen(dot) <= 5) *dot = 0; /* (notes.txt: notes.pdf) */
    mkdir(home_path("Documents"));
    for (int i = 1; i < 1000; i++) {
        const char *s = name + strspn(name, " .");
        if (i == 1) snprintf(path, max, "%s/%s.pdf", home_path("Documents"), *s ? s : "Printed");
        else snprintf(path, max, "%s/%s (%d).pdf", home_path("Documents"), *s ? s : "Printed", i);
        if (file_stat(path, NULL, NULL) < 0) return;
    }
}

enum { P_NONE, P_PAPER, P_WAY = 10, P_MARGIN = 20, P_BACK = 30, P_NUMBERS, P_OPEN, P_CHANGE, P_GO, P_CANCEL };
static struct { int x, y, w, h, id; } spot[32];
static int spots, lit;
static gui_window *box;
static int has_backgrounds;

static int choice(int x, int y, const char *label, int on, int round, int id) {
    int w = ui_tick(&box->pixels, x, y, label, on, round, lit == id ? UI_LIT : 0);
    if (spots < 32) spot[spots].x = x, spot[spots].y = y, spot[spots].w = w, spot[spots].h = 18, spot[spots++].id = id;
    return x + w + 18;
}
static void press(int x, int y, int w, const char *label, int id, int state) {
    ui_button(&box->pixels, x, y, w, 28, label, state | (lit == id ? UI_LIT : 0));
    if (spots < 32) spot[spots].x = x, spot[spots].y = y, spot[spots].w = w, spot[spots].h = 28, spot[spots++].id = id;
}

static void draw(const PrintJob *j) {
    canvas *c = &box->pixels;
    int y = 20, x, w = box->width;
    spots = 0;
    fill_rect(c, 0, 0, w, box->height, UI_PAPER);
    ui_text_fit(c, 20, y, w - 160, j->title, 16, 1, UI_BLUE), y += 36;
    static const char *const LABEL[] = {"Paper", "Way up", "Margins"};
    for (int k = 0; k < 3; k++, y += 32) {
        ui_text(c, 20, y, LABEL[k], UI_SIZE, 0, UI_FAINT);
        x = 96;
        for (int i = 0; i < (k == 1 ? 2 : 4); i++)
            x = choice(x, y, k == 0 ? PAPERS[i].name : k == 1 ? i ? "Sideways" : "Upright" : MARGINS[i].name, i == (k == 0 ? paper : k == 1 ? sideways : margin), 1, (k == 0 ? P_PAPER : k == 1 ? P_WAY : P_MARGIN) + i);
    }
    x = choice(96, y, "Page numbers", with_numbers, 0, P_NUMBERS);
    if (has_backgrounds) choice(x, y, "Backgrounds and light text", with_backgrounds, 0, P_BACK);
    y += 32;
    choice(96, y, "Show it afterwards", open_after, 0, P_OPEN), y += 40;
    ui_text(c, 20, y, "File", UI_SIZE, 0, UI_FAINT);
    ui_text_fit(c, 96, y, w - 96 - 116, j->path, UI_SIZE, 0, UI_INK);
    press(w - 106, y - 6, 86, "Change...", P_CHANGE, 0);
    /* The paper, small. */
    double k = 74 / (sideways ? PAPERS[paper].h : PAPERS[paper].h), pw = (sideways ? PAPERS[paper].h : PAPERS[paper].w) * k, ph = (sideways ? PAPERS[paper].w : PAPERS[paper].h) * k, m = MARGINS[margin].points * k;
    int px = w - 60 - (int)pw / 2, py = 58 - (int)ph / 2;
    if (py < 14) py = 14;
    ui_shadow(c, px, py, (int)pw, (int)ph, 4, 70);
    fill_rect(c, px, py, (int)pw, (int)ph, 0xFFFFFF);
    for (double at = m + 2; at < ph - m - 3; at += 4) fill_rect(c, px + (int)m + 2, py + (int)at, (int)(pw - 2 * m) - 4, 1, 0xA9B8CA);
    ui_box(c, 0, box->height - 53, w, 1, 0, UI_RULE, UI_RULE);
    fill_rect(c, 0, box->height - 52, w, 52, UI_PANEL);
    ui_text(c, 20, box->height - 34, "It becomes a PDF file.", 12, 0, UI_FAINT);
    press(w - 266, box->height - 40, 140, "Make the PDF", P_GO, UI_ON);
    press(w - 116, box->height - 40, 96, "Cancel", P_CANCEL, 0);
    gui_update(box, 0, 0, w, box->height);
}

static const PrintJob *shown;
static void again(void) { draw(shown); }

int print_ask(gui_window *parent, void (*resized)(void), const char *title, int backgrounds, PrintJob *j) {
    char s[60];
    if (gui_setting("print", s, sizeof(s)) == 0) {
        int v[6] = {0, 0, 2, 0, 1, 1}, k = 0;
        for (char *p = s; *p && k < 6; p++) if (*p >= '0' && *p <= '9') v[k++] = *p - '0';
        paper = v[0] < 4 ? v[0] : 0, sideways = !!v[1], margin = v[2] < 4 ? v[2] : 2, with_backgrounds = !!v[3], with_numbers = !!v[4], open_after = !!v[5];
    }
    snprintf(j->title, sizeof(j->title), "%s", title && *title ? title : "Printed");
    utf8_trim(j->title);
    name_for(j->title, j->path, sizeof(j->path));
    has_backgrounds = backgrounds;
    shown = j;
    box = resized ? gui_window_new(560, 330, "Print") : parent;
    if (!box) return 0;
    if (resized) gui_want_hover(box);
    int done = 0, held = 0;
    lit = 0;
    draw(j);
    while (!done) {
        gui_message m;
        int got = gui_next(&m, -1), id = 0;
        if (got < 0) break;
        if (got != 1) continue;
        if (!resized) {
            if (m.type == MSG_RESIZED) gui_resized(box, &m);
            else if (m.type != MSG_KEY && m.type != MSG_MOUSE && m.type != MSG_THEME) {
                if (m.type == MSG_FOCUS || m.type == MSG_WHEEL) continue;
                gui_put_back(&m); /* (something else is wanted: the page is left, or its tab) */
                break;
            }
        } else if (parent && m.window == parent->id) {
            if ((m.type == MSG_RESIZED && gui_resized(parent, &m) == 0) || m.type == MSG_THEME) resized();
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) id = m.a == '\n' || m.a == '\r' ? P_GO : m.a == KEY_ESCAPE ? P_CANCEL : 0;
        else if (m.type == MSG_MOUSE) {
            int on = 0;
            for (int i = 0; i < spots; i++) if (m.a >= spot[i].x && m.b >= spot[i].y && m.a < spot[i].x + spot[i].w && m.b < spot[i].y + spot[i].h) on = spot[i].id;
            if ((m.c & MOUSE_LEFT) && !held) id = on;
            held = m.c & MOUSE_LEFT;
            if (on == lit && !id) continue;
            lit = on;
        }
        if (id == P_CANCEL) break;
        if (id == P_GO) done = 1;
        else if (id >= P_PAPER && id < P_PAPER + 4) paper = id - P_PAPER;
        else if (id == P_WAY || id == P_WAY + 1) sideways = id - P_WAY;
        else if (id >= P_MARGIN && id < P_MARGIN + 4) margin = id - P_MARGIN;
        else if (id == P_BACK) with_backgrounds ^= 1;
        else if (id == P_NUMBERS) with_numbers ^= 1;
        else if (id == P_OPEN) open_after ^= 1;
        else if (id == P_CHANGE) gui_choose_file(box, again, 1, " .pdf", j->path, sizeof(j->path));
        draw(j);
    }
    if (resized) gui_window_close(box);
    if (!done) return 0;
    snprintf(s, sizeof(s), "%d %d %d %d %d %d", paper, sideways, margin, with_backgrounds, with_numbers, open_after);
    gui_setting_set("print", s);
    lay(j);
    return 1;
}

void print_foot(const PrintJob *j, PdfOut *o, int n) {
    char s[20];
    double y = j->h - j->y / 2 + 3;
    if (!j->numbers) return;
    snprintf(s, sizeof(s), "%d", n);
    pdfout_text(o, j->w - j->x - pdfout_text_width(s, -1, PDFOUT_SANS, 8), y, s, -1, PDFOUT_SANS, 8, 0x606870);
    int len = pdfout_text_break(j->title, -1, j->wide - 60, PDFOUT_SANS, 8);
    pdfout_text(o, j->x, y, j->title, len, PDFOUT_SANS, 8, 0x606870);
}

int print_finish(const PrintJob *j, PdfOut *o) {
    int bad = !o || pdfout_save(o, j->path) != 0;
    if (bad) {
        char say[400];
        snprintf(say, sizeof(say), "Not printed\n%s could not be written.", j->path);
        gui_notify(say);
        return -1;
    }
    if (j->open) gui_open(j->path);
    else {
        char say[400];
        snprintf(say, sizeof(say), "Printed\nIt is in %s", j->path);
        gui_notify(say);
    }
    return 0;
}

PdfOut *print_text_pages(const PrintJob *j, const char *text, i64 len, int mono, double size) {
    PdfOut *o = pdfout_new(j->title, "RDX");
    if (!o) return NULL;
    int style = mono ? PDFOUT_MONO : PDFOUT_SANS, pages = 0;
    double line = size * 1.3, y = j->high;
    if (len < 0) len = (i64)strlen(text);
    for (i64 at = 0; at < len || !pages;) {
        const char *end = at < len ? memchr(text + at, '\n', (size_t)(len - at)) : NULL;
        i64 stop = end ? end - text : len, n = stop - at;
        if (n && text[at + n - 1] == '\r') n--;
        /* Tabs go to every eighth place. */
        char *wide = malloc((size_t)n * 8 + 1);
        int k = 0, column = 0;
        if (!wide) break;
        for (i64 i = 0; i < n; i++) {
            char c = text[at + i];
            if (c == '\f' && !i) y = j->high; /* (a new page is wanted) */
            else if (c == '\t') do wide[k++] = ' '; while (++column & 7);
            else if ((unsigned char)c >= 32) wide[k++] = c, column += (c & 0xC0) != 0x80;
        }
        for (int i = 0; i < k || !i;) {
            int fits = pdfout_text_break(wide + i, k - i, j->wide, style, size);
            if (y + line > j->high) {
                if (pages) print_foot(j, o, pages);
                pdfout_page(o, j->w, j->h);
                pages++;
                y = 0;
            }
            pdfout_text(o, j->x, j->y + y + size, wide + i, fits, style, size, 0x000000);
            y += line;
            i += fits;
            if (!fits) break;
        }
        free(wide);
        at = stop + 1;
    }
    if (pages) print_foot(j, o, pages);
    return o;
}

int print_text(gui_window *parent, void (*resized)(void), const char *title, const char *text, i64 len, int mono) {
    PrintJob j;
    if (!print_ask(parent, resized, title, 0, &j)) return 0;
    return print_finish(&j, print_text_pages(&j, text, len, mono, mono ? 9 : 11)) == 0;
}

int print_picture(gui_window *parent, void (*resized)(void), const char *title, const canvas *p, const char *jpeg) {
    PrintJob j;
    if (p->width < 1 || p->height < 1 || !print_ask(parent, resized, title, 0, &j)) return 0;
    PdfOut *o = pdfout_new(j.title, "RDX");
    if (o) {
        double k = j.wide / p->width, other = j.high / p->height;
        if (other < k) k = other;
        if (k > 0.75) k = 0.75; /* (small ones not larger than on the screen) */
        double w = p->width * k, h = p->height * k, x = j.x + (j.wide - w) / 2, y = j.y + (j.high - h) / 2;
        size_t len;
        char *d = jpeg ? read_all(jpeg, &len) : NULL;
        pdfout_page(o, j.w, j.h);
        if (!d || pdfout_jpeg(o, (unsigned char *)d, len, x, y, w, h) != 0) pdfout_picture(o, p->pixels, p->stride, p->width, p->height, 0, x, y, w, h);
        free(d);
        print_foot(&j, o, 1);
    }
    return print_finish(&j, o) == 0;
}
