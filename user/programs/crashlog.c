/* crashlog - writes a report about a program that crashed, and shows it.

   The kernel starts it (crash.rs) with the crash's number: what it put
   aside is in /proc/crash-N. The report goes to /crashes; if the desktop is
   running, a window says in plain words what happened.

   Which function called which comes from the program's own file: its unwind
   tables say how each function moves the stack, its symbol table what the
   functions are called (see build.cmd). Programs made by c-comp have
   neither; for them, what looks like a return address is listed.

   Usage: crashlog <number>    (or: crashlog --show <report>, the window) */
#include "accounts.h"
#include "gui.h"
#include "ui.h"

#define FOLDER "/crashes"
#define KEEP_REPORTS 20
#define WINDOW_W 470

typedef struct {
    char file[256], command[256], changed[256]; /* changed: by which other program, or "" */
    int pid;
    u64 time, vector, error, address, base, rip, rsp;
    u64 reg[16]; /* numbered as the processor does: rax rcx rdx rbx rsp rbp rsi rdi r8... */
    unsigned char *stack;
    size_t stack_len;
} Crash;

static const char *const REG_NAMES[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                          "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};

static u64 hex(const char *s) {
    u64 v = 0;
    for (;; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
        if (d < 0) return v;
        v = v << 4 | (u64)d;
    }
}

static int read_crash(const char *number, Crash *c) {
    char path[48];
    snprintf(path, sizeof(path), "/proc/crash-%s", number);
    char *text = read_all(path, NULL);
    if (!text) return -1;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n'), *value = strchr(line, ' ');
        if (end) *end = 0;
        if (!strncmp(line, "user ", 5) && atoi(line + 5) != user_id()) { /* from here on, work for whom the program worked */
            account a;
            if (account_of(atoi(line + 5), &a) != 0 || user_become(a.user, a.group) != 0) return free(text), -1;
            char home[64];
            account_home(&a, home);
            setenv("HOME", home);
        }
        if (value) {
            *value++ = 0;
            if (!strcmp(line, "file")) snprintf(c->file, sizeof(c->file), "%s", value);
            else if (!strcmp(line, "command")) snprintf(c->command, sizeof(c->command), "%s", value);
            else if (!strcmp(line, "changed")) snprintf(c->changed, sizeof(c->changed), "%s", value);
            else if (!strcmp(line, "pid")) c->pid = atoi(value);
            else if (!strcmp(line, "time")) while (*value >= '0' && *value <= '9') c->time = c->time * 10 + (u64)(*value++ - '0');
            else if (!strcmp(line, "vector")) c->vector = (u64)atoi(value);
            else if (!strcmp(line, "error")) c->error = hex(value);
            else if (!strcmp(line, "address")) c->address = hex(value);
            else if (!strcmp(line, "base")) c->base = hex(value);
            else if (!strcmp(line, "rip")) c->rip = hex(value);
            else if (!strcmp(line, "stack")) {
                size_t n = strlen(value) / 2;
                c->stack = malloc(n + 1);
                for (size_t i = 0; c->stack && i < n; i++) {
                    char two[3] = {value[2 * i], value[2 * i + 1], 0};
                    c->stack[i] = (unsigned char)hex(two);
                }
                c->stack_len = c->stack ? n : 0;
            } else {
                for (int i = 0; i < 16; i++)
                    if (!strcmp(line, REG_NAMES[i])) c->reg[i] = hex(value);
            }
        }
        line = end ? end + 1 : NULL;
    }
    c->rsp = c->reg[4];
    free(text);
    return 0;
}

/* ---------------------------------------------------------------- the program's file */

typedef struct {
    unsigned char *data;
    size_t len;
    u64 base;
    int sections;
    size_t section_at;
    size_t unwind_at; /* the function table (.pdata), in the file */
    int unwind_count;
    size_t symbols_at;
    int symbol_count;
} Image;

static unsigned get16(const Image *m, size_t at) { return at + 2 <= m->len ? m->data[at] | (unsigned)m->data[at + 1] << 8 : 0; }
static unsigned get32(const Image *m, size_t at) { return get16(m, at) | get16(m, at + 2) << 16; }

