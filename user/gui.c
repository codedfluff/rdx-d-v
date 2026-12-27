/* gui.c - the client side of the RDX desktop (see gui.h). */
#include "gui.h"
#include "ui.h"
#include "tls.h" /* (sha256, for the lock screen's password) */

static int connection = -1;
static const char *service = GUI_SERVICE;

/* Messages that arrived while waiting for something else (a reply to
   MSG_CREATE), to be handed out by gui_next afterwards. */
#define QUEUE_SIZE 64
static gui_message queue[QUEUE_SIZE];
static int queue_head, queue_count;

/* Bytes of a message that has only partly arrived. */
static unsigned char partial[sizeof(gui_message)];
static int partial_have;

static gui_window *all_windows;
static int bye; /* the desktop has closed */

int gui_connect(void) {
    if (connection < 0 && (connection = local_connect(service)) >= 0) {
        gui_message m;
        memset(&m, 0, sizeof(m));
        m.type = MSG_PROGRAM;
        m.a = getpid();
        strncpy(m.text, program_name(), sizeof(m.text) - 1);
        fd_write(connection, &m, sizeof(m));
    }
    return connection;
}

int gui_fd(void) { return connection; }

void gui_server(const char *name) { service = name; }

/* Keeps the marker string alive in the program file: the compiler cannot
   leave out a string that is passed somewhere it cannot see. */
static const char *volatile program_marker;

void gui_mark(const char *marker) { program_marker = marker; }

/* Look for the marker in a program file. The marker is stored here with
   every byte one higher, so that this library - which every program
   contains - does not itself carry it and make everything look graphical. */
static int file_has_marker(const char *path) {
    i64 size = file_read(path, NULL, 0);
    if (size <= 0) return -1;
    char *data = malloc((size_t)size);
    if (!data) return -1;
    file_read(path, data, (size_t)size);
    const char *shifted = "SEY.HVJ.QSPHSBN";
    char marker[16];
    size_t n = strlen(shifted);
    for (size_t i = 0; i < n; i++) marker[i] = (char)(shifted[i] - 1);
    int found = 0;
    for (i64 i = 0; !found && i + (i64)n <= size; i++) {
        if (data[i] == marker[0] && memcmp(data + i, marker, n) == 0) found = 1;
    }
    free(data);
    return found;
}

int gui_is_graphical(const char *name) {
    /* The places the shell would look: here, then each folder in PATH. */
    char dirs[512] = ".:";
    const char *path = getenv("PATH");
    size_t at = strlen(dirs);
    for (const char *p = path ? path : "/"; *p && at < sizeof(dirs) - 1; p++) dirs[at++] = *p;
    dirs[at] = 0;
    for (char *dir = dirs; dir;) {
        char *colon = dir;
        while (*colon && *colon != ':') colon++;
        char *next = *colon ? colon + 1 : NULL;
        *colon = 0;
        for (int with_exe = 0; with_exe < 2; with_exe++) {
            char candidate[256];
            size_t k = 0;
            if (strcmp(dir, ".") != 0 && !strchr(name, '/')) {
                for (const char *d = dir; *d && k < 200; d++) candidate[k++] = *d;
                if (k && candidate[k - 1] != '/') candidate[k++] = '/';
            }
            for (const char *s = name; *s && k < 240; s++) candidate[k++] = *s;
            if (with_exe) {
                memcpy(candidate + k, ".exe", 4);
                k += 4;
            }
            candidate[k] = 0;
            int marked = file_has_marker(candidate);
            if (marked >= 0) return marked;
        }
        dir = next;
    }
    return -1;
}

int gui_launch(const char *cmdline) {
    char name[64];
    size_t n = 0;
    while (cmdline[n] && cmdline[n] != ' ' && cmdline[n] != ARG_SEPARATOR && n < sizeof(name) - 1) {
        name[n] = cmdline[n];
        n++;
    }
    name[n] = 0;
    int graphical = gui_is_graphical(name);
    if (graphical < 0) return -1;
    if (graphical) return spawn(cmdline, -1, -1);
    char *line = malloc(strlen(cmdline) + 16);
    if (!line) return -1;
    strcpy(line, "terminal ");
    if (strchr(cmdline, ARG_SEPARATOR)) line[8] = ARG_SEPARATOR;
    strcat(line, cmdline);
    int pid = spawn(line, -1, -1);
    free(line);
    return pid;
}

static int send_message(const gui_message *m) {
    if (connection < 0) return -1;
    return fd_write(connection, m, sizeof(*m)) == (i64)sizeof(*m) ? 0 : -1;
}

/* The windows closed last: what still arrives for them is dropped, or a
   program with another window would take it as meant for that one. */
static unsigned closed[8];
static int closed_at;

static int was_closed(unsigned id) {
    for (int i = 0; id && i < 8; i++)
        if (closed[i] == id) return 1;
    return 0;
}

