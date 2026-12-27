/* rdx.c - the RDX C runtime: startup code, system calls, and a tiny libc. */
#include "rdx.h"
#include "font8x16.h"

/* Compilers targeting Windows-style programs emit a reference to this in
   any code that uses floating point (the C library normally defines it). */
int _fltused = 0;

/* ---------------------------------------------------------------- syscalls */

#ifndef RDX_HOST /* (tools/host/hostsys.c has its own) */
i64 syscall(i64 number, i64 a, i64 b, i64 c) {
    i64 result;
    __asm__ volatile("int $0x80"
                     : "=a"(result)
                     : "a"(number), "D"(a), "S"(b), "d"(c)
                     : "memory", "cc");
    return result;
}

i64 syscall5(i64 number, i64 a, i64 b, i64 c, i64 d, i64 e) {
    i64 result;
    register i64 fourth __asm__("r10") = d;
    register i64 fifth __asm__("r8") = e;
    __asm__ volatile("int $0x80"
                     : "=a"(result)
                     : "a"(number), "D"(a), "S"(b), "d"(c), "r"(fourth), "r"(fifth)
                     : "memory", "cc");
    return result;
}
#endif

static void flush_at_exit(void);
void (*exit_first)(void);

void exit(int code) {
    void (*first)(void) = exit_first;
    exit_first = NULL;
    if (first) first();
    flush_at_exit();
    syscall(0, code, 0, 0);
    for (;;) {
    }
}

i64 fd_write(int fd, const void *buf, size_t len) {
    /* A pipe may take only part of it at a time; keep going until done. */
    size_t done = 0;
    while (done < len) {
        size_t chunk = len - done > 65536 ? 65536 : len - done;
        i64 n = syscall(17, fd, (i64)((const char *)buf + done), (i64)chunk);
        if (n < 0) return -1;
        done += (size_t)n;
    }
    return (i64)done;
}

i64 fd_write_part(int fd, const void *buf, size_t len) { return syscall(17, fd, (i64)buf, (i64)(len > 65536 ? 65536 : len)); }
i64 file_seek(int fd, i64 offset, int from) { return syscall(76, fd, offset, from); }
int file_truncate(int fd, i64 size) { return size < 0 ? -1 : (int)syscall(77, fd, size, 0); }
int file_abandon(int fd) { return (int)syscall(77, fd, -1, 0); }
int sync(void) {
    flush();
    return (int)syscall(78, 0, 0, 0);
}

int file_copy(const char *from, const char *to, void (*progress)(i64 bytes)) {
    static const size_t PIECE = 65536;
    int in = open(from, OPEN_READ);
    if (in < 0) return -1;
    int out = open(to, OPEN_WRITE);
    char *piece = out >= 0 ? malloc(PIECE) : NULL;
    i64 n = -1;
    if (piece) {
        while ((n = read(in, piece, PIECE)) > 0) {
            if (fd_write(out, piece, (size_t)n) < 0) {
                n = -1;
                break;
            }
            if (progress) progress(n);
        }
        free(piece);
    }
    if (out >= 0 && n < 0) file_abandon(out);
    if (out >= 0) close(out);
    close(in);
    return n < 0 ? -1 : 0;
}

i64 write(const char *buf, size_t len) { return fd_write(1, buf, len); }
i64 read(int fd, void *buf, size_t max) { return syscall(18, fd, (i64)buf, (i64)max); }
i64 recv_nb(int fd, void *buf, size_t max) { return syscall(38, fd, (i64)buf, (i64)max); }
int pipe(int fds[2]) { return (int)syscall(19, (i64)fds, 0, 0); }
int close(int fd) { return (int)syscall(20, fd, 0, 0); }
int spawn(const char *cmdline, int stdin_fd, int stdout_fd) { return (int)syscall(21, (i64)cmdline, stdin_fd, stdout_fd); }
int wait(int pid) { return (int)syscall(22, pid, 0, 0); }
int wait_or_stop(int pid) { return (int)syscall(22, pid, 1, 0); }
static int console_byte(void) { return (int)syscall(27, 0, 0, 0); }
int console_key(void) { return key_from(console_byte(), console_byte); }
int open(const char *path, int mode) { return (int)syscall(56, (i64)path, mode, 0); }
int poll(pollfd *fds, int count, int timeout_ms) {
    flush();
    return (int)syscall(61, (i64)fds, count, timeout_ms);
}
int pty_open(int fds[2]) { return (int)syscall(62, (i64)fds, 0, 0); }
int pty_resize(int fd, int cols, int rows) { return (int)syscall(63, fd, cols, rows); }
int pty_foreground(int fd, const int *pids, int count) { return (int)syscall(70, fd, (i64)pids, count); }
char *join_args(char *const argv[]) {
    size_t n = 1;
    int plain = 1, count = 0;
    for (; argv[count]; count++) {
        const char *a = argv[count];
        n += strlen(a) + 1;
        if (!*a) plain = 0;
        for (; *a; a++) plain &= *a > ' ' && *a != '"';
    }
    char *line = malloc(n + 1), *p = line;
    if (!line) return NULL;
    for (int i = 0; i < count; i++) {
        size_t k = strlen(argv[i]);
        memcpy(p, argv[i], k);
        p += k;
        if (!plain || i + 1 < count) *p++ = plain ? ' ' : ARG_SEPARATOR; /* (after every one: an empty last one counts) */
    }
    *p = 0;
    return line;
}

int spawn_args(char *const argv[], int stdin_fd, int stdout_fd, int stderr_fd) {
    char *line = join_args(argv);
    if (!line) return SPAWN_FAILED;
    int pid = spawn_fds(line, stdin_fd, stdout_fd, stderr_fd);
    free(line);
    return pid;
}

int spawn_fds(const char *cmdline, int stdin_fd, int stdout_fd, int stderr_fd) {
    return (int)syscall5(64, (i64)cmdline, stdin_fd, stdout_fd, stderr_fd, 0);
}
int set_foreground(const int *pids, int count) { return (int)syscall(55, (i64)pids, count, 0); }
int get_foreground(int *pids, int max) { return (int)syscall(87, 2, (i64)pids, max); }
void job_lead(int on) { syscall(87, 0, on, 0); }
int job_stop(void) {
    flush();
    return (int)syscall(87, 3, 0, 0);
}
void job_leave(void) { syscall(87, 1, 0, 0); }

const char *last_error(void) {
    static char text[128];
    if (syscall(57, (i64)text, sizeof(text), 0) < 0) text[0] = 0;
    return text;
}

/* ---------------------------------------------------------------- graphics */

static int display(display_info *info, int above) {
    struct {
        u64 address;
        unsigned width, height, stride, format;
        int x, y;
    } raw;
    flush();
    int fd = (int)syscall(65, (i64)&raw, above, 0);
    if (fd < 0) return -1;
    info->pixels = (unsigned *)raw.address;
    info->width = (int)raw.width;
    info->height = (int)raw.height;
    info->stride = (int)raw.stride;
    info->format = (int)raw.format;
    info->mouse_x = raw.x;
    info->mouse_y = raw.y;
    return fd;
}

int display_open(display_info *info) { return display(info, 0); }
int display_open_above(display_info *info) { return display(info, 1); }

int read_events(int fd, input_event *events, int max) {
    i64 n = read(fd, events, (size_t)max * sizeof(input_event));
    if (n == EINTR) return EINTR;
    return n < 0 ? -1 : (int)(n / (i64)sizeof(input_event));
}

canvas canvas_new(int width, int height) {
    canvas c = {malloc((size_t)width * (size_t)height * 4), width, height, width};
    return c;
}

/* Clip a rectangle to the canvas; returns 0 if nothing is left. */
static int clip(const canvas *c, int *x, int *y, int *w, int *h) {
    if (*x < 0) {
        *w += *x;
        *x = 0;
    }
    if (*y < 0) {
        *h += *y;
        *y = 0;
    }
    if (*x + *w > c->width) *w = c->width - *x;
    if (*y + *h > c->height) *h = c->height - *y;
    return *w > 0 && *h > 0;
}

void fill_rect(canvas *c, int x, int y, int w, int h, unsigned color) {
    if (!c->pixels || !clip(c, &x, &y, &w, &h)) return;
    for (int row = y; row < y + h; row++) {
        unsigned *p = c->pixels + (size_t)row * (size_t)c->stride + x;
        for (int i = 0; i < w; i++) p[i] = color;
    }
}

void draw_rect(canvas *c, int x, int y, int w, int h, unsigned color) {
    fill_rect(c, x, y, w, 1, color);
    fill_rect(c, x, y + h - 1, w, 1, color);
    fill_rect(c, x, y, 1, h, color);
    fill_rect(c, x + w - 1, y, 1, h, color);
}

