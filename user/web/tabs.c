/* web/tabs.c - the browser's window, and the programs in it. Part of the
   browser.

   Each tab is a program of its own: a page that crashes it, or keeps it
   busy for ever, does not touch the others. What the person starts is the
   keeper: it has the window, draws the strip of tabs, and starts
   "browser --tab=NAME" for each page. To a tab it is the desktop: the tab
   connects to it as other programs do to the desktop (gui.c), gets a window
   as big as the keeper's without the strip, and is sent the mouse and the
   keys while it is the shown one; the keeper copies its picture into the
   real window. A few messages of their own (T_...) say the rest.

   A tab that ends without having been asked to has crashed: it is started
   again with a page that says so, and offers to load the lost one again.
   Cookies are in memory they all share (cookies.c). */

#define STRIP_H 34
#define TABS_MAX 16
#define TAB_WINDOW 1 /* the number a tab's window has, for it */

/* keeper -> tab */
#define T_GO 200    /* open this address: a = piece number, c = 1 on the last, b = GO_ bits, text */
#define T_SHOW 201  /* a = 1: you are the shown one now, 0: no more */
#define T_HINT 202  /* say this in the line at the bottom (as T_GO) */
/* tab -> keeper */
#define T_ASK 210   /* b = TAB_OPEN...: text, in pieces, the address */
#define T_URL 211   /* in pieces: the address it shows */
#define T_TITLE 212 /* in pieces: the page's title */
#define T_STAY 213  /* asked to close, it goes on until its downloads are there */

enum { GO_TYPE = 1, GO_CRASHED = 2 }; /* what is typed next is the address; the page crashed the last program */

static void say_in_pieces(void (*send)(const gui_message *m), int type, int b, const char *text) {
    int len = (int)strlen(text);
    for (int i = 0; i == 0 || i * GUI_PIECE < len; i++) {
        gui_message m;
        memset(&m, 0, sizeof(m));
        m.type = (unsigned)type;
        m.a = i;
        m.b = b;
        m.c = (i + 1) * GUI_PIECE >= len;
        int n = len - i * GUI_PIECE;
        memcpy(m.text, text + i * GUI_PIECE, (size_t)(n > GUI_PIECE ? GUI_PIECE : n));
        send(&m);
    }
}

/* One more piece. 1: that was the last, and `into` has it all. */
static int take_piece(const gui_message *m, char *into, size_t room) {
    size_t at = (size_t)m->a * GUI_PIECE;
    if (m->a < 0 || at + GUI_PIECE >= room) return 0;
    if (m->a && strlen(into) != at) return 0; /* (one is missing) */
    memcpy(into + at, m->text, GUI_PIECE);
    into[at + GUI_PIECE] = 0;
    return m->c != 0;
}

/* ================================================================ the keeper */

typedef struct {
    int pid;      /* 0: none runs (a tab of last time, not looked at yet) */
    int fd;       /* its connection, or -1 */
    unsigned char part[sizeof(gui_message)];
    int have;
    canvas pixels;
    int pointer[5]; /* what it said about the pointer's shape (gui_pointer) */
    unsigned generation;
    char shm[40];
    char url[URL_MAX], title[128], taking[URL_MAX];
    int go;       /* GO_ bits for its next start */
    int crashes;  /* one after the other */
    u64 started, asked; /* asked: when it was asked whether it is there, 0: it has answered */
    int stuck, patience; /* stuck: it did not answer; patience: how long it may take, ms */
    u64 leaving;  /* it was asked to go */
    int stays;
    int failed;   /* it cannot be started, or crashes again and again */
} Tab;

static Tab *tabs[TABS_MAX], *leavers[TABS_MAX * 2]; /* left to right; closed, but still there */
static int tab_count, leaver_count, tab_shown = -1, tab_serial;
static int keeper_listens = -1, newcomers[8], newcomer_count; /* connected, but not said who they are */
static char keeper_name[48];
static char *closed_tabs[10]; /* addresses, the last one closed last */
static int closed_count, keeper_closing, window_focus = 1;
static int strip_hot, mouse_owner, mouse_buttons, page_had_pointer; /* mouse_owner: 0 nobody, 1 the strip, 2 the page */
enum { HOT_TAB = 100, HOT_CLOSE = 200, HOT_NEW = 10 };

static Tab *shown_tab(void) { return tab_shown >= 0 ? tabs[tab_shown] : NULL; }