/* Read whatever is available and complete a message if possible.
   Returns 1 with a message, 0 if none is complete yet, -1 if the
   connection has closed. With `wait`, blocks until some bytes come. */
static void tell_pointer(const gui_window *w);
int gui_held;
static int fetch(gui_message *m, int wait) {
    if (bye || connection < 0) return -1;
    for (;;) {
        if (!wait) {
            pollfd p = {connection, POLLIN, 0};
            if (poll(&p, 1, 0) <= 0) return 0;
        }
        i64 n = read(connection, partial + partial_have, sizeof(partial) - (size_t)partial_have);
        if (n == EINTR) return 0;
        if (n <= 0) return -1;
        partial_have += (int)n;
        if (partial_have == (int)sizeof(partial)) {
            memcpy(m, partial, sizeof(*m));
            partial_have = 0;
            if (m->type == MSG_MOUSE) gui_held = m->c & (MOUSE_LEFT | MOUSE_RIGHT | MOUSE_MIDDLE);
            if (m->type == MSG_BYE) {
                bye = 1;
                return -1;
            }
            if (m->type == MSG_PING) {
                m->type = MSG_PONG;
                send_message(m);
                if (wait) return 0;
                continue;
            }
            if (m->type == MSG_SHOWN) {
                for (gui_window *w = all_windows; w; w = w->next)
                    if (w->id == m->window) w->frame_out = 0;
                if (wait) return 0;
                continue;
            }
            if (was_closed(m->window)) { /* sent before the desktop knew */
                if (wait) return 0;
                continue;
            }
            if (m->type == MSG_THEME) ui_theme_read(); /* (so what is drawn from now on is in them) */
            return 1;
        }
    }
}

static void remember(const gui_message *m) {
    if (queue_count == QUEUE_SIZE) { /* drop the oldest */
        queue_head = (queue_head + 1) % QUEUE_SIZE;
        queue_count--;
    }
    queue[(queue_head + queue_count) % QUEUE_SIZE] = *m;
    queue_count++;
}

static char session[196]; /* what the program has open (gui_session) */
static void send_session(void);

static void tell(unsigned type, unsigned window, int a, const char *text) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = type;
    m.window = window;
    m.a = a;
    if (text) strncpy(m.text, text, sizeof(m.text) - 1);
    send_message(&m);
}

/* One window on the new connection, with the pixels it has. */
static int window_back(gui_window *w) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_CREATE;
    m.a = w->width;
    m.b = w->height;
    m.c = w->resizable;
    m.d = (int)w->id;
    strcpy(m.text, w->shm_name);
    if (send_message(&m) != 0) return -1;
    for (;;) {
        int got = fetch(&m, 1);
        if (got < 0) return -1;
        if (got && m.type == MSG_CREATED) break;
        if (got) remember(&m);
    }
    w->id = m.window;
    m.text[GUI_PIECE] = 0;
    unsigned *pixels = m.a == w->width && m.b == w->height ? shm_find(m.text, (size_t)w->width * (size_t)w->height * 4) : NULL;
    if (pixels) {
        /* Usually the same memory. If not, what was in it goes along. */
        volatile unsigned *there = pixels, *here = w->pixels.pixels;
        unsigned was = *here;
        *there = was ^ 1;
        int same = *here == (was ^ 1);
        *there = was;
        if (same) {
            shm_close(pixels);
        } else {
            memcpy(pixels, w->pixels.pixels, (size_t)w->width * (size_t)w->height * 4);
            shm_close(w->pixels.pixels);
            w->pixels.pixels = pixels;
            strcpy(w->shm_name, m.text);
        }
    } else { /* another size: the program draws it anew */
        m.type = MSG_RESIZED;
        remember(&m);
    }
    tell(MSG_TITLE, w->id, 0, w->title);
    if (w->hover) tell(MSG_HOVER, w->id, 0, NULL);
    if (w->pointer[4]) tell_pointer(w);
    if (w->takes[0]) tell(MSG_WANT_FILES, w->id, 0, w->takes);
    if (w->unsaved) tell(MSG_UNSAVED, w->id, 1, NULL);
    if (w->keys) tell(MSG_WANT_KEYS, w->id, 0, NULL);
    if (w->grab) tell(MSG_GRAB, w->id, 1, NULL);
    if (w->full) tell(MSG_FULL, w->id, 1, NULL);
    w->frame_out = 0;
    if (w->progress) tell(MSG_PROGRESS, w->id, w->progress - 1, NULL);
    gui_update(w, 0, 0, w->width, w->height);
    return 0;
}

/* The connection is gone, and not because the desktop closed: it crashed
   and is being started again. Wait for it, then go on as if nothing had
   been. */