/* Where in the file an address of the program (from its base) is; 0: nowhere. */
static size_t in_file(const Image *m, unsigned rva) {
    for (int i = 0; i < m->sections; i++) {
        size_t s = m->section_at + 40 * (size_t)i;
        unsigned from = get32(m, s + 12), size = get32(m, s + 16);
        if (rva >= from && rva < from + size) return get32(m, s + 20) + (rva - from);
    }
    return 0;
}

/* Is this address in the program's code? */
static int is_code(const Image *m, u64 address) {
    if (address < m->base) return 0;
    for (int i = 0; i < m->sections; i++) {
        size_t s = m->section_at + 40 * (size_t)i;
        u64 from = m->base + get32(m, s + 12);
        if (get32(m, s + 36) & 0x20000000 && address >= from && address < from + get32(m, s + 8)) return 1;
    }
    return 0;
}

static int load_image(const char *file, Image *m) {
    char path[260];
    snprintf(path, sizeof(path), "/%s", file);
    memset(m, 0, sizeof(*m));
    m->data = (unsigned char *)read_all(path, &m->len);
    if (!m->data) return -1;
    size_t pe = get32(m, 60), opt = pe + 24;
    if (get16(m, 0) != 0x5A4D || get32(m, pe) != 0x4550) return -1;
    m->sections = (int)get16(m, pe + 6);
    if (m->sections > 32) m->sections = 32;
    m->symbols_at = get32(m, pe + 12);
    m->symbol_count = (int)get32(m, pe + 16);
    if (!m->symbols_at || m->symbol_count < 0 || m->symbols_at + 18 * (size_t)m->symbol_count > m->len) m->symbol_count = 0;
    m->section_at = opt + get16(m, pe + 20);
    m->base = get32(m, opt + 24) | (u64)get32(m, opt + 28) << 32;
    if (get32(m, opt + 108) > 3) {
        m->unwind_at = in_file(m, get32(m, opt + 112 + 8 * 3));
        m->unwind_count = m->unwind_at ? (int)(get32(m, opt + 112 + 8 * 3 + 4) / 12) : 0;
        if (m->unwind_at + 12 * (size_t)m->unwind_count > m->len) m->unwind_count = 0;
    }
    return 0;
}

/* "name + 0x1a" for an address: the last function that starts before it. */
static void name_of(const Image *m, u64 address, char *out, size_t max) {
    unsigned best = 0;
    size_t found = 0;
    for (int i = 0; i < m->symbol_count; i++) {
        size_t s = m->symbols_at + 18 * (size_t)i;
        int section = (int)get16(m, s + 12);
        if (section >= 1 && section <= m->sections) {
            size_t h = m->section_at + 40 * (size_t)(section - 1);
            unsigned rva = get32(m, h + 12) + get32(m, s + 8);
            if (get32(m, h + 36) & 0x20000000 && m->base + rva <= address && rva >= best) {
                best = rva;
                found = s;
            }
        }
        i += m->data[s + 17]; /* (extra records of this one) */
    }
    if (!found || !is_code(m, address)) {
        snprintf(out, max, "?");
        return;
    }
    char name[80];
    size_t n = 0;
    const unsigned char *from = m->data + found;
    size_t room = 8;
    if (!get32(m, found)) { /* a long name: in the table behind the symbols */
        size_t at = m->symbols_at + 18 * (size_t)m->symbol_count + get32(m, found + 4);
        room = at < m->len ? m->len - at : 0;
        from = m->data + at;
    }
    while (n < room && n < sizeof(name) - 1 && from[n]) {
        name[n] = (char)from[n];
        n++;
    }
    name[n] = 0;
    snprintf(out, max, "%s + 0x%x", name, (unsigned)(address - m->base - best));
}

/* ---------------------------------------------------------------- who called whom */

