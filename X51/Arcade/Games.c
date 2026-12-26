// The file of games, the chips' files and which of them a game needs, and switching a game on.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Arcade.h"

#define LARGEST_CHIP (1024 * 1024)
#define LARGEST_ARCHIVE (32 * 1024 * 1024)
#define LONGEST_LINE 512
#define DEEPEST_FOLDER 8
#define DEEPEST_ARCHIVE 3       // archives in archives

const BoardKind *const boardKinds[] = { &pacManKind, &pacManLargeKind, &piranhaKind, &galaxianKind, &crazyMazeyKind, &worldCupKind };
const int boardKindCount = sizeof boardKinds / sizeof boardKinds[0];

const BoardKind *findBoardKind(const char *name) {
    for (int number = 0; number < boardKindCount; number++) if (strcmp(boardKinds[number]->name, name) == 0) return boardKinds[number];
    return NULL;
}

Game *findGame(Collection *collection, const char *name) {
    for (int number = 0; number < collection->gameCount; number++) if (strcmp(collection->games[number].name, name) == 0) return &collection->games[number];
    return NULL;
}

// MARK: Reading the file of games

// Makes room for one more item, all zero; NULL without memory.
static void *addItem(void *items, int *count, size_t size) {
    void **list = items;
    char *grown = realloc(*list, (size_t)(*count + 1) * size);
    if (!grown) return NULL;
    *list = grown;
    return memset(grown + (size_t)(*count)++ * size, 0, size);
}

// The next word of a line, which is cut up; NULL at its end.
static char *nextWord(char **line) {
    char *word = *line + strspn(*line, " \t");
    if (!*word) return NULL;
    char *end = word + strcspn(word, " \t");
    *line = *end ? end + 1 : end;
    *end = 0;
    return word;
}
static uint32_t nextNumber(char **line, int *isWrong) {
    char *word = nextWord(line), *end = NULL;
    uint32_t number = word ? (uint32_t)strtoul(word, &end, 16) : 0;
    if (!word || *end) *isWrong = 1;
    return number;
}
static char *restOf(const char *line) { return strdup(line + strspn(line, " \t")); }

static int numberOf(const char *const *names, int count, const char *name) {
    for (int number = 0; name && number < count; number++) if (strcmp(names[number], name) == 0) return number;
    return -1;
}

typedef struct { Collection *collection; Controls *controls; Switch *lastSwitch; Game *game; } Reader;

static Controls *findControls(Collection *collection, const char *name) {
    for (int number = 0; name && number < collection->controlsCount; number++) if (strcmp(collection->controls[number]->name, name) == 0) return collection->controls[number];
    return NULL;
}

