/* gui.h - windows on the RDX desktop.

   The desktop (desktop.exe) is the window server: it owns the screen, the
   keyboard and the mouse. A program that wants a window connects to it,
   asks for one, draws into the window's pixels (shared memory, so no
   copying through the kernel) and tells the desktop which part changed.
   The desktop sends back what happens to the window: keys while it has the
   focus, mouse clicks and drags inside it, and a request to close when its
   close button is clicked.

       if (gui_connect() < 0) { printf("start the desktop first\n"); return 1; }
       gui_window *w = gui_window_new(300, 200, "Hello");
       fill_rect(&w->pixels, 0, 0, 300, 200, 0xFFFFFF);
       draw_text(&w->pixels, 10, 10, "Hello, desktop", 0x000000);
       gui_update(w, 0, 0, 300, 200);
       gui_message m;
       while (gui_next(&m, -1) > 0 && m.type != MSG_CLOSE) { ... }

   Everything here is built on calls any program can make: local_connect,
   shared memory, poll. */
#pragma once
#include "rdx.h"

/* The name the desktop listens on. */
#define GUI_SERVICE "desktop"

/* Every message, each way, is exactly this 64-byte record. */
#define GUI_TEXT 104 /* (a message is 128 bytes then, and a full connection holds whole ones only: there
                         is room for one or for none, so nobody who asks first gets stuck half way) */
#define GUI_PIECE (GUI_TEXT - 1)
typedef struct {
    unsigned type;   /* MSG_... */
    unsigned window; /* which window it is about */
    int a, b, c, d;  /* numbers; what they mean depends on the type */
    char text[GUI_TEXT]; /* a title or a name, NUL-terminated */
} gui_message;

/* Program -> desktop */
#define MSG_CREATE 1  /* a = width, b = height, c = 1 if it may change size, text = title;
                         after a crash of the desktop: d = its number, text = its pixels' name */
#define MSG_UPDATE 2  /* a, b, c, d = x, y, width, height that changed */
#define MSG_TITLE 3   /* text = new title */
#define MSG_DESTROY 4 /* the window is no longer wanted */
#define MSG_SETTINGS 5 /* the desktop's settings (DESKTOP_SETTINGS) changed: read them again */
#define MSG_NOTIFY 6   /* a notification, in pieces of GUI_PIECE bytes: a = piece number, c = 1 on the last, text */
#define MSG_POWER 7    /* a = GUI_LOCK, GUI_LOG_OUT, GUI_RESTART or GUI_SHUT_DOWN */

/* The desktop's settings file, lines of name=value:
     background=N    the background picture, 0 to DESKTOP_BACKGROUNDS - 1
     name=TEXT       who uses it, on the start menu and the lock screen
     lock=SALT:HASH  the lock screen's password (see gui_lock_set)
     lock_after=N    lock the screen after N minutes with no input (0: never)
     accent, dark, glass, clear: the theme (theme.c) */
#define DESKTOP_SETTINGS home_path("desktop.cfg")
#define DESKTOP_BACKGROUNDS 7
#define DESKTOP_BACKGROUND_FIRST 6 /* the one used until another is chosen */
#define MSG_HOVER 8    /* send this window MSG_MOUSE while no button is held, too */
#define MSG_PROGRAM 9  /* a = its process, text = the program's name (sent once, by gui_connect): its windows share a taskbar button */
#define MSG_PROGRESS 10 /* a = how far this window's work is, 0 to 100 (-1: none), on its taskbar button */
/* Desktop -> program */
#define MSG_DRAG 11    /* the files in gui_drag_files are being dragged: a = how many, b = icon */
#define MSG_WANT_FILES 12 /* files may be dropped on this window; text = what that does ("Open here") */
#define MSG_SESSION 13 /* what the program has open, in pieces like MSG_NOTIFY */
#define MSG_UNSAVED 14 /* a = 1: this window has work that is not saved, 0: no more; 2: it has, and stays open; 3: something else: it wants to be in front */
#define MSG_CREATED 16 /* a = width, b = height, text = shared memory name */
#define MSG_KEY 17     /* a = key, exactly as getchar() would give it (or KEY_F1...); d = MOD_ bits held;
                          b = 1: the desktop asks to paste (a is Ctrl+V) */