#define COME_BACK_MS 10000
static int come_back(void) {
    u64 until = uptime_ms() + COME_BACK_MS;
    if (bye || connection < 0) return -1;
    do {
        close(connection);
        connection = -1;
        partial_have = 0;
        if (gui_connect() < 0) {
            sleep_ms(50);
            continue;
        }
        send_session();
        int good = 1;
        for (gui_window *w = all_windows; w && good; w = w->next) good = window_back(w) == 0;
        if (good) return 0;
        if (bye) break;
    } while (uptime_ms() < until);
    bye = 1;
    return -1;
}

static int receive(gui_message *m, int wait) {
    int got = fetch(m, wait);
    return got < 0 ? come_back() : got; /* (back: 0, nothing has come yet) */
}

int gui_poll(gui_message *m) {
    while (queue_count) {
        *m = queue[queue_head];
        queue_head = (queue_head + 1) % QUEUE_SIZE;
        queue_count--;
        if (!was_closed(m->window)) return 1;
    }
    if (connection < 0) return -1;
    return receive(m, 0);
}

int gui_waiting(void) {
    if (queue_count) return 1;
    gui_message m;
    int got = connection < 0 ? 0 : receive(&m, 0);
    if (got > 0) remember(&m);
    return got != 0;
}

void gui_put_back(const gui_message *m) { remember(m); }

void gui_forward(const gui_message *m) { send_message(m); }

static int also[GUI_ALSO], also_count;

void gui_also(const int *fds, int count) {
    also_count = 0;
    for (int i = 0; i < count && also_count < GUI_ALSO; i++)
        if (fds[i] >= 0) also[also_count++] = fds[i];
}

int gui_next(gui_message *m, int timeout_ms) {
    int got = gui_poll(m);
    if (got != 0) return got;
    u64 deadline = uptime_ms() + (u64)(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        int left = timeout_ms < 0 ? -1 : (int)(deadline > uptime_ms() ? deadline - uptime_ms() : 0);
        pollfd p[1 + GUI_ALSO] = {{connection, POLLIN, 0}};
        for (int i = 0; i < also_count; i++) p[1 + i] = (pollfd){also[i], POLLIN, 0};
        int ready = poll(p, 1 + also_count, left);
        if (ready == EINTR) return 0;
        if (ready <= 0) return 0;
        if (!p[0].revents) return 2;
        got = receive(m, 1);
        if (got != 0) return got;
        if (queue_count) return gui_poll(m); /* (it came back, with news) */
        if (timeout_ms >= 0 && uptime_ms() >= deadline) return 0;
    }
}

static gui_window *new_window(int width, int height, const char *title, int resizable) {
    if (gui_connect() < 0 || width <= 0 || height <= 0) return NULL;
    gui_message m;
    for (int got = -1; got < 0;) {
        memset(&m, 0, sizeof(m));
        m.type = MSG_CREATE;
        m.a = width;
        m.b = height;
        m.c = resizable;
        snprintf(m.text, sizeof(m.text), "%s", title);
        got = send_message(&m);
        /* Wait for the answer, keeping anything else for later. */
        while (got >= 0 && (got = fetch(&m, 1)) >= 0) {
            if (got && m.type == MSG_CREATED) break;
            if (got) remember(&m);
        }
        if (got < 0 && come_back() < 0) return NULL; /* (else: once more) */
    }
    if (!m.window) return NULL; /* (the desktop has no room for it) */
    gui_window *w = malloc(sizeof(gui_window));
    if (!w) return NULL;
    memset(w, 0, sizeof(*w));
    strncpy(w->title, title, sizeof(w->title) - 1);
    w->resizable = resizable;
    w->id = m.window;
    w->width = m.a;
    w->height = m.b;
    memcpy(w->shm_name, m.text, sizeof(w->shm_name));
    w->shm_name[39] = 0;
    unsigned *pixels = shm_find(w->shm_name, (size_t)w->width * (size_t)w->height * 4);
    while (!pixels) { /* it has another size already (windows that share the desktop): that is on its way */
        pollfd p = {connection, POLLIN, 0};
        if (poll(&p, 1, 3000) <= 0) break;
        int got = fetch(&m, 1);
        if (got < 0) break;
        if (!got) continue;
        if (m.type != MSG_RESIZED || m.window != w->id) { remember(&m); continue; }
        w->width = m.a;
        w->height = m.b;
        memcpy(w->shm_name, m.text, sizeof(w->shm_name));
        w->shm_name[39] = 0;
        pixels = shm_find(w->shm_name, (size_t)w->width * (size_t)w->height * 4);
    }
    if (!pixels) {
        free(w);
        return NULL;
    }
    w->pixels.pixels = pixels;
    w->pixels.width = w->pixels.stride = w->width;
    w->pixels.height = w->height;
    w->next = all_windows;
    all_windows = w;
    return w;
}

gui_window *gui_window_new(int width, int height, const char *title) { return new_window(width, height, title, 0); }

