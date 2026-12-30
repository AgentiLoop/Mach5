// controllers       the game controllers there are, and what they do now
// controllers -w    says so again whenever something changes, until control-C
// controllers -r    their motors run, for a second each: the heavy one, the light one, and both
#include <stdio.h>
#include <string.h>
#include "X51.h"

static void show(int place, const struct X51Controller *one) {
    static const char *const buttons[X51ButtonMore] = { "south", "east", "west", "north", "L1", "R1", "L2", "R2", "select", "start", "L3", "R3", "up", "down", "left", "right", "guide", "touch" };
    static const char *const kinds[] = { "", "pad", "stick", "pointer" };
    printf("%d %-8s %04x:%04x %s\n ", place + 1, one->kind < 4 ? kinds[one->kind] : "?", (unsigned)one->maker, (unsigned)one->model, one->name);
    if (one->kind == X51ControllerPointer || one->turned[0] || one->turned[1] || one->turned[2]) printf(" turned %d %d %d", (int)one->turned[0], (int)one->turned[1], (int)one->turned[2]);
    if (one->kind != X51ControllerPointer) printf(" left %d %d  right %d %d  triggers %d %d", (int)one->axes[0], (int)one->axes[1], (int)one->axes[2], (int)one->axes[3], (int)one->axes[4], (int)one->axes[5]);
    printf("  buttons");
    for (int button = 0; button < 32; button++) if (one->buttons >> button & 1) {
        if (button < X51ButtonMore && one->kind != X51ControllerPointer) printf(" %s", buttons[button]); else printf(" %d", one->kind == X51ControllerPointer ? button + 1 : button - X51ButtonMore + 1);
    }
    printf("\n");
}

int main(int count, char **arguments) {
    struct X51Controller now[X51_CONTROLLER_LIMIT], before[X51_CONTROLLER_LIMIT];
    if (count == 2 && strcmp(arguments[1], "-r") == 0) {
        for (int turn = 1; turn < 4; turn++) {
            if (x51RumbleController(0, turn & 1 ? 65535 : 0, turn & 2 ? 65535 : 0, 1000) < 0) { fprintf(stderr, "controllers: /dev/controllers cannot be written to\n"); return 1; }
            x51Sleep(1500);
        }
        return 0;
    }
    int watches = count == 2 && strcmp(arguments[1], "-w") == 0, found = 0;
    if (count > 1 && !watches) { fprintf(stderr, "usage: controllers [-w | -r]\n"); return 2; }
    memset(before, 0, sizeof before);
    do {
        if (x51ReadControllers(now, X51_CONTROLLER_LIMIT) < 0) { fprintf(stderr, "controllers: /dev/controllers cannot be read\n"); return 1; }
        for (int place = 0; place < X51_CONTROLLER_LIMIT; place++) {
            if (now[place].kind) { found++; if (!watches || memcmp(&now[place], &before[place], sizeof now[place])) show(place, &now[place]); }
            else if (before[place].kind) printf("%d is gone\n", place + 1);
        }
        memcpy(before, now, sizeof before);
        fflush(stdout);
        if (watches) x51Sleep(16);
    } while (watches);
    if (!found) printf("There is no game controller.\n");
    return 0;
}