// What is wrong with the line, or NULL.
static const char *takeLine(Reader *reader, char *line) {
    static const char *const regionNames[RegionCount] = { "program", "program2", "program3", "tiles", "tiles2", "sprites", "colors", "sound" };
    static const char *const actionNames[ActionCount] = {
        "nothing", "up", "down", "left", "right", "button1", "button2", "button3", "up2", "down2", "left2", "right2", "button1-2", "button2-2", "button3-2",
        "coin1", "coin2", "start1", "start2", "service"
    };
    static const char *const noMemory = "there is no memory for it";
    Collection *collection = reader->collection;
    int isWrong = 0;
    char *kind = nextWord(&line);
    if (!kind || *kind == '#') return NULL;
    if (strcmp(kind, "controls") == 0) {
        Controls **place = addItem(&collection->controls, &collection->controlsCount, sizeof *place);
        reader->controls = place ? *place = calloc(1, sizeof **place) : NULL;
        reader->lastSwitch = NULL;
        if (!reader->controls) { if (place) collection->controlsCount--; return noMemory; }
        reader->controls->name = restOf(line);
        for (int port = 0; port < PORT_COUNT; port++) reader->controls->idle[port] = 0xFF;
        return reader->controls->name ? NULL : noMemory;
    }
    if (strcmp(kind, "game") == 0) {
        Game game = { .turn = 0 };
        const char *name = nextWord(&line), *year = nextWord(&line), *board = nextWord(&line), *turn = nextWord(&line), *cipher = nextWord(&line), *controls = nextWord(&line);
        reader->game = NULL;
        if (!controls) return "a game has a name, a year, a board, a turn, a cipher, controls and a title";
        if (!(game.kind = findBoardKind(board))) return "there is no such board here";
        if (!(game.controls = findControls(collection, controls))) return "no controls of that name come before it";
        game.turn = atoi(turn);
        if (game.turn != 0 && game.turn != 90 && game.turn != 270) return "a monitor is turned by 0, 90 or 270";
        if (strcmp(cipher, "none") && strcmp(cipher, "eyes") && strcmp(cipher, "crazy")) return "a cipher is none, eyes or crazy";
        if (findGame(collection, name)) return "there is a game of that name already";
        game.name = strdup(name); game.year = strdup(year); game.cipher = strdup(cipher); game.title = restOf(line); game.maker = strdup("");
        game.chosen = calloc((size_t)game.controls->switchCount + 1, sizeof *game.chosen);
        if (!game.name || !game.year || !game.cipher || !game.title || !game.maker || !game.chosen) return noMemory;
        for (int number = 0; number < game.controls->switchCount; number++) {
            const Switch *one = &game.controls->switches[number];
            for (int setting = 0; setting < one->settingCount; setting++) if (one->settings[setting].value == one->usual) game.chosen[number] = setting;
        }
        if (!(reader->game = addItem(&collection->games, &collection->gameCount, sizeof game))) return noMemory;
        *reader->game = game;
        return NULL;
    }
    if (strcmp(kind, "by") == 0 && reader->game) {
        char *maker = restOf(line);
        if (!maker) return noMemory;
        free(reader->game->maker);
        reader->game->maker = maker;
        return NULL;
    }
    if (strcmp(kind, "chip") == 0 && reader->game) {
        Chip chip = { .source = -1 };
        int region = numberOf(regionNames, RegionCount, nextWord(&line));
        if (region < 0) return "a chip is for program, program2, program3, tiles, tiles2, sprites, colors or sound";
        chip.region = (uint8_t)region;
        chip.to = nextNumber(&line, &isWrong);
        chip.byteCount = nextNumber(&line, &isWrong);
        chip.checksum = nextNumber(&line, &isWrong);
        const char *name = nextWord(&line);
        if (isWrong || !name) return "a chip has a place, a size, a checksum and a name";
        if (line[strspn(line, " \t")]) chip.from = nextNumber(&line, &isWrong);
        uint32_t step = line[strspn(line, " \t")] ? nextNumber(&line, &isWrong) : 1;
        chip.step = (uint8_t)step;
        uint32_t room = reader->game->kind->regionSizes[region];
        if (isWrong || !step || step > 255 || !chip.byteCount || chip.byteCount > LARGEST_CHIP || chip.from > LARGEST_CHIP || chip.to >= room || (chip.byteCount - 1) * chip.step >= room - chip.to) return "that is not on this board";
        Chip *place = (chip.name = strdup(name)) ? addItem(&reader->game->chips, &reader->game->chipCount, sizeof chip) : NULL;
        if (!place) return noMemory;
        *place = chip;
        return NULL;
    }
    if (!reader->controls) return "nothing it could belong to comes before it";
    if (strcmp(kind, "is") == 0 && reader->lastSwitch) {
        uint8_t value = (uint8_t)nextNumber(&line, &isWrong);
        Setting *setting = isWrong ? NULL : addItem(&reader->lastSwitch->settings, &reader->lastSwitch->settingCount, sizeof *setting);
        if (!setting) return isWrong ? "a setting has a value and a name" : noMemory;
        setting->value = value;
        return (setting->name = restOf(line)) ? NULL : noMemory;
    }
    uint32_t port = nextNumber(&line, &isWrong);
    uint8_t mask = (uint8_t)nextNumber(&line, &isWrong);
    if (isWrong || port >= PORT_COUNT) return "a port is 0 to 4, and what follows a number";
    if (strcmp(kind, "idle") == 0) { reader->controls->idle[port] = mask; return NULL; }
    if (strcmp(kind, "hold") == 0) {
        int action = numberOf(actionNames, ActionCount, nextWord(&line));
        if (action < 0) return "nobody can do that";
        Contact *contact = addItem(&reader->controls->contacts, &reader->controls->contactCount, sizeof *contact);
        if (!contact) return noMemory;
        *contact = (Contact){ (uint8_t)port, mask, (uint8_t)action };
        return NULL;
    }
    if (strcmp(kind, "switch") == 0) {
        uint8_t usual = (uint8_t)nextNumber(&line, &isWrong);
        Switch *one = isWrong ? NULL : addItem(&reader->controls->switches, &reader->controls->switchCount, sizeof *one);
        if (!one) return isWrong ? "a switch has a port, a mask, its usual value and a name" : noMemory;
        one->port = (uint8_t)port; one->mask = mask; one->usual = usual;
        reader->lastSwitch = one;
        return (one->title = restOf(line)) ? NULL : noMemory;
    }
    return "nothing begins with that word";
}