static void tell_tab(Tab *t, const gui_message *m) {
    if (!t || t->fd < 0) return;
    pollfd p = {t->fd, POLLOUT, 0}; /* (one that has stopped reading must not stall the window) */
    if (poll(&p, 1, 0) == 1 && (p.revents & POLLOUT)) fd_write(t->fd, m, sizeof(*m));
}

static void tell_tab_this(Tab *t, unsigned type, int a, int b, const char *text) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = type;
    m.window = TAB_WINDOW;
    m.a = a;
    m.b = b;
    if (text) snprintf(m.text, sizeof(m.text), "%s", text);
    tell_tab(t, &m);
}

static Tab *telling;
static void tell_telling(const gui_message *m) { tell_tab(telling, m); }
static void tell_tab_text(Tab *t, int type, int b, const char *text) {
    telling = t;
    say_in_pieces(tell_telling, type, b, text);
}

static int strip_width(void) {
    int w = (win->width - 46) / (tab_count ? tab_count : 1);
    return w > 210 ? 210 : w;
}

static const char *tab_name(const Tab *t) { return t->title[0] ? t->title : t->url[0] ? t->url : "New tab"; }

static void draw_strip(void) {
    canvas *c = &win->pixels;
    int w = strip_width(), width = win->width;
    ui_surface(c, 0, 0, width, STRIP_H, 0, is_private ? 0x6B5B8E : 0xBFD3E9, is_private ? 0x4E4070 : 0xA9C2DE);
    for (int i = 0; i < tab_count; i++) {
        int x = 6 + i * w, on = i == tab_shown, lit = strip_hot == HOT_TAB + i || strip_hot == HOT_CLOSE + i, tw = w - 3;
        canvas part = {c->pixels, width, STRIP_H, c->stride}; /* (the round corners at the bottom are cut off) */
        if (on) ui_shadow(&part, x, 5, tw, STRIP_H + 6, 4, 60);
        ui_surface(&part, x, 5, tw, STRIP_H + 6, 5, on ? 0xFFFFFF : lit ? 0xE3EDF8 : 0xD0DFF0, on ? 0xF8FBFE : lit ? 0xD3E2F3 : 0xBACFE6);
        ui_edge(&part, x, 5, tw, STRIP_H + 6, 5, on ? 0x8FA9C6 : 0x9DB5D0);
        int cross = on || w > 90, left = x + 8;
        if (w > 60) {
            ui_icon(c, left, 11, 16, tabs[i]->go & GO_CRASHED || tabs[i]->failed ? ICON_WARNING : ICON_WEB);
            left += 22;
        }
        ui_text_fit(c, left, 11, x + tw - left - (cross ? 26 : 6), tab_name(tabs[i]), UI_SIZE, 0, on ? UI_INK : ui_theme(0x3A4C63));
        if (cross) {
            if (strip_hot == HOT_CLOSE + i) ui_box(c, x + tw - 22, 11, 17, 17, 3, 0xD9685C, 0xC04A3E);
            ui_text(c, x + tw - 18, 11, "\xC3\x97", 15, 0, strip_hot == HOT_CLOSE + i ? 0xFFFFFF : UI_FAINT);
        }
    }
    int x = 6 + tab_count * w + 3;
    if (strip_hot == HOT_NEW) ui_surface(c, x, 8, 26, 20, 4, 0xE3EDF8, 0xD3E2F3);
    ui_text(c, x + 8, 8, "+", 17, 0, is_private ? 0xFFFFFF : tab_count < TABS_MAX ? UI_BLUE : ui_theme(0x8FA3BB));
    gui_update(win, 0, 0, width, STRIP_H);
}

/* What is in the strip at a place. */
static int strip_at(int x, int y) {
    int w = strip_width();
    if (x < 6 || y < 5 || y >= STRIP_H) return 0;
    int i = (x - 6) / w, in = (x - 6) % w;
    if (i >= tab_count) return x < 6 + tab_count * w + 30 ? HOT_NEW : 0;
    return (i == tab_shown || w > 90) && in >= w - 26 && in < w - 5 ? HOT_CLOSE + i : HOT_TAB + i;
}

/* ---- a page that does not answer, and one that cannot be shown ---- */

#define NOTE_W 380
#define NOTE_H 118
static int note_hot;

static int note_wanted(const Tab *t) { return t && (t->stuck || t->failed); }

static void note_place(int *x, int *y) {
    *x = (win->width - NOTE_W) / 2;
    *y = STRIP_H + (win->height - STRIP_H - NOTE_H) / 3;
}

