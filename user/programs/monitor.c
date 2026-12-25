/* monitor - the task manager: how busy the processors and the memory have
   been, and every running program with what it uses. Ctrl+Shift+Esc opens
   it from anywhere.

   A click on a heading sorts by it. "End task" (or Delete) asks the chosen
   program to stop, and ends it if it has not done so two seconds later.
   Updated every second. Escape closes the window. */
#include "gui.h"
#include "ui.h"

#define HISTORY 90
#define MAX_TASKS 256

#define GREEN ui_theme(0x2E8B57)
#define ORANGE ui_theme(0xC05A00)

#define GRAPH_TOP 12
#define GRAPH_H 116
#define HEAD_Y (GRAPH_TOP + GRAPH_H + 38)
#define ROW 24
#define FOOT 44

typedef struct {
    unsigned pid, state, user;
    int threads, tenths; /* of a percent of one processor */
    u64 cpu_ms;
    i64 memory;
    char name[28];
} Program;

static gui_window *win;
static int W = 640, H = 520;
static proc_info now[MAX_TASKS], before[MAX_TASKS];
static int now_count, before_count;
static Program programs[MAX_TASKS];
static int program_count;
static int cpu_history[HISTORY], mem_history[HISTORY]; /* percentages, oldest first */
static int core_busy[64];
static sys_info sys;

static int sort_by = 2, sort_up; /* the column; biggest first unless sort_up */
static int scroll, show_kernel;
static unsigned chosen; /* a pid; 0 is the first idle task, never shown */
static unsigned ending; /* asked to stop at ending_since */
static u64 ending_since;
static unsigned sure;   /* the button was pressed once for this one */
static char status[80];

/* What the pointer is over: the button, the tick box, a heading or a row. */
enum { ON_NOTHING, ON_END, ON_KERNEL, ON_HEAD = 10, ON_ROW = 100 };
static int hot;

/* The numbers end this far from the right edge; the names start at the left. */
static const struct { const char *label; int from_right; } COLUMNS[] = {
    {"Name", 0}, {"PID", 390}, {"CPU", 314}, {"Memory", 222}, {"Threads", 134}, {"CPU time", 26},
};
#define COLUMN_COUNT 6

static u64 used_since(const proc_info *p) {
    for (int i = 0; i < before_count; i++)
        if (before[i].tid == p->tid) return p->cpu_ms - before[i].cpu_ms;
    return p->cpu_ms;
}

static int compare(const Program *a, const Program *b) {
    i64 d = sort_by == 1 ? (i64)a->pid - b->pid : sort_by == 2 ? a->tenths - b->tenths : sort_by == 3 ? a->memory - b->memory
          : sort_by == 4 ? a->threads - b->threads : sort_by == 5 ? (i64)a->cpu_ms - (i64)b->cpu_ms : -(i64)strcmp(a->name, b->name);
    if (sort_up) d = -d;
    if (!d) d = (i64)b->pid - a->pid; /* (so that equal ones keep their places) */
    return d > 0 ? -1 : 1;
}

static void sort_programs(void) {
    for (int i = 1; i < program_count; i++) {
        Program p = programs[i];
        int k = i;
        for (; k > 0 && compare(&p, &programs[k - 1]) < 0; k--) programs[k] = programs[k - 1];
        programs[k] = p;
    }
}

/* Put the threads together into programs. */
static void gather(u64 elapsed) {
    program_count = 0;
    for (int i = 0; i < now_count; i++) {
        const proc_info *t = &now[i];
        if (!strncmp(t->name, "idle/", 5) || t->state == 4 || (!t->user && !show_kernel)) continue;
        int k = 0;
        while (k < program_count && programs[k].pid != t->pid) k++;
        Program *p = &programs[k];
        if (k == program_count) {
            program_count++;
            memset(p, 0, sizeof(*p));
            p->pid = t->pid;
            p->user = t->user;
            p->memory = t->user ? proc_memory((int)t->pid) : 0;
            if (p->memory < 0) p->memory = 0;
        }
        if (t->tid == t->pid || !p->name[0]) strcpy(p->name, t->name);
        p->threads++;
        p->cpu_ms += t->cpu_ms;
        p->tenths += (int)(used_since(t) * 1000 / (elapsed ? elapsed : 1));
    }
    sort_programs();
}

