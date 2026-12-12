/* desktop - the RDX window server: windows, a taskbar, a start menu,
   desktop icons and the mouse pointer.

   It takes over the display (the text console comes back when it exits)
   and listens for programs on the local connection name "desktop" (see
   gui.h). Each window's pixels live in shared memory: the program draws,
   says which part changed, and the desktop copies it onto the screen
   together with the title bars, the taskbar and the pointer.

   Using it:
     * the RDX button opens the start menu: programs, and Log out, Restart,
       Shut down; the icons on the left start programs with a double click;
     * the taskbar lists the open windows: a click brings one to the front,
       or hides it (minimises) if it is in front already;
     * drag a window by its title bar; its buttons minimise, maximise and
       close it; a double click on the title bar maximises it too; windows
       that can change size have a grip in their bottom right corner;
     * with no window selected (click the background), keys work as
       shortcuts: t terminal, f files, b browser, e editor, p paint,
       c calculator, g mines, m monitor, s settings, q log out.

   Usage: desktop [--boot] [program...]    starts those programs once it is up
   --boot is how the shell starts it after startup.rc: it does nothing if
   the machine was started for the text console (/proc/boot says "text"),
   if there is no screen, or if a desktop is running already. */
#include "gui.h"

#define MAX_WINDOWS 32
#define MAX_CLIENTS 24
#define TITLE_H 26
#define BORDER 1
#define TASKBAR_H 36
#define GRIP 14

#define COLOR_TITLE 0x2B3245
#define COLOR_TITLE_FOCUS 0x3D5A99
#define COLOR_BORDER 0x151922
#define COLOR_TASKBAR 0x161A24
#define COLOR_BUTTON 0x262C3B
#define COLOR_BUTTON_HOVER 0x343C50
#define COLOR_BUTTON_ACTIVE 0x3D5A99
#define COLOR_TEXT 0xE6E9EF
#define COLOR_DIM 0x8A92A6
#define COLOR_MENU 0x1D2230
#define COLOR_MENU_HOVER 0x3D5A99

typedef struct {
    int used;
    unsigned id;
    int client;   /* which connection owns it */
    int x, y;     /* top left of the content area, on the screen */
    int w, h;     /* content size */
    int resizable;
    int minimized;
    int maximized, saved_x, saved_y, saved_w, saved_h; /* (where it was before) */
    unsigned generation; /* how many times its pixels were replaced (resizing) */
    char title[40];
    char shm[48];
    canvas content;
} Window;