void draw_line(canvas *c, int x0, int y0, int x1, int y1, int thickness, unsigned color) {
    /* Bresenham, stamping a square of the given thickness at each step. */
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, half = thickness / 2;
    for (;;) {
        fill_rect(c, x0 - half, y0 - half, thickness, thickness, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void draw_char(canvas *c, int x, int y, char ch, unsigned color) {
    unsigned char code = (unsigned char)ch;
    if (code < 32 || code > 127) code = '?';
    const unsigned char *glyph = FONT_8X16 + (code - 32) * CHAR_HEIGHT;
    for (int row = 0; row < CHAR_HEIGHT; row++) {
        int py = y + row;
        if (py < 0 || py >= c->height) continue;
        for (int col = 0; col < CHAR_WIDTH; col++) {
            int px = x + col;
            if (px >= 0 && px < c->width && (glyph[row] & (0x80 >> col)))
                c->pixels[(size_t)py * (size_t)c->stride + px] = color;
        }
    }
}

void draw_text(canvas *c, int x, int y, const char *text, unsigned color) {
    for (; *text; text++, x += CHAR_WIDTH) draw_char(c, x, y, *text, color);
}

void draw_text_scaled(canvas *c, int x, int y, const char *text, int scale, unsigned color) {
    if (scale <= 1) {
        draw_text(c, x, y, text, color);
        return;
    }
    for (; *text; text++, x += CHAR_WIDTH * scale) {
        unsigned char code = (unsigned char)*text;
        if (code < 32 || code > 127) code = '?';
        const unsigned char *glyph = FONT_8X16 + (code - 32) * CHAR_HEIGHT;
        for (int row = 0; row < CHAR_HEIGHT; row++) {
            for (int col = 0; col < CHAR_WIDTH; col++) {
                if (glyph[row] & (0x80 >> col)) fill_rect(c, x + col * scale, y + row * scale, scale, scale, color);
            }
        }
    }
}

void draw_glyphs(canvas *c, int x, int y, const char *text, int len, int cell, unsigned color, int flags) {
    int h = cell * 2;
    if (y + h <= 0 || y >= c->height) return;
    for (int i = 0; i < len; i++, x += cell) {
        if (x >= c->width) break;
        if (x + cell + 4 <= 0) continue;
        unsigned char code = (unsigned char)text[i];
        if (code < 32 || code > 127) code = '?';
        if (code == ' ') continue;
        const unsigned char *glyph = FONT_8X16 + (code - 32) * CHAR_HEIGHT;
        for (int ty = 0; ty < h; ty++) {
            int py = y + ty;
            if (py < 0 || py >= c->height) continue;
            unsigned char bits = glyph[ty * CHAR_HEIGHT / h];
            if (!bits) continue;
            int shift = (flags & GLYPH_ITALIC) ? (h - 1 - ty) * cell / 48 : 0;
            unsigned *row = c->pixels + (size_t)py * (size_t)c->stride;
            for (int tx = 0; tx < cell; tx++) {
                if (!(bits & (0x80 >> (tx * CHAR_WIDTH / cell)))) continue;
                int px = x + tx + shift;
                if (px >= 0 && px < c->width) row[px] = color;
                if ((flags & GLYPH_BOLD) && px + 1 >= 0 && px + 1 < c->width) row[px + 1] = color;
            }
        }
    }
}

/* ---- helpers for large pictures ----

   A piece of work is cut into parts. Which part is next is in one number,
   together with which piece of work it is and how many parts it has, so that
   a helper that comes late can never take a part of the wrong one. Helpers
   look for more for a moment before they go to sleep: often it comes at once. */

#define ROWS_WORTH 120000 /* pixels: less is done faster alone */
#define COPY_EASY 8       /* (just copying is that much less work, and it is the memory that limits it) */

static struct {
    void (*work)(void *, int, int);
    void *what;
    int from, to;
    volatile u64 ticket;        /* the piece << 40 | its parts << 20 | the next one */
    volatile int pieces, done, asleep, waiting, busy;
    int helpers, alone;
} rows;

static int rows_part(void) { /* do one; 0: there is none left */
    u64 t = __atomic_load_n(&rows.ticket, __ATOMIC_ACQUIRE);
    int parts = (int)(t >> 20 & 0xFFFFF), next = (int)(t & 0xFFFFF);
    if (next >= parts) return 0;
    if (!__atomic_compare_exchange_n(&rows.ticket, &t, t + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 1;
    int all = rows.to - rows.from; /* (nobody changes these before this part is done) */
    rows.work(rows.what, rows.from + (int)((i64)all * next / parts), rows.from + (int)((i64)all * (next + 1) / parts));
    if (__atomic_add_fetch(&rows.done, 1, __ATOMIC_SEQ_CST) == parts && __atomic_load_n(&rows.waiting, __ATOMIC_SEQ_CST)) word_wake(&rows.done, 1);
    return 1;
}

static void rows_helper(void *unused) {
    (void)unused;
    for (;;) {
        int seen = __atomic_load_n(&rows.pieces, __ATOMIC_SEQ_CST);
        while (rows_part()) {}
        int more = 0;
        for (int i = 0; i < 400 && !more; i++) {
            __asm__ volatile("pause");
            more = __atomic_load_n(&rows.pieces, __ATOMIC_ACQUIRE) != seen;
        }
        if (more) continue;
        __atomic_add_fetch(&rows.asleep, 1, __ATOMIC_SEQ_CST);
        word_wait(&rows.pieces, seen, -1);
        __atomic_sub_fetch(&rows.asleep, 1, __ATOMIC_SEQ_CST);
    }
}

void gfx_helpers(int count) {
    while (rows.helpers < count && rows.helpers < 8 && thread_create(rows_helper, NULL) >= 0) rows.helpers++;
}

void gfx_alone(int on) { rows.alone = on; }

void gfx_rows(void (*work)(void *, int, int), void *what, int from, int to, int width) {
    if (to <= from) return;
    if (!rows.helpers || rows.alone || to - from < 8 || (i64)(to - from) * width < ROWS_WORTH || __atomic_exchange_n(&rows.busy, 1, __ATOMIC_ACQUIRE)) {
        work(what, from, to);
        return;
    }
    int parts = (rows.helpers + 1) * 3;
    if (parts > to - from) parts = to - from;
    rows.work = work, rows.what = what, rows.from = from, rows.to = to;
    rows.done = 0;
    u64 piece = (rows.ticket >> 40) + 1;
    __atomic_store_n(&rows.ticket, piece << 40 | (u64)parts << 20, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&rows.pieces, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&rows.asleep, __ATOMIC_SEQ_CST)) word_wake(&rows.pieces, rows.helpers);
    while (rows_part()) {}
    for (int i = 0; i < 4000 && __atomic_load_n(&rows.done, __ATOMIC_ACQUIRE) < parts; i++) __asm__ volatile("pause");
    __atomic_store_n(&rows.waiting, 1, __ATOMIC_SEQ_CST);
    for (int d; (d = __atomic_load_n(&rows.done, __ATOMIC_SEQ_CST)) < parts;) word_wait(&rows.done, d, 2000);
    __atomic_store_n(&rows.waiting, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&rows.busy, 0, __ATOMIC_RELEASE);
}

typedef struct {
    unsigned *to;
    const unsigned *from;
    int to_stride, from_stride, w;
} copy_rows;

static void copy_some(void *what, int from, int to) {
    const copy_rows *c = what;
    for (int row = from; row < to; row++)
        memcpy(c->to + (size_t)row * (size_t)c->to_stride, c->from + (size_t)row * (size_t)c->from_stride, (size_t)c->w * 4);
}

static void swap_some(void *what, int from, int to) { /* (the screen has red and blue the other way round) */
    const copy_rows *c = what;
    for (int row = from; row < to; row++) {
        unsigned *out = c->to + (size_t)row * (size_t)c->to_stride;
        const unsigned *in = c->from + (size_t)row * (size_t)c->from_stride;
        for (int i = 0; i < c->w; i++) out[i] = (in[i] & 0xFF00) | (in[i] >> 16 & 0xFF) | (in[i] & 0xFF) << 16;
    }
}

void blit(canvas *dst, int dx, int dy, const canvas *src, int sx, int sy, int w, int h) {
    /* Clip against the source, then the destination. */
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    if (sx + w > src->width) w = src->width - sx;
    if (sy + h > src->height) h = src->height - sy;
    if (dx < 0) { w += dx; sx -= dx; dx = 0; }
    if (dy < 0) { h += dy; sy -= dy; dy = 0; }
    if (dx + w > dst->width) w = dst->width - dx;
    if (dy + h > dst->height) h = dst->height - dy;
    if (w <= 0 || h <= 0) return;
    copy_rows c = {dst->pixels + (size_t)dy * (size_t)dst->stride + dx, src->pixels + (size_t)sy * (size_t)src->stride + sx, dst->stride, src->stride, w};
    if (dst->pixels == src->pixels) copy_some(&c, 0, h); /* (within itself: in order) */
    else gfx_rows(copy_some, &c, 0, h, w / COPY_EASY);
}

void present(const display_info *screen, const canvas *c, int x, int y, int w, int h) {
    canvas target = screen_canvas(screen);
    if (!clip(&target, &x, &y, &w, &h) || !clip(c, &x, &y, &w, &h)) return;
    copy_rows r = {screen->pixels + (size_t)y * (size_t)screen->stride + x, c->pixels + (size_t)y * (size_t)c->stride + x, screen->stride, c->stride, w};
    gfx_rows(screen->format == 0 ? copy_some : swap_some, &r, 0, h, screen->format == 0 ? w / COPY_EASY : w);
}

canvas screen_canvas(const display_info *screen) {
    canvas c = {screen->pixels, screen->width, screen->height, screen->stride};
    return c;
}

int ping_send(const unsigned char ip[4], int sequence) { return (int)syscall(59, (i64)ip, sequence, 0); }
i64 ping_reply(int sequence) { return syscall(60, sequence, 0, 0); }
int file_rename(const char *from, const char *to) { return (int)syscall(73, (i64)from, (i64)to, 0); }
int file_replace(const char *from, const char *to) { return (int)syscall(73, (i64)from, (i64)to, 1); }
int file_set_time(const char *path, u64 when) { return (int)syscall(73, (i64)path, (i64)when, 2); }

i64 proc_read(int pid, u64 address, void *buf, size_t len) {
    size_t done = 0; /* (the kernel does at most 1 MiB at a time) */
    do {
        i64 n = syscall5(75, 0, pid, (i64)(address + done), (i64)((char *)buf + done), (i64)(len - done));
        if (n < 0) return -1;
        done += (size_t)n;
    } while (done < len);
    return (i64)done;
}
i64 proc_write(int pid, u64 address, const void *buf, size_t len) {
    size_t done = 0;
    do {
        i64 n = syscall5(75, 1, pid, (i64)(address + done), (i64)((const char *)buf + done), (i64)(len - done));
        if (n < 0) return -1;
        done += (size_t)n;
    } while (done < len);
    return (i64)done;
}
u64 proc_alloc(int pid, size_t len, int rights) {
    i64 r = syscall5(75, 2, pid, (i64)len, rights, 0);
    return r == -1 ? 0 : (u64)r;
}
int proc_protect(int pid, u64 address, size_t len, int rights) { return (int)syscall5(75, 3, pid, (i64)address, (i64)len, rights); }
void *proc_map(int pid, u64 address, size_t len) {
    i64 r = syscall5(75, 4, pid, (i64)address, (i64)len, 0);
    return r == -1 ? NULL : (void *)r;
}
int proc_unmap(void *pointer) { return (int)syscall5(75, 5, (i64)pointer, 0, 0, 0); }
int proc_thread(int pid, u64 function, u64 arg) { return (int)syscall5(75, 6, pid, (i64)function, (i64)arg, 0); }
u64 proc_base(int pid) {
    i64 at = syscall5(75, 8, pid, 0, 0, 0);
    return at == -1 ? 0 : (u64)at;
}
int proc_region(int pid, u64 from, mem_region *out) { return (int)syscall5(75, 7, pid, (i64)from, (i64)out, 0); }

int sound_open(int rate) { return (int)syscall5(72, 0, rate, 0, 0, 0); }
int sound_write(int id, const short *stereo, int frames) { return (int)syscall5(72, 1, id, (i64)stereo, frames, 0); }
int sound_waiting(int id) { return (int)syscall5(72, 2, id, 0, 0, 0); }
int sound_queued(int id) { return (int)syscall5(72, 6, id, 0, 0, 0); }
int sound_pause(int id, int on) { return (int)syscall5(72, 3, id, on, 0, 0); }
int sound_clear(int id) { return (int)syscall5(72, 4, id, 0, 0, 0); }
int sound_record(int microphone) { return (int)syscall5(72, 7, microphone, 0, 0, 0); }
int sound_take(int id, short *stereo, int frames) { return (int)syscall5(72, 8, id, (i64)stereo, frames, 0); }
int sound_close(int id) { return (int)syscall5(72, 5, id, 0, 0, 0); }
int kernel_debug(int what) { return (int)syscall(58, what, 0, 0); }

void *shm_open(const char *name, size_t size) {
    i64 r = syscall(23, (i64)name, (i64)size, 0);
    return r == -1 ? NULL : (void *)r;
}

int shm_unlink(const char *name) { return (int)syscall(24, (i64)name, 0, 0); }
int shm_close(void *address) { return (int)syscall(69, (i64)address, 0, 0); }
int local_listen(const char *name) { return (int)syscall(66, (i64)name, 0, 0); }
int local_connect(const char *name) { return (int)syscall(67, (i64)name, 0, 0); }
int local_accept(int listen_fd) { return (int)syscall(68, listen_fd, 0, 0); }
i64 file_list(int index, char *name, size_t max) { return syscall(25, index, (i64)name, (i64)max); }
int file_delete(const char *name) { return (int)syscall(26, (i64)name, 0, 0); }
int getcwd(char *buf, size_t max) {
    (void)max;
    return (int)syscall(39, (i64)buf, 0, 0);
}
int chdir(const char *path) { return (int)syscall(40, (i64)path, 0, 0); }
int mkdir(const char *path) { return (int)syscall(41, (i64)path, 0, 0); }
int rmdir(const char *path) { return (int)syscall(42, (i64)path, 0, 0); }

int isatty(int fd) { return syscall(54, fd, 0, 0) == 1; }

/* Standard input that is not the keyboard (a pipe or a file) is read a
   block at a time and handed out from here, so getchar() does not cost a
   system call per character. Keys are never buffered: each one is wanted
   the moment it is pressed. (Don't mix getchar() with read(0, ...) on the
   same piped input: read would miss what is waiting here.) */
static char in_buf[4096];
static i64 in_len, in_pos;
static int in_kind; /* 0 not known yet, 1 keyboard, 2 pipe or file */

static int stdin_is_buffered(void) {
    if (!in_kind) in_kind = isatty(0) ? 1 : 2;
    return in_kind == 2;
}

int getchar(void) {
    if (!stdin_is_buffered()) {
        flush(); /* show any prompt before waiting for a key */
        return (int)syscall(2, 0, 0, 0);
    }
    if (in_pos == in_len) {
        /* About to wait for more input: push our own output out first, so
           whoever is reading it is not kept waiting on us. */
        flush();
        in_len = read(0, in_buf, sizeof(in_buf));
        in_pos = 0;
        if (in_len <= 0) {
            in_len = 0;
            return -1;
        }
    }
    return (unsigned char)in_buf[in_pos++];
}

int pollchar(void) {
    flush();
    if (stdin_is_buffered() && in_pos < in_len) return (unsigned char)in_buf[in_pos++];
    return (int)syscall(11, 0, 0, 0);
}

void sleep_ms(u64 ms) {
    flush();
    syscall(3, (i64)ms, 0, 0);
}

u64 uptime_ms(void) { return (u64)syscall(4, 0, 0, 0); }
u64 time_us(void) { return (u64)syscall(79, 0, 0, 0); }
void sleep_until_us(u64 time) { syscall(80, (i64)time, 0, 0); }
int proc_nice(int pid) {
    i64 r = syscall(81, pid, 0, 0);
    return r < 0 ? 100 : (int)r - 20;
}
int proc_nice_set(int pid, int nice) { return syscall(81, pid, 1, nice) < 0 ? -1 : 0; }
void proc_front(int pid) { syscall(81, pid, 2, 0); }
int getpid(void) { return (int)syscall(5, 0, 0, 0); }

void *sbrk(i64 increment) {
    i64 r = syscall(6, increment, 0, 0);
    return r == -1 ? NULL : (void *)r;
}

#define AT_ONCE (1 << 20) /* more than this goes in pieces, for the kernel's sake */

i64 file_read(const char *name, void *buf, size_t max) {
    if (max <= AT_ONCE) return syscall(7, (i64)name, (i64)buf, (i64)max);
    int fd = open(name, OPEN_READ);
    if (fd < 0) return -1;
    size_t done = 0;
    i64 n;
    while (done < max && (n = read(fd, (char *)buf + done, max - done)) > 0) done += (size_t)n;
    i64 size = done < max && n < 0 ? -1 : file_seek(fd, 0, SEEK_END);
    close(fd);
    return size;
}

i64 file_write(const char *name, const void *buf, size_t len) {
    if (len <= AT_ONCE) return syscall(8, (i64)name, (i64)buf, (i64)len);
    int fd = open(name, OPEN_WRITE);
    if (fd < 0) return -1;
    i64 n = fd_write(fd, buf, len);
    if (n != (i64)len) file_abandon(fd);
    close(fd);
    return n == (i64)len ? 0 : -1;
}
void yield(void) { syscall(9, 0, 0, 0); }

static i64 console(i64 op, i64 a, i64 b) {
    flush();
    return syscall(10, op, a, b);
}

void screen_clear(void) { console(0, 0, 0); }
void screen_goto(int col, int row) { console(1, col, row); }
void screen_size(int *cols, int *rows) {
    i64 r = console(2, 0, 0);
    *cols = (int)(r >> 16);
    *rows = (int)(r & 0xFFFF);
}
void screen_color(unsigned rgb) { console(3, rgb, 0); }
void screen_clear_eol(void) { console(4, 0, 0); }
void screen_mirror(int on) { console(5, on, 0); }
void screen_left(int cells) {
    if (cells > 0) console(6, cells, 0);
}

/* ---------------------------------------------------------------- networking */

/* Names kept by hand: lines of /etc/hosts are "address name name...". */
static int hosts_lookup(const char *name, unsigned char ip[4]) {
    static const char FILE_NAME[] = "/etc/hosts";
    i64 size = file_read(FILE_NAME, 0, 0);
    if (size <= 0 || size > 1 << 20) return 0;
    char *text = malloc((size_t)size + 1);
    if (!text) return 0;
    i64 got = file_read(FILE_NAME, text, (size_t)size);
    text[got < 0 ? 0 : got < size ? got : size] = 0;
    size_t len = strlen(name);
    if (len && name[len - 1] == '.') len--;
    int found = 0;
    for (char *line = text; line && *line && !found;) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *note = strchr(line, '#');
        if (note) *note = 0;
        int a[4] = {0}, part = 0, digits = 0;
        char *p = line + strspn(line, " \t");
        for (; (*p >= '0' && *p <= '9') || *p == '.'; p++) {
            if (*p == '.') {
                if (!digits || ++part > 3) break;
                digits = 0;
            } else if (digits++ < 3) {
                a[part] = a[part] * 10 + (*p - '0');
            }
        }
        int good = part == 3 && digits && (*p == ' ' || *p == '\t');
        for (int i = 0; i < 4; i++) good &= a[i] <= 255;
        while (good && *p && !found) {
            p += strspn(p, " \t\r");
            size_t n = strcspn(p, " \t\r");
            if (n == len && n && strncasecmp(p, name, n) == 0) {
                for (int i = 0; i < 4; i++) ip[i] = (unsigned char)a[i];
                found = 1;
            }
            p += n;
        }
        line = next;
    }
    free(text);
    return found;
}

int net_resolve(const char *name, unsigned char ip[4]) {
    if (hosts_lookup(name, ip)) return 0;
    return (int)syscall(28, (i64)name, (i64)ip, 0);
}
int net_info(unsigned char out[16]) { return (int)syscall(36, (i64)out, 0, 0); }

int tcp_connect(const unsigned char ip[4], int port) {
    int fd = (int)syscall(29, (i64)ip, port, 0);
    if (fd < 0) return -1;
    /* The handshake runs in the background; wait for its outcome. */
    if (syscall(30, fd, 0, 0) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int tcp_connect_name(const char *host, int port) {
    unsigned char ip[4];
    if (net_resolve(host, ip) != 0) return -1;
    return tcp_connect(ip, port);
}

int tcp_listen(int port) { return (int)syscall(31, port, 0, 0); }
int tcp_accept(int listen_fd) { return (int)syscall(32, listen_fd, 0, 0); }
int tcp_shutdown(int fd) { return (int)syscall(37, fd, 0, 0); }
int udp_open(int port) { return (int)syscall(33, port, 0, 0); }

i64 udp_sendto(int fd, const unsigned char ip[4], int port, const void *buf, size_t len) {
    return syscall5(34, fd, (i64)ip, port, (i64)buf, (i64)len);
}

i64 udp_recvfrom(int fd, void *buf, size_t max, unsigned char ip[4], int *port) {
    unsigned char from[6];
    i64 n = syscall5(35, fd, (i64)buf, (i64)max, (i64)from, 0);
    if (n >= 0) {
        if (ip) memcpy(ip, from, 4);
        if (port) *port = from[4] | from[5] << 8;
    }
    return n;
}

/* ---------------------------------------------------------------- threads */

void thread_exit(void) {
    syscall(13, 0, 0, 0);
    for (;;) {
    }
}

/* Every thread starts here, so that returning from its function ends it. */
static void thread_start(void (*entry)(void *), void *arg) {
    entry(arg);
    thread_exit();
}

/* Has this program ever had more than one thread? */
static volatile int threaded;

int thread_create(void (*entry)(void *), void *arg) {
    threaded = 1;
    return (int)syscall(12, (i64)thread_start, (i64)entry, (i64)arg);
}

void thread_join(int tid) { syscall(14, tid, 0, 0); }
int gettid(void) { return (int)syscall(15, 0, 0, 0); }
int cpu_count(void) { return (int)syscall(16, 0, 0, 0); }

void mutex_lock(mutex_t *m) {
    /* 0: free, 1: held, 2: held and somebody sleeps until it is free. Try
       for a moment (the holder may be on another processor and about to be
       done), then sleep. */
    if (__sync_bool_compare_and_swap(&m->locked, 0, 1)) return;
    for (int i = 0; i < 200; i++) {
        __builtin_ia32_pause();
        if (!m->locked && __sync_bool_compare_and_swap(&m->locked, 0, 1)) return;
    }
    while (__atomic_exchange_n(&m->locked, 2, __ATOMIC_ACQUIRE)) word_wait(&m->locked, 2, -1);
}

void mutex_unlock(mutex_t *m) {
    if (__atomic_exchange_n(&m->locked, 0, __ATOMIC_RELEASE) == 2) word_wake(&m->locked, 1);
}

int word_wait(volatile int *word, int value, i64 timeout_us) { return (int)syscall(82, (i64)word, value, timeout_us); }
int word_wake(volatile int *word, int count) { return (int)syscall(83, (i64)word, count, 0); }

int cond_wait_for(cond_t *c, mutex_t *m, u64 ms) {
    int seen = c->count;
    mutex_unlock(m);
    int r = word_wait(&c->count, seen, ms == ~(u64)0 ? -1 : (i64)ms * 1000);
    mutex_lock(m);
    return r == -1 ? -1 : 0;
}

void cond_wait(cond_t *c, mutex_t *m) { cond_wait_for(c, m, ~(u64)0); }

void cond_wake(cond_t *c) {
    __atomic_fetch_add(&c->count, 1, __ATOMIC_SEQ_CST);
    word_wake(&c->count, 1 << 30);
}

/* The library's own shared state: the heap and the output buffer. */
static mutex_t heap_lock, out_lock;

/* ---------------------------------------------------------------- strings */

size_t strlen(const char *s) {
    const char *p = s;
    for (; (size_t)p & 7; p++)
        if (!*p) return (size_t)(p - s);
    for (;; p += 8) { /* eight at a time (never past the page the end is in) */
        u64 v = *(const u64 *)p;
        if ((v - 0x0101010101010101ull) & ~v & 0x8080808080808080ull) break;
    }
    while (*p) p++;
    return (size_t)(p - s);
}

int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int toupper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}

int strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
        if (x != y || !x) return x - y;
    }
    return 0;
}

char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) return (char *)last;
    }
}

