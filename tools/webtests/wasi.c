/* What the test of the "wasm" command runs, made with
     clang --target=wasm32 -O2 -fno-builtin -nostdlib -Wl,--allow-undefined -o wasi.wasm wasi.c
   It writes and reads a file, and tells its arguments. */
#define WASI(name) __attribute__((import_module("wasi_snapshot_preview1"), import_name(#name))) int name
typedef unsigned u32;
typedef unsigned long long u64;
typedef struct { const void *p; u32 n; } Piece;
WASI(fd_write)(int fd, const Piece *v, int n, u32 *done);
WASI(fd_read)(int fd, const Piece *v, int n, u32 *done);
WASI(fd_close)(int fd);
WASI(fd_seek)(int fd, u64 to, int from, u64 *now);
WASI(path_open)(int dir, int look, const char *path, u32 len, int how, u64 rights, u64 more, int flags, int *fd);
WASI(path_unlink_file)(int dir, const char *path, u32 len);
WASI(args_sizes_get)(u32 *n, u32 *bytes);
WASI(args_get)(char **list, char *bytes);
WASI(clock_time_get)(int clock, u64 exact, u64 *t);
WASI(random_get)(void *p, u32 n);
WASI(fd_prestat_get)(int fd, u32 *out);
__attribute__((import_module("wasi_snapshot_preview1"), import_name("proc_exit"), noreturn)) void proc_exit(int code);

static u32 len(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void say(const char *s) { Piece v = {s, len(s)}; u32 n; fd_write(1, &v, 1, &n); }
static void need(int ok, const char *what) { if (!ok) say("wrong: "), say(what), say("\n"), proc_exit(1); }

void _start(void) {
    static char text[1000], *list[20], back[40];
    u32 n, bytes, pre[2];
    u64 t = 0, at;
    int fd;
    args_sizes_get(&n, &bytes);
    need(n <= 20 && bytes <= sizeof(text), "arguments");
    args_get(list, text);
    say("arguments:");
    for (u32 i = 1; i < n; i++) say(" ["), say(list[i]), say("]");
    say("\n");
    need(!clock_time_get(0, 1, &t) && t > 1700000000000000000ull, "clock");
    need(!random_get(back, 32) && !random_get(back + 32, 0), "random");
    need(!fd_prestat_get(3, pre) && pre[1] == 1 && fd_prestat_get(4, pre), "folder");
    need(path_open(3, 0, "../x", 4, 9, 0x40, 0, 0, &fd) && path_open(3, 0, "/x", 2, 9, 0x40, 0, 0, &fd) && path_open(3, 0, "a/../../x", 9, 9, 0x40, 0, 0, &fd), "way out");
    need(!path_open(3, 0, "wasi.tmp", 8, 9, 0x42, 0, 0, &fd), "make a file");
    Piece two[2] = {{"written by ", 11}, {"WebAssembly\n", 12}};
    need(!fd_write(fd, two, 2, &n) && n == 23 && !fd_close(fd) && fd_close(fd), "write");
    need(!path_open(3, 0, "wasi.tmp", 8, 0, 2, 0, 0, &fd) && !fd_seek(fd, 8, 0, &at) && at == 8, "open");
    Piece in = {back, 39};
    need(!fd_read(fd, &in, 1, &n) && n == 15, "read");
    back[n] = 0;
    fd_close(fd);
    need(!path_unlink_file(3, "wasi.tmp", 8) && path_open(3, 0, "wasi.tmp", 8, 0, 2, 0, 0, &fd), "delete");
    say("the file said: "), say(back);
    proc_exit(7);
}
