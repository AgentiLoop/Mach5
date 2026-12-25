#ifndef X51_UNISTD_H
#define X51_UNISTD_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
typedef int pid_t;
typedef int ssize_t;
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
extern char **environ;
ssize_t read(int descriptor, void *memory, size_t byteCount);
ssize_t write(int descriptor, const void *memory, size_t byteCount);
int close(int descriptor);
long lseek(int descriptor, long offset, int origin);
int dup(int descriptor);
int dup2(int descriptor, int wanted);
int pipe(int descriptors[2]);
int ftruncate(int descriptor, long size);
pid_t fork(void);
int execve(const char *path, char *const arguments[], char *const environment[]);
int execvp(const char *name, char *const arguments[]);     // looks along PATH
pid_t getpid(void);
pid_t getppid(void);
int getuid(void);
int getgid(void);
int setuid(int user);
int setpgid(pid_t process, pid_t group);
pid_t getpgrp(void);
int unlink(const char *path);
int rmdir(const char *path);
int link(const char *existing, const char *added);
int symlink(const char *target, const char *path);
ssize_t readlink(const char *path, char *target, size_t capacity);
int chdir(const char *path);
char *getcwd(char *path, size_t capacity);
int chown(const char *path, int owner, int group);
int isatty(int descriptor);
unsigned sleep(unsigned seconds);
int usleep(unsigned microseconds);
void sync(void);
#define _SC_NPROCESSORS_ONLN 1
long sysconf(int what);       // how many processors run programs
void *sbrk(intptr_t difference);
#endif
