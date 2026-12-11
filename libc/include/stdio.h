#ifndef _STDIO_H
#define _STDIO_H

#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h>

#define __printf(a, b) __attribute__((format(printf, a, b)))

int printf(const char *, ...) __printf(1, 2);
int dprintf(int, const char *, ...) __printf(2, 3);
int snprintf(char *, size_t, const char *, ...) __printf(3, 4);
int vdprintf(int, const char *, va_list);
int vsnprintf(char *, size_t, const char *, va_list);
int sprintf(char *, const char *, ...) __printf(2, 3);
int vsprintf(char *, const char *, va_list);
int remove(const char *);
void perror(const char *);
int rename(const char *, const char *);
#define EOF (-1)
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
#define BUFSIZ 4096
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2
typedef struct __file FILE;
extern FILE *const stdin, *const stdout, *const stderr;
FILE *fopen(const char *, const char *);
FILE *fdopen(int, const char *);
int fclose(FILE *);
int fflush(FILE *);
int setvbuf(FILE *, char *, int, size_t);
int fileno(FILE *);
int feof(FILE *);
int ferror(FILE *);
void clearerr(FILE *);
int fgetc(FILE *);
int getc(FILE *);
int getchar(void);
int ungetc(int, FILE *);
char *fgets(char *, int, FILE *);
ssize_t getdelim(char **, size_t *, int, FILE *);
ssize_t getline(char **, size_t *, FILE *);
size_t fread(void *, size_t, size_t, FILE *);
size_t fwrite(const void *, size_t, size_t, FILE *);
int fputc(int, FILE *);
int putc(int, FILE *);
int putchar(int);
int fputs(const char *, FILE *);
int puts(const char *);
int fprintf(FILE *, const char *, ...) __printf(2, 3);
int vfprintf(FILE *, const char *, va_list);
int vprintf(const char *, va_list);
int fseek(FILE *, long, int);
long ftell(FILE *);
void rewind(FILE *);
FILE *freopen(const char *, const char *, FILE *);

#endif