static void sample(u64 elapsed) {
    memcpy(before, now, sizeof(now));
    before_count = now_count;
    now_count = 0;
    while (now_count < MAX_TASKS && proc_list(now_count, &now[now_count]) == 0) now_count++;
    sysinfo(&sys);
    if (!elapsed) return;
    int cores = sys.cpus > 64 ? 64 : (int)sys.cpus, total = 0;
    for (int i = 0; i < cores; i++) core_busy[i] = 0;
    for (int i = 0; i < now_count; i++) { /* a core is busy when its idle task is not running */
        if (strncmp(now[i].name, "idle/", 5)) continue;
        int core = atoi(now[i].name + 5), idle = (int)(used_since(&now[i]) * 100 / elapsed);
        if (core < cores) core_busy[core] = idle > 100 ? 0 : 100 - idle;
    }
    for (int i = 0; i < cores; i++) total += core_busy[i];
    memmove(cpu_history, cpu_history + 1, sizeof(cpu_history) - sizeof(int));
    memmove(mem_history, mem_history + 1, sizeof(mem_history) - sizeof(int));
    cpu_history[HISTORY - 1] = cores ? total / cores : 0;
    mem_history[HISTORY - 1] = sys.mem_total ? (int)(sys.mem_used * 100 / sys.mem_total) : 0;
    gather(elapsed);
}

static const Program *find(unsigned pid) {
    for (int i = 0; i < program_count; i++)
        if (programs[i].pid == pid) return &programs[i];
    return NULL;
}

static int rows(void) { return (H - FOOT - HEAD_Y - 26) / ROW; }

static void keep_scroll(void) {
    if (scroll > program_count - rows()) scroll = program_count - rows();
    if (scroll < 0) scroll = 0;
}

/* A column's left edge. */
static int column_x(int k) { return k == 0 ? 0 : k == 1 ? W - COLUMNS[1].from_right - 60 : W - COLUMNS[k - 1].from_right + 8; }

static int under(int x, int y) {
    if (x < 0 || y < 0) return ON_NOTHING;
    if (y >= H - FOOT) {
        if (y < H - FOOT + 9 || y >= H - 9) return ON_NOTHING;
        return x >= W - 118 && x < W - 12 ? ON_END : x >= 12 && x < 150 ? ON_KERNEL : ON_NOTHING;
    }
    if (y >= HEAD_Y + 26) {
        int r = (y - HEAD_Y - 26) / ROW, i = scroll + r;
        return r < rows() && i < program_count ? ON_ROW + i : ON_NOTHING;
    }
    if (y < HEAD_Y) return ON_NOTHING;
    int k = 0;
    while (k + 1 < COLUMN_COUNT && x >= column_x(k + 1)) k++;
    return ON_HEAD + k;
}

/* Text that ends where column k does. */
static void number(int k, int y, const char *text, unsigned color) {
    ui_text(&win->pixels, W - COLUMNS[k].from_right - ui_text_width(text, UI_SIZE, 0), y, text, UI_SIZE, 0, color);
}

