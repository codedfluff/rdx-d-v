/* keys.h - the desktop's keys that can be changed: what they do, which keys
   do it, and the person's own (programs, files or addresses on a key).
   Kept in shortcuts.cfg in the home folder, a line for each that is not as
   RDX comes: "Super+Shift+E", a tab, and "@files" (one of KEY_ACTIONS) or a
   command. "none" instead of keys: nothing does that any more. */
#pragma once
#include "rdx.h"

typedef struct { const char *id, *about, *keys; } KeyAction; /* keys: as RDX comes */
extern const KeyAction KEY_ACTIONS[];
extern const int KEY_ACTION_COUNT;

typedef struct { int key, mods; char does[200]; } KeyChoice; /* key 0: none; does: as in the file */
#define KEY_CHOICES 100
#define KEYS_FILE home_path("shortcuts.cfg")
int keys_load(KeyChoice *out);                  /* how many (KEY_CHOICES at most) */
int keys_save(const KeyChoice *all, int count); /* 0, or -1 */

/* A key as MSG_KEY gives it, made the same however it was typed. */
void keys_plain(int *key, int *mods);
const char *keys_name(int key, int mods, char out[60]);  /* "Super+Shift+S"; "" for none */
int keys_read(const char *name, int *key, int *mods);    /* 0, or -1 */
/* Why these cannot be chosen, or NULL: they can. */
const char *keys_refused(int key, int mods);
/* What they do: "@files", a command, "" (nothing any more), or NULL: they are
   none of these. */
const char *keys_do(const KeyChoice *all, int count, int key, int mods);
/* The keys for an action now ("" for none). */
const char *keys_for(const KeyChoice *all, int count, const char *id, char out[60]);
