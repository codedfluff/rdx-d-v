/* hostsys.c - the RDX system calls, on Windows: for running an RDX program
   (the browser) as an ordinary Windows process while developing it. That is
   much faster than a virtual machine, and a debugger can look at it.

   Build and run with tools/host/hostrun.py. Only what the browser uses is
   here; it is not part of RDX. The files it sees are in the folder
   RDX_ROOT; the desktop it connects to is a pretend one that plays back
   the steps in RDX_STEPS and saves pictures of the window.

   Steps (separated by ';'):
     wait MS | shot NAME | click X Y | move X Y | wheel STEPS | key CODE | type TEXT | quit */

typedef long long i64;
typedef unsigned long long u64;
typedef void *HANDLE;
#define API __declspec(dllimport)

API void *VirtualAlloc(void *, u64, unsigned, unsigned);
API int MoveFileExA(const char *, const char *, unsigned);
API HANDLE CreateFileA(const char *, unsigned, unsigned, void *, unsigned, unsigned, HANDLE);
API int ReadFile(HANDLE, void *, unsigned, unsigned *, void *);
API int WriteFile(HANDLE, const void *, unsigned, unsigned *, void *);
API unsigned GetFileSize(HANDLE, unsigned *);
API int CloseHandle(HANDLE);
API int SetFilePointerEx(HANDLE, i64, i64 *, unsigned);
API int DeleteFileA(const char *);
API HANDLE GetStdHandle(unsigned);
API void Sleep(unsigned);
API void ExitProcess(unsigned);
API void ExitThread(unsigned);
API int TerminateProcess(HANDLE, unsigned);
API HANDLE GetCurrentProcess(void);
API HANDLE CreateThread(void *, u64, unsigned (*)(void *), void *, unsigned, unsigned *);
API unsigned WaitForSingleObject(HANDLE, unsigned);
API unsigned GetCurrentThreadId(void);
API int SwitchToThread(void);
API u64 GetTickCount64(void);
API int QueryPerformanceCounter(i64 *);
API int QueryPerformanceFrequency(i64 *);
API void GetSystemTimeAsFileTime(u64 *);
API unsigned GetEnvironmentVariableA(const char *, char *, unsigned);
API int SetEnvironmentVariableA(const char *, const char *);
API char *GetCommandLineA(void);
API void *AddVectoredExceptionHandler(unsigned, int (*)(void **));
API HANDLE OpenProcess(unsigned, int, unsigned);
API int CreateDirectoryA(const char *, void *);
API void AcquireSRWLockExclusive(void **);
API void ReleaseSRWLockExclusive(void **);
API int SleepConditionVariableSRW(void **, void **, unsigned, unsigned);
API void WakeAllConditionVariable(void **);
API unsigned char SystemFunction036(void *, unsigned); /* RtlGenRandom */

API int WSAStartup(unsigned short, void *);
API u64 socket(int, int, int);
API int connect(u64, const void *, int);
API int recv(u64, char *, int, int);
API int send(u64, const char *, int, int);
API int closesocket(u64);
API HANDLE GetModuleHandleA(const char *);
API void *GetProcAddress(HANDLE, const char *);
API int setsockopt(u64, int, int, const void *, int);
API int WSAPoll(void *, unsigned, int);
API void **gethostbyname(const char *);

void *memcpy(void *, const void *, u64);
void *memset(void *, int, u64);
int printf(const char *, ...);
int snprintf(char *, u64, const char *, ...);
u64 strlen(const char *);
int strncmp(const char *, const char *, u64);
int atoi(const char *);
void flush(void);
static void profile_save(void);

#define ERROR_ (-1)
#define HEAP_BASE 0x10040000000ull
#define INVALID ((HANDLE)(i64)-1)

static u64 heap_at = HEAP_BASE, heap_committed = HEAP_BASE, heap_max;
static char root_dir[512];
static i64 started, frequency;

enum { FD_NONE, FD_OUT, FD_IN, FD_SOCKET, FD_GUI, FD_FILE };
static struct {
    int kind;
    u64 sock;
} fds[256];
static HANDLE threads[4096];
static volatile int thread_count;
static volatile int fd_lock;

