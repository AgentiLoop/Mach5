// Exercises the browser's actual picture messages without a window server racing the test.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "Toolkit.h"

static int requests;
static struct X51WebMessage requested;
static ssize_t captureWrite(int descriptor, const void *bytes, size_t length) {
    (void)descriptor;
    if (length == sizeof requested) { memcpy(&requested, bytes, length); requests++; }
    return (ssize_t)length;
}
#define write captureWrite
#define main browserMain
#include "../../X51/Apps/StrataSphere.c"
#undef main
#undef write

#define CHECK(condition) do { if (!(condition)) { printf("browser picture failed at %d: %s\n", __LINE__, #condition); return 1; } } while (0)

int main(void) {
    Window shown = { 0 };
    window = &shown;
    page = 1;
    shown.isOpen = 1;
    shown.width = 640;
    shown.height = 480;
    shown.surface.scale = 1;
    shown.surface.share = 23;
    shown.surface.bytesPerRow = 2560;
    struct X51WebMessage ready = { .kind = X51WebPictureReady };

    hearPage(&ready);
    CHECK(requests == 1 && requested.kind == X51WebTakePicture && requested.share == 23);

    // WindowChanged has been sent, but the server has not copied the share yet.
    requests = 0;
    shown.awaitsShown = 1;
    hearPage(&ready);
    hearPage(&ready);
    CHECK(requests == 0 && isPictureReady);
    shown.awaitsShown = 0;
    takeNext(&shown);
    CHECK(requests == 1 && !isPictureReady);
    takeNext(&shown);
    CHECK(requests == 1);

    // Pixels ready for WindowChanged must also stay intact before it is sent.
    requests = 0;
    shown.isStale = 1;
    arrived = (Rectangle){ 0, TOOLBAR_HEIGHT, 640, 100 };
    hearPage(&ready);
    CHECK(requests == 0 && isPictureReady);
    shown.awaitsShown = 0;
    takeNext(&shown); // an older WindowShown must not release these newer pixels
    CHECK(requests == 0 && isPictureReady);
    arrived = (Rectangle){ 0, 0, 0, 0 };
    shown.isStale = 0;
    takeNext(&shown);
    CHECK(requests == 1 && !isPictureReady);

    // A full redraw must finish before another page picture is requested.
    requests = 0;
    shown.isStale = shown.needsEverything = 1;
    hearPage(&ready);
    CHECK(requests == 0 && isPictureReady);
    takeNext(&shown);
    CHECK(requests == 0 && isPictureReady);
    shown.needsEverything = 0;
    shown.isStale = 0;
    takeNext(&shown);
    CHECK(requests == 1 && !isPictureReady);

    // Toolbar-only animation must not starve the page at either message gate.
    requests = 0;
    for (int turn = 0; turn < 20; turn++) {
        shown.isStale = 1;
        hearPage(&ready);
        CHECK(requests == turn * 2 + 1 && !isPictureReady);
        shown.awaitsShown = 1;
        hearPage(&ready);
        CHECK(requests == turn * 2 + 1 && isPictureReady);
        shown.awaitsShown = 0;
        takeNext(&shown);
        CHECK(requests == turn * 2 + 2 && !isPictureReady);
        takeNext(&shown);
        CHECK(requests == turn * 2 + 2);
    }
    shown.isStale = 0;

    // The existing spare-buffer pipeline can draw while the prior share is shown.
    requests = 0;
    spares[0] = shown.surface;
    spares[0].memory = (void *)1;
    spares[0].width = shown.width;
    spares[0].height = shown.height;
    spares[0].share = 24;
    shown.awaitsShown = 1;
    hearPage(&ready);
    CHECK(requests == 1 && requested.share == 24 && requested.value == 1);
    shown.isStale = 1;
    hearPage(&ready);
    CHECK(requests == 1 && isPictureReady);
    shown.awaitsShown = 0;
    takeNext(&shown);
    CHECK(requests == 2 && !isPictureReady);
    puts("browser picture: single-share ownership, coalescing, pending redraw, spare pipeline OK");
    return 0;
}
