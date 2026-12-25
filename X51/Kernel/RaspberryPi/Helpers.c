// Idle processors help one that draws: it offers the bands of a large picture, and whoever comes takes one after
// another, as it does itself. Those who came stay until the list is done, as more may follow, or until there is a thread
// to run. None of this has the kernel: whoever is in the kernel must not wait for a band, whose interrupts need it.
#include "Peripherals.h"

// What a processor that draws has to give away. `lock` is held for a few steps only, and never by interrupts.
typedef struct {
    uint32_t lock;
    int isInList;               // more may come
    BandWork work;
    void *context;
    int next, count;            // the next band nobody has taken, of so many
    uint32_t busyCount;         // others that are at one; they are done with it without the lock
} __attribute__((aligned(64))) Offer;
static Offer offers[PROCESSOR_LIMIT];
static int isHelping[PROCESSOR_LIMIT];

static void lockOffer(Offer *offer) {
    uint32_t taken;
    __asm__ volatile("sevl; 1: wfe; 2: ldaxr %w0, [%1]; cbnz %w0, 1b; stxr %w0, %w2, [%1]; cbnz %w0, 2b" : "=&r"(taken) : "r"(&offer->lock), "r"(1) : "memory");
}
static void unlockOffer(Offer *offer) { __atomic_store_n(&offer->lock, 0, __ATOMIC_RELEASE); }     // which wakes who waits for it

static void tellOthers(void) { __asm__ volatile("dsb ish; sev" ::: "memory"); }

// 0: there was none left.
static int doOneBand(Offer *offer, int isOwn) {
    if (__atomic_load_n(&offer->next, __ATOMIC_RELAXED) >= __atomic_load_n(&offer->count, __ATOMIC_RELAXED)) return 0;
    lockOffer(offer);
    int band = offer->next, isThere = band < offer->count;
    BandWork work = offer->work;
    void *context = offer->context;
    if (isThere) { offer->next = band + 1; if (!isOwn) __atomic_add_fetch(&offer->busyCount, 1, __ATOMIC_RELAXED); }
    unlockOffer(offer);
    if (!isThere) return 0;
    work(context, band);
    if (!isOwn) __atomic_sub_fetch(&offer->busyCount, 1, __ATOMIC_RELEASE);
    return 1;
}

void doBands(BandWork work, void *context, int count) {
    uint32_t own = processorNumber(), busy;
    Offer *offer = &offers[own];
    lockOffer(offer);
    offer->work = work;
    offer->context = context;
    offer->next = 0;
    offer->count = count;
    offer->isInList = 1;
    unlockOffer(offer);
    tellOthers();
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) if (number != own && !__atomic_load_n(&isHelping[number], __ATOMIC_RELAXED) && processorIsIdle(number)) interruptProcessor(number);
    while (doOneBand(offer, 1)) {}
    // What others are still at. Sleeps until one of them writes there.
    __asm__ volatile("sevl; 1: wfe; ldaxr %w0, [%1]; cbnz %w0, 1b" : "=&r"(busy) : "r"(&offer->busyCount) : "memory");
}

void finishBands(void) {
    Offer *offer = &offers[processorNumber()];
    if (!offer->isInList) return;
    __atomic_store_n(&offer->isInList, 0, __ATOMIC_RELEASE);
    tellOthers();
}

static int isHelpWanted(void) {
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) if (__atomic_load_n(&offers[number].isInList, __ATOMIC_ACQUIRE)) return 1;
    return 0;
}

int helpWithDrawing(void) {
    uint32_t own = processorNumber();
    uint64_t busyTicks = 0;
    if (!isHelpWanted()) return 0;
    __asm__ volatile("msr cpacr_el1, %0; isb" :: "r"((uint64_t)FLOATING_POINT_ALLOWED));     // nobody's: it is idle
    __atomic_store_n(&isHelping[own], 1, __ATOMIC_RELAXED);
    leaveKernel();
    while (isHelpWanted() && processorIsIdle(own)) {
        int hasDone = 0;
        uint64_t start = readTimeBase();
        for (uint32_t number = 0; number < PROCESSOR_LIMIT && !hasDone; number++) hasDone = doOneBand(&offers[number], 0);
        if (hasDone) busyTicks += readTimeBase() - start;
        // Whoever offers more or needs it for a thread says so, and what was said since the look above ends this at once.
        if (!hasDone) __asm__ volatile("wfe" ::: "memory");
    }
    enterKernel();
    wasBusyFor(busyTicks);
    __atomic_store_n(&isHelping[own], 0, __ATOMIC_RELAXED);
    __asm__ volatile("msr cpacr_el1, xzr; isb");
    return 1;
}
