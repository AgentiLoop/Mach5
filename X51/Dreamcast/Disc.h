// Discs for the Dreamcast as files: .gdi with its tracks, .cue with its .bin files, or a single .iso.
#ifndef DISC_H
#define DISC_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define DISC_TRACKS 99
#define DISC_SECTOR 2048
#define DISC_LEAD 150                   // sectors are counted from here on (their FAD)
#define DISC_DENSE 45150                // where the second part of a GD-ROM begins

typedef struct { uint32_t start, count; int isData, size, offset; long at; FILE *file; } DiscTrack;       // start: FAD; size: bytes of a sector in the file; offset: where its data are; at: of the first one in the file
typedef struct { DiscTrack tracks[DISC_TRACKS]; int trackCount, isDense; uint32_t end; } Disc;    // isDense: a GD-ROM

Disc *discOpen(const char *path, char *problem, size_t room);     // NULL: `problem` says why
void discClose(Disc *disc);
int discRead(const Disc *disc, uint32_t sector, void *to);        // 2048 bytes. 0: there are none
const DiscTrack *discDataTrack(const Disc *disc);                 // the one that a program starts from, or NULL
int discFind(const Disc *disc, const char *name, uint32_t *sector, uint32_t *byteCount);    // a file in the first folder

#endif
