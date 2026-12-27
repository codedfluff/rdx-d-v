/* desktop - the RDX window server: windows, a taskbar, a start menu,
   desktop icons and the mouse pointer.

   It takes over the display (the text console comes back when it exits)
   and listens for programs on the local connection name "desktop" (see
   gui.h). Each window's pixels live in shared memory: the program draws,
   says which part changed, and the desktop copies it onto the screen
   together with the title bars, the taskbar and the pointer.

   Using it:
     * the RDX button or the Super key opens the start menu: programs, a
       search for anything, and Log out, Restart, Shut down (start.c); the
       icons on the left start programs with a double click;
     * the taskbar lists the open windows: a click brings one to the front,
       or hides it (minimises) if it is in front already (tasks.c); at its
       right end are the four desktops, the network, the volume and the
       clock (tray.c);
     * drag a window by its title bar, against an edge of the screen to
       fill that half; its buttons minimise, maximise and close it; windows
       that can change size do so by any edge (snap.c);
     * Print Screen saves a picture; Super and / lists the keys (shot.c);
     * it comes back by itself if it crashes, with the programs still open,
       and offers to end a program that does not answer (again.c);
     * with no window selected (click the background), keys work as
       shortcuts: t terminal, f files, b browser, e editor, p paint,
       c calculator, g mines, m monitor, s settings, q log out.

   Usage: desktop [--boot] [program...]    starts those programs once it is up
   --boot is how the shell starts it after startup.rc: it does nothing if
   the machine was started for the text console (/proc/boot says "text"),
   if there is no screen, or if a desktop is running already. */
#include "accounts.h"
#include "finder.h"
#include "keys.h"
#include "gui.h"
#include "oneline.h"
#include "png.h"
#include "ui.h"
#include "sums.h"
#include "image.h"
#include "photo.h"
#include "worldtime.h"
#include "fileops.h"
#include "package.h"
#include "tools.h"
#include "vault.h"

#define MAX_WINDOWS 32
#define MAX_CLIENTS 24
#define TITLE_H 26
#define BORDER 4
#define TASKBAR_H 40
#define WINDOW_SHADOW 12
#define GRIP 14

typedef struct {
    int used;
    unsigned id;
    int client;   /* which connection owns it */
    int x, y;     /* top left of the content area, on the screen */
    int w, h;     /* content size */
    int resizable;
    int hover; /* it wants to know where the pointer is with no button held */
    int point[4], point_shape; /* the pointer has this shape over this part (gui_pointer) */
    int minimized;
    int z;        /* (after a crash: how far in front it was) */
    int unsaved;  /* it has work that is not saved (MSG_UNSAVED) */
    int keys, grab, full, full_from, frame; /* (play.c) */
    int progress; /* how far its work is, plus 1 (MSG_PROGRESS); 0: none */
    int desk;    /* the desktop it is on */
    int snapped; /* the half or quarter of the screen it fills (ZONE_...) */
    int maximized, saved_x, saved_y, saved_w, saved_h; /* (where it was before) */
    int tile, tiled, floats, own[4]; /* (tiles.c) its place among the tiles; it has one now; it is not to; its own place and size */
    int above, corner, back[6]; /* (rules.c) over the others; small in the corner, and what it was before */
    unsigned generation; /* how many times its pixels were replaced (resizing) */
    char title[GUI_TEXT];
    char takes[40]; /* what dropping files on it does; "": it wants none */
    char shm[48];
    canvas content;
} Window;

typedef struct {
    int fd; /* -1: slot free */
    unsigned char buf[sizeof(gui_message)];
    int have;
    char program[32]; /* its name (MSG_PROGRAM), or "" */
    char session[3 * GUI_PIECE + 1]; /* what it has open (MSG_SESSION) */
    int pid;           /* its process, or 0 */
    u64 asked, asked_last, end_offered; /* when it was asked for a sign of life (again.c); 0: it is not being */
    int stuck, close_asked;
} Client;

static Window windows[MAX_WINDOWS];
static int order[MAX_WINDOWS]; /* window slots, bottom first */
static int window_count;
static int focused = -1;
static unsigned next_id = 1;

static Client clients[MAX_CLIENTS];

static display_info screen;
static canvas frame;     /* the whole screen, as it should look (minus the pointer) */
static canvas wallpaper; /* the background and the icons, drawn once */
static int pointer_x, pointer_y, buttons;
static int dragging = -1, drag_dx, drag_dy; /* window being moved by its title bar */
static int sizing = -1, size_w, size_h;     /* window being resized by its grip (the outline's size) */
static int mouse_target = -1;               /* window that got a button press, until release */
static int hovered = -1;                    /* window told that the pointer is on it (see MSG_HOVER) */
static int menu_open;                       /* the start menu is showing */
static int mods;                            /* MOD_ keys held */
#define DESKS 4
static int desk;                            /* the desktop being shown */
enum { ZONE_NONE, ZONE_LEFT, ZONE_RIGHT, ZONE_TOP_LEFT, ZONE_TOP_RIGHT, ZONE_BOTTOM_LEFT, ZONE_BOTTOM_RIGHT, ZONE_FULL,
       ZONE_THIRD_LEFT, ZONE_THIRD_MIDDLE, ZONE_THIRD_RIGHT, ZONE_TWO_LEFT, ZONE_TWO_RIGHT /* two thirds */ };
static int quit;                            /* 1 log out, 2 restart, 3 shut down */
static u64 last_click_ms;                   /* for double clicks */
static int last_click_x, last_click_y, last_click_what = -1;

/* The parts of the screen that need drawing again. Those that are close to
   each other are put together: a little more to draw, but only once. */
typedef struct {
    int x0, y0, x1, y1;
} Area;
#define MOST_AREAS 12
static Area dirty[MOST_AREAS + 1];
static int dirty_count, plain_drawing; /* (plain_drawing: the way it was before, to compare: measure.c) */

static i64 area_size(const Area *a) { return (i64)(a->x1 - a->x0) * (a->y1 - a->y0); }

static Area area_both(const Area *a, const Area *b) {
    Area c = {a->x0 < b->x0 ? a->x0 : b->x0, a->y0 < b->y0 ? a->y0 : b->y0, a->x1 > b->x1 ? a->x1 : b->x1, a->y1 > b->y1 ? a->y1 : b->y1};
    return c;
}

static void touched(int x, int y, int w, int h) {
    Area a = {x < 0 ? 0 : x, y < 0 ? 0 : y, x + w > screen.width ? screen.width : x + w, y + h > screen.height ? screen.height : y + h};
    if (a.x1 <= a.x0 || a.y1 <= a.y0) return;
    for (int i = 0; i < dirty_count; i++) {
        Area both = area_both(&a, &dirty[i]);
        i64 more = area_size(&both) - area_size(&a) - area_size(&dirty[i]);
        if (more > 6000 && !plain_drawing) continue;
        a = both; /* (it may touch others now) */
        dirty[i] = dirty[--dirty_count];
        i = -1;
    }
    dirty[dirty_count++] = a;
    if (dirty_count <= MOST_AREAS) return;
    int p = 0, q = 1; /* the two that cost least together */
    i64 least = -1;
    for (int i = 0; i < dirty_count; i++)
        for (int k = i + 1; k < dirty_count; k++) {
            Area both = area_both(&dirty[i], &dirty[k]);
            i64 more = area_size(&both) - area_size(&dirty[i]) - area_size(&dirty[k]);
            if (least < 0 || more < least) least = more < 0 ? 0 : more, p = i, q = k;
        }
    a = area_both(&dirty[p], &dirty[q]);
    dirty[q] = dirty[--dirty_count];
    dirty[p] = dirty[--dirty_count]; /* (q is after p: neither is moved into the other) */
    touched(a.x0, a.y0, a.x1 - a.x0, a.y1 - a.y0);
}

static int bar_first; /* the taskbar is at the top */
static void touch_taskbar(void) { touched(0, bar_first ? 0 : screen.height - TASKBAR_H, screen.width, TASKBAR_H); }

/* ---------------------------------------------------------------- programs */

/* What the start menu, the icons and the shortcut keys start. */
typedef struct {
    const char *label;
    const char *command;
    char key;          /* its shortcut, with no window selected; 0: none */
    int icon;          /* (see load_icons) */
    const char *about; /* what it is for, shown when the pointer rests on it */
} App;

static App APPS[] = {
    {"Web browser", "browser", 'b', ICON_BROWSER, "Look at web pages"},
    {"Files", "files", 'f', ICON_FILES, "Open, move and copy files and folders"},
    {"Terminal", "terminal", 't', ICON_TERMINAL, "Type commands to the shell"},
    {"Text editor", "notepad", 'e', ICON_EDITOR, "Write notes and programs"},
    {"Writer", "writer", 0, ICON_WRITER, "Letters and texts with pictures and tables; opens and saves .docx"},
    {"Spreadsheet", "sheet", 0, ICON_TABLE, "Tables that work things out, with charts; opens .xlsx and .csv"},
    {"Paint", "paint", 'p', ICON_PAINT, "Draw and change pictures: layers, brushes, shapes, text; opens and saves .ora, .png, .jpg"},
    {"Photos", "photos", 0, ICON_PHOTOS, "Your pictures by month, albums, crop and colours"},
    {"Calculator", "calc", 'c', ICON_CALCULATOR, "Work out sums"},
    {"Mines", "mines", 'g', ICON_MINES, "Find the mines without setting one off"},
    {"System monitor", "monitor", 'm', ICON_MONITOR, "What is running, and how much memory and processor it uses"},
    {"Control panel", "control", 's', ICON_CONTROL, "Settings for the screen, network, sound, time and more"},
    {"Trash", "files ~/Trash", 0, ICON_TRASH, "What was deleted; it can be put back"},
    {"Media player", "media", 'v', ICON_VIDEO, "Watch videos, and play single sound files"},
    {"Music", "music", 0, ICON_MUSIC, "Your music by song, album and artist, with playlists and an equalizer"},
    {"Sound recorder", "recorder", 0, ICON_MICROPHONE, "Record the microphone, or what the computer plays"},
    {"Clock", "clock", 'k', ICON_CLOCK, "Time in other cities, alarms, a timer and a stopwatch"},
    {"Solitaire", "solitaire", 'j', ICON_CARDS, "The card game: build the four suits from ace to king"},
    {"FreeCell", "freecell", 0, ICON_FREECELL, "The card game where every card is on the table; numbered deals"},
    {"Chess", "chess", 0, ICON_CHESS, "Against the computer in six strengths, or somebody beside you"},
    {"Snake", "snake", 0, ICON_SNAKE, "Eat, grow, and do not bite yourself"},
    {"2048", "2048", 0, ICON_2048, "Push the numbers together until there is a 2048"},
    {"Blocks", "blocks", 'o', ICON_BLOCKS, "Falling blocks: fill rows to clear them"},
    {"Notes", "notes", 'n', ICON_NOTES, "Write things down, tick them off, put them on the desktop"},
    {"Calendar", "calendar", 'd', ICON_CALENDAR, "What happens when, with reminders"},
    {"Contacts", "contacts", 0, ICON_CONTACTS, "People, their numbers, addresses and birthdays"},
    {"PDF viewer", "pdf", 0, ICON_PDF, "Read PDF files, find words in them and copy text"},
    {"Doom", "doom", 0, ICON_DOOM, "The game of 1993: play Freedoom, or your own DOOM.WAD"},
};
#define APP_COUNT (int)(sizeof(APPS) / sizeof(APPS[0]))

static void load_settings(void);
static void bar_set(int hides, int first);
static void bar_look(void);
static KeyChoice key_choice[KEY_CHOICES]; /* (read with the settings; see shot.c) */
static int key_choices;
static int catching = -1;                 /* the window that gets all keys while it is in front (keys.c) */
static unsigned catching_id;
static void tell_theme(void);
static void load_icons(void);
static void make_wallpaper(void);
static void lock_screen(void);
static void redraw(void);
static int locked_now(void);
static void shape_pointer(void);
static void tiles_settings(void); /* (tiles.c) */
static void usage_settings(void); /* (usage.c) */
static u64 focus_until;
static int backgrounds_differ(void); /* (slides.c) */
static int blanked;                   /* the screen is black until the next input */
static int overview_now(void);
/* (motion.c) */
static void motion_appear(int slot);
static void motion_away(int slot);
static void motion_back(int slot);
static void motion_close(int slot);
static void note_leave(void); /* (sticky.c) */
static void measure_size(const char *size); /* (measure.c) */
static void files_begin(int slot, int count, int icon); /* (drop.c) */
static void set_menu(int open);
static void close_panel(void);
static void close_popup(void);
static void hide_peek(void);
static void touch_peek(void);
static void load_pins(void);

/* Text programs get a terminal window of their own (see gui_launch). */
static void add_toast(const char *text);
static void leave_not(void);
static void set_grab(int slot, int on);
static void set_full(int slot, int on);
static void add_notice(const char *title, const char *text, int icon, const char *open);
static void hide_tip(void);
static void record_asked(int client, int on); /* (record.c) */

/* How often each of APPS was started from the desktop (kept in a file):
   the start menu has the most used first. */
#define USES_FILE home_path("desktop-uses.cfg")
static int app_uses[APP_COUNT];

static void count_use(const char *program) {
    char text[64 * APP_COUNT];
    size_t at = 0;
    int counted = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        if (!strcmp(APPS[i].command, program)) counted = ++app_uses[i];
        if (app_uses[i]) at += (size_t)snprintf(text + at, sizeof(text) - at, "%d %s\n", app_uses[i], APPS[i].command);
    }
    if (counted) file_write(USES_FILE, text, at);
}

static void load_uses(void) {
    char *text = read_all(USES_FILE, NULL);
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n'), *name = strchr(line, ' ');
        if (end) *end = 0;
        for (int i = 0; name && i < APP_COUNT; i++)
            if (!strcmp(APPS[i].command, name + 1)) app_uses[i] = atoi(line);
        line = end ? end + 1 : NULL;
    }
    free(text);
}

static char user_name[48]; /* on the start menu: the "name" setting, or the account's */
static int user_picture = -1; /* the account's (accounts.h) */

static void launch(const char *program) {
    if (gui_launch(program) < 0) {
        printf("desktop: cannot start %s\n", program);
        char text[96];
        snprintf(text, sizeof(text), "Could not start %s: %s", program, last_error());
        add_toast(text);
        return;
    }
    count_use(program);
}

/* ---------------------------------------------------------------- geometry */

/* Is a window on the screen now? */
static int shown(const Window *w) { return !w->minimized && w->desk == desk; }

/* Is a window over the whole screen in front? */
static int full_now(void) {
    for (int i = window_count - 1; i >= 0; i--)
        if (shown(&windows[order[i]])) return windows[order[i]].full;
    return 0;
}

/* The taskbar can hide by itself: then windows have the whole screen, and it
   comes over them while the pointer is at its edge or something of its
   own is open. */
static int bar_hides, bar_out, bar_icons; /* bar_icons: no titles on its buttons */
static u64 bar_until;                     /* it stays that long after the pointer has left */
/* Windows may be from here to there. */
static int work_top(void) { return full_now() || bar_hides || !bar_first ? 0 : TASKBAR_H; }
static int work_bottom(void) { return full_now() || bar_hides || bar_first ? screen.height : screen.height - TASKBAR_H; }
static int work_height(void) { return work_bottom() - work_top(); }
/* Is the taskbar there now, and is this on it? Where is it when it is there? */
static int bar_there(void) { return !full_now() && (!bar_hides || bar_out); }
static int on_bar(int y) { return bar_there() && (bar_first ? y < TASKBAR_H : y >= screen.height - TASKBAR_H); }
static int bar_place(void) { return bar_first ? (full_now() ? -TASKBAR_H : 0) : full_now() ? screen.height : screen.height - TASKBAR_H; }
/* As far down as nothing covers it; and the place for something that high
   which belongs to the taskbar. */