static u64 now_us(void) {
    i64 t;
    QueryPerformanceCounter(&t);
    return (u64)((t - started) * 1000000 / frequency);
}

static int env(const char *name, char *out, unsigned max) {
    unsigned n = GetEnvironmentVariableA(name, out, max);
    if (!n || n >= max) return -1;
    return (int)n;
}

static void host_path(const char *name, char *out, int max) {
    int n = 0;
    for (const char *p = root_dir; *p && n < max - 2; p++) out[n++] = *p;
    if (*name != '/') out[n++] = '/';
    for (; *name && n < max - 1; name++) out[n++] = *name == ':' ? '_' : *name;
    out[n] = 0;
}

static i64 host_file_read(const char *name, void *buf, u64 max) {
    char path[1024];
    host_path(name, path, sizeof(path));
    HANDLE h = CreateFileA(path, 0x80000000u, 1, 0, 3, 0, 0);
    if (h == INVALID) return -1;
    i64 size = GetFileSize(h, 0);
    unsigned got = 0;
    if (buf && max) ReadFile(h, buf, (unsigned)(max < (u64)size ? max : (u64)size), &got, 0);
    CloseHandle(h);
    return size;
}

static i64 write_host_file(const char *path, const void *buf, u64 len) {
    HANDLE h = CreateFileA(path, 0x40000000u, 1, 0, 2, 0, 0);
    if (h == INVALID) return -1;
    unsigned done;
    WriteFile(h, buf, (unsigned)len, &done, 0);
    CloseHandle(h);
    return done == len ? 0 : -1;
}

/* ---------------------------------------------------------------- the pretend desktop */

typedef struct {
    unsigned type, window;
    int a, b, c, d;
    char text[40];
} gui_message;

static unsigned *win_pixels;
static int win_w = 1008, win_h = 720;
static gui_message inbox[64];
static int inbox_n, inbox_at; /* (inbox_at: bytes of the first one already read) */
static char steps[8192];
static char *step = steps;
static u64 step_due; /* when the running "wait" ends (ms) */
static const char *typing;
static int release_due;
static int click_x, click_y;

static void inbox_put(unsigned type, int a, int b, int c, const char *text) {
    if (inbox_n == 64) return;
    gui_message *m = &inbox[inbox_n++];
    memset(m, 0, sizeof(*m));
    m->type = type;
    m->window = 1;
    m->a = a;
    m->b = b;
    m->c = c;
    for (int i = 0; text && text[i] && i < 39; i++) m->text[i] = text[i];
}

static void save_shot(const char *name) {
    char path[600], prefix[512];
    if (env("RDX_SHOTS", prefix, sizeof(prefix)) < 0) prefix[0] = 0;
    snprintf(path, sizeof(path), "%s%s.bmp", prefix, name);
    static unsigned char head[54] = {'B', 'M'};
    unsigned size = (unsigned)(win_w * win_h * 4);
    unsigned v[13] = {size + 54, 0, 54, 40, (unsigned)win_w, (unsigned)-win_h, 1 | 32 << 16, 0, size, 2835, 2835, 0, 0};
    memcpy(head + 2, v, 52);
    HANDLE h = CreateFileA(path, 0x40000000u, 1, 0, 2, 0, 0);
    unsigned done;
    WriteFile(h, head, 54, &done, 0);
    WriteFile(h, win_pixels, size, &done, 0);
    CloseHandle(h);
    printf("[host] %d ms: saved %s\n", (int)(now_us() / 1000), path);
    flush();
}

static int number(char **p) {
    while (**p == ' ') (*p)++;
    int n = atoi(*p);
    while (**p && **p != ' ' && **p != ';') (*p)++;
    return n;
}

