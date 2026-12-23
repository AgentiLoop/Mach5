#ifndef X51_STRING_H
#define X51_STRING_H
#include <stddef.h>
void *memcpy(void *destination, const void *source, size_t count);
void *memmove(void *destination, const void *source, size_t count);
void *memset(void *destination, int value, size_t count);
int memcmp(const void *left, const void *right, size_t count);
void *memchr(const void *memory, int value, size_t count);
size_t strlen(const char *text);
size_t strnlen(const char *text, size_t limit);
int strcmp(const char *left, const char *right);
int strncmp(const char *left, const char *right, size_t limit);
int strcasecmp(const char *left, const char *right);
int strncasecmp(const char *left, const char *right, size_t count);
char *strcpy(char *destination, const char *source);
char *strncpy(char *destination, const char *source, size_t limit);
char *strcat(char *destination, const char *source);
size_t strlcpy(char *destination, const char *source, size_t capacity);
size_t strlcat(char *destination, const char *source, size_t capacity);
char *strchr(const char *text, int character);
char *strrchr(const char *text, int character);
char *strstr(const char *text, const char *wanted);
size_t strspn(const char *text, const char *accepted);
size_t strcspn(const char *text, const char *rejected);
char *strpbrk(const char *text, const char *wanted);
char *strdup(const char *text);
char *strndup(const char *text, size_t limit);
char *strerror(int error);
#ifdef __clang__    // which writes out short copies where they are, but only if it is asked by these names
#define memcpy(destination, source, count) __builtin_memcpy(destination, source, count)
#define memmove(destination, source, count) __builtin_memmove(destination, source, count)
#define memset(destination, value, count) __builtin_memset(destination, value, count)
#define memcmp(left, right, count) __builtin_memcmp(left, right, count)
#define strlen(text) __builtin_strlen(text)
#endif
#endif
