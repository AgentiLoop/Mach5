// The .zip format: files one after another, each with a head and packed by itself, and at the end a
// list of them all, which is what counts. Numbers have their lowest byte first.
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "Archive.h"

#define FILE_MARK 0x04034B50u
#define FILE_HEAD 30u
#define LIST_MARK 0x02014B50u
#define LIST_HEAD 46u
#define END_MARK 0x06054B50u
#define END_HEAD 22u
#define LONGEST_COMMENT 65535u
#define LARGEST_ARCHIVE 0x7FFFFFFFu
#define MOST_ENTRIES 65534          // one more would stand for "more than fits here"
#define LONGEST_NAME 65535u
#define MADE_BY_UNIX 3
#define FLAG_PASSWORD 1u
#define FLAG_UTF8 0x800u
#define VERSION 20                  // of the format: folders and deflate
#define PIECE 16384u

const char *archiveProblemText(int problem) {
    static const char *const texts[] = {
        "all right", "it is no zip archive", "it is damaged", "it needs a password", "it is packed in a way that is not known here",
        "it is too large", "there is not enough memory", "it cannot be read", "it cannot be written", "stopped"
    };
    return problem >= 0 && problem < (int)(sizeof texts / sizeof texts[0]) ? texts[problem] : "it went wrong";
}

static uint32_t numberAt(const uint8_t *bytes, int count) { uint32_t number = 0; while (count--) number = number << 8 | bytes[count]; return number; }
static uint8_t *putNumber(uint8_t *bytes, uint32_t number, int count) { for (; count; count--, number >>= 8) *bytes++ = (uint8_t)number; return bytes; }

// MARK: Moments

uint32_t archiveMoment(long time) {
    time_t seconds = (time_t)time;
    const struct tm *moment = localtime(&seconds);
    if (!moment || moment->tm_year < 80) return 1u << 21 | 1u << 16;
    if (moment->tm_year > 207) return 127u << 25 | 12u << 21 | 31u << 16 | 23u << 11 | 59u << 5 | 29u;
    return (uint32_t)(moment->tm_year - 80) << 25 | (uint32_t)(moment->tm_mon + 1) << 21 | (uint32_t)moment->tm_mday << 16 | (uint32_t)moment->tm_hour << 11 | (uint32_t)moment->tm_min << 5 | (uint32_t)moment->tm_sec / 2;
}

long timeOfMoment(uint32_t moment) {
    struct tm parts;
    memset(&parts, 0, sizeof parts);
    parts.tm_year = (int)(moment >> 25) + 80;
    parts.tm_mon = (int)(moment >> 21 & 15) - 1;
    parts.tm_mday = (int)(moment >> 16 & 31);
    parts.tm_hour = (int)(moment >> 11 & 31);
    parts.tm_min = (int)(moment >> 5 & 63);
    parts.tm_sec = (int)(moment & 31) * 2;
    parts.tm_isdst = -1;
    if (parts.tm_mon < 0 || parts.tm_mon > 11 || !parts.tm_mday) { parts.tm_mon = 0; parts.tm_mday = 1; }
    return (long)mktime(&parts);
}

// MARK: Reading

static int readAt(const Archive *archive, uint32_t place, void *bytes, uint32_t byteCount) {
    if (place > archive->byteCount || byteCount > archive->byteCount - place) return ArchiveIsDamaged;
    if (archive->bytes) { memcpy(bytes, archive->bytes + place, byteCount); return ArchiveIsFine; }
    if (lseek(archive->descriptor, (long)place, 0) < 0) return ArchiveFailedToRead;
    for (uint8_t *next = bytes; byteCount;) {
        long got = (long)read(archive->descriptor, next, byteCount);
        if (got <= 0) return ArchiveFailedToRead;
        next += got;
        byteCount -= (uint32_t)got;
    }
    return ArchiveIsFine;
}

int isArchiveFolder(const ArchiveEntry *entry) {
    size_t length = strlen(entry->name);
    return (length && entry->name[length - 1] == '/') || (entry->mode & ARCHIVE_KIND) == ARCHIVE_FOLDER;
}

static void freeEntries(ArchiveEntry *entries, int count) { while (count--) free(entries[count].name); free(entries); }