static u64 stack_word(const Crash *c, u64 address, int *ok) {
    u64 v = 0;
    if (address < c->rsp || address - c->rsp + 8 > c->stack_len) {
        *ok = 0;
        return 0;
    }
    memcpy(&v, c->stack + (address - c->rsp), 8);
    return v;
}

/* From a function to the one that called it: undo what it did to the stack
   and the registers (the x64 unwind codes). 0 if that cannot be known. */
static int step_out(const Image *m, const Crash *c, u64 *rip, u64 reg[16], int first) {
    unsigned rva = (unsigned)(*rip - m->base);
    int lo = 0, hi = m->unwind_count, at = -1, ok = 1;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        size_t e = m->unwind_at + 12 * (size_t)mid;
        if (rva < get32(m, e)) hi = mid;
        else if (rva >= get32(m, e + 4)) lo = mid + 1;
        else {
            at = mid;
            break;
        }
    }
    size_t entry = at < 0 ? 0 : m->unwind_at + 12 * (size_t)at;
    for (int chained = 0; entry && chained < 8; chained++) {
        size_t info = in_file(m, get32(m, entry + 8));
        if (!info || info + 4 > m->len) return 0;
        unsigned flags = m->data[info] >> 3, count = m->data[info + 2], frame = m->data[info + 3];
        unsigned into = first && !chained ? rva - get32(m, entry) : 0xFFFFFFFF; /* how far its start had got */
        if (info + 4 + 2 * (size_t)count > m->len) return 0;
        /* A register that holds a fixed place in the frame: go there first. */
        for (unsigned i = 0; i < count;) {
            size_t u = info + 4 + 2 * (size_t)i;
            unsigned when = m->data[u], op = m->data[u + 1] & 15, arg = m->data[u + 1] >> 4;
            int done = into >= when;
            unsigned used = 1;
            switch (op) {
            case 0: /* pushed a register */
                if (done) {
                    reg[arg] = stack_word(c, reg[4], &ok);
                    reg[4] += 8;
                }
                break;
            case 1: /* a big piece of stack */
                used = arg ? 3 : 2;
                if (done) reg[4] += arg ? get32(m, u + 2) : (u64)get16(m, u + 2) * 8;
                break;
            case 2: /* a small one */
                if (done) reg[4] += arg * 8 + 8;
                break;
            case 3:
                if (done) reg[4] = reg[frame & 15] - (frame >> 4) * 16;
                break;
            case 4: /* saved a register */
            case 5:
                used = op == 4 ? 2 : 3;
                if (done) reg[arg] = stack_word(c, reg[4] + (op == 4 ? (u64)get16(m, u + 2) * 8 : get32(m, u + 2)), &ok);
                break;
            case 8:
                used = 2;
                break;
            case 9:
                used = 3;
                break;
            default:
                return 0;
            }
            i += used;
        }
        if (!(flags & 4)) break;
        entry = info + 4 + 2 * (size_t)((count + 1) & ~1u); /* (goes on in another entry) */
    }
    *rip = stack_word(c, reg[4], &ok);
    reg[4] += 8;
    return ok;
}

/* ---------------------------------------------------------------- the report */

typedef struct {
    char *text;
    size_t len, cap;
} Out;

static void add(Out *o, const char *line) {
    size_t n = strlen(line);
    if (o->len + n + 1 > o->cap) {
        size_t cap = (o->len + n + 1) * 2;
        char *bigger = realloc(o->text, cap);
        if (!bigger) return;
        o->text = bigger;
        o->cap = cap;
    }
    memcpy(o->text + o->len, line, n + 1);
    o->len += n;
}

