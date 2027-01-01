// The display: a frame buffer from the firmware, which has set up the monitor. There is no Prism
// here: the same drawing code the Mach5's runs on the Mac (Sources/Mach5Raster) runs in the kernel.
// Programs draw in memory of their own; what changes of the picture shown is brought to the frame
// buffer at once, in the order of colours that has, and the pointer is put above it on the way.
//
// The Pi 5's firmware does not change the monitor's size, so Hdmi.c does, to one the monitor says it has. A picture of
// another size is stretched on the way. QEMU's Pi 4 has a glass of any size, and gets that of the picture.
#include "Peripherals.h"
#include "Hdmi.h"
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
#define FIRST_VIDEO_ADDRESS     (MEMORY_START + KERNEL_REACHES)
#define SMALLEST_WIDTH          1024u       // of what the desktop needs
#define SMALLEST_HEIGHT         640u
#ifdef APPLE_SILICON
#define LARGEST_WIDTH           5120u
#else
#define LARGEST_WIDTH           4096u
#endif
#define FINE_WIDTH              2560u       // from here on everything is drawn with twice the detail, unless somebody chooses otherwise
#define FINE_HEIGHT             1600u
#define LONGEST_PICTURE         5120u       // of one monitor: 2560 points with HiDPI, whatever the glass has
#define CHOICE_WIDTH            1920u       // from here on each size is there with HiDPI too, for as many points
#define CHOICE_HEIGHT           1080u
#define USUAL_WIDTH             1280u
#define USUAL_HEIGHT            800u
#define FRAMES_PER_SECOND       60u
#define GLASS_CAN_CHANGE        (RASPBERRY_PI == 4)

typedef struct { int left, top, right, bottom; } Area;

static struct {
    uint8_t *memory; uint32_t bytesPerRow, bytesPerPixel; int width, height, redIsLow;
#ifdef APPLE_SILICON
    int isDeep;                     // ten bits a color
#endif
} glass;    // that is of 32 bits: of 16 red is always high
#ifndef APPLE_SILICON
static uintptr_t videoEnd;          // of the memory pictures are in within the first gigabyte, where it begins at FIRST_VIDEO_ADDRESS
#endif
static const uint8_t *volatile picture;     // what is shown, or NULL
static uint32_t pictureBytesPerRow;
// How a glass shows its picture, or its part of one: its size, also when none is shown, and where on the glass it is. The steps are 65536ths of its pixels.
typedef struct { int width, height; Area area; int isStretched, isWhole, stepX, stepY; } View;
static View first;
static struct X51DisplaySizes displaySizes;
static uint32_t shownSize;         // which of them
static const struct X51PointerImage *pointer;
static int pointerX, pointerY;
#ifdef APPLE_SILICON
// With a second monitor there can be a picture that is wider than one: each monitor shows its part, and `picture` is where the first one's
// begins, in rows that are as long as those of all of it. The second one has a glass of its own, as large as what it shows if it can be given that.
static const uint8_t *widePicture;          // all of it, or NULL: there is only the one
// The parts can be of different sizes: each is made as large as its glass, like a picture that is the only one.
static int wideWidth, wideHeight, wideScale, mainPart;
static Area firstPart, secondPart;
static View second;
static uint8_t *secondGlass;                // stays once it was needed, with room for the largest
static int secondWidth, secondHeight;
static uint32_t secondBytesPerRow;
#endif
static int isFlipping;              // the monitor is sent the picture itself: nothing goes to the glass
static const uint8_t *pictureBefore;        // the other one of the two that take turns then, or NULL
#ifdef APPLE_SILICON
#define LONGEST_PART 7680u          // of a wide picture, in pixels: a monitor's 3840 points, drawn with the detail the other one has
#else
#define LONGEST_PART LONGEST_PICTURE
#endif
typedef struct { uint32_t read[LONGEST_PART], stretched[2][LARGEST_WIDTH], made[LARGEST_WIDTH]; } __attribute__((aligned(8))) RowBuffers;
static RowBuffers rowBuffers[PROCESSOR_LIMIT];     // each processor's own

#ifdef APPLE_SILICON
int videoMemoryPart(uint32_t index, PhysicalAddress *start, PhysicalAddress *end) {
    if (!glass.memory || index) return 0;
    *start = FIRST_VIDEO_ADDRESS;
    *end = endOfMoreVideo();
    return 1;
}
#else
// The firmware's own, with the glass, is between the two parts.
int videoMemoryPart(uint32_t index, PhysicalAddress *start, PhysicalAddress *end) {
    if (!glass.memory || index > 1) return 0;
    *start = index ? 1u << 30 : FIRST_VIDEO_ADDRESS;
    *end = index ? endOfMoreVideo() : videoEnd;
    return *end > *start;
}
#endif

// MARK: - The glass

static int isUsable(uint32_t width, uint32_t height) { return width >= SMALLEST_WIDTH && width <= LARGEST_WIDTH && height >= SMALLEST_HEIGHT && height <= LARGEST_WIDTH; }

#ifndef APPLE_SILICON
extern uint64_t kernelLevel2Memory[512];    // Start.S: two megabytes an entry, from physical 0

static void mapLargePages(uintptr_t start, uintptr_t end, uint64_t kind) {
    for (uintptr_t address = start & ~(uintptr_t)(LARGE_PAGE - 1); address < end; address += LARGE_PAGE) kernelLevel2Memory[address / LARGE_PAGE] = address | kind;
    __asm__ volatile("dsb ishst; isb" ::: "memory");
}

// From the firmware, which may give one of another size. 0, or an error; then what is known of the glass stays.
static int askForGlass(uint32_t width, uint32_t height) {
    uint32_t *message = allocatePage();
    if (!message) return -X51ErrorOutOfMemory;
    uint32_t size = addTag(message, TAG_SET_SIZE, 2, width, height);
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
    if (status < 0 || !isUsable(width, height) || address < FIRST_VIDEO_ADDRESS + LARGE_PAGE || address < videoEnd || bytesPerRow < width * bytesPerPixel || byteCount < bytesPerRow * height
        || address + byteCount - 1 > FIRMWARE_REACHES) {
        kernelPrint("There is no display: the firmware gave %u x %u at %p, %u bytes a row.\n", (unsigned)width, (unsigned)height, (void *)address, (unsigned)bytesPerRow);
        status = -X51ErrorDevice;
    } else {
        mapLargePages(address, address + byteCount, BLOCK_GLASS);
        glass.memory = kernelAddress(address);
        glass.bytesPerRow = bytesPerRow;
        glass.bytesPerPixel = bytesPerPixel;
        glass.width = (int)width;
        glass.height = (int)height;
        glass.redIsLow = message[order] != COLOR_ORDER_RED_HIGH;
    }
    releasePage(message);
    return status;
}

// If it cannot be had the old one comes back, and the picture is stretched to that.
static void changeGlass(uint32_t width, uint32_t height) {
    uint32_t widthBefore = (uint32_t)glass.width, heightBefore = (uint32_t)glass.height;
    if (askForGlass(width, height) < 0) askForGlass(widthBefore, heightBefore);
}
#endif

// What the monitor can be sent, beside what the firmware sends: only known on a Pi 5.
static HdmiMode monitorModes[HDMI_MODE_LIMIT];
static uint32_t monitorModeCount;

#if RASPBERRY_PI == 5
static const HdmiMode *sentMode;    // NULL: still the firmware's
static uint8_t *ownGlass;           // with room for the largest of them

static uint32_t roomForModes(void) {
    uint32_t most = 0;
    for (uint32_t index = 0; index < monitorModeCount; index++) if (monitorModes[index].width * monitorModes[index].height * 4 > most) most = monitorModes[index].width * monitorModes[index].height * 4;
    return (most + LARGE_PAGE - 1) & ~(LARGE_PAGE - 1);
}

// That of the picture, or the next larger one of the monitor's own shape, or the largest.
static const HdmiMode *modeForPicture(uint32_t width, uint32_t height) {
    const HdmiMode *best = NULL, *largest = monitorModes, *own = monitorModes;      // the first is the one the monitor likes best
    for (const HdmiMode *mode = monitorModes; mode < monitorModes + monitorModeCount; mode++) {
        if (mode->width == width && mode->height == height) return mode;
        if (mode->width * mode->height > largest->width * largest->height) largest = mode;
        if (mode->width * own->height != mode->height * own->width || mode->width < width || mode->height < height) continue;
        if (!best || mode->width < best->width) best = mode;
    }
    return best ? best : largest;
}

