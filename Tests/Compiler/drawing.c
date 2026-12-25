// Several programs draw at the same time, and others use the kernel meanwhile: every picture is as if they took
// turns, nobody sees half of a list, and nothing is drawn in memory that belongs to somebody else by now.
// Says "all right" at the end.
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

#define WIDTH 1024
#define HEIGHT 768
#define ROW (WIDTH * 4)
static int failures;
static void check(int isRight, const char *what) { if (!isRight) { failures++; printf("WRONG: %s\n", what); } }

static struct X51DrawCommand commandOf(uint32_t operation, uint32_t to, int x, int y, int width, int height, uint32_t color) {
    struct X51DrawCommand command;
    memset(&command, 0, sizeof command);
    command.operation = operation;
    command.destinationShare = to; command.destinationBytesPerRow = ROW;
    command.destinationX = (int16_t)x; command.destinationY = (int16_t)y; command.destinationWidth = (int16_t)width; command.destinationHeight = (int16_t)height;
    command.clipWidth = WIDTH; command.clipHeight = HEIGHT;
    command.firstColor = color; command.secondColor = 0xFF204080;
    command.opacity = 255;
    return command;
}
static struct X51DrawCommand withSource(struct X51DrawCommand command, uint32_t from, int width, int height) {
    command.sourceShare = from; command.sourceBytesPerRow = ROW; command.sourceWidth = (int16_t)width; command.sourceHeight = (int16_t)height;
    return command;
}
static uint32_t sumOf(const uint32_t *pixels, int count) { uint32_t sum = 2166136261u; for (int index = 0; index < count; index++) sum = (sum ^ pixels[index]) * 16777619u; return sum; }

static uint32_t drawPicture(int turns) { // with all there is, and floating point in the program too
    uint32_t shares[2];
    uint32_t *one = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &shares[0]), *other = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &shares[1]);
    volatile double own = 1.25;
    if (!one || !other) return 0;
    for (int turn = 0; turn < turns; turn++) {
        struct X51DrawCommand list[8] = {
            commandOf(X51DrawGradient, shares[0], 0, 0, WIDTH, HEIGHT, 0xFFE0C090), commandOf(X51DrawFill, shares[0], 40 + turn, 50, 500, 300, 0x80402010),
            commandOf(X51DrawShadow, shares[0], 300, 200, 600, 400, 0xA0000000), withSource(commandOf(X51DrawCopy, shares[1], 0, 0, WIDTH, HEIGHT, 0), shares[0], WIDTH, HEIGHT),
            withSource(commandOf(X51DrawScaleBlend, shares[1], 100, 80, 700, 500, 0), shares[0], 900, 600), withSource(commandOf(X51DrawBlend, shares[0], 60, 70, 800, 600, 0), shares[1], 800, 600),
            commandOf(X51DrawFill, shares[1], 0, 0, 10, 10, 0xFF000000 | (uint32_t)turn), withSource(commandOf(X51DrawCopy, shares[0], 20, 30, 900, 700, 0), shares[0], 900, 700) };
        list[1].cornerRadius = 30; list[2].cornerRadius = 40; list[4].opacity = 200; list[5].opacity = 120; list[5].cornerRadius = 20;
        if (x51Draw(list, 8) < 0) return 0;
        own = own * 1.5 - 0.25;
    }
    double expected = 1.25;
    for (int turn = 0; turn < turns; turn++) expected = expected * 1.5 - 0.25;
    uint32_t sum = own == expected ? sumOf(one, WIDTH * HEIGHT) ^ sumOf(other, WIDTH * HEIGHT) * 3 : 0;
    x51UnmapShare(one); x51UnmapShare(other);
    return sum;
}

static void waitForAll(int count, const char *what) { for (int index = 0; index < count; index++) { int status = -1; wait(&status); check(status == 0, what); } }

static void waitForAllEnded(int count) { while (count--) wait(NULL); }

