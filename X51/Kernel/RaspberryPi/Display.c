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
#define CHOICE_WIDTH            1920u       // and from here on that can be chosen: the desktop still has room with half as many points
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
static int pictureWidth, pictureHeight;     // also when none is shown: the display's size, as programs know it
static struct { Area area; int isStretched, isWhole, stepX, stepY; } frame;     // where on the glass it is; the steps are 65536ths of its pixels
static struct X51DisplaySizes displaySizes;
static uint32_t shownSize;         // which of them
static const struct X51PointerImage *pointer;
static int pointerX, pointerY;
static int isFlipping;              // the monitor is sent the picture itself: nothing goes to the glass
static const uint8_t *pictureBefore;        // the other one of the two that take turns then, or NULL
typedef struct { uint32_t read[LARGEST_WIDTH], stretched[2][LARGEST_WIDTH], made[LARGEST_WIDTH]; } __attribute__((aligned(8))) RowBuffers;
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
static Area wholePicture(void) { return (Area){ 0, 0, pictureWidth, pictureHeight }; }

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

// Part of a row of the picture with the pointer above it, from `left` on: where it is, or in the buffer.
static const uint32_t *readPictureRow(const uint8_t *shown, uint32_t *buffer, int y, int left, int right) {
    const uint32_t *from = (const uint32_t *)(shown + (size_t)y * pictureBytesPerRow) + left;
    Area whole = pointerArea(), covered = commonPart((Area){ left, y, right, y + 1 }, whole);
    if (isNothing(covered)) return from;
    const uint32_t *image = pointer->pixels + (y - whole.top) * (int)pointer->size;
    memcpy(buffer, from, (size_t)(right - left) * 4);
    for (int x = covered.left; x < covered.right; x++) buffer[x - left] = blendPointer(image[x - whole.left], buffer[x - left]);
    return buffer;
}

// Where in the picture a pixel of the frame is taken from, in 65536ths: between two pixels, or if each is
// several on the glass from one, so that it stays sharp.
static int placeInPicture(int place, int step, int count) {
    int from = place * step + step / 2 - (frame.isWhole ? 0 : 0x8000), last = (count - 1) << 16;
    if (frame.isWhole) from &= ~0xFFFF;
    return from < 0 ? 0 : from > last ? last : from;
}

#define EVERY_SECOND_BYTE 0x00FF00FF00FF00FFull
static uint64_t mix(uint64_t first, uint64_t second, uint32_t weight) {    // of the second, in 256ths; two pixels
    uint64_t low = (first & EVERY_SECOND_BYTE) * (256 - weight) + (second & EVERY_SECOND_BYTE) * weight;
    uint64_t high = (first >> 8 & EVERY_SECOND_BYTE) * (256 - weight) + (second >> 8 & EVERY_SECOND_BYTE) * weight;
    return (low >> 8 & EVERY_SECOND_BYTE) | (high & ~EVERY_SECOND_BYTE);
}

static void stretchRow(const uint8_t *shown, RowBuffers *buffers, uint32_t *to, int y, int left, int right) {
    int first = placeInPicture(left, frame.stepX, pictureWidth) >> 16, end = (placeInPicture(right - 1, frame.stepX, pictureWidth) >> 16) + 2;
    const uint32_t *from = readPictureRow(shown, buffers->read, y, first, end > pictureWidth ? pictureWidth : end) - first;
    for (int x = left; x < right; x++) {
        int place = placeInPicture(x, frame.stepX, pictureWidth);
        uint32_t weight = (uint32_t)place >> 8 & 255, one = from[place >> 16];
        *to++ = weight ? (uint32_t)mix(one, from[(place >> 16) + 1], weight) : one;
    }
}

