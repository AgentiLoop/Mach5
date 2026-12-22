// windows: the open windows, back to front: number, group, position, size and title. An
// asterisk marks the one keys go to; windows snapped together have the same group.
// windows -m: the menus in sight instead.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "WindowProtocol.h"
#include "X51.h"

int main(int count, char **arguments) {
    int server = x51ConnectPort(WINDOW_PORT);
    struct WindowMessage message = { .kind = WindowList, .value = count > 1 && strcmp(arguments[1], "-m") == 0 };
    if (server < 0) { fprintf(stderr, "windows: %s\n", strerror(-server)); return 1; }
    write(server, &message, sizeof message);
    while (read(server, &message, sizeof message) == sizeof message && message.window) {
        printf("%c %3u %3u  %5d,%-5d %4dx%-4d  %s\n", message.detail ? '*' : ' ', message.window, message.value, (int)message.x, (int)message.y,
               (int)message.width, (int)message.height, message.text);
    }
    return 0;
}