// One program's list first makes the picture black and then of one color; another copies it all the time.
static void drawWholeLists(void) {
    uint32_t share, copy;
    uint32_t *picture = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &share), *seen = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &copy);
    int writer = fork();
    if (writer == 0) for (uint32_t turn = 1;; turn++) {
        struct X51DrawCommand list[4];
        for (int part = 0; part < 4; part++) list[part] = commandOf(X51DrawFill, share, 0, part ? 256 * (part - 1) : 0, WIDTH, part ? 256 : HEIGHT, part ? 0xFF000000 | turn * 0x10305 : 0xFF000000);
        x51Draw(list, 4);
    }
    int different = 0, isMixed = 0;
    uint32_t last = 0, longest = 0;
    x51Sleep(20);
    for (int turn = 0; turn < 100; turn++) {
        struct X51DrawCommand command = withSource(commandOf(X51DrawCopy, copy, 0, 0, WIDTH, HEIGHT, 0), share, WIDTH, HEIGHT);
        uint32_t start = x51Milliseconds();
        x51Draw(&command, 1);
        uint32_t took = x51Milliseconds() - start;
        if (took > longest) longest = took;
        for (int index = 0; index < WIDTH * HEIGHT; index += 509) isMixed |= seen[index] != seen[0];
        different += seen[0] != last;
        last = seen[0];
    }
    kill(writer, 9);
    wait(NULL);
    printf("copies: %d different, longest wait %u ms\n", different, longest);
    check(!isMixed, "half of a list was seen");
    check(different > 1, "the picture never changed");
    check(longest < 1500, "whoever draws all the time leaves nothing to others");
    x51UnmapShare(picture); x51UnmapShare(seen);
}

static uint32_t doomed;
static void *drawLong(void *unused) {
    (void)unused;
    static struct X51DrawCommand list[16];
    for (int index = 0; index < 16; index++) { list[index] = commandOf(X51DrawFill, doomed, 0, 0, WIDTH, HEIGHT, 0x80FFFFFF); list[index].cornerRadius = 300; }
    return (void *)(intptr_t)x51Draw(list, 16);
}

// Three take from it all the time, one after another begins before the last is done; somebody wants to draw in it.
static void drawAmongReaders(void) {
    uint32_t share, copy;
    uint32_t *picture = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &share), *own;
    int readers[3];
    for (int index = 0; index < 3; index++) if ((readers[index] = fork()) == 0) {
        own = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &copy);
        (void)own;
        for (;;) { struct X51DrawCommand command = withSource(commandOf(X51DrawBlend, copy, 0, 0, WIDTH, HEIGHT, 0), share, WIDTH, HEIGHT); command.opacity = 100; x51Draw(&command, 1); }
    }
    x51Sleep(20);
    uint32_t longest = 0;
    for (int turn = 0; turn < 60; turn++) {
        struct X51DrawCommand command = commandOf(X51DrawFill, share, 0, 0, WIDTH, HEIGHT, 0xFF000000 | (uint32_t)turn);
        uint32_t start = x51Milliseconds();
        x51Draw(&command, 1);
        uint32_t took = x51Milliseconds() - start;
        if (took > longest) longest = took;
    }
    for (int index = 0; index < 3; index++) kill(readers[index], 9);
    waitForAllEnded(3);
    printf("among readers: longest wait %u ms\n", longest);
    check(longest < 1500, "those who take from a share leave it to nobody");
    x51UnmapShare(picture);
}

// Clocks, pipes and the card go on while everybody draws: their interrupts come to processors that draw.
static void drawAmongInterrupts(void) {
    int painters[3], there[2], back[2];
    for (int index = 0; index < 3; index++) if ((painters[index] = fork()) == 0) { x51CreateShare(ROW * HEIGHT, X51ShareVideo, &doomed); for (;;) drawLong(NULL); }
    pipe(there); pipe(back);
    if (fork() == 0) { char letter; close(there[1]); while (read(there[0], &letter, 1) == 1) { x51Sleep(1); write(back[1], &letter, 1); } _exit(0); }
    for (int which = 0; which < 6; which++) if (fork() == 0) { for (int turn = 0; turn < 300; turn++) x51Sleep(1 + (uint32_t)(turn + which) % 3); _exit(0); }
    if (fork() == 0) {
        static char text[60000], again[60000];
        for (int turn = 0; turn < 12; turn++) {
            memset(text, 'a' + turn, sizeof text);
            FILE *file = fopen("/Home/drawn", "w");
            if (!file || fwrite(text, 1, sizeof text, file) != sizeof text || fclose(file)) _exit(1);
            sync();
            file = fopen("/Home/drawn", "r");
            if (!file || fread(again, 1, sizeof again, file) != sizeof again || memcmp(text, again, sizeof text)) _exit(2);
            fclose(file);
        }
        unlink("/Home/drawn");
        _exit(0);
    }
    for (int turn = 0; turn < 300; turn++) { char letter = (char)turn, other = 0; write(there[1], &letter, 1); if (read(back[0], &other, 1) != 1 || other != letter) { check(0, "a letter came back wrong"); break; } }
    close(there[1]);
    waitForAll(8, "sleeping, pipes or files beside drawing");
    for (int index = 0; index < 3; index++) kill(painters[index], 9);
    waitForAllEnded(3);
}

