/* calc - a calculator in a window.

   Click the buttons or type: digits, the point, + - * / and %, Enter or =
   for the result, Backspace to take back a digit, Esc or C to clear.
   Each operation applies to the result so far (as on a pocket
   calculator: 2 + 3 * 4 = 20). */
#include "gui.h"

#define W 272
#define H 360
#define DISPLAY_H 78
#define GAP 6
#define COLS 4
#define ROWS 5

#define C_BG 0x1D2230
#define C_DISPLAY 0x11141C
#define C_TEXT 0xE6E9EF
#define C_DIM 0x8A92A6
#define C_KEY 0x2B3245
#define C_KEY_OP 0x3D5A99
#define C_KEY_EQ 0x4CA36A
#define C_KEY_FN 0x3A4257
#define C_PRESSED 0x56607A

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
static int pressed_r = -1, pressed_c = -1;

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
    snprintf(out, size, "%s%ld%s%s", sign, whole, fdigits[0] ? "." : "", fdigits);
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

static void draw(void) {
    canvas *cv = &win->pixels;
    fill_rect(cv, 0, 0, W, H, C_BG);
    fill_rect(cv, 0, 0, W, DISPLAY_H, C_DISPLAY);
    draw_text(cv, W - 10 - (int)strlen(history) * CHAR_WIDTH, 10, history, C_DIM);
    char shown[32];
    if (error) strcpy(shown, "Cannot divide by 0");
    else if (typing) strcpy(shown, entry);
    else show_number(acc, shown, sizeof(shown));
    int scale = (int)strlen(shown) * CHAR_WIDTH * 3 <= W - 20 ? 3 : (int)strlen(shown) * CHAR_WIDTH * 2 <= W - 20 ? 2 : 1;
    draw_text_scaled(cv, W - 10 - (int)strlen(shown) * CHAR_WIDTH * scale, DISPLAY_H - 12 - CHAR_HEIGHT * scale, shown, scale, C_TEXT);
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            int x, y, w, h;
            key_rect(r, c, &x, &y, &w, &h);
            const char *l = LABELS[r][c];
            unsigned color = c == COLS - 1 ? C_KEY_OP : r == 0 ? C_KEY_FN : C_KEY;
            if (l[0] == '=') color = C_KEY_EQ;
            if (r == pressed_r && c == pressed_c) color = C_PRESSED;
            fill_rect(cv, x, y, w, h, color);
            int s = strlen(l) == 1 ? 2 : 1;
            draw_text_scaled(cv, x + (w - (int)strlen(l) * CHAR_WIDTH * s) / 2, y + (h - CHAR_HEIGHT * s) / 2, l, s, C_TEXT);
        }
    gui_update(win, 0, 0, W, H);
}

static int key(int k) {
    if (k == 'q' || k == CTRL('Q')) return 0;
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
        printf("calc: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new(W, H, "Calculator");
    if (!win) return 1;
    draw();
    int buttons = 0;
    for (;;) {
        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) return 0;
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY) {
            if (!key(m.a)) break;
            draw();
        } else if (m.type == MSG_MOUSE) {
            int down = m.c & ~buttons, up = buttons & ~m.c;
            buttons = m.c;
            if (down & MOUSE_LEFT) {
                pressed_r = pressed_c = -1;
                for (int r = 0; r < ROWS; r++)
                    for (int c = 0; c < COLS; c++) {
                        int x, y, w, h;
                        key_rect(r, c, &x, &y, &w, &h);
                        if (m.a >= x && m.a < x + w && m.b >= y && m.b < y + h) pressed_r = r, pressed_c = c;
                    }
                draw();
            } else if (up & MOUSE_LEFT) {
                if (pressed_r >= 0) press(LABELS[pressed_r][pressed_c]);
                pressed_r = pressed_c = -1;
                draw();
            }
        }
    }
    gui_window_close(win);
    return 0;
}
