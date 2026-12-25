// Buffered files and formatted text.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Threads.h"

struct X51Stream {
    int descriptor;
    unsigned char *buffer;
    size_t position, count;     // reading: what is left; writing: count is what waits
    int isWriting, flushesLines, isUnbuffered, isAtEnd, hasFailed, pushedBack;
    pthread_mutex_t lock;       // the same thread can take it again
    FILE *next;
};

static FILE inputStream = { .descriptor = 0, .lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER, .pushedBack = EOF };
static FILE outputStream = { .descriptor = 1, .lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER, .pushedBack = EOF, .isWriting = 1, .flushesLines = -1, .next = &inputStream };
static FILE errorStream = { .descriptor = 2, .lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER, .pushedBack = EOF, .isWriting = 1, .isUnbuffered = 1, .next = &outputStream };
FILE *stdin = &inputStream, *stdout = &outputStream, *stderr = &errorStream;
static FILE *allStreams = &errorStream;
static int listLock;            // is taken while no thread waits for a stream but in fflush(NULL)

static void lock(FILE *stream) { if (hasThreads) pthread_mutex_lock(&stream->lock); }
static void unlock(FILE *stream) { if (hasThreads) pthread_mutex_unlock(&stream->lock); }

// What a stream of another thread was in the middle of never ends in the child.
void lockStreamsForFork(void) { lockWord(&listLock); }
void unlockStreamsAfterFork(int isChild) {
    if (isChild) for (FILE *stream = allStreams; stream; stream = stream->next) if (stream->lock.owner != pthread_self()) { stream->lock.word = stream->lock.depth = 0; stream->lock.owner = NULL; }
    unlockWord(&listLock);
}

FILE *fdopen(int descriptor, const char *mode) {
    FILE *stream = calloc(1, sizeof *stream);
    if (!stream) return NULL;
    stream->descriptor = descriptor;
    stream->pushedBack = EOF;
    stream->isWriting = mode[0] != 'r';
    stream->lock.isRecursive = 1;
    lockWord(&listLock);
    stream->next = allStreams;
    allStreams = stream;
    unlockWord(&listLock);
    return stream;
}

FILE *fopen(const char *path, const char *mode) {
    int isUpdate = strchr(mode, '+') != NULL;
    int flags = mode[0] == 'r' ? (isUpdate ? O_RDWR : O_RDONLY) : (isUpdate ? O_RDWR : O_WRONLY) | O_CREAT | (mode[0] == 'a' ? O_APPEND : O_TRUNC);
    int descriptor = open(path, flags | O_CLOEXEC, 0666);
    if (descriptor < 0) return NULL;
    FILE *stream = fdopen(descriptor, mode);
    if (!stream) close(descriptor);
    return stream;
}

static int flushStream(FILE *stream) {
    if (!stream->isWriting) return 0;
    size_t written = 0;
    while (written < stream->count) {
        ssize_t result = write(stream->descriptor, stream->buffer + written, stream->count - written);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) { stream->hasFailed = 1; stream->count = 0; return EOF; }
        written += (size_t)result;
    }
    stream->count = 0;
    return 0;
}

int fflush(FILE *stream) {
    if (!stream) {
        lockWord(&listLock);
        for (stream = allStreams; stream; stream = stream->next) if (stream->isWriting) fflush(stream);     // one that is read may be waiting for long
        unlockWord(&listLock);
        return 0;
    }
    lock(stream);
    int status = flushStream(stream);
    unlock(stream);
    return status;
}

int fclose(FILE *stream) {
    int status = fflush(stream);
    if (close(stream->descriptor) < 0) status = EOF;
    lockWord(&listLock);
    FILE **link = &allStreams;
    while (*link && *link != stream) link = &(*link)->next;
    if (*link) *link = stream->next;
    unlockWord(&listLock);
    free(stream->buffer);
    if (stream != stdin && stream != stdout && stream != stderr) free(stream);
    return status;
}

static int prepareBuffer(FILE *stream) {
    if (stream->flushesLines < 0) stream->flushesLines = isatty(stream->descriptor);
    if (!stream->buffer && !(stream->buffer = malloc(BUFSIZ))) { stream->hasFailed = 1; return 0; }
    return 1;
}