static void draw_note(void) {
    const Tab *t = shown_tab();
    int x, y;
    note_place(&x, &y);
    canvas *c = &win->pixels;
    if (t->failed) fill_rect(c, 0, STRIP_H, win->width, win->height - STRIP_H, ui_theme(0xFFFFFF));
    ui_card(c, x, y, NOTE_W, NOTE_H);
    ui_icon(c, x + 16, y + 16, 32, ICON_WARNING);
    ui_text(c, x + 62, y + 14, t->failed ? "This page cannot be shown" : "This page does not answer", 15, 1, UI_INK);
    ui_text_fit(c, x + 62, y + 38, NOTE_W - 76, t->failed ? "It crashed several times, one after the other." : "It may be busy. The other tabs can be used.", UI_SIZE, 0, UI_FAINT);
    ui_button(c, x + NOTE_W - 236, y + NOTE_H - 42, 108, 28, t->failed ? "Try again" : "Wait", note_hot == 1 ? UI_LIT : 0);
    ui_button(c, x + NOTE_W - 120, y + NOTE_H - 42, 108, 28, t->failed ? "Close the tab" : "Stop the page", note_hot == 2 ? UI_LIT : 0);
    gui_update(win, 0, STRIP_H, win->width, win->height - STRIP_H);
}

static int note_at(int mx, int my) {
    int x, y;
    note_place(&x, &y);
    if (my < y + NOTE_H - 42 || my >= y + NOTE_H - 14) return 0;
    return mx >= x + NOTE_W - 236 && mx < x + NOTE_W - 128 ? 1 : mx >= x + NOTE_W - 120 && mx < x + NOTE_W - 12 ? 2 : 0;
}

/* The shown tab's picture, or that part of it, into the window. */
static void show_picture(int x, int y, int w, int h) {
    Tab *t = shown_tab();
    if (note_wanted(t)) {
        if (t->pixels.pixels && !t->failed) blit(&win->pixels, 0, STRIP_H, &t->pixels, 0, 0, t->pixels.width, t->pixels.height);
        draw_note();
        return;
    }
    if (!t || !t->pixels.pixels) {
        fill_rect(&win->pixels, 0, STRIP_H, win->width, win->height - STRIP_H, UI_PAPER);
        gui_update(win, 0, STRIP_H, win->width, win->height - STRIP_H);
        return;
    }
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (w > t->pixels.width - x) w = t->pixels.width - x;
    if (h > t->pixels.height - y) h = t->pixels.height - y;
    if (w <= 0 || h <= 0) return;
    blit(&win->pixels, x, y + STRIP_H, &t->pixels, x, y, w, h);
    gui_update(win, x, y + STRIP_H, w, h);
}

static void show_all(void) { show_picture(0, 0, win->width, win->height); }

static void pixels_gone(Tab *t) {
    if (!t->pixels.pixels) return;
    shm_close(t->pixels.pixels);
    shm_unlink(t->shm);
    t->pixels.pixels = NULL;
}

/* Memory for a tab's picture, as big as the window has room; what it showed
   goes along. 1 if it is another than before. */
static int pixels_fit(Tab *t) {
    int w = win->width, h = win->height - STRIP_H;
    if (h < 20) h = 20;
    if (t->pixels.pixels && t->pixels.width == w && t->pixels.height == h) return 0;
    char name[40];
    snprintf(name, sizeof(name), "%s-%d", keeper_name, ++tab_serial);
    unsigned *pixels = shm_open(name, (size_t)w * (size_t)h * 4);
    if (!pixels) return 0;
    canvas now = {pixels, w, h, w};
    fill_rect(&now, 0, 0, w, h, UI_PAPER);
    if (t->pixels.pixels) blit(&now, 0, 0, &t->pixels, 0, 0, t->pixels.width < w ? t->pixels.width : w, t->pixels.height < h ? t->pixels.height : h);
    pixels_gone(t);
    t->pixels = now;
    strcpy(t->shm, name);
    return 1;
}

static void tab_start(Tab *t) {
    char arg[64];
    snprintf(arg, sizeof(arg), "--tab=%s", keeper_name);
    char *argv[] = {"browser", arg, NULL};
    t->pid = spawn_args(argv, 0, 1, 2);
    t->started = uptime_ms();
    t->asked = 0;
    t->stuck = 0;
    t->patience = 6000;
    if (t->pid <= 0) {
        t->pid = 0;
        t->failed = 1;
        if (t == shown_tab()) show_all();
    }
}

