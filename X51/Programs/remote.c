// remote: lets a computer of the same network that has the key of this one run commands here, as user 0. init
// starts it; without a key in /System/Remote, which ./card.sh puts there, nothing is open. How it is
// kept safe is in Library/Remote.h; the other side is ./remote.sh on the Mac.
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"
#include "../Library/Remote.h"

#define KEY_FILE "/System/Remote"
#define AT_ONCE 6                   // so many wait for somebody, and are served at the same time

static uint8_t key[REMOTE_KEY_BYTES];

static int waitForBytes(int connection, int milliseconds) {
    struct X51PollEntry entry = { connection, X51_POLL_READ, 0 };
    return x51Poll(&entry, 1, milliseconds);
}

static int readKey(void) {
    int file = open(KEY_FILE, O_RDONLY), isRead = file >= 0 && read(file, key, sizeof key) == (int)sizeof key;
    if (file >= 0) close(file);
    return isRead;
}

// A number nobody can guess. If the generator does not answer, it is made of the key and the time, which are only this secret together.
static void makeSecret(uint8_t secret[32], const uint8_t *more, size_t count) {
    struct { uint8_t random[32]; struct X51Clock clock; int process; uint8_t more[32]; } parts;
    memset(&parts, 0, sizeof parts);
    x51Random(parts.random, sizeof parts.random);
    x51ReadClock(&parts.clock);
    parts.process = getpid();
    memcpy(parts.more, more, count < sizeof parts.more ? count : sizeof parts.more);
    authenticate(Hash256, key, sizeof key, &parts, sizeof parts, secret);
}

static int startCommand(const char *command, int *input, int *output) {
    int in[2], out[2];
    if (pipe(in) < 0) return -1;
    if (pipe(out) < 0) { close(in[0]); close(in[1]); return -1; }
    int process = fork();
    if (process == 0) {
        setpgid(0, 0);
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        signal(SIGPIPE, SIG_DFL);
        execve("/System/Programs/sh", (char *[]){ "sh", "-c", (char *)command, NULL }, environ);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (process < 0) { close(in[1]); close(out[0]); return -1; }
    *input = in[1];
    *output = out[0];
    return process;
}

// Runs one command, with what comes over the connection as its input, until it ends or the other side goes.
static void serve(int connection) {
    static RemoteChannel channel;
    static char command[REMOTE_LARGEST + 1];
    uint8_t secret[32], bytes[REMOTE_LARGEST], end[2];
    size_t count;
    int input, output, status = 0, hasEnded = 0, isGone = 0;
    makeSecret(secret, (const uint8_t *)&connection, sizeof connection);
    if (!openChannel(&channel, connection, key, secret, 1) || receiveMessage(&channel, &count) != RemoteCommand) return;
    memcpy(command, channel.message + 4, count);
    command[count] = 0;
    int process = startCommand(command, &input, &output);
    if (process < 0) return;
    while (!isGone) {
        struct X51PollEntry entries[2] = { { output, X51_POLL_READ, 0 }, { connection, X51_POLL_READ, 0 } };
        if (x51Poll(entries, 2, hasEnded ? 0 : 100) < 0) break;
        if (entries[0].ready) {
            int part = (int)read(output, bytes, sizeof bytes);
            if (part > 0) isGone = !sendMessage(&channel, RemoteOutput, bytes, (size_t)part);
            else if (hasEnded) break;
            else { waitpid(process, &status, 0); hasEnded = 1; break; }
        } else if (hasEnded) break;     // others may still have its output, but it is over
        if (entries[1].ready) {
            int kind = receiveMessage(&channel, &count);
            if (kind == RemoteInput && input >= 0) { if (write(input, channel.message + 4, count) < 0) { close(input); input = -1; } }
            else if (kind == RemoteInputEnd) { if (input >= 0) close(input); input = -1; }
            else if (!kind) isGone = 1;
        }
        if (!hasEnded && waitpid(process, &status, WNOHANG) == process) hasEnded = 1;
    }
    if (isGone && !hasEnded) { kill(-process, SIGKILL); return; }
    end[0] = WIFEXITED(status) ? (uint8_t)WEXITSTATUS(status) : 128;
    end[1] = WIFEXITED(status) ? 0 : (uint8_t)WTERMSIG(status);
    sendMessage(&channel, RemoteStatus, end, sizeof end);
    // The other side closes first: whatever it still sends would otherwise break what is on its way to it.
    while (waitForBytes(connection, 3000) > 0 && read(connection, bytes, sizeof bytes) > 0) {}
}

int main(int count, char **arguments) {
    if (count != 2 || strcmp(arguments[1], "start") != 0) { fprintf(stderr, "usage: remote start\n"); return 2; }
    if (!readKey()) return 0;
    signal(SIGPIPE, SIG_IGN);
    for (int number = 1; number < AT_ONCE && fork() != 0; number++) {}     // all of them do the same
    for (;;) {
        int connection = x51OpenConnection(X51ConnectionWaiting, 0, REMOTE_PORT, 0);
        if (connection < 0) { x51Sleep(1000); continue; }     // no address yet, or no longer
        int process = fork();
        if (process == 0) { serve(connection); close(connection); _exit(0); }
        close(connection);
        while (process > 0 && waitpid(-1, NULL, 0) != process) {}
    }
}