static void drawInWhatGoes(void) { // the thread's list goes on, but not in the memory somebody has got since
    for (int turn = 0; turn < 10; turn++) {
        pthread_t thread;
        uint32_t next;
        void *result;
        uint32_t *old = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &doomed);
        pthread_create(&thread, NULL, drawLong, NULL);
        x51Sleep(turn % 5 + 1);
        x51UnmapShare(old);
        uint32_t *fresh = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &next), any = 0;
        x51Sleep(5);
        for (int index = 0; index < WIDTH * HEIGHT; index++) any |= fresh[index];
        pthread_join(thread, &result);
        for (int index = 0; index < WIDTH * HEIGHT; index++) any |= fresh[index];
        check(!any, "something was drawn in a new share");
        x51UnmapShare(fresh);
    }
}

static int makeShares(uint32_t color) { // each is empty at first and nobody else's
    for (int turn = 0; turn < 40; turn++) {
        uint32_t share, any = 0;
        uint32_t *memory = x51CreateShare(ROW * 256, X51ShareVideo, &share);
        if (!memory) return 1;
        for (int index = 0; index < WIDTH * 256; index += 61) any |= memory[index];
        if (any) return 2;
        for (int index = 0; index < WIDTH * 256; index += 61) memory[index] = color;
        for (int index = 0; index < WIDTH * 256; index += 61) if (memory[index] != color) return 3;
        x51UnmapShare(memory);
    }
    return 0;
}

// So that none of the other processors helps.
static int busy[8];
static void keepOthersBusy(int processors) {
    for (int index = 0; index < processors - 1; index++) if ((busy[index] = fork()) == 0) for (;;) { static volatile int turns; turns++; }
    x51Sleep(50);
}
static void letOthersGo(int processors) {
    for (int index = 0; index < processors - 1; index++) kill(busy[index], 9);
    waitForAllEnded(processors - 1);
}

static uint32_t busyTogether(void) { // milliseconds of all processors
    uint32_t each[8], sum = 0;
    int count = x51ListProcessors(each, 8);
    for (int index = 0; index < count; index++) sum += each[index];
    return sum;
}

// Every kind of command, large, whole and cut off and with its surfaces overlapping; the same whether others help or not.
static uint32_t drawLarge(uint32_t to, const uint32_t *pixels, uint32_t from, uint32_t *took) {
    struct X51DrawCommand list[40];
    uint32_t sum = 0;
    *took = 0;
    for (int turn = 0; turn < 4; turn++) {
        int count = 0;
        for (int kind = X51DrawFill; kind <= X51DrawShadow; kind++) for (int cut = 0; cut < 2; cut++) {
            struct X51DrawCommand command = commandOf((uint32_t)kind, to, cut ? -37 - turn : 0, cut ? -21 : 0, WIDTH, HEIGHT, 0x80604020 + (uint32_t)(turn * 0x050301));
            if (kind != X51DrawFill && kind != X51DrawGradient && kind != X51DrawShadow) command = withSource(command, from, kind == X51DrawScaleBlend ? 700 + turn : WIDTH, kind == X51DrawScaleBlend ? 501 : HEIGHT);
            command.opacity = kind == X51DrawCopy ? 255 : 90;
            command.cornerRadius = kind == X51DrawShadow ? 60 : cut ? 45 : 0;
            if (cut) { command.clipX = 33; command.clipY = 17; command.clipWidth = 901; command.clipHeight = 643; }
            list[count++] = command;
        }
        list[count++] = withSource(commandOf(X51DrawCopy, to, 0, 40, WIDTH, HEIGHT - 40, 0), to, WIDTH, HEIGHT - 40);
        list[count++] = withSource(commandOf(X51DrawBlend, to, 3, 0, WIDTH - 3, HEIGHT - 9, 0), to, WIDTH - 3, HEIGHT - 9);
        uint32_t start = x51Milliseconds();
        if (x51Draw(list, (uint32_t)count) < 0) return 0;
        *took += x51Milliseconds() - start;
        sum = sum * 31 + sumOf(pixels, WIDTH * HEIGHT);
    }
    return sum;
}