gui_window *gui_window_new_resizable(int width, int height, const char *title) { return new_window(width, height, title, 1); }

int gui_resized(gui_window *w, const gui_message *m) {
    if (m->type != MSG_RESIZED || m->window != w->id || m->a <= 0 || m->b <= 0) return -1;
    char name[40];
    memcpy(name, m->text, sizeof(name));
    name[39] = 0;
    unsigned *pixels = shm_find(name, (size_t)m->a * (size_t)m->b * 4);
    if (!pixels) return -1;
    shm_close(w->pixels.pixels);
    memcpy(w->shm_name, name, sizeof(w->shm_name));
    w->width = m->a;
    w->height = m->b;
    w->pixels.pixels = pixels;
    w->pixels.width = w->pixels.stride = w->width;
    w->pixels.height = w->height;
    return 0;
}

void gui_update(gui_window *w, int x, int y, int width, int height) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_UPDATE;
    m.window = w->id;
    m.a = x;
    m.b = y;
    m.c = width;
    m.d = height;
    send_message(&m);
}

void gui_set_title(gui_window *w, const char *title) {
    memset(w->title, 0, sizeof(w->title));
    strncpy(w->title, title, sizeof(w->title) - 1);
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_TITLE;
    m.window = w->id;
    snprintf(m.text, sizeof(m.text), "%s", title);
    send_message(&m);
}

void gui_progress(gui_window *w, int percent) {
    w->progress = percent < 0 ? 0 : percent + 1;
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_PROGRESS;
    m.window = w->id;
    m.a = percent;
    send_message(&m);
}

void gui_recent_add(const char *path) {
    char line[320], here[200] = "";
    size_t len = 0;
    if (path[0] != '/') getcwd(here, sizeof(here));
    int n = snprintf(line, sizeof(line), "%s %s%s%s", program_name(), here, here[0] && here[strlen(here) - 1] != '/' ? "/" : "", path);
    if (n >= (int)sizeof(line) || strchr(line, '\n')) return;
    const char *full = strchr(line, ' ') + 1;
    gui_session(full);
    char *old = read_all(RECENT_FILES, &len), *text = malloc(len + (size_t)n + 2);
    if (text) {
        size_t at = (size_t)snprintf(text, (size_t)n + 2, "%s\n", line);
        int kept = 1;
        for (char *p = old; p && *p && kept < 30;) {
            char *end = strchr(p, '\n'), *was = strchr(p, ' ');
            if (end) *end = 0;
            if (was && strcmp(was + 1, full)) {
                size_t l = strlen(p);
                memcpy(text + at, p, l);
                at += l;
                text[at++] = '\n';
                kept++;
            }
            p = end ? end + 1 : NULL;
        }
        file_write(RECENT_FILES, text, at);
        free(text);
    }
    free(old);
}

void gui_want_hover(gui_window *w) {
    w->hover = 1;
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_HOVER;
    m.window = w->id;
    send_message(&m);
}

static void tell_pointer(const gui_window *w) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_POINTER;
    m.window = w->id;
    m.a = w->pointer[0], m.b = w->pointer[1], m.c = w->pointer[2], m.d = w->pointer[3];
    m.text[0] = (char)w->pointer[4];
    send_message(&m);
}
void gui_pointer(gui_window *w, int x, int y, int width, int height, int shape) {
    int now[5] = {x, y, width, height, shape};
    if (!memcmp(now, w->pointer, sizeof(now)) || (!shape && !w->pointer[4])) return;
    memcpy(w->pointer, now, sizeof(now));
    tell_pointer(w);
}

/* The clipboard: a length (4 bytes) and then the text, in shared memory. */
static unsigned char *clipboard;

static unsigned char *clipboard_map(void) {
    if (!clipboard) clipboard = shm_open("gui-clipboard", GUI_CLIPBOARD_MAX + 16);
    return clipboard;
}

/* What there is besides the text: its own block, made anew each time. */
typedef struct {
    unsigned serial;
    int kind; /* 0 nothing, 1 HTML, 2 a picture (w x h pixels), 3 the text is secret */
    int w, h;
    u64 size;
    char name[48];
} Besides;

static Besides *besides(void) {
    static Besides *b;
    if (!b) b = shm_open("gui-clipboard-more", sizeof(Besides));
    return b;
}

/* A new block of this size, in place of the one there was (size 0: none). */
static void *besides_new(int kind, u64 size, int w, int h) {
    Besides *b = besides();
    if (!b) return NULL;
    b->kind = 0;
    if (b->name[0]) shm_unlink(b->name);
    b->name[0] = 0;
    b->serial++;
    if (!size) return NULL;
    char name[sizeof(b->name)];
    snprintf(name, sizeof(name), "gui-clip-%d-%u", getpid(), b->serial);
    void *block = shm_open(name, size);
    if (!block) return NULL;
    strcpy(b->name, name);
    b->size = size;
    b->w = w;
    b->h = h;
    (void)kind; /* (said when it is filled) */
    return block;
}