static void window_name(void) {
    Tab *t = shown_tab();
    char title[40] = "Browser";
    if (is_private) strcpy(title, "Private browser"); /* (the title is in the taskbar: not where one is) */
    else
    if (t && t->title[0]) {
        snprintf(title, sizeof(title), "Browser - %s", t->title);
        int end = (int)strlen(title), at = end;
        while (at > 0 && ((unsigned char)title[at - 1] & 0xC0) == 0x80) at--;
        unsigned char lead = at > 0 ? (unsigned char)title[at - 1] : 0;
        if (lead >= 0xC0 && end - at + 1 < (lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2)) title[at - 1] = 0; /* (no half letter at the end) */
    }
    gui_set_title(win, title);
}

static void tab_pointer(const Tab *t) {
    if (win) gui_pointer(win, t->pointer[0], t->pointer[1], t->pointer[2], t->pointer[3], t->pointer[4]);
}

static void tab_show(int i) {
    if (i < 0 || i >= tab_count) return;
    Tab *was = shown_tab(), *t = tabs[i];
    tab_shown = i;
    if (was != t) {
        if (was) {
            tell_tab_this(was, MSG_FOCUS, 0, 0, NULL);
            tell_tab_this(was, T_SHOW, 0, 0, NULL);
        }
        mouse_owner = 0;
        page_had_pointer = 0;
        if (pixels_fit(t) && t->fd >= 0) tell_tab_this(t, MSG_RESIZED, t->pixels.width, t->pixels.height, t->shm);
        tell_tab_this(t, T_SHOW, 1, 0, NULL);
        tab_pointer(t);
        tell_tab_this(t, MSG_FOCUS, window_focus, 0, NULL);
        if (!t->pid && !t->failed) tab_start(t);
    }
    window_name();
    draw_strip();
    show_all();
}

/* A new tab after the one at `at` (its program starts when it is shown, or `now`). */
static Tab *tab_new(int at, const char *url, const char *title, int go, int now) {
    Tab *t = tab_count < TABS_MAX ? malloc(sizeof(Tab)) : NULL;
    if (!t) return NULL;
    memset(t, 0, sizeof(*t));
    t->fd = -1;
    t->go = go;
    snprintf(t->url, sizeof(t->url), "%s", url);
    snprintf(t->title, sizeof(t->title), "%s", title);
    memmove(tabs + at + 2, tabs + at + 1, (size_t)(tab_count - at - 1) * sizeof(tabs[0]));
    tabs[at + 1] = t;
    tab_count++;
    if (tab_shown > at) tab_shown++;
    if (now) {
        pixels_fit(t);
        tab_start(t);
    }
    return t;
}

static void tab_open(const char *url, int behind) {
    if (!tab_new(tab_shown, url ? url : HOME, "", url ? 0 : GO_TYPE, behind)) {
        tell_tab_text(shown_tab(), T_HINT, 0, tab_count < TABS_MAX ? "There is no memory for another tab" : "No more tabs fit");
        return;
    }
    if (behind) draw_strip();
    else tab_show(tab_shown + 1);
}

static void tab_free(Tab *t) {
    if (t->fd >= 0) close(t->fd);
    pixels_gone(t);
    free(t);
}

/* Ask its program to end; it is looked after until it has. */
static void tab_leave(Tab *t) {
    if (!t->pid || leaver_count == TABS_MAX * 2) {
        if (t->pid) kill(t->pid, 9), wait(t->pid);
        tab_free(t);
        return;
    }
    tell_tab_this(t, MSG_CLOSE, 0, 0, NULL);
    if (t->stuck) kill(t->pid, 9);
    t->leaving = uptime_ms();
    leavers[leaver_count++] = t;
}

static void tab_close(int i) {
    if (i < 0 || i >= tab_count) return;
    if (tab_count < 2) {
        keeper_closing = 1;
        return;
    }
    Tab *t = tabs[i];
    if (i == tab_shown) tab_show(i + 1 < tab_count ? i + 1 : i - 1);
    memmove(tabs + i, tabs + i + 1, (size_t)(tab_count - i - 1) * sizeof(tabs[0]));
    tab_count--;
    if (tab_shown > i) tab_shown--;
    if (closed_count == 10) {
        free(closed_tabs[0]);
        memmove(closed_tabs, closed_tabs + 1, 9 * sizeof(closed_tabs[0]));
        closed_count--;
    }
    if ((closed_tabs[closed_count] = copy_of(t->url, (int)strlen(t->url)))) closed_count++;
    tab_leave(t);
    strip_hot = 0;
    draw_strip();
}

