/* RDX: see stdio.h */
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
unsigned sleep(unsigned seconds);
int usleep(unsigned microseconds);
int isatty(int fd);
int getpid(void);
int unlink(const char *path);
int access(const char *path, int mode); /* 0 if it is there */
#ifdef __cplusplus
}
#endif
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
