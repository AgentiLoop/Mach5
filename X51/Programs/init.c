// The first process: gives the console a shell, and takes in processes whose parents ended.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

static int startShell(void) {
    int process = fork();
    if (process != 0) return process;
    setpgid(0, 0);
    x51TakeTerminal(0);
    setenv("HOME", "/Home", 1);
    setenv("PATH", "/System/Programs:/Apps", 1);
    chdir("/Home");
    execve("/System/Programs/sh", (char *[]){ "sh", NULL }, environ);
    perror("/System/Programs/sh");
    _exit(1);
}

int main(void) {
    open("/dev/console", O_RDWR);
    dup2(0, 1);
    dup2(0, 2);
    int shell = startShell();
    for (;;) {
        int status, process = wait(&status);
        if (process == shell) shell = startShell();
        else if (process < 0) sleep(1);
    }
}