static int low_end(void) { return bar_there() && !bar_first ? screen.height - TASKBAR_H : screen.height; }
static int beside_bar(int high, int gap) { return bar_first ? bar_place() + TASKBAR_H + gap : bar_place() - high - gap; }

static void outer_rect(const Window *w, int *x, int *y, int *width, int *height) {
    if (w->full) {
        *x = w->x, *y = w->y, *width = w->w, *height = w->h;
        return;
    }
    *x = w->x - BORDER;
    *y = w->y - TITLE_H - BORDER;
    *width = w->w + 2 * BORDER;
    *height = w->h + TITLE_H + 2 * BORDER;
}

static void touch_window(const Window *w) {
    int x, y, width, height;
    outer_rect(w, &x, &y, &width, &height);
    touched(x - WINDOW_SHADOW, y - WINDOW_SHADOW, width + 2 * WINDOW_SHADOW, height + 2 * WINDOW_SHADOW);
}

static void touch_title(const Window *w) { touched(w->x - BORDER, w->y - TITLE_H - BORDER, w->w + 2 * BORDER, TITLE_H + BORDER); }

static int inside(int px, int py, int x, int y, int w, int h) { return px >= x && py >= y && px < x + w && py < y + h; }

/* The buttons at the right of a title bar, hanging from its top as on
   Windows 7: 0 close, 1 maximise, 2 minimise. */
static int title_button(const Window *w, int which, int *x, int *y, int *width, int *height) {
    static const int WIDTHS[] = {45, 27, 27};
    if (w->full) return 0;
    if (which == 1 && !w->resizable) return 0; /* (no maximise button: minimise moves over) */
    *width = WIDTHS[which];
    *height = 19;
    *x = w->x + w->w - 1 - WIDTHS[0];
    if (which) *x -= WIDTHS[1];
    if (which == 2 && w->resizable) *x -= WIDTHS[2];
    *y = w->y - TITLE_H - BORDER + 1;
    return 1;
}

/* How much of the title bar the title may fill. */
static int title_room(const Window *w) { return w->w - 30 - 12 - 45 - (w->resizable ? 54 : 27); }

static int on_grip(const Window *w, int px, int py) {
    return w->resizable && !w->maximized && inside(px, py, w->x + w->w - GRIP, w->y + w->h - GRIP, GRIP, GRIP);
}

/* Topmost visible window under a point, or -1. */
static int window_at(int px, int py) {
    for (int i = window_count - 1; i >= 0; i--) {
        const Window *w = &windows[order[i]];
        if (!shown(w)) continue;
        int x, y, width, height;
        outer_rect(w, &x, &y, &width, &height);
        if (inside(px, py, x, y, width, height)) return order[i];
    }
    return -1;
}

/* ---------------------------------------------------------------- talking to programs */

static void want_answer(int client, unsigned type, int held); /* (again.c) */
static void answered(int client);
static int window_again(int client, const gui_message *m);

static void send_to(int client, unsigned type, unsigned window, int a, int b, int c, const char *text) {
    if (client < 0 || clients[client].fd < 0) return;
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = type;
    m.window = window;
    m.a = a;
    m.b = b;
    m.c = c;
    if (type == MSG_KEY || type == MSG_MOUSE || type == MSG_WHEEL || type == MSG_DROP) m.d = mods;
    if (text) {
        snprintf(m.text, sizeof(m.text), "%s", text);
    }
    /* A program that has stopped reading must not stall the desktop: if
       its connection is full, the message is dropped. */
    pollfd p = {clients[client].fd, POLLOUT, 0};
    if (poll(&p, 1, 0) == 1 && (p.revents & POLLOUT)) fd_write(clients[client].fd, &m, sizeof(m));
    want_answer(client, type, c);
}

static int top_visible(void) {
    for (int i = window_count - 1; i >= 0; i--)
        if (shown(&windows[order[i]]) && !windows[order[i]].above) return order[i];
    for (int i = window_count - 1; i >= 0; i--) /* (what is always above comes to the front only if it is alone) */
        if (shown(&windows[order[i]])) return order[i];
    return -1;
}

static void set_focus(int slot) {
    if (slot == focused) return;
    if (focused >= 0 && windows[focused].used) {
        send_to(windows[focused].client, MSG_FOCUS, windows[focused].id, 0, 0, 0, NULL);
        touch_window(&windows[focused]);
    }
    focused = slot;
    proc_front(slot >= 0 && windows[slot].client >= 0 && clients[windows[slot].client].pid ? clients[windows[slot].client].pid : getpid());
    if (slot >= 0) {
        note_leave();
        send_to(windows[slot].client, MSG_FOCUS, windows[slot].id, 1, 0, 0, NULL);
        touch_window(&windows[slot]);
    }
    touch_taskbar();
}

/* Tiles are under the windows that float; some are above all others. */
static int layer_of(const Window *w) { return w->full ? 3 : w->above ? 2 : w->tiled && !w->maximized ? 0 : 1; }

static void raise_window(int slot) {
    int at = -1;
    for (int i = 0; i < window_count; i++) {
        if (order[i] == slot) at = i;
    }
    if (at < 0) return;
    int to = window_count - 1;
    while (to >= 0 && (order[to] == slot || layer_of(&windows[order[to]]) > layer_of(&windows[slot]))) to--;
    if (to < at) to++;
    for (int i = at; i < to; i++) order[i] = order[i + 1];
    for (int i = at; i > to; i--) order[i] = order[i - 1];
    order[to] = slot;
    windows[slot].desk = desk;
    int back = windows[slot].minimized;
    if (back) {
        windows[slot].minimized = 0;
        touch_taskbar();
    }
    touch_window(&windows[slot]);
    set_focus(slot);
    if (back) motion_back(slot);
}

static void minimize(int slot) {
    Window *w = &windows[slot];
    if (!w->minimized) motion_away(slot);
    touch_window(w);
    w->minimized = 1;
    if (dragging == slot) dragging = -1;
    if (sizing == slot) sizing = -1;
    if (mouse_target == slot) mouse_target = -1;
    if (hovered == slot) hovered = -1;
    if (focused == slot) {
        focused = -1;
        send_to(w->client, MSG_FOCUS, w->id, 0, 0, 0, NULL);
        int next = top_visible();
        if (next >= 0) set_focus(next);
    }
    touch_taskbar();
}

static void forget_popup_window(int slot);
static void layouts_forget(int slot); /* (layouts.c) */
static void offer_beside(int zone);
static void open_layouts(int slot);
static void session_place(int slot); /* (session.c) */
static void rule_place(int slot);    /* (rules.c) */
static int has_rule(int slot);

static void remove_window(int slot) {
    Window *w = &windows[slot];
    if (!w->used) return;
    forget_popup_window(slot);
    layouts_forget(slot);
    touch_peek(); /* (the pictures of its program's other windows move up) */
    motion_close(slot);
    touch_window(w);
    shm_close(w->content.pixels);
    shm_unlink(w->shm);
    w->used = 0;
    int j = 0;
    for (int i = 0; i < window_count; i++) {
        if (order[i] != slot) order[j++] = order[i];
    }
    window_count = j;
    touch_peek();
    if (dragging == slot) dragging = -1;
    if (sizing == slot) sizing = -1;
    if (mouse_target == slot) mouse_target = -1;
    if (hovered == slot) hovered = -1;
    if (focused == slot) {
        focused = -1;
        int next = top_visible();
        if (next >= 0) set_focus(next);
    }
    touch_taskbar();
}

static int find_window(int client, unsigned id) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].used && windows[i].id == id && windows[i].client == client) return i;
    }
    return -1;
}

static void number_to(char *out, unsigned v) {
    char digits[12];
    int n = 0;
    do digits[n++] = (char)('0' + v % 10);
    while (v /= 10);
    size_t at = strlen(out);
    while (n) out[at++] = digits[--n];
    out[at] = 0;
}

/* A shared memory name unique to this window and size. */
static void pixels_name(Window *w) {
    strcpy(w->shm, "desktop-window-");
    number_to(w->shm, w->id);
    if (w->generation) {
        strcat(w->shm, "-");
        number_to(w->shm, w->generation);
    }
}

static int clamp_w(int v) {
    int most = screen.width - 2 * BORDER;
    return v < 80 ? 80 : v > most ? most : v;
}

static int clamp_h(int v) {
    int most = work_height() - TITLE_H - 2 * BORDER;
    return v < 40 ? 40 : v > most ? most : v;
}

static void create_window(int client, const gui_message *m) {
    int slot = -1;
    for (int i = 0; i < MAX_WINDOWS && slot < 0; i++) {
        if (!windows[i].used) slot = i;
    }
    if (slot < 0) { send_to(client, MSG_CREATED, 0, 0, 0, 0, ""); return; } /* no room */
    Window *w = &windows[slot];
    memset(w, 0, sizeof(*w));
    w->id = next_id++;
    w->client = client;
    w->resizable = m->c & 1;
    w->desk = desk;
    w->w = m->a < 40 ? 40 : m->a > screen.width - 2 * BORDER ? screen.width - 2 * BORDER : m->a;
    w->h = m->b < 20 ? 20 : m->b > work_height() - TITLE_H - 2 * BORDER ? work_height() - TITLE_H - 2 * BORDER : m->b;
    memcpy(w->title, m->text, sizeof(w->title));
    w->title[GUI_PIECE] = 0;
    pixels_name(w);
    shm_unlink(w->shm); /* (one that a program of an earlier session left) */
    unsigned *pixels = shm_open(w->shm, (size_t)w->w * (size_t)w->h * 4);
    if (!pixels) { send_to(client, MSG_CREATED, 0, 0, 0, 0, ""); return; } /* no memory */
    w->content.pixels = pixels;
    w->content.width = w->content.stride = w->w;
    w->content.height = w->h;
    fill_rect(&w->content, 0, 0, w->w, w->h, UI_PAPER);
    /* Cascade new windows down and to the right, within the screen: the
       first place in the cascade where no other window's corner already is,
       so a new window never hides exactly behind or on top of another. */
    int low = !strcmp(clients[client].program, "run"); /* (the Run box: at the bottom left, where the start menu is) */
    w->x = BORDER + 8;
    w->y = bar_first ? work_top() + TITLE_H + BORDER + 8 : work_bottom() - w->h - BORDER - 8;
    for (int step = 0; step < 16 && !low; step++) {
        int x = 120 + (step % 8) * 32 + (step / 8) * 200, y = work_top() + 40 + (step % 8) * 28 + TITLE_H;
        if (x + w->w + BORDER > screen.width) x = screen.width - w->w - BORDER;
        if (y + w->h + BORDER > work_bottom()) y = work_bottom() - w->h - BORDER;
        if (x < BORDER) x = BORDER;
        if (y < work_top() + TITLE_H + BORDER) y = work_top() + TITLE_H + BORDER;
        int taken = 0;
        for (int i = 0; i < window_count && !taken; i++) {
            const Window *o = &windows[order[i]];
            if (shown(o) && !o->maximized && o->x - x < 16 && x - o->x < 16 && o->y - y < 16 && y - o->y < 16) taken = 1;
        }
        w->x = x;
        w->y = y;
        if (!taken) break;
    }
    w->used = 1;
    order[window_count++] = slot;
    send_to(client, MSG_CREATED, w->id, w->w, w->h, 0, w->shm);
    raise_window(slot);
    rule_place(slot);
    session_place(slot);
    motion_appear(slot);
}

/* Give a window new pixels of another size; the program is told
   (MSG_RESIZED) and draws into them. Until it does, they show what the old
   ones had, as far as it reaches. */
static void resize_window(int slot, int x, int y, int width, int height) {
    Window *w = &windows[slot];
    if (!w->full) {
        width = clamp_w(width);
        height = clamp_h(height);
    }
    touch_window(w);
    if (width != w->w || height != w->h) {
        char old_name[48];
        strcpy(old_name, w->shm);
        canvas old = w->content;
        w->generation++;
        pixels_name(w);
        shm_unlink(w->shm);
        unsigned *pixels = shm_open(w->shm, (size_t)width * (size_t)height * 4);
        if (!pixels) { /* no memory: it stays as it was */
            w->generation--;
            pixels_name(w);
            return;
        }
        canvas now = {pixels, width, height, width};
        fill_rect(&now, 0, 0, width, height, UI_PAPER);
        blit(&now, 0, 0, &old, 0, 0, old.width < width ? old.width : width, old.height < height ? old.height : height);
        shm_close(old.pixels);
        shm_unlink(old_name); /* (the program still has it until it takes the new one) */
        w->content = now;
        w->w = width;
        w->h = height;
        send_to(w->client, MSG_RESIZED, w->id, width, height, 0, w->shm);
    }
    w->x = x;
    w->y = y;
    touch_window(w);
}

#include "desktop/snap.c"
#include "desktop/look.c"

#include "desktop/notices.c"
#include "desktop/tiles.c"

static void handle_message(int client, const gui_message *m) {
    int slot = m->type == MSG_CREATE ? -1 : find_window(client, m->window);
    switch (m->type) {
    case MSG_CREATE:
        if (!m->d || !window_again(client, m)) create_window(client, m);
        break;
    case MSG_UPDATE:
        if (slot >= 0 && shown(&windows[slot])) touched(windows[slot].x + m->a, windows[slot].y + m->b, m->c, m->d);
        break;
    case MSG_PROGRAM:
        memcpy(clients[client].program, m->text, sizeof(clients[client].program));
        clients[client].program[sizeof(clients[client].program) - 1] = 0;
        clients[client].pid = m->a;
        break;
    case MSG_WANT_KEYS:
        if (slot >= 0) windows[slot].keys = 1;
        break;
    case MSG_GRAB:
        if (slot >= 0) set_grab(slot, m->a != 0);
        break;
    case MSG_FULL:
        if (slot >= 0) set_full(slot, m->a != 0);
        break;
    case MSG_RECORD:
        record_asked(client, m->a);
        break;
    case MSG_FRAME:
        if (slot < 0) break;
        windows[slot].frame = 1;
        if (shown(&windows[slot])) touched(windows[slot].x, windows[slot].y, windows[slot].w, windows[slot].h);
        break;
    case MSG_PONG:
        answered(client);
        break;
    case MSG_UNSAVED:
        if (slot >= 0 && m->a == 3) {
            raise_window(slot);
            break;
        }
        if (slot >= 0) windows[slot].unsaved = m->a != 0;
        if (slot >= 0 && m->a == 2) leave_not();
        break;
    case MSG_SESSION: {
        char *what = clients[client].session;
        if (m->a < 0 || m->a > 2 || (m->a && strlen(what) != (size_t)m->a * GUI_PIECE)) break;
        memcpy(what + m->a * GUI_PIECE, m->text, GUI_PIECE);
        what[m->a * GUI_PIECE + GUI_PIECE] = 0;
        break;
    }
    case MSG_PROGRESS:
        if (slot >= 0) {
            windows[slot].progress = m->a < 0 ? 0 : 1 + (m->a > 100 ? 100 : m->a);
            touch_taskbar();
        }
        break;
    case MSG_CATCH:
        if (slot >= 0 && m->a) catching = slot, catching_id = m->window;
        else if (slot == catching) catching = -1;
        break;
    case MSG_HOVER:
        if (slot >= 0) windows[slot].hover = 1;
        break;
    case MSG_POINTER:
        if (slot >= 0) {
            Window *w = &windows[slot];
            w->point[0] = m->a, w->point[1] = m->b, w->point[2] = m->c, w->point[3] = m->d;
            w->point_shape = m->text[0] > 0 && m->text[0] < POINT_KINDS ? m->text[0] : 0;
            shape_pointer();
        }
        break;
    case MSG_WANT_FILES:
        if (slot >= 0) {
            memcpy(windows[slot].takes, m->text, sizeof(windows[slot].takes));
            windows[slot].takes[39] = 0;
        }
        break;
    case MSG_DRAG:
        if (slot >= 0 && m->a > 0) files_begin(slot, m->a, m->b);
        break;
    case MSG_TITLE:
        if (slot >= 0) {
            memcpy(windows[slot].title, m->text, sizeof(windows[slot].title));
            windows[slot].title[GUI_PIECE] = 0;
            touch_window(&windows[slot]);
            touch_taskbar();
        }
        break;
    case MSG_DESTROY:
        if (slot >= 0) remove_window(slot);
        break;
    case MSG_NOTIFY:
        notify_piece(client, m);
        break;
    case MSG_SETTINGS:
        load_settings();
        tell_theme();
        load_icons();
        make_wallpaper();
        touched(0, 0, screen.width, screen.height);
        break;
    case MSG_POWER:
        if (m->a == GUI_LOCK) lock_screen();
        else if (m->a == GUI_START_MENU) set_menu(1);
        else if (m->a >= GUI_LOG_OUT && m->a <= GUI_SHUT_DOWN) quit = m->a; /* (1 log out, 2 restart, 3 shut down) */
        break;
    }
}