/* Play steps until one has put something in the inbox, or must wait. */
static void play(void) {
    while (!inbox_n) {
        if (step_due) {
            if (now_us() / 1000 < step_due) return;
            step_due = 0;
        }
        if (release_due) {
            release_due = 0;
            inbox_put(18, click_x, click_y, 0, 0);
            return;
        }
        if (typing) {
            if (*typing && *typing != ';') {
                inbox_put(17, *typing++, 0, 0, 0);
                step = (char *)typing;
                step_due = now_us() / 1000 + 30;
                return;
            }
            typing = 0;
        }
        while (*step == ';' || *step == ' ' || *step == '\n') step++;
        if (!*step) {
            static int asked;
            if (asked++) { profile_save(); ExitProcess(0); }
            inbox_put(19, 0, 0, 0, 0); /* close the window */
            return;
        }
        char *p = step;
        char name[16];
        int n = 0;
        while (*p && *p != ' ' && *p != ';') {
            if (n < 15) name[n++] = *p;
            p++;
        }
        name[n] = 0;
        if (!strncmp(name, "wait", 5)) {
            step_due = now_us() / 1000 + (u64)number(&p);
        } else if (!strncmp(name, "shot", 5)) {
            char file[200];
            int k = 0;
            while (*p == ' ') p++;
            while (*p && *p != ';' && k < 199) file[k++] = *p++;
            file[k] = 0;
            save_shot(file);
        } else if (!strncmp(name, "click", 6) || !strncmp(name, "move", 5)) {
            click_x = number(&p);
            click_y = number(&p);
            release_due = name[0] == 'c';
            inbox_put(18, click_x, click_y, release_due, 0);
        } else if (!strncmp(name, "resize", 7)) { /* (the browser asks for the new pixels by name) */
            win_w = number(&p);
            win_h = number(&p);
            win_pixels = VirtualAlloc(0, (u64)win_w * (u64)win_h * 4, 0x3000, 4);
            inbox_put(21, win_w, win_h, 0, "host-window");
        } else if (!strncmp(name, "wheel", 6)) {
            inbox_put(22, win_w / 2, win_h / 2, number(&p), 0);
        } else if (!strncmp(name, "key", 4)) {
            inbox_put(17, number(&p), 0, 0, 0);
        } else if (!strncmp(name, "type", 5)) {
            typing = p + (*p == ' ');
        } else if (!strncmp(name, "quit", 5)) {
            profile_save();
            ExitProcess(0);
        }
        while (*p && *p != ';' && !typing) p++;
        step = p;
    }
}

static int gui_ready(void) {
    play();
    return inbox_n > 0;
}

static i64 gui_read(char *buf, u64 max) {
    while (!gui_ready()) Sleep(1);
    u64 left = sizeof(gui_message) - (u64)inbox_at, n = max < left ? max : left;
    memcpy(buf, (char *)&inbox[0] + inbox_at, n);
    inbox_at += (int)n;
    if (inbox_at == sizeof(gui_message)) {
        inbox_at = 0;
        inbox_n--;
        for (int i = 0; i < inbox_n; i++) inbox[i] = inbox[i + 1];
    }
    return (i64)n;
}

static void gui_write(const gui_message *m) {
    if (m->type == 1) { /* MSG_CREATE: the size the test wants, whatever was asked */
        char v[32];
        if (env("RDX_WIDTH", v, sizeof(v)) > 0) win_w = atoi(v);
        if (env("RDX_HEIGHT", v, sizeof(v)) > 0) win_h = atoi(v);
        win_pixels = VirtualAlloc(0, (u64)win_w * (u64)win_h * 4, 0x3000, 4);
        inbox_put(16, win_w, win_h, 0, "host-window");
    }
    if (m->type == 3) printf("[host] title: %s\n", m->text);
}

/* ---------------------------------------------------------------- descriptors and threads */

static int fd_new(int kind, u64 sock) {
    while (__sync_lock_test_and_set(&fd_lock, 1)) SwitchToThread();
    int r = -1;
    for (int i = 3; i < 256; i++)
        if (!fds[i].kind) {
            fds[i].kind = kind;
            fds[i].sock = sock;
            r = i;
            break;
        }
    __sync_lock_release(&fd_lock);
    return r;
}

