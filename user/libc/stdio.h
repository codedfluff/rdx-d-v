/* RDX: the C library under its usual names, for programs written elsewhere.
   (RDX's own use rdx.h.) What is here works as the C standard says; what is
   not here is missing. The work is done in user/libc.c and user/rdx.c. */
#pragma once
#include <stdarg.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct rdx_file FILE;
typedef long long fpos_t;
extern FILE *const rdx_stdin, *const rdx_stdout, *const rdx_stderr;
#define stdin rdx_stdin
#define stdout rdx_stdout
#define stderr rdx_stderr
#define EOF (-1)
#define BUFSIZ 4096
#define FILENAME_MAX 256
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2
FILE *fopen(const char *path, const char *mode);
FILE *freopen(const char *path, const char *mode, FILE *f);
int fclose(FILE *f);
int fflush(FILE *f);
size_t fread(void *to, size_t size, size_t count, FILE *f);
size_t fwrite(const void *from, size_t size, size_t count, FILE *f);
int fseek(FILE *f, long offset, int from);
long ftell(FILE *f);
int fseeko(FILE *f, long long offset, int from);
long long ftello(FILE *f);
void rewind(FILE *f);
int fgetc(FILE *f);
int getc(FILE *f);
int ungetc(int c, FILE *f);
char *fgets(char *to, int size, FILE *f);
int fputc(int c, FILE *f);
int putc(int c, FILE *f);
int fputs(const char *text, FILE *f);
int feof(FILE *f);
int ferror(FILE *f);
void clearerr(FILE *f);
int fileno(FILE *f);
int setvbuf(FILE *f, char *buffer, int how, size_t size);
void setbuf(FILE *f, char *buffer);
int printf(const char *format, ...);
int fprintf(FILE *f, const char *format, ...);
int sprintf(char *to, const char *format, ...);
int snprintf(char *to, size_t size, const char *format, ...);
int vprintf(const char *format, va_list ap);
int vfprintf(FILE *f, const char *format, va_list ap);
int vsprintf(char *to, const char *format, va_list ap);
int vsnprintf(char *to, size_t size, const char *format, va_list ap);
int sscanf(const char *from, const char *format, ...);
int fscanf(FILE *f, const char *format, ...);
int vsscanf(const char *from, const char *format, va_list ap);
int getchar(void);
int putchar(int c);
int puts(const char *text);
int remove(const char *path);
int rename(const char *from, const char *to);
void perror(const char *text);
#ifdef __cplusplus
}
#endif
