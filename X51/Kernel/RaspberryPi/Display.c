// The display: a frame buffer from the firmware, which has set up the monitor. There is no Prism
// here: the same drawing code the Mach5's runs on the Mac (Sources/Mach5Raster) runs in the kernel.
// Programs draw in memory of their own; what changes of the picture shown is brought to the frame
// buffer at once, in the order of colours that has, and the pointer is put above it on the way.
#include "Peripherals.h"
#include "Mach5Raster.h"
#include "Translation.h"

#define TAG_MEMORY              0x00010005u
#define TAG_ALLOCATE            0x00040001u
#define TAG_GET_SIZE            0x00040003u
#define TAG_GET_PITCH           0x00040008u
#define TAG_SET_SIZE            0x00048003u
#define TAG_SET_BUFFER_SIZE     0x00048004u
#define TAG_SET_DEPTH           0x00048005u
#define TAG_SET_COLOR_ORDER     0x00048006u
#define TAG_SET_ALPHA           0x00048007u
#define COLOR_ORDER_RED_HIGH    0u          // a pixel is the number 0xRRGGBB
#define ALPHA_IGNORED           2u

#define LARGE_PAGE              (2u << 20)
#define FIRMWARE_REACHES        0x3FFFFFFFu // it gives addresses as its own processor has them
#define FIRST_VIDEO_ADDRESS     KERNEL_REACHES
#define SMALLEST_WIDTH          1024u       // of what the desktop needs
#define SMALLEST_HEIGHT         640u
#define LARGEST_WIDTH           4096u
#define USUAL_WIDTH             1280u
#define USUAL_HEIGHT            800u
#define FRAMES_PER_SECOND       60u

typedef struct { int left, top, right, bottom; } Area;

static struct { uint8_t *memory; uint32_t bytesPerRow, bytesPerPixel; int width, height, redIsLow; } glass;    // that is of 32 bits: of 16 red is always high
static uintptr_t videoEnd;          // of the memory pictures are in within the first gigabyte, where it begins at FIRST_VIDEO_ADDRESS
static const uint8_t *volatile picture;     // what is shown, or NULL
static uint32_t pictureBytesPerRow;
static const struct X51PointerImage *pointer;
static int pointerX, pointerY;
static uint32_t rowBuffers[PROCESSOR_LIMIT][LARGEST_WIDTH];     // each processor's own

// The firmware's own, with the glass, is between the two parts.
int videoMemoryPart(uint32_t index, PhysicalAddress *start, PhysicalAddress *end) {
    if (!glass.memory || index > 1) return 0;
    *start = index ? 1u << 30 : FIRST_VIDEO_ADDRESS;
    *end = index ? endOfMoreVideo() : videoEnd;
    return *end > *start;
}

// MARK: - Bringing it to the glass

static Area commonPart(Area a, Area b) {
    return (Area){ a.left > b.left ? a.left : b.left, a.top > b.top ? a.top : b.top, a.right < b.right ? a.right : b.right, a.bottom < b.bottom ? a.bottom : b.bottom };
}
static int isNothing(Area area) { return area.left >= area.right || area.top >= area.bottom; }
static Area wholeGlass(void) { return (Area){ 0, 0, glass.width, glass.height }; }

static Area pointerArea(void) {
    if (!pointer) return (Area){ 0, 0, 0, 0 };
    int left = pointerX - (int)pointer->hotSpotX, top = pointerY - (int)pointer->hotSpotY;
    return (Area){ left, top, left + (int)pointer->size, top + (int)pointer->size };
}

// A pixel as it is in memory, the bytes alpha, red, green, blue, over another of the pointer.
static uint32_t blendPointer(uint32_t over, uint32_t under) {
    uint32_t alpha = over & 255, result = 0;
    if (alpha == 0) return under;
    for (int shift = 8; shift < 32; shift += 8) {
        uint32_t channel = (over >> shift & 255) + (under >> shift & 255) * (255 - alpha) / 255;
        result |= (channel > 255 ? 255 : channel) << shift;
    }
    return result;
}