unsigned gui_clipboard_serial(void) { return besides() ? besides()->serial : 0; }
int gui_clipboard_has_picture(void) { return besides() && besides()->kind == 2; }

static int clipboard_put(const char *text, int len);

int gui_clipboard_set(const char *text, int len) {
    besides_new(0, 0, 0, 0);
    return clipboard_put(text, len);
}

int gui_clipboard_set_secret(const char *text, int len) {
    besides_new(0, 0, 0, 0);
    if (besides()) besides()->kind = 3; /* (before the text is there) */
    return clipboard_put(text, len);
}
int gui_clipboard_secret(void) { return besides() && besides()->kind == 3; }

int gui_clipboard_set_formatted(const char *text, int len, const char *html) {
    size_t n = html ? strlen(html) + 1 : 0;
    char *block = besides_new(1, n < 8 << 20 ? n : 0, 0, 0);
    int result = clipboard_put(text, len);
    if (block) {
        memcpy(block, html, n);
        besides()->kind = 1;
        shm_close(block);
    }
    return result;
}

char *gui_clipboard_html(void) {
    Besides *b = besides(), now;
    if (!b || b->kind != 1) return NULL;
    now = *b;
    char *block = shm_find(now.name, now.size), *out = block ? malloc(now.size + 1) : NULL;
    if (out) memcpy(out, block, now.size), out[now.size] = 0;
    if (block) shm_close(block);
    return out;
}

int gui_clipboard_set_picture(const canvas *c, int x, int y, int w, int h) {
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (w > c->width - x) w = c->width - x;
    if (h > c->height - y) h = c->height - y;
    if (w <= 0 || h <= 0) return -1;
    unsigned *block = besides_new(2, (u64)w * (u64)h * 4, w, h);
    if (!block) return -1;
    clipboard_put("", 0);
    for (int row = 0; row < h; row++) {
        const unsigned *from = c->pixels + (size_t)(y + row) * (size_t)c->stride + x;
        for (int col = 0; col < w; col++) block[(size_t)row * (size_t)w + (size_t)col] = from[col] | 0xFF000000;
    }
    besides()->kind = 2;
    shm_close(block);
    return 0;
}

int gui_clipboard_picture(canvas *out) {
    Besides *b = besides(), now;
    if (!b || b->kind != 2) return 0;
    now = *b;
    if (now.w <= 0 || now.h <= 0 || (u64)now.w * (u64)now.h * 4 != now.size) return 0;
    unsigned *block = shm_find(now.name, now.size);
    if (!block) return 0;
    *out = canvas_new(now.w, now.h);
    for (int y = 0; out->pixels && y < now.h; y++) memcpy(out->pixels + (size_t)y * (size_t)out->stride, block + (size_t)y * (size_t)now.w, (size_t)now.w * 4);
    shm_close(block);
    return out->pixels != NULL;
}

static int clipboard_put(const char *text, int len) {
    unsigned char *c = clipboard_map();
    if (!c || len < 0) return -1;
    if (len > GUI_CLIPBOARD_MAX) len = GUI_CLIPBOARD_MAX;
    memcpy(c + 4, text, (size_t)len);
    memcpy(c, &len, 4);
    return 0;
}

int gui_clipboard_get(char *buf, int max) {
    unsigned char *c = clipboard_map();
    if (!c || max <= 0) return 0;
    int len;
    memcpy(&len, c, 4);
    if (len < 0 || len > GUI_CLIPBOARD_MAX) len = 0;
    if (len > max - 1) len = max - 1;
    memcpy(buf, c + 4, (size_t)len);
    buf[len] = 0;
    return len;
}

/* Files being dragged: their paths, in shared memory like the clipboard. */
#define DRAG_MOST (256 * 1024 - 16)
static char *dragged;

static char *dragged_map(void) {
    if (!dragged) dragged = (char *)shm_open("gui-dragged-files", DRAG_MOST + 16);
    return dragged;
}

int gui_drag_files(gui_window *w, const char *paths, int icon) {
    size_t len = strlen(paths);
    if (!len || len >= DRAG_MOST || !dragged_map()) return -1;
    memcpy(dragged, paths, len + 1);
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_DRAG;
    m.window = w->id;
    for (const char *p = paths; *p; p++) m.a += *p == '\n';
    if (paths[len - 1] != '\n') m.a++;
    m.b = icon;
    send_message(&m);
    return 0;
}

void gui_want_files(gui_window *w, const char *does) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_WANT_FILES;
    m.window = w->id;
    strncpy(m.text, does, sizeof(m.text) - 1);
    strcpy(w->takes, m.text);
    send_message(&m);
}

