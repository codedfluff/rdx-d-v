/* calc - a calculator in a window.

   Click the buttons or type: digits, the point, + - * / and %, Enter or =
   for the result, Backspace to take back a digit, Esc or C to clear.
   Ctrl+C copies the number, Ctrl+V types the one that was copied.
   Each operation applies to the result so far (as on a pocket
   calculator: 2 + 3 * 4 = 20). */
#include "gui.h"
#include "ui.h"

#define W 272
#define H 360
#define DISPLAY_H 88
#define GAP 6
#define COLS 4
#define ROWS 5

static gui_window *win;

static const char *LABELS[ROWS][COLS] = {
    {"C", "+/-", "%", "/"},
    {"7", "8", "9", "*"},
    {"4", "5", "6", "-"},
    {"1", "2", "3", "+"},
    {"0", ".", "<-", "="},
};

static double acc;           /* the result so far */
static char op;              /* the operation waiting for its second number, or 0 */
static char entry[24] = "0"; /* the number being typed */
static int typing;           /* digits are going into entry (else it shows the result) */
static int error;
static char history[48];     /* "12 + " above the number */
static int pressed_r = -1, pressed_c = -1, hot_r = -1, hot_c = -1;

/* ---------------------------------------------------------------- numbers */

static double parse(const char *s) {
    double v = 0, scale = 1;
    int neg = 0, frac = 0;
    if (*s == '-') neg = 1, s++;
    for (; *s; s++) {
        if (*s == '.') {
            frac = 1;
            continue;
        }
        if (*s < '0' || *s > '9') break;
        if (frac) {
            scale /= 10;
            v += (*s - '0') * scale;
        } else {
            v = v * 10 + (*s - '0');
        }
    }
    return neg ? -v : v;
}

/* A number as a calculator shows it: up to 10 significant digits, no
   trailing zeros; very big or very small ones with an exponent. */
static void show_number(double v, char *out, size_t size) {
    if (v != v || v > 1e300 || v < -1e300) {
        snprintf(out, size, "Error");
        return;
    }
    char sign[2] = {0, 0};
    if (v < 0) {
        sign[0] = '-';
        v = -v;
    }
    if (v != 0 && (v >= 1e12 || v < 1e-6)) {
        int e = 0;
        while (v >= 10) v /= 10, e++;
        while (v < 1) v *= 10, e--;
        long long m = (long long)(v * 1000000 + 0.5);
        if (m >= 10000000) m /= 10, e++;
        char digits[16];
        snprintf(digits, sizeof(digits), "%d", (int)m);
        int n = (int)strlen(digits);
        while (n > 1 && digits[n - 1] == '0') digits[--n] = 0;
        snprintf(out, size, "%s%c%s%se%d", sign, digits[0], n > 1 ? "." : "", digits + 1, e);
        return;
    }
    long long whole = (long long)v;
    int d = 0;
    for (long long t = whole; t; t /= 10) d++;
    int decimals = 10 - (d ? d : 1);
    if (decimals > 9) decimals = 9;
    if (decimals < 0) decimals = 0;
    long long ten = 1;
    for (int i = 0; i < decimals; i++) ten *= 10;
    long long frac = (long long)((v - (double)whole) * (double)ten + 0.5);
    if (frac >= ten) {
        whole++;
        frac -= ten;
    }
    char fdigits[16] = "";
    if (frac > 0) {
        char raw[16]; /* (the digits, zero-padded on the left to `decimals`) */
        snprintf(raw, sizeof(raw), "%d", (int)frac);
        int pad = decimals - (int)strlen(raw);
        int k = 0;
        while (pad-- > 0) fdigits[k++] = '0';
        strcpy(fdigits + k, raw);
        int n = (int)strlen(fdigits);
        while (n > 0 && fdigits[n - 1] == '0') fdigits[--n] = 0;
    }
    snprintf(out, size, "%s%lld%s%s", sign, whole, fdigits[0] ? "." : "", fdigits);
}

static double apply(double a, char o, double b) {
    switch (o) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case '/':
        if (b == 0) {
            error = 1;
            return 0;
        }
        return a / b;
    }
    return b;
}

static double current(void) { return typing ? parse(entry) : acc; }

/* ---------------------------------------------------------------- actions */

static void clear_all(void) {
    acc = 0;
    op = 0;
    strcpy(entry, "0");
    typing = 0;
    error = 0;
    history[0] = 0;
}

