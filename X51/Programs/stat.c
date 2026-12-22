// stat: everything the volume knows about a file.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "X51.h"

static void showTime(const char *label, uint32_t seconds) {
    char text[64];
    time_t moment = (time_t)seconds;
    strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S", localtime(&moment));
    printf("%12s: %s\n", label, text);
}

int main(int count, char **arguments) {
    static const char *const kinds[] = { "?", "file", "directory", "symbolic link", "device", "pipe", "terminal", "port" };
    int status = 0;
    for (int index = 1; index < count; index++) {
        struct X51FileInformation information;
        int result = x51FileInformation(arguments[index], &information, 0);
        if (result < 0) { fprintf(stderr, "stat: %s: %s\n", arguments[index], strerror(-result)); status = 1; continue; }
        printf("%12s: %s\n%12s: %s\n%12s: %u in %u blocks\n%12s: %u\n%12s: %u\n%12s: %03o, user %u, group %u\n", "Name", arguments[index], "Kind", kinds[information.kind & 7],
               "Bytes", information.size, information.dataBlockCount, "Node", information.node, "Names", information.linkCount, "Permissions",
               information.permissions, information.owner, information.group);
        showTime("Created", information.createdTime);
        showTime("Modified", information.modifiedTime);
        if (information.attributeBytes) printf("%12s: %u bytes\n", "Attributes", information.attributeBytes);
    }
    return status;
}