char *strcat(char *dst, const char *src) {
    strcpy(dst + strlen(dst), src);
    return dst;
}

char *strncat(char *dst, const char *src, size_t n) {
    char *d = dst + strlen(dst);
    while (n-- && *src) *d++ = *src++;
    *d = 0;
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = 0;
    return dst;
}

char *strstr(const char *haystack, const char *needle) {
    size_t n = strlen(needle);
    for (; *haystack; haystack++) {
        if (strncmp(haystack, needle, n) == 0) return (char *)haystack;
    }
    return n == 0 ? (char *)haystack : NULL;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++)) {
    }
    return dst;
}

typedef long long block16 __attribute__((vector_size(16), may_alias));
typedef struct __attribute__((packed, may_alias)) {
    block16 b;
} block16_any; /* (anywhere) */

void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = dst;
    const unsigned char *s = src;
    /* 64 bytes at a time, written where multiples of 16 are. ("rep movs" is
       as fast for whole pages, but ten times slower for rows of pictures
       that begin at an odd place.) */
    if (n >= 128) {
        while ((size_t)d & 15) *d++ = *s++, n--;
        for (; n >= 64; n -= 64, d += 64, s += 64) {
            block16 a = ((const block16_any *)s)[0].b, b = ((const block16_any *)s)[1].b, c = ((const block16_any *)s)[2].b, e = ((const block16_any *)s)[3].b;
            ((block16 *)d)[0] = a, ((block16 *)d)[1] = b, ((block16 *)d)[2] = c, ((block16 *)d)[3] = e;
        }
    }
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d + n <= s || s + n <= d) return memcpy(dst, src, n);
    if (d < s) {
        while (n--) *d++ = *s++;
    } else {
        while (n--) d[n] = s[n];
    }
    return dst;
}

