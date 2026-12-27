/* when.h - times that come again: "daily 7:30", "every 15m", "weekdays 8:00",
   "monday,friday 18:00", "once 2026-12-31 23:59", or the five fields of cron
   ("0,30 8-18 * * mon-fri": minutes, hours, days, months, weekdays). */
#pragma once
#include "rdx.h"

typedef struct {
    u64 minutes;                /* bit 0 to 59 */
    unsigned hours, days, months, weekdays; /* bits 0-23, 1-31, 1-12, 0-6 (0: Sunday) */
    int any_day, any_weekday;   /* if both are said, one of them is enough */
    int every;                  /* or: always after so many seconds */
    i64 once;                   /* or: only then */
} When;

int when_read(const char *text, When *out);  /* 0, or -1: it cannot be understood */
/* The first such time after `after`, both in seconds of the local time
   (local_time()). -1: there is none (in the next ten years). */
i64 when_next(const When *w, i64 after);

/* Tasks at set times: lines "WHEN | COMMAND" in tasks.cfg in somebody's
   home, or in /etc for the system. A line that begins with # is off. */
typedef struct { char when[80], command[400]; int off; unsigned id; } Task; /* id: the same as long as the line is */
int tasks_read(const char *path, Task **out);   /* how many; the caller frees *out */
#define TASKS_FILE "/etc/tasks.cfg"
#define TASKS_LAST "/etc/tasks.last"            /* when the service last looked */