static void bringRowsToGlass(Area area) { // of the glass, and within the frame
    RowBuffers *buffers = &rowBuffers[processorNumber()];
    int count = area.right - area.left, left = area.left - frame.area.left, stretched[2] = { -1, -1 };
    const uint8_t *shown = picture;
    if (!shown) memset(buffers->made, 0, sizeof buffers->made);
    for (int y = area.top; y < area.bottom && picture == shown; y++) {      // it only changes when another processor stops X51
        const uint32_t *from = buffers->made;
        if (shown && !frame.isStretched) from = readPictureRow(shown, buffers->read, y, area.left, area.right);
        else if (shown) {
            int place = placeInPicture(y - frame.area.top, frame.stepY, pictureHeight), row = place >> 16;
            uint32_t weight = (uint32_t)place >> 8 & 255;
            for (int needed = row; needed <= row + (weight != 0); needed++) {       // most rows are needed again for the next
                if (stretched[needed & 1] == needed) continue;
                stretchRow(shown, buffers, buffers->stretched[needed & 1], needed, left, left + count);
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
        copyRow(glass.memory + (size_t)y * glass.bytesPerRow + (size_t)area.left * glass.bytesPerPixel, from, count);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

// What of the glass shows a part of the picture. Between two of its pixels both are mixed, so it is a little more.
static Area placeOnGlass(Area area) {
    area = commonPart(area, wholePicture());
    if (!frame.isStretched || isNothing(area)) return area;
    int width = frame.area.right - frame.area.left, height = frame.area.bottom - frame.area.top;
    Area place = { frame.area.left + (area.left - 1) * width / pictureWidth - 1, frame.area.top + (area.top - 1) * height / pictureHeight - 1,
                   frame.area.left + (area.right + 1) * width / pictureWidth + 2, frame.area.top + (area.bottom + 1) * height / pictureHeight + 2 };
    return commonPart(place, frame.area);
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
int pictureCanFlip(void) { return picture && !frame.isStretched && glass.bytesPerPixel == 4 && monitorModeCount && findRoomForLayers(); }
int flipPicture(uintptr_t address, uint32_t bytesPerRow, const DisplayPart *parts, uint32_t partCount) {
    const uint8_t *next = kernelAddress(address);
    HdmiLayer wanted[2 + X51_DISPLAY_PARTS] = { { 0, 0, (uint32_t)pictureWidth, (uint32_t)pictureHeight, (uint32_t)address, bytesPerRow, 1 } };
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
    area = placeOnGlass(area);
    if (glass.memory && !isNothing(area)) bringRowsToGlass(area);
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
    area = placeOnGlass(area);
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
static void placePicture(int width, int height) {
    int frameWidth = glass.width, frameHeight = glass.height;
    if (width * glass.height > height * glass.width) frameHeight = (height * glass.width + width / 2) / width;
    else frameWidth = (width * glass.height + height / 2) / height;
    if (glass.width - frameWidth < 4) frameWidth = glass.width;         // 1366 x 768 is not quite 16 to 9
    if (glass.height - frameHeight < 4) frameHeight = glass.height;
    int left = (glass.width - frameWidth) / 2, top = (glass.height - frameHeight) / 2;
    pictureWidth = width;
    pictureHeight = height;
    frame.area = (Area){ left, top, left + frameWidth, top + frameHeight };
    frame.isStretched = width != glass.width || height != glass.height;
    frame.isWhole = frameWidth % width == 0 && frameHeight % height == 0;
    frame.stepX = (width << 16) / frameWidth;
    frame.stepY = (height << 16) / frameHeight;
}

// MARK: - Without a picture: the kernel's messages (Messages.c)

void readGlassSize(uint32_t *width, uint32_t *height) { *width = (uint32_t)glass.width; *height = (uint32_t)glass.height; }
void clearGlass(void) {
    stopFlipping();
    picture = NULL;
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

void prepareToPanic(void) { if (glass.memory) startMessages(); }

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
#ifndef APPLE_SILICON
    if (GLASS_CAN_CHANGE && (width != glass.width || height != glass.height)) changeGlass((uint32_t)width, (uint32_t)height);
#endif
#if RASPBERRY_PI == 5
    sendSizeFor((uint32_t)width, (uint32_t)height);
#endif
    placePicture(width, height);
    picture = kernelAddress(address);
    pictureBytesPerRow = bytesPerRow;
    Area all = wholeGlass(), shown = frame.area;
    blacken((Area){ 0, 0, all.right, shown.top });
    blacken((Area){ 0, shown.bottom, all.right, all.bottom });
    blacken((Area){ 0, shown.top, shown.left, shown.bottom });
    blacken((Area){ shown.right, shown.top, all.right, shown.bottom });
    bringToGlass(wholePicture());
}
void hidePicture(void) {
    stopFlipping();
    picture = NULL;
    blacken(wholeGlass());
}

int pictureIsStretched(void) { return frame.isStretched; }

void showPointer(const struct X51PointerImage *image) {
    Area before = pointerArea();
    pointer = image;
    settleRows((const uint8_t *)image->pixels, image->size * 4, (Area){ 0, 0, (int)image->size, (int)image->size });
    if (isFlipping) sendLayers();
    bringToGlass(before);
    bringToGlass(pointerArea());
}
void hidePointer(void) {
    Area before = pointerArea();
    pointer = NULL;
    if (isFlipping) sendLayers();
    bringToGlass(before);
}
void movePointer(uint32_t x, uint32_t y) {
    Area before = pointerArea();
    pointerX = (int)x;
    pointerY = (int)y;
    if (isFlipping) sendLayers();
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
    uint8_t *memory = kernelAddress(MEMORY_START);
    const uint8_t *aim = isFlipping ? pictureBefore : picture;     // what is drawn in it is to be seen
    size_t start = aim ? (size_t)(aim - memory) : 0, length = (size_t)pictureBytesPerRow * (size_t)pictureHeight;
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
        Area drawn = wholePicture();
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
    else if (picture) bringToGlassTogether(changed);
    finishBands();
    enterKernel();
    giveBackFloatingPoint();
}
void runDrawListAsleep(const struct X51DrawCommand *list, uint32_t commandCount) { runDrawList(list, commandCount); }

// MARK: - Start

static void listSize(uint32_t width, uint32_t height) {
    for (uint32_t scale = 1; scale <= (width >= CHOICE_WIDTH && height >= CHOICE_HEIGHT ? 2u : 1u); scale++) {
        displaySizes.sizes[displaySizes.count].width = width;
        displaySizes.sizes[displaySizes.count].height = height;
        displaySizes.sizes[displaySizes.count++].scale = scale;
    }
}

typedef struct { uint32_t width, height; } Size;
static uint32_t entriesOf(Size size) { return size.width >= CHOICE_WIDTH && size.height >= CHOICE_HEIGHT ? 2 : 1; }

// Adds it in its place, by width and then height, if it is not there and there is room for it.
static void addSize(Size *sizes, uint32_t *count, uint32_t width, uint32_t height) {
    Size size = { width, height };
    uint32_t place = 0, entries = entriesOf(size);
    for (uint32_t index = 0; index < *count; index++) {
        if (sizes[index].width == width && sizes[index].height == height) return;
        if (sizes[index].width < width || (sizes[index].width == width && sizes[index].height < height)) place = index + 1;
        entries += entriesOf(sizes[index]);
    }
    if (entries > X51_DISPLAY_SIZE_LIMIT) return;
    for (uint32_t index = *count; index > place; index--) sizes[index] = sizes[index - 1];
    sizes[place] = size;
    ++*count;
}

// The one the glass has, which is shown first, what else the monitor can be sent, and every size of these. The picture is made as large or small as the glass.
static void listSizes(uint32_t width, uint32_t height) {
    static const uint16_t usual[][2] = { { 1024, 640 }, { 1024, 768 }, { 1280, 720 }, { 1280, 800 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1600, 1200 },
                                         { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 }, { 2560, 1600 }, { 3840, 2160 } };
    Size sizes[X51_DISPLAY_SIZE_LIMIT];
    uint32_t count = 0;
    addSize(sizes, &count, width, height);
    for (uint32_t index = 0; index < monitorModeCount; index++) addSize(sizes, &count, monitorModes[index].width, monitorModes[index].height);
    for (uint32_t index = 0; index < sizeof usual / sizeof usual[0]; index++) addSize(sizes, &count, usual[index][0], usual[index][1]);
    for (uint32_t index = 0; index < count; index++) {
        listSize(sizes[index].width, sizes[index].height);
        if (sizes[index].width == width && sizes[index].height == height) shownSize = displaySizes.count - (width >= FINE_WIDTH && height >= FINE_HEIGHT ? 1 : entriesOf(sizes[index]));
    }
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
    placePicture(glass.width, glass.height);
    startMessages();
    kernelPrint("Display: %u x %u, %u bits a pixel\n", (unsigned)glass.width, (unsigned)glass.height, (unsigned)glass.bytesPerPixel * 8);
    for (uint32_t index = 0; index < monitorModeCount; index++) kernelPrint("The monitor has %u x %u\n", (unsigned)monitorModes[index].width, (unsigned)monitorModes[index].height);
}