#define MSG_MOUSE 18   /* a, b = x, y inside the window; c = buttons held (MOUSE_...); d = MOD_ bits held */
#define MSG_CLOSE 19   /* the close button was clicked */
#define MSG_FOCUS 20   /* a = 1 the window now has the keyboard, 0 it lost it */
#define MSG_RESIZED 21 /* a = width, b = height, text = its new pixels' name: call gui_resized, then draw it all */
#define MSG_THEME 23   /* other colours were chosen (ui.h, themes): draw everything again */
#define MSG_DROP 24    /* files were dropped at a, b (c = how many, d = MOD_ bits held): see gui_dropped_files */
#define MSG_BYE 25     /* (inside the library) the desktop is closing: not a crash, do not wait for it */
#define MSG_PING 26    /* (inside the library) is the program still there? The answer is MSG_PONG */
#define MSG_PONG 27
/* For games: program -> desktop */
#define MSG_WANT_KEYS 28 /* send this window MSG_RAWKEY too */
#define MSG_GRAB 30      /* a = 1: the mouse is for this window alone (MSG_MOVED), 0: no more */
#define MSG_FULL 32      /* a = 1: over the whole screen, 0: as before */
#define MSG_FRAME 33     /* the whole window has a new picture; MSG_SHOWN once it is on the screen */
/* ... and back */
#define MSG_RAWKEY 29    /* a key (a: its name, see EVENT_RAW) went down (b = 1) or up (b = 0); c = what it types */
#define MSG_MOVED 31     /* the mouse moved by a, b; c = buttons held */
#define MSG_SHOWN 34     /* (inside the library: gui_frame_ready) */
#define MSG_RECORD 35    /* a = 1: lend this program the picture of the screen, 0: no more. The answer: a, b = its
                            size, text = the shared memory (ScreenShare); a = 0: it is over, or cannot be */
#define MSG_ANSWER 36    /* to a notification (gui_ask): a = its number; b = 1 and up: that button, 100: text is what
                            was written, -1: put away without an answer */
#define MSG_CATCH 37     /* program -> desktop: a = 1: while this window has the keyboard, the desktop's own keys go to it, 0: no more */
#define MSG_POINTER 38   /* (gui_pointer) a, b, c, d = a part of the window; text[0] = the shape of the pointer over it */
#define MSG_WHEEL 22   /* a, b = x, y inside the window; c = steps the wheel turned (> 0: scroll down) */

/* The picture of the screen as the desktop draws it, for programs that
   record it. The pixels (0xRRGGBB, width of them in a row) are at SHARE_PIXELS. */
#define SHARE_ROWS 1024
#define SHARE_PIXELS 8192
typedef struct {
    int width, height;
    volatile int over;                          /* nothing new comes */
    volatile int pointer, pointer_x, pointer_y, pointer_size; /* 0: none is shown */
    volatile unsigned pointer_moves;
    volatile unsigned changed[SHARE_ROWS];      /* for each 16 rows: grows by one after they were drawn */
} ScreenShare;
int gui_record(int on);                         /* sends MSG_RECORD */

typedef struct gui_window {
    unsigned id;
    canvas pixels;       /* draw here, then gui_update */
    int width, height;
    char shm_name[40];
    /* (for having it again after the desktop crashed) */
    char title[GUI_TEXT], takes[40];
    int resizable, hover, unsaved, progress, keys, grab, full, frame_out;
    int pointer[5]; /* gui_pointer: x, y, width, height, shape */
    struct gui_window *next;
} gui_window;

/* Connect to the desktop. Returns the connection's descriptor (for poll),
   or -1 if the desktop is not running. Done once per program. */