static size_t fwriteTaken(const void *memory, size_t size, size_t count, FILE *stream) {
    const unsigned char *bytes = memory;
    size_t remaining = size * count;
    if (!prepareBuffer(stream)) return 0;
    if (!stream->isWriting) { // a stream opened for both turns round here
        if (stream->count > stream->position) lseek(stream->descriptor, -(long)(stream->count - stream->position), SEEK_CUR);
        stream->position = stream->count = 0;
        stream->isWriting = 1;
    }
    int endsLine = stream->flushesLines && memchr(bytes, '\n', remaining) != NULL;
    while (remaining) {
        size_t portion = BUFSIZ - stream->count;
        if (portion > remaining) portion = remaining;
        memcpy(stream->buffer + stream->count, bytes, portion);
        stream->count += portion; bytes += portion; remaining -= portion;
        if (stream->count == BUFSIZ && flushStream(stream) < 0) return 0;
    }
    if ((endsLine || stream->isUnbuffered) && flushStream(stream) < 0) return 0;
    return count;
}
size_t fwrite(const void *memory, size_t size, size_t count, FILE *stream) {
    lock(stream);
    size_t result = fwriteTaken(memory, size, count, stream);
    unlock(stream);
    return result;
}

static int fillBuffer(FILE *stream) {
    if (stream->isWriting) { flushStream(stream); stream->isWriting = 0; }
    if (!prepareBuffer(stream)) return 0;
    if (stream == stdin && stdout->flushesLines) fflush(stdout);
    ssize_t count;
    do count = read(stream->descriptor, stream->buffer, BUFSIZ); while (count < 0 && errno == EINTR);
    stream->position = 0;
    stream->count = count > 0 ? (size_t)count : 0;
    if (count == 0) stream->isAtEnd = 1;
    if (count < 0) stream->hasFailed = 1;
    return count > 0;
}

static int fgetcTaken(FILE *stream) {
    if (stream->pushedBack != EOF) { int character = stream->pushedBack; stream->pushedBack = EOF; return character; }
    if ((stream->isWriting || stream->position == stream->count) && !fillBuffer(stream)) return EOF;
    return stream->buffer[stream->position++];
}
int fgetc(FILE *stream) {
    lock(stream);
    int result = fgetcTaken(stream);
    unlock(stream);
    return result;
}
int getchar(void) { return fgetc(stdin); }
int ungetc(int character, FILE *stream) { stream->pushedBack = character; stream->isAtEnd = 0; return character; }

static size_t freadTaken(void *memory, size_t size, size_t count, FILE *stream) {
    unsigned char *bytes = memory;
    size_t wanted = size * count, copied = 0;
    if (wanted && stream->pushedBack != EOF) { bytes[copied++] = (unsigned char)stream->pushedBack; stream->pushedBack = EOF; }
    while (copied < wanted) {
        if ((stream->isWriting || stream->position == stream->count) && !fillBuffer(stream)) break;
        size_t portion = stream->count - stream->position;
        if (portion > wanted - copied) portion = wanted - copied;
        memcpy(bytes + copied, stream->buffer + stream->position, portion);
        stream->position += portion; copied += portion;
    }
    return size ? copied / size : 0;
}
size_t fread(void *memory, size_t size, size_t count, FILE *stream) {
    lock(stream);
    size_t result = freadTaken(memory, size, count, stream);
    unlock(stream);
    return result;
}

static char *fgetsTaken(char *line, int capacity, FILE *stream) {
    int length = 0;
    while (length < capacity - 1) {
        int character = fgetcTaken(stream);
        if (character == EOF) break;
        line[length++] = (char)character;
        if (character == '\n') break;
    }
    if (length == 0) return NULL;
    line[length] = 0;
    return line;
}
char *fgets(char *line, int capacity, FILE *stream) {
    lock(stream);
    char *result = fgetsTaken(line, capacity, stream);
    unlock(stream);
    return result;
}

static long getlineTaken(char **line, size_t *capacity, FILE *stream) {
    size_t length = 0;
    for (;;) {
        int character = fgetcTaken(stream);
        if (character == EOF) break;
        if (length + 2 > *capacity) {
            size_t grown = *capacity ? *capacity * 2 : 128;
            char *moved = realloc(*line, grown);
            if (!moved) return -1;
            *line = moved; *capacity = grown;
        }
        (*line)[length++] = (char)character;
        if (character == '\n') break;
    }
    if (length == 0) return -1;
    (*line)[length] = 0;
    return (long)length;
}
long getline(char **line, size_t *capacity, FILE *stream) {
    lock(stream);
    long result = getlineTaken(line, capacity, stream);
    unlock(stream);
    return result;
}