typedef struct {
    i64 entry, a, b;
} Start;

static void x87_whole(void);
static unsigned thread_main(void *p) {
    x87_whole();
    Start s = *(Start *)p;
    ((void (*)(i64, i64))s.entry)(s.a, s.b);
    return 0;
}

typedef struct {
    int fd;
    short events, revents;
} pollfd;

typedef struct {
    u64 sock;
    short events, revents;
} wpollfd;

static int host_poll(pollfd *p, int count, i64 timeout) {
    u64 end = now_us() / 1000 + (u64)(timeout < 0 ? 0 : timeout);
    for (;;) {
        int ready = 0;
        for (int i = 0; i < count; i++) {
            p[i].revents = 0;
            if (p[i].fd < 0) continue;
            int kind = p[i].fd < 256 ? fds[p[i].fd].kind : 0;
            if (kind == FD_GUI) {
                if ((p[i].events & 1) && gui_ready()) p[i].revents |= 1;
                p[i].revents |= p[i].events & 4;
            } else if (kind == FD_SOCKET) {
                wpollfd w = {fds[p[i].fd].sock, (short)((p[i].events & 1 ? 0x300 : 0) | (p[i].events & 4 ? 0x10 : 0)), 0};
                WSAPoll(&w, 1, 0);
                if (w.revents & 0x300) p[i].revents |= 1;
                if (w.revents & 0x10) p[i].revents |= 4;
                if (w.revents & 3) p[i].revents |= 16;
            } else {
                p[i].revents = 32;
            }
            if (p[i].revents) ready++;
        }
        if (ready || timeout == 0) return ready;
        if (timeout > 0 && now_us() / 1000 >= end) return 0;
        Sleep(1);
    }
}

/* ---------------------------------------------------------------- a sound card
   that plays nothing, but takes as long as one would. HOST_SOUND=file keeps
   the samples (raw, 16-bit stereo). */

static struct { int used, rate, paused; i64 queued, since; } card[8]; /* queued: at time `since` */
static void *card_file;

static i64 card_queue(int i) {
    i64 now = (i64)now_us();
    if (!card[i].paused) {
        i64 gone = (now - card[i].since) * card[i].rate / 1000000;
        if (gone >= card[i].queued) card[i].queued = 0, card[i].since = now;
        else card[i].queued -= gone, card[i].since += gone * 1000000 / card[i].rate;
    } else {
        card[i].since = now;
    }
    return card[i].queued;
}

static i64 host_sound_locked(i64 op, i64 id, i64 c, i64 d) {
    if (op == 0) {
        char path[300];
        for (int i = 0; i < 8; i++) {
            if (card[i].used) continue;
            card[i].used = 1, card[i].rate = (int)id, card[i].paused = 0, card[i].queued = 0, card[i].since = (i64)now_us();
            if (!card_file && GetEnvironmentVariableA("HOST_SOUND", path, sizeof(path)))
                card_file = CreateFileA(path, 0x40000000, 1, 0, 2, 0x80, 0);
            return i;
        }
        return -1;
    }
    if (id < 0 || id > 7 || !card[id].used) return -1;
    i64 waits = card_queue((int)id), room = card[id].rate / 5 - waits;
    switch (op) {
    case 1:
        if (d > room) d = room < 0 ? 0 : room;
        if (card_file && d) {
            unsigned n;
            WriteFile(card_file, (void *)c, (unsigned)d * 4, &n, 0);
        }
        card[id].queued += d;
        return d;
    case 2: return waits;
    case 3: card[id].paused = (int)c; return 0;
    case 4: card[id].queued = 0; return 0;
    case 5: card[id].used = 0; return 0;
    }
    return -1;
}

static i64 host_sound(i64 op, i64 id, i64 c, i64 d) {
    static volatile int lock;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) SwitchToThread();
    i64 r = host_sound_locked(op, id, c, d);
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
    return r;
}

/* ---------------------------------------------------------------- the calls */

static void *word_lock, *word_changed; /* for word_wait and word_wake */

