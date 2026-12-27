/* rdx.h - the RDX C runtime. Include this, write main(), run build.cmd. */
#pragma once

typedef __SIZE_TYPE__ size_t;
typedef long long i64;
typedef unsigned long long u64;
typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type) __builtin_va_arg(ap, type)
#define va_end(ap) __builtin_va_end(ap)
#define va_copy(to, from) __builtin_va_copy(to, from)
#define NULL ((void *)0)

/* ---- system calls (see src/syscall.rs) ---- */
i64 syscall(i64 number, i64 a, i64 b, i64 c);
i64 syscall5(i64 number, i64 a, i64 b, i64 c, i64 d, i64 e);
__attribute__((noreturn)) void exit(int code);
extern void (*exit_first)(void);                /* if set: called when the program ends by itself (libc.c) */
i64 write(const char *buf, size_t len);         /* print bytes to the console */
int getchar(void);                              /* wait for one key (or byte of piped input; -1 at its end) */
int isatty(int fd);                             /* is this descriptor the console, not a pipe or file? */
int pollchar(void);                             /* a key if one is waiting, else -1 */
void sleep_ms(u64 ms);
size_t heap_free_bytes(void);                   /* bytes in the allocator's free blocks */
u64 uptime_ms(void);                            /* milliseconds since boot */
u64 time_us(void);                              /* microseconds since boot */
void sleep_until_us(u64 time);                  /* until time_us() is this: for doing something at a steady pace */
int getpid(void);
void *sbrk(i64 increment);                      /* grow the heap; NULL on failure */
i64 file_read(const char *name, void *buf, size_t max);  /* returns file size, -1 if missing */
i64 file_write(const char *name, const void *buf, size_t len);
void yield(void);

/* ---- standard input/output, pipes and other programs ----
   Every program has numbered "file descriptors": 0 is standard input, 1
   standard output. Normally both are the console, but the shell can connect
   them to files (prog > out.txt) or to other programs (a | b). */
i64 read(int fd, void *buf, size_t max);        /* bytes read; 0 = end of input */
i64 recv_nb(int fd, void *buf, size_t max);     /* like read, but -2 = nothing ready yet */
i64 fd_write(int fd, const void *buf, size_t len);    /* writes it all; -1 on error */
i64 fd_write_part(int fd, const void *buf, size_t len); /* as much as fits now (waits for room for 1 byte); how much */
int pipe(int fds[2]);                           /* fds[0] = read end, fds[1] = write end */
int close(int fd);
/* Start another program. Its stdin/stdout are copies of the given
   descriptors of yours (-1 = same as your own). Returns its process ID. */
int spawn(const char *cmdline, int stdin_fd, int stdout_fd);
int wait(int pid);                              /* its exit code, or -1 if it was killed */
#define WAIT_STOPPED (-5)
int wait_or_stop(int pid);                      /* the same, but WAIT_STOPPED once it has been stopped (see job_lead) */
#define CRASHED 139                             /* the exit code of a program that crashed (its report is in /crashes) */
int console_key(void);                          /* a key from the keyboard even if stdin is a pipe */
/* spawn returns SPAWN_NO_PROGRAM if nothing of that name was found, or
   SPAWN_FAILED if it could not be started (last_error() says why). */
#define SPAWN_NO_PROGRAM (-1)
#define SPAWN_FAILED (-2)
/* Open a file as a descriptor, to read and write it in pieces or to hand it
   to spawn. What is written with OPEN_WRITE becomes the file when it is
   closed (by everyone holding a copy); until then the old one stays.
   OPEN_APPEND adds to the end, OPEN_CHANGE reads and writes anywhere. */
#define OPEN_READ 0
#define OPEN_WRITE 1
#define OPEN_APPEND 2
#define OPEN_CHANGE 3
#define SEEK_SET 0 /* from the start */
#define SEEK_CUR 1 /* from here */
#define SEEK_END 2 /* from the end */
i64 file_seek(int fd, i64 offset, int from);    /* go to a place in it; returns the new place, -1 on error */
int file_truncate(int fd, i64 size);            /* make it shorter, or longer (with zeros) */
int file_abandon(int fd);                       /* OPEN_WRITE: keep the old file after all (then close it) */
int file_copy(const char *from, const char *to, void (*progress)(i64 bytes)); /* 0, or -1 (see last_error) */
int sync(void);                                 /* wait until all changes to files are on the disk */
int open(const char *path, int mode);           /* descriptor, or -1 */
/* Say which processes Ctrl+C should go to (count 0: none). A shell names
   the programs it has just started and is waiting for. */