void *memset(void *dst, int value, size_t n) {
    unsigned char *d = dst;
    while (n--) *d++ = (unsigned char)value;
    return dst;
}

void *memchr(const void *data, int value, size_t n) {
    const unsigned char *d = data;
    for (; n; n--, d++)
        if (*d == (unsigned char)value) return (void *)d;
    return NULL;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++) {
        if (x[i] != y[i]) return x[i] - y[i];
    }
    return 0;
}

int atoi(const char *s) {
    int sign = 1, n = 0;
    while (*s == ' ') s++;
    if (*s == '-') {
        sign = -1;
        s++;
    }
    while (*s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
    return sign * n;
}

/* ---------------------------------------------------------------- heap
   A buddy allocator. Blocks are powers of two in size (32 bytes
   up), each at an address that is a multiple of its size (counted from
   the heap's start), with a 16-byte header recording its size class. A
   freed block whose "buddy" (the other half of the block twice its size)
   is free too is joined with it, again and again: memory freed in small
   pieces can come back together for big requests, and big free blocks
   are split for small ones.

   Small requests (up to 1008 bytes: most of them) do not each take a power
   of two: they share blocks of 16 KiB, "slabs", cut into pieces of one
   size, a multiple of 16. The 8 bytes before a piece say SLAB_PIECE; in
   other blocks they are 0 while in use. A slab with no piece in use goes
   back to the buddies. */

#define BLOCK_FREE ((size_t)1 << 63) /* (in Block.class: on a free list) */

typedef struct Block {
    size_t class;            /* size class (block size = 1 << class), | BLOCK_FREE */
    struct Block *next_free; /* free blocks: the next on the list ... */
} Block;                     /* ... and the previous, just after the header */

static Block *free_lists[48];
static char *heap_start, *heap_end; /* what sbrk has given */

static size_t class_for(size_t size) {
    size_t class = 5; /* smallest block: 32 bytes including the header */
    while (((size_t)1 << class) < size + sizeof(Block)) class++;
    return class;
}

static Block **prev_of(Block *b) { return (Block **)(b + 1); }

static void list_push(Block *b, size_t class) {
    b->class = class | BLOCK_FREE;
    b->next_free = free_lists[class];
    *prev_of(b) = NULL;
    if (free_lists[class]) *prev_of(free_lists[class]) = b;
    free_lists[class] = b;
}

static void list_remove(Block *b, size_t class) {
    Block *prev = *prev_of(b);
    if (prev) prev->next_free = b->next_free;
    else free_lists[class] = b->next_free;
    if (b->next_free) *prev_of(b->next_free) = prev;
    b->class = class;
}

/* A block of `class` from fresh memory at the heap's end, aligned to its
   size (the gap before it becomes free blocks). */
static Block *heap_grow(size_t class) {
    if (!heap_start) heap_start = heap_end = sbrk(0);
    if (!heap_start) return NULL;
    size_t size = (size_t)1 << class;
    size_t at = (size_t)(heap_end - heap_start);
    size_t aligned = (at + size - 1) & ~(size - 1);
    if (!sbrk((i64)(aligned + size - at))) return NULL;
    /* the gap: the biggest aligned free blocks that fit */
    while (at < aligned) {
        size_t c = 5;
        while (c + 1 < 48 && (at & (((size_t)1 << (c + 1)) - 1)) == 0 && at + ((size_t)1 << (c + 1)) <= aligned) c++;
        list_push((Block *)(heap_start + at), c);
        at += (size_t)1 << c;
    }
    heap_end = heap_start + aligned + size;
    Block *b = (Block *)(heap_start + aligned);
    b->class = class;
    return b;
}

/* A block of 1 << class bytes. The lock is held. */
static Block *block_take(size_t class) {
    Block *b = NULL;
    size_t c = class;
    while (c < 48 && !free_lists[c]) c++;
    if (c < 48) { /* a free block this size, or a bigger one split in halves */
        b = free_lists[c];
        list_remove(b, c);
        while (c > class) {
            c--;
            list_push((Block *)((char *)b + ((size_t)1 << c)), c);
        }
        b->class = class;
    } else if (class < 21 && heap_end - heap_start >= ((i64)4 << 20) && (b = heap_grow(21))) {
        /* a program that uses much gets 2 MiB at a time (the system has
           those ready, and the processor finds its way in them faster) */
        for (c = 21; c > class;) {
            c--;
            list_push((Block *)((char *)b + ((size_t)1 << c)), c);
        }
        b->class = class;
    } else {
        b = heap_grow(class);
    }
    if (b) b->next_free = NULL;
    return b;
}

#define SLAB_CLASS 14
#define SLAB_MOST 1008                /* the biggest request that shares */
#define SLAB_PIECE 0x5244580000000000ull /* | the piece's size */

typedef struct Slab {
    Block head;
    struct Slab *next, *prev;         /* the slabs of this size with room */
    size_t free_list;                 /* pieces freed: where the first is (0: none; each holds the next) */
    unsigned size, used, cut, most;   /* pieces: their size, in use, handed out at least once, how many fit */
} Slab;                               /* (56 bytes: pieces start 8 further on, so what they hold is at multiples of 16) */

static Slab *slabs[SLAB_MOST / 16 + 2];

static void slab_link(Slab *s) {
    Slab **first = &slabs[s->size / 16];
    s->prev = NULL;
    s->next = *first;
    if (*first) (*first)->prev = s;
    *first = s;
}

static void slab_unlink(Slab *s) {
    if (s->prev) s->prev->next = s->next;
    else slabs[s->size / 16] = s->next;
    if (s->next) s->next->prev = s->prev;
}

static void *slab_take(size_t size) {
    size_t piece = (size + 8 + 15) & ~(size_t)15;
    if (piece < 32) piece = 32;
    Slab *s = slabs[piece / 16];
    if (!s) {
        s = (Slab *)block_take(SLAB_CLASS);
        if (!s) return NULL;
        s->free_list = 0;
        s->size = (unsigned)piece;
        s->used = s->cut = 0;
        s->most = (unsigned)((((size_t)1 << SLAB_CLASS) - sizeof(Slab)) / piece);
        slab_link(s);
    }
    size_t at = s->free_list;
    if (at) {
        s->free_list = *(size_t *)(at + 8);
        __builtin_prefetch((void *)s->free_list, 1); /* (the next one asked for) */
    } else {
        at = (size_t)(s + 1) + (size_t)s->cut++ * piece;
        *(size_t *)at = SLAB_PIECE | piece;
    }
    if (++s->used == s->most) slab_unlink(s);
    return (void *)(at + 8);
}

static void buddy_free(Block *b);

static void slab_free(void *ptr) {
    size_t at = (size_t)ptr - 8;
    Slab *s = (Slab *)(heap_start + ((at - (size_t)heap_start) & ~(((size_t)1 << SLAB_CLASS) - 1)));
    *(size_t *)ptr = s->free_list;
    s->free_list = at;
    if (s->used-- == s->most) slab_link(s);
    if (!s->used && (s->next || s->prev)) { /* (the last one of its size is kept) */
        slab_unlink(s);
        buddy_free(&s->head);
    }
}

/* How much fits in what malloc returned. */
static size_t room_of(void *ptr) {
    size_t tag = ((size_t *)ptr)[-1];
    if (tag) return (tag & 0xFFFF) - 8;
    return ((size_t)1 << ((Block *)ptr - 1)->class) - sizeof(Block);
}

void *malloc(size_t size) {
    size_t class = class_for(size);
    if (class >= 40) return NULL;
    mutex_lock(&heap_lock);
    void *p;
    if (size <= SLAB_MOST) {
        p = slab_take(size);
    } else {
        Block *b = block_take(class);
        p = b ? b + 1 : NULL;
    }
    mutex_unlock(&heap_lock);
    return p;
}

size_t heap_free_bytes(void) {
    size_t total = 0;
    mutex_lock(&heap_lock);
    for (int c = 0; c < 48; c++) {
        for (Block *b = free_lists[c]; b; b = b->next_free) total += (size_t)1 << c;
    }
    for (size_t i = 0; i < sizeof(slabs) / sizeof(slabs[0]); i++) {
        for (Slab *s = slabs[i]; s; s = s->next) total += (size_t)(s->most - s->used) * s->size;
    }
    mutex_unlock(&heap_lock);
    return total;
}

static void buddy_free(Block *b) {
    size_t class = b->class & ~BLOCK_FREE;
    /* join with the buddy while it is free and whole */
    while (class < 39) {
        size_t off = (size_t)((char *)b - heap_start);
        Block *buddy = (Block *)(heap_start + (off ^ ((size_t)1 << class)));
        if ((char *)buddy + ((size_t)1 << class) > heap_end || buddy->class != (class | BLOCK_FREE)) break;
        list_remove(buddy, class);
        if (buddy < b) b = buddy;
        class++;
    }
    list_push(b, class);
}

void free(void *ptr) {
    if (!ptr) return;
    mutex_lock(&heap_lock);
    if (((size_t *)ptr)[-1]) slab_free(ptr);
    else buddy_free((Block *)ptr - 1);
    mutex_unlock(&heap_lock);
}

void *calloc(size_t count, size_t size) {
    if (size && count > (size_t)-1 / size) return NULL;
    void *p = malloc(count * size);
    if (p) memset(p, 0, count * size);
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);
    size_t have = room_of(ptr);
    if (size <= have) return ptr;
    void *fresh = malloc(size);
    if (!fresh) return NULL;
    memcpy(fresh, ptr, have);
    free(ptr);
    return fresh;
}