int gui_connect(void);
/* The connection's descriptor, or -1. */
int gui_fd(void);

/* Programs that make their own windows say so, first thing in main:
       int main(void) { GUI_PROGRAM(); ... }
   This leaves a marker in the program file. gui_launch looks for it to
   decide how to start a program: one with the marker is started as it is;
   any other is a text program, and gets a terminal window of its own,
   titled "Terminal - name.exe". */
#define GUI_PROGRAM() gui_mark("RDX-GUI-PROGRAM")
void gui_mark(const char *marker);
/* Start a program (command line: name and arguments) the right way for
   it, as above. Returns its process ID (the terminal's, for a text
   program), or -1 if there is no such program. */
int gui_launch(const char *cmdline);
/* 1 if the named program is a graphical one, 0 if it is a text program,
   -1 if there is no such program. Found like the shell finds programs. */
int gui_is_graphical(const char *name);
/* A new window with a content area of this size. NULL if it failed. */
gui_window *gui_window_new(int width, int height, const char *title);
/* The same, for a window the person may resize and maximise. The program
   then gets MSG_RESIZED: it calls gui_resized(w, &m) (w->pixels, width
   and height change) and draws everything again. */
gui_window *gui_window_new_resizable(int width, int height, const char *title);
/* Take a window's new pixels after MSG_RESIZED. Returns 0, or -1 if they
   could not be had (the window keeps its old ones). */
int gui_resized(gui_window *w, const gui_message *m);
/* Show what has been drawn in this part of the window. */
void gui_update(gui_window *w, int x, int y, int width, int height);
void gui_set_title(gui_window *w, const char *title);
/* Ask for MSG_MOUSE when the pointer moves over the window with no button
   held, too (to light up what is under it); once with a, b = -1, -1 when
   it leaves. */
void gui_want_hover(gui_window *w);
/* The pointer's shape over one part of the window (one at a time: the next
   call moves it); elsewhere, and with POINT_ARROW, it is the arrow. Costs
   nothing if nothing changed, so it can be called with each drawing. */
enum { POINT_ARROW, POINT_TEXT, POINT_HAND, POINT_CROSS, POINT_MOVE, POINT_NO, POINT_ACROSS, POINT_UP_DOWN, POINT_KINDS };
void gui_pointer(gui_window *w, int x, int y, int width, int height, int shape);
/* For games. gui_want_keys: also get MSG_RAWKEY when a key goes down and up
   (MSG_KEY goes on coming; when MSG_FOCUS says the keyboard is gone, count
   every key as up). gui_grab: movement without end (MSG_MOVED) instead of
   MSG_MOUSE, and no pointer, while the window has the keyboard; always give
   the person a way to have it back. gui_full: over the whole screen (the
   window has to be resizable; MSG_RESIZED follows).
   gui_frame shows the whole window. Do not draw into it again before
   gui_frame_ready says 1, and no half-drawn picture is ever seen. */
void gui_want_keys(gui_window *w);
void gui_grab(gui_window *w, int on);
void gui_full(gui_window *w, int on);
void gui_frame(gui_window *w);
int gui_frame_ready(const gui_window *w);
/* Dragging files from window to window. The program a drag starts in calls
   gui_drag_files with their full paths, one to a line, while the button is
   down; outside its window it then gets MSG_MOUSE with a, b = -1, -1.
   Returns 0, or -1 if there are too many. A window that called
   gui_want_files gets MSG_DROP, and gui_dropped_files gives the paths, one
   to a line (malloc'd; NULL if there is no memory). `does` is shown at the
   pointer; "Move here" says "Copy here" while Ctrl is held. */
int gui_drag_files(gui_window *w, const char *paths, int icon);
void gui_want_files(gui_window *w, const char *does);
/* The next keys go to this window even if they are the desktop's own (for
   choosing shortcuts); say 0 as soon as they have come. */