static void drawWithHelp(int processors) {
    uint32_t to, from, idle, alone, seed = 1, sums[2];
    uint32_t *pixels = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &to), *source = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &from);
    for (int index = 0; index < WIDTH * HEIGHT; index++) { seed = seed * 1664525u + 1013904223u; uint32_t part = seed >> 24; source[index] = part | part << 8 | part << 16 | part << 24; }
    memset(pixels, 0x55, ROW * HEIGHT);
    x51Sleep(50);
    uint32_t before = busyTogether(), begin = x51Milliseconds();
    sums[0] = drawLarge(to, pixels, from, &idle);
    before = busyTogether() - before; begin = x51Milliseconds() - begin;
    keepOthersBusy(processors);
    memset(pixels, 0x55, ROW * HEIGHT);
    sums[1] = drawLarge(to, pixels, from, &alone);
    printf("large %08x, others idle: %u ms, others busy: %u ms\n", sums[0], idle, alone);
    check(sums[0] && sums[0] == sums[1], "it is another picture when others help");
    check(processors < 3 || before > begin * 3 / 2, "the time others help is not counted");
    check(processors < 3 || idle < alone * 3 / 4, "idle processors do not help");
    letOthersGo(processors);
    x51UnmapShare(pixels); x51UnmapShare(source);
}

// A processor that helps is there for a thread as soon as one wakes, not only when the list is done.
static void wakeAmongHelpers(int processors) {
    int painter = fork();
    if (painter == 0) {
        static struct X51DrawCommand list[400];
        x51CreateShare(ROW * HEIGHT, X51ShareVideo, &doomed);
        for (int index = 0; index < 400; index++) { list[index] = commandOf(X51DrawFill, doomed, 0, 0, WIDTH, HEIGHT, 0x80FFFFFF); list[index].cornerRadius = 300; }
        for (;;) x51Draw(list, 400);
    }
    x51Sleep(50);
    uint32_t late = 0, longest = 0;
    for (int turn = 0; turn < 100; turn++) {
        uint32_t start = x51Milliseconds();
        x51Sleep(2);
        uint32_t took = x51Milliseconds() - start;
        if (took > longest) longest = took;
        late += took > 30;
    }
    kill(painter, 9);
    wait(NULL);
    printf("woken beside helpers: longest %u ms, %u late\n", longest, late);
    check(processors == 1 || late < 5, "whoever helps does not come back for a thread");
}

int main(void) {
    int processors = x51ProcessorCount(), pair[2];
    printf("%d processors\n", processors);
    uint32_t wanted = drawPicture(12);
    fflush(stdout);
    printf("picture %08x\n", wanted);
    uint32_t start, one, all;
    for (int tries = 0; tries < 5; tries++) { // the computer all this is emulated on may be busy just then
        fflush(stdout);
        keepOthersBusy(processors);
        start = x51Milliseconds();
        check(wanted != 0 && drawPicture(12) == wanted, "the picture");
        one = x51Milliseconds() - start;
        letOthersGo(processors);
        start = x51Milliseconds();
        for (int index = 0; index < processors; index++) if (fork() == 0) _exit(drawPicture(12) != wanted);
        waitForAll(processors, "a picture drawn beside others");
        all = x51Milliseconds() - start;
        printf("one: %u ms, %d at once: %u ms\n", one, processors, all);
        if (processors < 3 || all < one * (uint32_t)processors * 3 / 4) break;
    }
    check(processors < 3 || all < one * (uint32_t)processors * 3 / 4, "no faster than one after another");

    fflush(stdout);
    drawWithHelp(processors);
    if (processors > 1) wakeAmongHelpers(processors);
    fflush(stdout);

    // How long the kernel lets others wait while somebody draws.
    pipe(pair);
    int painter = fork();
    if (painter == 0) { void *memory = x51CreateShare(ROW * HEIGHT, X51ShareVideo, &doomed); (void)memory; write(pair[1], "r", 1); for (;;) drawLong(NULL); }
    char ready;
    read(pair[0], &ready, 1);
    struct X51Clock before, after;
    uint32_t longest = 0, calls = 0, slow = 0;
    for (start = x51Milliseconds(); x51Milliseconds() - start < 400; calls++) {
        x51ReadUptime(&before); getppid(); x51ReadUptime(&after);
        uint32_t took = (after.uptimeSeconds - before.uptimeSeconds) * 1000000 + after.uptimeMicroseconds - before.uptimeMicroseconds;
        if (took > longest) longest = took;
        slow += took > 2000;
    }
    kill(painter, 9);
    wait(NULL);
    printf("%u calls while somebody draws, the longest %u us, %u longer than 2 ms\n", calls, longest, slow);
    check(processors == 1 || slow * 50 < calls, "the kernel waits for whoever draws");

    fflush(stdout);
    if (processors > 1) { drawWholeLists(); drawAmongReaders(); }
    fflush(stdout);
    drawAmongInterrupts();
    drawInWhatGoes();
    fflush(stdout);
    for (int index = 0; index < 4; index++) if (fork() == 0) _exit(makeShares(0xFF000001u + (uint32_t)index));
    waitForAll(4, "new shares");
    printf(failures ? "%d wrong\n" : "all right\n", failures);
    return failures != 0;
}
