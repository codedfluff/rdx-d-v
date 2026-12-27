/* accounts.h - who may use this machine. Kept in two files, which only the
   system can change: /etc/accounts (names, for everybody to read) and
   /etc/passwords (hashes, for nobody). Without the first there are no
   accounts: then everything runs as the system, as RDX always did. */
#pragma once
#include "rdx.h"

#define ACCOUNTS_FILE "/etc/accounts"
#define PASSWORDS_FILE "/etc/passwords"
#define NAME_MOST 20
enum { ADMINISTRATOR, STANDARD, GUEST };
#define GROUP_USERS 100
#define GROUP_GUESTS 101
#define ACCOUNT_PICTURES 8

typedef struct {
    char name[NAME_MOST + 1], full[48];
    int user, group, kind, picture;
} account;

/* All of them; the caller frees *out. How many. */
int accounts_read(account **out);
int account_find(const char *name, account *out);  /* 0, or -1 */
int account_of(int user, account *out);
int accounts_write(const account *all, int count);
int account_number(const char *name);              /* by name or number; -1: there is none */
int group_number(const char *name);
const char *account_name(int user, char room[32]); /* "system" for 0; the number if there is none */
const char *group_name(int group, char room[32]);
void account_home(const account *a, char out[64]);

/* For the system only. */
int account_has_password(const char *name);
int account_check(const char *name, const char *password); /* 1 if it is right (or there is none) */
int account_set_password(const char *name, const char *password); /* NULL or "": none. 0, or -1 */

/* The security log, /etc/security.log (for the system only; see the program
   "security"): "2026-12-27 21:03:11 who what" (in UTC). */
#define SECURITY_LOG "/etc/security.log"
void security_note(const char *who, const char *what);

/* A person's picture, size x size. */
void account_picture(canvas *c, int x, int y, int size, int picture);

/* For the system: make a person's home as it is at the beginning (what is
   there stays), or empty it (a guest's, after each visit). 0, or -1. */
int account_make_home(const account *a);
void account_empty_home(const account *a);
/* Give a file, or a folder and all in it, to somebody. */
void tree_give(const char *path, int user, int group);