void gui_catch_keys(gui_window *w, int on);
char *gui_dropped_files(void);
/* The first of them that is no folder, into out. 0, or -1. */
int gui_dropped_file(char *out, int max);
/* Say whether the window has work that is not saved: the desktop does not
   log out, restart or shut down over it. Cheap to call often. */
void gui_unsaved(gui_window *w, int on);
void gui_raise(gui_window *w); /* bring it to the front: it was started a second time */
void gui_stay(gui_window *w); /* asked to close, but the person said no: so do not shut down either */
/* Say what the program has open: what to start it with after a restart (a
   path or an address; gui_recent_add does this too). */
void gui_session(const char *what);
/* Tell the desktop its settings file changed. */
void gui_settings_changed(void);
/* Show on the window's taskbar button how far some long work is: 0 to 100,
   or -1 once it is over. */
void gui_progress(gui_window *w, int percent);
/* Note that this program opened or saved a file, for the lists of recent
   files: lines of "program /full/path", the last one first. */
#define RECENT_FILES home_path("recent.cfg")
void gui_recent_add(const char *path);

/* Ask the desktop to lock the screen, log out, restart or shut down (as
   its start menu does: windows are closed first). */
enum { GUI_LOCK, GUI_LOG_OUT, GUI_RESTART, GUI_SHUT_DOWN, GUI_START_MENU /* (only open that) */ };
void gui_power(int what);
/* One setting's value (NUL-terminated, at most max - 1 bytes): 0, or -1
   if it is not set. */
int gui_setting(const char *name, char *out, int max);
/* Change one setting, keeping the others (value NULL: remove it). 0, or
   -1 if the file could not be written. Then call gui_settings_changed. */
int gui_setting_set(const char *name, const char *value);

/* Several at once, with the file written once. */
int gui_settings_set(const char *const *names, const char *const *values, int count);

/* The lock screen's password. Only a salted hash is kept (the lock
   setting). gui_lock_set("") removes it (the lock screen then opens with
   a click). gui_lock_check is 1 for the right password (or when none is
   set), 0 for a wrong one. */
int gui_lock_set(const char *password);
int gui_lock_check(const char *password);
int gui_lock_has_password(void);

/* Open a file (a full path) in the program for its kind: programs (.exe)
   start, folders open in Files, pictures in the image viewer, web pages in
   the browser, anything else in the text editor. Returns like gui_launch. */
int gui_open(const char *path);
/* The same with a program of choice. */
int gui_open_with(const char *program, const char *path);
/* The programs that open files: name and what it is called, for i = 0, 1...
   NULL past the end. */
const char *gui_opener(int i, const char **label);
/* Which program opens files like this one from now on (NULL: as RDX comes),
   by the ending of the name. 0, or -1 (it has no ending, or could not be
   saved). gui_opens_with gives the one that was chosen, or -1. */
int gui_set_opener(const char *path, const char *program);
int gui_opens_with(const char *path, char *program, int max);

/* The desktop's icons: where each is, as "name column row" lines. The name
   is a program's command, or (starting with /) a file the person put on
   the desktop. */
#define DESKTOP_ICONS home_path("desktop-icons.cfg")
/* Put an icon for a file or folder (a full path) on the desktop. Returns
   0, 1 if it is there already, or -1 if it could not be added. */
int gui_desktop_add(const char *path);
int gui_desktop_put(const char *path); /* the same, without telling the desktop (it calls this itself) */

/* Show a notification in the corner of the desktop for a few seconds (up
   to GUI_NOTIFY_MAX bytes; a newline starts a new line). Works from any
   program while the desktop runs; -1 if it does not. */
#define GUI_NOTIFY_MAX 380
int gui_notify(const char *text);
/* The same with up to 3 buttons ("In 5 minutes|Stop"), and a line to write
   an answer in if `hint` is not NULL (it is shown as long as the line is
   empty). MSG_ANSWER with the number this gives (-1: no desktop) comes when
   something was chosen; after the program has ended nothing can be. */