static void drop_client(int client) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].used && windows[i].client == client) remove_window(i);
    }
    close(clients[client].fd);
    clients[client].fd = -1;
    record_asked(client, 0);
    notices_without(client);
}

static void read_client(int client) {
    Client *c = &clients[client];
    i64 n = read(c->fd, c->buf + c->have, sizeof(c->buf) - (size_t)c->have);
    if (n == EINTR) return;
    if (n <= 0) {
        drop_client(client);
        return;
    }
    c->have += (int)n;
    if (c->have == (int)sizeof(c->buf)) {
        gui_message m;
        memcpy(&m, c->buf, sizeof(m));
        c->have = 0;
        handle_message(client, &m);
    }
}

/* ---------------------------------------------------------------- drawing */

static int icon_size = 48; /* 32, 48 or 64 (the icons setting) */
#define ICON_SIZE icon_size
#define ICON_CELL_W (icon_size + 48 + 10 * ui_text_size())
#define ICON_CELL_H (icon_size + 34)

/* The icons: the programs, then files and folders put on the desktop
   (with the "To desktop" button in Files). Each sits in a cell of a grid
   down the left side, unless it was dragged somewhere else; the places are
   kept in DESKTOP_ICONS as "name column row" lines (see gui.h). */
#define MAX_SHORTCUTS 32
#define MAX_ICONS (APP_COUNT + MAX_SHORTCUTS)
#define SHORTCUT_MAX 128
static char shortcut[MAX_SHORTCUTS][SHORTCUT_MAX]; /* full paths */
static int shortcut_count;
static int icon_col[MAX_ICONS], icon_row[MAX_ICONS];

static int icon_count(void) { return APP_COUNT + shortcut_count; }

static int icon_rows(void) {
    int per_column = (work_height() - 16) / ICON_CELL_H;
    return per_column < 1 ? 1 : per_column;
}

static int icon_cols(void) { return (screen.width - 12) / ICON_CELL_W; }

static void icon_cell(int i, int *x, int *y) {
    *x = 12 + icon_col[i] * ICON_CELL_W;
    *y = work_top() + 14 + icon_row[i] * ICON_CELL_H;
}

static int icon_in_cell(int col, int row) {
    for (int i = 0; i < icon_count(); i++)
        if (icon_col[i] == col && icon_row[i] == row) return i;
    return -1;
}

static int ends_with_any_case(const char *s, const char *tail) {
    size_t n = strlen(s), m = strlen(tail);
    if (n < m) return 0;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s[n - m + i]) != tail[i]) return 0;
    return 1;
}

/* An icon's name, and its picture. */
static const char *icon_label(int i) {
    if (i < APP_COUNT) return APPS[i].label;
    const char *path = shortcut[i - APP_COUNT], *name = strrchr(path, '/');
    return name && name[1] ? name + 1 : path;
}

static int icon_picture(int i) {
    if (i < APP_COUNT) return APPS[i].icon;
    const char *path = shortcut[i - APP_COUNT];
    return ui_icon_for_file(path, file_stat(path, NULL, NULL) == 1);
}

/* In its cell at (x, y) of a canvas. */
static void draw_icon(canvas *c, int i, int x, int y) {
    const char *label = icon_label(i);
    ui_icon(c, x + (ICON_CELL_W - ICON_SIZE) / 2, y + 2, ICON_SIZE, icon_picture(i));
    int w = text_w(label), room = ICON_CELL_W - 6;
    text_on_glass(c, x + (ICON_CELL_W - (w < room ? w : room)) / 2, y + ICON_SIZE + 7, room, label, UI_LIGHT);
}

/* The icon under the pointer, and the one clicked last, are lit up. */
static int icon_lit = -1, icon_chosen = -1;

static void touch_icon(int i) {
    if (i < 0 || i >= icon_count()) return;
    int x, y;
    icon_cell(i, &x, &y);
    touched(x, y - 2, ICON_CELL_W, ICON_CELL_H);
}

static void light_icon(int *which, int to) {
    if (*which == to) return;
    touch_icon(*which);
    *which = to;
    touch_icon(to);
}

static void draw_lit_icons(canvas *v, int ox, int oy) {
    for (int k = 0; k < 2; k++) {
        int i = k ? icon_lit : icon_chosen, x, y;
        if (i < 0 || i >= icon_count() || (k && i == icon_chosen)) continue;
        icon_cell(i, &x, &y);
        ui_box(v, x + 1 + ox, y - 2 + oy, ICON_CELL_W - 2, ICON_CELL_H - 4, 4, k ? 0xD8FFFFFF : 0xC0CFE6FF, k ? 0xE8FFFFFF : 0xD0CFE6FF);
        ui_frame(v, x + 1 + ox, y - 2 + oy, ICON_CELL_W - 2, ICON_CELL_H - 4, 4, 0x90FFFFFF);
    }
}

static void open_icon(int i) {
    if (i < APP_COUNT) {
        launch(APPS[i].command);
    } else if (gui_open(shortcut[i - APP_COUNT]) < 0) {
        char text[GUI_NOTIFY_MAX];
        snprintf(text, sizeof(text), "Could not open %s", shortcut[i - APP_COUNT]);
        add_toast(text);
    }
}

static void save_icons(void) {
    static char text[MAX_ICONS * (SHORTCUT_MAX + 24)];
    int n = 0;
    for (int i = 0; i < icon_count(); i++)
        n += snprintf(text + n, sizeof(text) - (size_t)n, "%s %d %d\n", i < APP_COUNT ? APPS[i].command : shortcut[i - APP_COUNT],
                      icon_col[i], icon_row[i]);
    file_write(DESKTOP_ICONS, text, (size_t)n);
}

static int cell_free(int col, int row) {
    return col >= 0 && row >= 0 && col < icon_cols() && row < icon_rows() && icon_in_cell(col, row) < 0;
}

/* Put an icon in the first empty cell, going down each column in turn. */
static void place_anywhere(int i) {
    for (int col = 0; col < icon_cols(); col++)
        for (int row = 0; row < icon_rows(); row++)
            if (cell_free(col, row)) {
                icon_col[i] = col;
                icon_row[i] = row;
                return;
            }
    icon_col[i] = icon_row[i] = 0; /* (the screen is full of icons: share a cell) */
}

static void load_icons(void) {
    ui_icons_forget(); /* (the pictures in /Icons may be other ones now) */
    for (int i = 0; i < APP_COUNT; i++) {
        int found = strchr(APPS[i].command, ' ') ? 0 : ui_icon_for_command(APPS[i].command);
        if (found) APPS[i].icon = found;
    }
    shortcut_count = 0;
    for (int i = 0; i < MAX_ICONS; i++) icon_col[i] = icon_row[i] = -1;
    int newcomers = 0;
    size_t len = 0;
    char *text = read_all(DESKTOP_ICONS, &len);
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        /* "name column row": the place is the last two words. */
        char *b = strrchr(line, ' ');
        if (b) *b = 0;
        char *a = b ? strrchr(line, ' ') : NULL;
        if (a) {
            *a = 0;
            int col = atoi(a + 1), row = atoi(b + 1), i = -1;
            if (line[0] == '/') {
                int seen = 0;
                for (int k = 0; k < shortcut_count; k++) seen |= strcmp(shortcut[k], line) == 0;
                if (!seen && shortcut_count < MAX_SHORTCUTS && strlen(line) < SHORTCUT_MAX) {
                    strcpy(shortcut[shortcut_count], line);
                    i = APP_COUNT + shortcut_count++;
                }
            } else {
                for (int k = 0; k < APP_COUNT; k++)
                    if (strcmp(APPS[k].command, line) == 0 && icon_col[k] < 0) i = k;
            }
            if (i >= 0 && cell_free(col, row)) {
                icon_col[i] = col;
                icon_row[i] = row;
            } else if (i >= APP_COUNT) {
                newcomers = 1;
            }
        }
        if (!end) break;
        line = end + 1;
    }
    free(text);
    /* Programs with no place yet go down the left side, in order. */
    for (int i = 0; i < APP_COUNT; i++) {
        if (icon_col[i] >= 0) continue;
        if (cell_free(i / icon_rows(), i % icon_rows())) {
            icon_col[i] = i / icon_rows();
            icon_row[i] = i % icon_rows();
        } else {
            place_anywhere(i);
        }
    }
    for (int i = APP_COUNT; i < icon_count(); i++)
        if (icon_col[i] < 0) place_anywhere(i);
    if (newcomers) save_icons(); /* (where the new ones went) */
}

/* Take a file's icon off the desktop (the file stays). */
static void remove_shortcut(int i) {
    if (i < APP_COUNT || i >= icon_count()) return;
    int k = i - APP_COUNT;
    memmove(shortcut[k], shortcut[k + 1], (size_t)(shortcut_count - k - 1) * SHORTCUT_MAX);
    memmove(&icon_col[i], &icon_col[i + 1], (size_t)(icon_count() - i - 1) * sizeof(int));
    memmove(&icon_row[i], &icon_row[i + 1], (size_t)(icon_count() - i - 1) * sizeof(int));
    shortcut_count--;
    save_icons();
    make_wallpaper();
    touched(0, 0, screen.width, screen.height);
}

static int icon_at(int px, int py) {
    for (int i = 0; i < icon_count(); i++) {
        int x, y;
        icon_cell(i, &x, &y);
        if (inside(px, py, x, y, ICON_CELL_W, ICON_CELL_H - 6)) return i;
    }
    return -1;
}


static int lock_after; /* minutes with no input before the screen locks; 0: never */
static int clock24 = 1;          /* the clock: 24-hour, or 12-hour with am/pm */
static int double_click_ms = 450; /* how quick two clicks must be to count as a double click */
static int wheel_speed = 1;      /* the wheel's steps are multiplied by this */
static int blank_after;          /* minutes with no input before the screen goes black; 0: never */

/* The time where the person is, as the clock shows it: "14:02:11" or
   "2:02:11 pm" (with seconds), or "14:02" / "2:02 pm" (without). */
static void clock_text(char *out, int size, int seconds) {
    char now[20];
    format_time(local_time(), now);
    int hour = atoi(now + 11), minute = atoi(now + 14), second = atoi(now + 17);
    if (clock24) {
        if (seconds) snprintf(out, (size_t)size, "%02d:%02d:%02d", hour, minute, second);
        else snprintf(out, (size_t)size, "%02d:%02d", hour, minute);
    } else {
        int h = hour % 12 ? hour % 12 : 12;
        if (seconds) snprintf(out, (size_t)size, "%d:%02d:%02d %s", h, minute, second, hour < 12 ? "am" : "pm");
        else snprintf(out, (size_t)size, "%d:%02d %s", h, minute, hour < 12 ? "am" : "pm");
    }
}

static int motion_on, zoom, pointer_size, pointer_colour;
static void set_zoom(int percent);
static void zoom_step(int way);
static void gadgets_load(void);
static int living; /* the background moves (living.c) */
static int night; /* night light: 1 on, 2 in the evenings */

static void load_settings(void) {
    char text[512];
    ui_theme_read();
    key_choices = keys_load(key_choice);
    glass_color = gui_setting("glass", text, sizeof(text)) == 0 ? atoi(text) : ui_theme_accent();
    glass_clear = gui_setting("clear", text, sizeof(text)) == 0 ? atoi(text) : 50;
    if (glass_clear < 0 || glass_clear > 100) glass_clear = 50;
    if (gui_setting("wallpaper", text, sizeof(text)) != 0) text[0] = 0;
    text[sizeof(own_path) - 1] = 0;
    strcpy(own_path, text);
    living = gui_setting("living", text, sizeof(text)) == 0 ? atoi(text) : 0;
    if (living < 0 || living > 3) living = 0;
    if (!living) light_at = 0;
    slides_settings();
    tiles_settings();
    usage_settings();
    load_pins();
    bar_icons = gui_setting("taskbar_icons", text, sizeof(text)) == 0 && atoi(text);
    int hides = gui_setting("taskbar_hides", text, sizeof(text)) == 0 && atoi(text);
    bar_set(hides, gui_setting("taskbar_top", text, sizeof(text)) == 0 && atoi(text));
    night = gui_setting("night", text, sizeof(text)) == 0 ? atoi(text) : 0;
    sounds_on = gui_setting("sounds", text, sizeof(text)) == 0 ? atoi(text) : 1;
    motion_on = gui_setting("motion", text, sizeof(text)) == 0 ? atoi(text) : 1;
    gadgets_load();
    int size = gui_setting("icons", text, sizeof(text)) == 0 ? atoi(text) : 48;
    icon_size = size == 32 || size == 64 ? size : 48;
    size = gui_setting("pointer_size", text, sizeof(text)) == 0 ? atoi(text) : 1;
    pointer_size = size < 1 || size > 3 ? 1 : size;
    pointer_colour = gui_setting("pointer_colour", text, sizeof(text)) == 0 ? atoi(text) : 0;
    static int zoom_was; /* (the keys change it too, without the setting) */
    size = gui_setting("zoom", text, sizeof(text)) == 0 ? atoi(text) : 100;
    if (size != zoom_was) set_zoom(size);
    zoom_was = size;
    quiet = gui_setting("quiet", text, sizeof(text)) == 0 ? atoi(text) : 0;
    background = DESKTOP_BACKGROUND_FIRST;
    lock_after = 0;
    if (gui_setting("background", text, sizeof(text)) == 0) background = atoi(text);
    if (background < 0 || background >= DESKTOP_BACKGROUNDS) background = DESKTOP_BACKGROUND_FIRST;
    if (gui_setting("lock_after", text, sizeof(text)) == 0) lock_after = atoi(text);
    if (lock_after < 0) lock_after = 0;
    if (gui_setting("name", text, sizeof(text)) != 0 || !text[0]) strcpy(text, "RDX user");
    text[sizeof(user_name) - 1] = 0;
    strcpy(user_name, text);
    account me;
    if (user_id() && account_of(user_id(), &me) == 0) strcpy(user_name, me.full), user_picture = me.picture;
    clock24 = gui_setting("clock24", text, sizeof(text)) == 0 ? atoi(text) != 0 : 1;
    double_click_ms = gui_setting("double_click_ms", text, sizeof(text)) == 0 ? atoi(text) : 450;
    if (double_click_ms < 150 || double_click_ms > 1500) double_click_ms = 450;
    wheel_speed = gui_setting("wheel_speed", text, sizeof(text)) == 0 ? atoi(text) : 1;
    blank_after = gui_setting("blank_after", text, sizeof(text)) == 0 ? atoi(text) : 0;
    if (blank_after < 0) blank_after = 0;
    if (wheel_speed < 1 || wheel_speed > 5) wheel_speed = 1;
}