/* Its program has ended. */
static void tab_ended(Tab *t) {
    if (t->fd >= 0) close(t->fd);
    t->fd = -1;
    t->have = 0;
    kill(t->pid, 9); /* (it closed the connection, whatever else it does) */
    wait(t->pid);
    t->pid = 0;
    if (t->leaving) {
        for (int i = 0; i < leaver_count; i++)
            if (leavers[i] == t) leavers[i] = leavers[--leaver_count];
        tab_free(t);
        return;
    }
    if (shared) shared->counted = 0;
    t->crashes = uptime_ms() - t->started > 10000 ? 1 : t->crashes + 1;
    t->go = GO_CRASHED;
    t->stuck = 0;
    if (t->crashes > 3) t->failed = 1;
    if (t == shown_tab()) {
        if (t->failed) show_all();
        else tab_start(t);
    }
    draw_strip();
}

/* ---- what tabs say ---- */

static int tabs_due; /* something may have changed since they were saved */

static void tab_said(Tab *t, gui_message *m) {
    m->text[GUI_PIECE] = 0;
    switch (m->type) {
    case MSG_CREATE:
        pixels_fit(t);
        if (!t->pixels.pixels) break;
        tell_tab_this(t, MSG_CREATED, t->pixels.width, t->pixels.height, t->shm);
        tell_tab_this(t, T_SHOW, t == shown_tab(), 0, NULL);
        tell_tab_this(t, MSG_FOCUS, t == shown_tab() && window_focus, 0, NULL);
        tell_tab_text(t, T_GO, t->go, t->url);
        t->go = 0;
        break;
    case MSG_UPDATE:
        if (t == shown_tab()) show_picture(m->a, m->b, m->c, m->d);
        break;
    case MSG_PONG:
        t->asked = 0;
        t->patience = 6000;
        if (t->stuck) {
            t->stuck = 0;
            if (t == shown_tab()) show_all();
        }
        break;
    case T_URL:
    case T_TITLE:
    case T_ASK:
        if (!take_piece(m, t->taking, sizeof(t->taking)) || t->leaving) break;
        if (m->type == T_URL) snprintf(t->url, sizeof(t->url), "%s", t->taking);
        if (m->type == T_TITLE) {
            snprintf(t->title, sizeof(t->title), "%s", t->taking);
            draw_strip();
            if (t == shown_tab()) window_name();
        }
        tabs_due = 1;
        if (m->type == T_ASK && (m->b == TAB_OPEN || m->b == TAB_OPEN_BEHIND)) tab_open(t->taking, m->b == TAB_OPEN_BEHIND || t != shown_tab());
        break;
    case T_STAY: t->stays = 1; break;
    case MSG_POINTER:
        t->pointer[0] = m->a, t->pointer[1] = m->b + STRIP_H, t->pointer[2] = m->c, t->pointer[3] = m->d, t->pointer[4] = m->text[0];
        if (t == shown_tab()) tab_pointer(t);
        break;
    case MSG_PROGRESS:
    case MSG_NOTIFY:
    case MSG_SETTINGS:
        m->window = win ? win->id : 0;
        gui_forward(m);
        break;
    }
}

/* Read what there is from one tab. 0: it has gone. */
static int tab_listen(Tab *t) {
    for (int most = 0; most < 200; most++) {
        pollfd p = {t->fd, POLLIN, 0};
        if (poll(&p, 1, 0) <= 0) return 1;
        i64 n = read(t->fd, t->part + t->have, sizeof(t->part) - (size_t)t->have);
        if (n == EINTR) continue;
        if (n <= 0) return 0;
        t->have += (int)n;
        if (t->have < (int)sizeof(t->part)) continue;
        gui_message m;
        memcpy(&m, t->part, sizeof(m));
        t->have = 0;
        tab_said(t, &m);
    }
    return 1;
}

/* Somebody connected: the first thing said is who it is. */
static void newcomers_look(void) {
    pollfd p = {keeper_listens, POLLIN, 0};
    while (newcomer_count < 8 && poll(&p, 1, 0) == 1 && (p.revents & POLLIN)) {
        int fd = local_accept(keeper_listens);
        if (fd < 0) break;
        if (local_peer(fd) != user_id()) close(fd);
        else newcomers[newcomer_count++] = fd;
    }
    for (int i = newcomer_count - 1; i >= 0; i--) {
        pollfd q = {newcomers[i], POLLIN, 0};
        if (poll(&q, 1, 0) <= 0) continue;
        gui_message m;
        Tab *who = NULL;
        if (read(newcomers[i], &m, sizeof(m)) == (i64)sizeof(m) && m.type == MSG_PROGRAM && m.a > 0) { /* (it is sent in one piece) */
            for (int k = 0; k < tab_count; k++)
                if (tabs[k]->pid == m.a && tabs[k]->fd < 0) who = tabs[k];
            for (int k = 0; k < leaver_count; k++)
                if (leavers[k]->pid == m.a && leavers[k]->fd < 0) who = leavers[k];
        }
        if (who) who->fd = newcomers[i];
        else close(newcomers[i]);
        if (who && who->leaving) tell_tab_this(who, MSG_CLOSE, 0, 0, NULL);
        newcomers[i] = newcomers[--newcomer_count];
    }
}

