/* termtest - tests what the terminal makes of escape sequences: writes them
   to a screen that nobody sees and compares what is on it.
   Usage: termtest */
#include "rdx.h"
#include "../terminal/screen.c"

static int wrong;

/* The rows as text, | between them, without blanks at their ends. */
static const char *shown(const Screen *s, int history) {
    static char out[4000];
    int n = 0;
    for (i64 at = history ? first_line(s) : screen_line(s); at < end_line(s); at++) {
        const Row *row = line_at(s, at);
        int used = used_cells(row);
        for (int c = 0; c < used && n < 3900; c++)
            if (row->cells[c].ch != HALF) n += cell_text(&row->cells[c], out + n);
        out[n++] = '|';
    }
    while (n && out[n - 1] == '|') n--;
    out[n] = 0;
    return out;
}

static void same(const char *what, const char *is, const char *should) {
    if (!strcmp(is, should)) return;
    wrong++;
    printf("WRONG %s:\n  is     [%s]\n  should [%s]\n", what, is, should);
}

static Screen s;

static void on(int cols, int rows, const char *text) {
    if (s.cols) screen_free(&s);
    screen_init(&s, cols, rows);
    screen_put(&s, text, strlen(text));
}

static void more(const char *text) { screen_put(&s, text, strlen(text)); }