/* Every window draws itself again, in the colours there are now. */
static void tell_theme(void) {
    static int told_dark = -1, told_accent, told_text;
    if (told_dark == ui_theme_dark() && told_accent == ui_theme_accent() && told_text == ui_text_size()) return;
    told_dark = ui_theme_dark();
    told_accent = ui_theme_accent();
    told_text = ui_text_size();
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used) send_to(windows[i].client, MSG_THEME, windows[i].id, 0, 0, 0, NULL);
}

static void theme_changed(void) {
    load_settings();
    tell_theme();
    touched(0, 0, screen.width, screen.height);
}

static void living_over(canvas *c, float t);
static void paint_wallpaper(int with_glass) {
    if (!wallpaper.pixels) wallpaper = canvas_new(screen.width, screen.height);
    if (!wallpaper.pixels) return;
    make_background(&wallpaper, with_glass);
    living_over(&wallpaper, light_at);
    int size = screen.height / 5;
    if (!own_picture.pixels) ui_icon(&wallpaper, (screen.width - size) / 2, work_top() + (work_height() - size) / 2 - 10, size, ICON_RDX);
    for (int i = 0; i < icon_count(); i++) {
        int x, y;
        icon_cell(i, &x, &y);
        draw_icon(&wallpaper, i, x, y);
    }
}
static void make_wallpaper(void) { paint_wallpaper(1); }
static void draw_wallpaper(float t) { light_at = t, paint_wallpaper(0); } /* (living.c: only what moves) */

static void draw_button_glyph(canvas *v, int x, int y, int size, int which, unsigned color) {
    int m = size / 4;
    if (which == 0) { /* x */
        for (int i = 0; i < size - 2 * m; i++) {
            fill_rect(v, x + m + i, y + m + i, 2, 2, color);
            fill_rect(v, x + size - m - 2 - i, y + m + i, 2, 2, color);
        }
    } else if (which == 1) { /* a box */
        fill_rect(v, x + m, y + m, size - 2 * m, 2, color);
        fill_rect(v, x + m, y + size - m - 1, size - 2 * m, 1, color);
        fill_rect(v, x + m, y + m, 1, size - 2 * m, color);
        fill_rect(v, x + size - m - 1, y + m, 1, size - 2 * m, color);
    } else { /* a line */
        fill_rect(v, x + m, y + size - m - 2, size - 2 * m, 2, color);
    }
}

static int window_icon(const Window *w); /* (tasks.c) */
static int popup_open;

/* Part of a canvas, to draw only in there: (*ox, *oy) then take screen
   coordinates to it. */
static canvas part_of(const canvas *v, int x, int y, int w, int h, int *ox, int *oy) {
    int x0 = x + *ox < 0 ? 0 : x + *ox, y0 = y + *oy < 0 ? 0 : y + *oy, x1 = x + w + *ox, y1 = y + h + *oy;
    if (x1 > v->width) x1 = v->width;
    if (y1 > v->height) y1 = v->height;
    canvas out = {v->pixels, 0, 0, v->stride};
    if (x1 <= x0 || y1 <= y0) return out;
    out.pixels = v->pixels + (size_t)y0 * (size_t)v->stride + x0;
    out.width = x1 - x0;
    out.height = y1 - y0;
    *ox -= x0;
    *oy -= y0;
    return out;
}

static void draw_window(canvas *v, const Window *w, int ox, int oy) {
    int x, y, width, height;
    outer_rect(w, &x, &y, &width, &height);
    if (x + width + WINDOW_SHADOW + ox < 0 || y + height + WINDOW_SHADOW + oy < 0 || x - WINDOW_SHADOW + ox > v->width || y - WINDOW_SHADOW + oy > v->height) return;
    if (w->full) {
        blit(v, w->x + ox, w->y + oy, &w->content, 0, 0, w->w, w->h);
        return;
    }
    int active = focused == (int)(w - windows), alone = !w->maximized && !w->snapped, r = alone ? 7 : 0;
    if (alone) ui_shadow(v, x + ox, y + oy, width, height, active ? WINDOW_SHADOW : 7, active ? 130 : 80);
    /* The glass: the title bar and the three other sides. */
    unsigned top = active ? 0x58B4D4F5 : 0x40CBD8E6, bottom = active ? 0x7088B2DE : 0x58B5C6D9;
    const int SIDES[4][4] = {{x, y, width, TITLE_H + BORDER}, {x, w->y, BORDER, w->h}, {w->x + w->w, w->y, BORDER, w->h}, {x, w->y + w->h, width, BORDER}};
    for (int i = 0; i < 4; i++) {
        int px = ox, py = oy;
        canvas part = part_of(v, SIDES[i][0], SIDES[i][1], SIDES[i][2], SIDES[i][3], &px, &py);
        if (part.width) draw_glass(&part, x, y, width, height, px, py, r, ROUND_TOP | ROUND_BOTTOM, top, bottom);
    }
    ui_box(v, x + 1 + ox, y + 1 + oy, width - 2, TITLE_H / 2, r ? r - 1 : 0, gloss(0x70FFFFFF), gloss(0xD0FFFFFF));
    ui_frame(v, x + ox, y + oy, width, height, r, active ? 0x20132A45 : 0x505A6E86);
    ui_frame(v, x + 1 + ox, y + 1 + oy, width - 2, height - 2, r ? r - 1 : 0, gloss(0x60FFFFFF));
    draw_rect(v, w->x - 1 + ox, w->y - 1 + oy, w->w + 2, w->h + 2, ui_theme(active ? 0x5F83AC : 0x93A5BA));
    /* Its icon and title, with some white behind to read it by. */
    int ty = w->y - TITLE_H + (TITLE_H - 16) / 2 - 1 + oy, room = title_room(w), stuck = clients[w->client].stuck;
    char name[64];
    snprintf(name, sizeof(name), stuck ? "%s (Not responding)" : "%s", w->title);
    ui_icon(v, w->x + 3 + ox, ty, 16, window_icon(w));
    if (room > 20) {
        if (glass_clear > 50) { /* (clearer glass: more behind the title) */
            int tw = ui_text_width(name, UI_SIZE, 0);
            for (int k = 0; k < 3; k++)
                ui_box(v, w->x + 21 + k + ox, ty - 1 + k, (tw < room ? tw : room) + 8 - 2 * k, 18 - 2 * k, 7 - k, ui_theme((unsigned)(280 - glass_clear) << 24 | 0xFFFFFF), ui_theme((unsigned)(280 - glass_clear) << 24 | 0xFFFFFF));
        }
        for (int k = 0; k < 4; k++)
            ui_text_fit(v, w->x + 25 + (k == 0) - (k == 1) + ox, ty + (k == 2) - (k == 3), room, name, UI_SIZE, 0, ui_theme(0x90FFFFFF));
        ui_text_fit(v, w->x + 25 + ox, ty, room, name, UI_SIZE, 0, ui_theme(active ? 0x0B1E36 : 0x4C5D73));
    }
    for (int b = 2; b >= 0; b--) {
        int bx, by, bw, bh;
        if (!title_button(w, b, &bx, &by, &bw, &bh)) continue;
        int over = inside(pointer_x, pointer_y, bx, by, bw, bh) && window_at(pointer_x, pointer_y) == (int)(w - windows);
        unsigned from = b == 0 ? (over ? 0xF7A08C : active ? 0xE08A78 : ui_theme(0x60C8D4E2)) : over ? ui_accent(0xD6EEFC) : ui_theme(0x60DCE8F5);
        unsigned to = b == 0 ? (over ? 0xD8301A : active ? 0xB03320 : ui_theme(0x60A3B5CA)) : over ? ui_accent(0x5FB2E6) : ui_theme(0x608FAECF);
        int px = ox, py = oy;
        canvas part = part_of(v, bx, by, bw, bh, &px, &py); /* (round at the bottom only) */
        if (!part.width) continue;
        int left = b == 2 || (b == 1 && 0), corner = b == 0 || left ? 4 : 0;
        ui_box(&part, bx + px - (left ? 0 : b == 0 ? 8 : 0), by - 8 + py, bw + (b == 0 ? 8 : left ? 8 : 0), bh + 8, corner, from, to);
        ui_frame(&part, bx + px - (left ? 0 : b == 0 ? 8 : 0), by - 8 + py, bw + (b == 0 ? 8 : left ? 8 : 0), bh + 8, corner, 0x40203A5C);
        ui_box(&part, bx + px, by + py, 1, bh - (b == 2 ? 4 : 0), 0, 0x60203A5C, 0x60203A5C);
        ui_box(&part, bx + 1 + px, by + py, bw - 2, bh / 2 - 1, 0, gloss(0x90FFFFFF), gloss(0xC0FFFFFF));
        draw_button_glyph(v, bx + (bw - 17) / 2 + 1 + ox, by + 2 + oy, 17, b, 0x40506A);
        draw_button_glyph(v, bx + (bw - 17) / 2 + ox, by + 1 + oy, 17, b, 0xFFFFFF);
    }
    blit(v, w->x + ox, w->y + oy, &w->content, 0, 0, w->w, w->h);
    if (stuck) ui_box(v, w->x + ox, w->y + oy, w->w, w->h, 0, 0x60FFFFFF, 0x60FFFFFF); /* (what is there may be old) */
    if (w->resizable && !w->maximized) { /* the grip: three short diagonals */
        int gx = w->x + w->w - GRIP + ox, gy = w->y + w->h - GRIP + oy;
        for (int k = 0; k < 3; k++)
            for (int i = 0; i <= 4 + k * 4; i++) fill_rect(v, gx + GRIP - 2 - i, gy + GRIP - 6 - k * 4 + i, 1, 1, 0x8A92A6);
    }
}

#include "desktop/tray.c"
#include "desktop/tasks.c"
#include "desktop/rules.c"
#include "desktop/motion.c"
#include "desktop/sticky.c"
#include "desktop/gadgets.c"
#include "desktop/answers.c"
#include "desktop/start.c"

/* ---------------------------------------------------------------- right-click menus */

/* What a popup item does: start an app (ACT_APP + its index), or one of these. */
enum { ACT_NONE, ACT_WALLPAPER, ACT_RESTORE, ACT_MINIMIZE, ACT_MAXIMIZE, ACT_CLOSE, ACT_SHOW_DESKTOP, ACT_OPEN_ICON, ACT_REMOVE_ICON, ACT_LOCK, ACT_HELP, ACT_SNAP_LEFT, ACT_SNAP_RIGHT,
       ACT_LOG_OUT, ACT_RESTART, ACT_SHUT_DOWN, ACT_DISPLAY, ACT_NEW_WINDOW, ACT_PIN, ACT_CLOSE_ALL, ACT_ABOVE, ACT_CORNER, ACT_RULE,
       ACT_GADGET = 40, /* + which */ ACT_LAYOUTS = 48,
       ACT_DESK = 50, ACT_NOTE = 80 /* a new one */, ACT_NOTE_OPEN, ACT_NOTE_AWAY, ACT_NOTE_LIST, ACT_NOTE_COLOR = 90 /* + which */, ACT_APP = 100, ACT_RECENT = 200, ACT_START = 300 /* the program of a start menu entry */, ACT_START_PIN,
       ACT_TOOL = 400 /* + which of TOOLS */, ACT_SEARCH = 500 };

#define POPUP_MAX 24
#define POPUP_W 214
#define POPUP_ITEM_H 26
#define POPUP_SEPARATOR_H 9

static int popup_x, popup_y, popup_count, popup_hover = -1;
static int popup_window = -1; /* the window the menu is about */
static int popup_icon = -1;   /* or the icon */
static char popup_program[32]; /* or the program with this taskbar button */
static const char *popup_label[POPUP_MAX];
#define RECENT_SHOWN 6
static char popup_recent[RECENT_SHOWN][200]; /* files the program opened lately */
static int popup_action[POPUP_MAX]; /* ACT_NONE with no label: a separator */

static int popup_item_h(int i) { return popup_label[i] ? POPUP_ITEM_H : POPUP_SEPARATOR_H; }

static void popup_rect(int *x, int *y, int *w, int *h) {
    *w = POPUP_W;
    *h = 8;
    for (int i = 0; i < popup_count; i++) *h += popup_item_h(i);
    *x = popup_x;
    *y = popup_y;
}

static int popup_item_at(int px, int py) {
    int x, y, w, h;
    popup_rect(&x, &y, &w, &h);
    if (!inside(px, py, x, y, w, h)) return -1;
    int iy = y + 4;
    for (int i = 0; i < popup_count; i++) {
        if (py >= iy && py < iy + popup_item_h(i)) return popup_label[i] ? i : -1;
        iy += popup_item_h(i);
    }
    return -1;
}

static void touch_popup(void) {
    int x, y, w, h;
    popup_rect(&x, &y, &w, &h);
    touch_card(x, y, w, h);
}

static void popup_add(const char *label, int action) {
    if (popup_count >= POPUP_MAX) return;
    popup_label[popup_count] = label;
    popup_action[popup_count++] = action;
}

static void close_popup(void) {
    if (!popup_open) return;
    touch_popup();
    popup_open = 0;
    popup_hover = -1;
}

/* Open the menu at (x, y), kept on the screen (the items are added first). */
static void show_popup(int x, int y) {
    popup_x = x;
    popup_y = y;
    int px, py, pw, ph;
    popup_rect(&px, &py, &pw, &ph);
    if (popup_x + pw > screen.width) popup_x = screen.width - pw;
    if (popup_y + ph > low_end()) popup_y = y - ph; /* (above the pointer, e.g. over the taskbar) */
    if (popup_y < 0) popup_y = 0;
    popup_open = 1;
    popup_hover = -1;
    touch_popup();
}

static int popup_gadget_x, popup_gadget_y;
static void popup_for_desktop(int x, int y) {
    popup_count = 0;
    popup_window = -1;
    popup_icon = -1;
    for (int i = 0; i < APP_COUNT && i < 4; i++) popup_add(APPS[i].label, ACT_APP + i); /* terminal, files, browser, editor */
    popup_add(NULL, ACT_NONE);
    popup_add("Next background", ACT_WALLPAPER);
    popup_add("Personalise", ACT_DISPLAY);
    popup_add("Show the desktop", ACT_SHOW_DESKTOP);
    popup_add("Keyboard shortcuts", ACT_HELP);
    popup_add("Lock the screen", ACT_LOCK);
    for (int i = 0; i < APP_COUNT; i++)
        if (strcmp(APPS[i].command, "control") == 0) popup_add("Control panel", ACT_APP + i);
    popup_add(NULL, ACT_NONE);
    popup_gadget_x = x;
    popup_gadget_y = y;
    for (int i = 0; i < GADGET_KINDS; i++)
        if (gadget_at(x, y) < 0 || gadget_at(x, y) == i) popup_add(gadget[i].on ? GADGETS[i].remove : GADGETS[i].add, ACT_GADGET + i);
    popup_add("Put a note here", ACT_NOTE);
    show_popup(x, y);
}