/* Look after all of them. */
static void tabs_look(void) {
    newcomers_look();
    u64 now = uptime_ms();
    for (int pass = 0; pass < 2; pass++) {
        Tab *list[TABS_MAX * 2];
        int n = pass ? leaver_count : tab_count;
        memcpy(list, pass ? leavers : tabs, (size_t)n * sizeof(list[0]));
        for (int i = 0; i < n; i++) {
            Tab *t = list[i];
            if (!t->pid) continue;
            if (t->fd >= 0 ? !tab_listen(t) : proc_memory(t->pid) < 0) { /* (also one that ends before it has connected) */
                tab_ended(t);
                continue;
            }
            if (t->leaving && !t->stays && now - t->leaving > 5000) kill(t->pid, 9);
            if (t->asked && !t->stuck && !t->leaving && now - t->asked > (u64)t->patience) {
                t->stuck = 1;
                if (t == shown_tab()) show_all();
            }
        }
    }
}

static int tabs_timeout(void) {
    if (leaver_count) return 100;
    int wait = tabs_due ? 500 : -1;
    for (int i = 0; i < tab_count; i++) {
        if (tabs[i]->pid && tabs[i]->fd < 0) return 50;
        if (tabs[i]->asked && !tabs[i]->stuck) wait = 500;
    }
    return wait;
}

/* Something the person did is for the shown page. */
static void page_does(gui_message *m) {
    Tab *t = shown_tab();
    if (!t || t->fd < 0) return;
    m->window = TAB_WINDOW;
    tell_tab(t, m);
    if (t->asked || (m->type == MSG_MOUSE && !m->c)) return;
    t->asked = uptime_ms();
    tell_tab_this(t, MSG_PING, 0, 0, NULL);
}

/* ---- the files: what is open, for next time ---- */

static char tabs_file[48];

static void tabs_save(int now) {
    if (is_private) return;
    static unsigned saved;
    static u64 last;
    static char out[TABS_MAX * 1200];
    if (!now && (!tabs_due || uptime_ms() - last < 400)) return;
    last = uptime_ms();
    tabs_due = 0;
    size_t at = 0;
    unsigned sum = 2166136261u;
    for (int i = 0; i < tab_count; i++) {
        const char *url = tabs[i]->url, *title = tabs[i]->title;
        if (!url[0] || strchr(url, '\t') || strchr(url, '\n')) continue;
        at += (size_t)snprintf(out + at, sizeof(out) - at, "%s%.1000s\t%.120s\n", i == tab_shown ? "*" : "", url, title);
    }
    for (size_t i = 0; i < at; i++) sum = (sum ^ (unsigned char)out[i]) * 16777619u;
    if (sum == saved || !at) return;
    saved = sum;
    place_write(tabs_file, out, at);
    char what[80];
    snprintf(what, sizeof(what), "--tabs=%s/%s", PLACES_FOLDER, tabs_file);
    gui_session(tab_count > 1 ? what : tabs[0]->url);
}

/* The lines of such a file, each a tab; its program starts when it is looked at. */
static void tabs_reopen(const char *path) {
    char *text = read_all(path, NULL), *part[2];
    int show = 0;
    file_delete(path);
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        int star = *line == '*';
        if (parts_of(line + star, part, 2) == 2 && strlen(part[0]) < URL_MAX && tab_new(tab_count - 1, part[0], part[1], 0, 0) && star) show = tab_count - 1;
        line = end ? end + 1 : NULL;
    }
    if (!tab_count) tab_new(-1, HOME, "", 0, 0);
    tab_show(show);
    free(text);
}