static void digit(char d) {
    if (error) clear_all();
    if (!typing) {
        strcpy(entry, "0");
        typing = 1;
    }
    size_t n = strlen(entry);
    if (n >= 15) return;
    if (d == '.') {
        if (strchr(entry, '.')) return;
        entry[n] = '.';
        entry[n + 1] = 0;
        return;
    }
    if (strcmp(entry, "0") == 0) entry[0] = d;
    else if (strcmp(entry, "-0") == 0) entry[1] = d;
    else {
        entry[n] = d;
        entry[n + 1] = 0;
    }
}

static void operation(char o) {
    if (error) return;
    if (op && typing) acc = apply(acc, op, parse(entry));
    else if (typing || !op) acc = current();
    op = o;
    typing = 0;
    char num[32];
    show_number(acc, num, sizeof(num));
    snprintf(history, sizeof(history), "%s %c", num, o);
}

static void equals(void) {
    if (error) return;
    if (op) {
        double b = current();
        char a_text[32], b_text[32];
        show_number(acc, a_text, sizeof(a_text));
        show_number(b, b_text, sizeof(b_text));
        snprintf(history, sizeof(history), "%s %c %s =", a_text, op, b_text);
        acc = apply(acc, op, b);
        op = 0;
    } else {
        acc = current();
    }
    typing = 0;
}

static void backspace(void) {
    if (!typing) return;
    size_t n = strlen(entry);
    if (n <= 1 || (n == 2 && entry[0] == '-')) strcpy(entry, "0");
    else entry[n - 1] = 0;
}

static void negate(void) {
    if (typing) {
        if (entry[0] == '-') memmove(entry, entry + 1, strlen(entry));
        else if (strlen(entry) < 20) {
            memmove(entry + 1, entry, strlen(entry) + 1);
            entry[0] = '-';
        }
    } else {
        acc = -acc;
    }
}

static void percent(void) {
    /* 200 + 10 % = 220: the percentage is of the number so far. */
    double v = current();
    v = op == '+' || op == '-' ? acc * v / 100 : v / 100;
    show_number(v, entry, sizeof(entry));
    typing = 1;
}

static void press(const char *label) {
    char c = label[0];
    if (strcmp(label, "+/-") == 0) negate();
    else if (strcmp(label, "<-") == 0) backspace();
    else if (c == 'C') clear_all();
    else if (c == '%') percent();
    else if (c == '=') equals();
    else if (c == '+' || c == '-' || c == '*' || c == '/') operation(c);
    else digit(c);
}

/* ---------------------------------------------------------------- drawing */

static void key_rect(int r, int c, int *x, int *y, int *w, int *h) {
    *w = (W - GAP * (COLS + 1)) / COLS;
    *h = (H - DISPLAY_H - GAP * (ROWS + 1)) / ROWS;
    *x = GAP + c * (*w + GAP);
    *y = DISPLAY_H + GAP + r * (*h + GAP);
}

/* The key at a place in the window. */
static void key_at(int px, int py, int *row, int *col) {
    *row = *col = -1;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            int x, y, w, h;
            key_rect(r, c, &x, &y, &w, &h);
            if (px >= x && px < x + w && py >= y && py < y + h) *row = r, *col = c;
        }
}

static void shown_number(char *out, size_t size) {
    if (error) snprintf(out, size, "Cannot divide by 0");
    else if (typing) snprintf(out, size, "%s", entry);
    else show_number(acc, out, size);
}

/* How the keys and the sum are written, for the ones that differ. */
static const char *sign_of(const char *label) {
    static const struct { const char *label, *sign; } SIGNS[] = {
        {"/", "\xC3\xB7"}, {"*", "\xC3\x97"}, {"-", "\xE2\x88\x92"}, {"+/-", "\xC2\xB1"}, {"<-", "\xE2\x86\x90"}};
    for (int i = 0; i < 5; i++)
        if (!strcmp(SIGNS[i].label, label)) return SIGNS[i].sign;
    return label;
}