// Finds the end of the list, which a comment may follow; from there it is known where the list is.
static int findList(const Archive *archive, uint32_t *place, uint32_t *byteCount, int *entryCount, uint32_t *shift) {
    if (archive->byteCount < END_HEAD) return ArchiveIsNone;
    uint32_t tailCount = archive->byteCount < END_HEAD + LONGEST_COMMENT ? archive->byteCount : END_HEAD + LONGEST_COMMENT, tailStart = archive->byteCount - tailCount;
    uint8_t *tail = malloc(tailCount);
    if (!tail) return ArchiveHasNoMemory;
    int problem = readAt(archive, tailStart, tail, tailCount);
    if (!problem) problem = ArchiveIsNone;
    for (uint32_t back = END_HEAD; problem == ArchiveIsNone && back <= tailCount; back++) {
        const uint8_t *end = tail + tailCount - back;
        if (numberAt(end, 4) != END_MARK || numberAt(end + 20, 2) > back - END_HEAD) continue;
        uint32_t endPlace = tailStart + tailCount - back;
        *entryCount = (int)numberAt(end + 10, 2);
        *byteCount = numberAt(end + 12, 4);
        *place = numberAt(end + 16, 4);
        if (*entryCount > MOST_ENTRIES || *byteCount == 0xFFFFFFFFu || *place == 0xFFFFFFFFu) problem = ArchiveIsTooLarge;
        else if (numberAt(end + 4, 2) || numberAt(end + 6, 2) || *byteCount > endPlace || *place > endPlace - *byteCount) problem = ArchiveIsDamaged;
        else {
            // Something may stand before the first file, as in archives that unpack themselves; all places are off by that.
            *shift = endPlace - *byteCount - *place;
            *place += *shift;
            problem = ArchiveIsFine;
        }
    }
    free(tail);
    return problem;
}

static int readList(Archive *archive) {
    uint32_t place = 0, byteCount = 0, shift = 0;
    int entryCount = 0, problem = findList(archive, &place, &byteCount, &entryCount, &shift);
    if (problem) return problem;
    uint8_t *list = malloc((size_t)byteCount + 1);
    archive->entries = calloc((size_t)entryCount + 1, sizeof *archive->entries);
    problem = list && archive->entries ? readAt(archive, place, list, byteCount) : ArchiveHasNoMemory;
    for (uint32_t next = 0; !problem && archive->entryCount < entryCount;) {
        const uint8_t *head = list + next;
        if (byteCount - next < LIST_HEAD || numberAt(head, 4) != LIST_MARK) { problem = ArchiveIsDamaged; break; }
        uint32_t nameLength = numberAt(head + 28, 2), whole = LIST_HEAD + nameLength + numberAt(head + 30, 2) + numberAt(head + 32, 2), outside = numberAt(head + 38, 4);
        if (whole > byteCount - next) { problem = ArchiveIsDamaged; break; }
        ArchiveEntry entry = {
            .version = (uint16_t)(head[6]), .flags = (uint16_t)numberAt(head + 8, 2), .method = (uint16_t)numberAt(head + 10, 2), .moment = numberAt(head + 14, 2) << 16 | numberAt(head + 12, 2),
            .checksum = numberAt(head + 16, 4), .packedSize = numberAt(head + 20, 4), .size = numberAt(head + 24, 4), .offset = numberAt(head + 42, 4), .mode = head[5] == MADE_BY_UNIX ? outside >> 16 : 0
        };
        entry.name = malloc((size_t)nameLength + 1);
        if (!entry.name) { problem = ArchiveHasNoMemory; break; }
        memcpy(entry.name, head + LIST_HEAD, nameLength);
        entry.name[nameLength] = 0;
        // A name with a zero byte in it would be another one here than for who made it.
        if (!nameLength || strlen(entry.name) != nameLength || entry.offset > archive->byteCount - shift) { free(entry.name); problem = ArchiveIsDamaged; break; }
        entry.offset += shift;
        archive->entries[archive->entryCount++] = entry;
        next += whole;
    }
    free(list);
    return problem;
}

