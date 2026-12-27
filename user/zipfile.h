/* zipfile.h - zip archives in memory: what .xlsx and .docx files are. (The
   commands zip and unzip work with files.) */
#pragma once
#include "rdx.h"

/* Is there an archive in these bytes, and how many files does it have? -1: none. */
int zip_count(const unsigned char *zip, size_t len);
/* The name of file i (room for 256 bytes). 0, or -1. */
int zip_name(const unsigned char *zip, size_t len, int i, char name[256]);
/* A file out of it, by its name (upper and lower case are the same): malloc'd,
   a 0 after it; NULL: it is not there, is damaged or longer than `most`
   (0: 256 MB). */
unsigned char *zip_get(const unsigned char *zip, size_t len, const char *name, size_t *size, size_t most);

/* Making one. */
typedef struct { unsigned char *data; size_t len, room; unsigned char *list; size_t list_len, list_room; int count, failed; } ZipOut;
void zip_put(ZipOut *z, const char *name, const void *data, size_t len); /* begin with all zeros */
/* The whole archive (malloc'd), or NULL: no memory. z is empty afterwards. */
unsigned char *zip_done(ZipOut *z, size_t *len);