void readGames(Collection *collection, const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) return;
    Reader reader = { .collection = collection };
    char line[LONGEST_LINE];
    for (int number = 1; fgets(line, sizeof line, file); number++) {
        line[strcspn(line, "\r\n")] = 0;
        const char *complaint = takeLine(&reader, line);
        if (complaint && !collection->complaint[0]) snprintf(collection->complaint, sizeof collection->complaint, "%s, line %d: %s", path, number, complaint);
    }
    fclose(file);
}

// MARK: Unpacking

uint32_t checksumOf(uint32_t before, const uint8_t *bytes, size_t byteCount) {
    static uint32_t table[256];
    if (!table[1]) for (uint32_t entry = 0; entry < 256; entry++) {
        uint32_t value = entry;
        for (int bit = 0; bit < 8; bit++) value = value >> 1 ^ (value & 1 ? 0xEDB88320 : 0);
        table[entry] = value;
    }
    uint32_t sum = ~before;
    while (byteCount--) sum = sum >> 8 ^ table[(sum ^ *bytes++) & 255];
    return ~sum;
}

typedef struct { const uint8_t *next, *end; uint32_t bits; int bitCount, isShort; } BitReader;
typedef struct { uint16_t counts[16], symbols[288]; } Code;     // how many symbols have each length, and they in order

static uint32_t takeBits(BitReader *reader, int count) {
    while (reader->bitCount < count) {
        if (reader->next < reader->end) reader->bits |= (uint32_t)*reader->next++ << reader->bitCount; else reader->isShort = 1;
        reader->bitCount += 8;
    }
    uint32_t value = reader->bits & ((1u << count) - 1);
    reader->bits >>= count;
    reader->bitCount -= count;
    return value;
}

static void makeCode(Code *code, const uint8_t *lengths, int count) {
    uint16_t places[16];
    memset(code, 0, sizeof *code);
    for (int symbol = 0; symbol < count; symbol++) code->counts[lengths[symbol]]++;
    code->counts[0] = 0;
    places[1] = 0;
    for (int length = 1; length < 15; length++) places[length + 1] = (uint16_t)(places[length] + code->counts[length]);
    for (int symbol = 0; symbol < count; symbol++) if (lengths[symbol]) code->symbols[places[lengths[symbol]]++] = (uint16_t)symbol;
}

static int takeSymbol(BitReader *reader, const Code *code) {
    int value = 0, first = 0, place = 0;
    for (int length = 1; length < 16 && !reader->isShort; length++) {
        value |= (int)takeBits(reader, 1);
        int count = code->counts[length];
        if (value - first < count) return code->symbols[place + value - first];
        place += count;
        first = (first + count) << 1;
        value <<= 1;
    }
    return -1;
}

static int readCodes(BitReader *reader, Code *letters, Code *distances) {
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t lengths[288 + 32] = { 0 };
    int letterCount = (int)takeBits(reader, 5) + 257, distanceCount = (int)takeBits(reader, 5) + 1, lengthCount = (int)takeBits(reader, 4) + 4;
    if (letterCount > 286) return 0;
    for (int index = 0; index < lengthCount; index++) lengths[order[index]] = (uint8_t)takeBits(reader, 3);
    makeCode(letters, lengths, 19);
    memset(lengths, 0, sizeof lengths);
    for (int index = 0; index < letterCount + distanceCount;) {
        int symbol = takeSymbol(reader, letters), times = 1;
        uint8_t length = (uint8_t)symbol;
        if (symbol < 0) return 0;
        if (symbol == 16) { if (index == 0) return 0; length = lengths[index - 1]; times = 3 + (int)takeBits(reader, 2); }
        else if (symbol > 16) { length = 0; times = symbol == 17 ? 3 + (int)takeBits(reader, 3) : 11 + (int)takeBits(reader, 7); }
        if (index + times > letterCount + distanceCount) return 0;
        while (times--) lengths[index++] = length;
    }
    makeCode(letters, lengths, letterCount);
    makeCode(distances, lengths + letterCount, distanceCount);
    return 1;
}