i64 syscall5(i64 number, i64 a, i64 b, i64 c, i64 d, i64 e);

i64 syscall(i64 number, i64 a, i64 b, i64 c) { return syscall5(number, a, b, c, 0, 0); }

static int offline;

i64 syscall5(i64 number, i64 a, i64 b, i64 c, i64 d, i64 e) {
    (void)e;
    unsigned done;
    if (offline) {
        if (number == 0) __builtin_trap(); /* (it gave up: that is to be seen) */
        if (number == 8 || number == 26 || number == 28 || number == 29 || number == 47 || number == 67) return -1;
        if (number == 3 || (number == 17 && (a == 1 || a == 2))) return c;
    }
    switch (number) {
    case 0: profile_save(); ExitProcess((unsigned)a);
    case 3: Sleep((unsigned)a); return 0;
    case 4: return (i64)(now_us() / 1000) + 100000;
    case 79: return (i64)now_us() + 100000000;
    case 5: return 42;
    case 6: {
        i64 old = (i64)heap_at;
        if (!a) return old;
        u64 want = heap_at + (u64)a;
        if (want > HEAP_BASE + heap_max) return -1;
        if (want > heap_committed) {
            u64 more = (want - heap_committed + 0xFFFFF) & ~0xFFFFFull;
            if (!VirtualAlloc((void *)heap_committed, more, 0x1000, 4)) return -1;
            heap_committed += more;
        }
        heap_at = want;
        return old;
    }
    case 7: return host_file_read((const char *)a, (void *)b, (u64)c);
    case 8: {
        char path[1024];
        host_path((const char *)a, path, sizeof(path));
        return write_host_file(path, (const void *)b, (u64)c);
    }
    case 9: SwitchToThread(); return 0;
    case 12: {
        static Start starts[4096];
        int i = __sync_fetch_and_add(&thread_count, 1);
        if (i >= 4096) return -1;
        starts[i] = (Start){a, b, c};
        threads[i] = CreateThread(0, 4 << 20, thread_main, &starts[i], 0, 0); /* (all committed: the code has no stack probes) */
        return i;
    }
    case 73: { /* another name for a file (c: over one that is there) */
        char from[1024], to[1024];
        host_path((const char *)a, from, sizeof(from)), host_path((const char *)b, to, sizeof(to));
        return MoveFileExA(from, to, c ? 1 : 0) ? 0 : -1;
    }
    case 13: ExitThread(0);
    case 14:
        WaitForSingleObject(threads[a], 0xFFFFFFFF);
        CloseHandle(threads[a]);
        return 0;
    case 15: return GetCurrentThreadId();
    case 16: return 4;
    case 17:
        if (a == 1 || a == 2) {
            WriteFile(GetStdHandle((unsigned)-11), (void *)b, (unsigned)c, &done, 0);
            return c;
        }
        if (a < 0 || a > 255) return -1;
        if (fds[a].kind == FD_GUI) {
            gui_write((const gui_message *)b);
            return c;
        }
        if (fds[a].kind == FD_FILE) return WriteFile((HANDLE)fds[a].sock, (void *)b, (unsigned)c, &done, 0) ? c : -1;
        if (fds[a].kind == FD_SOCKET) return send(fds[a].sock, (const char *)b, (int)c, 0);
        return -1;
    case 18:
        if (a < 0 || a > 255) return -1;
        if (fds[a].kind == FD_GUI) return gui_read((char *)b, (u64)c);
        if (fds[a].kind == FD_FILE) return ReadFile((HANDLE)fds[a].sock, (void *)b, (unsigned)c, &done, 0) ? done : -1;
        if (fds[a].kind == FD_SOCKET) return recv(fds[a].sock, (char *)b, (int)c, 0);
        return -1;
    case 56: { /* open: 0 to read, 1 anew, 2 at the end, 3 to change */
        char path[1024];
        host_path((const char *)a, path, sizeof(path));
        HANDLE h = CreateFileA(path, b ? 0xC0000000u : 0x80000000u, 1, 0, b == 1 ? 2 : b ? 4 : 3, 0, 0);
        if (h == INVALID) return -1;
        if (b == 2) SetFilePointerEx(h, 0, 0, 2);
        return fd_new(FD_FILE, (u64)h);
    }
    case 76: {
        i64 at;
        return a >= 0 && a < 256 && fds[a].kind == FD_FILE && SetFilePointerEx((HANDLE)fds[a].sock, b, &at, (unsigned)c) ? at : -1;
    }
    case 38: {
        if (a < 0 || a > 255 || fds[a].kind != FD_SOCKET) return -1;
        wpollfd w = {fds[a].sock, 0x300, 0};
        if (WSAPoll(&w, 1, 0) <= 0) return -2;
        return recv(fds[a].sock, (char *)b, (int)c, 0);
    }
    case 19: { /* a pipe: two ends of a connection to itself */
        HANDLE ws = GetModuleHandleA("ws2_32.dll");
        int (*bind_)(u64, const void *, int) = GetProcAddress(ws, "bind"), (*listen_)(u64, int) = GetProcAddress(ws, "listen"), (*name_)(u64, void *, int *) = GetProcAddress(ws, "getsockname");
        u64 (*accept_)(u64, void *, int *) = GetProcAddress(ws, "accept");
        unsigned char at[16] = {2, 0, 0, 0, 127, 0, 0, 1};
        int size = 16, on = 1;
        u64 l = socket(2, 1, 6), w = socket(2, 1, 6), r = ~0ull;
        if (l != ~0ull && w != ~0ull && !bind_(l, at, 16) && !listen_(l, 1) && !name_(l, at, &size) && !connect(w, at, 16)) r = accept_(l, 0, 0);
        closesocket(l);
        if (r == ~0ull) return closesocket(w), -1;
        setsockopt(w, 6, 1, &on, 4);
        ((int *)a)[0] = (int)fd_new(FD_SOCKET, r), ((int *)a)[1] = (int)fd_new(FD_SOCKET, w);
        return 0;
    }
    case 20: {
        if (a < 0 || a > 255) return -1;
        if (fds[a].kind == FD_SOCKET) closesocket(fds[a].sock);
        if (fds[a].kind == FD_FILE) CloseHandle((HANDLE)fds[a].sock);
        fds[a].kind = FD_NONE;
        return 0;
    }
    case 23: return win_pixels && !strncmp((const char *)a, "host-window", 11) ? (i64)win_pixels : (i64)VirtualAlloc(0, (u64)b, 0x3000, 4);
    case 26: {
        char path[1024];
        host_path((const char *)a, path, sizeof(path));
        return DeleteFileA(path) ? 0 : -1;
    }
    case 28: { /* net_resolve */
        void **h = gethostbyname((const char *)a); /* hostent: name, aliases, {type, length}, addresses */
        if (!h) return -1;
        memcpy((void *)b, **(void ***)&h[3], 4);
        return 0;
    }
    case 29: { /* tcp_open */
        unsigned char to[16] = {2, 0, (unsigned char)(b >> 8), (unsigned char)b};
        memcpy(to + 4, (void *)a, 4);
        /* (RDX programs written for QEMU reach the PC at 10.0.2.2) */
        if (to[4] == 10 && to[5] == 0 && to[6] == 2 && to[7] == 2) to[4] = 127, to[5] = 0, to[6] = 0, to[7] = 1;
        u64 s = socket(2, 1, 6);
        if (s == ~0ull) return -1;
        int on = 1;
        setsockopt(s, 6, 1, &on, 4);
        if (connect(s, to, 16) != 0) {
            closesocket(s);
            return -1;
        }
        return fd_new(FD_SOCKET, s);
    }
    case 30: return 0;
    case 36: memset((void *)a, 1, 16); return 0;
    case 37: /* (by name: rdx.c has a shutdown() of its own) */
        return ((int (*)(u64, int))GetProcAddress(GetModuleHandleA("ws2_32.dll"), "shutdown"))(fds[a].sock, 1);
    case 39: memcpy((void *)a, "/", 2); return 0;
    case 46: {
        char v[512];
        if (env((const char *)a, v, sizeof(v)) < 0) return -1;
        u64 n = strlen(v);
        if (n >= (u64)c) n = (u64)c - 1;
        memcpy((void *)b, v, n);
        ((char *)b)[n] = 0;
        return (i64)n;
    }
    case 47: SetEnvironmentVariableA((const char *)a, (const char *)b); return 0;
    case 49: {
        u64 t;
        GetSystemTimeAsFileTime(&t);
        return (i64)(t / 10000000 - 11644473600ull);
    }
    case 50: {
        i64 size = host_file_read((const char *)a, 0, 0);
        if (size < 0) return -1;
        if (b) {
            ((i64 *)b)[0] = size;
            ((i64 *)b)[1] = 0;
        }
        return 0;
    }
    case 52: memset((void *)a, 0, 104); *(u64 *)a = 4ull << 30; ((u64 *)a)[1] = 1ull << 30; return 0; /* (4 GiB, 1 used) */
    case 54: return 0;
    case 57: memcpy((void *)a, "host", 5); return 4;
    case 61: return host_poll((pollfd *)a, (int)b, c);
    case 67: return fd_new(FD_GUI, 0);
    case 69: return 0;
    case 72: return host_sound(a, b, c, d);
    case 82: { /* word_wait */
        unsigned ms = c < 0 ? 0xFFFFFFFFu : (unsigned)((c + 999) / 1000);
        int r = 0;
        AcquireSRWLockExclusive(&word_lock);
        if (*(volatile int *)a == (int)b && !SleepConditionVariableSRW(&word_changed, &word_lock, ms, 0)) r = -1;
        ReleaseSRWLockExclusive(&word_lock);
        return r;
    }
    case 83: /* word_wake (all: those not meant look again and sleep on) */
        AcquireSRWLockExclusive(&word_lock);
        ReleaseSRWLockExclusive(&word_lock);
        WakeAllConditionVariable(&word_changed);
        return 1;
    case 84: { /* (only what is known about a file) */
        i64 size = (u64)a > 1 ? -1 : host_file_read((const char *)b, 0, 0);
        if (size < 0) return -1;
        memset((void *)c, 0, 40); /* file_info: size, changed, made, owner, group, mode, kind */
        *(i64 *)c = size;
        ((unsigned *)c)[9] = 1;
        return 0;
    }
    case 71: return SystemFunction036((void *)a, (unsigned)b) ? 0 : -1;
    }
    printf("[host] system call %d is not here\n", (int)number);
    return -1;
}

