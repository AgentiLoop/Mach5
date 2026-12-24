// The first process: has the drivers loaded, gives the console a shell, starts the window server, and takes in
// processes whose parents ended. Where somebody looks at the computer while it starts, it waits a moment
// before the desktop, and any key then keeps the console alone. On the Raspberry Pi it is the other way round: it
// counts down to the console alone, and any key brings the desktop.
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

static void say(const char *text) { write(1, text, strlen(text)); }

// Gives whoever looks so long to read what was said while X51 started, a dot for every quarter of a second,
// and to press a key. 1: the console is wanted without the desktop.
static int waitToBeRead(uint32_t milliseconds, int countsDown) {
    struct X51TerminalSettings usual, keyByKey;
    if (milliseconds == 0 || x51GetTerminalSettings(0, &usual) < 0) return 0;
    keyByKey = usual;
    keyByKey.flags = 0;
    x51SetTerminalSettings(0, &keyByKey);
    int wasPressed = 0;
    if (countsDown) for (uint32_t left = milliseconds / 1000;; left--) {
        char line[80];
        struct X51PollEntry console = { 0, X51_POLL_READ, 0 };
        snprintf(line, sizeof line, "\rPress any key for the desktop. The shell starts in %u ", (unsigned)left);
        say(line);
        if (!left || (wasPressed = x51Poll(&console, 1, 1000) > 0)) break;
    } else say("The desktop starts in a moment; any key keeps the console alone ");
    for (uint32_t waited = 0; !countsDown && waited < milliseconds && !wasPressed; waited += 250) {
        struct X51PollEntry console = { 0, X51_POLL_READ, 0 };
        wasPressed = x51Poll(&console, 1, 250) > 0;
        if (!wasPressed) say(".");
    }
    char typed[16];     // the key is used up, with all it sent
    if (wasPressed) read(0, typed, sizeof typed);
    x51SetTerminalSettings(0, &usual);
    int isConsoleAlone = wasPressed != countsDown;
    say(isConsoleAlone ? "\nThe console alone; exit starts the desktop.\n" : "\n");
    return isConsoleAlone;
}

int main(void) {
    open("/dev/console", O_RDWR);
    dup2(0, 1);
    dup2(0, 2);
    struct X51DisplayInformation display;
    int hasDisplay = x51ControlDisplay(X51DisplayGetInformation, (uintptr_t)&display) == 0;
    start("/System/Programs/driver", "driver", "start", 0, 0);
    start("/System/Programs/wifi", "wifi", "start", 0, 0);
    start("/System/Programs/remote", "remote", "start", 0, 0);
    struct X51SystemInformation system;
    int isConsoleAlone = hasDisplay && x51SystemInformation(&system) == 0 && waitToBeRead(system.startHoldMilliseconds, system.holdEndsInConsole != 0);
    int shell = startShell(), windows = hasDisplay && !isConsoleAlone ? startWindows() : -1;
    for (;;) {
        int status, process = wait(&status);
        if (process == shell) {
            if (isConsoleAlone) { isConsoleAlone = 0; windows = startWindows(); }
            shell = startShell();
        }
        else if (process == windows) { sleep(1); windows = startWindows(); }
        else if (process < 0) sleep(1);
    }
}