int gui_ask(const char *text, const char *buttons, const char *hint);

/* The clipboard, shared by every program (a block of shared memory, so it
   works whether or not the desktop is running). Text only, up to
   GUI_CLIPBOARD_MAX bytes. set returns 0 (or -1); get returns the length
   copied into buf (NUL-terminated, at most max - 1). */
#define GUI_CLIPBOARD_MAX (256 * 1024 - 16)
int gui_clipboard_set(const char *text, int len);
int gui_clipboard_get(char *buf, int max);
/* A password: the clipboard's history leaves it alone. */
int gui_clipboard_set_secret(const char *text, int len);
int gui_clipboard_secret(void);
/* More than plain text: with the same text as simple HTML (NULL: none) for
   programs that know letters in bold, links and lists; */
int gui_clipboard_set_formatted(const char *text, int len, const char *html);
char *gui_clipboard_html(void); /* to be freed; NULL if there is none */
/* or a picture instead of a text. (get: 1, and a new canvas of its own.) */
int gui_clipboard_set_picture(const canvas *c, int x, int y, int w, int h);
int gui_clipboard_picture(canvas *out);
int gui_clipboard_has_picture(void);
/* Another number each time something is copied. */
unsigned gui_clipboard_serial(void);
/* Ask which file to open, or (saving) where to save: a window with the
   folders and files, as in every program. `path` (max bytes) holds the file
   there is now, or "" (then it starts where the last one was, or in
   /Documents), and gets the full path chosen. `kinds` are the endings of
   the files wanted, " .png .jpg" (a name to save without one of them gets
   the first), or NULL for all. A file that would be written over is asked
   about first. Returns 1, or 0 if the person gave up.
   The program waits meanwhile; `resized` is called when its own window
   `parent` got a new size (gui_resized is already done): draw it all.
   parent may be NULL. */
int gui_choose_file(gui_window *parent, void (*resized)(void), int saving, const char *kinds, char *path, int max);
/* The window to choose a colour in, beginning with *color (0xRRGGBB; with
   with_strength 0xAARRGGBB, AA 255 = solid). 1: *color is the new one; 0:
   given up. parent and resized as above. */
int gui_choose_color(gui_window *parent, void (*resized)(void), const char *title, unsigned *color, int with_strength);
/* A menu at (x, y) in the window, for a right click: waits until something
   is chosen and returns its number, or -1 if nothing was. The window must
   have asked for gui_want_hover. A NULL label is a line between items. */
typedef struct {
    const char *label;
    const char *keys; /* the keys that do the same, or NULL */
    int icon;         /* ICON_... (ui.h), or 0 */
    int off;          /* cannot be chosen now */
} gui_menu_item;
/* Have gui_next return 2 when one of these descriptors (up to 4; -1 for
   none) has something to read. Read it all then. */
void gui_also(const int *fds, int count);
#define GUI_ALSO 60 /* so many at most */
/* For a program that stands between the desktop and others (web/tabs.c).
   gui_server: connect to this name instead of the desktop (before anything
   else). gui_forward: send a message as it is. */
void gui_server(const char *name);
void gui_forward(const gui_message *m);
extern int gui_held; /* the mouse buttons that are down, by the last message */
int gui_menu(gui_window *w, int x, int y, const gui_menu_item *items, int count);
/* Have gui_next return this message again. */
void gui_put_back(const gui_message *m);
void gui_window_close(gui_window *w);
/* The next message from the desktop. Waits up to timeout_ms (-1: as long
   as it takes). Returns 1 with a message, 0 if the time ran out, -1 if the
   desktop has gone away. */
int gui_next(gui_message *m, int timeout_ms);
/* Like gui_next with timeout 0, but only from what has already arrived:
   use after poll() said the connection is readable. */
int gui_poll(gui_message *m);
/* 1 if a message is there already (nothing is read). */
int gui_waiting(void);
