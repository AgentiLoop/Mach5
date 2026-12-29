// The first process: has the drivers loaded, gives the console a shell, starts the window server, and takes in
// processes whose parents ended. Where somebody looks at the computer while it starts, it waits a moment
// before the desktop, and any key then keeps the console alone.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
static int waitToBeRead(uint32_t milliseconds) {
    struct X51TerminalSettings usual, keyByKey;
    if (milliseconds == 0 || x51GetTerminalSettings(0, &usual) < 0) return 0;
    keyByKey = usual;
    keyByKey.flags = 0;
    x51SetTerminalSettings(0, &keyByKey);
    int wasPressed = 0;
    say("The desktop starts in a moment; any key keeps the console alone ");
    for (uint32_t waited = 0; waited < milliseconds && !wasPressed; waited += 250) {
        struct X51PollEntry console = { 0, X51_POLL_READ, 0 };
        wasPressed = x51Poll(&console, 1, 250) > 0;
        if (!wasPressed) say(".");
    }
    char typed[16];     // the key is used up, with all it sent
    if (wasPressed) read(0, typed, sizeof typed);
    x51SetTerminalSettings(0, &usual);
    say(wasPressed ? "\nThe console alone; exit starts the desktop.\n" : "\n");
    return wasPressed;
}

static void copyCartridges(const char *from, const char *to) {
    struct X51FileInformation source, target;
    if (x51FileInformation(from, &source, 0) < 0) return;
    int present = x51FileInformation(to, &target, 0) == 0;
    if (source.kind == X51KindDirectory) {
        if (present && target.kind != X51KindDirectory) return;
        if (!present && mkdir(to, 0755) < 0) return;
        DIR *directory = opendir(from);
        if (!directory) return;
        struct dirent *entry;
        while ((entry = readdir(directory))) {
            if (entry->d_name[0] == '.') continue;
            if (strcmp(from, "/System/Arcade/Roms") == 0 && strcmp(entry->d_name, "VCS") == 0) continue;
            char input[X51_LONGEST_PATH], output[X51_LONGEST_PATH];
            int a = snprintf(input, sizeof input, "%s/%s", from, entry->d_name);
            int b = snprintf(output, sizeof output, "%s/%s", to, entry->d_name);
            if (a > 0 && a < (int)sizeof input && b > 0 && b < (int)sizeof output) copyCartridges(input, output);
        }
        closedir(directory);
    } else if (source.kind == X51KindFile && !present) {
        int input = open(from, O_RDONLY);
        if (input < 0) return;
        int output = open(to, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (output < 0) { close(input); return; }
        char buffer[16384];
        ssize_t count;
        int failed = 0;
        while ((count = read(input, buffer, sizeof buffer)) > 0) {
            ssize_t done = 0;
            while (done < count) {
                ssize_t written = write(output, buffer + done, (size_t)(count - done));
                if (written <= 0) { failed = 1; break; }
                done += written;
            }
            if (failed) break;
        }
        if (count < 0) failed = 1;
        close(input);
        if (close(output) < 0) failed = 1;
        if (failed) { unlink(to); fprintf(stderr, "Cannot copy cartridge to %s\n", to); }
    }
}

static void prepareCartridges(void) {
    int child = fork();
    if (child == 0) {
        if (setuid(DESKTOP_USER) < 0) _exit(1);
        mkdir("/Home/VCS", 0755);
        mkdir("/Home/Arcade", 0755);
        copyCartridges("/System/VCS", "/Home/VCS");
        copyCartridges("/System/Arcade/Roms/VCS", "/Home/VCS");
        copyCartridges("/System/Arcade/Roms", "/Home/Arcade");
        _exit(0);
    }
    if (child > 0) while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
}

int main(void) {
    open("/dev/console", O_RDWR);
    dup2(0, 1);
    dup2(0, 2);
    prepareCartridges();
    struct X51DisplayInformation display;
    int hasDisplay = x51ControlDisplay(X51DisplayGetInformation, (uintptr_t)&display) == 0;
    start("/System/Programs/driver", "driver", "start", 0, 0);
    start("/System/Programs/wifi", "wifi", "start", 0, 0);
    start("/System/Programs/remote", "remote", "start", 0, 0);
    start("/System/Programs/timekeeper", "timekeeper", "start", 0, 0);
    struct X51SystemInformation system;
    int isConsoleAlone = hasDisplay && x51SystemInformation(&system) == 0 && waitToBeRead(system.startHoldMilliseconds);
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
