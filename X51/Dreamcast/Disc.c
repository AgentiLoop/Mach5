// Discs as files. See Disc.h.
#include <stdlib.h>
#include <string.h>
#include "Disc.h"

#define LONGEST_PATH 1024
#define MOST_TEXT 65536                 // of a .gdi or .cue

static int isSame(const char *one, const char *other) { // but for large and small letters
    for (;; one++, other++) {
        char a = *one >= 'A' && *one <= 'Z' ? (char)(*one + 32) : *one, b = *other >= 'A' && *other <= 'Z' ? (char)(*other + 32) : *other;
        if (a != b) return 0;
        if (!a) return 1;
    }
}

// The next word of a line, or what is between "". NULL: there is none.
static char *nextWord(char **line) {
    char *at = *line, *word, end = ' ';
    while (*at == ' ' || *at == '\t') at++;
    if (!*at) return NULL;
    if (*at == '"') { end = '"'; at++; }
    word = at;
    while (*at && *at != end && !(end == ' ' && *at == '\t')) at++;
    if (*at) *at++ = 0;
    *line = at;
    return word;
}
static char *nextLine(char **text) {
    char *line = *text;
    if (!line || !*line) return NULL;
    char *end = line + strcspn(line, "\r\n");
    *text = *end ? end + 1 : end;
    *end = 0;
    return line;
}

static FILE *openBeside(const char *path, const char *name, long *size) {
    char full[LONGEST_PATH];
    const char *slash = strrchr(path, '/');
    if (snprintf(full, sizeof full, "%.*s%s", name[0] == '/' || !slash ? 0 : (int)(slash + 1 - path), path, name) >= (int)sizeof full) return NULL;
    FILE *file = fopen(full, "rb");
    if (file && (fseek(file, 0, SEEK_END) != 0 || (*size = ftell(file)) < 0)) { fclose(file); return NULL; }
    return file;
}

// Where the 2048 bytes are in a sector as long as this: behind its mark, its place and, in the second mode, what kind it is.
static int dataOffset(const DiscTrack *track) {
    uint8_t head[16];
    if (track->size == 2336) return 8;
    if (track->size != 2352) return 0;
    if (fseek(track->file, track->at, SEEK_SET) != 0 || fread(head, 1, 16, track->file) != 16) return 16;
    return head[15] == 2 ? 24 : 16;
}

static int readGdi(Disc *disc, const char *path, char *text, char *problem, size_t room) {
    char *line = nextLine(&text);
    int count = line ? atoi(line) : 0;
    if (count < 1 || count > DISC_TRACKS) { snprintf(problem, room, "It does not say how many tracks there are."); return 0; }
    while (disc->trackCount < count && (line = nextLine(&text))) {
        char *words[6];
        int found = 0;
        while (found < 6 && (words[found] = nextWord(&line))) found++;
        if (!found) continue;
        DiscTrack *track = &disc->tracks[disc->trackCount];
        long size = 0;
        if (found < 5) { snprintf(problem, room, "Its line about track %d is not whole.", disc->trackCount + 1); return 0; }
        *track = (DiscTrack){ .start = (uint32_t)atoi(words[1]) + DISC_LEAD, .isData = atoi(words[2]) == 4, .size = atoi(words[3]), .at = found > 5 ? atoi(words[5]) : 0 };
        if ((track->size != 2048 && track->size != 2336 && track->size != 2352) || track->at < 0) { snprintf(problem, room, "Track %d has sectors of a size that is not known.", disc->trackCount + 1); return 0; }
        if (!(track->file = openBeside(path, words[4], &size))) { snprintf(problem, room, "Its track %.80s is missing.", words[4]); return 0; }
        disc->trackCount++;
        track->count = size > track->at ? (uint32_t)((size - track->at) / track->size) : 0;
        track->offset = track->isData ? dataOffset(track) : 0;
    }
    if (disc->trackCount < count) { snprintf(problem, room, "It lacks some of its %d tracks.", count); return 0; }
    return 1;
}

static int readCue(Disc *disc, const char *path, char *text, char *problem, size_t room) {
    uint32_t next = DISC_LEAD, fileStart = DISC_LEAD;       // where the next file begins on the disc
    long size = 0;
    char *line, name[LONGEST_PATH] = "";
    DiscTrack *track = NULL;
    while ((line = nextLine(&text))) {
        if (strstr(line, "HIGH-DENSITY AREA")) { next = DISC_DENSE; continue; }
        char *word = nextWord(&line);
        if (!word) continue;
        if (isSame(word, "FILE")) { word = nextWord(&line); if (!word || strlen(word) >= sizeof name) break; strcpy(name, word); track = NULL; fileStart = next; }
        else if (isSame(word, "TRACK")) {
            char *kind = nextWord(&line) ? nextWord(&line) : NULL;
            if (!kind || !name[0] || disc->trackCount == DISC_TRACKS) break;
            const char *slash = strchr(kind, '/');
            track = &disc->tracks[disc->trackCount];
            *track = (DiscTrack){ .isData = !isSame(kind, "AUDIO"), .size = slash ? atoi(slash + 1) : 2352 };
            if (track->size != 2048 && track->size != 2336 && track->size != 2352) { snprintf(problem, room, "Track %d has sectors of a size that is not known.", disc->trackCount + 1); return 0; }
            if (!(track->file = openBeside(path, name, &size))) { snprintf(problem, room, "Its file %.80s is missing.", name); return 0; }
            disc->trackCount++;
            track->start = fileStart; track->count = (uint32_t)(size / track->size);
            next = fileStart + track->count;
        } else if (isSame(word, "INDEX") && track) {
            char *number = nextWord(&line), *time = nextWord(&line);
            int minutes, seconds, frames;
            if (!number || atoi(number) != 1 || !time) continue;
            char *second = strchr(time, ':'), *third = second ? strchr(second + 1, ':') : NULL;
            if (!third) continue;
            minutes = atoi(time); seconds = atoi(second + 1); frames = atoi(third + 1);
            uint32_t into = (uint32_t)((minutes * 60 + seconds) * 75 + frames);
            if (minutes < 0 || seconds < 0 || frames < 0 || into > track->count) { snprintf(problem, room, "Track %d begins behind the end of its file.", disc->trackCount); return 0; }
            track->start = fileStart + into; track->count -= into; track->at = (long)into * track->size;
            track->offset = track->isData ? dataOffset(track) : 0;
            // Several in one file: the one before ends here.
            if (disc->trackCount > 1 && track[-1].start < track->start && track[-1].start + track[-1].count > track->start) track[-1].count = track->start - track[-1].start;
        }
    }
    if (!disc->trackCount) { snprintf(problem, room, "There are no tracks in it."); return 0; }
    return 1;
}