int set_foreground(const int *pids, int count);
int get_foreground(int *pids, int max);         /* which those are now; how many */
/* Jobs, for shells: with job_lead(1) every program this one starts is a job
   of its own, together with all that it starts in turn. Ctrl+Z stops the
   jobs that set_foreground named; a job that is not among them is stopped
   when it wants to read from the terminal. kill(-pid, ...) is for the whole
   job that began with pid. */
void job_lead(int on);
int job_stop(void);                             /* what Ctrl+Z does: returns 0 when it goes on; -1: there is no shell that could see to that */
void job_leave(void);                           /* this program is not part of the job it was started in */
/* Why the last system call that failed, failed - in plain words. */
const char *last_error(void);
/* Everything on the command line after the program's name, exactly as it
   was typed (argv splits it at spaces; this keeps the spacing). */
const char *command_tail(void);
/* This program's name: "browser" for /browser.exe. */
const char *program_name(void);

/* ---- files and directories ---- */
i64 file_list(int index, char *name, size_t max);     /* size; -2 if a directory; -1 past the end */
int file_delete(const char *name);
int file_rename(const char *from, const char *to);    /* files and directories; nothing may be at `to` yet */
int file_replace(const char *from, const char *to);   /* the same, but a file at `to` goes, in one step */
int file_set_time(const char *path, u64 when);        /* when it was changed (seconds since 1970) */
int getcwd(char *buf, size_t max);              /* the working directory, e.g. "/docs" */
int chdir(const char *path);                    /* change the working directory */
int mkdir(const char *path);
int rmdir(const char *path);                    /* remove an empty directory */
/* 0 for a file, 1 for a directory, -1 if there is nothing there. size and
   modified (seconds since 1970; 0 = unknown) may be NULL. */
int file_stat(const char *path, i64 *size, u64 *modified);
/* All that is known about a file. Links are files that stand for another
   path; everything follows them except deleting, renaming and listing (where
   a link is a file). With `follow` 0, file_look tells about the link itself.
   0, or -1 (see last_error). */
#define KIND_FILE 1
#define KIND_FOLDER 2
#define KIND_LINK 3
typedef struct {
    i64 size;
    u64 changed, made;                          /* seconds since 1970 */
    unsigned owner, group;                      /* account numbers: 0 is the system */
    unsigned mode;                              /* 0644: rw-r--r-- (owner, group, others) */
    unsigned kind;
} file_info;
int file_look(const char *path, file_info *out, int follow);
int file_set_mode(const char *path, int mode);
int file_set_owner(const char *path, int owner, int group); /* -1: as it is */
#define LINK_ROOM 404
int file_link(const char *target, const char *path);        /* make a link at `path` */
int file_link_target(const char *path, char *buf, size_t max); /* where it leads; its length, or -1 */
/* Be told what changes in a folder (deep: and in the folders in it). Gives a
   descriptor to read and poll; each line of it is a sign and a path from that
   folder on: "+name" is there now, "*name" is different, "-name" is gone; a
   line with only "!" means: look at everything again. -1 if it cannot be. */
int file_watch(const char *path, int deep);
/* Whom this program works for (0: the system), and whom the one does that
   started it: sudo, login and passwd always run as the system. */
int user_id(void);
int user_group(void);
int user_origin(void);
int user_of(int pid);
int user_become(int user, int group);           /* for good; only the system can */
int user_end_programs(int user);                /* all but this one */
/* A path in the home folder: home_path("Pictures"). (It stays; nothing is to be freed.) */
const char *home_path(const char *name);
const char *home_at(const char *path);          /* the same for "~/Pictures"; anything else stays as it is */
/* The whole of a file - or of standard input when name is NULL - in a
   malloc'd, NUL-terminated buffer. NULL if the file does not exist. */