static int popup_note;
static void popup_for_note(int i, int x, int y) {
    popup_count = 0;
    popup_window = popup_icon = -1;
    popup_note = i;
    popup_gadget_x = stickies[i].look.x + 28 + 105;
    popup_gadget_y = stickies[i].look.y + 28 + 10;
    popup_add("Another note", ACT_NOTE);
    popup_add("Lines to tick off", ACT_NOTE_LIST);
    popup_add("Open in Notes", ACT_NOTE_OPEN);
    popup_add(NULL, ACT_NONE);
    for (int k = 0; k < NOTES_COLORS; k++) popup_add(notes_color_name(k), ACT_NOTE_COLOR + k);
    popup_add(NULL, ACT_NONE);
    popup_add("Take it off the desktop", ACT_NOTE_AWAY);
    show_popup(x, y);
}

/* Super+X, or a right click on the start button: what somebody who looks
   after the computer wants. */
static const struct { const char *label, *command; } TOOLS[] = {
    {"System", "control system"}, {"Devices", "control devices"}, {"Network", "control network"}, {"Storage", "control storage"}, {"Display", "control display"},
    {"Crash reports", "crashlog"}, {"Kernel log", "logview"}, {NULL, NULL},
    {"Terminal", "terminal"}, {"Task manager", "monitor"}, {"Files", "files"}, {"Control panel", "control"}, {NULL, NULL},
    {"Run...", "run"}, {"Help", "help"},
};
#define TOOL_COUNT (int)(sizeof(TOOLS) / sizeof(TOOLS[0]))

static void run_box(void);
static void popup_for_tools(void) {
    popup_count = 0;
    popup_window = popup_icon = -1;
    for (int i = 0; i < TOOL_COUNT; i++) popup_add(TOOLS[i].label, TOOLS[i].label ? ACT_TOOL + i : ACT_NONE);
    popup_add("Search", ACT_SEARCH);
    popup_add(NULL, ACT_NONE);
    popup_add("Lock", ACT_LOCK);
    popup_add("Restart", ACT_RESTART);
    popup_add("Shut down", ACT_SHUT_DOWN);
    show_popup(6, beside_bar(0, 2));
}

/* Ctrl+Alt+Delete */
static void popup_for_trouble(void) {
    popup_count = 0;
    popup_window = popup_icon = -1;
    popup_add("Lock", ACT_LOCK);
    for (int i = 0; i < TOOL_COUNT; i++)
        if (TOOLS[i].command && !strcmp(TOOLS[i].command, "monitor")) popup_add(TOOLS[i].label, ACT_TOOL + i);
    popup_add("Log out", ACT_LOG_OUT);
    popup_add(NULL, ACT_NONE);
    popup_add("Restart", ACT_RESTART);
    popup_add("Shut down", ACT_SHUT_DOWN);
    int x, y, w, h;
    popup_rect(&x, &y, &w, &h);
    show_popup((screen.width - w) / 2, work_top() + (work_height() - h) / 2);
}

/* Next to the Shut down button; its bottom right corner is given. */
static void popup_for_power(int right, int bottom) {
    popup_count = 0;
    popup_window = popup_icon = -1;
    popup_add("Lock", ACT_LOCK);
    popup_add("Log out", ACT_LOG_OUT);
    popup_add("Restart", ACT_RESTART);
    popup_add(NULL, ACT_NONE);
    popup_add("Shut down", ACT_SHUT_DOWN);
    int x, y, w, h;
    popup_rect(&x, &y, &w, &h);
    show_popup(right, bottom - h);
}

static void popup_for_icon(int icon, int x, int y) {
    popup_count = 0;
    popup_window = -1;
    popup_icon = icon;
    popup_add("Open", ACT_OPEN_ICON);
    if (icon >= APP_COUNT) {
        popup_add(NULL, ACT_NONE);
        popup_add("Remove from the desktop", ACT_REMOVE_ICON);
    }
    show_popup(x, y);
}

static void popup_window_items(int slot) {
    const Window *w = &windows[slot];
    popup_window = slot;
    if (w->minimized) popup_add("Restore", ACT_RESTORE);
    else popup_add("Minimize", ACT_MINIMIZE);
    if (w->resizable) popup_add(w->maximized ? "Restore size" : "Maximize", ACT_MAXIMIZE);
    if (w->resizable) {
        popup_add("Fill the left half", ACT_SNAP_LEFT);
        popup_add("Fill the right half", ACT_SNAP_RIGHT);
        if (!w->minimized && w->desk == desk) popup_add("Side by side...", ACT_LAYOUTS);
    }
    popup_add(NULL, ACT_NONE);
    if (!w->minimized) popup_add(w->above && !w->corner ? "No longer above the others" : "Always above the others", ACT_ABOVE);
    if (w->resizable && !w->minimized) popup_add(w->corner ? "Its own size again" : "Small, in the corner", ACT_CORNER);
    popup_add(has_rule(slot) ? "Forget where it opens" : "Always open here, like this", ACT_RULE);
    popup_add(NULL, ACT_NONE);
    static const char *TO_DESK[DESKS] = {"Move to desktop 1", "Move to desktop 2", "Move to desktop 3", "Move to desktop 4"};
    for (int i = 0; i < DESKS; i++)
        if (i != w->desk) popup_add(TO_DESK[i], ACT_DESK + i);
    popup_add(NULL, ACT_NONE);
    popup_add("Close", ACT_CLOSE);
}

static void popup_for_window(int slot, int x, int y) {
    popup_count = 0;
    popup_icon = -1;
    popup_window_items(slot);
    show_popup(x, y);
}