/* ---------------------------------------------------------------- whole files and lines */

char *read_all(const char *name, size_t *len) {
    size_t size = 0, cap = 0;
    char *data = NULL;
    if (name) {
        i64 n = file_read(name, NULL, 0);
        if (n < 0) return NULL;
        size = (size_t)n;
        data = malloc(size + 1);
        if (!data) return NULL;
        if (file_read(name, data, size) < 0) {
            free(data);
            return NULL;
        }
    } else {
        /* Standard input: read until it ends, growing the buffer. */
        for (;;) {
            if (size + 4096 + 1 > cap) {
                cap = cap ? cap * 2 : 8192;
                data = realloc(data, cap);
                if (!data) return NULL;
            }
            i64 n = read(0, data + size, 4096);
            if (n <= 0) break;
            size += (size_t)n;
        }
    }
    data[size] = 0;
    if (len) *len = size;
    return data;
}

char **split_lines(char *text, int *count) {
    int cap = 64, n = 0;
    char **lines = malloc(sizeof(char *) * (size_t)cap);
    char *p = text;
    while (*p) {
        if (n == cap) lines = realloc(lines, sizeof(char *) * (size_t)(cap *= 2));
        lines[n++] = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
    }
    *count = n;
    return lines;
}

/* ---------------------------------------------------------------- console */