char *read_all(const char *name, size_t *len);
/* Copy a file to standard output. Returns 0, or 1 if there is no such file. */
int print_file(const char *path);
/* Cut text into lines in place (newlines become NULs). Returns a malloc'd
   array of pointers to the lines and stores how many there are. */
char **split_lines(char *text, int *count);

/* ---- networking ----
   Addresses are 4 bytes (IPv4). Sockets are file descriptors: read(),
   fd_write() and close() work on them like on anything else. */
int net_resolve(const char *name, unsigned char ip[4]);  /* name or "1.2.3.4" -> address; 0 if found */
int net_info(unsigned char out[16]);            /* our address, mask, gateway, DNS; 0 once configured */

/* TCP: a reliable two-way stream of bytes. */
int tcp_connect(const unsigned char ip[4], int port);    /* descriptor, or -1 */
int tcp_connect_name(const char *host, int port);        /* looks the name up first */
int tcp_listen(int port);                       /* descriptor to accept connections on */
int tcp_accept(int listen_fd);                  /* waits for a connection; returns its descriptor */
int tcp_shutdown(int fd);                       /* finished sending (peer sees end of input); can still read */

/* UDP: individual packets, with no guarantee of delivery. */
int udp_open(int port);                         /* 0 = any free port */
i64 udp_sendto(int fd, const unsigned char ip[4], int port, const void *buf, size_t len);
/* Waits for a packet. ip and port (either may be NULL) get the sender's. */
i64 udp_recvfrom(int fd, void *buf, size_t max, unsigned char ip[4], int *port);

/* ---- waiting for several things at once ----
   poll() waits until at least one of the descriptors is ready: has input
   (POLLIN), can take output (POLLOUT), or has been closed at the other end
   (POLLHUP, always reported). A negative fd is skipped. timeout_ms -1
   waits as long as it takes. Returns how many entries have revents set, 0
   if the time ran out, or EINTR if a signal handler ran. */
typedef struct {
    int fd;
    short events;
    short revents;
} pollfd;
#define POLLIN 1
#define POLLOUT 4
#define POLLHUP 16
#define POLLNVAL 32
#define POLLPROC 64 /* asked for: fd is not a descriptor but a process, and it has ended */
int poll(pollfd *fds, int count, int timeout_ms);

/* ---- pseudo-terminals: being the terminal for another program ----
   pty_open gives two descriptors: fds[0] is the terminal's end, fds[1] the
   program's. Hand fds[1] to a program (spawn_fds) as its input and output,
   and it behaves exactly as on the console: isatty() is true, Ctrl+C works,
   and its screen control arrives at fds[0] as ANSI escape sequences. Write
   keystrokes to fds[0]; read what it prints from fds[0]. */
int pty_open(int fds[2]);
int pty_resize(int fd, int cols, int rows);     /* the screen size it is told */
/* Which processes Ctrl+C typed at the pty, and closing its terminal end,
   are sent to. (A shell running in it does this itself.) */
int pty_foreground(int fd, const int *pids, int count);
int spawn_fds(const char *cmdline, int stdin_fd, int stdout_fd, int stderr_fd);
/* The same with the arguments one by one (the last pointer NULL): there may
   be anything in them, spaces and quotes too. */
int spawn_args(char *const argv[], int stdin_fd, int stdout_fd, int stderr_fd);
char *join_args(char *const argv[]);            /* the command line for that (malloc'd) */
#define ARG_SEPARATOR '\x1f' /* (between them in the command line the kernel hands over) */

/* ---- graphics: the whole screen, for one program at a time ----
   display_open takes over the screen, keyboard and mouse (the text console
   steps aside until this program closes the descriptor or exits). It
   fills in `info` and returns a descriptor that delivers input events. */
typedef struct {
    unsigned *pixels;                           /* the screen itself */
    int width, height;
    int stride;                                 /* pixels from one row to the next */
    int format;                                 /* 0: 0xRRGGBB as is; 1: red and blue swapped */
    int mouse_x, mouse_y;                       /* where the pointer is now */
} display_info;
int display_open_above(display_info *info);     /* for the system: even while another program has it, which waits */
int display_open(display_info *info);           /* -1 if it cannot (see last_error) */

