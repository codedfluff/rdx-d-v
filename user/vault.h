/* vault.h - passwords, kept encrypted in ~/.vault.

   The key comes from a master password (Argon2id, 64 MiB gone over three
   times); the file is one sealed box (ChaCha20-Poly1305), so what is changed
   in it by somebody else is noticed. While it is unlocked, a small program
   ("vaultkeeper") holds the key for this user's programs, so that the master
   password is not needed each time; it forgets it when the screen is locked,
   at log-out, and when nobody asked for a quarter of an hour.

   What this guards against: somebody who has the disk or a copy of the file.
   Not: a bad program that runs as you while it is unlocked. */
#pragma once
#include "rdx.h"

typedef struct {
    char site[128];     /* "example.com", or any name */
    char user[128];
    char password[128];
    char note[256];
    u64 changed;        /* seconds since 1970 */
} secret;

typedef struct {
    secret *list;
    int count;
    unsigned char key[32], salt[16];
    unsigned memory, times;
    const char *path;   /* NULL: ~/.vault (another one for tests) */
} vault;

enum { VAULT_OK = 0, VAULT_NONE = -1 /* there is no file */, VAULT_WRONG = -2 /* not the password, or changed by somebody */, VAULT_FAILED = -3 /* see last_error */ };

int vault_there(const vault *v);
int vault_make(vault *v, const char *master);   /* a new, empty one; only if there is none */
int vault_unlock(vault *v, const char *master);
int vault_again(vault *v);                      /* with the key it has: what is in the file now */
int vault_new_master(vault *v, const char *master);
/* Changes go into the file as it is now, not as it was read. An entry is
   known by site and user. */
int vault_put(vault *v, const secret *s, const char *old_site, const char *old_user); /* old...: which it replaces, or NULL */
int vault_remove(vault *v, const char *site, const char *user);
void vault_close(vault *v);                     /* everything is wiped from this program's memory */

int vault_from_keeper(vault *v);                /* open it with the key the keeper has: VAULT_WRONG if it has none */
void vault_to_keeper(const vault *v);
int vault_unlocked(int used);                   /* has it one? used: and somebody is working with it, so that it stays */
void vault_lock(void);                          /* the keeper forgets it */

enum { MAKE_SIGNS = 1, MAKE_DIGITS = 2, MAKE_CAPITALS = 4, MAKE_CLEAR = 8 /* none that look alike */ };
void password_make(char *out, int len, int how); /* out: len + 1 bytes */
int password_bits(const char *password);        /* how hard to guess, roughly, in bits */
void wipe_out(void *data, size_t len);
