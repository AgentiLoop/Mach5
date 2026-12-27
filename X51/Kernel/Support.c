// The few library routines the kernel needs, and printing to the serial console.
#include "Kernel.h"

void *memcpy(void *destination, const void *source, size_t count) {
    uint8_t *to = destination;
    const uint8_t *from = source;
    if (count >= 32) {
        while ((uintptr_t)to & 3) { *to++ = *from++; count--; }
        uint32_t *toWords = (uint32_t *)to;
        const uint32_t *fromWords = (const uint32_t *)from; // the processor loads misaligned words
        for (; count >= 32; count -= 32, toWords += 8, fromWords += 8) {
            toWords[0] = fromWords[0]; toWords[1] = fromWords[1]; toWords[2] = fromWords[2]; toWords[3] = fromWords[3];
            toWords[4] = fromWords[4]; toWords[5] = fromWords[5]; toWords[6] = fromWords[6]; toWords[7] = fromWords[7];
        }
        to = (uint8_t *)toWords; from = (const uint8_t *)fromWords;
    }
    while (count--) *to++ = *from++;
    return destination;
}

void *memmove(void *destination, const void *source, size_t count) {
    if ((uintptr_t)destination - (uintptr_t)source >= count) return memcpy(destination, source, count);
    uint8_t *to = (uint8_t *)destination + count;
    const uint8_t *from = (const uint8_t *)source + count;
    while (count--) *--to = *--from;
    return destination;
}

void *memset(void *destination, int value, size_t count) {
    uint8_t *to = destination;
    uint32_t pattern = (uint8_t)value * 0x01010101u;
    while (count && (uintptr_t)to & 3) { *to++ = (uint8_t)value; count--; }
    uint32_t *words = (uint32_t *)to;
    for (; count >= 16; count -= 16, words += 4) { words[0] = pattern; words[1] = pattern; words[2] = pattern; words[3] = pattern; }
    to = (uint8_t *)words;
    while (count--) *to++ = (uint8_t)value;
    return destination;
}

int memcmp(const void *left, const void *right, size_t count) {
    const uint8_t *leftBytes = left, *rightBytes = right;
    for (; count--; leftBytes++, rightBytes++) if (*leftBytes != *rightBytes) return *leftBytes - *rightBytes;
    return 0;
}

size_t strlen(const char *text) { size_t length = 0; while (text[length]) length++; return length; }
int strcmp(const char *left, const char *right) {
    while (*left && *left == *right) { left++; right++; }
    return (uint8_t)*left - (uint8_t)*right;
}
void copyText(char *destination, const char *source, size_t capacity) {
    size_t length = 0;
    while (length + 1 < capacity && source[length]) { destination[length] = source[length]; length++; }
    destination[length] = 0;
}

// 64-bit division, which the compiler calls for by these names.
static uint64_t divide(uint64_t dividend, uint64_t divisor, uint64_t *remainder) {
    uint64_t quotient = 0, partial = 0;
    if (dividend >> 32 == 0 && divisor >> 32 == 0) {
        *remainder = (uint32_t)dividend % (uint32_t)divisor;
        return (uint32_t)dividend / (uint32_t)divisor;
    }
    for (int bit = 63; bit >= 0; bit--) {
        partial = partial << 1 | (dividend >> bit & 1);
        if (partial >= divisor) { partial -= divisor; quotient |= 1ull << bit; }
    }
    *remainder = partial;
    return quotient;
}
uint64_t __udivdi3(uint64_t dividend, uint64_t divisor) { uint64_t remainder; return divide(dividend, divisor, &remainder); }
uint64_t __umoddi3(uint64_t dividend, uint64_t divisor) { uint64_t remainder; divide(dividend, divisor, &remainder); return remainder; }

static char *textPlace;         // where characters go instead, for formatText
static uint32_t textLeft;

// What the kernel itself has said last, for /dev/messages.
#define KEPT_MESSAGES 16384u
static uint8_t keptMessages[KEPT_MESSAGES];
static uint32_t messageBytes;           // of all that was ever said

int readMessages(uint8_t *bytes, uint32_t capacity, uint32_t *position) {
    if (messageBytes > KEPT_MESSAGES && *position < messageBytes - KEPT_MESSAGES) *position = messageBytes - KEPT_MESSAGES;
    uint32_t count = 0;
    while (count < capacity && *position < messageBytes) bytes[count++] = keptMessages[(*position)++ % KEPT_MESSAGES];
    return (int)count;
}

static void printCharacter(char character) {
    if (!textPlace) { keptMessages[messageBytes++ % KEPT_MESSAGES] = (uint8_t)character; printByte((uint8_t)character); return; }
    if (textLeft) { *textPlace++ = character; textLeft--; }
}

static void printNumber(uintptr_t number, uint32_t base, int minimumDigits) {
    char digits[24];
    int count = 0;
    do { digits[count++] = "0123456789abcdef"[number % base]; number /= base; } while (number);
    while (count < minimumDigits) digits[count++] = '0';
    while (count) printCharacter(digits[--count]);
}

#define MOST_DIGITS 20
static void printWithArguments(const char *format, va_list arguments) {
    for (; *format; format++) {
        if (*format != '%') { printCharacter(*format); continue; }
        int digits = 0;         // at least so many, as in %04x
        while (*++format >= '0' && *format <= '9') digits = digits * 10 + *format - '0';
        if (digits > MOST_DIGITS) digits = MOST_DIGITS;
        switch (*format) {
        case 's': { const char *text = va_arg(arguments, const char *); while (*text) printCharacter(*text++); break; }
        case 'd': {
            int number = va_arg(arguments, int);
            if (number < 0) printCharacter('-');
            printNumber(number < 0 ? 0u - (uint32_t)number : (uint32_t)number, 10, digits ? digits : 1);
            break;
        }
        case 'u': printNumber(va_arg(arguments, uint32_t), 10, digits ? digits : 1); break;
        case 'x': printNumber(va_arg(arguments, uint32_t), 16, digits ? digits : 8); break;
        case 'p': printNumber((uintptr_t)va_arg(arguments, void *), 16, 8); break;
        default: printCharacter(*format);
        }
    }
}

void kernelPrint(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    printWithArguments(format, arguments);
    va_end(arguments);
}

int formatText(char *text, uint32_t capacity, const char *format, ...) {
    va_list arguments;
    if (capacity == 0) return 0;
    textPlace = text;
    textLeft = capacity - 1;
    va_start(arguments, format);
    printWithArguments(format, arguments);
    va_end(arguments);
    char *end = textPlace;
    textPlace = NULL;
    *end = 0;
    return (int)(end - text);
}

void panic(const char *format, ...) {
    va_list arguments;
    textPlace = NULL;
    prepareToPanic();
    kernelPrint("\nX51 kernel panic: ");
    va_start(arguments, format);
    printWithArguments(format, arguments);
    va_end(arguments);
    if (currentProcess) kernelPrint("\nwhile running %s (%d)", currentProcess->name, (int)currentProcess->identifier);
    kernelPrint("\n");
    uintptr_t *frame = __builtin_frame_address(0);
    for (int depth = 0; depth < 12 && (uintptr_t)frame > KERNEL_BASE && ((uintptr_t)frame & 3) == 0; depth++) {
        kernelPrint("  %p\n", (void *)frame[1]);
        frame = (uintptr_t *)frame[0];
    }
    endPanic();
}