static void what_happened(const Crash *c, const char *where, char *out, size_t max) {
    u64 below = c->address < c->rsp ? c->rsp - c->address : c->address - c->rsp;
    if (!strncmp(where, "stack_was_overwritten", 21)) snprintf(out, max, "It wrote past the end of a piece of its memory, and was stopped before that could do harm.");
    else if (c->vector == 14 && c->error & 16 && c->error & 1) snprintf(out, max, "It tried to run something that is not code.");
    else if (c->vector == 14 && c->address < 0x10000) snprintf(out, max, "It used something that was not there (an address close to zero).");
    else if (c->vector == 14 && below < 0x20000) snprintf(out, max, "It ran out of stack: most likely a function that kept calling itself.");
    else if (c->vector == 14) snprintf(out, max, "It tried to %s memory that is not its own.", c->error & 2 ? "change" : "read");
    else if (c->vector == 0) snprintf(out, max, "It divided by zero.");
    else if (c->vector == 6) snprintf(out, max, "It came to an instruction that does not exist.");
    else if (c->vector == 13) snprintf(out, max, "It used an impossible address, or did something only the kernel may do.");
    else snprintf(out, max, "The processor reported error number %d.", (int)c->vector);
}

/* Only the newest reports are kept. */
static void tidy_folder(void) {
    for (;;) {
        char oldest[64] = "", name[64];
        int count = 0;
        char here[200];
        getcwd(here, sizeof(here));
        if (chdir(FOLDER) < 0) return;
        for (int i = 0; file_list(i, name, sizeof(name)) != -1; i++) {
            if (strncmp(name, "20", 2)) continue; /* (they start with the date) */
            count++;
            if (!oldest[0] || strcmp(name, oldest) < 0) strcpy(oldest, name);
        }
        int gone = count > KEEP_REPORTS && file_delete(oldest) == 0;
        chdir(here);
        if (!gone) return;
    }
}

static int write_report(const Crash *c, char *path, size_t max) {
    Image m;
    int have = load_image(c->file, &m) == 0;
    if (have && c->base) m.base = c->base; /* (it is put somewhere else every time) */
    char line[400], name[120] = "?", what[200], when[20], program[64];
    const char *base = strrchr(c->file, '/');
    snprintf(program, sizeof(program), "%s", base ? base + 1 : c->file);
    char *dot = strstr(program, ".exe");
    if (dot) *dot = 0;
    if (have) name_of(&m, c->rip, name, sizeof(name));
    what_happened(c, name, what, sizeof(what));
    format_time(c->time + (u64)((i64)time_zone_minutes() * 60), when);
    Out o = {0};
    snprintf(line, sizeof(line), "RDX crash report\n\nProgram: %s\nStarted as: %s\nTime: %s\nWhat happened: %s\nIn function: %s\n", program, c->command, when, what, name);
    add(&o, line);
    if (c->changed[0]) {
        snprintf(line, sizeof(line), "Changed from outside: %s had changed its memory.\n", c->changed);
        add(&o, line);
    }

    add(&o, "\nCalls, the last one first:\n");
    u64 rip = c->rip, reg[16];
    memcpy(reg, c->reg, sizeof(reg));
    int listed = 0;
    if (have && m.unwind_count) {
        for (int depth = 0; depth < 60; depth++) {
            if (!is_code(&m, rip)) {
                if (depth) break;
                snprintf(line, sizeof(line), "  %llx  (not code)\n", rip); /* called something that is not there */
                add(&o, line);
                int ok = 1;
                rip = stack_word(c, reg[4], &ok);
                reg[4] += 8;
                if (!ok) break;
                continue;
            }
            name_of(&m, rip - (depth > 0), name, sizeof(name)); /* (a return address may be the next function's start) */
            snprintf(line, sizeof(line), "  %llx  %s\n", rip, name);
            add(&o, line);
            listed++;
            if (!step_out(&m, c, &rip, reg, depth == 0)) break;
        }
    } else if (have) {
        for (size_t i = 0; i + 8 <= c->stack_len && listed < 30; i += 8) {
            u64 word;
            memcpy(&word, c->stack + i, 8);
            if (!is_code(&m, word)) continue;
            name_of(&m, word, name, sizeof(name));
            snprintf(line, sizeof(line), "  %llx  %s  (maybe)\n", word, name);
            add(&o, line);
            listed++;
        }
    }
    if (!listed) add(&o, "  (not known)\n");

    snprintf(line, sizeof(line), "\nFault %d, error %llx, address %llx, at %llx\nRegisters:\n", (int)c->vector, c->error, c->address, c->rip);
    add(&o, line);
    for (int i = 0; i < 16; i++) {
        snprintf(line, sizeof(line), "  %s%s %016llx%s", REG_NAMES[i], i == 8 || i == 9 ? " " : "", c->reg[i], i % 4 == 3 ? "\n" : "");
        add(&o, line);
    }

    /* The end of the kernel's log. */
    add(&o, "\nThe system's last messages:\n");
    size_t len = 0;
    char *log = read_all("/proc/log", &len);
    if (log) {
        size_t from = len;
        for (int lines = 0; from > 0 && lines < 16; from--) lines += log[from - 1] == '\n';
        add(&o, log + from + (from > 0));
        free(log);
    }

    mkdir(FOLDER), file_set_mode(FOLDER, 01777);
    for (char *p = when; *p; p++)
        if (*p == ':' || *p == ' ') *p = *p == ' ' ? '_' : '-';
    snprintf(path, max, FOLDER "/%s_%s.txt", when, program);
    for (int i = 2; i < 100 && file_stat(path, NULL, NULL) >= 0; i++) snprintf(path, max, FOLDER "/%s_%s-%d.txt", when, program, i);
    i64 wrote = o.text ? file_write(path, o.text, o.len) : -1;
    file_set_mode(path, 0600); /* (what was in its memory is nobody else's business) */
    free(o.text);
    tidy_folder();
    return wrote < 0 ? -1 : 0;
}