/* ---------------------------------------------------------------- starting, and crashing */

extern char __ImageBase;
extern const unsigned char __end_marker[];

static int crashed(void **info) {
    unsigned char *record = info[0], *context = info[1];
    u64 *regs = (u64 *)(context + 0x78); /* rax rcx rdx rbx rsp rbp rsi rdi r8.. r15 rip */
    u64 rip = regs[16], rsp = regs[4], base = (u64)&__ImageBase;
    flush();
    printf("\n[host] CRASH code %08x at rip +%llx (address %llx)\n", *(unsigned *)record, rip - base, *(u64 *)(record + 40));
    printf("[host] stack:");
    int shown = 0;
    for (int i = 0; i < 4000 && shown < 60; i++) { /* whatever looks like a return address */
        u64 v = ((u64 *)rsp)[i];
        if (v > base + 0x1000 && v < base + 0x200000) {
            printf(" %llx", v - base);
            shown++;
        }
    }
    printf("\n");
    flush();
    TerminateProcess(GetCurrentProcess(), 139);
    return 1;
}

void _start(char *cmdline);

/* RDX_PROFILE=1: what the program is doing, looked at every millisecond:
   the address running and the return addresses on its stack (as offsets
   in the program), 24 numbers per sample, kept in <root>/profile.bin;
   hostrun.py --profile turns them into names. */
