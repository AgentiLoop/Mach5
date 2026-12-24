// The Mac's side of Programs/remote.c: runs a command on a computer with X51 in this network, and ends as it did.
//   remote KEYFILE ADDRESS PORT SECONDS HASINPUT COMMAND
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include "../Library/Remote.h"

static int waitForBytes(int connection, int milliseconds) {
    struct pollfd entry = { connection, POLLIN, 0 };
    return poll(&entry, 1, milliseconds);
}

static int fail(const char *text) { fprintf(stderr, "remote: %s\n", text); return 125; }

static int connectTo(const char *address, int port) {
    struct sockaddr_in place = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    int connection = socket(AF_INET, SOCK_STREAM, 0), error = 0;
    socklen_t length = sizeof error;
    if (connection < 0 || inet_pton(AF_INET, address, &place.sin_addr) != 1) return -1;
    fcntl(connection, F_SETFL, O_NONBLOCK);
    struct pollfd entry = { connection, POLLOUT, 0 };
    if (connect(connection, (struct sockaddr *)&place, sizeof place) < 0 && (errno != EINPROGRESS || poll(&entry, 1, 4000) <= 0 || getsockopt(connection, SOL_SOCKET, SO_ERROR, &error, &length) < 0 || error)) { close(connection); return -1; }
    fcntl(connection, F_SETFL, 0);
    return connection;
}

int main(int count, char **arguments) {
    static RemoteChannel channel;
    uint8_t key[REMOTE_KEY_BYTES], secret[32], bytes[REMOTE_LARGEST];
    if (count != 7) return fail("use ./remote.sh");
    int file = open(arguments[1], O_RDONLY), hasInput = atoi(arguments[5]);
    if (file < 0 || read(file, key, sizeof key) != sizeof key) return fail("there is no key; ./card.sh makes one");
    signal(SIGPIPE, SIG_IGN);
    int connection = -1, isOpen = 0;
    for (int tries = 0; tries < 4 && !isOpen; tries++) {        // nothing has been asked for yet, so it may be tried again
        if (tries) usleep(300000);
        if (connection >= 0) close(connection);
        connection = connectTo(arguments[2], atoi(arguments[3]));
        arc4random_buf(secret, sizeof secret);
        isOpen = connection >= 0 && openChannel(&channel, connection, key, secret, 0);
    }
    if (connection < 0) return fail("it does not answer");
    if (!isOpen) return fail("it has another key, or is something else");
    if (strlen(arguments[6]) > REMOTE_LARGEST) return fail("the command is too long");
    if (!sendMessage(&channel, RemoteCommand, arguments[6], strlen(arguments[6])) || (!hasInput && !sendMessage(&channel, RemoteInputEnd, NULL, 0))) return fail("the connection broke");
    time_t limit = time(NULL) + atoi(arguments[4]);
    for (;;) {
        struct pollfd entries[2] = { { connection, POLLIN, 0 }, { hasInput ? 0 : -1, POLLIN, 0 } };
        time_t now = time(NULL);
        if (now >= limit) { fprintf(stderr, "remote: stopped after %s seconds\n", arguments[4]); return 124; }     // what ends the connection ends the command
        if (poll(entries, 2, (int)(limit - now) * 1000) < 0) continue;
        if (entries[0].revents) {
            size_t length;
            int kind = receiveMessage(&channel, &length);
            if (kind == RemoteOutput) { if (!writeWhole(1, channel.message + 4, length)) return 1; }
            else if (kind == RemoteStatus && length == 2) {
                if (channel.message[5]) fprintf(stderr, "remote: ended by signal %d\n", channel.message[5]);
                return channel.message[4] + channel.message[5];
            } else return fail("the connection broke");
        }
        if (entries[1].revents) {
            ssize_t part = read(0, bytes, sizeof bytes);
            if (part <= 0) hasInput = 0;
            if (!sendMessage(&channel, part > 0 ? RemoteInput : RemoteInputEnd, bytes, part > 0 ? (size_t)part : 0)) return fail("the connection broke");
        }
    }
}
