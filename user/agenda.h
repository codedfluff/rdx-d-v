/* agenda.h - the calendar: what happens when, kept in ~/Calendar.ics as
   iCalendar, which other calendars read and write. Times are those of the
   clock on the wall; one in UTC is taken over in the time zone set here. */
#pragma once
#include "vlines.h"
#include "worldtime.h"

#define AGENDA_FILE home_path("Calendar.ics")
#define NO_REMINDER -100000
enum { ONCE, DAILY, WEEKLY, MONTHLY, YEARLY, REPEATS };

typedef struct {
    char uid[80], title[120], place[100], notes[600];
    i64 day;                    /* the (first) day, since 1970-01-01 */
    int minute, length;         /* when it begins, and for how many minutes */
    int all_day;                /* (length is whole days then) */
    int repeat, every;          /* every 2: every second week, and so on */
    unsigned days;              /* WEEKLY: bit 0 Monday to 6 (0: the day's own) */
    int nth;                    /* MONTHLY: the nth such weekday (-1 the last), 0: the date */
    i64 until;                  /* the last day it may begin, 0: for ever */
    int remind;                 /* minutes before (negative: after) it begins, or NO_REMINDER */
    int color;                  /* 0 to AGENDA_COLORS - 1 */
    int birthday;               /* comes from the contacts: not kept here */
    i64 *not_on;                /* days it is left out */
    int not_count;
    char rule[160];             /* the rule as it was read ("" once changed here) */
    char *other;                /* lines that mean nothing here, kept */
    char *alarms;               /* reminders beside the one above, kept as they are */
} agenda_event;

typedef struct {
    agenda_event *events;
    int count, room;
    char *other;                /* parts of the file that are not events */
} agenda;

/* Add what is in a file. How many events, or -1. (Same uid: it takes the place of the old one.) */
int agenda_read(agenda *a, const char *path);
int agenda_take(agenda *a, char *lines);     /* the same from vlines_of, which it frees */
char *agenda_text(const agenda *a);         /* as the file has it; to be freed */
int agenda_save(const agenda *a, const char *path); /* 0, or -1 */
void agenda_free(agenda *a);
agenda_event *agenda_add(agenda *a, const agenda_event *e); /* a copy of it, with a uid if it has none */
void agenda_remove(agenda *a, int i);
void agenda_leave_out(agenda_event *e, i64 day); /* not on this day */
void agenda_birthdays(agenda *a);               /* those of the contacts, too */

int agenda_begins(const agenda_event *e, i64 day);  /* does it begin on this day? */
/* Is it (still) on? Gives the day it began, or -1. */
i64 agenda_on(const agenda_event *e, i64 day);
/* What there is on a day, by time: numbers of events. How many. */
int agenda_day(const agenda *a, i64 day, int *which, int max);
/* Reminders after `from` and up to `to` (minutes since 1970, wall clock). */
void agenda_due(const agenda *a, i64 from, i64 to, void (*each)(const agenda_event *e, i64 day, void *arg), void *arg);
i64 agenda_now(void);                           /* the minute it is */
/* "09:30-10:15", "All day" */
void agenda_when(const agenda_event *e, char *out, int max);
/* "every second week on Mon, Wed until 3 May 2027", or "" */
void agenda_repeats(const agenda_event *e, char *out, int max);

#define AGENDA_COLORS 6
unsigned agenda_color(int color);
extern const char *const MONTH_NAMES[12], *const WEEKDAY_NAMES[7];
