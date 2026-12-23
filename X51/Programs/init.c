// The first process: has the drivers loaded, gives the console a shell, starts the window server, and takes in
// processes whose parents ended.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

#define DESKTOP_USER 100        // SystemVolume.swift gives /Home to them

static int start(const char *path, char *name, char *argument, int user, int takesConsole) {
    int process = fork();
    if (process != 0) return process;
    setpgid(0, 0);
    if (takesConsole) x51TakeTerminal(0);
    setenv("HOME", "/Home", 1);
    setenv("PATH", "/System/Programs:/Apps", 1);
    chdir("/Home");
    if (user) setuid(user);
    execve(path, (char *[]){ name, argument, NULL }, environ);
    perror(path);
    _exit(1);
}

static int startShell(void) { return start("/System/Programs/sh", "sh", NULL, 0, 1); }
static int startWindows(void) { return start("/System/Programs/windowserver", "windowserver", NULL, DESKTOP_USER, 0); }

int main(void) {
    open("/dev/console", O_RDWR);
    dup2(0, 1);
    dup2(0, 2);
    struct X51DisplayInformation display;
    int hasDisplay = x51ControlDisplay(X51DisplayGetInformation, (uintptr_t)&display) == 0;
    start("/System/Programs/driver", "driver", "start", 0, 0);
    int shell = startShell(), windows = hasDisplay ? startWindows() : -1;
    for (;;) {
        int status, process = wait(&status);
        if (process == shell) shell = startShell();
        else if (process == windows) { sleep(1); windows = startWindows(); }
        else if (process < 0) sleep(1);
    }
}