int fputc(int character, FILE *stream) { unsigned char byte = (unsigned char)character; return fwrite(&byte, 1, 1, stream) == 1 ? byte : EOF; }
int putchar(int character) { return fputc(character, stdout); }
int fputs(const char *text, FILE *stream) { size_t length = strlen(text); return length == 0 || fwrite(text, 1, length, stream) == length ? 0 : EOF; }
int puts(const char *text) {
    lock(stdout);
    int result = fputs(text, stdout) < 0 || putchar('\n') < 0 ? EOF : 0;
    unlock(stdout);
    return result;
}
static int fseekTaken(FILE *stream, long offset, int origin) {
    if (stream->isWriting) fflush(stream);
    else if (origin == SEEK_CUR) offset -= (long)(stream->count - stream->position);
    stream->position = stream->count = 0;
    stream->pushedBack = EOF;
    stream->isAtEnd = 0;
    return lseek(stream->descriptor, offset, origin) < 0 ? -1 : 0;
}
int fseek(FILE *stream, long offset, int origin) {
    lock(stream);
    int result = fseekTaken(stream, offset, origin);
    unlock(stream);
    return result;
}
long ftell(FILE *stream) {
    long position = lseek(stream->descriptor, 0, SEEK_CUR);
    return stream->isWriting ? position + (long)stream->count : position - (long)(stream->count - stream->position);
}
int feof(FILE *stream) { return stream->isAtEnd; }
int ferror(FILE *stream) { return stream->hasFailed; }
int fileno(FILE *stream) { return stream->descriptor; }

// MARK: - Formatting

typedef struct { FILE *stream; char *text; size_t capacity, length; } Output;

static void put(Output *output, const char *bytes, size_t count) {
    if (output->stream) fwrite(bytes, 1, count, output->stream);
    else for (size_t index = 0; index < count; index++) if (output->length + index + 1 < output->capacity) output->text[output->length + index] = bytes[index];
    output->length += count;
}
static void pad(Output *output, char character, int count) { while (count-- > 0) put(output, &character, 1); }

static void putField(Output *output, const char *sign, const char *body, int length, int width, int isLeft, int isZeroed) {
    int signLength = (int)strlen(sign), padding = width - length - signLength;
    if (!isLeft && !isZeroed) pad(output, ' ', padding);
    put(output, sign, (size_t)signLength);
    if (!isLeft && isZeroed) pad(output, '0', padding);
    put(output, body, (size_t)length);
    if (isLeft) pad(output, ' ', padding);
}

// Writes `value` >= 0 with `precision` decimals; the length.
static int formatDecimal(char *text, double value, int precision) {
    if (value != value) { memcpy(text, "nan", 3); return 3; }
    if (value > 1e300) { memcpy(text, "inf", 3); return 3; }
    double rounding = 0.5;
    for (int place = 0; place < precision; place++) rounding /= 10;
    value += rounding;
    double scale = 1;
    int length = 0;
    while (value / scale >= 10) scale *= 10;
    for (; scale >= 1; scale /= 10) {
        int digit = (int)(value / scale);
        if (digit > 9) digit = 9;
        text[length++] = (char)('0' + digit);
        value -= digit * scale;
        if (length > 300) break;
    }
    if (precision) text[length++] = '.';
    while (precision--) {
        value *= 10;
        int digit = (int)value;
        if (digit > 9) digit = 9;
        text[length++] = (char)('0' + digit);
        value -= digit;
    }
    return length;
}

static int formatGeneral(char *text, double value, int precision) {
    int exponent = 0;
    if (precision == 0) precision = 1;
    if (value != value || value > 1e300) return formatDecimal(text, value, 0);
    double scaled = value;
    if (value > 0) {
        while (scaled >= 10) { scaled /= 10; exponent++; }
        while (scaled < 1) { scaled *= 10; exponent--; }
    }
    int usesExponent = exponent < -4 || exponent >= precision;
    int length = formatDecimal(text, usesExponent ? scaled : value, usesExponent ? precision - 1 : precision - 1 - exponent);
    if (memchr(text, '.', (size_t)length)) {
        while (text[length - 1] == '0') length--;
        if (text[length - 1] == '.') length--;
    }
    if (usesExponent) length += snprintf(text + length, 8, "e%c%02d", exponent < 0 ? '-' : '+', exponent < 0 ? -exponent : exponent);
    return length;
}