typedef struct {
    unsigned kind;                              /* EVENT_KEY, EVENT_MOUSE... */
    unsigned code;                              /* the key (as getkey gives it), or MOUSE_ buttons held (and 0x100: from a tablet) */
    short dx, dy;                               /* how far the mouse moved (a wheel: dy = steps, > 0 down) */
    short x, y;                                 /* where the pointer is now */
} input_event;
#define EVENT_KEY 1
#define EVENT_MOUSE 2
#define EVENT_WHEEL 3
#define EVENT_MODIFIERS 4                       /* Shift, Ctrl... went down or up: code = the MOD_ bits held now */
/* A key by itself went down (code: the key and 0x100) or up (the key). Keys
   are named by what they type on a US keyboard ('w', '1', '\\n', KEY_UP...)
   or by a name below; dx is the character it types here, 0 if none. */
#define EVENT_RAW 5
#define EVENT_SHOWN 6                           /* another program was above this one: draw everything anew */
#define RAW_ISO 1    /* the key between left Shift and Z on European keyboards */
#define RAW_SHIFT 0xB0 /* + 1: the right one; so for these four */
#define RAW_CTRL 0xB2
#define RAW_ALT 0xB4
#define RAW_SUPER 0xB6
#define RAW_CAPS 0xB8
#define RAW_PAD 0xC0 /* the keypad's 0 to 9, then Enter + - * / . */
#define MOUSE_LEFT 1
#define MOUSE_RIGHT 2
#define MOUSE_MIDDLE 4
/* Waits for at least one event, then returns how many it stored (or
   EINTR). Use poll() first to wait on other descriptors at the same time. */
int read_events(int fd, input_event *events, int max);

/* Drawing, into any block of pixels: the screen, or one of your own (draw
   off-screen, then copy the changed part to the screen with present).
   Colours are 0xRRGGBB. Everything is clipped to the canvas. */
typedef struct {
    unsigned *pixels;
    int width, height, stride;
} canvas;
canvas canvas_new(int width, int height);       /* pixels from malloc; NULL if out of memory */
void fill_rect(canvas *c, int x, int y, int w, int h, unsigned color);
void draw_rect(canvas *c, int x, int y, int w, int h, unsigned color);   /* outline */
void draw_line(canvas *c, int x0, int y0, int x1, int y1, int thickness, unsigned color);
void draw_char(canvas *c, int x, int y, char ch, unsigned color);       /* 8 x 16 font, no background */
void draw_text(canvas *c, int x, int y, const char *text, unsigned color);
/* Text drawn bigger: each pixel of the font becomes a scale x scale block. */
void draw_text_scaled(canvas *c, int x, int y, const char *text, int scale, unsigned color);
/* `len` characters in cells `cell` pixels wide and twice as high (8 is the
   font's own size; 12 and 16 enlarge it), optionally bold and/or slanted. */
#define GLYPH_BOLD 1
#define GLYPH_ITALIC 2
void draw_glyphs(canvas *c, int x, int y, const char *text, int len, int cell, unsigned color, int flags);
#define CHAR_WIDTH 8
#define CHAR_HEIGHT 16
/* Have so many threads help with what is large (a program says so once, at
   its start; the usual is none). gfx_rows does work(what, from, to) for all
   rows, shared out if there are helpers and it is worth it; width: how many
   pixels a row has. The parts must not depend on each other. */
void gfx_helpers(int count);
void gfx_alone(int on);                         /* do without them for now, to compare */
void gfx_rows(void (*work)(void *what, int from, int to), void *what, int from, int to, int width);
/* Copy part of one canvas onto another. */
void blit(canvas *dst, int dx, int dy, const canvas *src, int sx, int sy, int w, int h);
/* Copy part of a canvas (which covers the whole screen) to the same place
   on the screen, converting colours to the screen's format. */
void present(const display_info *screen, const canvas *c, int x, int y, int w, int h);
/* The screen itself as a canvas (only right for format 0 screens). */
canvas screen_canvas(const display_info *screen);