API HANDLE OpenThread(unsigned, int, unsigned);
API unsigned SuspendThread(HANDLE);
API unsigned ResumeThread(HANDLE);
API int GetThreadContext(HANDLE, void *);
#define SAMPLES 60000
static unsigned (*samples)[24];
static int sample_count;
static u64 stack_high;

static unsigned profile_thread(void *arg) {
    HANDLE t = OpenThread(0x1A, 0, (unsigned)(u64)arg); /* suspend, get context, query */
    static unsigned char context[1232 + 16];
    unsigned char *c = (unsigned char *)(((u64)context + 15) & ~15ull);
    while (sample_count < SAMPLES) {
        Sleep(1);
        if (SuspendThread(t) == 0xFFFFFFFFu) break;
        *(unsigned *)(c + 0x30) = 0x100003; /* control and integer registers */
        if (GetThreadContext(t, c)) {
            unsigned *s = samples[sample_count];
            u64 rip = *(u64 *)(c + 0xF8), rsp = *(u64 *)(c + 0x98);
            int n = 0;
            s[n++] = rip - 0x10000400000ull < 0x8000000 ? (unsigned)(rip - 0x10000400000ull) : 1;
            for (u64 *p = (u64 *)(rsp & ~7ull); n < 24 && (u64)p < stack_high && (u64)p < rsp + 16384; p++)
                if (*p - 0x10000401000ull < 0x800000) s[n++] = (unsigned)(*p - 0x10000400000ull);
            sample_count++;
        }
        ResumeThread(t);
    }
    return 0;
}

