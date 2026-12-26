/* package.h - programs to install (.rdxapp files), and those installed.

   A .rdxapp file is
       "RDXAPP1\n"      8 bytes
       public key       32 bytes  (Ed25519) of who made it
       signature        64 bytes  of "RDXAPP1\n" and the SHA-512 of the rest
       a tar archive packed with gzip: app.cfg, and the program's files
   app.cfg says what it is, one name=value on a line:
       name=worm                 what it is called by commands (a-z, 0-9, -)
       version=1.2
       title=Worm                what people read
       about=Eat, grow, do not bite yourself
       publisher=Ann
       program=worm.exe          (.exe or .sh; this is what it is without the line,
                                 if there is such a file)
       needs=cards>=1.1 sounds   other packages
       asks=network files        what it uses: shown before it is installed
       service=worm.service      runs in the background (see services.exe)
   and icon.png, help.txt are its picture and its help.

   Installed, it is a folder: /Apps/worm for everybody, ~/Apps/worm for one
   person; Apps/bin (a part of PATH) has a link to each program. In the
   folder .key has who signed it, .files what belongs to it.

   A list of packages (index.rdxidx) is signed the same way, with "RDXIDX1\n"
   in front and plain text behind. */
#pragma once
#include "rdx.h"

#define PACKAGE_MAGIC "RDXAPP1\n"
#define INDEX_MAGIC "RDXIDX1\n"
#define SIGNED_HEAD 104 /* magic, key, signature */

typedef struct {
    char name[33], version[24], title[64], about[200], publisher[64], program[72], needs[256], asks[120], service[72];
    char folder[128];       /* where it is installed */
    unsigned char key[32];  /* who signed it */
    i64 size;               /* of all its files */
    int all;                /* installed for everybody */
} package;

/* What app.cfg says. 0, or -1 with the reason. */
int package_parse(const char *text, package *out, char why[200]);

/* Put the head in front of data (malloc'd), and check one: 0 if the signature is right. */
unsigned char *signed_make(const char *magic, const void *data, size_t len, const unsigned char seed[32], size_t *out_len);
int signed_check(const char *magic, const unsigned char *data, size_t len);

/* The files in a package. */
typedef struct {
    const char *name;
    const unsigned char *data;
    size_t len;
} package_file;
typedef struct {
    package about;
    package_file *files;
    int count;
    unsigned char *store; /* (all of it is in here) */
} package_open_t;
/* Read and check a .rdxapp file; whatever is wrong with it, nothing is done. */
int package_open(const unsigned char *data, size_t len, package_open_t *out, char why[200]);
int package_unpack(const unsigned char *data, size_t len, package_open_t *out, char why[200]); /* (its part after the signature) */
const package_file *package_find(const package_open_t *p, const char *name);
void package_close(package_open_t *p);

/* Those installed: one's own, then everybody's (one's own hides one of the
   same name). The caller frees *out. */
int packages_installed(package **out);
int package_installed(const char *name, package *out); /* 0, or -1 */
/* A file of an installed package, for the program itself: package_path("worm", "levels.txt"). It stays. */
const char *package_path(const char *name, const char *file);

int version_compare(const char *a, const char *b); /* 1.10 is after 1.9 */
/* Takes the next need from the list: "cards>=1.1" -> cards, 1.1 (or ""). 0 at the end. */
int package_need(const char **list, char name[33], char version[24]);
/* A key for people to compare: "3f2a 91bc 04d7 e810" */
void key_brief(const unsigned char key[32], char out[24]);
void to_hex(const unsigned char *data, int len, char *out);
int from_hex(const char *text, unsigned char *out, int len); /* 0, or -1 */
void size_words(i64 bytes, char *out, size_t room); /* "12.3 KB" */
/* The keys one has said yes to (one's own, and the system's). */
int key_trusted(const unsigned char key[32]);