/* Output is collected here and flushed on newline, so printf doesn't cost
   one system call per character. */
static char out_buf[512];
static size_t out_len;

/* The buffer is shared by all threads. The public functions take out_lock
   once per call, so a whole printf from one thread stays in one piece; the
   helpers below assume it is already held. */
static void flush_unlocked(void) {
    if (out_len) {
        write(out_buf, out_len);
        out_len = 0;
    }
}

static void put(int c) {
    out_buf[out_len++] = (char)c;
    if (c == '\n' || out_len == sizeof(out_buf)) flush_unlocked();
}

void flush(void) {
    mutex_lock(&out_lock);
    flush_unlocked();
    mutex_unlock(&out_lock);
}

/* exit() may be called from a signal handler that interrupted this very
   thread in the middle of printing, with the lock held. Waiting for it
   would then wait for ever, so give up after a while and exit anyway. */
static void flush_at_exit(void) {
    int tries = 0;
    while (__sync_lock_test_and_set(&out_lock.locked, 1)) {
        if (++tries > 200) return;
        yield();
    }
    flush_unlocked();
    mutex_unlock(&out_lock);
}

/* ---------------------------------------------------------------- signals */

static sighandler_t signal_handlers[32];

/* The kernel calls this (on the first thread) for every signal. */
static void signal_entry(int number) {
    sighandler_t handler = signal_handlers[number & 31];
    if (handler == SIG_IGN) return;
    if (handler == SIG_DFL) {
        if (number == SIGCONT) return;
        syscall(0, 128 + number, 0, 0); /* end at once: no flushing, no waiting */
    }
    /* If this thread was interrupted while printing or allocating, it holds
       the library's locks and the handler could never take them. In a
       single-threaded program that is certainly what a held lock means, so
       lend them to the handler. */
    int had_out = out_lock.locked, had_heap = heap_lock.locked;
    if (!threaded) out_lock.locked = heap_lock.locked = 0;
    handler(number);
    if (!threaded) {
        out_lock.locked = had_out;
        heap_lock.locked = had_heap;
    }
}

sighandler_t signal(int number, sighandler_t handler) {
    if (number < 1 || number > 31 || number == SIGKILL) return SIG_DFL;
    sighandler_t old = signal_handlers[number];
    signal_handlers[number] = handler;
    /* The kernel knows one entry point per program; it is needed as long as
       any signal has a handler. */
    int any = 0;
    for (int i = 1; i < 32; i++) any |= signal_handlers[i] != SIG_DFL;
    int wanted = 0; /* (the kernel asks only about these) */
    if (signal_handlers[SIGCONT] != SIG_DFL) wanted |= 1 << SIGCONT;
    if (signal_handlers[SIGTSTP] != SIG_DFL) wanted |= 1 << SIGTSTP;
    syscall(43, any ? (i64)signal_entry : 0, wanted, 0);
    return old;
}

int kill(int pid, int number) { return (int)syscall(45, pid, number, 0); }

/* ---------------------------------------------------------------- environment, time, system */

char *getenv(const char *name) {
    static char value[1024], *big;
    static i64 room;
    i64 n = syscall(46, (i64)name, (i64)value, sizeof(value));
    if (n < (i64)sizeof(value)) return n < 0 ? NULL : value;
    if (n >= room) {
        free(big);
        big = malloc((size_t)n + 1);
        room = big ? n + 1 : 0;
        if (!big) return value; /* (the beginning of it) */
    }
    return syscall(46, (i64)name, (i64)big, room) < 0 ? NULL : big;
}

int setenv(const char *name, const char *value) { return (int)syscall(47, (i64)name, (i64)(value ? value : ""), 0); }
int unsetenv(const char *name) { return (int)syscall(47, (i64)name, 0, 0); }
i64 env_entry(int index, char *buf, size_t max) { return syscall(48, index, (i64)buf, (i64)max); }

u64 time_now(void) { return (u64)syscall(49, 0, 0, 0); }

int time_zone_minutes(void) {
    sys_info info;
    if (sysinfo(&info) != 0) return 0;
    return (int)info.zone_minutes;
}

u64 local_time(void) {
    i64 t = (i64)time_now() + (i64)time_zone_minutes() * 60;
    return t > 0 ? (u64)t : 0;
}

void getrandom(void *buf, size_t len) {
    for (size_t done = 0; done < len;) {
        size_t n = len - done > 4096 ? 4096 : len - done;
        syscall(71, (i64)((char *)buf + done), (i64)n, 0);
        done += n;
    }
}

static void two_digits(char *at, u64 value) {
    at[0] = (char)('0' + value / 10 % 10);
    at[1] = (char)('0' + value % 10);
}

void format_time(u64 seconds, char buf[20]) {
    /* Days since 1970 -> year, month, day (the "civil from days" method). */
    u64 z = seconds / 86400 + 719468;
    u64 era = z / 146097;
    u64 doe = z - era * 146097;
    u64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    u64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    u64 mp = (5 * doy + 2) / 153;
    u64 day = doy - (153 * mp + 2) / 5 + 1;
    u64 month = mp < 10 ? mp + 3 : mp - 9;
    u64 year = yoe + era * 400 + (month <= 2);
    u64 t = seconds % 86400;
    two_digits(buf, year / 100);
    two_digits(buf + 2, year % 100);
    buf[4] = '-';
    two_digits(buf + 5, month);
    buf[7] = '-';
    two_digits(buf + 8, day);
    buf[10] = ' ';
    two_digits(buf + 11, t / 3600);
    buf[13] = ':';
    two_digits(buf + 14, t / 60 % 60);
    buf[16] = ':';
    two_digits(buf + 17, t % 60);
    buf[19] = 0;
}