static void useOwnGlass(const HdmiMode *mode) {
    glass.memory = ownGlass;
    glass.bytesPerRow = mode->width * 4;
    glass.bytesPerPixel = 4;
    glass.width = (int)mode->width;
    glass.height = (int)mode->height;
    memset(ownGlass, 0, (size_t)glass.bytesPerRow * mode->height);
    __asm__ volatile("dsb sy" ::: "memory");
}

static void sendSizeFor(uint32_t width, uint32_t height) {
    if (!monitorModeCount) return;
    const HdmiMode *mode = modeForPicture(width, height), *before = sentMode;
    if (mode == sentMode || (!sentMode && mode->width == (uint32_t)glass.width && mode->height == (uint32_t)glass.height)) return;
    if (!before) before = modeForPicture((uint32_t)glass.width, (uint32_t)glass.height);
    useOwnGlass(mode);
    sentMode = mode;
    if (sendHdmiMode(mode, (uint32_t)physicalAddress(ownGlass), glass.bytesPerRow)) return;
    kernelPrint("Display: %u x %u could not be sent.\n", (unsigned)mode->width, (unsigned)mode->height);
    useOwnGlass(before);
    sentMode = before;
    sendHdmiMode(before, (uint32_t)physicalAddress(ownGlass), glass.bytesPerRow);
}

// Drivers ask the firmware for the glass, which knows only its own. 0: it is something else they ask.
int answerForGlass(uint32_t tag, uint32_t *values, uint32_t valueCount) {
    if (!sentMode) return 0;
    if (tag == TAG_GET_SIZE && valueCount >= 2) { values[0] = (uint32_t)glass.width; values[1] = (uint32_t)glass.height; }
    else if (tag == TAG_ALLOCATE && valueCount >= 2) { values[0] = (uint32_t)physicalAddress(glass.memory); values[1] = glass.bytesPerRow * (uint32_t)glass.height; }
    else if (tag == TAG_GET_PITCH) values[0] = glass.bytesPerRow;
    else return 0;
    return 1;
}
#endif

// MARK: - Bringing it to the glass

static Area commonPart(Area a, Area b) {
    return (Area){ a.left > b.left ? a.left : b.left, a.top > b.top ? a.top : b.top, a.right < b.right ? a.right : b.right, a.bottom < b.bottom ? a.bottom : b.bottom };
}
static int isNothing(Area area) { return area.left >= area.right || area.top >= area.bottom; }
static Area wholeGlass(void) { return (Area){ 0, 0, glass.width, glass.height }; }
static Area wholePicture(void) { return (Area){ 0, 0, first.width, first.height }; }

static Area pointerIn(int startX, int startY) { // of what begins there
    if (!pointer) return (Area){ 0, 0, 0, 0 };
    int left = pointerX - (int)pointer->hotSpotX - startX, top = pointerY - (int)pointer->hotSpotY - startY;
    return (Area){ left, top, left + (int)pointer->size, top + (int)pointer->size };
}
#ifdef APPLE_SILICON
static Area pointerArea(void) { return widePicture ? pointerIn(firstPart.left, firstPart.top) : pointerIn(0, 0); }
#else
static Area pointerArea(void) { return pointerIn(0, 0); }
#endif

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
#ifdef APPLE_SILICON
    if (glass.isDeep) {
        int x = 0;
        #define ONE_OF_TWO 0x000000FF000000FFull
        #define HIGHEST_OF_TWO 0x0000000300000003ull     // or the second pixel's would get into the first
        if ((uintptr_t)to & 4) x = -1;          // that one by itself, below
        for (int first = x < 0; first + 4 <= count; first += 4) { // four at a time: the glass is slow to reach, however little is written there
            uint64_t two[2];
            memcpy(two, from + first, sizeof two);
            for (int half = 0; half < 2; half++) {
                uint64_t red = two[half] >> 8 & ONE_OF_TWO, green = two[half] >> 16 & ONE_OF_TWO, blue = two[half] >> 24 & ONE_OF_TWO;
                two[half] = red << 22 | (red >> 6 & HIGHEST_OF_TWO) << 20 | green << 12 | (green >> 6 & HIGHEST_OF_TWO) << 10 | blue << 2 | (blue >> 6 & HIGHEST_OF_TWO);
            }
            __asm__ volatile("stp %0, %1, [%2]" :: "r"(two[0]), "r"(two[1]), "r"(pixels + first) : "memory");
        }
        int start = x < 0, end = start + (count > start ? (count - start) / 4 * 4 : 0);
        for (x = start ? 0 : end; x < count; x = x + 1 == start ? end : x + 1) {
            uint32_t red = from[x] >> 8 & 255, green = from[x] >> 16 & 255, blue = from[x] >> 24;
            pixels[x] = (red << 2 | red >> 6) << 20 | (green << 2 | green >> 6) << 10 | (blue << 2 | blue >> 6);
        }
        return;
    }
#endif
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

// Part of a row of the picture with the pointer above it, which is at `whole`, from `left` on: where it is, or in the buffer.
static const uint32_t *readPictureRow(const uint8_t *shown, Area whole, uint32_t *buffer, int y, int left, int right) {
    const uint32_t *from = (const uint32_t *)(shown + (size_t)y * pictureBytesPerRow) + left;
    Area covered = commonPart((Area){ left, y, right, y + 1 }, whole);
    if (isNothing(covered)) return from;
    const uint32_t *image = pointer->pixels + (y - whole.top) * (int)pointer->size;
    memcpy(buffer, from, (size_t)(right - left) * 4);
    for (int x = covered.left; x < covered.right; x++) buffer[x - left] = blendPointer(image[x - whole.left], buffer[x - left]);
    return buffer;
}

// Where in the picture a pixel of the frame is taken from, in 65536ths: between two pixels, or if each is
// several on the glass from one, so that it stays sharp.
static int placeInPicture(int place, int step, int count, int isWhole) {
    int from = place * step + step / 2 - (isWhole ? 0 : 0x8000), last = (count - 1) << 16;
    if (isWhole) from &= ~0xFFFF;
    return from < 0 ? 0 : from > last ? last : from;
}

#define EVERY_SECOND_BYTE 0x00FF00FF00FF00FFull
static uint64_t mix(uint64_t first, uint64_t second, uint32_t weight) {    // of the second, in 256ths; two pixels
    uint64_t low = (first & EVERY_SECOND_BYTE) * (256 - weight) + (second & EVERY_SECOND_BYTE) * weight;
    uint64_t high = (first >> 8 & EVERY_SECOND_BYTE) * (256 - weight) + (second >> 8 & EVERY_SECOND_BYTE) * weight;
    return (low >> 8 & EVERY_SECOND_BYTE) | (high & ~EVERY_SECOND_BYTE);
}

static void stretchRow(const View *view, const uint8_t *shown, Area over, RowBuffers *buffers, uint32_t *to, int y, int left, int right) {
    int start = placeInPicture(left, view->stepX, view->width, view->isWhole) >> 16, end = (placeInPicture(right - 1, view->stepX, view->width, view->isWhole) >> 16) + 2;
    const uint32_t *from = readPictureRow(shown, over, buffers->read, y, start, end > view->width ? view->width : end) - start;
    for (int x = left; x < right; x++) {
        int place = placeInPicture(x, view->stepX, view->width, view->isWhole);
        uint32_t weight = (uint32_t)place >> 8 & 255, one = from[place >> 16];
        *to++ = weight ? (uint32_t)mix(one, from[(place >> 16) + 1], weight) : one;
    }
}

