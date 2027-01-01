// The first process: has the drivers loaded, gives the console a shell, starts the window server, and takes in
// processes whose parents ended. Where somebody looks at the computer while it starts, it waits a moment before
// all that, and Cmd-S then gives a shell alone, without drivers, network and desktop, until that ends.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "Archive.h"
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

#define SINGLE_USER_KEY 0x13    // control-S, which the kernel's console also makes of Cmd-S

static void takeKeysAtOnce(void) { // not by lines, and without showing them
    struct X51TerminalSettings settings;
    if (x51GetTerminalSettings(0, &settings) < 0) return;
    settings.flags = 0;
    x51SetTerminalSettings(0, &settings);
}
static void takeLines(void) {
    struct X51TerminalSettings settings;
    if (x51GetTerminalSettings(0, &settings) < 0) return;
    settings.flags = X51_TERMINAL_LINES | X51_TERMINAL_ECHO | X51_TERMINAL_SIGNALS;
    x51SetTerminalSettings(0, &settings);
}

// Gives whoever looks so long to read what was said while X51 started, ten dots in that time,
// and to press Cmd-S, which may be held since before. Other keys do nothing. 1: only a shell is wanted.
// A second display that is on its way is waited for, and then has what was said for a while too, before the desktop.
#define SECOND_DISPLAY_LIMIT 8000u      // milliseconds since the first dot
#define SECOND_DISPLAY_SHOWS 2500u      // its panel is lit one or two seconds after it has the picture
static int waitForSingleUser(uint32_t milliseconds) {
    int isWanted = 0, hasSecond = 0;
    uint32_t end = milliseconds;
    say("Starting the desktop. Hold Cmd-S for single-user mode ");
    for (uint32_t start = x51Milliseconds(), dots = 0; !isWanted;) {
        uint32_t waited = x51Milliseconds() - start, next = waited + 100;
        int second = x51ControlDisplay(X51DisplaySecondState, 0);
        if (second == X51SecondShows && !hasSecond) {
            hasSecond = 1;
            if (end < waited + SECOND_DISPLAY_SHOWS) end = waited + SECOND_DISPLAY_SHOWS;
        }
        if (waited >= end && (second != X51SecondComes || hasSecond || waited >= SECOND_DISPLAY_LIMIT)) break;
        if (dots < 10) {
            uint32_t dot = milliseconds / 10 * dots;
            if (waited >= dot) { say("."); dots++; continue; }
            if (dot < next) next = dot;
        }
        if (waited < end && end < next) next = end;
        struct X51PollEntry console = { 0, X51_POLL_READ, 0 };
        char typed[16];
        if (x51Poll(&console, 1, (int)(next - waited)) <= 0) continue;
        ssize_t count = read(0, typed, sizeof typed);
        if (count > 0) isWanted = memchr(typed, SINGLE_USER_KEY, (size_t)count) != NULL; else x51Sleep(10);
    }
    takeLines();
    say(isWanted ? "\nSingle-user mode. Type exit to start the desktop.\n" : "\n");
    return isWanted;
}

// What single-user mode is without. The desktop comes after the drivers, unless one takes too long.
static void startServices(void) {
    int drivers = start("/System/Programs/driver", "driver", "start", 0, 0);
    start("/System/Programs/wifi", "wifi", "start", 0, 0);
    start("/System/Programs/bluetooth", "bluetooth", "start", 0, 0);
    start("/System/Programs/remote", "remote", "start", 0, 0);
    start("/System/Programs/timekeeper", "timekeeper", "start", 0, 0);
    for (uint32_t begun = x51Milliseconds(); drivers > 0 && x51Milliseconds() - begun < 3000 && waitpid(drivers, NULL, WNOHANG) == 0;) x51Sleep(10);
}