/* What the last browser had open is what Ctrl+Shift+T opens; also one that crashed. */
static void tabs_of_last_time(void) {
    int count;
    char **names = folder_names(PLACES_FOLDER, &count);
    for (int i = 0; names && i < count; i++) {
        char from[120];
        if (!strncmp(names[i], "tabs-", 5) && proc_memory(atoi(names[i] + 5)) < 0) {
            snprintf(from, sizeof(from), "%s/%s", PLACES_FOLDER, names[i]);
            file_replace(from, home_path(".browser/tabs"));
        }
        free(names[i]);
    }
    free(names);
    char *text = read_all(home_path(".browser/tabs"), NULL), *part[2];
    for (char *line = text; line && *line && closed_count < 10;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        line += *line == '*';
        if (parts_of(line, part, 2) == 2 && (closed_tabs[closed_count] = copy_of(part[0], (int)strlen(part[0])))) closed_count++;
        line = end ? end + 1 : NULL;
    }
    free(text);
}

/* ---- the mouse and the keys ---- */

/* The keys for tabs: they work whatever the page does. 0: it is another. */
static int strip_key(int k, int mods) {
    int to = -1;
    if (!(mods & MOD_CTRL) || (mods & MOD_ALT)) return 0;
    if (k == CTRL('T')) {
        if (!(mods & MOD_SHIFT)) tab_open(NULL, 0);
        else if (closed_count) {
            char *old = closed_tabs[--closed_count];
            tab_open(old, 0);
            free(old);
        }
    } else if (k == CTRL('W')) tab_close(tab_shown);
    else if (k == CTRL('N')) gui_launch(mods & MOD_SHIFT ? "browser --private" : "browser");
    else if (k == KEY_PAGE_DOWN || (k == '\t' && !(mods & MOD_SHIFT))) to = (tab_shown + 1) % tab_count;
    else if (k == KEY_PAGE_UP || k == '\t') to = (tab_shown + tab_count - 1) % tab_count;
    else if (k >= '1' && k <= '8') to = k - '1';
    else if (k == '9') to = tab_count - 1;
    else return 0;
    if (to >= 0 && to < tab_count && to != tab_shown) tab_show(to);
    return 1;
}

static void note_click(int on) {
    Tab *t = shown_tab();
    if (!on) return;
    note_hot = 0;
    if (t->failed && on == 1) {
        t->failed = t->crashes = 0;
        t->go = 0;
        tab_start(t);
        show_all();
    } else if (t->failed) {
        tab_close(tab_shown);
    } else if (on == 1) {
        t->stuck = 0;
        t->asked = uptime_ms();
        t->patience = 20000;
        show_all();
    } else {
        kill(t->pid, 9); /* (tabs_look sees it) */
    }
}

static void strip_mouse(gui_message *m) {
    int pressed = m->c & ~mouse_buttons;
    if (!mouse_buttons) mouse_owner = m->b < STRIP_H ? 1 : 2;
    int owner = mouse_owner;
    mouse_buttons = m->c;
    if (owner == 2) {
        if (strip_hot) strip_hot = 0, draw_strip();
        if (note_wanted(shown_tab())) {
            int on = note_at(m->a, m->b);
            if (on != note_hot) note_hot = on, draw_note();
            if (pressed & MOUSE_LEFT) note_click(on);
            return;
        }
        page_had_pointer = m->b >= STRIP_H;
        m->b -= STRIP_H;
        page_does(m);
        return;
    }
    if (page_had_pointer) { /* it has left the page */
        page_had_pointer = 0;
        tell_tab_this(shown_tab(), MSG_MOUSE, -1, -1, NULL);
    }
    int on = strip_at(m->a, m->b);
    if (on != strip_hot) {
        strip_hot = on;
        draw_strip();
        tell_tab_text(shown_tab(), T_HINT, 0, on == HOT_NEW ? "A new tab (Ctrl+T)" : on >= HOT_TAB ? tab_name(tabs[on % 100]) : "");
    }
    if ((pressed & MOUSE_MIDDLE) && on >= HOT_TAB) tab_close(on % 100);
    else if (!(pressed & MOUSE_LEFT)) return;
    else if (on == HOT_NEW) tab_open(NULL, 0);
    else if (on >= HOT_CLOSE) tab_close(on - HOT_CLOSE);
    else if (on >= HOT_TAB && on - HOT_TAB != tab_shown) tab_show(on - HOT_TAB);
}

