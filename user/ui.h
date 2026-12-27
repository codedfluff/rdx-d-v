/* ui.h - what windows and the desktop are drawn with: smooth text, icons,
   rounded boxes and shadows. Everything is clipped to the canvas.

   Colours are 0xTTRRGGBB, where TT is how transparent it is (0: solid,
   255: nothing to see), so plain 0xRRGGBB colours are solid. */
#pragma once
#include "rdx.h"

/* ---- text: Liberation Sans (the 8x16 font without its files) ---- */

#define UI_SIZE 13 /* pixels: the usual size of text */

/* Draw UTF-8 text with the top of its line at y (at 13 pixels the line is 16
   high, like the 8x16 font's). Returns how wide it was. */
int ui_text(canvas *c, int x, int y, const char *text, int size, int bold, unsigned color);
int ui_text_width(const char *text, int size, int bold);
/* The same, cut short with "..." if it is wider than `room`. */
int ui_text_fit(canvas *c, int x, int y, int room, const char *text, int size, int bold, unsigned color);
/* How many bytes of the text fit in `room` pixels, broken at a space if
   there is one (for wrapping; at least 1, or 0 for an empty text). */
int ui_text_break(const char *text, int room, int size, int bold);

/* `len` characters of fixed width (Liberation Mono), each in a cell `cell`
   pixels wide and twice as high; 8 is the usual size, 6 to 24 work. */
void ui_mono(canvas *c, int x, int y, const char *text, int len, int cell, int bold, unsigned color);
void ui_mono_style(canvas *c, int x, int y, const char *text, int len, int cell, int bold, int italic, unsigned color);

/* How much larger than designed the person wants text: 0, 1 or 2 (the
   textsize setting; MSG_THEME says when it changes). All ui_text... do it by
   themselves, around the same middle; the sizes given stay the design's. */
int ui_text_size(void);

/* Text of a document, not of the program: just as large as said, its base
   line at y. style: PDFOUT_... (pdfout.h), or 3 for DejaVu Sans with its many
   signs; size: in 1/64 pixels. */
void ui_letters(canvas *c, int x, int y, const char *text, int len, int style, int size, unsigned color);

/* ---- shapes ---- */

/* A box with round corners (radius r, 0 for none), fading from one colour
   at the top to another at the bottom. */
void ui_box(canvas *c, int x, int y, int w, int h, int r, unsigned top, unsigned bottom);
/* Its outline, one pixel wide. */
void ui_frame(canvas *c, int x, int y, int w, int h, int r, unsigned color);
/* A soft shadow around a box (not under it), reaching `spread` pixels;
   `strength` of 255 right at its edge. */
void ui_shadow(canvas *c, int x, int y, int w, int h, int spread, int strength);
/* How much of the pixel (px, py) a w x h box with corners of radius r
   covers, 0 to 255. */
int ui_corner(int px, int py, int w, int h, int r);

/* ---- icons ---- */

enum {
    ICON_NONE, ICON_RDX, ICON_TERMINAL, ICON_FILES, ICON_BROWSER, ICON_EDITOR, ICON_PAINT, ICON_CALCULATOR, ICON_MINES,
    ICON_MONITOR, ICON_CONTROL, ICON_PROGRAM, ICON_CONSOLE, ICON_FOLDER, ICON_DOCUMENTS, ICON_PICTURES, ICON_MUSIC,
    ICON_DOWNLOADS, ICON_COMPUTER, ICON_TRASH, ICON_TRASH_FULL, ICON_FILE, ICON_TEXT, ICON_CODE, ICON_SCRIPT, ICON_PICTURE,
    ICON_WEB, ICON_SOUND, ICON_VIDEO, ICON_FONT, ICON_SETTINGS_FILE, ICON_CERTIFICATE, ICON_USER, ICON_SEARCH, ICON_POWER,
    ICON_LOCK, ICON_LOG_OUT, ICON_RESTART, ICON_HELP, ICON_INFO, ICON_WARNING, ICON_LOG,
    ICON_NETWORK, ICON_CHIP, ICON_USB, ICON_DISK, ICON_SCREEN, ICON_MOUSE, ICON_CLOCK, ICON_SPEAKER, ICON_CARDS, ICON_BLOCKS, ICON_DOOM, ICON_NOTES, ICON_CALENDAR, ICON_CONTACTS, ICON_PDF, ICON_MICROPHONE, ICON_TABLE, ICON_WRITER, ICON_CHESS, ICON_SNAKE, ICON_2048, ICON_FREECELL, ICON_PHOTOS, ICON_BUILT_IN
};

/* Draw an icon size x size pixels. */
void ui_icon(canvas *c, int x, int y, int size, int icon);
int ui_icon_add(const char *name, const void *png, size_t len); /* one's own; its number, 0 if it is no picture */

/* The icon of a program, by the command that starts it ("files /Pictures")
   or its file. A picture /Icons/NAME.png (NAME: the program's, without
   .exe) is used if there is one: that is how to give a program an icon, or
   change one. Its number is only good in this program. */
