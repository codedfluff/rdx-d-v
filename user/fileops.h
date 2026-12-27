/* fileops.h - working with whole files and folders: copying, deleting, and
   the Trash. Paths are full ones (starting with /). */
#pragma once
#include "rdx.h"

#define PATH_ROOM 256

/* Copy a file, or a folder and everything in it, to a path where nothing
   is yet. 0, or -1 (see last_error). */
int tree_copy(const char *from, const char *to);
/* Called (if set) after each file it has copied, with its size. */
extern void (*tree_copied)(i64 bytes);
/* Call `each` for everything in a folder; stops at the first that is not 0. */
int folder_each(const char *folder, int (*each)(const char *path, int is_folder, void *arg), void *arg);
/* Make the folders a path is in, as far as they are missing. */
void folders_for(const char *path);
/* Delete a file, or a folder and everything in it, for good. */
int tree_delete(const char *path);
/* How much is in a file or folder: bytes, and files (NULL: not needed). */
i64 tree_size(const char *path, int *files);
/* Make `path` one where nothing is yet: "a.txt" becomes "a (2).txt" and so
   on. path has PATH_ROOM bytes. */
void path_make_free(char *path);
/* Write a file so that the old one stays whole until the new one is there:
   beside it first, then in its place. 0, or -1. */
int file_put(const char *path, const void *data, size_t len);
/* The part of a path after the last slash. */
const char *path_name(const char *path);

/* The Trash is a folder; where its things came from is noted in a file
   inside it, so that they can be put back. */
#define TRASH home_path("Trash")
#define TRASH_NOTES home_path("Trash/.origins")
/* Put something in the Trash; `where` (PATH_ROOM bytes, may be NULL) gets
   where it is now. 0, or -1. */
int trash_put(const char *path, char *where);
/* Take something out again, back to where it was (or beside it if that
   name is taken again); `where` gets the place. */
int trash_restore(const char *path, char *where);
void trash_empty(void);