char *gui_dropped_files(void) {
    char *text = dragged_map() ? malloc(DRAG_MOST + 1) : NULL;
    if (!text) return NULL;
    memcpy(text, dragged, DRAG_MOST);
    text[DRAG_MOST] = 0;
    return text;
}

int gui_dropped_file(char *out, int max) {
    char *list = gui_dropped_files();
    int got = -1;
    for (char *line = list; got && line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (line[0] == '/' && (int)strlen(line) < max && file_stat(line, NULL, NULL) == 0) {
            strcpy(out, line);
            got = 0;
        }
        line = end ? end + 1 : NULL;
    }
    free(list);
    return got;
}

static int notify_as(const char *text, int ask) {
    if (gui_connect() < 0) return -1;
    int len = (int)strlen(text);
    if (len > GUI_NOTIFY_MAX) len = GUI_NOTIFY_MAX;
    int pieces = len ? (len + GUI_PIECE - 1) / GUI_PIECE : 1;
    for (int i = 0; i < pieces; i++) {
        gui_message m;
        memset(&m, 0, sizeof(m));
        m.type = MSG_NOTIFY;
        m.a = i;
        m.c = i == pieces - 1;
        m.d = ask;
        int n = len - i * GUI_PIECE;
        memcpy(m.text, text + i * GUI_PIECE, (size_t)(n > GUI_PIECE ? GUI_PIECE : n));
        send_message(&m);
    }
    return 0;
}

int gui_notify(const char *text) { return notify_as(text, 0); }

int gui_ask(const char *text, const char *buttons, const char *hint) {
    static int number;
    char all[GUI_NOTIFY_MAX + 1];
    int room = GUI_NOTIFY_MAX - (int)strlen(buttons ? buttons : "") - (int)strlen(hint ? hint : "") - 2;
    if (room < 0) return -1;
    snprintf(all, sizeof(all), "%.*s\x1F%s%s%s", room, text, buttons ? buttons : "", hint ? "\x1F" : "", hint ? hint : "");
    return notify_as(all, ++number) < 0 ? -1 : number;
}

int gui_record(int on) {
    if (gui_connect() < 0) return -1;
    tell(MSG_RECORD, 0, on, NULL);
    return 0;
}

void gui_want_keys(gui_window *w) {
    w->keys = 1;
    tell(MSG_WANT_KEYS, w->id, 0, NULL);
}

void gui_grab(gui_window *w, int on) {
    if (w->grab == !!on) return;
    w->grab = !!on;
    tell(MSG_GRAB, w->id, w->grab, NULL);
}

void gui_catch_keys(gui_window *w, int on) { tell(MSG_CATCH, w->id, on != 0, NULL); }

void gui_full(gui_window *w, int on) {
    if (w->full == !!on) return;
    w->full = !!on;
    tell(MSG_FULL, w->id, w->full, NULL);
}

void gui_frame(gui_window *w) {
    w->frame_out = 1;
    tell(MSG_FRAME, w->id, 0, NULL);
}

int gui_frame_ready(const gui_window *w) { return !w->frame_out; }

void gui_raise(gui_window *w) { tell(MSG_UNSAVED, w->id, 3, NULL); }
void gui_stay(gui_window *w) { tell(MSG_UNSAVED, w->id, 2, NULL); }

void gui_unsaved(gui_window *w, int on) {
    static int told_window = -1, told;
    if (told_window == (int)w->id ? told == !!on : !on) return;
    told_window = (int)w->id;
    told = !!on;
    w->unsaved = told;
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_UNSAVED;
    m.window = w->id;
    m.a = told;
    send_message(&m);
}

void gui_session(const char *what) {
    if (strlen(what) >= sizeof(session) || strchr(what, '"') || strchr(what, '\n') || strchr(what, '\t')) what = "";
    if (connection < 0 || !strcmp(session, what)) return;
    strcpy(session, what);
    send_session();
}

static void send_session(void) {
    int len = (int)strlen(session);
    for (int i = 0; i == 0 || i * GUI_PIECE < len; i++) {
        gui_message m;
        memset(&m, 0, sizeof(m));
        m.type = MSG_SESSION;
        m.a = i;
        int n = len - i * GUI_PIECE;
        memcpy(m.text, session + i * GUI_PIECE, (size_t)(n > GUI_PIECE ? GUI_PIECE : n));
        send_message(&m);
    }
}

void gui_settings_changed(void) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_SETTINGS;
    send_message(&m);
}

void gui_power(int what) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_POWER;
    m.a = what;
    send_message(&m);
}

/* Is this line "name=..."? */
static int is_setting(const char *line, const char *name) {
    size_t n = strlen(name);
    return strncmp(line, name, n) == 0 && line[n] == '=';
}

