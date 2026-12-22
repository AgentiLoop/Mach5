#ifndef X51_STDIO_H
#define X51_STDIO_H
#include <stdarg.h>
#include <stddef.h>
#define EOF (-1)
#define BUFSIZ 4096
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
typedef struct X51Stream FILE;
extern FILE *stdin, *stdout, *stderr;
FILE *fopen(const char *path, const char *mode);
FILE *fdopen(int descriptor, const char *mode);
int fclose(FILE *stream);
int fflush(FILE *stream);
size_t fread(void *memory, size_t size, size_t count, FILE *stream);
size_t fwrite(const void *memory, size_t size, size_t count, FILE *stream);
int fgetc(FILE *stream);
int getchar(void);
int ungetc(int character, FILE *stream);
char *fgets(char *line, int capacity, FILE *stream);
// Reads a line of any length into *line, which it reallocates; the length, or -1 at the end.
long getline(char **line, size_t *capacity, FILE *stream);
int fputc(int character, FILE *stream);
int putchar(int character);
int fputs(const char *text, FILE *stream);
int puts(const char *text);
int fseek(FILE *stream, long offset, int origin);
long ftell(FILE *stream);
int feof(FILE *stream);
int ferror(FILE *stream);
int fileno(FILE *stream);
int printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
int fprintf(FILE *stream, const char *format, ...) __attribute__((format(printf, 2, 3)));
int snprintf(char *text, size_t capacity, const char *format, ...) __attribute__((format(printf, 3, 4)));
int vfprintf(FILE *stream, const char *format, va_list arguments);
int vsnprintf(char *text, size_t capacity, const char *format, va_list arguments);
void perror(const char *what);
int rename(const char *from, const char *to);
int remove(const char *path);
#endif