static void draw(void) {
    canvas *c = &win->pixels;
    char line[96];
    ui_surface(c, 0, 0, W, HEAD_Y, 0, 0xF8FBFE, 0xE6EEF7);

    int gw = (W - 36) / 2, right = 24 + gw;
    snprintf(line, sizeof(line), "%d%%", cpu_history[HISTORY - 1]);
    ui_graph(c, 12, GRAPH_TOP, gw, GRAPH_H, cpu_history, HISTORY, UI_BLUE, "Processors", line);
    snprintf(line, sizeof(line), "%d of %d MiB", (int)(sys.mem_used >> 20), (int)(sys.mem_total >> 20));
    ui_graph(c, right, GRAPH_TOP, gw, GRAPH_H, mem_history, HISTORY, GREEN, "Memory", line);

    /* Each core on its own, and how long it has all been going. */
    int cores = sys.cpus > 64 ? 64 : (int)sys.cpus, y = GRAPH_TOP + GRAPH_H + 10;
    for (int i = 0; i < cores; i++) ui_meter(c, 12 + i * gw / cores, y, gw / cores - (cores > 32 ? 1 : i + 1 < cores ? 4 : 0), 14, (u64)core_busy[i], 100, UI_BLUE);
    u64 s = sys.uptime_ms / 1000;
    snprintf(line, sizeof(line), "Running for %d:%02d:%02d, %d tasks", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60), now_count);
    ui_text_fit(c, right, y - 1, gw, line, UI_SIZE, 0, UI_FAINT);

    /* The programs. */
    fill_rect(c, 0, HEAD_Y, W, H - FOOT - HEAD_Y, ui_theme(0xFFFFFF));
    ui_surface(c, 0, HEAD_Y, W, 25, 0, 0xFFFFFF, 0xEDF2F8);
    ui_surface(c, 0, HEAD_Y, W, 1, 0, 0xB4C5D8, 0xB4C5D8);
    ui_box(c, 0, HEAD_Y + 24, W, 1, 0, UI_RULE, UI_RULE);
    if (hot >= ON_HEAD && hot < ON_HEAD + COLUMN_COUNT) {
        int k = hot - ON_HEAD, x = column_x(k), end = k + 1 < COLUMN_COUNT ? column_x(k + 1) : W;
        ui_pick(c, x, HEAD_Y + 1, end - x, 23, 0);
    }
    for (int i = 0; i < COLUMN_COUNT; i++) {
        int on = sort_by == i;
        snprintf(line, sizeof(line), "%s%s", COLUMNS[i].label, on ? (sort_up ? " \xE2\x96\xB2" : " \xE2\x96\xBC") : "");
        if (i) number(i, HEAD_Y + 5, line, on ? UI_BLUE : UI_FAINT);
        else ui_text(c, 14, HEAD_Y + 5, line, UI_SIZE, 0, on ? UI_BLUE : UI_FAINT);
    }
    for (int i = scroll; i < program_count && i < scroll + rows(); i++) {
        const Program *p = &programs[i];
        y = HEAD_Y + 26 + (i - scroll) * ROW;
        unsigned color = p->pid == ending || !p->user ? UI_FAINT : UI_INK;
        if (p->pid == chosen || hot == ON_ROW + i) ui_pick(c, 4, y, W - 20, ROW - 1, p->pid == chosen);
        ui_icon(c, 12, y + 3, 18, p->user ? ui_icon_for_command(p->name) : ICON_CHIP);
        y += 4;
        ui_text_fit(c, 38, y, column_x(1) - 42, p->name, UI_SIZE, 0, color);
        snprintf(line, sizeof(line), "%u", p->pid);
        number(1, y, line, UI_FAINT);
        snprintf(line, sizeof(line), "%d.%d%%", p->tenths / 10, p->tenths % 10);
        number(2, y, line, p->tenths >= 500 ? ORANGE : p->tenths ? color : UI_FAINT);
        if (p->user) {
            snprintf(line, sizeof(line), "%d.%d MB", (int)(p->memory >> 20), (int)((p->memory & 0xFFFFF) * 10 >> 20));
            number(3, y, line, color);
        }
        snprintf(line, sizeof(line), "%d", p->threads);
        number(4, y, line, UI_FAINT);
        s = p->cpu_ms / 1000;
        snprintf(line, sizeof(line), "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
        number(5, y, line, UI_FAINT);
    }
    ui_scrollbar(c, W - 12, HEAD_Y + 25, 12, H - FOOT - HEAD_Y - 25, scroll, rows(), program_count);

    /* The bottom: what can be done. */
    ui_surface(c, 0, H - FOOT, W, FOOT, 0, 0xF8FBFE, 0xDCE7F3);
    ui_surface(c, 0, H - FOOT, W, 1, 0, 0xA9BBD0, 0xA9BBD0);
    const Program *p = find(chosen);
    int lit = hot == ON_END ? UI_LIT : 0;
    ui_button(c, W - 118, H - FOOT + 9, 106, 26, sure ? "Yes, end it" : "End task", !p || !p->user ? UI_OFF : sure ? UI_DANGER : lit);
    ui_tick(c, 12, H - FOOT + 13, "Kernel tasks too", show_kernel, 0, hot == ON_KERNEL ? UI_LIT : 0);
    ui_text_fit(c, 170, H - FOOT + 14, W - 118 - 180, status, UI_SIZE, 0, ORANGE);
    gui_update(win, 0, 0, W, H);
}