/* ---- signals: a way to be told "please stop" instead of just being ended.
   Ctrl+C sends SIGINT to the program in the foreground; kill sends SIGTERM
   (or whatever it is asked to). A program with no handler for a signal is
   ended by it. With one, the handler runs - on the program's first thread,
   interrupting whatever that was doing, even a read() that was waiting -
   and the program then carries on where it was. SIGKILL cannot be handled.
   Ctrl+Z stops the program (SIGSTOP): it does not run until SIGCONT. One
   with a handler for SIGTSTP (or SIG_IGN) gets Ctrl+Z as a key instead.

   A call that was waiting when the handler ran (read, getchar, wait,
   tcp_accept, ...) does not go back to waiting: it returns EINTR, so a
   loop like `while (!stop) { n = read(...); ... }` notices the flag.

   Keep handlers small: set a flag, print a line, or clean up and exit(). */
#define EINTR (-4)
#define SIGHUP 1                                /* the terminal went away */
#define SIGINT 2
#define SIGKILL 9
#define SIGTERM 15
#define SIGCONT 18                              /* go on after having been stopped */
#define SIGSTOP 19
#define SIGTSTP 20                              /* Ctrl+Z */
typedef void (*sighandler_t)(int signal_number);
#define SIG_DFL ((sighandler_t)0)               /* the default: end the program */
#define SIG_IGN ((sighandler_t)1)               /* ignore the signal */
sighandler_t signal(int signal_number, sighandler_t handler);  /* returns the old handler */
int kill(int pid, int signal_number);           /* 0 if the process existed */

/* ---- environment variables: named strings every program inherits from
        the one that started it (the shell's `set NAME=value`) ---- */
char *getenv(const char *name);                 /* NULL if unset; valid until the next getenv */
int setenv(const char *name, const char *value);
int unsetenv(const char *name);
i64 env_entry(int index, char *buf, size_t max);      /* "NAME=value"; -1 past the end */

/* ---- time ---- */
u64 time_now(void);                             /* seconds since 1970-01-01 (hardware clock) */
/* Fill buf with unpredictable bytes, good enough for encryption keys. */
void getrandom(void *buf, size_t len);
void format_time(u64 seconds, char buf[20]);    /* "2026-11-13 14:02:11" */
/* The time where the person is: time_now() moved by the time zone set in
   the Control panel (clock.zone in /proc/settings). For showing, not for
   storing: files and the network use time_now(). */
u64 local_time(void);
int time_zone_minutes(void);                    /* minutes east of UTC */

/* ---- the system: tasks, memory, disk, power ---- */
typedef struct {
    unsigned pid, tid;
    unsigned state;                             /* index into TASK_STATES */
    int cpu;                                    /* core it is running on, or -1 */
    u64 cpu_ms;                                 /* processor time used */
    u64 started_ms;                             /* uptime when it started */
    unsigned short user;                        /* 1 = a program, 0 = part of the kernel */
    unsigned short waits;                       /* what it waits for: index into WAIT_NAMES */
    char name[28];
} proc_info;
#define WAIT_NAMES {"", "a key", "a pipe", "a program", "the network", "work", "the disk", "several things", "a lock"}
#define TASK_STATES {"ready", "running", "sleeping", "waiting", "dead", "stopped"}
#define TASK_DEAD 4
#define TASK_STOPPED 5
int proc_list(int index, proc_info *out);       /* 0, or -1 past the end */
int proc_nice(int pid);                         /* how much it matters: -20 (most) to 19, usually 0; 100: no such program */
int proc_nice_set(int pid, int nice);           /* 0, or -1 (pid 0: this program, in all of these) */
void proc_front(int pid);                       /* (for the desktop) the user looks at this program now: it gets more */
i64 proc_memory(int pid);                       /* bytes it has to itself, or -1 */

typedef struct {
    u64 mem_total, mem_used;                    /* physical memory, bytes */
    u64 heap_size, heap_used;                   /* the kernel's own heap */
    u64 disk_capacity, disk_used;               /* the RDX disk (0 if none) */
    u64 cpus, uptime_ms;
    u64 file_bytes, file_count;                 /* everything in the filesystem */
    char version[16];
    i64 zone_minutes;                           /* the time zone: minutes east of UTC */
} sys_info;
int sysinfo(sys_info *out);
void shutdown(void);
void reboot(void);
/* Send one ICMP echo request ("ping"). 0 sent, -1 no network adapter, -2 no
   address yet, -3 still finding the way there (try again in a moment). */