int openArchive(Archive *archive, int descriptor) {
    memset(archive, 0, sizeof *archive);
    archive->descriptor = descriptor;
    long end = (long)lseek(descriptor, 0, 2);
    if (end < 0) return ArchiveFailedToRead;
    if ((unsigned long)end > LARGEST_ARCHIVE) return ArchiveIsTooLarge;
    archive->byteCount = (uint32_t)end;
    return readList(archive);
}

int openArchiveInMemory(Archive *archive, const uint8_t *bytes, size_t byteCount) {
    memset(archive, 0, sizeof *archive);
    archive->descriptor = -1;
    if (byteCount > LARGEST_ARCHIVE) return ArchiveIsTooLarge;
    archive->bytes = bytes;
    archive->byteCount = (uint32_t)byteCount;
    return readList(archive);
}

void closeArchive(Archive *archive) {
    freeEntries(archive->entries, archive->entryCount);
    archive->entries = NULL;
    archive->entryCount = 0;
}

// The bytes of a file as they are packed.
typedef struct { const Archive *archive; uint32_t place, left; int problem; } PackedBytes;

static long readPacked(void *context, uint8_t *bytes, size_t capacity) {
    PackedBytes *packed = context;
    uint32_t count = capacity < packed->left ? (uint32_t)capacity : packed->left;
    if (!count) return 0;
    packed->problem = readAt(packed->archive, packed->place, bytes, count);
    if (packed->problem) return -1;
    packed->place += count;
    packed->left -= count;
    return (long)count;
}

static int findPacked(const Archive *archive, const ArchiveEntry *entry, PackedBytes *packed) {
    uint8_t head[FILE_HEAD];
    int problem = readAt(archive, entry->offset, head, FILE_HEAD);
    if (problem) return problem;
    // Its sizes may be missing there, but how long the name is only stands here.
    uint32_t before = FILE_HEAD + numberAt(head + 26, 2) + numberAt(head + 28, 2);
    if (numberAt(head, 4) != FILE_MARK || before > archive->byteCount - entry->offset || entry->packedSize > archive->byteCount - entry->offset - before) return ArchiveIsDamaged;
    *packed = (PackedBytes){ archive, entry->offset + before, entry->packedSize, 0 };
    return ArchiveIsFine;
}

// Counts and sums up what goes by, and lets no more by than there should be.
typedef struct { ByteSink sink; void *context; uint32_t left, checksum; } CheckedSink;

static int checkBytes(void *context, const uint8_t *bytes, size_t byteCount) {
    CheckedSink *checked = context;
    if (byteCount > checked->left) return ArchiveIsDamaged;
    checked->left -= (uint32_t)byteCount;
    checked->checksum = archiveChecksum(checked->checksum, bytes, byteCount);
    return checked->sink(checked->context, bytes, byteCount);
}

int takeFromArchive(const Archive *archive, const ArchiveEntry *entry, ByteSink sink, void *context) {
    PackedBytes packed;
    CheckedSink checked = { sink, context, entry->size, 0 };
    if (entry->flags & FLAG_PASSWORD) return ArchiveNeedsPassword;
    if (entry->method != PackingNone && entry->method != PackingDeflate) return ArchiveHasUnknownPacking;
    int problem = findPacked(archive, entry, &packed);
    if (problem) return problem;
    if (entry->method == PackingDeflate) problem = inflateBytes(readPacked, &packed, checkBytes, &checked);
    else {
        uint8_t *piece = malloc(PIECE);
        if (!piece) return ArchiveHasNoMemory;
        for (long count; !problem && (count = readPacked(&packed, piece, PIECE)) > 0;) problem = checkBytes(&checked, piece, (size_t)count);
        free(piece);
    }
    if (packed.problem) return packed.problem;
    return problem ? problem : checked.left || checked.checksum != entry->checksum ? ArchiveIsDamaged : ArchiveIsFine;
}

static int putInMemory(void *context, const uint8_t *bytes, size_t byteCount) {
    uint8_t **next = context;
    memcpy(*next, bytes, byteCount);
    *next += byteCount;
    return ArchiveIsFine;
}
int takeIntoMemory(const Archive *archive, const ArchiveEntry *entry, uint8_t *bytes) { return takeFromArchive(archive, entry, putInMemory, &bytes); }