int main(void) {
    char text[200];
    static const struct { const char *what, *text, *should; } CASES[] = {
        {"lines", "one\ntwo\r\nthree", "one|two|three"},
        {"wrapping", "0123456789abc", "0123456789|abc"},
        {"no wrapping", "\x1b[?7l0123456789abc", "012345678c"},
        {"a full line, then a new one", "0123456789\nab", "0123456789|ab"},
        {"RDX: going back wipes", "abc\b\bX", "aX"},
        {"others: going back does not", "\x1b[?7700habc\b\bX", "aXc"},
        {"others: \\n only goes down", "\x1b[?7700hab\ncd", "ab|  cd"},
        {"tabs", "\x1b[?7700ha\tb", "a       b"},
        {"places", "\x1b[3;4Hx\x1b[1;1Hy\x1b[2Bz\x1b[Aw\x1b[5Gv\x1b[2dq", "y|  w vq| z x"},
        {"erase to the end", "abcdef\x1b[3D\x1b[K", "abc"},
        {"erase to the beginning", "abcdef\x1b[1;3H\x1b[1K", "   def"},
        {"erase below", "abc\ndef\nghi\x1b[2;2H\x1b[J", "abc|d"},
        {"insert and delete letters", "abcdef\x1b[1;2H\x1b[2@\x1b[1;7H\x1b[P", "a  bcdf"},
        {"insert mode", "abc\x1b[1;1H\x1b[4hXY\x1b[4lZ", "XYZbc"},
        {"insert a line", "a\nb\nc\x1b[2;1H\x1b[Lnew", "a|new|b|c"},
        {"delete a line", "a\nb\nc\x1b[2;1H\x1b[M", "a|c"},
        {"scrolling a part", "a\nb\nc\nd\x1b[2;3r\x1b[3;1H\nX\x1b[r", "a|c|X|d"},
        {"scrolling back a part", "a\nb\nc\nd\x1b[2;3r\x1b[2;1H\x1bMX", "a|X|b|d"},
        {"line drawing", "\x1b(0lqk\x1b(Bq", "\u250c\u2500\u2510q"},
        {"wide letters", "123456789\u4e2dx", "123456789|\u4e2dx"},
        {"half of a wide letter goes", "a\u4e2db\x1b[1;3HX", "a Xb"},
        {"accents", "e\u0301x", "e\u0301x"},
        {"again", "ab\x1b[3b", "abbbb"},
        {"the other screen", "one\x1b[?1049hfull\x1b[?1049l two", "one two"},
        {"saved place", "ab\x1b" "7\x1b[4;5Hz\x1b" "8c", "abc|||    z"},
        {"titles are not shown", "a\x1b]0;title\x07" "b\x1b]2;t\x1b\\c\x1bPq#1;2\x1b\\d", "abcd"},
        {"unknown ones are not shown", "a\x1b[>4;1mb\x1b[?2026hc\x1b[0 qd", "abcd"},
        {"cut off by another", "a\x1b[3\x1b[1mb", "ab"},
    };
    for (int i = 0; i < (int)(sizeof(CASES) / sizeof(CASES[0])); i++) {
        on(10, 4, CASES[i].text);
        same(CASES[i].what, shown(&s, 0), CASES[i].should);
    }

    on(10, 3, "\x1b[1;38;5;196;48;2;1;2;3mA\x1b[0;4:3;38:2::9:8:7mB\x1b[mC");
    const Cell *c = s.grid[0].cells;
    snprintf(text, sizeof(text), "%x %x %x %x %x %x", c[0].fg, c[0].bg, c[1].fg, c[1].bg, c[2].fg, c[2].bg);
    same("colours", text, "1ff0000 1010203 8090807 0 d0d4dc 0");
    on(10, 3, "ab\x1b[6n\x1b[c\x1b[5n");
    s.answer[s.answer_len] = 0;
    same("answers", s.answer, "\x1b[1;3R\x1b[?62;22c\x1b[0n");
    on(10, 3, "\x1b]0;my title\x07\x1b]7;file:///a%20b\x07\x1b]8;;http://x.y/\x07L");
    snprintf(text, sizeof(text), "%s,%s,%s", s.title, s.folder, s.link[(s.grid[0].cells[0].bg >> B_LINK) - 1]);
    same("title, folder, link", text, "my title,/a b,http://x.y/");

    /* Lines that went off the top, and other widths. */
    on(10, 3, "1\n2\n3\n4\n5");
    same("history", shown(&s, 1), "1|2|3|4|5");
    more("\x1b[3J");
    same("history forgotten", shown(&s, 1), "3|4|5");
    on(10, 3, "a long line of words\nend");
    screen_resize(&s, 25, 3);
    same("wider", shown(&s, 1), "a long line of words|end");
    screen_resize(&s, 6, 3);
    same("narrower", shown(&s, 1), "a long| line|of wor|ds|end");
    more("!");
    same("the cursor stayed", shown(&s, 1), "a long| line|of wor|ds|end!");
    screen_resize(&s, 40, 8);
    same("all of it again", shown(&s, 0), "a long line of words|end!");
    on(6, 3, "\u4e2d\u6587\u4e2d\u6587\u4e2d");
    screen_resize(&s, 5, 4);
    screen_resize(&s, 20, 4);
    same("wide letters in other widths", shown(&s, 1), "\u4e2d\u6587\u4e2d\u6587\u4e2d");
    on(10, 3, "");
    for (int i = 0; i < HISTORY + 500; i++) {
        snprintf(text, sizeof(text), "%d\n", i);
        more(text);
    }
    char is[60];
    snprintf(is, sizeof(is), "%d %d %c%c%c", s.history_count, (int)first_line(&s), line_at(&s, first_line(&s))->cells[0].ch, line_at(&s, first_line(&s))->cells[1].ch, line_at(&s, first_line(&s))->cells[2].ch);
    same("a full history", is, "10000 498 498");
    u64 began = uptime_ms();
    int mb = 0;
    static char lots[65536];
    for (int i = 0; i < (int)sizeof(lots); i++) lots[i] = i % 64 == 63 ? '\n' : (char)('a' + i % 26);
    on(80, 25, "");
    for (; uptime_ms() - began < 300; mb++)
        for (int i = 0; i < 16; i++) screen_put(&s, lots, sizeof(lots));
    printf("%d MB of text a second\n", (int)(mb * 1000 / (uptime_ms() - began)));
    screen_free(&s);
    printf(wrong ? "%d WRONG\n" : "terminal: all right\n", wrong);
    return wrong != 0;
}