static void format(Output *output, const char *pattern, va_list arguments) {
    for (;;) {
        size_t plain = strcspn(pattern, "%");
        put(output, pattern, plain);
        pattern += plain;
        if (!*pattern++) return;
        int isLeft = 0, isZeroed = 0, showsPlus = 0, showsSpace = 0, isAlternate = 0;
        for (;; pattern++) {
            if (*pattern == '-') isLeft = 1; else if (*pattern == '0') isZeroed = 1; else if (*pattern == '+') showsPlus = 1;
            else if (*pattern == ' ') showsSpace = 1; else if (*pattern == '#') isAlternate = 1; else break;
        }
        int width = 0, precision = -1, longCount = 0;    // long and size_t are as wide as each other
        if (*pattern == '*') { width = va_arg(arguments, int); pattern++; if (width < 0) { isLeft = 1; width = -width; } }
        else while (*pattern >= '0' && *pattern <= '9') width = width * 10 + (*pattern++ - '0');
        if (*pattern == '.') {
            pattern++;
            precision = 0;
            if (*pattern == '*') { precision = va_arg(arguments, int); pattern++; }
            else while (*pattern >= '0' && *pattern <= '9') precision = precision * 10 + (*pattern++ - '0');
        }
        while (*pattern == 'l' || *pattern == 'h' || *pattern == 'z') if (*pattern++ != 'h') longCount++;
        char conversion = *pattern++, body[340];
        const char *sign = "";
        switch (conversion) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p': {
            uint64_t value;
            if (conversion == 'd' || conversion == 'i') {
                int64_t number = longCount > 1 ? va_arg(arguments, long long) : longCount ? va_arg(arguments, long) : va_arg(arguments, int);
                sign = number < 0 ? "-" : showsPlus ? "+" : showsSpace ? " " : "";
                value = number < 0 ? 0 - (uint64_t)number : (uint64_t)number;
            } else {
                value = conversion == 'p' ? (uintptr_t)va_arg(arguments, void *) : longCount > 1 ? va_arg(arguments, unsigned long long) : longCount ? va_arg(arguments, unsigned long) : va_arg(arguments, unsigned);
            }
            uint32_t base = conversion == 'x' || conversion == 'X' || conversion == 'p' ? 16 : conversion == 'o' ? 8 : 10;
            if (conversion == 'p' || (isAlternate && base == 16 && value)) sign = "0x";
            char *digit = body + sizeof body;
            const char *digits = conversion == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            do { *--digit = digits[value % base]; value /= base; } while (value);
            while (body + sizeof body - digit < precision && digit > body) *--digit = '0';
            putField(output, sign, digit, (int)(body + sizeof body - digit), width, isLeft, isZeroed && precision < 0);
            break;
        }
        case 'c': body[0] = (char)va_arg(arguments, int); putField(output, "", body, 1, width, isLeft, 0); break;
        case 's': {
            const char *text = va_arg(arguments, const char *);
            if (!text) text = "(null)";
            putField(output, "", text, (int)(precision >= 0 ? strnlen(text, (size_t)precision) : strlen(text)), width, isLeft, 0);
            break;
        }
        case 'f': case 'g': {
            double value = va_arg(arguments, double);
            sign = value < 0 ? "-" : showsPlus ? "+" : showsSpace ? " " : "";
            if (value < 0) value = -value;
            if (precision < 0) precision = 6;
            if (precision > 20) precision = 20;
            putField(output, sign, body, conversion == 'f' ? formatDecimal(body, value, precision) : formatGeneral(body, value, precision), width, isLeft, isZeroed);
            break;
        }
        case 0: return;
        default: put(output, &conversion, 1);
        }
    }
}

static int vfprintfTaken(FILE *stream, const char *pattern, va_list arguments) {
    if (stream->isUnbuffered) { // one write, not one for each piece
        char text[512];
        va_list copy;
        va_copy(copy, arguments);
        int length = vsnprintf(text, sizeof text, pattern, copy);
        va_end(copy);
        if (length < (int)sizeof text) { fwrite(text, 1, (size_t)length, stream); return length; }
    }
    Output output = { stream, NULL, 0, 0 };
    format(&output, pattern, arguments);
    return (int)output.length;
}
int vfprintf(FILE *stream, const char *pattern, va_list arguments) {
    lock(stream);
    int result = vfprintfTaken(stream, pattern, arguments);
    unlock(stream);
    return result;
}
int vsnprintf(char *text, size_t capacity, const char *pattern, va_list arguments) {
    Output output = { NULL, text, capacity, 0 };
    format(&output, pattern, arguments);
    if (capacity) text[output.length < capacity ? output.length : capacity - 1] = 0;
    return (int)output.length;
}
int printf(const char *pattern, ...) { va_list arguments; va_start(arguments, pattern); int length = vfprintf(stdout, pattern, arguments); va_end(arguments); return length; }
int fprintf(FILE *stream, const char *pattern, ...) { va_list arguments; va_start(arguments, pattern); int length = vfprintf(stream, pattern, arguments); va_end(arguments); return length; }
int snprintf(char *text, size_t capacity, const char *pattern, ...) { va_list arguments; va_start(arguments, pattern); int length = vsnprintf(text, capacity, pattern, arguments); va_end(arguments); return length; }
void perror(const char *what) { fprintf(stderr, "%s: %s\n", what, strerror(errno)); }