static void end_task(void) {
    const Program *p = find(chosen);
    if (!p || !p->user) return;
    /* What everything else hangs on gets a second question. */
    int vital = !strcmp(p->name, "desktop.exe") || !strcmp(p->name, "init");
    if (vital && sure != p->pid) {
        sure = p->pid;
        snprintf(status, sizeof(status), "This closes every window");
        return;
    }
    sure = 0;
    if (kill((int)p->pid, SIGTERM) != 0) {
        snprintf(status, sizeof(status), "Could not end %s", p->name);
        return;
    }
    ending = p->pid;
    ending_since = uptime_ms();
    snprintf(status, sizeof(status), "Ending %s...", p->name);
}

/* Has the one asked to stop done so? */
static void check_ending(void) {
    if (!ending) return;
    if (!find(ending)) {
        ending = 0;
        strcpy(status, "Ended");
    } else if (uptime_ms() - ending_since > 2000) {
        kill((int)ending, SIGKILL);
    }
}

static void choose_row(int i) {
    if (!program_count) return;
    if (i < 0) i = 0;
    if (i >= program_count) i = program_count - 1;
    chosen = programs[i].pid;
    sure = 0;
    status[0] = 0;
    if (i < scroll) scroll = i;
    if (i >= scroll + rows()) scroll = i - rows() + 1;
}

static int chosen_row(void) {
    for (int i = 0; i < program_count; i++)
        if (programs[i].pid == chosen) return i;
    return -1;
}

static void click(int x, int y) {
    int on = under(x, y);
    if (on == ON_END) end_task();
    if (on == ON_KERNEL) {
        show_kernel = !show_kernel;
        gather(1000);
    }
    if (on >= ON_ROW) {
        choose_row(on - ON_ROW);
    } else if (on >= ON_HEAD) {
        sort_up = sort_by == on - ON_HEAD ? !sort_up : 0;
        sort_by = on - ON_HEAD;
        sort_programs();
    }
}

int main(void) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("monitor: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new_resizable(W, H, "System monitor");
    if (!win) return 1;
    gui_want_hover(win);
    W = win->width;
    H = win->height;
    sample(0);
    u64 last = uptime_ms(), next = last + 250; /* (something to see soon) */
    int buttons = 0;
    for (;;) {
        gui_message m;
        u64 t = uptime_ms();
        int got = gui_next(&m, next > t ? (int)(next - t) : 0);
        if (got < 0) return 0; /* the desktop has gone */
        if (got == 0) {
            t = uptime_ms();
            if (t < next) continue;
            sample(t - last);
            last = t;
            next = t + 1000;
            check_ending();
            keep_scroll();
            draw();
            continue;
        }
        if (m.type == MSG_CLOSE) break;
        if (m.type == MSG_RESIZED && gui_resized(win, &m) == 0) {
            W = win->width;
            H = win->height;
        } else if (m.type == MSG_KEY) {
            int row = chosen_row();
            if (m.a == 'q' || m.a == KEY_ESCAPE) break;
            if (m.a == KEY_DOWN) choose_row(row + 1);
            if (m.a == KEY_UP) choose_row(row < 0 ? 0 : row - 1);
            if (m.a == KEY_DELETE) end_task();
        } else if (m.type == MSG_WHEEL) {
            scroll += m.c * 3;
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons;
            buttons = m.c;
            int over = under(m.a, m.b);
            if (over == hot && !(pressed & MOUSE_LEFT)) continue;
            hot = over;
            if (pressed & MOUSE_LEFT) click(m.a, m.b);
        }
        keep_scroll();
        draw();
        if (next < uptime_ms()) next = uptime_ms(); /* (a busy mouse must not hold the numbers up) */
    }
    gui_window_close(win);
    return 0;
}