int ping_send(const unsigned char ip[4], int sequence);
i64 ping_reply(int sequence);                   /* uptime_ms() when the answer came, or -1 */
/* The same over at most `hops` routers; the one where it ends says so. who:
   the address of the one that answered, then 1 if that is where the request
   was going (0: it is a router on the way). */
int ping_send_far(const unsigned char ip[4], int sequence, int hops);
i64 ping_reply_from(int sequence, unsigned char who[5]);
/* Kernel self-tests: 0 starts a kernel worker thread, 1 a kernel thread
   that crashes, 2 panics the kernel. Returns the new thread's ID. */
int kernel_debug(int what);

/* ---- shared memory: a named block several programs can all map and then
        read and write directly ---- */
void *shm_open(const char *name, size_t size);  /* creates it if new; NULL on failure */
void *shm_find(const char *name, size_t size);  /* only one that is there and at least so large; NULL if not */
int shm_unlink(const char *name);               /* its name goes; it itself when nobody has it any more */
int shm_close(void *address);                   /* unmap it from this program */

/* ---- local connections: talking to a server on the same machine ----
   A server listens on a name; clients connect to it by that name. Each
   connection is one descriptor at each end, readable and writable both
   ways (and pollable) like a pipe. */
int local_listen(const char *name);             /* descriptor to accept on, or -1 */
int local_accept(int listen_fd);                /* waits for a client; its descriptor */
int local_connect(const char *name);            /* -1 if nothing is listening */
int local_peer(int fd);                         /* whom the program at the other end works for (see user_id), or -1 */

/* ---- threads: several flows of control in one program, sharing its memory.
        On a multi-core machine they really do run at the same time. ---- */
int thread_create(void (*entry)(void *), void *arg);  /* returns a thread ID, or -1 */
void thread_join(int tid);                      /* wait for that thread to finish */
__attribute__((noreturn)) void thread_exit(void);     /* end the calling thread only */
int gettid(void);

/* Other programs' memory. RDX lets every program at it: a debugger, a
   trainer for a game, a tool that repairs something while it runs. If what
   you do breaks the other program, it crashes - it alone - and its report
   in /crashes says who had changed it. pid 0 is this program itself.
   Addresses are the other program's. They return -1 if that memory is not in
   use there (see last_error). Memory can always be read; rights are: */
#define MEM_WRITE 1 /* it can be changed */
#define MEM_RUN 2   /* it can be run as code (off for all but a program's own code) */
i64 proc_read(int pid, u64 address, void *buf, size_t len);         /* how many bytes */
i64 proc_write(int pid, u64 address, const void *buf, size_t len);  /* also over read-only memory and code */
u64 proc_alloc(int pid, size_t len, int rights);                    /* new memory in that program: its address there, 0 if none */
int proc_protect(int pid, u64 address, size_t len, int rights);     /* for the whole pages it is in */
/* The other program's memory itself in this one: a pointer to it, to use
   like any other. What either side writes, the other sees at once. NULL if
   that cannot be. proc_unmap puts it away. */
void *proc_map(int pid, u64 address, size_t len);
int proc_unmap(void *pointer);
/* Start a thread in the program: function(arg), an address there. Its
   thread ID, or -1. */
int proc_thread(int pid, u64 function, u64 arg);
/* The first piece of memory in use at or after `from`: 0, or -1 past the last. */
typedef struct {
    u64 start, len, rights;
} mem_region;
int proc_region(int pid, u64 from, mem_region *out);
/* Where a program was put, 0 if there is none: a program goes to another
   address every time it is started (its stack and heap too). What was at an
   address the last time is as far from proc_base as it was then. */
u64 proc_base(int pid);
int cpu_count(void);                            /* CPU cores the kernel is using */

/* A lock for data that several threads touch. Start it as {0}. */
typedef struct {
    volatile int locked;
} mutex_t;
void mutex_lock(mutex_t *m);
void mutex_unlock(mutex_t *m);

/* For threads that wait for each other: with the lock held, cond_wait lets
   go of it, sleeps until another thread calls cond_wake, and takes it
   again. It may also return for no reason: look whether what you wait for
   is there, in a loop. cond_wait_for gives up after a while (-1). Start it
   as {0}. */