static void draw(void) {
    canvas *cv = &win->pixels;
    ui_surface(cv, 0, 0, W, H, 0, 0xF1F5FA, 0xDCE5F0);
    ui_surface(cv, GAP, GAP + 2, W - 2 * GAP, DISPLAY_H - GAP - 4, 4, 0xFFFFFF, 0xF1F7FD);
    ui_edge(cv, GAP, GAP + 2, W - 2 * GAP, DISPLAY_H - GAP - 4, 4, 0x9FB2C8);
    char sum[100] = "", shown[32];
    for (const char *p = history; *p; p++) { /* (a sign has a space before it; a minus of a number has not) */
        char one[2] = {*p, 0};
        strcat(sum, p > history && p[-1] == ' ' && strchr("+-*/", *p) && (!p[1] || p[1] == ' ') ? sign_of(one) : one);
    }
    int sw = ui_text_width(sum, UI_SIZE, 0);
    ui_text_fit(cv, sw < W - 36 ? W - 18 - sw : 18, 16, W - 36, sum, UI_SIZE, 0, UI_FAINT);
    shown_number(shown, sizeof(shown));
    int size = 34;
    while (size > 14 && ui_text_width(shown, size, 0) > W - 36) size -= 2;
    ui_text(cv, W - 18 - ui_text_width(shown, size, 0), DISPLAY_H - 12 - size * 5 / 4, shown, size, 0, error ? ui_theme(0xB93222) : UI_INK);
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            int x, y, w, h;
            key_rect(r, c, &x, &y, &w, &h);
            const char *l = LABELS[r][c], *sign = sign_of(l);
            int lit = r == hot_r && c == hot_c, down = r == pressed_r && c == pressed_c, equal = l[0] == '=', digit_key = r > 0 && c < 3 && l[0] != '<';
            unsigned top = equal ? (lit ? 0x6FB1EA : 0x5B9FDD) : lit ? 0xEAF6FD : digit_key ? 0xFFFFFF : 0xEEF3F9;
            unsigned bottom = equal ? 0x1D5FA8 : lit ? 0xB6DDF7 : digit_key ? 0xEDF2F8 : 0xD3DEEA;
            if (equal) ui_box(cv, x, y, w, h, 4, ui_accent(down ? bottom : top), ui_accent(down ? top : bottom));
            else ui_surface(cv, x, y, w, h, 4, down ? bottom : top, down ? top : bottom);
            ui_frame(cv, x, y, w, h, 4, equal ? ui_accent(0x174C85) : ui_theme(lit ? 0x3C7FB1 : 0x9DADC1));
            ui_text(cv, x + (w - ui_text_width(sign, 20, 0)) / 2, y + (h - 24) / 2 + down, sign, 20, 0, equal ? 0xFFFFFF : digit_key ? UI_INK : UI_BLUE);
        }
    gui_update(win, 0, 0, W, H);
}

static void paste(void) {
    char text[64];
    int n = gui_clipboard_get(text, sizeof(text)), digits = 0, points = 0, k = 0;
    char number[24] = "";
    for (int i = 0; i < n && k < 15; i++) { /* (spaces and commas between the digits are left out) */
        char c = text[i];
        if (c == ' ' || c == ',' || c == '\n' || c == '\r' || c == '\t') continue;
        if (!(c == '-' && !k) && !(c == '.' && !points++) && (c < '0' || c > '9')) return;
        if (c >= '0' && c <= '9') digits++;
        if (c == '.' && !digits) number[k++] = '0', digits++;
        number[k++] = c;
    }
    if (!digits) return;
    if (error) clear_all();
    number[k] = 0;
    strcpy(entry, number);
    typing = 1;
}

static int key(int k) {
    if (k == 'q' || k == CTRL('Q')) return 0;
    if (k == CTRL('C')) {
        char shown[32];
        shown_number(shown, sizeof(shown));
        if (!error) gui_clipboard_set(shown, (int)strlen(shown));
        return 1;
    }
    if (k == CTRL('V')) {
        paste();
        return 1;
    }
    if (k >= '0' && k <= '9') digit((char)k);
    else if (k == '.' || k == ',') digit('.');
    else if (k == '+' || k == '-' || k == '*' || k == '/') operation((char)k);
    else if (k == 'x' || k == 'X') operation('*');
    else if (k == '%') percent();
    else if (k == '=' || k == '\n' || k == '\r') equals();
    else if (k == '\b' || k == 127) backspace();
    else if (k == KEY_ESCAPE || k == 'c' || k == 'C' || k == KEY_DELETE) clear_all();
    return 1;
}

int main(void) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        eprintf("calc: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new(W, H, "Calculator");
    if (!win) return 1;
    gui_want_hover(win);
    draw();
    int buttons = 0;
    for (;;) {
        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) return 0;
        if (got == 0) continue;
        if (m.type == MSG_THEME) draw();
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            if (!key(m.a)) break;
            draw();
        } else if (m.type == MSG_MOUSE) {
            int down = m.c & ~buttons, up = buttons & ~m.c;
            buttons = m.c;
            if (down & MOUSE_LEFT) {
                key_at(m.a, m.b, &pressed_r, &pressed_c);
                draw();
            } else if (up & MOUSE_LEFT) {
                if (pressed_r >= 0) press(LABELS[pressed_r][pressed_c]);
                pressed_r = pressed_c = -1;
                draw();
            } else {
                int r, c;
                key_at(m.a, m.b, &r, &c);
                if (r == hot_r && c == hot_c) continue;
                hot_r = r;
                hot_c = c;
                draw();
            }
        }
    }
    gui_window_close(win);
    return 0;
}