static int checksumOfFile(const char *path, uint32_t *checksum) {
    static uint8_t buffer[16384];
    int file = open(path, O_RDONLY);
    if (file < 0) return 0;
    ssize_t count;
    *checksum = 0;
    while ((count = read(file, buffer, sizeof buffer)) > 0) *checksum = archiveChecksum(*checksum, buffer, (size_t)count);
    close(file);
    return count == 0;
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

// Whether everything at `path` is in the archive too, under the name `inner`, with the same bytes.
static int isAllInArchive(const Archive *archive, const char *path, const char *inner) {
    struct X51FileInformation found;
    if (x51FileInformation(path, &found, 0) < 0) return 0;
    if (found.kind == X51KindDirectory) {
        DIR *directory = opendir(path);
        int isAll = directory != NULL;
        for (struct dirent *entry; isAll && (entry = readdir(directory));) {
            char below[X51_LONGEST_PATH], belowInner[X51_LONGEST_PATH];
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
            isAll = snprintf(below, sizeof below, "%s/%s", path, entry->d_name) < (int)sizeof below
                && snprintf(belowInner, sizeof belowInner, "%s/%s", inner, entry->d_name) < (int)sizeof belowInner && isAllInArchive(archive, below, belowInner);
        }
        if (directory) closedir(directory);
        return isAll;
    }
    if (found.kind != X51KindFile) return 0;
    for (int index = 0; index < archive->entryCount; index++) {
        const ArchiveEntry *entry = &archive->entries[index];
        if (strcmp(entry->name, inner) != 0) continue;
        uint32_t checksum;
        return entry->size == found.size && checksumOfFile(path, &checksum) && checksum == entry->checksum;
    }
    return 0;
}

static void removeAll(const char *path) {
    DIR *directory = opendir(path);
    if (!directory) { unlink(path); return; }
    for (struct dirent *entry; (entry = readdir(directory));) {
        char below[X51_LONGEST_PATH];
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") && snprintf(below, sizeof below, "%s/%s", path, entry->d_name) < (int)sizeof below) removeAll(below);
    }
    closedir(directory);
    rmdir(path);
}

// What was copied here before and now comes as an archive would be there twice. A folder in which anything is
// different from the archive stays.
static void removeUnpackedCopies(const char *from, const char *to) {
    DIR *directory = opendir(from);
    if (!directory) return;
    for (struct dirent *entry; (entry = readdir(directory));) {
        char packed[X51_LONGEST_PATH], folder[X51_LONGEST_PATH], name[X51_LONGEST_PATH];
        size_t length = strlen(entry->d_name);
        if (length <= 4 || strcmp(entry->d_name + length - 4, ".zip") != 0) continue;
        snprintf(name, sizeof name, "%.*s", (int)length - 4, entry->d_name);
        if (snprintf(packed, sizeof packed, "%s/%s", to, entry->d_name) >= (int)sizeof packed || snprintf(folder, sizeof folder, "%s/%s", to, name) >= (int)sizeof folder) continue;
        struct X51FileInformation found;
        if (x51FileInformation(folder, &found, 0) < 0 || found.kind != X51KindDirectory) continue;
        int descriptor = open(packed, O_RDONLY);
        if (descriptor < 0) continue;
        Archive archive;
        int isSame = openArchive(&archive, descriptor) == ArchiveIsFine && isAllInArchive(&archive, folder, name);
        closeArchive(&archive);
        close(descriptor);
        if (isSame) removeAll(folder);
    }
    closedir(directory);
}

// The two test games that X51 once came with, and what was written about them.
static void removeTestGames(void) {
    static const struct { const char *path; uint32_t checksum; } files[] = { { "/Home/VCS/LaneCatch.bin", 0xDE2183CB }, { "/Home/VCS/LaneDodge.bin", 0xD218207B }, { "/Home/VCS/README.txt", 0x652A59C0 } };
    for (size_t index = 0; index < sizeof files / sizeof files[0]; index++) {
        uint32_t checksum;
        if (checksumOfFile(files[index].path, &checksum) && checksum == files[index].checksum) unlink(files[index].path);
    }
}

static void prepareCartridges(void) {
    int child = fork();
    if (child == 0) {
        if (setuid(DESKTOP_USER) < 0) _exit(1);
        mkdir("/Home/VCS", 0755);
        mkdir("/Home/Arcade", 0755);
        removeTestGames();
        copyCartridges("/System/Arcade/Roms/VCS", "/Home/VCS");
        copyCartridges("/System/Dcast", "/Home/Dcast");
        copyCartridges("/System/Arcade/Roms", "/Home/Arcade");
        removeUnpackedCopies("/System/Arcade/Roms", "/Home/Arcade");
        _exit(0);
    }
    if (child > 0) while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
}

int main(void) {
    open("/dev/console", O_RDWR);
    dup2(0, 1);
    dup2(0, 2);
    struct X51SystemInformation system;
    struct X51DisplayInformation display;
    int hasDisplay = x51ControlDisplay(X51DisplayGetInformation, (uintptr_t)&display) == 0;
    uint32_t hold = hasDisplay && x51SystemInformation(&system) == 0 ? system.startHoldMilliseconds : 0;
    if (hold) takeKeysAtOnce();         // from here on Cmd-S counts
    prepareCartridges();
    int isSingleUser = hold && waitForSingleUser(hold);
    if (!isSingleUser) startServices();
    int shell = startShell(), windows = hasDisplay && !isSingleUser ? startWindows() : -1;
    for (;;) {
        int status, process = wait(&status);
        if (process == shell) {
            if (isSingleUser) { isSingleUser = 0; startServices(); windows = startWindows(); }
            shell = startShell();
        }
        else if (process == windows) { sleep(1); windows = startWindows(); }
        else if (process < 0) sleep(1);
    }
}