static void profile_save(void) {
    if (!samples) return;
    char path[1024];
    host_path("profile.bin", path, sizeof(path));
    write_host_file(path, samples, (u64)sample_count * sizeof(samples[0]));
}

/* For tools/fuzz, which has a start and a heap of its own: just the clock
   and reading files. What random input makes a program do goes nowhere:
   nothing is written, no other computer is asked. */
void host_ready(void) {
    offline = 1;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&started);
    if (env("RDX_ROOT", root_dir, sizeof(root_dir)) < 0) root_dir[0] = '.';
    fds[0].kind = FD_IN;
    fds[1].kind = fds[2].kind = FD_OUT;
}

/* x87 with 64 bits, as RDX has it (Windows: 53) */
static void x87_whole(void) {
    unsigned short mode = 0x37F;
    __asm__ volatile("fldcw %0" : : "m"(mode));
}

void host_start(void) {
    x87_whole();
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&started);
    AddVectoredExceptionHandler(1, crashed); /* (also when the stack is one of a coroutine) */
    static char wsa[512];
    WSAStartup(0x202, wsa);
    if (env("RDX_ROOT", root_dir, sizeof(root_dir)) < 0) root_dir[0] = '.';
    char v[32];
    heap_max = (u64)(env("RDX_HEAP_MB", v, sizeof(v)) > 0 ? atoi(v) : 500) << 20;
    if (GetEnvironmentVariableA("RDX_STEPS", steps, sizeof(steps)) >= sizeof(steps)) steps[0] = 0;
    if (VirtualAlloc((void *)HEAP_BASE, heap_max, 0x2000, 4) != (void *)HEAP_BASE) {
        printf("[host] the heap's place is taken\n");
        flush();
        ExitProcess(1);
    }
    char here;
    stack_high = (u64)&here;
    if (env("RDX_PROFILE", v, sizeof(v)) > 0) {
        samples = VirtualAlloc(0, SAMPLES * sizeof(samples[0]), 0x3000, 4);
        CreateThread(0, 1 << 20, profile_thread, (void *)(u64)GetCurrentThreadId(), 0, 0);
    }
    fds[0].kind = FD_IN;
    fds[1].kind = fds[2].kind = FD_OUT;
    /* the command line, without the program's path */
    static char line[2048];
    char *p = GetCommandLineA();
    if (*p == '"') {
        p++;
        while (*p && *p != '"') p++;
        if (*p) p++;
    } else {
        while (*p && *p != ' ') p++;
    }
    snprintf(line, sizeof(line), "browser %s", p);
    _start(line);
}
