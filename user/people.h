/* people.h - the contacts, kept in ~/Contacts.vcf as vCards, which phones
   and mail programs read and write. */
#pragma once
#include "vlines.h"

#define PEOPLE_FILE home_path("Contacts.vcf")
#define PEOPLE_WAYS 4

typedef struct {
    char uid[80], name[100], firm[100], address[240], notes[600], site[160];
    char phone[PEOPLE_WAYS][40], phone_kind[PEOPLE_WAYS][12];   /* kind: "home", "work", "cell", ... */
    char mail[PEOPLE_WAYS][80], mail_kind[PEOPLE_WAYS][12];
    int born_year, born_month, born_date;       /* month 0: not known; year 0: not told */
    /* (as they were read, for as long as nothing here changes them) */
    char name_was[100], name_parts[160], address_was[240], address_parts[300];
    char *other;
} person;

typedef struct { person *list; int count, room; } people;

int people_read(people *p, const char *path);   /* adds those in a file; how many, or -1 */
int people_take(people *p, char *lines);        /* the same from vlines_of, which it frees */
char *people_text(const people *p);             /* as the file has it; to be freed */
int people_save(const people *p, const char *path);
void people_free(people *p);
person *people_add(people *p, const person *one);
void people_remove(people *p, int i);
void people_sort(people *p);