/* ---------------------------------------------------------------- the window */

static gui_window *win;
static char title[100], what[240], again[260], report[200];
static int hot = -1, down = -1, buttons = 3, win_h;

static void button_place(int i, int *x, int *w) { /* from the right: Close, Show details, Open again */
    static const int widths[3] = {86, 116, 110};
    int right = WINDOW_W - 16;
    for (int k = 0; k <= i; k++) right -= widths[k] + (k ? 8 : 0);
    *x = right;
    *w = widths[i];
}

static int stuck; /* the process that does not answer (--stuck), or 0 */

static void draw(void) {
    static const char *const CRASH_LABELS[3] = {"Close", "Show details", "Open again"}, *const STUCK_LABELS[2] = {"Wait", "End program"};
    const char *const *LABELS = stuck ? STUCK_LABELS : CRASH_LABELS;
    canvas *c = &win->pixels;
    fill_rect(c, 0, 0, win->width, win->height, UI_PAPER);
    ui_icon(c, 20, 22, 48, ICON_WARNING);
    ui_text_fit(c, 86, 22, WINDOW_W - 106, title, 16, 1, UI_BLUE);
    ui_paragraph(c, 86, 50, WINDOW_W - 106, what, UI_SIZE, UI_INK);
    fill_rect(c, 0, win_h - 52, win->width, 52, UI_PANEL);
    fill_rect(c, 0, win_h - 52, win->width, 1, UI_RULE);
    for (int i = 0; i < buttons; i++) {
        int x, w;
        button_place(i, &x, &w);
        ui_button(c, x, win_h - 39, w, 26, LABELS[i], i == hot ? UI_LIT : 0);
    }
    gui_update(win, 0, 0, win->width, win->height);
}

static int button_at(int px, int py) {
    for (int i = 0; i < buttons; i++) {
        int x, w;
        button_place(i, &x, &w);
        if (px >= x && px < x + w && py >= win_h - 39 && py < win_h - 13) return i;
    }
    return -1;
}

/* The value of a line of the report. */
static void report_line(const char *text, const char *name, char *out, size_t max) {
    const char *p = strstr(text, name);
    size_t n = 0;
    if (p)
        for (p += strlen(name); p[n] && p[n] != '\n' && n < max - 1; n++) out[n] = p[n];
    out[n] = 0;
}

static int press(int i) {
    if (stuck) {
        if (i == 1) kill(stuck, SIGKILL);
        return i >= 0;
    }
    if (i == 1) gui_open_with("notepad", report);
    if (i == 2) gui_launch(again);
    return i >= 0;
}