int gui_setting(const char *name, char *out, int max) {
    size_t len = 0;
    char *text = read_all(DESKTOP_SETTINGS, &len);
    int found = -1;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (is_setting(line, name) && max > 0) {
            snprintf(out, (size_t)max, "%s", line + strlen(name) + 1);
            found = 0;
        }
        if (!end) break;
        line = end + 1;
    }
    free(text);
    return found;
}

int gui_setting_set(const char *name, const char *value) { return gui_settings_set(&name, &value, 1); }

int gui_settings_set(const char *const *names, const char *const *values, int count) {
    size_t len = 0, more = 4;
    for (int i = 0; i < count; i++) more += strlen(names[i]) + (values[i] ? strlen(values[i]) : 0) + 2;
    char *text = read_all(DESKTOP_SETTINGS, &len);
    char *out = malloc(len + more);
    if (!out) {
        free(text);
        return -1;
    }
    size_t at = 0;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        size_t l = end ? (size_t)(end - line) : strlen(line);
        int changed = 0;
        for (int i = 0; i < count; i++) changed |= is_setting(line, names[i]);
        if (l && !changed) { /* (the others stay as they are) */
            memcpy(out + at, line, l);
            at += l;
            out[at++] = '\n';
        }
        if (!end) break;
        line = end + 1;
    }
    for (int i = 0; i < count; i++)
        if (values[i]) at += (size_t)snprintf(out + at, len + more - at, "%s=%s\n", names[i], values[i]);
    free(text);
    i64 wrote = file_write(DESKTOP_SETTINGS, out, at);
    free(out);
    return wrote < 0 ? -1 : 0;
}

/* The password's hash, as hex: SHA-256 of the salt and the password, then
   of that again many times over (so guessing is slow). */
static void lock_hash(const char *salt, const char *password, char out[65]) {
    unsigned char h[32];
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, salt, strlen(salt));
    sha256_update(&c, password, strlen(password));
    sha256_final(&c, h);
    for (int i = 0; i < 20000; i++) sha256(h, sizeof(h), h);
    static const char HEX[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = HEX[h[i] >> 4];
        out[2 * i + 1] = HEX[h[i] & 15];
    }
    out[64] = 0;
}

int gui_lock_set(const char *password) {
    if (!password || !*password) return gui_setting_set("lock", NULL);
    unsigned char random[8];
    getrandom(random, sizeof(random));
    char value[17 + 1 + 65];
    static const char HEX[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) {
        value[2 * i] = HEX[random[i] >> 4];
        value[2 * i + 1] = HEX[random[i] & 15];
    }
    value[16] = ':';
    value[17] = 0;
    lock_hash(value, password, value + 17); /* (the salt is hashed with its colon) */
    return gui_setting_set("lock", value);
}

int gui_lock_check(const char *password) {
    char value[128], hash[65];
    if (gui_setting("lock", value, sizeof(value)) < 0 || !value[0]) return 1;
    char *colon = strchr(value, ':');
    if (!colon) return 1; /* (unreadable: as if there were none) */
    char salt[64];
    size_t n = (size_t)(colon - value) + 1;
    if (n >= sizeof(salt)) return 0;
    memcpy(salt, value, n);
    salt[n] = 0;
    lock_hash(salt, password, hash);
    int differ = 0;
    for (int i = 0; i < 64; i++) differ |= hash[i] ^ colon[1 + i];
    return differ == 0 && strlen(colon + 1) == 64;
}

int gui_lock_has_password(void) {
    char value[128];
    return gui_setting("lock", value, sizeof(value)) == 0 && strchr(value, ':') != NULL;
}

static int has_ending(const char *s, const char *tail) {
    size_t n = strlen(s), m = strlen(tail);
    if (n < m) return 0;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s[n - m + i]) != tail[i]) return 0;
    return 1;
}

static const struct { const char *program, *label; } OPENERS[] = {
    {"notepad", "Text editor"}, {"imgview", "Pictures"}, {"paint", "Paint"}, {"browser", "Web browser"}, {"media", "Media player"}, {"music", "Music"}, {"doom", "Doom"}, {"calendar", "Calendar"}, {"contacts", "Contacts"}, {"pdf", "PDF viewer"}, {"sheet", "Spreadsheet"}, {"writer", "Writer"},
};

const char *gui_opener(int i, const char **label) {
    if (i < 0 || i >= (int)(sizeof(OPENERS) / sizeof(OPENERS[0]))) return NULL;
    if (label) *label = OPENERS[i].label;
    return OPENERS[i].program;
}

/* The setting for files with this one's ending: "open.txt". -1: none. */
static int opener_setting(const char *path, char *out, int max) {
    const char *name = strrchr(path, '/'), *dot = strrchr(name ? name : path, '.');
    if (!dot || !dot[1] || dot == (name ? name + 1 : path) || strlen(dot) > 12) return -1;
    int n = snprintf(out, (size_t)max, "open%s", dot);
    for (int i = 4; i < n; i++) {
        out[i] = (char)tolower((unsigned char)out[i]);
        if (i > 4 && !(out[i] >= 'a' && out[i] <= 'z') && !(out[i] >= '0' && out[i] <= '9')) return -1;
    }
    return 0;
}