static void copyRow(uint8_t *to, const uint32_t *from, int count) {
    if (glass.bytesPerPixel == 2) {
        volatile uint16_t *pixels = (volatile uint16_t *)to;
        for (int x = 0; x < count; x++) {
            uint32_t red = from[x] >> 8 & 255, green = from[x] >> 16 & 255, blue = from[x] >> 24;
            pixels[x] = (uint16_t)(red >> 3 << 11 | green >> 2 << 5 | blue >> 3);
        }
        return;
    }
    volatile uint32_t *pixels = (volatile uint32_t *)to;
    if (glass.redIsLow) { for (int x = 0; x < count; x++) pixels[x] = from[x] >> 8; return; }
    int x = 0;
    if ((uintptr_t)to & 4 && count) { pixels[0] = __builtin_bswap32(from[0]); x = 1; }
    for (; x + 2 <= count; x += 2) {        // two at a time: the bytes of each half turned around
        uint64_t both;
        memcpy(&both, from + x, sizeof both);
        __asm__("rev32 %0, %0" : "+r"(both));
        *(volatile uint64_t *)(pixels + x) = both;
    }
    if (x < count) pixels[x] = __builtin_bswap32(from[x]);
}

static void bringRowsToGlass(Area area) { // which are on it
    uint32_t *rowBuffer = rowBuffers[processorNumber()];
    Area covered = commonPart(area, pointerArea());
    int count = area.right - area.left;
    const uint8_t *shown = picture;
    if (!shown) memset(rowBuffer, 0, sizeof rowBuffers[0]);
    for (int y = area.top; y < area.bottom && picture == shown; y++) {      // it only changes when another processor stops X51
        const uint32_t *from = shown ? (const uint32_t *)(shown + (size_t)y * pictureBytesPerRow) + area.left : rowBuffer;
        if (shown && !isNothing(covered) && y >= covered.top && y < covered.bottom) {
            Area whole = pointerArea();
            const uint32_t *image = pointer->pixels + (y - whole.top) * (int)pointer->size;
            memcpy(rowBuffer, from, (size_t)count * 4);
            for (int x = covered.left; x < covered.right; x++) rowBuffer[x - area.left] = blendPointer(image[x - whole.left], rowBuffer[x - area.left]);
            from = rowBuffer;
        }
        copyRow(glass.memory + (size_t)y * glass.bytesPerRow + (size_t)area.left * glass.bytesPerPixel, from, count);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void bringToGlass(Area area) {
    area = commonPart(area, wholeGlass());
    if (glass.memory && !isNothing(area)) bringRowsToGlass(area);
}

// The same without the kernel, and with the help of others if it is much.
#define ROWS_IN_BAND 32
static void bringBandToGlass(void *context, int band) {
    Area area = *(const Area *)context;
    area.top += band * ROWS_IN_BAND;
    if (area.bottom > area.top + ROWS_IN_BAND) area.bottom = area.top + ROWS_IN_BAND;
    bringRowsToGlass(area);
}
static void bringToGlassTogether(Area area) {
    area = commonPart(area, wholeGlass());
    if (!glass.memory || isNothing(area)) return;
    if ((area.right - area.left) * (area.bottom - area.top) < 1 << 17) bringRowsToGlass(area);
    else doBands(bringBandToGlass, &area, (area.bottom - area.top + ROWS_IN_BAND - 1) / ROWS_IN_BAND);
}

// MARK: - Without a picture: the kernel's messages (Messages.c)

void readGlassSize(uint32_t *width, uint32_t *height) { *width = (uint32_t)glass.width; *height = (uint32_t)glass.height; }
void clearGlass(void) {
    picture = NULL;
    pointer = NULL;
    bringToGlass(wholeGlass());
}
void putGrayOnGlass(uint32_t x, uint32_t y, uint8_t gray) {
    uint8_t *place = glass.memory + (size_t)y * glass.bytesPerRow + (size_t)x * glass.bytesPerPixel;
    if (glass.bytesPerPixel == 2) *(volatile uint16_t *)place = (uint16_t)(gray >> 3 << 11 | gray >> 2 << 5 | gray >> 3);
    else *(volatile uint32_t *)place = gray * 0x010101u;
}

void prepareToPanic(void) { if (glass.memory) startMessages(); }

// MARK: - What the kernel asks for

uint32_t readDisplaySizes(struct X51DisplaySizes *sizes) {
    if (!glass.memory) return 0;
    sizes->count = 1;       // the monitor's
    sizes->sizes[0].width = (uint32_t)glass.width;
    sizes->sizes[0].height = (uint32_t)glass.height;
    sizes->sizes[0].scale = glass.width >= 2560 && glass.height >= 1600 ? 2 : 1;
    return 0;
}

void showPicture(uintptr_t address, uint32_t bytesPerRow, uint32_t sizeNumber) {
    (void)sizeNumber;
    stopMessages();
    picture = kernelAddress(address);
    pictureBytesPerRow = bytesPerRow;
    bringToGlass(wholeGlass());
}
void hidePicture(void) {
    picture = NULL;
    bringToGlass(wholeGlass());
}

void showPointer(const struct X51PointerImage *image) {
    Area before = pointerArea();
    pointer = image;
    bringToGlass(before);
    bringToGlass(pointerArea());
}
void hidePointer(void) {
    Area before = pointerArea();
    pointer = NULL;
    bringToGlass(before);
}
void movePointer(uint32_t x, uint32_t y) {
    Area before = pointerArea();
    pointerX = (int)x;
    pointerY = (int)y;
    bringToGlass(before);
    bringToGlass(pointerArea());
}

static uint32_t framesWaitedFor;
uint64_t nextFrameTime(void) {
    uint64_t ticks = timeBaseHertz / FRAMES_PER_SECOND;
    framesWaitedFor++;
    return (readTimeBase() / ticks + 1) * ticks;
}
uint32_t frameCount(void) { return framesWaitedFor; }

// MARK: - Drawing

// The drawing code uses the registers for floating point, which are the running program's.
static void borrowFloatingPoint(void) {
    if (currentThread->usesFloatingPoint) saveFloatingPoint(&currentThread->floatingPoint);
    else __asm__ volatile("msr cpacr_el1, %0; isb" :: "r"((uint64_t)FLOATING_POINT_ALLOWED));
}
static void giveBackFloatingPoint(void) {
    if (currentThread->usesFloatingPoint) loadFloatingPoint(&currentThread->floatingPoint);
    else __asm__ volatile("msr cpacr_el1, xzr; isb");
}

void prismDoBands(PrismBandWork *work, void *context, int count) { doBands(work, context, count); }

// Without the kernel: whoever calls it has seen to it that nobody else uses the surfaces, or changes what is shown if that is one of them.
void runDrawList(const struct X51DrawCommand *list, uint32_t commandCount) {
    uint8_t *memory = kernelAddress(0);
    size_t start = picture ? (size_t)(picture - memory) : 0, length = (size_t)pictureBytesPerRow * (size_t)glass.height;
    Area changed = { LARGEST_WIDTH, LARGEST_WIDTH, 0, 0 };
    borrowFloatingPoint();
    leaveKernel();
    for (; commandCount; commandCount--, list++) {
        PrismCommand command = {
            .operation = list->operation, .destinationAddress = list->destinationShare, .destinationBytesPerRow = list->destinationBytesPerRow,
            .destinationX = list->destinationX, .destinationY = list->destinationY, .destinationWidth = list->destinationWidth, .destinationHeight = list->destinationHeight,
            .sourceAddress = list->sourceShare, .sourceBytesPerRow = list->sourceBytesPerRow,
            .sourceX = list->sourceX, .sourceY = list->sourceY, .sourceWidth = list->sourceWidth, .sourceHeight = list->sourceHeight,
            .firstColor = list->firstColor, .secondColor = list->secondColor, .opacity = list->opacity, .cornerRadius = list->cornerRadius,
            .clipX = list->clipX, .clipY = list->clipY, .clipWidth = list->clipWidth, .clipHeight = list->clipHeight
        };
        size_t firstByte, byteCount;
        if (!prismExecute(memory, endOfMoreVideo(), &command, &firstByte, &byteCount) || byteCount == 0) continue;
        if (!picture || firstByte >= start + length || firstByte + byteCount <= start) continue;
        Area drawn = wholeGlass();
        if (command.destinationAddress == start && command.destinationBytesPerRow == pictureBytesPerRow) {
            drawn = commonPart((Area){ command.destinationX, command.destinationY, command.destinationX + command.destinationWidth, command.destinationY + command.destinationHeight },
                               (Area){ command.clipX, command.clipY, command.clipX + command.clipWidth, command.clipY + command.clipHeight });
        }
        if (drawn.left < changed.left) changed.left = drawn.left;
        if (drawn.top < changed.top) changed.top = drawn.top;
        if (drawn.right > changed.right) changed.right = drawn.right;
        if (drawn.bottom > changed.bottom) changed.bottom = drawn.bottom;
    }
    if (picture) bringToGlassTogether(changed);
    finishBands();
    enterKernel();
    giveBackFloatingPoint();
}

// MARK: - Start

extern uint64_t kernelLevel2Memory[512];    // Start.S: two megabytes an entry, from physical 0

static void mapLargePages(uintptr_t start, uintptr_t end, uint64_t kind) {
    for (uintptr_t address = start & ~(uintptr_t)(LARGE_PAGE - 1); address < end; address += LARGE_PAGE) kernelLevel2Memory[address / LARGE_PAGE] = address | kind;
    __asm__ volatile("dsb ishst; isb" ::: "memory");
}

static int isUsable(uint32_t width, uint32_t height) { return width >= SMALLEST_WIDTH && width <= LARGEST_WIDTH && height >= SMALLEST_HEIGHT && height <= LARGEST_WIDTH; }

void startDisplay(void) {
    uint32_t *message = allocatePage();
    if (!message) panic("no memory for the display");
    uint32_t memory = addTag(message, TAG_MEMORY, 2, 0, 0), size = addTag(message, TAG_GET_SIZE, 2, 0, 0);
    if (askFirmware(message) < 0) { kernelPrint("The firmware does not answer: no display.\n"); goto finished; }
    uintptr_t memoryEnd = (uintptr_t)message[memory] + message[memory + 1];
    uint32_t width = message[size], height = message[size + 1];
    if (!isUsable(width, height)) { width = USUAL_WIDTH; height = USUAL_HEIGHT; }

    memset(message, 0, PAGE_SIZE);
    size = addTag(message, TAG_SET_SIZE, 2, width, height);
    addTag(message, TAG_SET_BUFFER_SIZE, 2, width, height);
    addTag(message, TAG_SET_DEPTH, 1, 32, 0);
    uint32_t order = addTag(message, TAG_SET_COLOR_ORDER, 1, COLOR_ORDER_RED_HIGH, 0);
    addTag(message, TAG_SET_ALPHA, 1, ALPHA_IGNORED, 0);
    uint32_t buffer = addTag(message, TAG_ALLOCATE, 2, 4096, 0), pitch = addTag(message, TAG_GET_PITCH, 1, 0, 0);
    int status = askFirmware(message);
    uintptr_t address = message[buffer] & FIRMWARE_REACHES;
    uint32_t bytesPerRow = message[pitch], byteCount = message[buffer + 1];
    width = message[size]; height = message[size + 1];
    // The rows' length tells how large a pixel really is: the Pi 5's firmware may say 32 bits and give 16.
    uint32_t bytesPerPixel = bytesPerRow >= width * 4 ? 4 : 2;
    if (status < 0 || !isUsable(width, height) || address < FIRST_VIDEO_ADDRESS + LARGE_PAGE || bytesPerRow < width * bytesPerPixel || byteCount < bytesPerRow * height
        || address + byteCount - 1 > FIRMWARE_REACHES) {
        kernelPrint("There is no display: the firmware gave %u x %u at %p, %u bytes a row.\n", (unsigned)width, (unsigned)height, (void *)address, (unsigned)bytesPerRow);
        goto finished;
    }
    videoEnd = (memoryEnd > FIRST_VIDEO_ADDRESS && memoryEnd < address ? memoryEnd : address) & ~(uintptr_t)(LARGE_PAGE - 1);
    mapLargePages(FIRST_VIDEO_ADDRESS, videoEnd, BLOCK_MEMORY);
    mapLargePages(address, address + byteCount, BLOCK_GLASS);
    glass.memory = kernelAddress(address);
    glass.bytesPerRow = bytesPerRow;
    glass.bytesPerPixel = bytesPerPixel;
    glass.width = (int)width;
    glass.height = (int)height;
    glass.redIsLow = message[order] != COLOR_ORDER_RED_HIGH;
    startMessages();
    kernelPrint("Display: %u x %u, %u bits a pixel\n", (unsigned)width, (unsigned)height, (unsigned)bytesPerPixel * 8);
finished:
    releasePage(message);
}