static int talk(void);

static int show(const char *path) {
    char *text = read_all(path, NULL), program[64];
    if (!text) return 1;
    snprintf(report, sizeof(report), "%s", path);
    report_line(text, "Program: ", program, sizeof(program));
    report_line(text, "Started as: ", again, sizeof(again));
    report_line(text, "What happened: ", what, sizeof(what));
    char changed[200];
    report_line(text, "Changed from outside: ", changed, sizeof(changed));
    free(text);
    if (program[0] >= 'a' && program[0] <= 'z') program[0] = (char)(program[0] - 32);
    snprintf(title, sizeof(title), "%s has stopped working", program);
    snprintf(what + strlen(what), sizeof(what) - strlen(what), "\n%s", changed[0] ? changed : "The other programs are not affected.");
    return talk();
}

static int show_stuck(int pid, const char *program, const char *has) { /* has: how many MB, if it is about that */
    char name[64];
    snprintf(name, sizeof(name), "%s", program);
    if (name[0] >= 'a' && name[0] <= 'z') name[0] = (char)(name[0] - 32);
    stuck = pid;
    buttons = 2;
    snprintf(title, sizeof(title), "%s is not responding", name);
    if (has) snprintf(title, sizeof(title), "There is no memory left");
    snprintf(what, sizeof(what), "You can wait for it, or end it now.\nWhat is not saved in it is lost if you end it.");
    if (has) snprintf(what, sizeof(what), "%s has the most: %s MB. You can end it, or close something else.\nWhat is not saved in it is lost if you end it.", name, has);
    return talk();
}

/* Show the window until it is dealt with. */
static int talk(void) {
    win_h = 172 + 14 * ui_text_size();
    win = gui_window_new(WINDOW_W, win_h, title);
    if (!win) return 1;
    gui_want_hover(win);
    draw();
    gui_message m;
    for (int got; (got = gui_next(&m, stuck ? 500 : -1)) >= 0;) {
        if (stuck && proc_memory(stuck) < 0) break; /* (it is over) */
        if (!got) continue;
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_KEY && (m.a == 27 || m.a == '\n' || m.a == '\r')) break;
        if (m.type == MSG_THEME) draw();
        if (m.type != MSG_MOUSE) continue;
        int at = button_at(m.a, m.b);
        if (at != hot) {
            hot = at;
            draw();
        }
        if (m.c & MOUSE_LEFT && down < 0) down = at < 0 ? 99 : at;
        else if (!(m.c & MOUSE_LEFT) && down >= 0) {
            int pressed = down == at ? at : -1;
            down = -1;
            if (press(pressed)) break;
        }
    }
    gui_window_close(win);
    return 0;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (argc == 3 && !strcmp(argv[1], "--show")) return show(argv[2]);
    if (argc >= 4 && !strcmp(argv[1], "--stuck")) return show_stuck(atoi(argv[2]), argv[3], NULL);
    if (argc >= 5 && !strcmp(argv[1], "--full")) return show_stuck(atoi(argv[2]), argv[3], argv[4]);
    if (argc != 2) {
        printf("usage: crashlog <number>, or crashlog --show <report>\n");
        return 1;
    }
    static Crash c;
    char path[200];
    if (read_crash(argv[1], &c) < 0) {
        printf("crashlog: there is no crash %s\n", argv[1]);
        return 1;
    }
    if (write_report(&c, path, sizeof(path)) < 0) return 1;
    if (strstr(c.file, "browser.exe") && strstr(c.command, " --tab=")) return 0; /* (one page: the browser says so in its place) */
    /* Was it the desktop itself? Give it time to come back. */
    int desktop = strstr(c.file, "desktop.exe") != NULL;
    for (int i = 0; desktop && i < 50; i++) {
        sleep_ms(100);
        if (gui_connect() >= 0) return gui_notify("The desktop had a problem and was started again.\nYour programs are still open.");
    }
    return gui_connect() < 0 ? 0 : show(path);
}