// From the picture at `shown`, with the pointer at `over` in it. The area is of the glass, and within the view's.
static void bringRows(const View *view, const uint8_t *shown, Area over, uint8_t *to, uint32_t bytesPerRow, Area area) {
    RowBuffers *buffers = &rowBuffers[processorNumber()];
    int count = area.right - area.left, left = area.left - view->area.left, stretched[2] = { -1, -1 };
    const uint8_t *before = picture;
    if (!shown) memset(buffers->made, 0, sizeof buffers->made);
    for (int y = area.top; y < area.bottom && picture == before; y++) {      // it only changes when another processor stops X51
        const uint32_t *from = buffers->made;
        if (shown && !view->isStretched) from = readPictureRow(shown, over, buffers->read, y, area.left, area.right);
        else if (shown) {
            int place = placeInPicture(y - view->area.top, view->stepY, view->height, view->isWhole), row = place >> 16;
            uint32_t weight = (uint32_t)place >> 8 & 255;
            for (int needed = row; needed <= row + (weight != 0); needed++) {       // most rows are needed again for the next
                if (stretched[needed & 1] == needed) continue;
                stretchRow(view, shown, over, buffers, buffers->stretched[needed & 1], needed, left, left + count);
                stretched[needed & 1] = needed;
            }
            from = buffers->stretched[row & 1];
            if (weight) {
                const uint64_t *upper = (const uint64_t *)from, *lower = (const uint64_t *)buffers->stretched[~row & 1];
                uint64_t *made = (uint64_t *)buffers->made;
                for (int pair = 0; pair < (count + 1) / 2; pair++) made[pair] = mix(upper[pair], lower[pair], weight);
                from = buffers->made;
            }
        }
        copyRow(to + (size_t)y * bytesPerRow + (size_t)area.left * glass.bytesPerPixel, from, count);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
static void bringRowsToGlass(Area area) { bringRows(&first, picture, pointerArea(), glass.memory, glass.bytesPerRow, area); }

// What of the glass shows a part of the picture. Between two of its pixels both are mixed, so it is a little more.
static Area placeOnGlass(const View *view, Area area) {
    area = commonPart(area, (Area){ 0, 0, view->width, view->height });
    if (!view->isStretched || isNothing(area)) return area;
    int width = view->area.right - view->area.left, height = view->area.bottom - view->area.top;
    Area place = { view->area.left + (area.left - 1) * width / view->width - 1, view->area.top + (area.top - 1) * height / view->height - 1,
                   view->area.left + (area.right + 1) * width / view->width + 2, view->area.top + (area.bottom + 1) * height / view->height + 2 };
    return commonPart(place, view->area);
}

static void settleRows(const uint8_t *memory, uint32_t bytesPerRow, Area area) { // the display chip does not look into the processor's caches
    for (int y = area.top; y < area.bottom; y++) {
        uintptr_t row = (uintptr_t)memory + (size_t)y * bytesPerRow, end = row + (size_t)area.right * 4;
        for (uintptr_t line = (row + (size_t)area.left * 4) & ~(uintptr_t)63; line < end; line += 64) __asm__ volatile("dc cvac, %0" :: "r"(line) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

#if RASPBERRY_PI == 5
static HdmiLayer flipped[1 + X51_DISPLAY_PARTS + 1];    // the picture, the parts above it, and room for the pointer
static uint32_t flippedCount, flipNumber;
static void sendLayers(void) {
    Area whole = pointerArea(), seen = commonPart(whole, wholePicture());
    uint32_t count = flippedCount;
    if (!isNothing(seen)) flipped[count++] = (HdmiLayer){ (uint32_t)seen.left, (uint32_t)seen.top, (uint32_t)(seen.right - seen.left), (uint32_t)(seen.bottom - seen.top),
        (uint32_t)physicalAddress(pointer->pixels + (seen.top - whole.top) * (int)pointer->size + (seen.left - whole.left)), pointer->size * 4, 0 };
    showLayers(flipped, count, flipNumber);
}
static void stopFlipping(void) {
    if (isFlipping) leaveLayers();
    isFlipping = 0;
    pictureBefore = NULL;
}
int pictureCanFlip(void) { return picture && !first.isStretched && glass.bytesPerPixel == 4 && monitorModeCount && findRoomForLayers(); }
int flipPicture(uintptr_t address, uint32_t bytesPerRow, const DisplayPart *parts, uint32_t partCount) {
    const uint8_t *next = kernelAddress(address);
    HdmiLayer wanted[2 + X51_DISPLAY_PARTS] = { { 0, 0, (uint32_t)first.width, (uint32_t)first.height, (uint32_t)address, bytesPerRow, 1 } };
    for (uint32_t index = 0; index < partCount; index++) wanted[1 + index] = (HdmiLayer){ parts[index].x, parts[index].y, parts[index].width, parts[index].height, parts[index].address, parts[index].bytesPerRow, 1 };
    wanted[1 + partCount] = (HdmiLayer){ .width = 64 };         // the pointer has to have room too
    if (!layersFit(wanted, partCount + 2)) return 0;
    memcpy(flipped, wanted, sizeof wanted);
    flippedCount = partCount + 1;
    flipNumber++;
    if (next != picture) {
        if (next != pictureBefore) settleRows(next, bytesPerRow, wholePicture());       // nobody knew that it would be shown
        pictureBefore = picture;
    }
    picture = next;
    pictureBytesPerRow = bytesPerRow;
    isFlipping = 1;
    sendLayers();
    return 1;
}
int pictureIsLeaving(void) { return isFlipping && !layersAreShown(flipNumber); }
#else
static void sendLayers(void) {}
static void stopFlipping(void) {}
int pictureCanFlip(void) { return 0; }
int flipPicture(uintptr_t address, uint32_t bytesPerRow, const DisplayPart *parts, uint32_t partCount) { (void)address; (void)bytesPerRow; (void)parts; (void)partCount; return 0; }
int pictureIsLeaving(void) { return 0; }
#endif

static void bringToGlass(Area area) {
    if (isFlipping) return;
    area = placeOnGlass(&first, area);
    if (glass.memory && !isNothing(area)) bringRowsToGlass(area);
}

#ifdef APPLE_SILICON
static Area moved(Area area, int right, int down) { return (Area){ area.left + right, area.top + down, area.right + right, area.bottom + down }; }
static Area onFirst(Area area) { return widePicture ? moved(area, -firstPart.left, -firstPart.top) : area; }     // what is there of all of the picture; may be more than it shows
static Area allOfPicture(void) { return widePicture ? (Area){ 0, 0, wideWidth, wideHeight } : wholePicture(); }

static const uint8_t *startOfPart(Area part) { return widePicture + (size_t)part.top * pictureBytesPerRow + (size_t)part.left * 4; }

static void bringToSecond(Area area) { // of all of the picture
    if (!widePicture) return;
    area = placeOnGlass(&second, moved(area, -secondPart.left, -secondPart.top));
    if (isNothing(area)) return;
    bringRows(&second, startOfPart(secondPart), pointerIn(secondPart.left, secondPart.top), secondGlass, secondBytesPerRow, area);
    settleRows(secondGlass, secondBytesPerRow, area);
}
#else
static Area onFirst(Area area) { return area; }
static Area allOfPicture(void) { return wholePicture(); }
static void bringToSecond(Area area) { (void)area; }
#endif
static void bringPointer(Area before) { // after it is another, or elsewhere. Both are places in all of the picture
    bringToGlass(onFirst(before));
    bringToGlass(pointerArea());
    bringToSecond(before);
    bringToSecond(pointerIn(0, 0));
}

// The same without the kernel, and with the help of others if it is much.
#ifndef APPLE_SILICON
#define ROWS_IN_BAND 32
static void bringBandToGlass(void *context, int band) {
    Area area = *(const Area *)context;
    area.top += band * ROWS_IN_BAND;
    if (area.bottom > area.top + ROWS_IN_BAND) area.bottom = area.top + ROWS_IN_BAND;
    bringRowsToGlass(area);
}
#endif
static void bringToGlassTogether(Area area) {
    area = placeOnGlass(&first, area);
    if (!glass.memory || isNothing(area)) return;
#ifdef APPLE_SILICON        // several at a time would only wait for the glass together
    bringRowsToGlass(area);
#else
    if ((area.right - area.left) * (area.bottom - area.top) < 1 << 17) bringRowsToGlass(area);
    else doBands(bringBandToGlass, &area, (area.bottom - area.top + ROWS_IN_BAND - 1) / ROWS_IN_BAND);
#endif
}

static void blacken(Area area) {
    for (int y = area.top; y < area.bottom; y++) memset(glass.memory + (size_t)y * glass.bytesPerRow + (size_t)area.left * glass.bytesPerPixel, 0, (size_t)(area.right - area.left) * glass.bytesPerPixel);
    __asm__ volatile("dsb sy" ::: "memory");
}

// The picture as large as the glass has room for, in its middle.
static void placeOn(int glassWidth, int glassHeight, View *view, int width, int height) {
    int frameWidth = glassWidth, frameHeight = glassHeight;
    if (width * glassHeight > height * glassWidth) frameHeight = (height * glassWidth + width / 2) / width;
    else frameWidth = (width * glassHeight + height / 2) / height;
    if (glassWidth - frameWidth < 4) frameWidth = glassWidth;         // 1366 x 768 is not quite 16 to 9
    if (glassHeight - frameHeight < 4) frameHeight = glassHeight;
    int left = (glassWidth - frameWidth) / 2, top = (glassHeight - frameHeight) / 2;
    view->width = width;
    view->height = height;
    view->area = (Area){ left, top, left + frameWidth, top + frameHeight };
    view->isStretched = width != glassWidth || height != glassHeight;
    view->isWhole = frameWidth % width == 0 && frameHeight % height == 0;
    view->stepX = (width << 16) / frameWidth;
    view->stepY = (height << 16) / frameHeight;
}
static void placePicture(View *view, int width, int height) { placeOn(glass.width, glass.height, view, width, height); }

static void blackenAround(void) {
    Area all = wholeGlass(), shown = first.area;
    blacken((Area){ 0, 0, all.right, shown.top });
    blacken((Area){ 0, shown.bottom, all.right, all.bottom });
    blacken((Area){ 0, shown.top, shown.left, shown.bottom });
    blacken((Area){ shown.right, shown.top, all.right, shown.bottom });
}

#ifdef APPLE_SILICON
static void leaveWide(void) { widePicture = NULL; }
#else
static void leaveWide(void) {}
#endif

// MARK: - Without a picture: the kernel's messages (Messages.c)

void readGlassSize(uint32_t *width, uint32_t *height) { *width = (uint32_t)glass.width; *height = (uint32_t)glass.height; }
void clearGlass(void) {
    stopFlipping();
    picture = NULL;
    leaveWide();
    pointer = NULL;
    blacken(wholeGlass());
}
void putGrayOnGlass(uint32_t x, uint32_t y, uint8_t gray) {
    uint8_t *place = glass.memory + (size_t)y * glass.bytesPerRow + (size_t)x * glass.bytesPerPixel;
    if (glass.bytesPerPixel == 2) *(volatile uint16_t *)place = (uint16_t)(gray >> 3 << 11 | gray >> 2 << 5 | gray >> 3);
#ifdef APPLE_SILICON
    else if (glass.isDeep) *(volatile uint32_t *)place = (uint32_t)(gray << 2 | gray >> 6) * 0x100401u;
#endif
    else *(volatile uint32_t *)place = gray * 0x010101u;
}
#ifdef APPLE_SILICON
void putColorOnGlass(uint32_t x, uint32_t y, uint32_t color) {
    uint32_t red = color >> 16 & 255, green = color >> 8 & 255, blue = color & 255;
    if (glass.isDeep) color = (red << 2 | red >> 6) << 20 | (green << 2 | green >> 6) << 10 | (blue << 2 | blue >> 6);
    *(volatile uint32_t *)(glass.memory + (size_t)y * glass.bytesPerRow + (size_t)x * 4) = color & 0x3FFFFFFF;
}
#endif

void prepareToPanic(void) { if (glass.memory) startMessages(0); }

// MARK: - What the kernel asks for

uint32_t readDisplaySizes(struct X51DisplaySizes *sizes) {
    *sizes = displaySizes;
    return shownSize;
}

void showPicture(uintptr_t address, uint32_t bytesPerRow, uint32_t sizeNumber) {
    int width = (int)displaySizes.sizes[sizeNumber].width, height = (int)displaySizes.sizes[sizeNumber].height;
    stopMessages();
    shownSize = sizeNumber;
    stopFlipping();
    picture = NULL;
    leaveWide();
#ifndef APPLE_SILICON
    if (GLASS_CAN_CHANGE && (width != glass.width || height != glass.height)) changeGlass((uint32_t)width, (uint32_t)height);
#endif
#if RASPBERRY_PI == 5
    sendSizeFor((uint32_t)width, (uint32_t)height);
#endif
    placePicture(&first, width, height);
    picture = kernelAddress(address);
    pictureBytesPerRow = bytesPerRow;
    blackenAround();
    bringToGlass(wholePicture());
#ifdef APPLE_SILICON
    giveSecondMonitor(NULL);
#endif
}
void hidePicture(void) {
    stopFlipping();
    picture = NULL;
    leaveWide();
    blacken(wholeGlass());
#ifdef APPLE_SILICON
    giveSecondMonitor(NULL);
#endif
}

#ifdef APPLE_SILICON
int canShowWide(void) { return glass.memory && glass.isDeep && secondMonitorShows(); }
static int isUsablePart(uint32_t width, uint32_t height) { return width >= SMALLEST_WIDTH / 2 && width <= LONGEST_PART && height >= SMALLEST_HEIGHT / 2 && height <= LONGEST_PART; }
#define DEVICE_PAGES 4u                     // what gives it to the monitor has pages four times as large
// Just what it shows, so that nothing has to be stretched here: what is smaller than the monitor it makes as large by itself. 0: no memory
static int makeSecondGlass(uint32_t width, uint32_t height) {
    static uint64_t room;
    uint32_t mostWidth, mostHeight;
    secondMonitorTakes(&mostWidth, &mostHeight);
    int isLarger = width > mostWidth || height > mostHeight, isSmaller = width < (uint32_t)glass.width || height < (uint32_t)glass.height;
    secondWidth = !secondMonitorEnlarges() || isSmaller ? glass.width : isLarger ? (int)mostWidth : (int)width;
    secondHeight = !secondMonitorEnlarges() || isSmaller ? glass.height : isLarger ? (int)mostHeight : (int)height;
    secondBytesPerRow = secondWidth == glass.width ? glass.bytesPerRow : ((uint32_t)secondWidth * 4 + 127) & ~127u;
    uint64_t needed = (uint64_t)secondBytesPerRow * (uint32_t)secondHeight, most = (uint64_t)mostWidth * 4 * mostHeight;
    if (needed <= room) return 1;
    if (most < needed) most = needed;
    PhysicalAddress memory = allocatePictureMemory((uint32_t)((most + PAGE_SIZE - 1) / PAGE_SIZE) + DEVICE_PAGES);
    if (!memory) return 0;
    secondGlass = kernelAddress((memory + DEVICE_PAGES * PAGE_SIZE - 1) & ~(PhysicalAddress)(DEVICE_PAGES * PAGE_SIZE - 1));
    room = most;
    return 1;
}
int showWidePicture(uintptr_t address, uint32_t bytesPerRow, const struct X51DisplayWide *wide) {
    if (!canShowWide()) return 0;
    for (int index = 0; index < 2; index++) if (!isUsablePart(wide->parts[index].width, wide->parts[index].height)) return 0;
    stopMessages();
    picture = NULL;
    leaveWide();
    if (!makeSecondGlass(wide->parts[1].width, wide->parts[1].height)) return 0;
    placePicture(&first, (int)wide->parts[0].width, (int)wide->parts[0].height);
    placeOn(secondWidth, secondHeight, &second, (int)wide->parts[1].width, (int)wide->parts[1].height);
    wideWidth = (int)wide->ground.width;
    wideHeight = (int)wide->ground.height;
    wideScale = (int)wide->ground.scale;
    mainPart = (int)wide->mainPart;
    firstPart = moved((Area){ 0, 0, first.width, first.height }, (int)wide->parts[0].x, (int)wide->parts[0].y);
    secondPart = moved((Area){ 0, 0, second.width, second.height }, (int)wide->parts[1].x, (int)wide->parts[1].y);
    pictureBytesPerRow = bytesPerRow;
    widePicture = kernelAddress(address);
    picture = startOfPart(firstPart);
    blackenAround();
    memset(secondGlass, 0, (size_t)secondBytesPerRow * (size_t)secondHeight);
    settleRows(secondGlass, secondBytesPerRow, (Area){ 0, 0, secondWidth, secondHeight });
    bringToGlass(wholePicture());
    bringToSecond(secondPart);
    giveSecondMonitor(&(SecondGlass){ physicalAddress(secondGlass), (uint32_t)secondWidth, (uint32_t)secondHeight, secondBytesPerRow });
    return 1;
}
#endif

void readPointerRoom(int *width, int *height) { *width = allOfPicture().right; *height = allOfPicture().bottom; }
#ifdef APPLE_SILICON
int pictureIsStretched(void) { return first.isStretched || (widePicture && second.isStretched); }
int readMainPart(struct X51DisplayInformation *information, uint32_t *left, uint32_t *top) {
    if (!widePicture) return 0;
    Area part = mainPart ? secondPart : firstPart;
    *information = (struct X51DisplayInformation){ (uint32_t)(part.right - part.left), (uint32_t)(part.bottom - part.top), FRAMES_PER_SECOND, (uint32_t)wideScale };
    *left = (uint32_t)part.left;
    *top = (uint32_t)part.top;
    return 1;
}
void keepPointerInSight(int *x, int *y) { // beside the larger one of two parts there is room in the picture that no monitor shows
    if (!widePicture) return;
    Area part = *x >= firstPart.left && *x < firstPart.right ? firstPart : secondPart;
    *x = *x < part.left ? part.left : *x >= part.right ? part.right - 1 : *x;
    *y = *y < part.top ? part.top : *y >= part.bottom ? part.bottom - 1 : *y;
}
#else
int pictureIsStretched(void) { return first.isStretched; }
#endif

void showPointer(const struct X51PointerImage *image) {
    Area before = pointerIn(0, 0);
    pointer = image;
    settleRows((const uint8_t *)image->pixels, image->size * 4, (Area){ 0, 0, (int)image->size, (int)image->size });
    if (isFlipping) sendLayers();
    bringPointer(before);
}
void hidePointer(void) {
    Area before = pointerIn(0, 0);
    pointer = NULL;
    if (isFlipping) sendLayers();
    bringPointer(before);
}
void movePointer(uint32_t x, uint32_t y) {
    Area before = pointerIn(0, 0);
    pointerX = (int)x;
    pointerY = (int)y;
    if (isFlipping) sendLayers();
    bringPointer(before);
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

#ifdef APPLE_SILICON
static const uint8_t *startOfPicture(void) { return widePicture ? widePicture : picture; }
#else
static const uint8_t *startOfPicture(void) { return picture; }
#endif

// Without the kernel: whoever calls it has seen to it that nobody else uses the surfaces, or changes what is shown if that is one of them.
void runDrawList(const struct X51DrawCommand *list, uint32_t commandCount) {
    uint8_t *memory = kernelAddress(MEMORY_START);
    const uint8_t *aim = isFlipping ? pictureBefore : startOfPicture();     // what is drawn in it is to be seen
    size_t start = aim ? (size_t)(aim - memory) : 0, length = (size_t)pictureBytesPerRow * (size_t)allOfPicture().bottom;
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
        if (!prismExecute(memory, endOfPictures(), &command, &firstByte, &byteCount) || byteCount == 0) continue;
        if (!aim || firstByte >= start + length || firstByte + byteCount <= start) continue;
        Area drawn = allOfPicture();
        if (command.destinationAddress == start && command.destinationBytesPerRow == pictureBytesPerRow) {
            drawn = commonPart((Area){ command.destinationX, command.destinationY, command.destinationX + command.destinationWidth, command.destinationY + command.destinationHeight },
                               (Area){ command.clipX, command.clipY, command.clipX + command.clipWidth, command.clipY + command.clipHeight });
        }
        if (drawn.left < changed.left) changed.left = drawn.left;
        if (drawn.top < changed.top) changed.top = drawn.top;
        if (drawn.right > changed.right) changed.right = drawn.right;
        if (drawn.bottom > changed.bottom) changed.bottom = drawn.bottom;
    }
    if (isFlipping) { if (aim) settleRows(aim, pictureBytesPerRow, changed); }
    else if (picture) { bringToGlassTogether(onFirst(changed)); bringToSecond(changed); }
    finishBands();
    enterKernel();
    giveBackFloatingPoint();
}
#ifndef APPLE_SILICON
void runDrawListAsleep(const struct X51DrawCommand *list, uint32_t commandCount) { runDrawList(list, commandCount); }
#else
// By the graphics chip: commands that draw in the same picture and need nothing of each other go to it together, as one drawing, and
// then what changed goes to the glass. This thread sleeps meanwhile. What the chip cannot do a processor does, in its turn.
#define LONGEST_CHIP_ROW 16384
enum { ChipGlassDeep = 8, ChipGlass = 9 };
#define CHIP_READS 8
typedef struct { uint32_t address, bytesPerRow, first, count; Area area; int readCount; struct { uint32_t share; uint64_t start, end; } reads[CHIP_READS]; } ChipPass;     // reads: what is taken from, of each picture
static struct X51DrawCommand chipList[X51_LONGEST_DRAW_LIST];
static Area chipAreas[X51_LONGEST_DRAW_LIST];       // what is seen of each

static uint32_t turnedPixel(uint32_t color) { return __builtin_bswap32(color); }
static uint32_t scaledPixel(uint32_t pixel, uint32_t scale) { // as Mach5Raster.c has it
    uint32_t even = (pixel & 0x00FF00FF) * scale + 0x00800080, odd = (pixel >> 8 & 0x00FF00FF) * scale + 0x00800080;
    return ((even + (even >> 8 & 0x00FF00FF)) >> 8 & 0x00FF00FF) | ((odd + (odd >> 8 & 0x00FF00FF)) & 0xFF00FF00);
}
static int usesSource(uint32_t operation) { return operation == X51DrawCopy || operation == X51DrawBlend || operation == X51DrawScaleBlend || operation == X51DrawTintCoverage; }
static uint64_t startOfRows(const struct X51DrawCommand *command, Area area, uint64_t *end) { // of what it reads
    uint32_t size = command->operation == X51DrawTintCoverage ? 1 : 4;
    int scales = command->operation == X51DrawScaleBlend, column = command->sourceX, row = command->sourceY, columns = command->sourceWidth, rows = command->sourceHeight;
    if (!scales) { column += area.left - command->destinationX; row += area.top - command->destinationY; columns = area.right - area.left; rows = area.bottom - area.top; }
    uint64_t start = command->sourceShare + (uint64_t)row * command->sourceBytesPerRow + (uint64_t)column * size;
    *end = start + (uint64_t)(rows - 1) * command->sourceBytesPerRow + (uint64_t)columns * size;
    return start;
}
static uint64_t startOfArea(uint32_t address, uint32_t bytesPerRow, Area area, uint64_t *end) {
    *end = address + (uint64_t)(area.bottom - 1) * bytesPerRow + (uint64_t)area.right * 4;
    return address + (uint64_t)area.top * bytesPerRow + (uint64_t)area.left * 4;
}
static Area aroundBoth(Area a, Area b) {
    if (isNothing(a)) return b;
    return (Area){ a.left < b.left ? a.left : b.left, a.top < b.top ? a.top : b.top, a.right > b.right ? a.right : b.right, a.bottom > b.bottom ? a.bottom : b.bottom };
}
static int isAllOver(const struct X51DrawCommand *command, Area seen, Area all) {      // nothing stays of what was there
    return seen.left <= all.left && seen.top <= all.top && seen.right >= all.right && seen.bottom >= all.bottom
        && (command->operation == X51DrawCopy || (command->operation == X51DrawFill && command->opacity >= 255 && !command->cornerRadius));
}

static int isReadIn(const ChipPass *pass, uint64_t start, uint64_t end) { for (int index = 0; index < pass->readCount; index++) if (pass->reads[index].start < end && start < pass->reads[index].end) return 1; return 0; }
static int noteRead(ChipPass *pass, uint32_t share, uint64_t start, uint64_t end) { // 0: there is no room
    int index = 0;
    while (index < pass->readCount && pass->reads[index].share != share) index++;
    if (index == CHIP_READS) return 0;
    if (index == pass->readCount) { pass->readCount++; pass->reads[index].share = share; pass->reads[index].start = start; pass->reads[index].end = end; }
    if (start < pass->reads[index].start) pass->reads[index].start = start;
    if (end > pass->reads[index].end) pass->reads[index].end = end;
    return 1;
}

static int givePass(ChipPass *pass) {
    if (!pass->count) return 1;
    // The chip wants rows of a multiple of 16 bytes: else two or four of them are one, with all of their pixels, and each of them is drawn by
    // itself. It begins at a multiple of 128 bytes. What is left of the area is brought, and goes back as it was.
    int twice = pass->bytesPerRow % 16 == 0 ? 0 : pass->bytesPerRow % 8 == 0 ? 1 : 2, together = 1 << twice, rowPixels = (int)(pass->bytesPerRow / 4), top = pass->area.top >> twice, bottom = (pass->area.bottom + together - 1) >> twice, isAllNew = 0;
    uint32_t rowBytes = pass->bytesPerRow << twice;
    int left = twice ? 0 : pass->area.left, right = twice ? rowPixels * together : pass->area.right;
    uint64_t start = pass->address + (uint64_t)(uint32_t)top * rowBytes + (uint32_t)left * 4;
    int before = (int)(start % 128 / 4);
    if (before && right - left + before > rowPixels * together) { // that would reach into the row before: all of the rows then, from one on that begins there
        left = before = 0;
        right = rowPixels * together;
        while ((uint64_t)(uint32_t)top * rowBytes % 128) top--;
        start = pass->address + (uint64_t)(uint32_t)top * rowBytes;
    }
    left -= before;
    uint32_t *words = chipCommands(), given = 0;
    if (!words) return 0;
    for (uint32_t index = pass->first; index < pass->first + pass->count; index++) {
        const struct X51DrawCommand *command = &chipList[index];
        Area area = chipAreas[index];
        if (isNothing(area)) continue;
        uint32_t operation = command->operation, opacity = command->opacity > 255 ? 255 : command->opacity, radius = command->cornerRadius > 4096 ? 4096 : command->cornerRadius;
        int width = command->destinationWidth, height = command->destinationHeight, most = (width < height ? width : height) / 2;
        if (radius > (uint32_t)most) radius = (uint32_t)most;
        if (operation == X51DrawShadow && !radius) radius = 1;
        if (!given && !before && !twice) isAllNew = isAllOver(command, area, (Area){ left, top, right, bottom });
        uint32_t first = operation == X51DrawGradient ? command->firstColor : scaledPixel(command->firstColor, opacity), size = operation == X51DrawTintCoverage ? 1 : 4;
        for (int row = 0; row < together; row++) {
            int from = ((area.top - row + together - 1) >> twice) - top, to = ((area.bottom - row + together - 1) >> twice) - top, aside = row * rowPixels - left;
            if (from >= to) continue;
            const uint32_t made[16] = { (uint32_t)(area.left + aside) | (uint32_t)from << 16, (uint32_t)(area.right + aside) | (uint32_t)to << 16, operation | (uint32_t)row << 4 | (uint32_t)twice << 6 | opacity << 8 | radius << 16, (uint32_t)width | (uint32_t)height << 16,
                (uint32_t)(command->destinationX + aside), (uint32_t)(command->destinationY - (top << twice)), usesSource(operation) ? command->sourceShare + (uint32_t)command->sourceY * command->sourceBytesPerRow + (uint32_t)command->sourceX * size : 0, command->sourceBytesPerRow,
                turnedPixel(first), turnedPixel(command->secondColor), (uint32_t)(command->sourceWidth > 0 ? command->sourceWidth : 0) | (uint32_t)(command->sourceHeight > 0 ? command->sourceHeight : 0) << 16,
                operation == X51DrawScaleBlend ? ((uint32_t)command->sourceWidth << 16) / (uint32_t)width : 0, operation == X51DrawScaleBlend ? ((uint32_t)command->sourceHeight << 16) / (uint32_t)height : 0, (uint32_t)command->sourceX, (uint32_t)command->sourceY, 0 };
            memcpy(words + given++ * 16, made, sizeof made);
        }
    }
    pass->count = 0;
    return !given || chipDraw(CHIP_MEMORY + start - (uint32_t)before * 4, rowBytes, (uint32_t)(right - left), (uint32_t)(bottom - top), given, isAllNew);
}

// A copy within one picture, over a part of itself, as when something scrolls: by way of other memory. 0: there is none.
static int copyInside(uint32_t index) {
    static uint8_t *aside;
    static uint32_t asideOrder;
    struct X51DrawCommand *command = &chipList[index];
    const struct X51DrawCommand own = *command;
    const Area area = chipAreas[index];
    int width = area.right - area.left, height = area.bottom - area.top;
    uint32_t bytesPerRow = ((uint32_t)width * 4 + 127) & ~127u, order = orderForBytes(bytesPerRow * (uint32_t)height);
    if (!aside || order > asideOrder) {
        uint8_t *more = allocatePages(order);
        if (!more) return 0;
        if (aside && chipAwait()) releasePages(aside, asideOrder);
        aside = more;
        asideOrder = order;
    }
    uint32_t place = (uint32_t)(physicalAddress(aside) - MEMORY_START);
    command->destinationShare = place; command->destinationBytesPerRow = bytesPerRow; command->destinationX = command->destinationY = 0;
    command->destinationWidth = (int16_t)width; command->destinationHeight = (int16_t)height;
    command->sourceX = (int16_t)(own.sourceX + area.left - own.destinationX); command->sourceY = (int16_t)(own.sourceY + area.top - own.destinationY);
    chipAreas[index] = (Area){ 0, 0, width, height };
    int isRight = givePass(&(ChipPass){ .address = place, .bytesPerRow = bytesPerRow, .first = index, .count = 1, .area = chipAreas[index] });
    *command = own;
    command->sourceShare = place; command->sourceBytesPerRow = bytesPerRow; command->sourceX = command->sourceY = 0;
    command->destinationX = (int16_t)area.left; command->destinationY = (int16_t)area.top; command->destinationWidth = (int16_t)width; command->destinationHeight = (int16_t)height;
    chipAreas[index] = area;
    isRight = isRight && givePass(&(ChipPass){ .address = own.destinationShare, .bytesPerRow = own.destinationBytesPerRow, .first = index, .count = 1, .area = area });
    *command = own;
    return isRight;
}

static void runOneHere(const struct X51DrawCommand *command) { // the glass comes later
    PrismCommand own = { .operation = command->operation, .destinationAddress = command->destinationShare, .destinationBytesPerRow = command->destinationBytesPerRow,
        .destinationX = command->destinationX, .destinationY = command->destinationY, .destinationWidth = command->destinationWidth, .destinationHeight = command->destinationHeight,
        .sourceAddress = command->sourceShare, .sourceBytesPerRow = command->sourceBytesPerRow, .sourceX = command->sourceX, .sourceY = command->sourceY, .sourceWidth = command->sourceWidth, .sourceHeight = command->sourceHeight,
        .firstColor = command->firstColor, .secondColor = command->secondColor, .opacity = command->opacity, .cornerRadius = command->cornerRadius,
        .clipX = command->clipX, .clipY = command->clipY, .clipWidth = command->clipWidth, .clipHeight = command->clipHeight };
    size_t firstByte, byteCount;
    borrowFloatingPoint();
    leaveKernel();
    prismExecute(kernelAddress(MEMORY_START), endOfPictures(), &own, &firstByte, &byteCount);
    finishBands();
    enterKernel();
    giveBackFloatingPoint();
}

static int giveGlass(Area area, int isSecond) { // all of it is new, so a little more to the left does no harm
    int width = isSecond ? secondWidth : glass.width;
    uint32_t bytesPerRow = isSecond ? secondBytesPerRow : glass.bytesPerRow;
    area.left &= ~31;
    area.right = area.right + 31 < width ? (area.right + 31) & ~31 : width;
    uint32_t *words = chipCommands();
    if (!words) return 0;
    Area over = isSecond ? pointerIn(secondPart.left, secondPart.top) : pointerArea();
    const uint8_t *from = isSecond ? startOfPart(secondPart) : picture;
    uint64_t to = isSecond ? CHIP_MEMORY + physicalAddress(secondGlass) - MEMORY_START : CHIP_GLASS;
    uint32_t across = (uint32_t)(area.right - area.left), down = (uint32_t)(area.bottom - area.top);
    const uint32_t made[16] = { 0, across | down << 16, (glass.isDeep ? ChipGlassDeep : ChipGlass) | 255u << 8, across | down << 16, 0, 0,
        (uint32_t)(physicalAddress(from) - MEMORY_START) + (uint32_t)area.top * pictureBytesPerRow + (uint32_t)area.left * 4, pictureBytesPerRow, 0, 0, pointer ? pointer->size : 0, 0, 0,
        (uint32_t)(over.left - area.left), (uint32_t)(over.top - area.top), pointer ? (uint32_t)(physicalAddress(pointer->pixels) - MEMORY_START) : 0 };
    memcpy(words, made, sizeof made);
    return chipDraw(to + (uint64_t)area.top * bytesPerRow + (uint32_t)area.left * 4, bytesPerRow, across, down, 1, 1);
}

// The monitor reads the glass all the time, line after line. If that is changed where the line is, what is above it is still the old picture
// and what is below is the new one, which one sees as a ripple when something scrolls. So a part of the glass is only written when the line
// has just passed it, and there is time before it comes again.
#define LINE_ADDRESS 0x23004817C            // the line it is at, with those that are not seen
#define LINES_AHEAD 24                      // it may read so far ahead
#define COPY_MICROSECONDS 3000u             // for one part, with room to spare
static uint32_t knownLines, lineTicks;       // of a whole picture, and of 256 lines. knownLines 0: it is not known where the line is
static uint32_t glassCopies, glassMet;

static void findLines(void) { // once: a picture from one end to the other
    static int isKnown;
    if (isKnown) return;
    isKnown = 1;
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(100), began = 0;
    for (uint32_t before = readDevice(LINE_ADDRESS), line; readTimeBase() < limit; before = line) {
        line = readDevice(LINE_ADDRESS);
        if (line >= before) continue;
        uint64_t now = readTimeBase();
        if (began && before + 1 >= (uint32_t)glass.height) { knownLines = before + 1; lineTicks = (uint32_t)((now - began) * 256 / knownLines); return; }
        began = now;
    }
    kernelPrint("Display: it is not known which line the monitor is at\n");
}
static uint32_t linesNear(Area area) { return (uint32_t)(area.bottom - area.top) + LINES_AHEAD + 8 + knownLines - (uint32_t)glass.height; }    // in which it may read that
static uint32_t linePast(Area area) { return (readDevice(LINE_ADDRESS) + knownLines * 2 + LINES_AHEAD - (uint32_t)area.top) % knownLines; }     // since it came near
static uint32_t linesForCopy(void) { return (uint32_t)((uint64_t)COPY_MICROSECONDS * (timeBaseFrequency() / 1000000) * 256 / lineTicks); }

static uint32_t linesUntilFree(Area area) { // 0: now is the time
    uint32_t near = linesNear(area), past = linePast(area);
    return past < near ? near - past : knownLines - past >= linesForCopy() ? 0 : knownLines - past + near;
}
static void sleepForLines(uint32_t lines) {
    static const char waiting;
    sleepOn(&waiting, 0, readTimeBase() + ((uint64_t)(lines + 1) * lineTicks >> 8));
}

static int copyToGlass(Area area) { // 0: the chip failed
    Area over = pointerArea();
    const struct X51PointerImage *above = pointer;
    uint32_t past = knownLines ? linePast(area) : 0;
    uint64_t began = readTimeBase();
    if (!giveGlass(area, 0) || !chipAwait()) return 0;
    glassCopies++;
    glassMet += !knownLines || past < linesNear(area) || past + (uint32_t)((readTimeBase() - began) * 256 / lineTicks) >= knownLines;
    if (pointer != above || pointerArea().left != over.left || pointerArea().top != over.top) { bringToGlass(over); bringToGlass(pointerArea()); }     // it went on meanwhile
    return 1;
}
static int isForChip(const View *view) {
    return picture && glass.memory && !view->isStretched && glass.bytesPerRow % 128 == 0 && physicalAddress(glass.memory) == bootArguments.glassAddress && bootArguments.glassAddress % 0x4000 == 0;
}

static Area owedToGlass;                    // what has changed since
static Area owedToSecond;                   // likewise, in all of the picture
static int glassIsServed;                   // by the process below, so that lists need not wait for the line

// By this processor, and the others may have the kernel meanwhile: a picture that is stretched takes some milliseconds.
static void bringAside(Area area, int isSecond) {
    Area over = pointerIn(0, 0);
    const struct X51PointerImage *above = pointer;
    leaveKernel();
    if (isSecond) bringToSecond(area); else bringToGlass(area);
    enterKernel();
    if (pointer != above || pointerIn(0, 0).left != over.left || pointerIn(0, 0).top != over.top) bringPointer(over);     // it went on meanwhile
}

static void serveSecond(void) {             // which line that monitor is at is not known, so it may be met
    takeDisplay();
    Area area = commonPart(owedToSecond, widePicture ? secondPart : (Area){ 0, 0, 0, 0 });
    owedToSecond = (Area){ 0, 0, 0, 0 };
    if (!isNothing(area)) {
        Area over = pointerIn(0, 0);
        const struct X51PointerImage *above = pointer;
        int isDone = isForChip(&second) && chipDraws() && physicalAddress(secondGlass) + (uint64_t)secondBytesPerRow * (uint32_t)secondHeight - MEMORY_START <= endOfPictures()
            && giveGlass(moved(area, -secondPart.left, -secondPart.top), 1) && chipAwait();
        if (!isDone) bringAside(area, 1);
        else if (pointer != above || pointerIn(0, 0).left != over.left || pointerIn(0, 0).top != over.top) { bringToSecond(over); bringToSecond(pointerIn(0, 0)); }
    }
    leaveDisplay();
}

static void serveGlass(void) {
    findLines();
    for (uint32_t late = 0;;) {
        uint32_t lineCount = first.isStretched ? 0 : knownLines;       // its lines are not the glass's then
        if (!isNothing(owedToSecond)) serveSecond();
        if (isNothing(owedToGlass)) { late = 0; sleepOn(&owedToGlass, 0, 0); continue; }
        Area area = owedToGlass, upper = area, lower = area;
        if (lineCount && linesNear(area) + linesForCopy() > lineCount) upper.bottom = lower.top = (area.top + area.bottom) / 2;     // too much for once: each half behind the line
        uint32_t lines = lineCount && late < 8 ? linesUntilFree(upper) : 0;     // it may have grown while this slept
        if (lines) { late++; sleepForLines(lines); continue; }
        takeDisplay();
        area = aroundBoth(area, owedToGlass);
        if (late < 8 && lineCount && (memcmp(&area, &(Area){ upper.left, upper.top, upper.right, lower.bottom }, sizeof area) != 0 || linesUntilFree(upper))) { late++; leaveDisplay(); continue; }
        owedToGlass = (Area){ 0, 0, 0, 0 };
        late = 0;
        area = commonPart(area, wholePicture());
        if (isNothing(area)) { leaveDisplay(); continue; }
        int isDone = isForChip(&first) && chipDraws();
        if (isDone && upper.bottom == lower.bottom) isDone = copyToGlass(area);
        else if (isDone) {
            isDone = copyToGlass(upper);
            for (uint32_t turn = 0; isDone && turn < 4 && (lines = linesUntilFree(lower)); turn++) sleepForLines(lines);
            isDone = isDone && copyToGlass(lower);
        }
        if (!isDone && picture && glass.memory) bringAside(area, 0);
        leaveDisplay();
    }
}
void readGlassCounts(uint32_t *copies, uint32_t *met) { *copies = glassCopies; *met = glassMet; }

void runDrawListAsleep(const struct X51DrawCommand *list, uint32_t commandCount) {
    if (!chipDraws()) { countDrawing(0); runDrawList(list, commandCount); return; }
    memcpy(chipList, list, commandCount * sizeof *list);        // the list is others' when this sleeps
    const uint8_t *shown = startOfPicture();
    uint64_t pictureStart = shown ? (uint64_t)(shown - (const uint8_t *)kernelAddress(MEMORY_START)) : 0, pictureEnd = pictureStart + (uint64_t)pictureBytesPerRow * (uint32_t)allOfPicture().bottom;
    ChipPass pass = { .count = 0 };
    Area changed = { 0, 0, 0, 0 };
    int isRight = 1, isByChip = 1;
    for (uint32_t index = 0; index < commandCount && isRight; index++) {
        const struct X51DrawCommand *command = &chipList[index];
        Area area = commonPart((Area){ command->destinationX, command->destinationY, command->destinationX + command->destinationWidth, command->destinationY + command->destinationHeight },
                               (Area){ command->clipX, command->clipY, command->clipX + command->clipWidth, command->clipY + command->clipHeight });
        chipAreas[index] = area;
        if (isNothing(area)) { if (pass.count) pass.count++; continue; }
        uint64_t end, start = startOfArea(command->destinationShare, command->destinationBytesPerRow, area, &end), readEnd = 0, readStart = 0;
        if (usesSource(command->operation)) readStart = startOfRows(command, area, &readEnd);
        int isAlone = (command->destinationBytesPerRow % 16 && command->destinationBytesPerRow > LONGEST_CHIP_ROW) || command->destinationShare % 128 || area.right - area.left + 32 > LONGEST_CHIP_ROW || area.bottom - area.top > LONGEST_CHIP_ROW 
            || (command->operation == X51DrawScaleBlend && (command->sourceWidth > 8192 || command->sourceHeight > 8192)) || (usesSource(command->operation) && command->operation != X51DrawTintCoverage && (command->sourceShare | command->sourceBytesPerRow) % 4);
        int isInside = !isAlone && readStart < end && start < readEnd;
        if (isInside && command->operation != X51DrawCopy) isAlone = 1;
        Area all = pass.count ? aroundBoth(pass.area, area) : area;
        uint64_t passEnd, passStart = startOfArea(command->destinationShare, command->destinationBytesPerRow, all, &passEnd);
        // Another picture, or it reads what was only just drawn, or draws where something before it reads: that has to be done first.
        if (pass.count && (isAlone || isInside || pass.address != command->destinationShare || pass.bytesPerRow != command->destinationBytesPerRow || (readStart < passEnd && passStart < readEnd) || isReadIn(&pass, passStart, passEnd) || (readEnd && !noteRead(&pass, command->sourceShare, readStart, readEnd)) || all.right - all.left + 32 > LONGEST_CHIP_ROW || all.bottom - all.top > LONGEST_CHIP_ROW)) {
            isRight = givePass(&pass);
            all = area;
        }
        if (isRight && isInside && !isAlone && !copyInside(index)) isAlone = 1;
        if (isAlone) {
            isByChip = 0;
            isRight = isRight && chipAwait();
            if (isRight) runOneHere(command);
        } else if (!isInside) {
            if (!pass.count) {
                pass = (ChipPass){ .address = command->destinationShare, .bytesPerRow = command->destinationBytesPerRow, .first = index };
                if (readEnd) noteRead(&pass, command->sourceShare, readStart, readEnd);
            }
            pass.area = all;
            pass.count++;
        }
        if (!shown || start >= pictureEnd || end <= pictureStart) continue;
        changed = aroundBoth(changed, command->destinationShare == pictureStart && command->destinationBytesPerRow == pictureBytesPerRow ? area : allOfPicture());
    }
    isRight = isRight && givePass(&pass);
    countDrawing(isByChip);
    if (!isRight) { chipAwait(); kernelPrint("Display: the graphics chip does not draw any more, processors do\n"); runDrawList(chipList, commandCount); return; }
    changed = commonPart(changed, allOfPicture());
    int isThere = chipAwait();              // whoever asked for the list may look at it now
    if (!shown || shown != startOfPicture() || !glass.memory || isNothing(changed)) return;
    if (!isThere || (!widePicture && !isForChip(&first))) { bringToGlass(onFirst(changed)); bringToSecond(changed); return; }
    if (!glassIsServed) { glassIsServed = 1; startKernelProcess("glass", serveGlass); }
    if (widePicture && !isNothing(commonPart(changed, secondPart))) owedToSecond = aroundBoth(owedToSecond, changed);
    changed = commonPart(onFirst(changed), wholePicture());
    if (!isNothing(changed)) owedToGlass = aroundBoth(owedToGlass, changed);
    wakeSleepers(&owedToGlass);
}
#endif

// MARK: - Start

// Adds it in its place, by the points it has room for, if it is not there and there is room for it. In pixels.
static void addSize(uint32_t width, uint32_t height, uint32_t scale) {
    uint32_t place = 0;
    for (uint32_t index = 0; index < displaySizes.count; index++) {
        uint32_t otherScale = displaySizes.sizes[index].scale, across = displaySizes.sizes[index].width * scale, down = displaySizes.sizes[index].height * scale;
        if (displaySizes.sizes[index].width == width && displaySizes.sizes[index].height == height && otherScale == scale) return;
        if (across < width * otherScale || (across == width * otherScale && (down < height * otherScale || (down == height * otherScale && otherScale < scale)))) place = index + 1;
    }
    if (displaySizes.count == X51_DISPLAY_SIZE_LIMIT) return;
    for (uint32_t index = displaySizes.count++; index > place; index--) displaySizes.sizes[index] = displaySizes.sizes[index - 1];
    displaySizes.sizes[place].width = width;
    displaySizes.sizes[place].height = height;
    displaySizes.sizes[place].scale = scale;
}

// With HiDPI there is room for just as many points, each of two pixels each way.
static void addChoices(uint32_t width, uint32_t height) {
    addSize(width, height, 1);
    if (width >= CHOICE_WIDTH && height >= CHOICE_HEIGHT && width * 2 <= LONGEST_PICTURE) addSize(width * 2, height * 2, 2);
}

// The one the glass has, which is shown first, what else the monitor can be sent, and every size of these. The picture is made as large or small as the glass.
static void listSizes(uint32_t width, uint32_t height) {
    static const uint16_t usual[][2] = { { 1024, 640 }, { 1024, 768 }, { 1280, 720 }, { 1280, 800 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1600, 1200 },
                                         { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 }, { 2560, 1600 }, { 3840, 2160 } };
    uint32_t scale = width >= FINE_WIDTH && height >= FINE_HEIGHT ? 2 : 1;
    addSize(width, height, scale);
    addChoices(width, height);
    for (uint32_t index = 0; index < monitorModeCount; index++) addChoices(monitorModes[index].width, monitorModes[index].height);
    for (uint32_t index = 0; index < sizeof usual / sizeof usual[0]; index++) addChoices(usual[index][0], usual[index][1]);
    while (displaySizes.sizes[shownSize].width != width || displaySizes.sizes[shownSize].height != height || displaySizes.sizes[shownSize].scale != scale) shownSize++;
}

#ifdef APPLE_SILICON
// iBoot has set up the monitor and says where the picture is.
static int findGlass(void) {
    if (bootArguments.glassAddress && !isUsable((uint32_t)bootArguments.glassWidth, (uint32_t)bootArguments.glassHeight)) startMonitor(SMALLEST_WIDTH, SMALLEST_HEIGHT);
    uint32_t width = (uint32_t)bootArguments.glassWidth, height = (uint32_t)bootArguments.glassHeight, depth = bootArguments.glassDepth & 0xFF;
    uint32_t bytesPerRow = (uint32_t)bootArguments.glassBytesPerRow;
    if (!bootArguments.glassAddress || !isUsable(width, height) || bytesPerRow < width * 4 || (depth != 30 && depth != 32)) {
        kernelPrint("There is no display: iBoot gave %u x %u at %p, %u bits a pixel.\n", (unsigned)width, (unsigned)height, (void *)bootArguments.glassAddress, (unsigned)depth);
        return 0;
    }
    mapGlass(bootArguments.glassAddress, bootArguments.glassAddress + (uint64_t)bytesPerRow * height);
    glass.memory = kernelAddress(bootArguments.glassAddress);
    glass.bytesPerRow = bytesPerRow;
    glass.bytesPerPixel = 4;
    glass.width = (int)width;
    glass.height = (int)height;
    glass.isDeep = depth == 30;
    return 1;
}
#endif

void startDisplay(void) {
#ifdef APPLE_SILICON
    if (!findGlass()) return;
#else
    uint32_t *message = allocatePage();
    if (!message) panic("no memory for the display");
    uint32_t memory = addTag(message, TAG_MEMORY, 2, 0, 0), size = addTag(message, TAG_GET_SIZE, 2, 0, 0);
    int status = askFirmware(message);
    uintptr_t memoryEnd = (uintptr_t)message[memory] + message[memory + 1];
    uint32_t width = message[size], height = message[size + 1];
    releasePage(message);
    if (status < 0) { kernelPrint("The firmware does not answer: no display.\n"); return; }
    if (!isUsable(width, height)) { width = USUAL_WIDTH; height = USUAL_HEIGHT; }
    if (askForGlass(width, height) < 0) return;
    uintptr_t address = physicalAddress(glass.memory);
    videoEnd = (memoryEnd > FIRST_VIDEO_ADDRESS && memoryEnd < address ? memoryEnd : address) & ~(uintptr_t)(LARGE_PAGE - 1);
#if RASPBERRY_PI == 5
    if (glass.bytesPerPixel == 4) monitorModeCount = findHdmiModes(monitorModes);
    if (monitorModeCount) {
        videoEnd -= roomForModes();
        ownGlass = kernelAddress(videoEnd);
        mapLargePages(videoEnd, videoEnd + roomForModes(), BLOCK_GLASS);
    }
#endif
    mapLargePages(FIRST_VIDEO_ADDRESS, videoEnd, BLOCK_MEMORY);
#endif
    PhysicalAddress start, end;
    for (uint32_t index = 0; videoMemoryPart(index, &start, &end); index++) addPictureMemory(start, end);
    listSizes((uint32_t)glass.width, (uint32_t)glass.height);
    placePicture(&first, glass.width, glass.height);
    startMessages(1);
    kernelPrint("Display: %u x %u, %u bits a pixel\n", (unsigned)glass.width, (unsigned)glass.height, (unsigned)glass.bytesPerPixel * 8);
    for (uint32_t index = 0; index < monitorModeCount; index++) kernelPrint("The monitor has %u x %u\n", (unsigned)monitorModes[index].width, (unsigned)monitorModes[index].height);
}