static void keeper_handle(gui_message *m) {
    char given[256];
    Tab *t = shown_tab();
    switch (m->type) {
    case MSG_CLOSE: keeper_closing = 1; break;
    case MSG_RESIZED:
        if (gui_resized(win, m) != 0) break;
        if (t && pixels_fit(t)) tell_tab_this(t, MSG_RESIZED, t->pixels.width, t->pixels.height, t->shm);
        draw_strip();
        show_all();
        break;
    case MSG_THEME:
        for (int i = 0; i < tab_count; i++) tell_tab_this(tabs[i], MSG_THEME, 0, 0, NULL);
        draw_strip();
        break;
    case MSG_FOCUS:
        window_focus = m->a;
        page_does(m);
        break;
    case MSG_KEY:
        if (strip_key(m->a, m->d)) break;
        if (note_wanted(t)) {
            if (m->a == '\n') note_click(1);
            break;
        }
        page_does(m);
        break;
    case MSG_MOUSE: strip_mouse(m); break;
    case MSG_WHEEL:
        if (m->b < STRIP_H || note_wanted(t)) break;
        m->b -= STRIP_H;
        page_does(m);
        break;
    case MSG_DROP:
        if (gui_dropped_file(given, sizeof(given)) == 0) tab_open(given, 0);
        break;
    default:
        if (m->type < T_GO) page_does(m);
    }
}

static int keeper(const char *url) {
    win = gui_window_new_resizable(win_w, win_h, is_private ? "Private browser" : "Browser");
    if (!win) return 1;
    snprintf(keeper_name, sizeof(keeper_name), "browser-%d", getpid());
    keeper_listens = local_listen(keeper_name);
    if (keeper_listens < 0) {
        printf("browser: %s\n", last_error());
        return 1;
    }
    shared = shm_open(keeper_name, sizeof(Shared));
    if (shared) memset((void *)shared, 0, sizeof(Shared) - JAR_ROOM);
    cache_open(0);
    gui_want_hover(win);
    gui_want_files(win, "Open in a new tab");
    snprintf(tabs_file, sizeof(tabs_file), "tabs-%d", getpid());
    if (url && !strncmp(url, "--tabs=", 7)) {
        tabs_reopen(url + 7);
    } else {
        if (!is_private) tabs_of_last_time();
        tab_new(-1, url ? url : HOME, "", 0, 0);
        tab_show(0);
    }
    gui_message m;
    int there = 1;
    while (!keeper_closing) {
        int fds[TABS_MAX * 3 + 10], n = 0;
        fds[n++] = keeper_listens;
        for (int i = 0; i < newcomer_count; i++) fds[n++] = newcomers[i];
        for (int i = 0; i < tab_count; i++) fds[n++] = tabs[i]->fd;
        for (int i = 0; i < leaver_count; i++) fds[n++] = leavers[i]->fd;
        gui_also(fds, n);
        int got = gui_next(&m, tabs_timeout());
        if (got < 0) { /* the desktop is gone */
            there = 0;
            break;
        }
        if (got == 1) keeper_handle(&m);
        tabs_look();
        tabs_save(0);
    }
    /* What is open now is there next time; then each tab puts away what it
       has. The window is gone at once, downloads go on. */
    tabs_save(1);
    char mine[80];
    snprintf(mine, sizeof(mine), "%s/%s", PLACES_FOLDER, tabs_file);
    if (!is_private) file_replace(mine, home_path(".browser/tabs"));
    if (there) gui_window_close(win);
    win = NULL;
    while (tab_count) tab_leave(tabs[--tab_count]);
    tab_shown = -1;
    while (leaver_count) {
        if (there && gui_poll(&m) < 0) there = 0;
        if (!there)
            for (int i = 0; i < leaver_count; i++) leavers[i]->stays = 0;
        tabs_look();
        sleep_ms(10);
    }
    cookies_save();
    cache_close(0);
    if (shared) shm_unlink(keeper_name);
    return 0;
}

/* ================================================================ in a tab */

static void tell_keeper(const gui_message *m) { gui_forward(m); }

static void tab_ask(int what, const char *url) {
    if (win && !dumping) say_in_pieces(tell_keeper, T_ASK, what, url);
}

/* What the strip and the keeper's file say about this tab. */
static void tab_tell_url(const char *now) { /* (also before it is loaded: it may crash this program) */
    static char url[URL_MAX];
    if (!strcmp(url, now) || !strncmp(now, "rdx:reader", 10)) return;
    snprintf(url, sizeof(url), "%s", now);
    say_in_pieces(tell_keeper, T_URL, 0, url);
}

static void tab_tell(void) {
    static char title[128];
    if (!win || dumping) return;
    tab_tell_url(current_url);
    if (strcmp(title, page_title)) {
        snprintf(title, sizeof(title), "%s", page_title);
        say_in_pieces(tell_keeper, T_TITLE, 0, title);
    }
}