int file_stat(const char *path, i64 *size, u64 *modified) {
    u64 out[2];
    int kind = (int)syscall(50, (i64)path, (i64)out, 0);
    if (kind < 0) return -1;
    if (size) *size = (i64)out[0];
    if (modified) *modified = out[1];
    return kind;
}

int file_look(const char *path, file_info *out, int follow) { return (int)syscall(84, follow ? 0 : 1, (i64)path, (i64)out); }
int file_set_mode(const char *path, int mode) { return (int)syscall(84, 2, (i64)path, mode); }
int file_set_owner(const char *path, int owner, int group) { return (int)syscall5(84, 3, (i64)path, owner, group, 0); }
int file_link(const char *target, const char *path) { return (int)syscall(84, 4, (i64)target, (i64)path); }
int file_link_target(const char *path, char *buf, size_t max) { return (int)syscall5(84, 5, (i64)path, (i64)buf, (i64)max, 0); }

int file_watch(const char *path, int deep) { return (int)syscall(86, (i64)path, deep, 0); }

int user_id(void) { return (int)(unsigned)syscall(85, 0, 0, 0); }
int user_group(void) { return (int)(syscall(85, 0, 0, 0) >> 32); }
int user_origin(void) { return (int)syscall(85, 1, 0, 0); }
int user_of(int pid) { return (int)syscall(85, 2, pid, 0); }
int local_peer(int fd) { return (int)syscall(85, 5, fd, 0); }
int user_become(int user, int group) { return (int)syscall(85, 3, user, group); }
int user_end_programs(int user) { return (int)syscall(85, 4, user, 0); }

const char *home_path(const char *name) {
    static char *known[128];
    static int count;
    static mutex_t lock;
    static char room[600];
    mutex_lock(&lock);
    const char *home = getenv("HOME");
    snprintf(room, sizeof(room), "%s/%s", home && strcmp(home, "/") ? home : "", name);
    char *found = NULL;
    for (int i = 0; i < count && !found; i++)
        if (!strcmp(known[i], room)) found = known[i];
    if (!found && (found = malloc(strlen(room) + 1)) != NULL) {
        strcpy(found, room);
        if (count < 128) known[count++] = found;
    }
    mutex_unlock(&lock);
    return found ? found : "";
}

const char *home_at(const char *path) { return path[0] == '~' && path[1] == '/' ? home_path(path + 2) : path; }

i64 proc_memory(int pid) { return syscall(74, pid, 0, 0); }
int proc_list(int index, proc_info *out) { return (int)syscall(51, index, (i64)out, 0); }
int sysinfo(sys_info *out) { return (int)syscall(52, (i64)out, 0, 0); }

void shutdown(void) {
    flush();
    syscall(53, 0, 0, 0);
}

void reboot(void) {
    flush();
    syscall(53, 1, 0, 0);
}

int putchar(int c) {
    mutex_lock(&out_lock);
    put(c);
    mutex_unlock(&out_lock);
    return c;
}

int puts(const char *s) {
    mutex_lock(&out_lock);
    while (*s) put(*s++);
    put('\n');
    mutex_unlock(&out_lock);
    return 0;
}

/* Where formatted text goes: the console (buf NULL) or a buffer. */
typedef struct {
    char *buf;
    size_t size, len;
} Sink;

static void emit(Sink *o, int c) {
    if (!o->buf) put(c);
    else if (o->len + 1 < o->size) o->buf[o->len] = (char)c;
    o->len++;
}

/* How a piece is to be printed: %[flags][width][.precision] */
typedef struct {
    int width, precision; /* (precision: -1 if not given) */
    int left, plus, space, zero, hash;
} Spec;

/* `len` characters, with what goes before them (a sign, 0x) and filled up to
   the width; `zeros` more go between the two. */
static void print_piece(Sink *o, const Spec *s, const char *before, const char *text, int len, int zeros) {
    int fill = s->width - (int)strlen(before) - zeros - len;
    if (!s->left) while (fill-- > 0) emit(o, ' ');
    while (*before) emit(o, *before++);
    while (zeros-- > 0) emit(o, '0');
    while (len-- > 0) emit(o, *text++);
    if (s->left) while (fill-- > 0) emit(o, ' ');
}

static void print_number(Sink *o, Spec *s, u64 value, unsigned base, int negative, int is_signed, int capital) {
    char digits[24], before[4];
    int at = 24, n = 0;
    const char *names = capital ? "0123456789ABCDEF" : "0123456789abcdef";
    if (is_signed && (negative || s->plus || s->space)) before[n++] = negative ? '-' : s->plus ? '+' : ' ';
    if (s->hash && base == 16 && value) before[n++] = '0', before[n++] = capital ? 'X' : 'x';
    before[n] = 0;
    if (value || s->precision != 0) {
        do {
            digits[--at] = names[value % base];
            value /= base;
        } while (value);
    }
    int len = 24 - at, zeros = s->precision > len ? s->precision - len : 0;
    if (s->hash && base == 8 && !zeros && (at == 24 || digits[at] != '0')) zeros = 1;
    if (s->zero && !s->left && s->precision < 0 && s->width > len + n) zeros = s->width - len - n;
    print_piece(o, s, before, digits + at, len, zeros);
}

/* %f, and for sizes it is not good for, %e. (Right to about 15 digits.) */
/* The digits of a whole number too large for 64 bits; how many. */
static int large_digits(double v, char *text) {
    union { double d; u64 bits; } u = {v};
    unsigned part[36] = {0}; /* nine digits in each, the last ones first */
    u64 m = (u.bits & 0xFFFFFFFFFFFFFull) | 1ull << 52;
    int parts = 0, n = 0;
    for (; m; m /= 1000000000) part[parts++] = (unsigned)(m % 1000000000);
    for (int twice = (int)(u.bits >> 52 & 0x7FF) - 1075; twice > 0; twice--) {
        unsigned over = 0;
        for (int i = 0; i < parts; i++) {
            unsigned x = part[i] * 2 + over;
            over = x >= 1000000000;
            part[i] = over ? x - 1000000000 : x;
        }
        if (over) part[parts++] = over;
    }
    for (int i = parts; i-- > 0;)
        for (unsigned unit = 100000000; unit; unit /= 10) {
            char c = (char)('0' + part[i] / unit % 10);
            if (n || c != '0') text[n++] = c;
        }
    return n;
}

static void print_real(Sink *o, Spec *s, double v, int kind) {
    char text[360], before[2] = {0, 0};
    union { double d; u64 bits; } u = {v};
    int n = 0, places = s->precision < 0 ? 6 : s->precision > 17 ? 17 : s->precision, trim = 0, e = 0;
    if (u.bits >> 63) {
        before[0] = '-';
        v = -v;
    } else if (s->plus || s->space) {
        before[0] = s->plus ? '+' : ' ';
    }
    if ((u.bits << 1) >= 0xFFE0000000000000ull) {
        print_piece(o, s, before, (u.bits << 12) ? "nan" : "inf", 3, 0);
        return;
    }
    if ((kind | 32) == 'f' && v >= 1e18) {
        n = large_digits(v, text);
        v = 0;
    }
    if ((kind | 32) != 'f') { /* its power of ten */
        double w = v;
        if (w > 0) {
            while (w >= 1e16) w /= 1e16, e += 16;
            while (w >= 10) w /= 10, e++;
            while (w < 1e-15) w *= 1e16, e -= 16;
            while (w < 1) w *= 10, e--;
        }
        int g = (kind | 32) == 'g';
        if (g) {
            if (!places) places = 1;
            trim = !s->hash;
            double half = 0.5;
            for (int i = 1; i < places; i++) half /= 10;
            if (w + half >= 10) w /= 10, e++;
        }
        if (g && e >= -4 && e < places) {
            places -= 1 + e;
            kind = 'f';
        } else {
            if (g) places--;
            kind = 'e';
            v = w;
        }
    }
    u64 unit = 1;
    for (int i = 0; i < places; i++) unit *= 10;
    u64 whole = (u64)v, part = 0;
    double rest = (v - (double)whole) * (double)unit;
    part = (u64)rest;
    double over = rest - (double)part;
    if (over > 0.5 || (over == 0.5 && ((places ? part : whole) & 1))) part++;
    if (part >= unit) part -= unit, whole++;
    if (kind == 'e' && whole >= 10) whole = 1, e++;
    char digits[24];
    int d = 0;
    if (!n)
        do digits[d++] = (char)('0' + whole % 10); while (whole /= 10);
    while (d) text[n++] = digits[--d];
    if (places || s->hash) text[n++] = '.';
    for (int i = places; i-- > 0; part /= 10) text[n + i] = (char)('0' + part % 10);
    n += places;
    if (trim && places) {
        while (text[n - 1] == '0') n--;
        if (text[n - 1] == '.') n--;
    }
    if (kind == 'e') {
        text[n++] = 'e';
        text[n++] = e < 0 ? '-' : '+';
        if (e < 0) e = -e;
        if (e > 99) text[n++] = (char)('0' + e / 100);
        text[n++] = (char)('0' + e / 10 % 10);
        text[n++] = (char)('0' + e % 10);
    }
    int room = s->width - n - (before[0] != 0);
    print_piece(o, s, before, text, n, s->zero && !s->left && room > 0 ? room : 0);
}

