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
    ICON_LOCK, ICON_LOG_OUT, ICON_RESTART, ICON_HELP, ICON_INFO, ICON_WARNING, ICON_LOG, ICON_BUILT_IN
};

/* Draw an icon size x size pixels. */
void ui_icon(canvas *c, int x, int y, int size, int icon);

/* The icon of a program, by the command that starts it ("files /Pictures")
   or its file. A picture /Icons/NAME.png (NAME: the program's, without
   .exe) is used if there is one: that is how to give a program an icon, or
   change one. Its number is only good in this program. */
int ui_icon_for_command(const char *command);
/* The icon for a file, by its name's ending. */
int ui_icon_for_file(const char *path, int folder);
/* Look for the pictures in /Icons again. */
void ui_icons_forget(void);