int gui_opens_with(const char *path, char *program, int max) {
    char name[24], value[32];
    if (opener_setting(path, name, sizeof(name)) < 0 || gui_setting(name, value, sizeof(value)) != 0) return -1;
    for (int i = 0; gui_opener(i, NULL); i++)
        if (!strcmp(value, gui_opener(i, NULL))) {
            snprintf(program, (size_t)max, "%s", value);
            return 0;
        }
    return -1;
}

int gui_set_opener(const char *path, const char *program) {
    char name[24];
    return opener_setting(path, name, sizeof(name)) < 0 ? -1 : gui_setting_set(name, program);
}

int gui_open_with(const char *program, const char *path) {
    char line[300];
    snprintf(line, sizeof(line), strchr(path, ' ') ? "%s \"%s\"" : "%s %s", program, path);
    return gui_launch(line);
}

int gui_open(const char *path) {
    char chosen[32];
    const char *program = "notepad";
    if (file_stat(path, NULL, NULL) == 1) program = "files";
    else if (has_ending(path, ".exe")) return gui_launch(path);
    else if (gui_opens_with(path, chosen, sizeof(chosen)) == 0) program = chosen;
    else if (has_ending(path, ".png") || has_ending(path, ".jpg") || has_ending(path, ".jpeg") || has_ending(path, ".gif") ||
             has_ending(path, ".bmp") || has_ending(path, ".ppm") || has_ending(path, ".webp"))
        program = "imgview";
    else if (has_ending(path, ".html") || has_ending(path, ".htm"))
        program = "browser";
    else if (has_ending(path, ".mp3") || has_ending(path, ".flac") || has_ending(path, ".ogg") || has_ending(path, ".oga") || has_ending(path, ".m4a") || has_ending(path, ".wav") || has_ending(path, ".m3u"))
        program = "music";
    else if (has_ending(path, ".mp4") || has_ending(path, ".m4v") || has_ending(path, ".mov"))
        program = "media";
    else if (has_ending(path, ".wad") || has_ending(path, ".wad.gz"))
        program = "doom";
    else if (has_ending(path, ".ics"))
        program = "calendar";
    else if (has_ending(path, ".pdf"))
        program = "pdf";
    else if (has_ending(path, ".xlsx") || has_ending(path, ".xlsm") || has_ending(path, ".csv") || has_ending(path, ".tsv"))
        program = "sheet";
    else if (has_ending(path, ".ora"))
        program = "paint";
    else if (has_ending(path, ".docx"))
        program = "writer";
    else if (has_ending(path, ".vcf"))
        program = "contacts";
    else if (has_ending(path, ".theme"))
        program = "control";
    else if (has_ending(path, ".rdxapp"))
        program = "setup";
    else if (has_ending(path, ".zip") || has_ending(path, ".tar") || has_ending(path, ".tar.gz") || has_ending(path, ".tgz"))
        program = "files";
    return gui_open_with(program, path);
}

int gui_desktop_put(const char *path) {
    if (path[0] != '/' || strchr(path, '\n')) return -1;
    size_t n = strlen(path), len = 0;
    char *old = read_all(DESKTOP_ICONS, &len);
    /* Already there? (a line that is the path, a space and the place) */
    for (char *line = old; line && *line;) {
        if (strncmp(line, path, n) == 0 && line[n] == ' ') {
            free(old);
            return 1;
        }
        char *end = strchr(line, '\n');
        line = end ? end + 1 : line + strlen(line);
    }
    char *text = malloc(len + n + 16);
    if (!text) {
        free(old);
        return -1;
    }
    size_t at = 0;
    if (old) {
        memcpy(text, old, len);
        at = len;
        if (at && text[at - 1] != '\n') text[at++] = '\n';
    }
    at += (size_t)snprintf(text + at, n + 16, "%s -1 -1\n", path); /* (-1: the desktop finds it a place) */
    free(old);
    i64 wrote = file_write(DESKTOP_ICONS, text, at);
    free(text);
    return wrote < 0 ? -1 : 0;
}

int gui_desktop_add(const char *path) {
    int got = gui_desktop_put(path);
    if (got == 0 && gui_connect() >= 0) gui_settings_changed();
    return got;
}

void gui_window_close(gui_window *w) {
    gui_message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_DESTROY;
    m.window = w->id;
    send_message(&m);
    closed[closed_at] = w->id;
    closed_at = (closed_at + 1) % 8;
    for (gui_window **p = &all_windows; *p; p = &(*p)->next)
        if (*p == w) {
            *p = w->next;
            break;
        }
    shm_close(w->pixels.pixels);
    free(w);
}
