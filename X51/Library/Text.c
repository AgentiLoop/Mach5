// Text and memory, and the names of errors and signals.
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
// Here they are made.
#undef memcpy
#undef memmove
#undef memset
#undef memcmp
#undef strlen

void *memcpy(void *destination, const void *source, size_t count) {
    uint8_t *to = destination;
    const uint8_t *from = source;
    if (count >= 32) {
        while ((uintptr_t)to & 3) { *to++ = *from++; count--; }
        uint32_t *toWords = (uint32_t *)to;
        const uint32_t *fromWords = (const uint32_t *)from; // the processor loads misaligned words
        for (; count >= 32; count -= 32, toWords += 8, fromWords += 8) {
            // All are read before one is written, so that the compiler can take them together.
            uint32_t a = fromWords[0], b = fromWords[1], c = fromWords[2], d = fromWords[3], e = fromWords[4], f = fromWords[5], g = fromWords[6], h = fromWords[7];
            toWords[0] = a; toWords[1] = b; toWords[2] = c; toWords[3] = d;
            toWords[4] = e; toWords[5] = f; toWords[6] = g; toWords[7] = h;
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
void *memchr(const void *memory, int value, size_t count) {
    for (const uint8_t *byte = memory; count--; byte++) if (*byte == (uint8_t)value) return (void *)byte;
    return NULL;
}
size_t strlen(const char *text) { size_t length = 0; while (text[length]) length++; return length; }
size_t strnlen(const char *text, size_t limit) { size_t length = 0; while (length < limit && text[length]) length++; return length; }
int strcmp(const char *left, const char *right) {
    while (*left && *left == *right) { left++; right++; }
    return (uint8_t)*left - (uint8_t)*right;
}
int strncmp(const char *left, const char *right, size_t limit) {
    for (; limit--; left++, right++) if (*left != *right || !*left) return (uint8_t)*left - (uint8_t)*right;
    return 0;
}
int strncasecmp(const char *left, const char *right, size_t count) {
    int difference = 0;
    for (; count && !(difference = tolower((unsigned char)*left) - tolower((unsigned char)*right)) && *left; count--) { left++; right++; }
    return difference;
}
int strcasecmp(const char *left, const char *right) {
    while (*left && tolower(*left) == tolower(*right)) { left++; right++; }
    return tolower((uint8_t)*left) - tolower((uint8_t)*right);
}
char *strcpy(char *destination, const char *source) { memcpy(destination, source, strlen(source) + 1); return destination; }
char *strncpy(char *destination, const char *source, size_t limit) {
    size_t length = strnlen(source, limit);
    memcpy(destination, source, length);
    memset(destination + length, 0, limit - length);
    return destination;
}
char *strcat(char *destination, const char *source) { strcpy(destination + strlen(destination), source); return destination; }
size_t strlcpy(char *destination, const char *source, size_t capacity) {
    size_t length = strlen(source);
    if (capacity) {
        size_t copied = length < capacity ? length : capacity - 1;
        memcpy(destination, source, copied);
        destination[copied] = 0;
    }
    return length;
}
size_t strlcat(char *destination, const char *source, size_t capacity) {
    size_t used = strnlen(destination, capacity);
    return used + strlcpy(destination + used, source, capacity - used);
}
char *strchr(const char *text, int character) {
    for (;; text++) { if (*text == (char)character) return (char *)text; if (!*text) return NULL; }
}
char *strrchr(const char *text, int character) {
    const char *found = NULL;
    for (;; text++) { if (*text == (char)character) found = text; if (!*text) return (char *)found; }
}
char *strstr(const char *text, const char *wanted) {
    size_t length = strlen(wanted);
    for (;; text++) { if (strncmp(text, wanted, length) == 0) return (char *)text; if (!*text) return NULL; }
}
size_t strspn(const char *text, const char *accepted) { size_t length = 0; while (text[length] && strchr(accepted, text[length])) length++; return length; }
size_t strcspn(const char *text, const char *rejected) { size_t length = 0; while (text[length] && !strchr(rejected, text[length])) length++; return length; }
char *strpbrk(const char *text, const char *wanted) { text += strcspn(text, wanted); return *text ? (char *)text : NULL; }
char *strndup(const char *text, size_t limit) {
    size_t length = strnlen(text, limit);
    char *copy = malloc(length + 1);
    if (!copy) return NULL;
    memcpy(copy, text, length);
    copy[length] = 0;
    return copy;
}
char *strdup(const char *text) { return strndup(text, strlen(text)); }

char *strerror(int error) {
    switch (error) {
    case 0: return "No error";
    case X51ErrorNotPermitted: return "Not permitted";
    case X51ErrorNotFound: return "No such file or directory";
    case X51ErrorNoSuchProcess: return "No such process";
    case X51ErrorInterrupted: return "Interrupted";
    case X51ErrorDevice: return "Device error";
    case X51ErrorArgumentsTooLong: return "Arguments too long";
    case X51ErrorNotExecutable: return "Not a program X51 can run";
    case X51ErrorBadDescriptor: return "Not an open file";
    case X51ErrorNoChildren: return "No child processes";
    case X51ErrorWouldBlock: return "Not ready";
    case X51ErrorOutOfMemory: return "Out of memory";
    case X51ErrorAccessDenied: return "Permission denied";
    case X51ErrorBadAddress: return "Bad address";
    case X51ErrorBusy: return "In use";
    case X51ErrorExists: return "Already exists";
    case X51ErrorNotDirectory: return "Not a directory";
    case X51ErrorIsDirectory: return "Is a directory";
    case X51ErrorInvalid: return "Invalid argument";
    case X51ErrorTooManyFiles: return "Too many open files";
    case X51ErrorNotTerminal: return "Not a terminal";
    case X51ErrorFileTooLarge: return "File too large";
    case X51ErrorNoSpace: return "No space left on the volume";
    case X51ErrorCannotSeek: return "Cannot seek";
    case X51ErrorReadOnly: return "Read-only";
    case X51ErrorTooManyLinks: return "Too many links";
    case X51ErrorBrokenPipe: return "Broken pipe";
    case X51ErrorNameTooLong: return "Name too long";
    case X51ErrorNotSupported: return "Not supported";
    case X51ErrorNotEmpty: return "Directory not empty";
    case X51ErrorTooManySymbolicLinks: return "Too many symbolic links";
    case X51ErrorNoAttribute: return "No such attribute";
    case X51ErrorDamaged: return "The volume is damaged here";
    case X51ErrorMessageTooLong: return "Message too long";
    case X51ErrorNoNetwork: return "No network";
    case X51ErrorNotSecure: return "No secure connection";
    case X51ErrorConnectionLost: return "The other side broke the connection";
    case X51ErrorNotConnected: return "Not connected";
    case X51ErrorTimedOut: return "No answer in time";
    case X51ErrorRefused: return "Connection refused";
    case X51ErrorUnreachable: return "Cannot be reached";
    default: return "Unknown error";
    }
}

const char *strsignal(int number) {
    switch (number) {
    case SIGHUP: return "Hung up";
    case SIGINT: return "Interrupted";
    case SIGQUIT: return "Quit";
    case SIGILL: return "Illegal instruction";
    case X51SignalTrap: return "Trap";
    case SIGABRT: return "Aborted";
    case SIGFPE: return "Arithmetic error";
    case SIGKILL: return "Killed";
    case SIGSEGV: return "Bad address";
    case SIGPIPE: return "Broken pipe";
    case SIGTERM: return "Terminated";
    default: return "Signal";
    }
}
