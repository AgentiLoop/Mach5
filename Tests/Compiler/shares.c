// Gives holder.c memory, and gives it up itself.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <X51.h>

int main(void) {
    static char own[200000];
    uint32_t share, address;
    int file = open("/dev/holder", O_RDWR);
    char *memory = x51CreateShare(100000, X51ShareMain, &share);
    const char *wrong[] = { own, memory + 4096, NULL };
    for (int index = 0; index < 3; index++) {
        address = (uint32_t)(uintptr_t)wrong[index];
        if (write(file, &address, 4) != -1 || errno != EFAULT) printf("it took what is no share: %d\n", index);
    }
    strcpy(memory + 99000, "still there\n");
    address = (uint32_t)(uintptr_t)memory;
    printf("held: %d\n", (int)write(file, &address, 4));
    x51UnmapShare(memory);
    memory = x51CreateShare(100000, X51ShareMain, &share);      // it may not be the same
    memset(memory, 'x', 100000);
    return 0;
}
