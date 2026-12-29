// .zip archives: what is in one, taking it out, and making them. For X51's programs, and as portable C
// for the Mac's tests. Written for X51 after the two public descriptions of the format, RFC 1951
// (deflate) and PKWARE's APPNOTE.TXT, and from no other program.
//
// Not here: passwords, archives in several parts, and those of 2 GB and more or with more than 65534 files.
#ifndef ARCHIVE_H
#define ARCHIVE_H

#include <stddef.h>
#include <stdint.h>

// Every function that can fail answers 0 or one of these.
enum ArchiveProblem {
    ArchiveIsFine, ArchiveIsNone, ArchiveIsDamaged, ArchiveNeedsPassword, ArchiveHasUnknownPacking, ArchiveIsTooLarge,
    ArchiveHasNoMemory, ArchiveFailedToRead, ArchiveFailedToWrite,      // of these two errno says more
    ArchiveWasStopped                                                   // by whoever takes or gives the bytes
};
const char *archiveProblemText(int problem);

// MARK: Deflate (Deflate.c)

// Gives up to `capacity` bytes; how many, 0 at the end, or less for an error, which ends the work.
typedef long (*ByteSource)(void *context, uint8_t *bytes, size_t capacity);
// Takes bytes; 0, or an ArchiveProblem, which ends the work.
typedef int (*ByteSink)(void *context, const uint8_t *bytes, size_t byteCount);

// `effort`: 0 only wraps the bytes up, 1 is quick, 9 is thorough.
int deflateBytes(ByteSource source, void *sourceContext, ByteSink sink, void *sinkContext, int effort);
int inflateBytes(ByteSource source, void *sourceContext, ByteSink sink, void *sinkContext);
int inflateAsItComes(ByteSource source, void *sourceContext, ByteSink sink, void *sinkContext);     // the sink gets what is ready whenever the source is asked for more
uint32_t archiveChecksum(uint32_t before, const uint8_t *bytes, size_t byteCount);   // CRC-32; `before`: 0 to begin

// MARK: Archives (Zip.c)

#define ARCHIVE_FOLDER 0040000u     // of a mode, as Unix numbers them
#define ARCHIVE_LINK 0120000u
#define ARCHIVE_KIND 0170000u
enum { PackingNone = 0, PackingDeflate = 8 };

typedef struct {
    char *name;                     // with / between folders, and at the end of a folder's own
    uint32_t size, packedSize, checksum, offset;
    uint32_t mode;                  // kind and permissions; 0: not known
    uint32_t moment;                // when it was changed, as the format has it: see archiveMoment
    uint16_t method, flags, version;
} ArchiveEntry;

typedef struct {
    int descriptor;                 // or, if `bytes` is not NULL, all of it is in memory
    const uint8_t *bytes;
    uint32_t byteCount;
    ArchiveEntry *entries;
    int entryCount;
} Archive;

// Reads the list of what is in it. If that is damaged, what comes before the damage is there all the same.
// Both leave something to close, whatever they answer.
int openArchive(Archive *archive, int descriptor);
int openArchiveInMemory(Archive *archive, const uint8_t *bytes, size_t byteCount);
void closeArchive(Archive *archive);            // not the descriptor
int isArchiveFolder(const ArchiveEntry *entry);
// Hands on what is in one file. Only when the answer is 0 was all of it right.
int takeFromArchive(const Archive *archive, const ArchiveEntry *entry, ByteSink sink, void *context);
// The same into memory, for `size` bytes.
int takeIntoMemory(const Archive *archive, const ArchiveEntry *entry, uint8_t *bytes);

typedef struct {
    int descriptor;                 // to write, seek in and cut off
    uint32_t place;
    ArchiveEntry *entries;
    int entryCount;
} NewArchive;

void beginArchive(NewArchive *archive, int descriptor);
// Adds a file with what can be read from a descriptor, which must be at its start. Of `about` only the name, the mode and the moment count.
int addToArchive(NewArchive *archive, const ArchiveEntry *about, int descriptor, int effort);
// The same from memory, unpacked: folders, with nothing in them, and links, with where they lead.
int addSmallToArchive(NewArchive *archive, const ArchiveEntry *about, const void *bytes, uint32_t byteCount);
// Copies a file from another archive as it is packed there.
int copyToArchive(NewArchive *archive, const Archive *from, const ArchiveEntry *entry);
int finishArchive(NewArchive *archive);         // writes the list; without it there is no archive
void forgetNewArchive(NewArchive *archive);     // in the end, always; not the descriptor

// The format has a moment as the clock on the wall showed it, to two seconds, from 1980 to 2107.
uint32_t archiveMoment(long time);
long timeOfMoment(uint32_t moment);

#endif