typedef struct {
    volatile int count;
} cond_t;
void cond_wait(cond_t *c, mutex_t *m);
int cond_wait_for(cond_t *c, mutex_t *m, u64 ms);
void cond_wake(cond_t *c); /* all that wait */

/* What both are made of. word_wait sleeps while *word is `value`, until
   word_wake (it may return early: look again); -1 if timeout_us passed
   (-1: no limit). It works between programs too, in memory they share. */
int word_wait(volatile int *word, int value, i64 timeout_us);
int word_wake(volatile int *word, int count); /* how many were woken */

/* ---- sound: streams of 16-bit stereo samples, which the system mixes ---- */
int sound_open(int rate);                       /* a new stream's number, or -1 (no sound card) */
int sound_write(int id, const short *stereo, int frames); /* how many it took (it does not wait), or -1 */
int sound_waiting(int id);                      /* samples written but not heard yet */
int sound_queued(int id);                       /* the part of those that is not on its way yet: at 0 there is a gap */
int sound_pause(int id, int on);
int sound_clear(int id);                        /* forget what is waiting */
int sound_close(int id);
/* Recording, always 48,000 stereo samples a second: from the microphone (1),
   or what all programs together play (0). A number for sound_take and
   sound_close, or -1 (no sound card; no microphone). The desktop shows that
   somebody listens. */
int sound_record(int microphone);
int sound_take(int id, short *stereo, int frames); /* up to that many samples; how many there were (it does not wait), or -1 */

/* ---- keys ----

   A key is a number: a character's (Unicode), or KEY_SPECIAL and a byte for
   the arrows and the like. That is what getkey, MSG_KEY and EVENT_KEY give.
   In a stream of bytes (getchar, read, a terminal) characters are UTF-8,
   and such a key is its byte alone: in UTF-8 no character begins with it. */
#define KEY_SPECIAL 0x110000
int getkey(void);                               /* wait for one key: getchar() for whole characters */
int key_from(int byte, int (*next)(void));      /* the key that begins with this byte; next() gives the others */
/* The UTF-8 text a key types: how many bytes (0: it types nothing). */
int key_text(int key, char out[5]);
int key_types(int key);                         /* does it type a character? */
#define KEY_UP 0x110080
#define KEY_DOWN 0x110081
#define KEY_LEFT 0x110082
#define KEY_RIGHT 0x110083
#define KEY_HOME 0x110084
#define KEY_END 0x110085
#define KEY_PAGE_UP 0x110086
#define KEY_PAGE_DOWN 0x110087
#define KEY_DELETE 0x110088
#define KEY_SWITCH 0x110089      /* Alt+Tab (Tab again while Alt is held) */
#define KEY_SWITCH_DONE 0x11008A /* Alt let go after Alt+Tab */
#define KEY_SWITCH_BACK 0x11008B /* Shift+Alt+Tab: the same, going backwards */
/* These come only to a program that has the display (see display_open). */
#define KEY_SUPER 0x11008C       /* the Super (Windows) key, pressed by itself */
#define KEY_PRINT 0x11008D       /* Print Screen */
#define KEY_INSERT 0x11008E
#define KEY_VOLUME_UP 0x110090
#define KEY_VOLUME_DOWN 0x110091
#define KEY_VOLUME_MUTE 0x110092
#define KEY_LAYOUT 0x110093      /* another keyboard layout is in use (Super+Space) */
#define KEY_F1 0x1100A0          /* F2 is KEY_F1 + 1, and so on to F12 */
#define MOD_SHIFT 1
#define MOD_CTRL 2
#define MOD_ALT 4
#define MOD_SUPER 8
#define KEY_ESCAPE 0x1B
#define CTRL(letter) ((letter) & 0x1F)          /* e.g. CTRL('S') */

/* ---- full-screen console control ---- */
void screen_clear(void);
void screen_goto(int col, int row);
void screen_size(int *cols, int *rows);
void screen_color(unsigned rgb);                /* 0xRRGGBB text colour */
void screen_clear_eol(void);                    /* blank from cursor to end of line */
void screen_mirror(int on);                     /* copy output to the serial log? */
void screen_left(int cells);                    /* step the cursor back without erasing */
#define COLOR_DEFAULT 0xD0D4DC