int ui_icon_for_command(const char *command);
/* The icon for a file, by its name's ending. */
int ui_icon_for_file(const char *path, int folder);
/* Look for the pictures in /Icons again. */
void ui_icons_forget(void);

/* ---- themes ----

   Draw in the design's colours, dark text on white with blue where
   something matters, through these: they give the colour to use in the
   theme the person chose (another accent colour, dark). When it changes,
   every window gets MSG_THEME (gui.h): draw it all again. */

/* For text, lines and what is behind them. */
unsigned ui_theme(unsigned design);
/* For a coloured thing with white on it: the accent colour, but no darker
   or lighter in the dark. */
unsigned ui_accent(unsigned design);
/* ui_box and ui_frame in the design's colours. */
void ui_surface(canvas *c, int x, int y, int w, int h, int r, unsigned top, unsigned bottom);
void ui_edge(canvas *c, int x, int y, int w, int h, int r, unsigned color);

#define UI_COLORS 9 /* the colours an accent (or the glass) can have: 0 is the design's blue */
const char *ui_color_name(int color);
unsigned ui_tint(unsigned design, int color); /* a blue as that colour, as bright as it was */
unsigned ui_shade(unsigned design);           /* a colour in the dark */
int ui_theme_accent(void);
int ui_theme_dark(void);
void ui_theme_read(void); /* the settings again (gui_next does it at MSG_THEME) */
/* Use a theme: lines of name=value. Settings that are not about looks are
   left out; what it does not name goes back to how RDX comes. 0, or -1. */
int ui_theme_apply(const char *text);
/* The themes that come with RDX. */
typedef struct {
    const char *name, *set; /* set: for ui_theme_apply */
    int background, accent, dark;
    unsigned top, bottom;   /* the background, roughly */
} ui_theme_set;
#define UI_THEME_COUNT 7
extern const ui_theme_set UI_THEMES[UI_THEME_COUNT];
/* A small screen that looks like one. */
void ui_theme_picture(canvas *c, int x, int y, int w, int h, const ui_theme_set *theme);
/* Write the one in use to a file. 0, or -1. */
int ui_theme_save(const char *path);

/* ---- controls, so that programs look alike ---- */

#define UI_INK ui_theme(0x1B2A3D)   /* text */
#define UI_FAINT ui_theme(0x66768C) /* less important text */
#define UI_RULE ui_theme(0xD3DCE7)  /* lines between things */
#define UI_BLUE ui_theme(0x1D5FA8)  /* titles, links, what is chosen (the accent colour) */
#define UI_PANEL ui_theme(0xF1F5FA) /* the background beside white lists */
#define UI_PAPER ui_theme(0xFFFFFF) /* the background of lists and text */

/* A light card with a shadow (9 pixels around it): menus and boxes. */
void ui_card(canvas *c, int x, int y, int w, int h);
/* Behind the item of a list that is chosen (strong) or pointed at. */
void ui_pick(canvas *c, int x, int y, int w, int h, int strong);
/* A button; `state` is made of these. */
enum { UI_LIT = 1, UI_OFF = 2, UI_DANGER = 4, UI_ON = 8 /* the chosen one of several */ };
void ui_button(canvas *c, int x, int y, int w, int h, const char *label, int state);
/* A box to tick (round: one choice of several), with its label. Returns how
   wide it is with the label, for finding clicks; it is 18 high. */
int ui_tick(canvas *c, int x, int y, const char *label, int on, int round, int state);
/* A slider `w` wide and 20 high, its knob at `at` of `all`. */
void ui_slider(canvas *c, int x, int y, int w, int at, int all, int state);
/* A bar showing `used` of `all`, in shades of `color`. */
void ui_meter(canvas *c, int x, int y, int w, int h, u64 used, u64 all, unsigned color);
/* A graph of percentages (`count` of them, oldest first), with a title and
   what it says now. */
void ui_graph(canvas *c, int x, int y, int w, int h, const int *history, int count, unsigned color, const char *title, const char *value);
/* Text over several lines, none wider than `room`, each 17 lower than the
   last. Returns the y below it. */
int ui_paragraph(canvas *c, int x, int y, int room, const char *text, int size, unsigned color);
/* The bar at the top of a window with tools on it. */
void ui_toolbar(canvas *c, int x, int y, int w, int h);
/* A box to type in: the text, and the caret at byte `caret` (-1: it does
   not have the keyboard). `hint` is shown while it is empty (or NULL). */
void ui_field(canvas *c, int x, int y, int w, int h, const char *text, int caret, const char *hint);
/* A scroll bar: `shown` of `all` things, from the first at `at`. */
void ui_scrollbar(canvas *c, int x, int y, int w, int h, int at, int shown, int all);
/* What something is, by the pointer at (x, y); more lines after '\n'. */
void ui_tip(canvas *c, int x, int y, const char *text);