// MARK: Writing

static int writeBytes(void *context, const uint8_t *bytes, size_t byteCount) {
    NewArchive *archive = context;
    if (byteCount > LARGEST_ARCHIVE - archive->place) return ArchiveIsTooLarge;
    archive->place += (uint32_t)byteCount;
    while (byteCount) {
        long count = (long)write(archive->descriptor, bytes, byteCount);
        if (count <= 0) return ArchiveFailedToWrite;
        bytes += count;
        byteCount -= (size_t)count;
    }
    return ArchiveIsFine;
}
static int goTo(NewArchive *archive, uint32_t place) {
    if (lseek(archive->descriptor, (long)place, 0) < 0) return ArchiveFailedToWrite;
    archive->place = place;
    return ArchiveIsFine;
}

void beginArchive(NewArchive *archive, int descriptor) { *archive = (NewArchive){ .descriptor = descriptor }; }
void forgetNewArchive(NewArchive *archive) { freeEntries(archive->entries, archive->entryCount); archive->entries = NULL; archive->entryCount = 0; }

// What both heads of a file have in common, from the version on.
static uint8_t *putCommon(uint8_t *head, const ArchiveEntry *entry) {
    head = putNumber(head, entry->version, 2);
    head = putNumber(head, entry->flags, 2);
    head = putNumber(head, entry->method, 2);
    head = putNumber(head, entry->moment & 0xFFFF, 2);
    head = putNumber(head, entry->moment >> 16, 2);
    head = putNumber(head, entry->checksum, 4);
    head = putNumber(head, entry->packedSize, 4);
    head = putNumber(head, entry->size, 4);
    return putNumber(head, (uint32_t)strlen(entry->name), 2);
}

static int writeHead(NewArchive *archive, const ArchiveEntry *entry) {
    uint8_t head[FILE_HEAD];
    putNumber(putCommon(putNumber(head, FILE_MARK, 4), entry), 0, 2);
    return writeBytes(archive, head, FILE_HEAD);
}

// A new entry at the end of the list with its head and its name written, whose sizes come later.
static int beginEntry(NewArchive *archive, const ArchiveEntry *about, ArchiveEntry **added) {
    size_t length = strlen(about->name);
    if (archive->entryCount == MOST_ENTRIES || !length || length > LONGEST_NAME) return ArchiveIsTooLarge;
    if (archive->entryCount % 64 == 0) {
        ArchiveEntry *grown = realloc(archive->entries, (size_t)(archive->entryCount + 64) * sizeof *grown);
        if (!grown) return ArchiveHasNoMemory;
        archive->entries = grown;
    }
    ArchiveEntry *entry = &archive->entries[archive->entryCount];
    *entry = *about;
    entry->name = strdup(about->name);
    if (!entry->name) return ArchiveHasNoMemory;
    archive->entryCount++;
    entry->offset = archive->place;
    entry->flags = 0;
    for (size_t index = 0; index < length; index++) if ((uint8_t)entry->name[index] >= 0x80) entry->flags = FLAG_UTF8;
    *added = entry;
    int problem = writeHead(archive, entry);
    return problem ? problem : writeBytes(archive, (const uint8_t *)entry->name, length);
}

// Writes the head again, with what is known now, and goes on after the file.
static int endEntry(NewArchive *archive, const ArchiveEntry *entry) {
    uint32_t end = archive->place;
    int problem = goTo(archive, entry->offset);
    if (!problem) problem = writeHead(archive, entry);
    return problem ? problem : goTo(archive, end);
}

typedef struct { int descriptor, hasFailed; uint32_t byteCount, checksum; } CountedFile;

static long readCounted(void *context, uint8_t *bytes, size_t capacity) {
    CountedFile *file = context;
    long count = (long)read(file->descriptor, bytes, capacity);
    if (count < 0 || (uint32_t)count > LARGEST_ARCHIVE - file->byteCount) { file->hasFailed = count < 0 ? ArchiveFailedToRead : ArchiveIsTooLarge; return -1; }
    file->byteCount += (uint32_t)count;
    file->checksum = archiveChecksum(file->checksum, bytes, (size_t)count);
    return count;
}