static void format(Sink *o, const char *fmt, va_list ap);

/* One whole formatted message is written under the lock, so output from
   different threads never interleaves mid-line. */
int vprintf(const char *fmt, va_list ap) {
    Sink o = {NULL, 0, 0};
    mutex_lock(&out_lock);
    format(&o, fmt, ap);
    mutex_unlock(&out_lock);
    return (int)o.len;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    Sink o = {buf, size, 0};
    format(&o, fmt, ap);
    if (size) buf[o.len < size ? o.len : size - 1] = 0;
    if (size && o.len >= size) utf8_trim(buf); /* (no half letters at the end) */
    return (int)o.len;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

static void format(Sink *o, const char *fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            emit(o, *fmt);
            continue;
        }
        const char *start = fmt++;
        Spec s = {0, -1, 0, 0, 0, 0, 0};
        int size = 4;
        for (;; fmt++) {
            if (*fmt == '-') s.left = 1;
            else if (*fmt == '+') s.plus = 1;
            else if (*fmt == ' ') s.space = 1;
            else if (*fmt == '0') s.zero = 1;
            else if (*fmt == '#') s.hash = 1;
            else break;
        }
        if (*fmt == '*') {
            s.width = va_arg(ap, int);
            if (s.width < 0) s.left = 1, s.width = -s.width;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') s.width = s.width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            s.precision = 0;
            if (*++fmt == '*') {
                s.precision = va_arg(ap, int);
                fmt++;
            }
            while (*fmt >= '0' && *fmt <= '9') s.precision = s.precision * 10 + (*fmt++ - '0');
        }
        for (;; fmt++) {
            if (*fmt == 'l') size = fmt[1] == 'l' ? 8 : size; /* (a long has 32 bits here) */
            else if (*fmt == 'h') size = size == 2 ? 1 : 2;
            else if (*fmt == 'z' || *fmt == 'j' || *fmt == 't') size = 8;
            else break;
        }
        switch (*fmt) {
        case 'd':
        case 'i': {
            i64 v = size == 8 ? va_arg(ap, i64) : va_arg(ap, int);
            if (size == 2) v = (short)v;
            if (size == 1) v = (signed char)v;
            print_number(o, &s, v < 0 ? 0 - (u64)v : (u64)v, 10, v < 0, 1, 0);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': { /* (X: capitals, as web addresses want) */
            u64 v = size == 8 ? va_arg(ap, u64) : va_arg(ap, unsigned);
            if (size == 2) v = (unsigned short)v;
            if (size == 1) v = (unsigned char)v;
            print_number(o, &s, v, *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16, 0, 0, *fmt == 'X');
            break;
        }
        case 'p': {
            u64 v = va_arg(ap, u64);
            if (!v) {
                print_piece(o, &s, "", "0x0", 3, 0);
                break;
            }
            s.hash = 1;
            print_number(o, &s, v, 16, 0, 0, 0);
            break;
        }
        case 'e':
        case 'E':
        case 'f':
        case 'F':
        case 'g':
        case 'G':
            print_real(o, &s, va_arg(ap, double), *fmt | 32);
            break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            print_piece(o, &s, "", &c, 1, 0);
            break;
        }
        case 's': {
            const char *text = va_arg(ap, const char *);
            if (!text) text = "(null)";
            int len = 0;
            while (text[len] && (s.precision < 0 || len < s.precision)) len++;
            if (s.width) s.width += len - text_cells(text, len);
            print_piece(o, &s, "", text, len, 0);
            break;
        }
        case '%':
            emit(o, '%');
            break;
        default: /* not one we know: as it stands */
            emit(o, '%');
            fmt = start;
        }
    }
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    return 0;
}

int eprintf(const char *fmt, ...) {
    char small[512], *text = small;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (n >= (int)sizeof(small) && (text = malloc((size_t)n + 1)) != NULL) {
        va_start(ap, fmt);
        vsnprintf(text, (size_t)n + 1, fmt, ap);
        va_end(ap);
    } else if (n >= (int)sizeof(small)) {
        text = small;
        n = sizeof(small) - 1;
    }
    flush(); /* (what was printed before comes before) */
    fd_write(2, text, (size_t)n);
    if (text != small) free(text);
    return n;
}

int readline(char *buf, int max) {
    int n = 0;
    buf[0] = 0;
    for (;;) {
        int c = getkey(), was = n;
        if (c == '\n') {
            write("\n", 1);
            break;
        }
        if (c == -1 && !isatty(0)) break;
        if (c != 8 && c < 32) continue;
        char typed[5];
        if (c != 8 && !key_text(c, typed)) continue;
        int cells = text_cells(buf, n);
        text_edit(buf, (size_t)max, &n, c);
        if (n > was) write(buf + was, (size_t)(n - was));
        for (cells -= text_cells(buf, n); cells > 0; cells--) write("\b", 1);
    }
    return n;
}

int print_file(const char *path) {
    size_t len;
    char *data = read_all(path, &len);
    if (!data) {
        printf("%s: no such file\n", path);
        return 1;
    }
    flush();
    write(data, len);
    free(data);
    return 0;
}

/* ---------------------------------------------------------------- startup */

int main(int argc, char **argv);

static char *tail_text = "";

const char *command_tail(void) { return tail_text; }

static char own_name[32];

const char *program_name(void) { return own_name; }

/* Functions with arrays keep a secret number between them and the return
   address, and look at it before they return (clang's -fstack-protector):
   writing past the end of an array is found out before it can do harm. */
u64 __security_cookie = 0x2B992DDFA232;

__attribute__((noinline, noreturn, used)) void stack_was_overwritten(void) {
    for (;;) __asm__ volatile("ud2"); /* (crashlog knows this name) */
}

__attribute__((no_stack_protector)) void __security_check_cookie(u64 found) {
    if (found != __security_cookie) stack_was_overwritten();
}

/* The kernel jumps here with the command line as the only argument. */
__attribute__((no_stack_protector)) void _start(char *cmdline) {
    getrandom(&__security_cookie, sizeof(__security_cookie));
    __security_cookie &= 0xFFFFFFFFFFFFull << 8; /* (a zero byte first: text that runs over stops there) */
    static char *few[64];
    char **argv = few, *p = cmdline;
    int argc = 0;
    size_t length = strlen(cmdline), most = 1;
    for (size_t i = 0; i < length; i++) most += p[i] == ' ' || p[i] == ARG_SEPARATOR || p[i] == '"';
    if (most + 2 > 64) argv = malloc((most + 2) * sizeof(char *));
    tail_text = malloc(length + 1);
    if (!argv || !tail_text) exit(1);
    if (strchr(cmdline, ARG_SEPARATOR)) { /* one argument up to each separator, whatever is in it (spawn_args) */
        strcpy(tail_text, cmdline);
        while (*p) {
            argv[argc++] = p;
            while (*p && *p != ARG_SEPARATOR) p++;
            if (*p) *p++ = 0;
        }
        for (size_t i = 0; i < length; i++)
            if (tail_text[i] == ARG_SEPARATOR) tail_text[i] = i + 1 < length ? ' ' : 0;
        tail_text += strlen(argv[0]) + (argc > 1);
        p = cmdline + length;
    }
    /* Keep an untouched copy of what follows the program's name. */
    while (*p == ' ') p++;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    if (!argc) strcpy(tail_text, p), p = cmdline;
    while (*p) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        if (*p == '"' && strchr(p + 1, '"')) { /* "a name with spaces" is one argument */
            argv[argc++] = ++p;
            while (*p != '"') p++;
            *p++ = 0;
            continue;
        }
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
    }
    if (argc) {
        const char *base = strrchr(argv[0], '/');
        base = base ? base + 1 : argv[0];
        size_t n = strlen(base);
        if (n > 4 && !strcmp(base + n - 4, ".exe")) n -= 4;
        if (n > sizeof(own_name) - 1) n = sizeof(own_name) - 1;
        memcpy(own_name, base, n);
    }
    argv[argc] = NULL;
    exit(main(argc, argv));
}