static void popup_recent_items(const char *program) {
    char *text = read_all(RECENT_FILES, NULL);
    size_t n = strlen(program);
    int count = 0;
    for (char *line = text; line && *line && count < RECENT_SHOWN;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (!strncmp(line, program, n) && line[n] == ' ' && file_stat(line + n + 1, NULL, NULL) == 0) {
            snprintf(popup_recent[count], sizeof(popup_recent[0]), "%s", line + n + 1);
            if (!count) popup_add(NULL, ACT_NONE);
            popup_add(strrchr(popup_recent[count], '/') + 1, ACT_RECENT + count);
            count++;
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
}

/* Over a program in the start menu. */
static void popup_for_start(const char *command, int x, int y) {
    popup_count = 0;
    popup_window = popup_icon = -1;
    popup_program[0] = 0;
    strncpy(popup_program, command, sizeof(popup_program) - 1);
    popup_add("Open", ACT_START);
    if (!strchr(command, ' ') && command[0] != '/') popup_add(pinned(command) >= 0 ? "Unpin from the taskbar" : "Pin to the taskbar", ACT_START_PIN);
    popup_recent_items(command);
    show_popup(x, y);
}

/* Over a taskbar button. */
static void popup_for_task(const Task *t, int x) {
    popup_count = 0;
    popup_window = popup_icon = -1;
    popup_program[0] = 0;
    strncpy(popup_program, t->program, sizeof(popup_program) - 1);
    popup_add(t->count ? "New window" : "Open", ACT_NEW_WINDOW);
    popup_add(t->pinned ? "Unpin from the taskbar" : "Pin to the taskbar", ACT_PIN);
    popup_recent_items(t->program);
    if (t->count) popup_add(NULL, ACT_NONE);
    if (t->count == 1) popup_window_items(t->windows[0]);
    else if (t->count) popup_add("Close all its windows", ACT_CLOSE_ALL);
    show_popup(x, beside_bar(0, 2));
}

/* (a window going away takes its menu with it) */
static void forget_popup_window(int slot) {
    if (popup_open && popup_window == slot) close_popup();
}

static void set_help(int open);
static void popup_choose(int item) {
    int action = item >= 0 ? popup_action[item] : ACT_NONE, slot = popup_window, icon = popup_icon;
    close_popup();
    if (action != ACT_NONE && action != ACT_START_PIN) set_menu(0);
    if (action == ACT_SEARCH) {
        set_menu(1);
    } else if (action >= ACT_TOOL) {
        if (!strcmp(TOOLS[action - ACT_TOOL].command, "run")) run_box();
        else launch(TOOLS[action - ACT_TOOL].command);
    } else if (action == ACT_START) {
        launch(popup_program);
    } else if (action == ACT_START_PIN) {
        pin_toggle(popup_program);
    } else if (action >= ACT_RECENT) { /* with the program whose list it is in */
        char line[260];
        const char *path = popup_recent[action - ACT_RECENT];
        snprintf(line, sizeof(line), strchr(path, ' ') ? "%s \"%s\"" : "%s %s", popup_program, path);
        launch(line);
    } else if (action >= ACT_APP) {
        launch(APPS[action - ACT_APP].command);
    } else if (action >= ACT_LOG_OUT && action <= ACT_SHUT_DOWN) {
        quit = 1 + action - ACT_LOG_OUT; /* 1 log out, 2 restart, 3 shut down */
    } else if (action == ACT_NEW_WINDOW) {
        launch(popup_program);
    } else if (action == ACT_PIN) {
        pin_toggle(popup_program);
    } else if (action == ACT_CLOSE_ALL) {
        for (int i = 0; i < MAX_WINDOWS; i++)
            if (windows[i].used && windows[i].desk == desk && !strncmp(window_program(&windows[i]), popup_program, sizeof(popup_program) - 1))
                send_to(windows[i].client, MSG_CLOSE, windows[i].id, 0, 0, 0, NULL);
    } else if (action >= ACT_GADGET && action < ACT_GADGET + GADGET_KINDS) {
        gadget_toggle(action - ACT_GADGET, popup_gadget_x, popup_gadget_y);
    } else if (action == ACT_NOTE) {
        sticky_new(popup_gadget_x - 105, popup_gadget_y - 10, 0);
    } else if (action >= ACT_NOTE_OPEN && action < ACT_NOTE_COLOR + NOTES_COLORS) {
        if (popup_note < sticky_count) {
            if (action == ACT_NOTE_OPEN) sticky_open(popup_note);
            else if (action == ACT_NOTE_AWAY) sticky_away(popup_note);
            else if (action >= ACT_NOTE_COLOR) sticky_recolor(popup_note, action - ACT_NOTE_COLOR);
            else {
                sticky_write(popup_note);
                note_key(CTRL('L'));
            }
        }
    } else if (action == ACT_LAYOUTS) {
        if (slot >= 0 && windows[slot].used) open_layouts(slot);
    } else if (action == ACT_DISPLAY) {
        launch("control themes");
    } else if (action == ACT_OPEN_ICON && icon >= 0 && icon < icon_count()) {
        open_icon(icon);
    } else if (action == ACT_REMOVE_ICON) {
        remove_shortcut(icon);
    } else if (action == ACT_WALLPAPER) {
        background = (background + 1) % DESKTOP_BACKGROUNDS;
        char text[32];
        snprintf(text, sizeof(text), "%d", background);
        gui_setting_set("background", text);
        gui_setting_set("wallpaper", NULL);
        own_path[0] = 0;
        make_wallpaper();
        touched(0, 0, screen.width, screen.height);
    } else if (action == ACT_LOCK) {
        lock_screen();
    } else if (action == ACT_SHOW_DESKTOP) {
        show_desktop();
    } else if (action == ACT_HELP) {
        set_help(1);
    } else if (slot >= 0 && windows[slot].used) {
        if (action == ACT_RESTORE) raise_window(slot);
        else if (action == ACT_MINIMIZE) minimize(slot);
        else if (action == ACT_ABOVE) set_above(slot, !windows[slot].above || windows[slot].corner);
        else if (action == ACT_CORNER) set_corner(slot, !windows[slot].corner);
        else if (action == ACT_RULE) set_rule(slot, !has_rule(slot));
        else if (action >= ACT_DESK && action < ACT_DESK + DESKS) move_to_desk(slot, action - ACT_DESK);
        else if (action == ACT_MAXIMIZE || action == ACT_SNAP_LEFT || action == ACT_SNAP_RIGHT) {
            raise_window(slot);
            if (action == ACT_MAXIMIZE) toggle_maximize(slot);
            else put_in_zone(slot, action == ACT_SNAP_LEFT ? ZONE_LEFT : ZONE_RIGHT);
        } else if (action == ACT_CLOSE) send_to(windows[slot].client, MSG_CLOSE, windows[slot].id, 0, 0, 0, NULL);
    }
}

/* The arrows, Enter, or the first letter of what is wanted. */
static void popup_key(int key) {
    int next = popup_hover;
    if (key == KEY_ESCAPE || key == KEY_LEFT) {
        close_popup();
        return;
    }
    if (key == '\n' || key == '\r' || key == ' ') {
        if (popup_hover >= 0) popup_choose(popup_hover);
        return;
    }
    if (key == KEY_DOWN || key == KEY_UP || key == '\t') {
        do next = next < 0 && key == KEY_UP ? popup_count - 1 : (next + (key == KEY_UP ? popup_count - 1 : 1)) % popup_count;
        while (!popup_label[next]);
    } else {
        int found_items = 0;
        for (int k = 1; k <= popup_count; k++) {
            int i = ((popup_hover < 0 ? -1 : popup_hover) + k) % popup_count;
            if (!popup_label[i] || tolower((unsigned char)popup_label[i][0]) != tolower(key & 255)) continue;
            if (!found_items++) next = i;
        }
        if (found_items == 1) {
            popup_choose(next);
            return;
        }
    }
    if (next != popup_hover) {
        popup_hover = next;
        touch_popup();
    }
}

static int popup_picture(int i) {
    if (popup_action[i] == ACT_SEARCH) return ICON_SEARCH;
    if (popup_action[i] >= ACT_TOOL) {
        static const int PAGE_PICTURES[] = {ICON_COMPUTER, ICON_CHIP, ICON_NETWORK, ICON_DISK, ICON_SCREEN};
        int tool = popup_action[i] - ACT_TOOL;
        return tool < 5 ? PAGE_PICTURES[tool] : ui_icon_for_command(TOOLS[tool].command);
    }
    if (popup_action[i] == ACT_START) return ui_icon_for_command(popup_program);
    if (popup_action[i] == ACT_START_PIN) return ICON_NONE;
    if (popup_action[i] >= ACT_RECENT) return ui_icon_for_file(popup_recent[popup_action[i] - ACT_RECENT], 0);
    if (popup_action[i] >= ACT_GADGET && popup_action[i] < ACT_GADGET + GADGET_KINDS) return GADGETS[popup_action[i] - ACT_GADGET].icon;
    switch (popup_action[i]) {
    case ACT_NOTE: case ACT_NOTE_OPEN: return ICON_NOTES;
    case ACT_NEW_WINDOW: return ui_icon_for_command(popup_program);
    case ACT_LOCK: return ICON_LOCK;
    case ACT_LOG_OUT: return ICON_LOG_OUT;
    case ACT_RESTART: return ICON_RESTART;
    case ACT_SHUT_DOWN: return ICON_POWER;
    case ACT_HELP: return ICON_HELP;
    case ACT_WALLPAPER: return ICON_PICTURE;
    case ACT_DISPLAY: return ICON_CONTROL;
    case ACT_SHOW_DESKTOP: return ICON_COMPUTER;
    case ACT_OPEN_ICON: return popup_icon >= 0 && popup_icon < icon_count() ? icon_picture(popup_icon) : ICON_NONE;
    }
    return popup_action[i] >= ACT_APP ? APPS[popup_action[i] - ACT_APP].icon : ICON_NONE;
}

static void draw_popup(canvas *v, int ox, int oy) {
    int x, y, w, h;
    popup_rect(&x, &y, &w, &h);
    x += ox;
    y += oy;
    draw_card(v, x, y, w, h);
    ui_surface(v, x + 32, y + 4, 1, h - 8, 0, 0xE1E7EF, 0xE1E7EF);
    int iy = y + 4;
    for (int i = 0; i < popup_count; i++) {
        int ih = popup_item_h(i);
        if (!popup_label[i]) {
            ui_box(v, x + 36, iy + ih / 2, w - 44, 1, 0, UI_LINE, UI_LINE);
        } else {
            if (i == popup_hover) draw_pick(v, x + 3, iy, w - 6, ih);
            ui_icon(v, x + 9, iy + (ih - 16) / 2, 16, popup_picture(i));
            ui_text_fit(v, x + 42, iy + (ih - 16) / 2, w - 52, popup_label[i], UI_SIZE, 0, UI_DARK);
        }
        iy += ih;
    }
}

/* ---------------------------------------------------------------- moving icons */

/* Pressing on an icon and moving the mouse drags it: an outline shows the
   grid cell it would land in; letting go puts it there (trading places
   with an icon already in that cell). */
static int icon_press = -1, icon_dragging, icon_press_x, icon_press_y;
static int icon_drop_col, icon_drop_row;

static void drop_cell_at(int x, int y, int *col, int *row) {
    *col = (x - 12) / ICON_CELL_W;
    *row = (y - work_top() - 14) / ICON_CELL_H;
    if (*col < 0) *col = 0;
    if (*row < 0) *row = 0;
    if (*col >= icon_cols()) *col = icon_cols() - 1;
    if (*row >= icon_rows()) *row = icon_rows() - 1;
}

static void touch_drop_outline(void) {
    touched(12 + icon_drop_col * ICON_CELL_W - 2, work_top() + 14 + icon_drop_row * ICON_CELL_H - 2, ICON_CELL_W + 4, ICON_CELL_H + 4);
}

/* A move or the release while an icon is pressed. */
static void icon_drag_event(int x, int y, int released) {
    if (!icon_dragging && (x - icon_press_x > 5 || icon_press_x - x > 5 || y - icon_press_y > 5 || icon_press_y - y > 5)) {
        icon_dragging = 1;
        drop_cell_at(x, y, &icon_drop_col, &icon_drop_row);
        touch_drop_outline();
    }
    if (icon_dragging) {
        int col, row;
        drop_cell_at(x, y, &col, &row);
        if (col != icon_drop_col || row != icon_drop_row) {
            touch_drop_outline();
            icon_drop_col = col;
            icon_drop_row = row;
            touch_drop_outline();
        }
    }
    if (!released) return;
    if (icon_dragging) {
        touch_drop_outline();
        int other = icon_in_cell(icon_drop_col, icon_drop_row), i = icon_press;
        if (other != i) {
            if (other >= 0) { /* trade places */
                icon_col[other] = icon_col[i];
                icon_row[other] = icon_row[i];
            }
            icon_col[i] = icon_drop_col;
            icon_row[i] = icon_drop_row;
            save_icons();
            make_wallpaper();
            touched(0, 0, screen.width, screen.height);
        }
    }
    icon_press = -1;
    icon_dragging = 0;
}

static void draw_drop_outline(canvas *v, int ox, int oy) {
    int x = 12 + icon_drop_col * ICON_CELL_W + ox, y = work_top() + 14 + icon_drop_row * ICON_CELL_H + oy;
    ui_box(v, x + 1, y - 2, ICON_CELL_W - 2, ICON_CELL_H - 4, 4, 0xA8CFE6FF, 0xC0CFE6FF);
    ui_frame(v, x + 1, y - 2, ICON_CELL_W - 2, ICON_CELL_H - 4, 4, 0x50FFFFFF);
    draw_icon(v, icon_press, x, y);
}

#include "desktop/clips.c"
#include "desktop/emoji.c"
static void set_overview(int open);
#include "desktop/record.c"
#include "desktop/shot.c"

static void draw_centered(canvas *v, int y, const char *text, int size, unsigned color, int ox, int oy);
#include "desktop/overview.c"

/* ---------------------------------------------------------------- the lock screen */

/* Locked, the screen shows only the time over the background. With a
   password (set in Settings) it has to be typed to go back; without one,
   a click or a key does. Programs keep running underneath. */
static int locked, lock_has_password, lock_len, lock_wrong;
static char lock_typed[64];
static u64 lock_wait_until, last_input_ms, lock_minute;

static void lock_screen(void) {
    if (locked) return;
    vault_lock();
    if (user_id()) { /* with accounts the system does it, above everything here */
        char *args[] = {"/login.exe", "--lock", NULL};
        last_input_ms = uptime_ms();
        if (spawn_args(args, -1, -1, -1) < 0) add_toast("The screen could not be locked");
        return;
    }
    set_menu(0);
    close_popup();
    close_panel();
    hide_peek();
    hide_tip();
    switching = snipping = help_open = clips_open = overview = 0;
    dragging = sizing = mouse_target = icon_press = -1;
    gadget_held = sticky_held = -1;
    note_leave();
    icon_dragging = 0;
    locked = 1;
    lock_has_password = gui_lock_has_password();
    lock_len = lock_wrong = 0;
    memset(lock_typed, 0, sizeof(lock_typed));
    touched(0, 0, screen.width, screen.height);
}

static void unlock(void) {
    locked = 0;
    lock_len = lock_wrong = 0;
    memset(lock_typed, 0, sizeof(lock_typed));
    touched(0, 0, screen.width, screen.height);
}

static void lock_key(int key) {
    if (!lock_has_password) {
        if (key != KEY_SWITCH_DONE) unlock(); /* (letting go of Alt is not a key press) */
        return;
    }
    if (uptime_ms() < lock_wait_until) return; /* (a pause after a wrong password) */
    if (key == '\n' || key == '\r') {
        if (gui_lock_check(lock_typed)) {
            unlock();
            return;
        }
        lock_wrong = 1;
        lock_wait_until = uptime_ms() + 1500;
        lock_len = 0;
        memset(lock_typed, 0, sizeof(lock_typed));
    } else if (key == '\b' || key == 127) {
        text_edit(lock_typed, sizeof(lock_typed), &lock_len, key);
    } else if (key == KEY_ESCAPE) {
        lock_len = 0;
        memset(lock_typed, 0, sizeof(lock_typed));
    } else if (key_types(key)) {
        text_edit(lock_typed, sizeof(lock_typed), &lock_len, key);
        lock_wrong = 0;
    }
    touched(0, 0, screen.width, screen.height);
}

static void draw_centered(canvas *v, int y, const char *text, int size, unsigned color, int ox, int oy) {
    int x = (screen.width - ui_text_width(text, size, 0)) / 2 + ox;
    ui_text(v, x + 1, y + 1 + oy, text, size, 0, 0x90000000);
    ui_text(v, x, y + oy, text, size, 0, color);
}

static void draw_lock(canvas *v, int ox, int oy) {
    if (glass.pixels) blit(v, 0, 0, &glass, -ox, -oy, v->width, v->height);
    tint(v, 0, 0, v->width, v->height, 0x061222, 90);
    char now[20], hm[16], date[60];
    format_time(local_time(), now);
    clock_text(hm, sizeof(hm), 0);
    int month = atoi(now + 5);
    snprintf(date, sizeof(date), "%d %s %d", atoi(now + 8), month >= 1 && month <= 12 ? MONTHS[month - 1] : "", atoi(now));
    int middle = screen.height / 2;
    draw_centered(v, middle - 250, hm, 92, UI_LIGHT, ox, oy);
    draw_centered(v, middle - 136, date, 24, 0xE3ECF7, ox, oy);
    ui_shadow(v, (screen.width - 96) / 2 + ox, middle - 80 + oy, 96, 96, 8, 110);
    ui_icon(v, (screen.width - 96) / 2 + ox, middle - 80 + oy, 96, ICON_USER);
    draw_centered(v, middle + 28, user_name, 20, UI_LIGHT, ox, oy);
    int y = middle + 66;
    if (!lock_has_password) {
        draw_centered(v, y, "Locked. Click or press a key to unlock.", 14, 0xE3ECF7, ox, oy);
        return;
    }
    int bw = 260, bh = 30, bx = (screen.width - bw) / 2;
    ui_surface(v, bx + ox, y + oy, bw, bh, 4, 0xFFFFFF, 0xF1F5FA);
    ui_frame(v, bx + ox, y + oy, bw, bh, 4, lock_wrong ? 0xE05050 : ui_accent(0x3C7FB1));
    for (int i = 0; i < text_length(lock_typed, -1) && 16 + i * 12 < bw - 16; i++) ui_box(v, bx + 12 + i * 12 + ox, y + bh / 2 - 4 + oy, 8, 8, 4, UI_DARK, UI_DARK);
    if (lock_len == 0) text_at(v, bx + 12 + ox, y + 7 + oy, "Password", ui_theme(0x8394A9));
    draw_centered(v, y + bh + 14, lock_wrong ? "That is not the password." : "Type the password, then press Enter.", 14, lock_wrong ? 0xFFC9C9 : 0xE3ECF7, ox, oy);
}

#include "desktop/tips.c"
#include "desktop/layouts.c"
#include "desktop/session.c"
#include "desktop/again.c"
#include "desktop/drop.c"
#include "desktop/usage.c"
#include "desktop/living.c"

static int locked_now(void) { return locked; }
static int overview_now(void) { return overview; }

/* Is the night light on now? */
static int night_on(void) {
    int hour = (int)(local_time() / 3600 % 24);
    return night == 1 || (night == 2 && (hour >= 19 || hour < 7));
}

#include "desktop/magnify.c"

/* Everything on one part of the screen, from what is at `first` in `order`
   on (-1: the background, too). */
static void draw_area(int x0, int y0, int x1, int y1, int first) {
    /* A view of just this part, so all drawing is clipped to it. */
    canvas v = {frame.pixels + (size_t)y0 * (size_t)frame.stride + x0, x1 - x0, y1 - y0, frame.stride};
    if (locked) { /* (nothing else shows) */
        draw_lock(&v, -x0, -y0);
        return;
    }
    if (first < 0) {
        blit(&v, 0, 0, &wallpaper, x0, y0, x1 - x0, y1 - y0);
        draw_lit_icons(&v, -x0, -y0);
        draw_gadgets(&v, -x0, -y0);
        draw_stickies(&v, -x0, -y0);
    }
    for (int i = first < 0 ? 0 : first; i < window_count; i++)
        if (shown(&windows[order[i]])) {
            if (!see_through && in_flight(order[i])) continue; /* (its picture is on the way) */
            if (!see_through && appearing[order[i]].since) {
                draw_appearing(&v, order[i], -x0, -y0);
                continue;
            }
            if (!see_through) {
                draw_window(&v, &windows[order[i]], -x0, -y0);
                if (order[i] == files_into) draw_files_target(&v, -x0, -y0);
                continue;
            }
            int ox, oy, ow, oh;
            outer_rect(&windows[order[i]], &ox, &oy, &ow, &oh);
            ui_box(&v, ox - x0, oy - y0, ow, oh, 6, 0xE8FFFFFF, 0xF4FFFFFF);
            ui_frame(&v, ox - x0, oy - y0, ow, oh, 6, 0x60FFFFFF);
        }
    draw_flights(&v, -x0, -y0);
    if (overview) draw_overview(&v, -x0, -y0);
    draw_zone(&v, -x0, -y0);
    draw_outline(&v, -x0, -y0);
    if (bar_there()) draw_taskbar(&v, -x0, -y0);
    if (menu_open) draw_menu(&v, -x0, -y0);
    if (popup_open) draw_popup(&v, -x0, -y0);
    if (icon_dragging) draw_drop_outline(&v, -x0, -y0);
    if (toast_count) draw_toasts(&v, -x0, -y0);
    if (panel) draw_panel(&v, -x0, -y0);
    draw_peek(&v, -x0, -y0);
    if (switching) draw_switcher(&v, -x0, -y0);
    draw_offer(&v, -x0, -y0);
    draw_layouts(&v, -x0, -y0);
    draw_files(&v, -x0, -y0);
    draw_tip(&v, -x0, -y0);
    if (clips_open) draw_clips(&v, -x0, -y0);
    if (emo_open) draw_emoji(&v, -x0, -y0);
    if (help_open) draw_help(&v, -x0, -y0);
    if (snipping) draw_snip(&v, -x0, -y0);
    draw_wait(&v, -x0, -y0);
}

/* The same, but nothing that is behind the contents of a window is drawn:
   the part a window covers is drawn from that window on, and what is left
   around it by itself. `below`: only windows under this one are looked at. */
static void draw_covered(Area a, int below) {
    if (a.x1 <= a.x0 || a.y1 <= a.y0) return;
    for (int i = below - 1; i >= 0 && !locked && !see_through && !plain_drawing; i--) {
        const Window *w = &windows[order[i]];
        if (!shown(w) || in_flight(order[i]) || appearing[order[i]].since || !w->content.pixels) continue;
        int cw = w->w < w->content.width ? w->w : w->content.width, ch = w->h < w->content.height ? w->h : w->content.height;
        Area in = {w->x > a.x0 ? w->x : a.x0, w->y > a.y0 ? w->y : a.y0, w->x + cw < a.x1 ? w->x + cw : a.x1, w->y + ch < a.y1 ? w->y + ch : a.y1};
        if (in.x1 <= in.x0 || in.y1 <= in.y0) continue;
        if (area_size(&in) < 40000 && area_size(&in) < area_size(&a)) continue; /* (not worth cutting it up) */
        draw_area(in.x0, in.y0, in.x1, in.y1, i);
        draw_covered((Area){a.x0, a.y0, a.x1, in.y0}, i);
        draw_covered((Area){a.x0, in.y1, a.x1, a.y1}, i);
        draw_covered((Area){a.x0, in.y0, in.x0, in.y1}, i);
        draw_covered((Area){in.x1, in.y0, a.x1, in.y1}, i);
        return;
    }
    draw_area(a.x0, a.y0, a.x1, a.y1, -1);
}

/* Recompose the parts of the screen that changed and copy them out. */
static void redraw(void) {
    Area now[MOST_AREAS + 1];
    if (zoom > 100) /* (magnified, everything is shown again each time) */
        for (; dirty_count > 1; dirty_count--) dirty[0] = area_both(&dirty[0], &dirty[dirty_count - 1]);
    int count = dirty_count;
    memcpy(now, dirty, sizeof(now));
    dirty_count = 0;
    for (int i = 0; i < count; i++) draw_covered(now[i], window_count);
    for (int i = 0; i < count; i++) show_part(now[i].x0, now[i].y0, now[i].x1 - now[i].x0, now[i].y1 - now[i].y0);
}

static void touch_pointer(void);
#include "desktop/play.c"
#include "desktop/measure.c"

/* The pointer, drawn straight onto the screen over everything. */
static const char *ARROW[] = {
    "1",        "11",        "121",        "1221",        "12221",   "122221",  "1222221",   "12222221",   "122222221",
    "1222222221", "12222211111", "1221221", "121 1221", "11  1221", "1    1221", "     1221", "      11",
};
#define ARROW_ROWS 17
#define ARROW_COLS 11

/* Over an edge that can be dragged the pointer is a double arrow, along
   the way the edge moves (EDGE_ bits; 0: the ordinary arrow). */
static int pointer_edges;
static int over_edges(void) { return pointer_edges; }

static void touch_pointer(void) { touched(pointer_x - 9 * pointer_size, pointer_y - 9 * pointer_size, 22 * pointer_size, 28 * pointer_size); }

static void dot(int x, int y, int size, unsigned color) { /* (placed for a pointer of the usual size) */
    x = pointer_x + (x - pointer_x) * pointer_size;
    y = pointer_y + (y - pointer_y) * pointer_size;
    size *= pointer_size;
    for (int j = y; j < y + size; j++)
        for (int i = x; i < x + size; i++)
            if (i >= 0 && j >= 0 && i < screen.width && j < screen.height) screen.pixels[(size_t)j * (size_t)screen.stride + i] = color;
}

/* The other shapes: '1' the edge, '2' the inside, around the point (row, col). */
static const char *const BEAM[] = {
    " 111 111 ", " 1221221 ", " 1112111 ", "   121   ", "   121   ", "   121   ", "   121   ", "   121   ", "   121   ",
    "   121   ", "   121   ", "   121   ", "   121   ", "   121   ", " 1112111 ", " 1221221 ", " 111 111 ", NULL};
static const char *const HAND[] = {
    "     11       ", "    1221      ", "    1221      ", "    1221      ", "    1221      ", "    1221111   ", "    1221221111", "    1221221221",
    " 11 1221221221", "12211222222221", "12221222222221", " 1222222222221", "  122222222221", "  12222222221 ", "   1222222221 ", "   122222221  ",
    "    12222221  ", "    11111111  ", NULL};
static const char *const CROSS[] = {
    "       111       ", "       121       ", "       121       ", "       121       ", "       121       ", "       121       ", "       111       ",
    "1111111   1111111", "1222221 2 1222221", "1111111   1111111",
    "       111       ", "       121       ", "       121       ", "       121       ", "       121       ", "       121       ", "       111       ", NULL};
static const char *const MOVE[] = {
    "        1        ", "       121       ", "      12221      ", "     1222221     ", "     1112111     ", "   11  121  11   ", "  121  121  121  ", " 12211112111221 ",
    "12222222222222221", " 12211112111221 ", "  121  121  121  ", "   11  121  11   ", "     1112111     ", "     1222221     ", "      12221      ", "       121       ", "        1        ", NULL};
static const char *const NO[] = {
    "     1111111     ", "   11222222211   ", "  1222222222221  ", " 122221111122221 ", " 1222221   12221 ", "12221222 1  12221", "1221 12221   1221", "1221  12221  1221",
    "1221   12221 1221", "1221    122211221", "12221    12221221", " 12221    122221 ", " 122221111122221 ", "  1222222222221  ", "   11222222211   ", "     1111111     ", NULL};
static const struct { const char *const *rows; int row, col; } SHAPES[POINT_KINDS] = {
    [POINT_TEXT] = {BEAM, 8, 4}, [POINT_HAND] = {HAND, 0, 5}, [POINT_CROSS] = {CROSS, 8, 8}, [POINT_MOVE] = {MOVE, 8, 8}, [POINT_NO] = {NO, 8, 8}};
static int pointer_shape;

/* The colours of the edge and the inside: white, black, yellow. */
static unsigned pointer_edge(void) { return pointer_colour == 1 ? 0xFFFFFF : 0; }
static unsigned pointer_ink(void) { return pointer_colour == 1 ? 0 : pointer_colour == 2 ? 0xFFD83D : 0xFFFFFF; }

/* What belongs there now: called when it has moved, and when a program
   says so. */
static void shape_pointer(void) {
    int to = 0, slot = -1;
    if (!pointer_edges && !locked_now() && !snipping && !menu_open && !popup_open && !panel && dragging < 0 && sizing < 0 && !on_bar(pointer_y)) {
        slot = mouse_target >= 0 ? mouse_target : toast_at(pointer_x, pointer_y) >= 0 ? -1 : window_at(pointer_x, pointer_y);
        if (slot >= 0) {
            const Window *w = &windows[slot];
            /* (while a button is held, what was begun goes on) */
            if (w->point_shape && ((mouse_target >= 0 && pointer_shape == w->point_shape) || inside(pointer_x - w->x, pointer_y - w->y, w->point[0], w->point[1], w->point[2], w->point[3]))) to = w->point_shape;
        }
    }
    if (to == pointer_shape) return;
    pointer_shape = to;
    touch_pointer();
}

static void draw_shape(const char *const *rows, int row, int col) {
    for (int r = 0; rows[r]; r++)
        for (int c = 0; rows[r][c]; c++)
            if (rows[r][c] != ' ') dot(pointer_x + c - col, pointer_y + r - row, 1, rows[r][c] == '1' ? pointer_edge() : pointer_ink());
}

static void draw_double_arrow(void) {
    int pointer_edges = pointer_shape == POINT_ACROSS ? EDGE_LEFT : pointer_shape == POINT_UP_DOWN ? EDGE_TOP : over_edges();
    int across = pointer_edges & (EDGE_LEFT | EDGE_RIGHT), up = pointer_edges & (EDGE_TOP | EDGE_BOTTOM);
    int dx = across ? 1 : 0, dy = !up ? 0 : !across ? 1 : pointer_edges == (EDGE_LEFT | EDGE_TOP) || pointer_edges == (EDGE_RIGHT | EDGE_BOTTOM) ? 1 : -1;
    int reach = dx && dy ? 5 : 7;
    for (int pass = 0; pass < 2; pass++) { /* black around, then white inside */
        int grow = pass ? 0 : 1;
        unsigned color = pass ? pointer_ink() : pointer_edge();
        for (int i = -reach; i <= reach; i++) dot(pointer_x + i * dx - grow, pointer_y + i * dy - grow, 1 + 2 * grow, color);
        for (int end = -1; end <= 1; end += 2)
            for (int k = 1; k <= 3; k++) {
                int ex = pointer_x + end * reach * dx, ey = pointer_y + end * reach * dy;
                if (dx && dy) { /* back along each axis */
                    dot(ex - end * k * dx - grow, ey - grow, 1 + 2 * grow, color);
                    dot(ex - grow, ey - end * k * dy - grow, 1 + 2 * grow, color);
                } else {
                    dot(ex - end * k * dx + k * dy - grow, ey - end * k * dy + k * dx - grow, 1 + 2 * grow, color);
                    dot(ex - end * k * dx - k * dy - grow, ey - end * k * dy - k * dx - grow, 1 + 2 * grow, color);
                }
            }
    }
}

static void draw_pointer(void) {
    share_pointer(grabbed() < 0);
    if (grabbed() >= 0) return;
    if (pointer_edges || pointer_shape == POINT_ACROSS || pointer_shape == POINT_UP_DOWN) {
        draw_double_arrow();
        return;
    }
    if (SHAPES[pointer_shape].rows) {
        draw_shape(SHAPES[pointer_shape].rows, SHAPES[pointer_shape].row, SHAPES[pointer_shape].col);
        return;
    }
    for (int row = 0; row < ARROW_ROWS; row++) {
        for (int col = 0; ARROW[row][col]; col++) {
            char p = ARROW[row][col];
            if (p != ' ') dot(pointer_x + col, pointer_y + row, 1, p == '1' ? pointer_edge() : pointer_ink());
        }
    }
}

/* ---------------------------------------------------------------- input */

/* A second click on the same thing, soon after the first. `what` names
   the thing (an icon, a title bar). */
static int double_click(int what, int x, int y) {
    u64 now = uptime_ms();
    int twice = what == last_click_what && now - last_click_ms < (u64)double_click_ms && x - last_click_x < 6 && last_click_x - x < 6 &&
                y - last_click_y < 6 && last_click_y - y < 6;
    last_click_what = twice ? -1 : what;
    last_click_ms = now;
    last_click_x = x;
    last_click_y = y;
    return twice;
}

static void taskbar_click(int px, int middle) {
    int start;
    int task = taskbar_hit(px, &start);
    if (task < 0) hide_peek();
    if (start) {
        set_menu(!menu_open);
        return;
    }
    set_menu(0);
    if (px >= tray_x()) {
        tray_click(tray_hit(px));
        return;
    }
    close_panel();
    if (task < 0) return;
    taskbar_hit(px, &start); /* (closing the menu may have changed them) */
    if (middle) launch(tasks[task].program); /* another window of it */
    else {
        if (tasks[task].count < 2) hide_peek();
        task_use(task, 0);
    }
}

static void window_press(int slot, int x, int y, int pressed, int now) {
    Window *w = &windows[slot];
    raise_window(slot);
    for (int b = 0; b < 3; b++) {
        int bx, by, bw, bh;
        if (!title_button(w, b, &bx, &by, &bw, &bh) || !inside(x, y, bx, by, bw, bh)) continue;
        if (!(pressed & MOUSE_LEFT)) return;
        if (b == 0) send_to(w->client, MSG_CLOSE, w->id, 0, 0, 0, NULL);
        else if (b == 1) toggle_maximize(slot);
        else minimize(slot);
        return;
    }
    if (y < w->y) { /* the title bar */
        if (!(pressed & MOUSE_LEFT)) return;
        if (double_click(1000 + slot, x, y)) {
            toggle_maximize(slot);
        } else {
            drag_start(slot, x, y);
        }
    } else if (y >= w->y && x >= w->x && x < w->x + w->w) {
        mouse_target = slot;
        send_to(w->client, MSG_MOUSE, w->id, x - w->x, y - w->y, now, NULL);
    }
}

/* Tell the window under the pointer where it is, and the one it left. */
static void tell_hover(int x, int y) {
    int slot = !on_bar(y) && !menu_open && !popup_open && !switching && toast_at(x, y) < 0 ? window_at(x, y) : -1, px, py, pw, ph;
    if (peek_window_at(x, y, &px) >= 0) slot = -1;
    if (slot >= 0 && panel) {
        panel_rect(&px, &py, &pw, &ph);
        if (inside(x, y, px, py, pw, ph)) slot = -1;
    }
    if (slot >= 0) {
        const Window *w = &windows[slot];
        if (!w->hover || !inside(x, y, w->x, w->y, w->w, w->h)) slot = -1;
    }
    if (hovered >= 0 && hovered != slot) send_to(windows[hovered].client, MSG_MOUSE, windows[hovered].id, -1, -1, 0, NULL);
    hovered = slot;
    if (slot >= 0) send_to(windows[slot].client, MSG_MOUSE, windows[slot].id, x - windows[slot].x, y - windows[slot].y, 0, NULL);
}

/* The bar comes and goes. */
static void bar_look(void) {
    if (!bar_hides || locked) return;
    int from_edge = bar_first ? pointer_y : screen.height - 1 - pointer_y;
    int want = from_edge < (bar_out ? TASKBAR_H + 4 : 2) && mouse_target < 0 && dragging < 0 && sizing < 0;
    want |= menu_open || panel || peek[0] || overview || (popup_open && bar_out);
    if (want) bar_until = uptime_ms() + 500;
    if (want != bar_out && (want || uptime_ms() > bar_until)) bar_out = want, touch_taskbar();
}
/* Windows that fill (a part of) the screen fill what there is now. */
static void bar_set(int hides, int first) {
    if (hides == bar_hides && first == bar_first) return;
    int down = work_top();
    bar_hides = hides, bar_first = first, bar_out = 0;
    down = work_top() - down;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        Window *w = &windows[i];
        int x, y, width, height;
        if (!w->used || w->full) continue;
        if (zone_of(w) == ZONE_NONE) { w->y += down; continue; } /* (the others go with it) */
        zone_rect(zone_of(w), &x, &y, &width, &height);
        resize_window(i, x + BORDER, y + TITLE_H + BORDER, width - 2 * BORDER, height - TITLE_H - 2 * BORDER);
    }
    touched(0, 0, screen.width, screen.height);
}

static void mouse_event(const input_event *e) {
    if (grab_mouse(e)) return;
    int x = e->x, y = e->y, now = (int)e->code & 7;
    int pressed = now & ~buttons, released = buttons & ~now;
    touch_pointer();
    /* Buttons light up under the pointer: redraw the title bars and the taskbar it crosses. */
    int before = window_at(pointer_x, pointer_y), after = window_at(x, y);
    int bar_before = on_bar(pointer_y), toast_before = toast_count && toast_at(pointer_x, pointer_y) >= 0;
    pointer_x = x;
    pointer_y = y;
    int edges;
    edge_at(x, y, &edges);
    pointer_edges = locked || snipping || menu_open || popup_open || panel || dragging >= 0 || mouse_target >= 0 ? 0 : sizing >= 0 ? size_edges : edges;
    shape_pointer();
    touch_pointer();
    if (before >= 0) touch_title(&windows[before]);
    if (after >= 0 && after != before) touch_title(&windows[after]);
    if (after >= 0) touch_title(&windows[after]);
    light_icon(&icon_lit, after < 0 && !on_bar(y) && !locked && !menu_open && !popup_open && !snipping ? icon_at(x, y) : -1);
    if (toast_before || (toast_count && toast_at(x, y) >= 0)) touch_toasts(); /* (the little cross, the buttons) */
    if (clock_panel_open()) touch_panel();
    if (pressed) answer_left(); /* (a press on its line begins again) */
    bar_look();
    if (on_bar(y) || bar_before) touch_taskbar(); /* (its buttons light up too) */
    if (pressed) hide_tip();
    if (locked) {
        if (pressed && !lock_has_password) unlock();
        buttons = now;
        return;
    }
    if (snipping) {
        snip_event(pressed, released);
        buttons = now;
        return;
    }
    if (panel_dragging) {
        panel_volume_to(x);
        if (released & MOUSE_LEFT) panel_dragging = 0;
        buttons = now;
        return;
    }
    if (help_open && pressed) {
        set_help(0);
        int hy = work_top() + (work_height() - HELP_H) / 2;
        if (inside(x, y, (screen.width - HELP_W) / 2, hy + HELP_H - 36, HELP_W, 36)) launch("keys");
        buttons = now;
        return;
    }
    if (overview && on_bar(y) && pressed) set_overview(0); /* (and the taskbar gets it) */
    if (overview) {
        ov_mouse(x, y, pressed, released);
        buttons = now;
        return;
    }
    if (emo_open) {
        emo_mouse(x, y, pressed);
        buttons = now;
        return;
    }
    if (clips_open) {
        clips_mouse(x, y, pressed);
        buttons = now;
        return;
    }
    if (dragging < 0 && sizing < 0 && mouse_target < 0 && layouts_mouse(x, y, pressed)) {
        buttons = now;
        return;
    }
    peek_hover(x, y);
    tip_moved();
    if (menu_open) menu_hover(x, y);
    if (popup_open) {
        int item = popup_item_at(x, y);
        if (item != popup_hover) {
            popup_hover = item;
            touch_popup();
        }
    }

    if (sticky_held >= 0) {
        sticky_drag(x, y, released & MOUSE_LEFT);
    } else if (gadget_held >= 0) {
        gadget_drag(x, y, released & MOUSE_LEFT);
    } else if (dragging >= 0) {
        drag_event(x, y, released & MOUSE_LEFT);
    } else if (sizing >= 0) {
        size_event(x, y, released & MOUSE_LEFT);
    } else if (icon_press >= 0) {
        icon_drag_event(x, y, released & MOUSE_LEFT);
    } else if (pressed) {
        int toast = toast_at(x, y);
        if (toast >= 0) { /* a click puts a notification away, and opens what it is about */
            toast_press(toast, x, y);
            buttons = now;
            return;
        }
        if (popup_open) { /* a click on the menu chooses; anywhere else closes it */
            int px, py, pw, ph;
            popup_rect(&px, &py, &pw, &ph);
            if (inside(x, y, px, py, pw, ph)) {
                if (popup_item_at(x, y) >= 0) popup_choose(popup_item_at(x, y));
                buttons = now;
                return;
            }
            close_popup();
        }
        if (panel && panel_press(x, y)) {
            buttons = now;
            return;
        }
        if (peek_press(x, y, pressed)) {
            buttons = now;
            return;
        }
        int mrx, mry, mrw, mrh;
        menu_rect(&mrx, &mry, &mrw, &mrh);
        if ((pressed & MOUSE_RIGHT) && !(menu_open && inside(x, y, mrx, mry, mrw, mrh))) { /* menus: the background, a taskbar button, a title bar */
            int start, slot = on_bar(y) ? -1 : window_at(x, y), task = on_bar(y) ? taskbar_hit(x, &start) : -1;
            if (on_bar(y) && start) {
                set_menu(0);
                popup_for_tools();
                buttons = now;
                return;
            }
            if (task >= 0) {
                set_menu(0);
                hide_peek();
                taskbar_hit(x, &start);
                popup_for_task(&tasks[task], x);
                buttons = now;
                return;
            }
            if (!on_bar(y) && slot < 0) {
                set_menu(0);
                set_focus(-1);
                if (sticky_at(x, y) >= 0) popup_for_note(sticky_at(x, y), x, y);
                else if (icon_at(x, y) >= 0 && gadget_at(x, y) < 0) popup_for_icon(icon_at(x, y), x, y);
                else popup_for_desktop(x, y);
                buttons = now;
                return;
            }
            if (slot >= 0 && y < windows[slot].y) {
                set_menu(0);
                popup_for_window(slot, x, y);
                buttons = now;
                return;
            }
        }
        if (menu_open) {
            int mx, my, mw, mh;
            menu_rect(&mx, &my, &mw, &mh);
            if (inside(x, y, mx, my, mw, mh)) {
                int item = menu_at(x, y);
                if (pressed & MOUSE_LEFT) menu_press(x, y);
                else if ((pressed & MOUSE_RIGHT) && item >= 0 && item < found_count && found[item].kind == FOUND_RUN) popup_for_start(found[item].what, x, y);
                buttons = now;
                return;
            }
        }
        if (on_bar(y)) {
            if (pressed & (MOUSE_LEFT | MOUSE_MIDDLE)) taskbar_click(x, pressed & MOUSE_MIDDLE);
        } else {
            set_menu(0);
            int slot = window_at(x, y), grab;
            int by_edge = pressed & MOUSE_LEFT ? edge_at(x, y, &grab) : -1;
            if (by_edge >= 0) {
                light_icon(&icon_chosen, -1);
                raise_window(by_edge);
                size_start(by_edge, grab);
            } else if (slot < 0) {
                set_focus(-1); /* the background: keys become shortcuts */
                int held = gadget_at(x, y), sticky = sticky_at(x, y);
                if (sticky >= 0 && (pressed & MOUSE_LEFT)) {
                    light_icon(&icon_chosen, -1);
                    sticky_press(sticky, x, y);
                    buttons = now;
                    return;
                }
                note_leave();
                if (held >= 0 && (pressed & MOUSE_LEFT)) {
                    gadget_press(held, x, y);
                    buttons = now;
                    return;
                }
                int icon = icon_at(x, y);
                light_icon(&icon_chosen, icon);
                if (icon >= 0 && (pressed & MOUSE_LEFT)) {
                    if (double_click(icon, x, y)) {
                        open_icon(icon);
                    } else { /* maybe the start of a drag */
                        icon_press = icon;
                        icon_press_x = x;
                        icon_press_y = y;
                    }
                }
            } else {
                light_icon(&icon_chosen, -1);
                window_press(slot, x, y, pressed, now);
            }
        }
    } else if (files_move(x, y, released & MOUSE_LEFT)) {
        /* (they are outside the window they come from) */
    } else if (mouse_target >= 0) {
        /* Moves and the release go to the window the press went to. */
        Window *w = &windows[mouse_target];
        send_to(w->client, MSG_MOUSE, w->id, x - w->x, y - w->y, now, NULL);
        if (!now) mouse_target = -1;
    }
    buttons = now;
    if (!now) tell_hover(x, y);
}

/* The wheel scrolls the window under the pointer (focused or not). */
static void wheel_event(const input_event *e) {
    if (grabbed() >= 0) {
        send_to(windows[grabbed()].client, MSG_WHEEL, windows[grabbed()].id, 0, 0, e->dy, NULL);
        return;
    }
    if (locked || overview) return;
    if (emo_open) {
        emo_wheel(e->dy);
        return;
    }
    if (menu_open) {
        menu_scroll_by(e->dy);
        menu_hover(e->x, e->y);
        return;
    }
    if (on_bar(e->y)) { /* over the volume: louder and quieter; over the desktops: through them */
        int what = tray_hit(e->x);
        if (what == TRAY_VOLUME) volume_key(e->dy < 0 ? KEY_VOLUME_UP : KEY_VOLUME_DOWN);
        else if (what >= TRAY_DESK) show_desk(desk + (e->dy < 0 ? -1 : 1));
        return;
    }
    int slot = window_at(e->x, e->y);
    if (slot < 0) {
        if (sticky_at(e->x, e->y) >= 0) sticky_wheel(sticky_at(e->x, e->y), e->dy);
        return;
    }
    Window *w = &windows[slot];
    if (e->y < w->y || e->x < w->x || e->x >= w->x + w->w) return; /* (its title bar or frame) */
    send_to(w->client, MSG_WHEEL, w->id, e->x - w->x, e->y - w->y, e->dy * wheel_speed, NULL);
}

static void key_event(int key) {
    hide_tip();
    if (key == KEY_LAYOUT) {
        layout_switched();
        return;
    }
    if (locked) {
        lock_key(key);
        return;
    }
    if (key == KEY_SWITCH || key == KEY_SWITCH_BACK || key == KEY_SWITCH_DONE) {
        switch_key(key);
        return;
    }
    if (lay_slot >= 0 || offer_layout >= 0) { /* (typing goes on where it was) */
        close_layouts();
        close_offer();
        if (key == KEY_ESCAPE) return;
    }
    if (files_from >= 0 && key == KEY_ESCAPE) {
        files_cancel();
        return;
    }
    if (snipping) {
        snip_key(key);
        return;
    }
    if (answer_key(key)) return;
    if (help_open) {
        set_help(0);
        if (key == KEY_ESCAPE) return;
    }
    if (desktop_key(key)) return;
    if (overview) {
        ov_key(key);
        return;
    }
    if (emo_open) {
        emo_key(key);
        return;
    }
    if (clips_open) {
        clips_key(key);
        return;
    }
    if (popup_open) {
        popup_key(key);
        return;
    }
    if (panel && key == KEY_ESCAPE) {
        close_panel();
        return;
    }
    if (menu_open) {
        menu_key(key);
        return;
    }
    if (focused >= 0) {
        send_to(windows[focused].client, MSG_KEY, windows[focused].id, key, 0, 0, NULL);
        return;
    }
    if (sticky_writing >= 0) {
        note_key(key);
        return;
    }
    if (key == 'q') {
        quit = 1;
        return;
    }
    for (int i = 0; i < APP_COUNT; i++)
        if (key && key == APPS[i].key) launch(APPS[i].command);
}

/* ---------------------------------------------------------------- main */

/* Should a desktop started by the shell at boot stay out of the way? */
static int boot_says_text(void) {
    char text[64];
    i64 n = file_read("/proc/boot", text, sizeof(text) - 1);
    if (n <= 0) return 0;
    text[n] = 0;
    return strstr(text, "text") != NULL;
}

int main(int argc, char **argv) {
    int itself = argc > 1 && !strcmp(argv[1], "--itself"), again = argc > 1 && !strcmp(argv[1], "--again");
    if (itself) argc--, argv++;
    int measure = itself && argc > 1 && !strcmp(argv[1], "--measure"); /* (measure.c) */
    if (measure) argc--, argv++;
    int boot = argc > 1 && strcmp(argv[1], "--boot") == 0;
    if (boot) {
        if (boot_says_text()) return 0;
        int other = local_connect(GUI_SERVICE);
        if (other >= 0) { /* one is running already */
            close(other);
            return 0;
        }
    }
    job_leave(); /* (Ctrl+Z at the text console is not for the desktop) */
    if (!itself && !again) return watch_over(argv, argc); /* (again.c) */
    int listener = local_listen(GUI_SERVICE);
    if (listener < 0) {
        if (!boot) printf("desktop: %s\n", last_error());
        return 1;
    }
    int events = display_open(&screen);
    if (events < 0) {
        if (!boot) printf("desktop: cannot use the display: %s\n", last_error());
        close(listener);
        return boot ? 0 : 1;
    }
    proc_nice_set(0, -5); /* (what it starts does not get this) */
    if (measure && argc > 1 && argv[1][0] >= '1' && argv[1][0] <= '9') {
        measure_size(argv[1]);
        argc--, argv++;
    }
    setenv("RDX_DESKTOP", "1"); /* (so the shells in its terminals do not start another) */
    frame = canvas_new(screen.width, screen.height);
    load_settings();
    load_uses();
    load_icons();
    make_wallpaper();
    tray_refresh();
    if (!frame.pixels || !wallpaper.pixels) {
        close(events);
        printf("desktop: not enough memory\n");
        return 1;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) clients[i].fd = -1;
    pointer_x = screen.mouse_x;
    pointer_y = screen.mouse_y;
    touched(0, 0, screen.width, screen.height);
    printf("desktop: running on a %dx%d screen\n", screen.width, screen.height);
    places_begin(again);
    for (int i = boot || again ? 2 : 1; i < argc; i++) launch(argv[i]);
    /* Started at boot with a password set: it has to be typed first. */
    if (boot && !user_id() && gui_lock_has_password()) lock_screen();
    last_input_ms = uptime_ms();
    if (boot) session_restore();
    if (boot) sound_play(SOUND_START);
    if (boot && !locked) { /* nobody has been here yet: show them around */
        char seen[8];
        if (gui_setting("toured", seen, sizeof(seen)) != 0 && file_stat(USES_FILE, NULL, NULL) < 0) launch("tour");
    }

    gfx_helpers(cpu_count() > 4 ? 3 : cpu_count() - 1);
    finder_start();
    if (measure) measure_start();
    u64 last_second = time_now();
    input_event batch[64];
    while (!quit || unsaved_work()) {
        leave_tick();
        if (quit) continue;
        int moving = motion_tick();
        if (measure && measure_tick()) quit = 1;
        if (!blanked) {
            redraw();
            draw_pointer();
        }
        frames_shown();

        places_note();
        pollfd watch[3 + MAX_CLIENTS];
        int who[3 + MAX_CLIENTS];
        int n = 0;
        watch[n] = (pollfd){events, POLLIN, 0};
        who[n++] = -1;
        watch[n] = (pollfd){listener, POLLIN, 0};
        who[n++] = -2;
        if (finder_fd >= 0) {
            watch[n] = (pollfd){finder_fd, POLLIN, 0};
            who[n++] = -3;
        }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].fd >= 0) {
                watch[n] = (pollfd){clients[i].fd, POLLIN, 0};
                who[n++] = i;
            }
        }
        int playing = sound_tick();
        int ready = poll(watch, n, snip_tick(play_tick(moving ? 8 : playing || peek_waits() || tip_at || (panel == TRAY_VOLUME && mix_count) ? 60 : living_wait(250))));
        if (ready == EINTR) continue;

        static u64 levels_at;
        if (panel == TRAY_VOLUME && mix_count && !panel_dragging && uptime_ms() - levels_at >= 60) {
            levels_at = uptime_ms();
            tray_refresh();
        }
        /* The clock in the corner. */
        u64 second = time_now();
        if (second != last_second) {
            last_second = second;
            gadgets_second();
            diary_second();
            if (rec_client >= 0) touch_taskbar();
            memory_tick();
            static char shown_time[12];
            char text[12];
            clock_text(text, sizeof(text), 0);
            if (strcmp(text, shown_time)) {
                strcpy(shown_time, text);
                touch_taskbar();
            }
            if (!panel_dragging) tray_refresh();
            static int was_night;
            if (was_night != night_on()) { /* (evening came, or morning) */
                was_night = night_on();
                touched(0, 0, screen.width, screen.height);
            }
            if (locked && second / 60 != lock_minute) { /* (its clock) */
                lock_minute = second / 60;
                touched(0, 0, screen.width, screen.height);
            }
        }
        if (!locked && lock_after > 0 && uptime_ms() - last_input_ms > (u64)lock_after * 60000) lock_screen();
        if (!blanked && blank_after > 0 && uptime_ms() - last_input_ms > (u64)blank_after * 60000) {
            /* Black until something is pressed or moved. */
            blanked = 1;
            canvas whole = {frame.pixels, screen.width, screen.height, frame.stride};
            fill_rect(&whole, 0, 0, screen.width, screen.height, 0);
            show_part( 0, 0, screen.width, screen.height);
        }
        clips_look();
        expire_toasts();
        places_tick();
        stuck_tick();
        peek_tick();
        bar_look();
        slides_tick();
        living_tick(moving);
        tiles_tick();
        usage_tick();
        shape_pointer(); /* (a window may have come or gone under it) */
        files_tick();
        tip_tick();
        if (panel_until && uptime_ms() > panel_until) close_panel();
        if (ready <= 0) continue;

        for (int i = 0; i < n; i++) {
            if (!watch[i].revents) continue;
            if (who[i] == -1) {
                int count = read_events(events, batch, 64);
                if (count > 0) last_input_ms = uptime_ms();
                if (count > 0 && blanked) { /* (that input only wakes the screen) */
                    blanked = 0;
                    touched(0, 0, screen.width, screen.height);
                    continue;
                }
                for (int k = 0; k < count; k++) {
                    if (batch[k].kind == EVENT_MOUSE) mouse_event(&batch[k]);
                    else if (batch[k].kind == EVENT_KEY) key_event((int)batch[k].code);
                    else if (batch[k].kind == EVENT_RAW) raw_event(&batch[k]);
                    else if (batch[k].kind == EVENT_WHEEL) wheel_event(&batch[k]);
                    else if (batch[k].kind == EVENT_MODIFIERS) mods = (int)batch[k].code;
                    else if (batch[k].kind == EVENT_SHOWN) { /* the system had the screen for a question */
                        last_input_ms = uptime_ms();
                        load_settings();
                        touched(0, 0, screen.width, screen.height);
                    }
                }
            } else if (who[i] == -3) {
                finder_heard();
            } else if (who[i] == -2) {
                int fd = local_accept(listener);
                int slot = -1;
                for (int k = 0; k < MAX_CLIENTS && slot < 0; k++) {
                    if (clients[k].fd < 0) slot = k;
                }
                if (fd >= 0 && slot >= 0) {
                    memset(&clients[slot], 0, sizeof(clients[slot]));
                    clients[slot].fd = fd;
                } else if (fd >= 0) {
                    close(fd); /* too many programs */
                }
            } else if (clients[who[i]].fd >= 0) {
                read_client(who[i]);
            }
        }
    }

    stickies_save();
    if (quit >= 2) session_save();
    usage_save();
    /* Log out: every program loses its connection (and so its windows and
       usually itself), and the console gets the screen back. */
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].fd < 0) continue;
        send_to(i, MSG_BYE, 0, 0, 0, 0, NULL); /* (or it would wait for the desktop to come back) */
        drop_client(i);
    }
    vault_lock();
    shm_unlink(PLACES);
    close(listener);
    close(events);
    unsetenv("RDX_DESKTOP");
    if (quit == 2) {
        printf("desktop: restarting\n");
        reboot();
    } else if (quit == 3) {
        printf("desktop: shutting down\n");
        shutdown();
    }
    printf("desktop: logged out\n");
    return 0;
}