/* ---- text beyond ASCII (UTF-8; utf8.c) ----

   Lengths are bytes, or -1 for all up to the 0. */
int utf8_get(const char *s, i64 len, unsigned *code); /* the character at s; returns its bytes (a wrong byte: 1, and 0xFFFD) */
int utf8_put(char *out, unsigned code);         /* writes 1 to 4 bytes, no 0; returns how many */
/* Where the next character begins, and the one before: with its accents,
   as a whole where several make one picture. For carets and Backspace. */
i64 utf8_next(const char *s, i64 len, i64 at);
i64 utf8_prev(const char *s, i64 at);
int utf8_cells(unsigned code);                  /* how many cells of a terminal it takes: 0, 1 or 2 */
int text_cells(const char *s, i64 len);         /* ... and a text */
i64 text_fit(const char *s, i64 len, int cells); /* how many bytes fit into so many cells */
i64 text_length(const char *s, i64 len);        /* characters */
void utf8_trim(char *s);                        /* take off a character that is cut at the end */
unsigned utf8_upper(unsigned code);
unsigned utf8_lower(unsigned code);
int text_casecmp(const char *a, const char *b, i64 n); /* like strncasecmp, for all letters */
int utf8_letter(unsigned code);                 /* a letter or a digit of any script? */
unsigned utf8_base(unsigned code);              /* the letter without its accent */
char *text_to_case(const char *s, i64 len, int upper, i64 *out_len); /* to free(); out_len may be NULL */
int text_order(const char *a, const char *b);   /* how names are sorted */
/* What is being looked for: capitals and small letters are alike, and an
   accent counts only if it was typed. */
int text_begins(const char *text, const char *what);
char *text_find(const char *text, const char *what);
/* A line being typed: put text in at the caret (returns how many bytes went
   in); do what a key does to it (letters, Backspace, Delete, left, right,
   Home, End; 0 if it is none of these). */
int text_insert(char *text, size_t max, int *caret, const char *s, int n);
int text_edit(char *text, size_t max, int *caret, int key);

/* ---- strings and memory ---- */
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
int strncasecmp(const char *a, const char *b, size_t n);  /* ignoring upper/lower case */
char *strchr(const char *s, int c);             /* first c in s, or NULL */
size_t strspn(const char *s, const char *accept);   /* how long only characters of the list go on */
size_t strcspn(const char *s, const char *reject);  /* ...only others */
char *strstr(const char *haystack, const char *needle);
char *strrchr(const char *s, int c);            /* last c in s, or NULL */
char *strcat(char *dst, const char *src);
char *strncat(char *dst, const char *src, size_t n);   /* at most n of src, then a 0 */
char *strncpy(char *dst, const char *src, size_t n);   /* pads with 0s; no 0 if src is n long or more */
int tolower(int c);
int toupper(int c);
char *strcpy(char *dst, const char *src);
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int value, size_t n);
int memcmp(const void *a, const void *b, size_t n);
int atoi(const char *s);
void *memchr(const void *data, int value, size_t n);  /* first such byte, or NULL */
void *malloc(size_t size);
void *calloc(size_t count, size_t size);        /* (all zeros) */
void *realloc(void *ptr, size_t size);
void free(void *ptr);

/* ---- console ---- */
int putchar(int c);
int puts(const char *s);
/* Supports %d %i %u %x %c %s %p %%, the l/ll length modifiers, and a
   zero-padded or space-padded width such as %5d or %08x. The width of a %s
   counts cells of the terminal, so that columns of any letters line up. */
int printf(const char *fmt, ...);
int eprintf(const char *fmt, ...); /* the same for error messages: standard error (2>) */
int vprintf(const char *fmt, va_list ap);
/* The same into buf (at most size bytes, always ended with a 0). Returns
   the length the whole text would have. */
int snprintf(char *buf, size_t size, const char *fmt, ...);
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
/* Output is buffered until a newline; this pushes it out now. */
void flush(void);
/* Read a line with echo and backspace. Returns its length. */
int readline(char *buf, int max);
