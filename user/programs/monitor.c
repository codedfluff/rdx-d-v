/* monitor - the task manager: how busy the processors and the memory have
   been, and every running program with what it uses. Ctrl+Shift+Esc opens
   it from anywhere.

   A click on a heading sorts by it. "End task" (or Delete) asks the chosen
   program to stop, and ends it if it has not done so two seconds later.
   Updated every second. Escape closes the window. */
#include "gui.h"

#define HISTORY 90
#define MAX_TASKS 256

#define BG 0x10141C
#define PANEL 0x1A2030
#define LINE 0x2E3650
#define TEXT 0xE6E9EF
#define DIM 0x8A92A6
#define BLUE 0x57C7FF
#define GREEN 0x5AF78E
#define SELECT 0x2B4470
#define RED 0xC0392B

#define GRAPH_TOP 34
#define GRAPH_H 96
#define HEAD_Y (GRAPH_TOP + GRAPH_H + 44)
#define ROW 20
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

static const struct { const char *label; int from_right; } COLUMNS[] = {
    {"Name", 0}, {"PID", 430}, {"CPU", 366}, {"Memory", 290}, {"Threads", 206}, {"CPU time", 124},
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

static int rows(void) { return (H - FOOT - HEAD_Y - 24) / ROW; }

static void keep_scroll(void) {
    if (scroll > program_count - rows()) scroll = program_count - rows();
    if (scroll < 0) scroll = 0;
}

static void graph(int x, int w, const char *label, const int *history, unsigned color) {
    canvas *c = &win->pixels;
    draw_text(c, x, 10, label, TEXT);
    fill_rect(c, x, GRAPH_TOP, w, GRAPH_H, PANEL);
    for (int i = 1; i < 4; i++) fill_rect(c, x, GRAPH_TOP + GRAPH_H * i / 4, w, 1, 0x232B3F);
    unsigned dark = (color >> 2) & 0x3F3F3F;
    for (int i = 0; i < w - 2; i++) { /* a line, with the space below it filled */
        int at = i * (HISTORY - 1) * 16 / (w - 2), k = at / 16, part = at % 16;
        int v = (history[k] * (16 - part) + history[k + 1] * part) * (GRAPH_H - 4) / 1600;
        fill_rect(c, x + 1 + i, GRAPH_TOP + GRAPH_H - 1 - v, 1, v, dark);
        fill_rect(c, x + 1 + i, GRAPH_TOP + GRAPH_H - 2 - v, 1, 2, color);
    }
    draw_rect(c, x, GRAPH_TOP, w, GRAPH_H, LINE);
}

static void draw(void) {
    canvas *c = &win->pixels;
    char line[96];
    fill_rect(c, 0, 0, W, H, BG);

    int gw = (W - 36) / 2, right = 24 + gw;
    snprintf(line, sizeof(line), "Processors: %d%%", cpu_history[HISTORY - 1]);
    graph(12, gw, line, cpu_history, BLUE);
    snprintf(line, sizeof(line), "Memory: %d of %d MiB", (int)(sys.mem_used >> 20), (int)(sys.mem_total >> 20));
    graph(right, gw, line, mem_history, GREEN);

    /* Each core on its own, and how long it has all been going. */
    int cores = sys.cpus > 64 ? 64 : (int)sys.cpus, y = GRAPH_TOP + GRAPH_H + 10;
    for (int i = 0; i < cores; i++) {
        int x0 = 12 + i * gw / cores, w = gw / cores - (cores > 32 ? 1 : 4);
        fill_rect(c, x0, y, w, 12, PANEL);
        fill_rect(c, x0, y, w * core_busy[i] / 100, 12, BLUE);
    }
    u64 s = sys.uptime_ms / 1000;
    snprintf(line, sizeof(line), "Up %d:%02d:%02d   %d tasks", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60), now_count);
    draw_text(c, right, y - 2, line, DIM);

    /* The programs. */
    fill_rect(c, 0, HEAD_Y, W, 22, PANEL);
    for (int i = 0; i < COLUMN_COUNT; i++) {
        snprintf(line, sizeof(line), "%s%s", COLUMNS[i].label, sort_by == i ? (sort_up ? " ^" : " v") : "");
        draw_text(c, i ? W - COLUMNS[i].from_right : 14, HEAD_Y + 3, line, sort_by == i ? BLUE : DIM);
    }
    for (int i = scroll; i < program_count && i < scroll + rows(); i++) {
        const Program *p = &programs[i];
        y = HEAD_Y + 24 + (i - scroll) * ROW;
        unsigned color = p->pid == ending ? DIM : TEXT;
        if (p->pid == chosen) fill_rect(c, 0, y, W, ROW, SELECT);
        draw_text(c, 14, y + 2, p->name, p->user ? color : DIM);
        snprintf(line, sizeof(line), "%u", p->pid);
        draw_text(c, W - 430, y + 2, line, DIM);
        snprintf(line, sizeof(line), "%3d.%d%%", p->tenths / 10, p->tenths % 10);
        draw_text(c, W - 366, y + 2, line, p->tenths >= 500 ? 0xFFB454 : p->tenths ? color : DIM);
        if (p->user) {
            snprintf(line, sizeof(line), "%d.%d MB", (int)(p->memory >> 20), (int)((p->memory & 0xFFFFF) * 10 >> 20));
            draw_text(c, W - 290, y + 2, line, color);
        }
        snprintf(line, sizeof(line), "%d", p->threads);
        draw_text(c, W - 206, y + 2, line, DIM);
        s = p->cpu_ms / 1000;
        snprintf(line, sizeof(line), "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
        draw_text(c, W - 124, y + 2, line, DIM);
    }
    if (program_count > rows() && rows() > 0) {
        int room = rows() * ROW, size = room * rows() / program_count;
        fill_rect(c, W - 6, HEAD_Y + 24 + (room - size) * scroll / (program_count - rows()), 4, size, 0x56617E);
    }

    /* The bottom: what can be done. */
    fill_rect(c, 0, H - FOOT, W, FOOT, PANEL);
    const Program *p = find(chosen);
    int can = p && p->user;
    fill_rect(c, W - 118, H - FOOT + 8, 106, 28, !can ? 0x262D40 : sure ? 0xE05545 : RED);
    draw_text(c, W - 118 + (sure ? 13 : 21), H - FOOT + 14, sure ? "Yes, end it" : "End task", can ? 0xFFFFFF : 0x5A6275);
    draw_rect(c, 12, H - FOOT + 15, 14, 14, DIM);
    if (show_kernel) fill_rect(c, 15, H - FOOT + 18, 8, 8, BLUE);
    draw_text(c, 34, H - FOOT + 14, "Kernel tasks too", TEXT);
    draw_text(c, 180, H - FOOT + 14, status, 0xFFB454);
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
    if (y >= H - FOOT) {
        if (x >= W - 118 && x < W - 12) end_task();
        else if (x < 170) {
            show_kernel = !show_kernel;
            gather(1000);
        }
    } else if (y >= HEAD_Y + 24) {
        int i = scroll + (y - HEAD_Y - 24) / ROW;
        if (i < program_count) choose_row(i);
    } else if (y >= HEAD_Y) {
        int k = 0;
        while (k + 1 < COLUMN_COUNT && x >= W - COLUMNS[k + 1].from_right - 4) k++;
        sort_up = sort_by == k ? !sort_up : 0;
        sort_by = k;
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
            if (!(pressed & MOUSE_LEFT)) continue;
            click(m.a, m.b);
        }
        keep_scroll();
        draw();
        if (next < uptime_ms()) next = uptime_ms(); /* (a busy mouse must not hold the numbers up) */
    }
    gui_window_close(win);
    return 0;
}