int addToArchive(NewArchive *archive, const ArchiveEntry *about, int descriptor, int effort) {
    ArchiveEntry *entry;
    CountedFile file = { .descriptor = descriptor };
    int problem = beginEntry(archive, about, &entry);
    if (problem) return problem;
    uint32_t start = archive->place;
    entry->version = VERSION;
    entry->method = PackingDeflate;
    problem = deflateBytes(readCounted, &file, writeBytes, archive, effort);
    if (file.hasFailed) return file.hasFailed;
    if (!problem && archive->place - start >= file.byteCount) { // it is no smaller that way: as it is, then
        uint8_t *piece = malloc(PIECE);
        file = (CountedFile){ .descriptor = descriptor };
        entry->method = PackingNone;
        problem = !piece ? ArchiveHasNoMemory : lseek(descriptor, 0, 0) < 0 ? ArchiveFailedToRead : goTo(archive, start);
        for (long count; !problem && (count = readCounted(&file, piece, PIECE)) != 0;) problem = count < 0 ? file.hasFailed : writeBytes(archive, piece, (size_t)count);
        free(piece);
    }
    if (problem) return problem;
    entry->size = file.byteCount;
    entry->checksum = file.checksum;
    entry->packedSize = archive->place - start;
    return endEntry(archive, entry);
}

int addSmallToArchive(NewArchive *archive, const ArchiveEntry *about, const void *bytes, uint32_t byteCount) {
    ArchiveEntry *entry, known = *about;
    known.version = VERSION;
    known.method = PackingNone;
    known.size = known.packedSize = byteCount;
    known.checksum = archiveChecksum(0, bytes, byteCount);
    int problem = beginEntry(archive, &known, &entry);
    return problem ? problem : writeBytes(archive, bytes, byteCount);
}

int copyToArchive(NewArchive *archive, const Archive *from, const ArchiveEntry *old) {
    PackedBytes packed;
    ArchiveEntry *entry;
    if (old->flags & FLAG_PASSWORD) return ArchiveNeedsPassword;    // more belongs to that than is copied here
    int problem = findPacked(from, old, &packed);
    if (!problem) problem = beginEntry(archive, old, &entry);
    uint8_t *piece = problem ? NULL : malloc(PIECE);
    if (!problem && !piece) problem = ArchiveHasNoMemory;
    for (long count; !problem && (count = readPacked(&packed, piece, PIECE)) != 0;) problem = count < 0 ? packed.problem : writeBytes(archive, piece, (size_t)count);
    free(piece);
    return problem;
}

int finishArchive(NewArchive *archive) {
    uint32_t start = archive->place;
    for (int index = 0; index < archive->entryCount; index++) {
        const ArchiveEntry *entry = &archive->entries[index];
        uint8_t head[LIST_HEAD], *next = putNumber(head, LIST_MARK, 4);
        next = putNumber(next, MADE_BY_UNIX << 8 | VERSION, 2);
        next = putCommon(next, entry);
        next = putNumber(next, 0, 8 - 4);               // nothing more, no comment
        next = putNumber(next, 0, 4);                   // the first part, and no text
        next = putNumber(next, (entry->mode & 0xFFFF) << 16 | (isArchiveFolder(entry) ? 0x10 : 0), 4);
        putNumber(next, entry->offset, 4);
        int problem = writeBytes(archive, head, LIST_HEAD);
        if (!problem) problem = writeBytes(archive, (const uint8_t *)entry->name, strlen(entry->name));
        if (problem) return problem;
    }
    uint8_t end[END_HEAD], *next = putNumber(putNumber(end, END_MARK, 4), 0, 4);
    uint32_t byteCount = archive->place - start;
    next = putNumber(putNumber(next, (uint32_t)archive->entryCount, 2), (uint32_t)archive->entryCount, 2);
    putNumber(putNumber(putNumber(next, byteCount, 4), start, 4), 0, 2);
    int problem = writeBytes(archive, end, END_HEAD);
    if (problem) return problem;
    // A file that was first packed for nothing may have reached further than all this.
    return ftruncate(archive->descriptor, (long)archive->place) < 0 ? ArchiveFailedToWrite : ArchiveIsFine;
}