typedef struct {
    int fd; /* -1: slot free */
    unsigned char buf[sizeof(gui_message)];
    int have;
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
static int menu_open;                       /* the start menu is showing */
static int hover_item = -1;                 /* the menu item under the pointer */
static int quit;                            /* 1 log out, 2 restart, 3 shut down */
static u64 last_click_ms;                   /* for double clicks */
static int last_click_x, last_click_y, last_click_what = -1;

/* The part of the screen that needs drawing again. */
static int dirty_x0, dirty_y0, dirty_x1, dirty_y1, dirty_any;

static void touched(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (!dirty_any) {
        dirty_x0 = x;
        dirty_y0 = y;
        dirty_x1 = x + w;
        dirty_y1 = y + h;
        dirty_any = 1;
        return;
    }
    if (x < dirty_x0) dirty_x0 = x;
    if (y < dirty_y0) dirty_y0 = y;
    if (x + w > dirty_x1) dirty_x1 = x + w;
    if (y + h > dirty_y1) dirty_y1 = y + h;
}

static void touch_taskbar(void) { touched(0, screen.height - TASKBAR_H, screen.width, TASKBAR_H); }

/* ---------------------------------------------------------------- programs */

/* What the start menu, the icons and the shortcut keys start. */
typedef struct {
    const char *label;
    const char *command;
    char key;       /* its shortcut, with no window selected */
    char letter;    /* on its icon */
    unsigned color; /* the icon's */
} App;

static const App APPS[] = {
    {"Terminal", "terminal", 't', '>', 0x2E3440},
    {"Files", "files", 'f', 'F', 0xD08C2E},
    {"Web browser", "browser", 'b', 'W', 0x2E7DD0},
    {"Text editor", "notepad", 'e', 'E', 0x4CA36A},
    {"Paint", "paint", 'p', 'P', 0xD0507A},
    {"Calculator", "calc", 'c', '=', 0x8E5BC4},
    {"Mines", "mines", 'g', '*', 0x2E8B57},
    {"System monitor", "monitor", 'm', 'M', 0xC4505B},
    {"Control panel", "control", 's', 'C', 0x5B6B82},
};
#define APP_COUNT (int)(sizeof(APPS) / sizeof(APPS[0]))

/* The menu: the programs, a gap, then these. */
static const char *POWER[] = {"Lock", "Log out", "Restart", "Shut down"};
#define POWER_COUNT 4
#define MENU_ITEM_H 28
#define MENU_W 220
#define MENU_GAP 10

static void load_settings(void);
static void load_icons(void);
static void make_wallpaper(void);
static void lock_screen(void);

/* Text programs get a terminal window of their own (see gui_launch). */
static void add_toast(const char *text);

static void launch(const char *program) {
    if (gui_launch(program) < 0) {
        printf("desktop: cannot start %s\n", program);
        char text[96];
        snprintf(text, sizeof(text), "Could not start %s: %s", program, last_error());
        add_toast(text);
    }
}

/* ---------------------------------------------------------------- geometry */

static int work_height(void) { return screen.height - TASKBAR_H; }

static void outer_rect(const Window *w, int *x, int *y, int *width, int *height) {
    *x = w->x - BORDER;
    *y = w->y - TITLE_H - BORDER;
    *width = w->w + 2 * BORDER;
    *height = w->h + TITLE_H + 2 * BORDER;
}

static void touch_window(const Window *w) {
    int x, y, width, height;
    outer_rect(w, &x, &y, &width, &height);
    touched(x, y, width, height);
}

static int inside(int px, int py, int x, int y, int w, int h) { return px >= x && py >= y && px < x + w && py < y + h; }

/* The buttons at the right of a title bar: 0 close, 1 maximise, 2 minimise. */
static int title_button(const Window *w, int which, int *x, int *y, int *size) {
    *size = TITLE_H - 8;
    int slot = which;
    if (which == 2 && !w->resizable) slot = 1; /* (no maximise button: minimise moves over) */
    if (which == 1 && !w->resizable) return 0;
    *x = w->x + w->w - (*size + 4) * (slot + 1);
    *y = w->y - TITLE_H + 4;
    return 1;
}

static int on_grip(const Window *w, int px, int py) {
    return w->resizable && !w->maximized && inside(px, py, w->x + w->w - GRIP, w->y + w->h - GRIP, GRIP, GRIP);
}

/* Topmost visible window under a point, or -1. */
static int window_at(int px, int py) {
    for (int i = window_count - 1; i >= 0; i--) {
        const Window *w = &windows[order[i]];
        if (w->minimized) continue;
        int x, y, width, height;
        outer_rect(w, &x, &y, &width, &height);
        if (inside(px, py, x, y, width, height)) return order[i];
    }
    return -1;
}

/* ---------------------------------------------------------------- talking to programs */

static void send_to(int client, unsigned type, unsigned window, int a, int b, int c, const char *text) {
    if (client < 0 || clients[client].fd < 0) return;
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = type;
    m.window = window;
    m.a = a;
    m.b = b;
    m.c = c;
    if (text) {
        for (int i = 0; text[i] && i < 39; i++) m.text[i] = text[i];
    }
    /* A program that has stopped reading must not stall the desktop: if
       its connection is full, the message is dropped. */
    pollfd p = {clients[client].fd, POLLOUT, 0};
    if (poll(&p, 1, 0) == 1 && (p.revents & POLLOUT)) fd_write(clients[client].fd, &m, sizeof(m));
}

static int top_visible(void) {
    for (int i = window_count - 1; i >= 0; i--)
        if (!windows[order[i]].minimized) return order[i];
    return -1;
}

static void set_focus(int slot) {
    if (slot == focused) return;
    if (focused >= 0 && windows[focused].used) {
        send_to(windows[focused].client, MSG_FOCUS, windows[focused].id, 0, 0, 0, NULL);
        touch_window(&windows[focused]);
    }
    focused = slot;
    if (slot >= 0) {
        send_to(windows[slot].client, MSG_FOCUS, windows[slot].id, 1, 0, 0, NULL);
        touch_window(&windows[slot]);
    }
    touch_taskbar();
}

static void raise_window(int slot) {
    int at = -1;
    for (int i = 0; i < window_count; i++) {
        if (order[i] == slot) at = i;
    }
    if (at < 0) return;
    for (int i = at; i < window_count - 1; i++) order[i] = order[i + 1];
    order[window_count - 1] = slot;
    if (windows[slot].minimized) {
        windows[slot].minimized = 0;
        touch_taskbar();
    }
    touch_window(&windows[slot]);
    set_focus(slot);
}

static void minimize(int slot) {
    Window *w = &windows[slot];
    touch_window(w);
    w->minimized = 1;
    if (dragging == slot) dragging = -1;
    if (sizing == slot) sizing = -1;
    if (mouse_target == slot) mouse_target = -1;
    if (focused == slot) {
        focused = -1;
        send_to(w->client, MSG_FOCUS, w->id, 0, 0, 0, NULL);
        int next = top_visible();
        if (next >= 0) set_focus(next);
    }
    touch_taskbar();
}

static void forget_popup_window(int slot);

static void remove_window(int slot) {
    Window *w = &windows[slot];
    if (!w->used) return;
    forget_popup_window(slot);
    touch_window(w);
    shm_close(w->content.pixels);
    shm_unlink(w->shm);
    w->used = 0;
    int j = 0;
    for (int i = 0; i < window_count; i++) {
        if (order[i] != slot) order[j++] = order[i];
    }
    window_count = j;
    if (dragging == slot) dragging = -1;
    if (sizing == slot) sizing = -1;
    if (mouse_target == slot) mouse_target = -1;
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
    if (slot < 0) return; /* no room: the program's gui_window_new will wait in vain... */
    Window *w = &windows[slot];
    memset(w, 0, sizeof(*w));
    w->id = next_id++;
    w->client = client;
    w->resizable = m->c & 1;
    w->w = m->a < 40 ? 40 : m->a > screen.width - 2 * BORDER ? screen.width - 2 * BORDER : m->a;
    w->h = m->b < 20 ? 20 : m->b > work_height() - TITLE_H - 2 * BORDER ? work_height() - TITLE_H - 2 * BORDER : m->b;
    memcpy(w->title, m->text, sizeof(w->title));
    w->title[39] = 0;
    pixels_name(w);
    unsigned *pixels = shm_open(w->shm, (size_t)w->w * (size_t)w->h * 4);
    if (!pixels) return;
    w->content.pixels = pixels;
    w->content.width = w->content.stride = w->w;
    w->content.height = w->h;
    fill_rect(&w->content, 0, 0, w->w, w->h, 0xFFFFFF);
    /* Cascade new windows down and to the right, within the screen: the
       first place in the cascade where no other window's corner already is,
       so a new window never hides exactly behind or on top of another. */
    for (int step = 0; step < 16; step++) {
        int x = 120 + (step % 8) * 32 + (step / 8) * 200, y = 40 + (step % 8) * 28 + TITLE_H;
        if (x + w->w + BORDER > screen.width) x = screen.width - w->w - BORDER;
        if (y + w->h + BORDER > work_height()) y = work_height() - w->h - BORDER;
        if (x < BORDER) x = BORDER;
        if (y < TITLE_H + BORDER) y = TITLE_H + BORDER;
        int taken = 0;
        for (int i = 0; i < window_count && !taken; i++) {
            const Window *o = &windows[order[i]];
            if (!o->minimized && !o->maximized && o->x - x < 16 && x - o->x < 16 && o->y - y < 16 && y - o->y < 16) taken = 1;
        }
        w->x = x;
        w->y = y;
        if (!taken) break;
    }
    w->used = 1;
    order[window_count++] = slot;
    send_to(client, MSG_CREATED, w->id, w->w, w->h, 0, w->shm);
    raise_window(slot);
}

/* Give a window new pixels of another size; the program is told
   (MSG_RESIZED) and draws into them. Until it does, they show what the old
   ones had, as far as it reaches. */
static void resize_window(int slot, int x, int y, int width, int height) {
    Window *w = &windows[slot];
    width = clamp_w(width);
    height = clamp_h(height);
    touch_window(w);
    if (width != w->w || height != w->h) {
        char old_name[48];
        strcpy(old_name, w->shm);
        canvas old = w->content;
        w->generation++;
        pixels_name(w);
        unsigned *pixels = shm_open(w->shm, (size_t)width * (size_t)height * 4);
        if (!pixels) { /* no memory: it stays as it was */
            w->generation--;
            pixels_name(w);
            return;
        }
        canvas now = {pixels, width, height, width};
        fill_rect(&now, 0, 0, width, height, 0xFFFFFF);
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

static void toggle_maximize(int slot) {
    Window *w = &windows[slot];
    if (!w->resizable) return;
    if (w->maximized) {
        w->maximized = 0;
        resize_window(slot, w->saved_x, w->saved_y, w->saved_w, w->saved_h);
    } else {
        w->saved_x = w->x;
        w->saved_y = w->y;
        w->saved_w = w->w;
        w->saved_h = w->h;
        w->maximized = 1;
        resize_window(slot, BORDER, TITLE_H + BORDER, screen.width - 2 * BORDER, work_height() - TITLE_H - 2 * BORDER);
    }
}

/* ---------------------------------------------------------------- notifications */

/* Shown in the bottom right corner, newest lowest, for a few seconds (a
   click puts one away sooner). */
#define TOASTS 4
#define TOAST_W 340
#define TOAST_LINES 5
#define TOAST_MS 6000

typedef struct {
    char lines[TOAST_LINES][44];
    int line_count;
    u64 until;
} Toast;

static Toast toasts[TOASTS];
static int toast_count;
static char notify_text[MAX_CLIENTS][GUI_NOTIFY_MAX + 40]; /* pieces arriving */

static int toast_h(const Toast *t) { return 16 + t->line_count * CHAR_HEIGHT; }

/* The whole stack's area (to redraw it). */
static void touch_toasts(void) {
    int h = 0;
    for (int i = 0; i < toast_count; i++) h += toast_h(&toasts[i]) + 8;
    touched(screen.width - TOAST_W - 16, work_height() - h - 8, TOAST_W + 16, h + 8);
}

static void add_toast(const char *text) {
    touch_toasts();
    if (toast_count == TOASTS) { /* full: the oldest goes */
        memmove(&toasts[0], &toasts[1], sizeof(Toast) * (TOASTS - 1));
        toast_count--;
    }
    Toast *t = &toasts[toast_count++];
    memset(t, 0, sizeof(*t));
    /* Word-wrapped into lines that fit. */
    int room = (TOAST_W - 24) / CHAR_WIDTH;
    if (room > 43) room = 43;
    const char *p = text;
    while (*p && t->line_count < TOAST_LINES) {
        int n = 0;
        while (p[n] && p[n] != '\n' && n < room) n++;
        if (p[n] && p[n] != '\n' && n == room) { /* break at the last space, if there is one */
            int k = n;
            while (k > 0 && p[k] != ' ') k--;
            if (k > 0) n = k;
        }
        memcpy(t->lines[t->line_count], p, (size_t)n);
        t->lines[t->line_count++][n] = 0;
        p += n;
        while (*p == ' ' || *p == '\n') p++;
    }
    if (!t->line_count) t->line_count = 1;
    t->until = uptime_ms() + TOAST_MS;
    touch_toasts();
}

static void remove_toast(int i) {
    touch_toasts();
    memmove(&toasts[i], &toasts[i + 1], sizeof(Toast) * (size_t)(toast_count - i - 1));
    toast_count--;
}

static void expire_toasts(void) {
    u64 now = uptime_ms();
    for (int i = 0; i < toast_count;) {
        if (now >= toasts[i].until) remove_toast(i);
        else i++;
    }
}

/* Where toast i is (the newest is at the bottom). */
static void toast_rect(int i, int *x, int *y, int *w, int *h) {
    int bottom = work_height() - 8;
    for (int k = toast_count - 1; k > i; k--) bottom -= toast_h(&toasts[k]) + 8;
    *w = TOAST_W;
    *h = toast_h(&toasts[i]);
    *x = screen.width - TOAST_W - 10;
    *y = bottom - *h;
}

static int toast_at(int px, int py) {
    for (int i = 0; i < toast_count; i++) {
        int x, y, w, h;
        toast_rect(i, &x, &y, &w, &h);
        if (inside(px, py, x, y, w, h)) return i;
    }
    return -1;
}

static void draw_toasts(canvas *v, int ox, int oy) {
    for (int i = 0; i < toast_count; i++) {
        int x, y, w, h;
        toast_rect(i, &x, &y, &w, &h);
        fill_rect(v, x + 3 + ox, y + 3 + oy, w, h, 0x05070B);
        fill_rect(v, x + ox, y + oy, w, h, 0x0E1118);
        fill_rect(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, COLOR_MENU);
        fill_rect(v, x + 1 + ox, y + 1 + oy, 4, h - 2, COLOR_BUTTON_ACTIVE);
        for (int l = 0; l < toasts[i].line_count; l++)
            draw_text(v, x + 14 + ox, y + 8 + l * CHAR_HEIGHT + oy, toasts[i].lines[l], COLOR_TEXT);
    }
}

static void notify_piece(int client, const gui_message *m) {
    char *buf = notify_text[client];
    if (m->a < 0 || m->a > GUI_NOTIFY_MAX / 39) return;
    if (m->a == 0) buf[0] = 0;
    char piece[40];
    memcpy(piece, m->text, 39);
    piece[39] = 0;
    size_t at = (size_t)m->a * 39;
    if (strlen(buf) != at) return; /* (a piece went missing) */
    strcpy(buf + at, piece);
    if (m->c) add_toast(buf);
}

static void handle_message(int client, const gui_message *m) {
    int slot = m->type == MSG_CREATE ? -1 : find_window(client, m->window);
    switch (m->type) {
    case MSG_CREATE:
        create_window(client, m);
        break;
    case MSG_UPDATE:
        if (slot >= 0 && !windows[slot].minimized) touched(windows[slot].x + m->a, windows[slot].y + m->b, m->c, m->d);
        break;
    case MSG_TITLE:
        if (slot >= 0) {
            memcpy(windows[slot].title, m->text, sizeof(windows[slot].title));
            windows[slot].title[39] = 0;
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
        load_icons();
        make_wallpaper();
        touched(0, 0, screen.width, screen.height);
        break;
    case MSG_POWER:
        if (m->a == GUI_LOCK) lock_screen();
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

/* Text drawn bigger: each pixel of the font becomes a scale x scale block. */
static void draw_big(canvas *c, int x, int y, const char *text, int scale, unsigned color) {
    canvas glyph = canvas_new(CHAR_WIDTH, CHAR_HEIGHT);
    if (!glyph.pixels) return;
    for (; *text; text++, x += CHAR_WIDTH * scale) {
        fill_rect(&glyph, 0, 0, CHAR_WIDTH, CHAR_HEIGHT, 0);
        draw_char(&glyph, 0, 0, *text, 1);
        for (int gy = 0; gy < CHAR_HEIGHT; gy++)
            for (int gx = 0; gx < CHAR_WIDTH; gx++)
                if (glyph.pixels[gy * CHAR_WIDTH + gx]) fill_rect(c, x + gx * scale, y + gy * scale, scale, scale, color);
    }
    free(glyph.pixels);
}

static unsigned shade(unsigned color, int percent) {
    int r = (int)(color >> 16 & 255) * percent / 100, g = (int)(color >> 8 & 255) * percent / 100, b = (int)(color & 255) * percent / 100;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (unsigned)(r << 16 | g << 8 | b);
}

/* A rounded-looking tile with the program's first letter. */
static void draw_tile(canvas *c, int x, int y, int size, unsigned color, char letter) {
    fill_rect(c, x + 2, y, size - 4, size, color);
    fill_rect(c, x, y + 2, size, size - 4, color);
    fill_rect(c, x + 2, y + 2, size - 4, (size - 4) / 2, shade(color, 115));
    char text[2] = {letter, 0};
    int scale = size >= 40 ? 2 : 1;
    draw_big(c, x + (size - CHAR_WIDTH * scale) / 2, y + (size - CHAR_HEIGHT * scale) / 2, text, scale, 0xFFFFFF);
}

#define ICON_SIZE 44
#define ICON_CELL_W 96
#define ICON_CELL_H 82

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
    *y = 14 + icon_row[i] * ICON_CELL_H;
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

/* An icon's name (made to fit under it), letter and colour. A file's
   shows its kind: a folder, a program, a picture, a web page or text. */
static void icon_look(int i, char *label, char *letter, unsigned *color) {
    if (i < APP_COUNT) {
        strcpy(label, APPS[i].label);
        *letter = APPS[i].letter;
        *color = APPS[i].color;
        return;
    }
    const char *path = shortcut[i - APP_COUNT];
    const char *name = strrchr(path, '/');
    name = name && name[1] ? name + 1 : path;
    int n = (int)strlen(name), room = ICON_CELL_W / CHAR_WIDTH;
    if (n <= room) {
        strcpy(label, name);
    } else {
        memcpy(label, name, (size_t)(room - 2));
        strcpy(label + room - 2, "..");
    }
    *letter = (char)toupper((unsigned char)name[0]);
    *color = 0x6F7A90; /* text */
    if (file_stat(path, NULL, NULL) == 1) {
        *letter = '/';
        *color = 0x3D7DFF;
    } else if (ends_with_any_case(name, ".exe")) {
        *color = 0x30A46C;
    } else if (ends_with_any_case(name, ".png") || ends_with_any_case(name, ".jpg") || ends_with_any_case(name, ".jpeg") ||
               ends_with_any_case(name, ".gif") || ends_with_any_case(name, ".bmp") || ends_with_any_case(name, ".ppm")) {
        *letter = '#';
        *color = 0xB0569E;
    } else if (ends_with_any_case(name, ".html") || ends_with_any_case(name, ".htm")) {
        *letter = '@';
        *color = 0x2E7DD0;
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
    touched(0, 0, screen.width, work_height());
}

static int icon_at(int px, int py) {
    for (int i = 0; i < icon_count(); i++) {
        int x, y;
        icon_cell(i, &x, &y);
        if (inside(px, py, x, y, ICON_CELL_W, ICON_CELL_H - 6)) return i;
    }
    return -1;
}


/* The backgrounds (see DESKTOP_SETTINGS): a colour at the top fading to
   one at the bottom, and the colour of the big RDX on it. */
static const unsigned BACKGROUNDS[DESKTOP_BACKGROUNDS][3] = {
    {0x121830, 0x3A2262, 0x2E3A5C}, /* midnight */
    {0x0F3B5F, 0x1C7C8C, 0x2C6F8C}, /* ocean */
    {0x13301F, 0x3E6B3A, 0x2F5A36}, /* forest */
    {0x3B1E40, 0xC2664A, 0x8A4250}, /* sunset */
    {0x1E2024, 0x4A4F59, 0x3A3E47}, /* graphite */
    {0x4C6EA8, 0xD9A9B8, 0x8C9CC8}, /* dawn */
};
static int background;
static int lock_after; /* minutes with no input before the screen locks; 0: never */
static int clock24 = 1;          /* the clock: 24-hour, or 12-hour with am/pm */
static int double_click_ms = 450; /* how quick two clicks must be to count as a double click */
static int wheel_speed = 1;      /* the wheel's steps are multiplied by this */
static int blank_after;          /* minutes with no input before the screen goes black; 0: never */
static int blanked;              /* the screen is black until the next input */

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

static void load_settings(void) {
    char text[512];
    background = 0;
    lock_after = 0;
    if (gui_setting("background", text, sizeof(text)) == 0) background = atoi(text);
    if (background < 0 || background >= DESKTOP_BACKGROUNDS) background = 0;
    if (gui_setting("lock_after", text, sizeof(text)) == 0) lock_after = atoi(text);
    if (lock_after < 0) lock_after = 0;
    clock24 = gui_setting("clock24", text, sizeof(text)) == 0 ? atoi(text) != 0 : 1;
    double_click_ms = gui_setting("double_click_ms", text, sizeof(text)) == 0 ? atoi(text) : 450;
    if (double_click_ms < 150 || double_click_ms > 1500) double_click_ms = 450;
    wheel_speed = gui_setting("wheel_speed", text, sizeof(text)) == 0 ? atoi(text) : 1;
    blank_after = gui_setting("blank_after", text, sizeof(text)) == 0 ? atoi(text) : 0;
    if (blank_after < 0) blank_after = 0;
    if (wheel_speed < 1 || wheel_speed > 5) wheel_speed = 1;
}

static unsigned mix(unsigned a, unsigned b, int t) { /* t: 0..255 */
    unsigned out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int x = (int)(a >> shift & 255), y = (int)(b >> shift & 255);
        out |= (unsigned)(x + (y - x) * t / 255) << shift;
    }
    return out;
}

static void make_wallpaper(void) {
    if (!wallpaper.pixels) wallpaper = canvas_new(screen.width, screen.height);
    if (!wallpaper.pixels) return;
    const unsigned *bg = BACKGROUNDS[background];
    for (int y = 0; y < screen.height; y++) fill_rect(&wallpaper, 0, y, screen.width, 1, mix(bg[0], bg[1], y * 255 / screen.height));
    int scale = screen.width >= 1000 ? 10 : 6;
    int w = 3 * CHAR_WIDTH * scale;
    draw_big(&wallpaper, (screen.width - w) / 2, work_height() / 2 - CHAR_HEIGHT * scale / 2 - 20, "RDX", scale, bg[2]);
    /* The icons. */
    for (int i = 0; i < icon_count(); i++) {
        int x, y;
        icon_cell(i, &x, &y);
        char label[SHORTCUT_MAX], letter;
        unsigned color;
        icon_look(i, label, &letter, &color);
        draw_tile(&wallpaper, x + (ICON_CELL_W - ICON_SIZE) / 2, y + 4, ICON_SIZE, color, letter);
        int tw = (int)strlen(label) * CHAR_WIDTH;
        int tx = x + (ICON_CELL_W - tw) / 2;
        draw_text(&wallpaper, tx + 1, y + ICON_SIZE + 11, label, 0x000000); /* (a shadow, to read on any background) */
        draw_text(&wallpaper, tx, y + ICON_SIZE + 10, label, COLOR_TEXT);
    }
}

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

static void draw_window(canvas *v, const Window *w, int ox, int oy) {
    int x, y, width, height;
    outer_rect(w, &x, &y, &width, &height);
    int active = focused == (int)(w - windows);
    fill_rect(v, x + ox, y + oy, width, height, COLOR_BORDER);
    fill_rect(v, w->x + ox, w->y - TITLE_H + oy, w->w, TITLE_H, active ? COLOR_TITLE_FOCUS : COLOR_TITLE);
    /* The title, cut short before the buttons. */
    int room = (w->w - 16 - (TITLE_H - 4) * 3) / CHAR_WIDTH;
    char title[40];
    int n = 0;
    for (; w->title[n] && n < room && n < 39; n++) title[n] = w->title[n];
    title[n] = 0;
    draw_text(v, w->x + 8 + ox, w->y - TITLE_H + (TITLE_H - CHAR_HEIGHT) / 2 + oy, title, active ? COLOR_TEXT : COLOR_DIM);
    for (int b = 0; b < 3; b++) {
        int bx, by, size;
        if (!title_button(w, b, &bx, &by, &size)) continue;
        int over = inside(pointer_x, pointer_y, bx, by, size, size);
        unsigned bg = b == 0 ? (over ? 0xE04B3A : active ? 0xC0392B : 0x4A5268) : over ? COLOR_BUTTON_HOVER : active ? 0x4A69AA : 0x3A4257;
        fill_rect(v, bx + ox, by + oy, size, size, bg);
        draw_button_glyph(v, bx + ox, by + oy, size, b, COLOR_TEXT);
    }
    blit(v, w->x + ox, w->y + oy, &w->content, 0, 0, w->w, w->h);
    if (w->resizable && !w->maximized) { /* the grip: three short diagonals */
        int gx = w->x + w->w - GRIP + ox, gy = w->y + w->h - GRIP + oy;
        for (int k = 0; k < 3; k++)
            for (int i = 0; i <= 4 + k * 4; i++) fill_rect(v, gx + GRIP - 2 - i, gy + GRIP - 6 - k * 4 + i, 1, 1, 0x8A92A6);
    }
}

#define START_W 64
#define WINDOW_BUTTON_W 160

static void draw_taskbar(canvas *v, int ox, int oy) {
    int y0 = work_height();
    fill_rect(v, ox, y0 + oy, screen.width, TASKBAR_H, COLOR_TASKBAR);
    fill_rect(v, ox, y0 + oy, screen.width, 1, 0x2E3445);
    /* The start button. */
    int over = inside(pointer_x, pointer_y, 6, y0 + 4, START_W, TASKBAR_H - 8);
    fill_rect(v, 6 + ox, y0 + 4 + oy, START_W, TASKBAR_H - 8, menu_open ? COLOR_BUTTON_ACTIVE : over ? COLOR_BUTTON_HOVER : 0x2D3A5C);
    draw_text(v, 6 + (START_W - 3 * CHAR_WIDTH) / 2 + ox, y0 + (TASKBAR_H - CHAR_HEIGHT) / 2 + oy, "RDX", COLOR_TEXT);
    int x = 6 + START_W + 12;
    for (int i = 0; i < window_count && x + WINDOW_BUTTON_W < screen.width - 90; i++, x += WINDOW_BUTTON_W + 4) {
        const Window *w = &windows[order[i]];
        unsigned bg = order[i] == focused ? COLOR_BUTTON_ACTIVE : w->minimized ? 0x1E222E : COLOR_BUTTON;
        fill_rect(v, x + ox, y0 + 4 + oy, WINDOW_BUTTON_W, TASKBAR_H - 8, bg);
        char label[19];
        int n = 0;
        for (; w->title[n] && n < 18; n++) label[n] = w->title[n];
        label[n] = 0;
        draw_text(v, x + 8 + ox, y0 + (TASKBAR_H - CHAR_HEIGHT) / 2 + oy, label, w->minimized ? COLOR_DIM : COLOR_TEXT);
    }
    /* The time (in the time zone set in the Control panel). */
    char now[24];
    clock_text(now, sizeof(now), 1);
    int tw = (int)strlen(now) * CHAR_WIDTH;
    draw_text(v, screen.width - tw - 10 + ox, y0 + (TASKBAR_H - CHAR_HEIGHT) / 2 + oy, now, COLOR_TEXT);
}

/* The window whose taskbar button is at x, or -1; *start: the start button. */
static int taskbar_hit(int px, int *start) {
    *start = px >= 6 && px < 6 + START_W;
    int x = 6 + START_W + 12;
    for (int i = 0; i < window_count && x + WINDOW_BUTTON_W < screen.width - 90; i++, x += WINDOW_BUTTON_W + 4)
        if (px >= x && px < x + WINDOW_BUTTON_W) return order[i];
    return -1;
}

/* ---------------------------------------------------------------- the start menu */

static int menu_items(void) { return APP_COUNT + POWER_COUNT; }

static void menu_rect(int *x, int *y, int *w, int *h) {
    *w = MENU_W;
    *h = 40 + menu_items() * MENU_ITEM_H + MENU_GAP + 8;
    *x = 6;
    *y = work_height() - *h;
}

static void menu_item_rect(int i, int *x, int *y, int *w, int *h) {
    int mx, my, mw, mh;
    menu_rect(&mx, &my, &mw, &mh);
    *x = mx + 4;
    *y = my + 40 + i * MENU_ITEM_H + (i >= APP_COUNT ? MENU_GAP : 0);
    *w = mw - 8;
    *h = MENU_ITEM_H;
}

static int menu_item_at(int px, int py) {
    for (int i = 0; i < menu_items(); i++) {
        int x, y, w, h;
        menu_item_rect(i, &x, &y, &w, &h);
        if (inside(px, py, x, y, w, h)) return i;
    }
    return -1;
}

static void touch_menu(void) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    touched(x, y, w, h);
}

static void draw_menu(canvas *v, int ox, int oy) {
    int x, y, w, h;
    menu_rect(&x, &y, &w, &h);
    fill_rect(v, x + ox, y + oy, w, h, 0x0E1118);
    fill_rect(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, COLOR_MENU);
    fill_rect(v, x + 1 + ox, y + 1 + oy, w - 2, 32, 0x2D3A5C);
    draw_text(v, x + 12 + ox, y + 9 + oy, "RDX", COLOR_TEXT);
    for (int i = 0; i < menu_items(); i++) {
        int ix, iy, iw, ih;
        menu_item_rect(i, &ix, &iy, &iw, &ih);
        if (i == hover_item) fill_rect(v, ix + ox, iy + oy, iw, ih, COLOR_MENU_HOVER);
        int text_x = ix + 10;
        const char *label;
        if (i < APP_COUNT) {
            draw_tile(v, ix + 6 + ox, iy + 4 + oy, ih - 8, APPS[i].color, APPS[i].letter);
            text_x = ix + ih + 6;
            label = APPS[i].label;
        } else {
            label = POWER[i - APP_COUNT];
            text_x = ix + 12;
        }
        draw_text(v, text_x + ox, iy + (ih - CHAR_HEIGHT) / 2 + oy, label, i >= APP_COUNT ? 0xF0C8C8 : COLOR_TEXT);
    }
    int sx, sy, sw, sh;
    menu_item_rect(APP_COUNT, &sx, &sy, &sw, &sh);
    fill_rect(v, sx + ox, sy - MENU_GAP / 2 - 1 + oy, sw, 1, 0x343C50);
}

static void set_menu(int open) {
    if (menu_open == open) return;
    touch_menu();
    menu_open = open;
    hover_item = -1;
    touch_menu();
    touch_taskbar();
}

static void menu_choose(int item) {
    set_menu(0);
    if (item < 0) return;
    if (item < APP_COUNT) launch(APPS[item].command);
    else if (item == APP_COUNT) lock_screen();
    else quit = item - APP_COUNT; /* log out, restart, shut down */
}

/* ---------------------------------------------------------------- right-click menus */

/* What a popup item does: start an app (ACT_APP + its index), or one of these. */
enum { ACT_NONE, ACT_WALLPAPER, ACT_RESTORE, ACT_MINIMIZE, ACT_MAXIMIZE, ACT_CLOSE, ACT_SHOW_DESKTOP, ACT_OPEN_ICON, ACT_REMOVE_ICON, ACT_LOCK,
       ACT_APP = 100 };

#define POPUP_MAX 10
#define POPUP_W 200
#define POPUP_ITEM_H 26
#define POPUP_SEPARATOR_H 9

static int popup_open, popup_x, popup_y, popup_count, popup_hover = -1;
static int popup_window = -1; /* the window the menu is about */
static int popup_icon = -1;   /* or the icon */
static const char *popup_label[POPUP_MAX];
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
    touched(x, y, w, h);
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
    if (popup_y + ph > work_height()) popup_y = y - ph; /* (above the pointer, e.g. over the taskbar) */
    if (popup_y < 0) popup_y = 0;
    popup_open = 1;
    popup_hover = -1;
    touch_popup();
}

static void popup_for_desktop(int x, int y) {
    popup_count = 0;
    popup_window = -1;
    popup_icon = -1;
    for (int i = 0; i < APP_COUNT && i < 4; i++) popup_add(APPS[i].label, ACT_APP + i); /* terminal, files, browser, editor */
    popup_add(NULL, ACT_NONE);
    popup_add("Next wallpaper", ACT_WALLPAPER);
    popup_add("Show the desktop", ACT_SHOW_DESKTOP);
    popup_add("Lock the screen", ACT_LOCK);
    for (int i = 0; i < APP_COUNT; i++)
        if (strcmp(APPS[i].command, "control") == 0) popup_add("Control panel", ACT_APP + i);
    show_popup(x, y);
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

static void popup_for_window(int slot, int x, int y) {
    const Window *w = &windows[slot];
    popup_count = 0;
    popup_window = slot;
    popup_icon = -1;
    if (w->minimized) popup_add("Restore", ACT_RESTORE);
    else popup_add("Minimize", ACT_MINIMIZE);
    if (w->resizable) popup_add(w->maximized ? "Restore size" : "Maximize", ACT_MAXIMIZE);
    popup_add(NULL, ACT_NONE);
    popup_add("Close", ACT_CLOSE);
    show_popup(x, y);
}

/* (a window going away takes its menu with it) */
static void forget_popup_window(int slot) {
    if (popup_open && popup_window == slot) close_popup();
}

static void popup_choose(int item) {
    int action = item >= 0 ? popup_action[item] : ACT_NONE, slot = popup_window, icon = popup_icon;
    close_popup();
    if (action >= ACT_APP) {
        launch(APPS[action - ACT_APP].command);
    } else if (action == ACT_OPEN_ICON && icon >= 0 && icon < icon_count()) {
        open_icon(icon);
    } else if (action == ACT_REMOVE_ICON) {
        remove_shortcut(icon);
    } else if (action == ACT_WALLPAPER) {
        background = (background + 1) % DESKTOP_BACKGROUNDS;
        char text[32];
        snprintf(text, sizeof(text), "%d", background);
        gui_setting_set("background", text);
        make_wallpaper();
        touched(0, 0, screen.width, screen.height);
    } else if (action == ACT_LOCK) {
        lock_screen();
    } else if (action == ACT_SHOW_DESKTOP) {
        for (int i = 0; i < window_count; i++)
            if (!windows[order[i]].minimized) minimize(order[i]);
    } else if (slot >= 0 && windows[slot].used) {
        if (action == ACT_RESTORE) raise_window(slot);
        else if (action == ACT_MINIMIZE) minimize(slot);
        else if (action == ACT_MAXIMIZE) {
            raise_window(slot);
            toggle_maximize(slot);
        } else if (action == ACT_CLOSE) send_to(windows[slot].client, MSG_CLOSE, windows[slot].id, 0, 0, 0, NULL);
    }
}

static void draw_popup(canvas *v, int ox, int oy) {
    int x, y, w, h;
    popup_rect(&x, &y, &w, &h);
    fill_rect(v, x + 3 + ox, y + 3 + oy, w, h, 0x05070B); /* a shadow */
    fill_rect(v, x + ox, y + oy, w, h, 0x0E1118);
    fill_rect(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, COLOR_MENU);
    int iy = y + 4;
    for (int i = 0; i < popup_count; i++) {
        int ih = popup_item_h(i);
        if (!popup_label[i]) {
            fill_rect(v, x + 8 + ox, iy + ih / 2 + oy, w - 16, 1, 0x343C50);
        } else {
            if (i == popup_hover) fill_rect(v, x + 4 + ox, iy + oy, w - 8, ih, COLOR_MENU_HOVER);
            unsigned color = popup_action[i] == ACT_CLOSE ? 0xF0C8C8 : COLOR_TEXT;
            draw_text(v, x + 14 + ox, iy + (ih - CHAR_HEIGHT) / 2 + oy, popup_label[i], color);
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
    *row = (y - 14) / ICON_CELL_H;
    if (*col < 0) *col = 0;
    if (*row < 0) *row = 0;
    if (*col >= icon_cols()) *col = icon_cols() - 1;
    if (*row >= icon_rows()) *row = icon_rows() - 1;
}

static void touch_drop_outline(void) {
    touched(12 + icon_drop_col * ICON_CELL_W - 2, 14 + icon_drop_row * ICON_CELL_H - 2, ICON_CELL_W + 4, ICON_CELL_H + 4);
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
            touched(0, 0, screen.width, work_height());
        }
    }
    icon_press = -1;
    icon_dragging = 0;
}

static void draw_drop_outline(canvas *v, int ox, int oy) {
    int x = 12 + icon_drop_col * ICON_CELL_W + ox, y = 14 + icon_drop_row * ICON_CELL_H + oy, w = ICON_CELL_W, h = ICON_CELL_H - 6;
    fill_rect(v, x, y, w, h, 0x3D5A99); /* (a tint would be nicer; a solid box with a hole will do) */
    fill_rect(v, x + 2, y + 2, w - 4, h - 4, 0x1D2230);
    char label[SHORTCUT_MAX], letter;
    unsigned color;
    icon_look(icon_press, label, &letter, &color);
    draw_tile(v, x + (w - ICON_SIZE) / 2, y + 4, ICON_SIZE, color, letter);
    int tw = (int)strlen(label) * CHAR_WIDTH;
    draw_text(v, x + (w - tw) / 2, y + ICON_SIZE + 10, label, COLOR_TEXT);
}

/* ---------------------------------------------------------------- Alt+Tab */

/* While Alt is held after Alt+Tab: the windows, the most recently used
   first, with one picked; letting Alt go brings that one forward. */
static int switching, switch_count, switch_pick;
static int switch_list[MAX_WINDOWS];

#define SWITCH_W 460
#define SWITCH_ROW 32

static void switch_rect(int *x, int *y, int *w, int *h) {
    *w = SWITCH_W;
    *h = 44 + switch_count * SWITCH_ROW + 10;
    *x = (screen.width - *w) / 2;
    *y = (work_height() - *h) / 2;
}

static void touch_switcher(void) {
    int x, y, w, h;
    switch_rect(&x, &y, &w, &h);
    touched(x, y, w + 4, h + 4);
}

static void switch_key(int key) {
    if (key == KEY_SWITCH || key == KEY_SWITCH_BACK) {
        int back = key == KEY_SWITCH_BACK;
        if (!switching) {
            switch_count = 0;
            for (int i = window_count - 1; i >= 0; i--) switch_list[switch_count++] = order[i];
            if (switch_count == 0) return;
            /* The focused window is first; start on the one after it
               (or, going backwards, on the last). */
            switching = 1;
            if (back) switch_pick = switch_count - 1;
            else switch_pick = switch_count > 1 && switch_list[0] == focused ? 1 : 0;
            set_menu(0);
            close_popup();
        } else if (back) {
            switch_pick = (switch_pick + switch_count - 1) % switch_count;
        } else {
            switch_pick = (switch_pick + 1) % switch_count;
        }
        touch_switcher();
    } else if (key == KEY_SWITCH_DONE && switching) {
        touch_switcher();
        switching = 0;
        int slot = switch_list[switch_pick];
        if (windows[slot].used) raise_window(slot);
    }
}

static void draw_switcher(canvas *v, int ox, int oy) {
    int x, y, w, h;
    switch_rect(&x, &y, &w, &h);
    fill_rect(v, x + 4 + ox, y + 4 + oy, w, h, 0x05070B);
    fill_rect(v, x + ox, y + oy, w, h, 0x0E1118);
    fill_rect(v, x + 1 + ox, y + 1 + oy, w - 2, h - 2, COLOR_MENU);
    draw_text(v, x + 14 + ox, y + 14 + oy, "Tab: next   Shift+Tab: back   let go of Alt: choose", COLOR_DIM);
    for (int i = 0; i < switch_count; i++) {
        const Window *win = &windows[switch_list[i]];
        int iy = y + 44 + i * SWITCH_ROW;
        if (i == switch_pick) fill_rect(v, x + 6 + ox, iy + oy, w - 12, SWITCH_ROW - 2, COLOR_MENU_HOVER);
        char label[56];
        snprintf(label, sizeof(label), "%s%s", win->title, win->minimized ? "  (minimized)" : "");
        draw_text(v, x + 18 + ox, iy + (SWITCH_ROW - 2 - CHAR_HEIGHT) / 2 + oy, label, win->minimized && i != switch_pick ? COLOR_DIM : COLOR_TEXT);
    }
}

/* ---------------------------------------------------------------- the lock screen */

/* Locked, the screen shows only the time over the background. With a
   password (set in Settings) it has to be typed to go back; without one,
   a click or a key does. Programs keep running underneath. */
static int locked, lock_has_password, lock_len, lock_wrong;
static char lock_typed[64];
static u64 lock_wait_until, last_input_ms, lock_minute;

static void lock_screen(void) {
    if (locked) return;
    set_menu(0);
    close_popup();
    switching = 0;
    dragging = sizing = mouse_target = icon_press = -1;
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
        if (lock_len) lock_typed[--lock_len] = 0;
    } else if (key == KEY_ESCAPE) {
        lock_len = 0;
        memset(lock_typed, 0, sizeof(lock_typed));
    } else if (key >= 32 && key < 127 && lock_len < (int)sizeof(lock_typed) - 1) {
        lock_typed[lock_len++] = (char)key;
        lock_wrong = 0;
    }
    touched(0, 0, screen.width, screen.height);
}

static void draw_centered(canvas *v, int y, const char *text, unsigned color, int ox, int oy) {
    int w = (int)strlen(text) * CHAR_WIDTH;
    draw_text(v, (screen.width - w) / 2 + ox, y + oy, text, color);
}

static void draw_lock(canvas *v, int ox, int oy) {
    const unsigned *bg = BACKGROUNDS[background];
    int from = -oy, to = -oy + v->height; /* (only the rows being redrawn) */
    if (from < 0) from = 0;
    if (to > screen.height) to = screen.height;
    for (int y = from; y < to; y++) fill_rect(v, ox, y + oy, screen.width, 1, shade(mix(bg[0], bg[1], y * 255 / screen.height), 60));
    char now[20], hm[16], date[11];
    format_time(local_time(), now);
    clock_text(hm, sizeof(hm), 0);
    memcpy(date, now, 10);
    date[10] = 0;
    int scale = screen.width >= 1000 ? 9 : 6;
    int ty = screen.height / 2 - CHAR_HEIGHT * scale - 30;
    draw_big(v, (screen.width - (int)strlen(hm) * CHAR_WIDTH * scale) / 2 + ox, ty + oy, hm, scale, 0xFFFFFF);
    int dy = ty + CHAR_HEIGHT * scale + 14;
    draw_big(v, (screen.width - 10 * CHAR_WIDTH * 2) / 2 + ox, dy + oy, date, 2, 0xD8DEEA);
    int y = dy + CHAR_HEIGHT * 2 + 44;
    if (!lock_has_password) {
        draw_centered(v, y, "Locked. Click or press a key to unlock.", 0xD8DEEA, ox, oy);
        return;
    }
    int bw = 320, bh = 36, bx = (screen.width - bw) / 2;
    fill_rect(v, bx + ox, y + oy, bw, bh, lock_wrong ? 0xE06666 : 0x8FA3D0);
    fill_rect(v, bx + 2 + ox, y + 2 + oy, bw - 4, bh - 4, 0x161B26);
    for (int i = 0; i < lock_len && 16 + i * 16 < bw - 16; i++) fill_rect(v, bx + 14 + i * 16 + ox, y + bh / 2 - 4 + oy, 9, 9, 0xFFFFFF);
    if (lock_len == 0) draw_text(v, bx + 14 + ox, y + (bh - CHAR_HEIGHT) / 2 + oy, "Password", 0x6B7590);
    draw_centered(v, y + bh + 14, lock_wrong ? "That is not the password." : "Type the password, then press Enter.",
                  lock_wrong ? 0xFFB0B0 : 0xD8DEEA, ox, oy);
}

/* Recompose the dirty part of the screen and copy it out. */
static void redraw(void) {
    if (!dirty_any) return;
    int x0 = dirty_x0 < 0 ? 0 : dirty_x0, y0 = dirty_y0 < 0 ? 0 : dirty_y0;
    int x1 = dirty_x1 > screen.width ? screen.width : dirty_x1;
    int y1 = dirty_y1 > screen.height ? screen.height : dirty_y1;
    dirty_any = 0;
    if (x1 <= x0 || y1 <= y0) return;
    /* A view of just the dirty part, so all drawing is clipped to it. */
    canvas v = {frame.pixels + (size_t)y0 * (size_t)frame.stride + x0, x1 - x0, y1 - y0, frame.stride};
    if (locked) { /* (nothing else shows) */
        draw_lock(&v, -x0, -y0);
        present(&screen, &frame, x0, y0, x1 - x0, y1 - y0);
        return;
    }
    blit(&v, 0, 0, &wallpaper, x0, y0, x1 - x0, y1 - y0);
    for (int i = 0; i < window_count; i++)
        if (!windows[order[i]].minimized) draw_window(&v, &windows[order[i]], -x0, -y0);
    if (sizing >= 0) { /* the new size, as an outline */
        const Window *w = &windows[sizing];
        unsigned c = 0xFFFFFF;
        int ox = -x0, oy = -y0, wx = w->x - BORDER, wy = w->y - TITLE_H - BORDER, ww = size_w + 2 * BORDER, wh = size_h + TITLE_H + 2 * BORDER;
        fill_rect(&v, wx + ox, wy + oy, ww, 2, c);
        fill_rect(&v, wx + ox, wy + wh - 2 + oy, ww, 2, c);
        fill_rect(&v, wx + ox, wy + oy, 2, wh, c);
        fill_rect(&v, wx + ww - 2 + ox, wy + oy, 2, wh, c);
    }
    draw_taskbar(&v, -x0, -y0);
    if (menu_open) draw_menu(&v, -x0, -y0);
    if (popup_open) draw_popup(&v, -x0, -y0);
    if (icon_dragging) draw_drop_outline(&v, -x0, -y0);
    if (toast_count) draw_toasts(&v, -x0, -y0);
    if (switching) draw_switcher(&v, -x0, -y0);
    present(&screen, &frame, x0, y0, x1 - x0, y1 - y0);
}

/* The pointer, drawn straight onto the screen over everything. */
static const char *ARROW[] = {
    "1",        "11",        "121",        "1221",        "12221",   "122221",  "1222221",   "12222221",   "122222221",
    "1222222221", "12222211111", "1221221", "121 1221", "11  1221", "1    1221", "     1221", "      11",
};
#define ARROW_ROWS 17
#define ARROW_COLS 11

static void draw_pointer(void) {
    for (int row = 0; row < ARROW_ROWS; row++) {
        for (int col = 0; ARROW[row][col]; col++) {
            char p = ARROW[row][col];
            int x = pointer_x + col, y = pointer_y + row;
            if (p == ' ' || x >= screen.width || y >= screen.height) continue;
            screen.pixels[(size_t)y * (size_t)screen.stride + x] = p == '1' ? 0x000000 : 0xFFFFFF;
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

static void taskbar_click(int px) {
    int start;
    int slot = taskbar_hit(px, &start);
    if (start) {
        set_menu(!menu_open);
        return;
    }
    set_menu(0);
    if (slot < 0) return;
    if (slot == focused && !windows[slot].minimized) minimize(slot);
    else raise_window(slot);
}

static void window_press(int slot, int x, int y, int pressed, int now) {
    Window *w = &windows[slot];
    raise_window(slot);
    for (int b = 0; b < 3; b++) {
        int bx, by, size;
        if (!title_button(w, b, &bx, &by, &size) || !inside(x, y, bx, by, size, size)) continue;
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
        } else if (!w->maximized) {
            dragging = slot;
            drag_dx = x - w->x;
            drag_dy = y - w->y;
        }
    } else if (on_grip(w, x, y) && (pressed & MOUSE_LEFT)) {
        sizing = slot;
        size_w = w->w;
        size_h = w->h;
    } else if (y >= w->y && x >= w->x && x < w->x + w->w) {
        mouse_target = slot;
        send_to(w->client, MSG_MOUSE, w->id, x - w->x, y - w->y, now, NULL);
    }
}

static void mouse_event(const input_event *e) {
    int x = e->x, y = e->y, now = (int)e->code;
    int pressed = now & ~buttons, released = buttons & ~now;
    touched(pointer_x, pointer_y, ARROW_COLS, ARROW_ROWS);
    /* Buttons light up under the pointer: redraw the title bars and the taskbar it crosses. */
    int before = window_at(pointer_x, pointer_y), after = window_at(x, y);
    pointer_x = x;
    pointer_y = y;
    touched(pointer_x, pointer_y, ARROW_COLS, ARROW_ROWS);
    if (before >= 0) touched(windows[before].x, windows[before].y - TITLE_H, windows[before].w, TITLE_H);
    if (after >= 0 && after != before) touched(windows[after].x, windows[after].y - TITLE_H, windows[after].w, TITLE_H);
    if (after >= 0) touched(windows[after].x, windows[after].y - TITLE_H, windows[after].w, TITLE_H);
    if (y >= work_height() - 2) touched(0, work_height(), START_W + 12, TASKBAR_H);
    if (locked) {
        if (pressed && !lock_has_password) unlock();
        buttons = now;
        return;
    }

    if (menu_open) {
        int item = menu_item_at(x, y);
        if (item != hover_item) {
            hover_item = item;
            touch_menu();
        }
    }
    if (popup_open) {
        int item = popup_item_at(x, y);
        if (item != popup_hover) {
            popup_hover = item;
            touch_popup();
        }
    }

    if (dragging >= 0) {
        Window *w = &windows[dragging];
        touch_window(w);
        w->x = x - drag_dx;
        w->y = y - drag_dy;
        /* Keep the title bar where it can be grabbed again. */
        if (w->y < TITLE_H + BORDER) w->y = TITLE_H + BORDER;
        if (w->y > work_height()) w->y = work_height();
        if (w->x + w->w < 60) w->x = 60 - w->w;
        if (w->x > screen.width - 60) w->x = screen.width - 60;
        touch_window(w);
        if (released & MOUSE_LEFT) dragging = -1;
    } else if (sizing >= 0) {
        Window *w = &windows[sizing];
        touched(w->x - BORDER, w->y - TITLE_H - BORDER, size_w + 2 * BORDER, size_h + TITLE_H + 2 * BORDER);
        size_w = clamp_w(x - w->x + GRIP / 2);
        size_h = clamp_h(y - w->y + GRIP / 2);
        touched(w->x - BORDER, w->y - TITLE_H - BORDER, size_w + 2 * BORDER, size_h + TITLE_H + 2 * BORDER);
        if (released & MOUSE_LEFT) {
            int slot = sizing;
            sizing = -1;
            resize_window(slot, w->x, w->y, size_w, size_h);
        }
    } else if (icon_press >= 0) {
        icon_drag_event(x, y, released & MOUSE_LEFT);
    } else if (pressed) {
        int toast = toast_at(x, y);
        if (toast >= 0) { /* a click puts a notification away */
            remove_toast(toast);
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
        if (pressed & MOUSE_RIGHT) { /* menus: the background, a taskbar button, a title bar */
            int start, slot = y >= work_height() ? taskbar_hit(x, &start) : window_at(x, y);
            if (y < work_height() && slot < 0) {
                set_menu(0);
                set_focus(-1);
                if (icon_at(x, y) >= 0) popup_for_icon(icon_at(x, y), x, y);
                else popup_for_desktop(x, y);
                buttons = now;
                return;
            }
            if (slot >= 0 && (y >= work_height() || y < windows[slot].y)) {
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
                if (pressed & MOUSE_LEFT) menu_choose(menu_item_at(x, y));
                buttons = now;
                return;
            }
        }
        if (y >= work_height()) {
            if (pressed & MOUSE_LEFT) taskbar_click(x);
        } else {
            set_menu(0);
            int slot = window_at(x, y);
            if (slot < 0) {
                set_focus(-1); /* the background: keys become shortcuts */
                int icon = icon_at(x, y);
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
                window_press(slot, x, y, pressed, now);
            }
        }
    } else if (mouse_target >= 0) {
        /* Moves and the release go to the window the press went to. */
        Window *w = &windows[mouse_target];
        send_to(w->client, MSG_MOUSE, w->id, x - w->x, y - w->y, now, NULL);
        if (!now) mouse_target = -1;
    }
    buttons = now;
}

/* The wheel scrolls the window under the pointer (focused or not). */
static void wheel_event(const input_event *e) {
    if (locked) return;
    int slot = window_at(e->x, e->y);
    if (slot < 0) return;
    Window *w = &windows[slot];
    if (e->y < w->y || e->x < w->x || e->x >= w->x + w->w) return; /* (its title bar or frame) */
    send_to(w->client, MSG_WHEEL, w->id, e->x - w->x, e->y - w->y, e->dy * wheel_speed, NULL);
}

static void key_event(int key) {
    if (locked) {
        lock_key(key);
        return;
    }
    if (key == KEY_SWITCH || key == KEY_SWITCH_BACK || key == KEY_SWITCH_DONE) {
        switch_key(key);
        return;
    }
    if (popup_open && key == 27) {
        close_popup();
        return;
    }
    if (menu_open && key == 27) {
        set_menu(0);
        return;
    }
    if (focused >= 0) {
        send_to(windows[focused].client, MSG_KEY, windows[focused].id, key, 0, 0, NULL);
        return;
    }
    if (key == 'q') {
        quit = 1;
        return;
    }
    for (int i = 0; i < APP_COUNT; i++)
        if (key == APPS[i].key) launch(APPS[i].command);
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
    int boot = argc > 1 && strcmp(argv[1], "--boot") == 0;
    if (boot) {
        if (boot_says_text()) return 0;
        int other = local_connect(GUI_SERVICE);
        if (other >= 0) { /* one is running already */
            close(other);
            return 0;
        }
    }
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
    setenv("RDX_DESKTOP", "1"); /* (so the shells in its terminals do not start another) */
    frame = canvas_new(screen.width, screen.height);
    load_settings();
    load_icons();
    make_wallpaper();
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
    for (int i = boot ? 2 : 1; i < argc; i++) launch(argv[i]);
    /* Started at boot with a password set: it has to be typed first. */
    if (boot && gui_lock_has_password()) lock_screen();
    last_input_ms = uptime_ms();

    u64 last_second = time_now();
    input_event batch[64];
    while (!quit) {
        if (!blanked) {
            redraw();
            draw_pointer();
        }

        pollfd watch[2 + MAX_CLIENTS];
        int who[2 + MAX_CLIENTS];
        int n = 0;
        watch[n] = (pollfd){events, POLLIN, 0};
        who[n++] = -1;
        watch[n] = (pollfd){listener, POLLIN, 0};
        who[n++] = -2;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].fd >= 0) {
                watch[n] = (pollfd){clients[i].fd, POLLIN, 0};
                who[n++] = i;
            }
        }
        int ready = poll(watch, n, 250);
        if (ready == EINTR) continue;

        /* The clock in the corner. */
        u64 second = time_now();
        if (second != last_second) {
            last_second = second;
            touched(screen.width - 120, work_height(), 120, TASKBAR_H);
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
            present(&screen, &frame, 0, 0, screen.width, screen.height);
        }
        expire_toasts();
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
                    else if (batch[k].kind == EVENT_WHEEL) wheel_event(&batch[k]);
                }
            } else if (who[i] == -2) {
                int fd = local_accept(listener);
                int slot = -1;
                for (int k = 0; k < MAX_CLIENTS && slot < 0; k++) {
                    if (clients[k].fd < 0) slot = k;
                }
                if (fd >= 0 && slot >= 0) {
                    clients[slot].fd = fd;
                    clients[slot].have = 0;
                } else if (fd >= 0) {
                    close(fd); /* too many programs */
                }
            } else if (clients[who[i]].fd >= 0) {
                read_client(who[i]);
            }
        }
    }

    /* Log out: every program loses its connection (and so its windows and
       usually itself), and the console gets the screen back. */
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].fd >= 0) drop_client(i);
    }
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
