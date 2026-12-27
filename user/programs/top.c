/* top - a live view of what the machine is doing: how busy each task has
   been over the last second, and memory in use. Any key quits.
   Usage: top [-n count]   (print that many updates as plain text, then stop) */
#include "rdx.h"

#define MAX_TASKS 256

static proc_info now[MAX_TASKS], before[MAX_TASKS];
static int now_count, before_count;
static int interactive;

static u64 earlier_cpu(const proc_info *p) {
    for (int i = 0; i < before_count; i++) {
        if (before[i].tid == p->tid) return before[i].cpu_ms;
    }
    return 0;
}

static int width; /* of the screen */

/* A line, no wider than the live screen; there, blank whatever the previous
   update left further along it. */
static void line(const char *fmt, ...) {
    char text[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (interactive) {
        text[text_fit(text, (i64)strlen(text), width - 1)] = 0;
        printf("%s", text);
        screen_clear_eol();
        printf("\n");
    } else printf("%s\n", text);
}

int main(int argc, char **argv) {
    static const char *states[] = TASK_STATES;
    int rounds = argc > 2 && strcmp(argv[1], "-n") == 0 ? atoi(argv[2]) : -1;
    if (rounds < 0 && !isatty(1)) rounds = 1; /* (into a pipe or a file: once) */
    interactive = rounds < 0;
    sys_info sys;
    u64 before_ms = uptime_ms();
    if (interactive) {
        screen_mirror(0);
        screen_clear();
    }

    /* Round 0 only takes a baseline to measure the first second against. */
    for (int round = 0; rounds < 0 || round <= rounds; round++) {
        now_count = 0;
        while (now_count < MAX_TASKS && proc_list(now_count, &now[now_count]) == 0) now_count++;
        u64 now_ms = uptime_ms();
        u64 elapsed = now_ms > before_ms ? now_ms - before_ms : 1;
        sysinfo(&sys);

        if (round > 0) {
            if (interactive) {
                int rows;
                screen_size(&width, &rows);
                screen_goto(0, 0);
            }
            line("RDX %s   up %llu s   %llu cores   %d tasks", sys.version, sys.uptime_ms / 1000, sys.cpus,
                   now_count);
            line("memory: %llu MiB used of %llu MiB", sys.mem_used >> 20, sys.mem_total >> 20);
            line("");
            line("  PID  TID   CPU%%  STATE     NAME");
            for (int i = 0; i < now_count; i++) {
                const proc_info *p = &now[i];
                u64 tenths = (p->cpu_ms - earlier_cpu(p)) * 1000 / elapsed;
                if (tenths > 1000) tenths = 1000;
                const char *state = states[p->state > 5 ? 4 : p->state];
                line(" %4u %4u  %3llu.%llu  %-8s  %s", p->pid, p->tid, tenths / 10, tenths % 10, state, p->name);
            }
            /* Blank a few lines in case the list just got shorter. */
            for (int i = 0; interactive && i < 4; i++) line("");
            flush();
        }
        memcpy(before, now, sizeof(now));
        before_count = now_count;
        before_ms = now_ms;

        if (rounds >= 0 && round == rounds) break;
        /* Wait a second, leaving at once if a key is pressed. */
        for (int waited = 0; waited < 10; waited++) {
            if (interactive && pollchar() >= 0) {
                screen_clear();
                screen_mirror(1);
                return 0;
            }
            sleep_ms(100);
        }
    }
    return 0;
}