int unpack(const uint8_t *packed, size_t packedSize, uint8_t *bytes, size_t byteCount) {
    static const uint16_t lengthBases[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t lengthBits[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    BitReader reader = { .next = packed, .end = packed + packedSize };
    Code letters, distances;
    size_t count = 0;
    int isLast = 0;
    while (!isLast) {
        isLast = (int)takeBits(&reader, 1);
        uint32_t kind = takeBits(&reader, 2);
        if (reader.isShort || kind == 3) return 0;
        if (kind == 0) {
            reader.bits = 0; reader.bitCount = 0;
            if (reader.end - reader.next < 4) return 0;
            size_t length = (size_t)(reader.next[0] | reader.next[1] << 8);
            reader.next += 4;
            if ((size_t)(reader.end - reader.next) < length || byteCount - count < length) return 0;
            memcpy(bytes + count, reader.next, length);
            reader.next += length;
            count += length;
            continue;
        }
        if (kind == 1) {
            uint8_t lengths[288];
            for (int symbol = 0; symbol < 288; symbol++) lengths[symbol] = symbol < 144 ? 8 : symbol < 256 ? 9 : symbol < 280 ? 7 : 8;
            makeCode(&letters, lengths, 288);
            memset(lengths, 5, 30);
            makeCode(&distances, lengths, 30);
        } else if (!readCodes(&reader, &letters, &distances)) return 0;
        for (;;) {
            int symbol = takeSymbol(&reader, &letters);
            if (symbol < 0 || symbol > 285) return 0;
            if (symbol == 256) break;
            if (symbol < 256) { if (count == byteCount) return 0; bytes[count++] = (uint8_t)symbol; continue; }
            size_t length = lengthBases[symbol - 257] + takeBits(&reader, lengthBits[symbol - 257]);
            int far = takeSymbol(&reader, &distances);
            if (far < 0 || far > 29) return 0;
            int extra = far < 2 ? 0 : far / 2 - 1;
            size_t distance = (far < 2 ? (size_t)far : (size_t)(2 + far % 2) << extra) + 1 + takeBits(&reader, extra);
            if (reader.isShort || distance > count || length > byteCount - count) return 0;
            for (; length; length--, count++) bytes[count] = bytes[count - distance];
        }
    }
    return count == byteCount;
}

// MARK: Finding files

static uint8_t *readWhole(const char *path, size_t limit, size_t *size) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    long length = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    uint8_t *bytes = length > 0 && (size_t)length <= limit && fseek(file, 0, SEEK_SET) == 0 ? malloc((size_t)length) : NULL;
    if (bytes && fread(bytes, 1, (size_t)length, file) != (size_t)length) { free(bytes); bytes = NULL; }
    fclose(file);
    *size = bytes ? (size_t)length : 0;
    return bytes;
}

static uint32_t littleNumber(const uint8_t *bytes, int count) { uint32_t number = 0; while (count--) number = number << 8 | bytes[count]; return number; }

static int endsWith(const char *text, const char *end) { size_t length = strlen(text), endLength = strlen(end); return length > endLength && strcasecmp(text + length - endLength, end) == 0; }

// Its number, or -1 without memory.
static int addPlace(Collection *collection, int parent, const char *name, Place found) {
    const char *before = parent < 0 ? "" : collection->places[parent].path;
    size_t length = strlen(before) + strlen(name) + 2;
    found.parent = parent;
    found.name = strdup(name);
    found.path = malloc(length);
    if (found.path) snprintf(found.path, length, "%s%s%s", before, parent < 0 ? "" : "/", name);
    Place *place = found.name && found.path ? addItem(&collection->places, &collection->placeCount, sizeof *place) : NULL;
    if (!place) { free(found.name); free(found.path); return -1; }
    *place = found;
    return collection->placeCount - 1;
}

static void addFile(Collection *collection, int place, const char *name, Packing packing) {
    char *kept = strdup(name);
    FoundFile *file = kept ? addItem(&collection->files, &collection->fileCount, sizeof *file) : NULL;
    if (!file) { free(kept); return; }
    *file = (FoundFile){ .name = kept, .place = place, .packing = packing };
}

// What is packed at a place in an archive; NULL if it is not what it should be.
static uint8_t *takeOut(const uint8_t *bytes, size_t size, const Packing *packing) {
    if (size < 30 || packing->offset > size - 30) return NULL;
    const uint8_t *head = bytes + packing->offset;
    size_t start = packing->offset + 30 + littleNumber(head + 26, 2) + littleNumber(head + 28, 2);
    if (start > size || packing->packedSize > size - start) return NULL;
    uint8_t *unpacked = malloc(packing->size);
    if (!unpacked) return NULL;
    int isWhole = packing->method ? unpack(bytes + start, packing->packedSize, unpacked, packing->size) : packing->packedSize == packing->size;
    if (isWhole && !packing->method) memcpy(unpacked, bytes + start, packing->size);
    if (isWhole && checksumOf(0, unpacked, packing->size) == packing->checksum) return unpacked;
    free(unpacked);
    return NULL;
}

// The list of an archive's files is at its end and has their checksums, so only archives in it have to be unpacked.
static void lookIntoArchive(Collection *collection, int archive, const uint8_t *bytes, size_t size, int depth) {
    size_t end = size >= 22 ? size - 22 : 0;
    while (end && littleNumber(bytes + end, 4) != 0x06054B50) end--;
    if (!end) { collection->places[archive].isDamaged = 1; return; }
    size_t place = littleNumber(bytes + end + 16, 4);
    for (uint32_t left = littleNumber(bytes + end + 10, 2); left; left--) {
        if (place > size || size - place < 46 || littleNumber(bytes + place, 4) != 0x02014B50) { collection->places[archive].isDamaged = 1; return; }
        const uint8_t *entry = bytes + place;
        size_t nameLength = littleNumber(entry + 28, 2);
        Packing packing = { .method = entry[10], .checksum = littleNumber(entry + 16, 4), .packedSize = littleNumber(entry + 20, 4), .size = littleNumber(entry + 24, 4), .offset = littleNumber(entry + 42, 4) };
        if (nameLength > size - place - 46) { collection->places[archive].isDamaged = 1; return; }
        place += 46 + nameLength + littleNumber(entry + 30, 2) + littleNumber(entry + 32, 2);
        char *name = strndup((const char *)entry + 46, nameLength);
        if (!name) return;
        const char *slash = strrchr(name, '/'), *last = slash ? slash + 1 : name;
        int isInner = endsWith(name, ".zip"), canRead = !(entry[8] & 1) && (packing.method == 0 || packing.method == 8);
        if (!packing.size || last[0] == '.' || strncmp(name, "__MACOSX/", 9) == 0) {}     // folders, and what a Mac puts beside files
        else if (!canRead) collection->places[archive].isDamaged = 1;
        else if (isInner) {
            int inner = addPlace(collection, archive, name, (Place){ .isArchive = 1, .packing = packing });
            size_t innerSize = packing.size;
            uint8_t *unpacked = inner >= 0 && depth < DEEPEST_ARCHIVE && innerSize <= LARGEST_ARCHIVE ? takeOut(bytes, size, &packing) : NULL;
            if (unpacked) lookIntoArchive(collection, inner, unpacked, innerSize, depth + 1);
            else if (inner >= 0) collection->places[inner].isDamaged = 1;
            if (inner >= 0 && collection->places[inner].isDamaged) collection->places[archive].isDamaged = 1;
            free(unpacked);
        } else if (packing.size <= LARGEST_CHIP) addFile(collection, archive, name, packing);
        free(name);
    }
}

static void findFilesWithin(Collection *collection, int folder, int depth) {
    DIR *directory = depth < DEEPEST_FOLDER ? opendir(collection->places[folder].path) : NULL;
    if (!directory) return;
    for (struct dirent *entry; (entry = readdir(directory));) {
        if (entry->d_name[0] == '.' || strcmp(entry->d_name, "Games") == 0) continue;
        const char *before = collection->places[folder].path;
        size_t length = strlen(before) + strlen(entry->d_name) + 2, size;
        char *path = malloc(length);
        if (!path) break;
        snprintf(path, length, "%s/%s", before, entry->d_name);
        DIR *inner = opendir(path);
        int isArchive = !inner && endsWith(path, ".zip"), place = inner || isArchive ? addPlace(collection, folder, entry->d_name, (Place){ .isArchive = (uint8_t)isArchive }) : -1;
        if (inner) {
            closedir(inner);
            if (place >= 0) findFilesWithin(collection, place, depth + 1);
        } else {
            uint8_t *bytes = readWhole(path, isArchive ? LARGEST_ARCHIVE : LARGEST_CHIP, &size);
            if (isArchive && place >= 0) { if (bytes) lookIntoArchive(collection, place, bytes, size, 1); else collection->places[place].isDamaged = 1; }
            else if (bytes && !isArchive) addFile(collection, folder, entry->d_name, (Packing){ .checksum = checksumOf(0, bytes, size), .size = (uint32_t)size });
            free(bytes);
        }
        free(path);
    }
    closedir(directory);
}
void findFiles(Collection *collection, const char *folder) {
    int root = addPlace(collection, -1, folder, (Place){ .isArchive = 0 });
    if (root >= 0) findFilesWithin(collection, root, 0);
}

// MARK: Which games are where

static int isOf(const FoundFile *file, const Chip *chip) { return file->packing.checksum == chip->checksum && file->packing.size >= chip->from + chip->byteCount; }

// The set that a place belongs to: the outermost archive, or else the outermost folder with chips, or itself. The
// folder that findFiles was given is only for the files right in it.
static int setOf(const Collection *collection, int place) {
    int set = place;
    for (int around = place; collection->places[around].parent >= 0; around = collection->places[around].parent) {
        const Place *one = &collection->places[around];
        if (one->isArchive || one->hasChips) set = around;
        if (one->isArchive && !collection->places[one->parent].isArchive) break;
    }
    return set;
}

int countChips(const Collection *collection, const Game *game, int set) {
    int count = 0;
    for (int index = 0; index < game->chipCount; index++) for (int file = 0; file < collection->fileCount; file++) {
        if (isOf(&collection->files[file], &game->chips[index]) && setOf(collection, collection->files[file].place) == set) { count++; break; }
    }
    return count;
}

static int compareListed(const void *left, const void *right) {
    const Listed *first = left, *second = right;
    int order = strcasecmp(first->game->title, second->game->title);
    if (!order) order = strcmp(first->game->name, second->game->name);
    return order ? order : first->place - second->place;
}

// For each set how many of the game's chips it has; with `uses`, only of those that so few games have.
static void countHeld(const Collection *collection, const Game *game, const int *uses, int fewest, int *held, int *lastChip) {
    memset(held, 0, (size_t)collection->placeCount * sizeof *held);
    memset(lastChip, 0, (size_t)collection->placeCount * sizeof *lastChip);
    for (int index = 0; index < game->chipCount; index++) for (int file = 0; file < collection->fileCount; file++) {
        if ((uses && uses[index] != fewest) || !isOf(&collection->files[file], &game->chips[index])) continue;
        int set = setOf(collection, collection->files[file].place);
        if (lastChip[set] == index + 1) continue;
        lastChip[set] = index + 1;
        held[set]++;
    }
}

// A game is from the sets with those of its chips that the fewest others have. One that has another game whole, and of
// this one only a part, only has them because that game has them too.
static void listGame(Collection *collection, Game *game, int *held, int *rare, int *lastChip) {
    int fewest = 0, mostRare = 0, most = 0, isPlain = 0;
    int *uses = calloc((size_t)game->chipCount, sizeof *uses);
    if (!uses) return;
    for (int index = 0; index < game->chipCount; index++) {
        for (int other = 0; other < collection->gameCount; other++) {
            const Game *one = &collection->games[other];
            for (int chip = 0; chip < one->chipCount; chip++) if (one->chips[chip].checksum == game->chips[index].checksum) { uses[index]++; break; }
        }
        if (!index || uses[index] < fewest) fewest = uses[index];
    }
    countHeld(collection, game, NULL, 0, held, lastChip);
    countHeld(collection, game, uses, fewest, rare, lastChip);
    free(uses);
    for (int place = 0; place < collection->placeCount; place++) if (rare[place] > mostRare) mostRare = rare[place];
    for (int place = 0; place < collection->placeCount; place++) {
        if (rare[place] != mostRare) continue;
        if (held[place] > most) most = held[place];
        if (held[place] == game->chipCount || !collection->places[place].hasWholeGame) isPlain = 1;
    }
    for (int place = 0; place < collection->placeCount; place++) {
        if (rare[place] != mostRare || (isPlain ? held[place] != game->chipCount && collection->places[place].hasWholeGame : held[place] != most)) continue;
        Listed *listed = addItem(&collection->listed, &collection->listedCount, sizeof *listed);
        if (!listed) return;
        *listed = (Listed){ game, place };
        for (int around = place; around >= 0; around = collection->places[around].parent) collection->places[around].gameCount++;
    }
}

void matchFiles(Collection *collection) {
    for (int number = 0; number < collection->gameCount; number++) {
        Game *game = &collection->games[number];
        game->missingCount = 0;
        for (int index = 0; index < game->chipCount; index++) {
            Chip *chip = &game->chips[index];
            chip->source = -1;
            for (int file = 0; file < collection->fileCount; file++) {
                FoundFile *found = &collection->files[file];
                if (!isOf(found, chip)) continue;
                found->isKnown = collection->places[found->place].hasChips = 1;
                if (chip->source < 0) chip->source = file;
            }
            if (chip->source < 0) game->missingCount++;
        }
    }
    for (int file = 0; file < collection->fileCount; file++) collection->places[setOf(collection, collection->files[file].place)].isSet = 1;
    for (int place = 0; place < collection->placeCount; place++) if (collection->places[place].isArchive) collection->places[setOf(collection, place)].isSet = 1;
    int count = collection->placeCount, *held = calloc((size_t)count * 3 + 1, sizeof *held);
    for (int lists = 0; held && lists < 2; lists++) for (int number = 0; number < collection->gameCount; number++) {
        Game *game = &collection->games[number];
        if (!game->chipCount || game->missingCount) continue;
        if (lists) { listGame(collection, game, held, held + count, held + 2 * count); continue; }
        countHeld(collection, game, NULL, 0, held, held + count);
        for (int place = 0; place < count; place++) if (held[place] == game->chipCount) collection->places[place].hasWholeGame = 1;
    }
    free(held);
    if (collection->listedCount) qsort(collection->listed, (size_t)collection->listedCount, sizeof *collection->listed, compareListed);
}

// MARK: Reading them again

// The archive that was read last: a game's chips are mostly in the same.
typedef struct { uint8_t *bytes; size_t size; int place; } OpenArchive;

static uint8_t *readArchive(const Collection *collection, int place, size_t *size) {
    const Place *archive = &collection->places[place];
    if (!collection->places[archive->parent].isArchive) return readWhole(archive->path, LARGEST_ARCHIVE, size);
    size_t outerSize;
    uint8_t *outer = readArchive(collection, archive->parent, &outerSize), *bytes = outer ? takeOut(outer, outerSize, &archive->packing) : NULL;
    free(outer);
    *size = archive->packing.size;
    return bytes;
}

static uint8_t *readFound(const Collection *collection, const FoundFile *file, OpenArchive *open) {
    const Place *place = &collection->places[file->place];
    if (!place->isArchive) {
        size_t length = strlen(place->path) + strlen(file->name) + 2, size = 0;
        char *path = malloc(length);
        if (!path) return NULL;
        snprintf(path, length, "%s/%s", place->path, file->name);
        uint8_t *bytes = readWhole(path, LARGEST_CHIP, &size);
        free(path);
        if (bytes && size == file->packing.size) return bytes;
        free(bytes);
        return NULL;
    }
    if (!open->bytes || open->place != file->place) {
        free(open->bytes);
        open->bytes = readArchive(collection, file->place, &open->size);
        open->place = file->place;
    }
    return open->bytes ? takeOut(open->bytes, open->size, &file->packing) : NULL;
}

// MARK: Switching on

static uint8_t swapBits(uint8_t value, int left, int right) { int differs = (value >> left ^ value >> right) & 1; return (uint8_t)(value ^ (differs << left | differs << right)); }

// Some makers crossed lines between the chips and the board, so that nobody else's board could use them.
static void decipher(const Game *game, Board *board) {
    uint8_t *program = board->regions[RegionProgram], *tiles = board->regions[RegionTiles];
    if (strcmp(game->cipher, "eyes") == 0) {
        for (uint32_t place = 0; place < board->regionSizes[RegionProgram]; place++) program[place] = swapBits(program[place], 3, 5);
        for (uint32_t place = 0; place < board->regionSizes[RegionTiles]; place += 8) {
            uint8_t before[8];
            memcpy(before, tiles + place, 8);
            for (int index = 0; index < 8; index++) tiles[place + (uint32_t)index] = swapBits(before[(index & 2) | (index & 1) << 2 | index >> 2], 4, 6);
        }
    } else if (strcmp(game->cipher, "crazy") == 0) {
        static const uint8_t even[8] = { 0x20, 0x08, 0x28, 0x08, 0x10, 0x20, 0x18, 0x20 }, odd[8] = { 0x30, 0x30, 0x30, 0x18, 0x30, 0x30, 0x18, 0x30 };
        for (uint32_t place = 0; place < 0x4000; place++) program[place] ^= (place & 1 ? odd : even)[program[place] >> 3 & 7];
    }
}

Board *openBoard(const Collection *collection, const Game *game) {
    const BoardKind *kind = game->kind;
    size_t pictureSize = (size_t)(kind->width * kind->height) * 4, stateSize = (kind->stateSize + 15) & ~(size_t)15, size = ((sizeof(Board) + 15) & ~(size_t)15) + pictureSize + stateSize;
    for (int region = 0; region < RegionCount; region++) size += kind->regionSizes[region];
    Board *board = calloc(1, size);
    if (!board) return NULL;
    uint8_t *place = (uint8_t *)board + ((sizeof(Board) + 15) & ~(size_t)15);
    board->kind = kind;
    board->state = place; place += stateSize;
    board->picture = (uint32_t *)place; place += pictureSize;
    for (int region = 0; region < RegionCount; region++) { board->regions[region] = place; board->regionSizes[region] = kind->regionSizes[region]; place += kind->regionSizes[region]; }
    OpenArchive open = { NULL, 0, -1 };
    for (int index = 0; index < game->chipCount; index++) {
        const Chip *chip = &game->chips[index];
        uint8_t *bytes = chip->source < 0 ? NULL : readFound(collection, &collection->files[chip->source], &open);
        if (!bytes) { free(open.bytes); free(board); return NULL; }
        for (uint32_t byte = 0; byte < chip->byteCount; byte++) board->regions[chip->region][chip->to + byte * chip->step] = bytes[chip->from + byte];
        free(bytes);
    }
    free(open.bytes);
    decipher(game, board);
    setPorts(board, game, 0);
    kind->start(board);
    kind->reset(board);
    return board;
}

void closeBoard(Board *board) { free(board); }

void setPorts(Board *board, const Game *game, uint32_t held) {
    const Controls *controls = game->controls;
    memcpy(board->ports, controls->idle, PORT_COUNT);
    for (int number = 0; number < controls->switchCount; number++) {
        const Switch *one = &controls->switches[number];
        if (one->settingCount) board->ports[one->port] = (uint8_t)((board->ports[one->port] & ~one->mask) | one->settings[game->chosen[number]].value);
    }
    for (int number = 0; number < controls->contactCount; number++) if (held >> controls->contacts[number].action & 1) board->ports[controls->contacts[number].port] ^= controls->contacts[number].mask;
}

// MARK: The monitor

void sizeOnMonitor(const Game *game, int *width, int *height) {
    *width = game->turn ? game->kind->height : game->kind->width;
    *height = game->turn ? game->kind->width : game->kind->height;
}

void readMonitorRow(const Board *board, const Game *game, int row, uint32_t *pixels) {
    int width = board->kind->width, height = board->kind->height;
    if (game->turn == 0) memcpy(pixels, board->picture + row * width, (size_t)width * 4);
    else if (game->turn == 90) for (int x = 0; x < height; x++) pixels[x] = board->picture[(height - 1 - x) * width + row];
    else for (int x = 0; x < height; x++) pixels[x] = board->picture[x * width + width - 1 - row];
}

// MARK: What the boards share

void addSoundLevel(Board *board, int level, int rate) {
    board->soundSum += level;
    board->soundLevels++;
    board->soundPhase += SOUND_RATE;
    if (board->soundPhase < rate) return;
    board->soundPhase -= rate;
    int sample = (int)(board->soundSum / board->soundLevels);
    board->soundSum = 0;
    board->soundLevels = 0;
    // A loudspeaker does not follow what only stays high: some 14 Hz and slower are left out.
    board->soundRest += (sample * 256 - board->soundRest) / 256;
    sample -= board->soundRest / 256;
    sample = sample > 32767 ? 32767 : sample < -32767 ? -32767 : sample;
    if (board->soundCount < SOUND_CAPACITY) board->sound[board->soundCount++] = (int16_t)sample;
}

uint32_t colorOfResistors(uint8_t bits, const int weights[3], const int blueWeights[2]) {
    int red = 0, green = 0, blue = 0;
    for (int bit = 0; bit < 3; bit++) { if (bits >> bit & 1) red += weights[bit]; if (bits >> (bit + 3) & 1) green += weights[bit]; }
    for (int bit = 0; bit < 2; bit++) if (bits >> (bit + 6) & 1) blue += blueWeights[bit];
    return 0xFF000000 | (uint32_t)red << 16 | (uint32_t)green << 8 | (uint32_t)blue;
}