Disc *discOpen(const char *path, char *problem, size_t room) {
    const char *ending = strrchr(path, '.');
    Disc *disc = calloc(1, sizeof *disc);
    long size = 0;
    FILE *file = disc ? fopen(path, "rb") : NULL;
    int isGood = 0;
    if (!disc) { snprintf(problem, room, "There is not enough memory."); return NULL; }
    if (!file || fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) snprintf(problem, room, "It cannot be read.");
    else if (ending && isSame(ending, ".iso")) {
        disc->tracks[0] = (DiscTrack){ .start = DISC_LEAD, .count = (uint32_t)(size / DISC_SECTOR), .isData = 1, .size = DISC_SECTOR, .file = file };
        disc->trackCount = 1; file = NULL; isGood = 1;
    } else {
        char *text = size < MOST_TEXT ? calloc(1, (size_t)size + 1) : NULL;
        if (!text || fread(text, 1, (size_t)size, file) != (size_t)size) snprintf(problem, room, "It is no list of tracks.");
        else isGood = ending && isSame(ending, ".cue") ? readCue(disc, path, text, problem, room) : readGdi(disc, path, text, problem, room);
        free(text);
    }
    if (file) fclose(file);
    if (!isGood) { discClose(disc); return NULL; }
    for (int index = 0; index < disc->trackCount; index++) {
        const DiscTrack *track = &disc->tracks[index];
        if (track->start + track->count > disc->end) disc->end = track->start + track->count;
        if (track->isData && track->start >= DISC_DENSE) disc->isDense = 1;
    }
    return disc;
}
void discClose(Disc *disc) {
    if (!disc) return;
    for (int index = 0; index < DISC_TRACKS; index++) if (disc->tracks[index].file) fclose(disc->tracks[index].file);
    free(disc);
}

int discRead(const Disc *disc, uint32_t sector, void *to) {
    for (int index = 0; index < disc->trackCount; index++) {
        const DiscTrack *track = &disc->tracks[index];
        if (!track->isData || sector < track->start || sector - track->start >= track->count) continue;
        return fseek(track->file, track->at + (long)(sector - track->start) * track->size + track->offset, SEEK_SET) == 0 && fread(to, 1, DISC_SECTOR, track->file) == DISC_SECTOR;
    }
    return 0;
}

const DiscTrack *discDataTrack(const Disc *disc) {
    const DiscTrack *found = NULL;
    for (int index = 0; index < disc->trackCount; index++) {
        const DiscTrack *track = &disc->tracks[index];
        if (!track->isData) continue;
        if (disc->isDense) { if (track->start >= DISC_DENSE) return track; }      // the first of the second part
        else found = track;             // a CD: the last session's
    }
    return found;
}

static uint32_t wordAt(const uint8_t *bytes) { return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24; }
int discFind(const Disc *disc, const char *name, uint32_t *sector, uint32_t *byteCount) { // ISO 9660
    const DiscTrack *track = discDataTrack(disc);
    uint8_t bytes[DISC_SECTOR];
    if (!track || !discRead(disc, track->start + 16, bytes) || bytes[0] != 1 || memcmp(bytes + 1, "CD001", 5) != 0) return 0;
    uint32_t folder = wordAt(bytes + 156 + 2) + DISC_LEAD, length = wordAt(bytes + 156 + 10);
    size_t wanted = strlen(name);
    for (uint32_t done = 0; done < length && done < 1u << 20; done += DISC_SECTOR) {
        if (!discRead(disc, folder + done / DISC_SECTOR, bytes)) return 0;
        for (uint32_t at = 0; at + 33 < DISC_SECTOR && bytes[at];) {
            const uint8_t *entry = bytes + at;
            char own[256];
            if (entry[0] < 34 || at + entry[0] > DISC_SECTOR || 33 + entry[32] > entry[0]) break;
            memcpy(own, entry + 33, entry[32]); own[entry[32]] = 0;
            own[strcspn(own, ";")] = 0;
            if (wanted && isSame(own, name) && !(entry[25] & 2)) { *sector = wordAt(entry + 2) + DISC_LEAD; *byteCount = wordAt(entry + 10); return 1; }
            at += entry[0];
        }
    }
    return 0;
}
