// Object files, and joining them to a program. Both are ELF files for Arm64.
#include "Compiler.h"
#include "DriverKernel.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// MARK: - Building an object

ObjectFile *makeObject(const char *name) {
    ObjectFile *object = make(sizeof *object);
    object->name = name;
    object->lastSection = &object->sections;
    object->lastSymbol = &object->symbols;
    return object;
}

Section *addSection(ObjectFile *object, const char *name, SectionKind kind, uint32_t alignment) {
    Section *section = make(sizeof *section);
    section->name = name;
    section->kind = kind;
    section->alignment = alignment ? alignment : 1;
    *object->lastSection = section;
    object->lastSection = &section->next;
    return section;
}

Symbol *addSymbol(ObjectFile *object, const char *name) {
    Symbol *symbol = make(sizeof *symbol);
    symbol->name = name;
    *object->lastSymbol = symbol;
    object->lastSymbol = &symbol->next;
    return symbol;
}

uint8_t *extendSection(Section *section, uint32_t byteCount) {
    if (section->size + byteCount > section->capacity) {
        uint32_t capacity = section->capacity * 2 > section->size + byteCount ? section->capacity * 2 : section->size + byteCount;
        if (section->kind == SectionCode && capacity < 256) capacity = 256;
        uint8_t *bytes = make(capacity);
        if (section->size) memcpy(bytes, section->bytes, section->size);
        section->bytes = bytes;
        section->capacity = capacity;
    }
    section->size += byteCount;
    return section->bytes + section->size - byteCount;
}

void addRelocation(Section *section, uint32_t offset, uint32_t kind, Symbol *symbol, int64_t addend) {
    section->relocations = withRoom(section->relocations, section->relocationCount, &section->relocationCapacity, sizeof *section->relocations);
    section->relocations[section->relocationCount++] = (Relocation){ offset, kind, symbol, addend };
}

// MARK: - What is needed

static Section *waiting;        // needed, but nobody has looked yet at what it needs

static void need(Section *section) {
    if (!section || section->isNeeded) return;
    section->isNeeded = 1;
    section->nextNeeded = waiting;
    waiting = section;
}

static Symbol *definitionOf(Symbol *symbol) {
    if (symbol->section || symbol->isLocal) return symbol;
    return nameFor(symbol->name, (uint32_t)strlen(symbol->name))->definition;
}

// `joins`: names mean what any object defines.
static void followNeeds(int joins) {
    while (waiting) {
        Section *section = waiting;
        waiting = section->nextNeeded;
        for (uint32_t index = 0; index < section->relocationCount; index++) {
            Relocation *relocation = &section->relocations[index];
            if (!relocation->kind) continue;
            Symbol *meant = joins ? definitionOf(relocation->symbol) : relocation->symbol;
            relocation->symbol->meant = meant;
            if (meant) need(meant->section);
        }
    }
}

void dropUnusedSections(ObjectFile *object) {
    for (Symbol *symbol = object->symbols; symbol; symbol = symbol->next) if (!symbol->isLocal) need(symbol->section);
    followNeeds(0);
    Section **section = &object->sections;
    while (*section) { if ((*section)->isNeeded) section = &(*section)->next; else *section = (*section)->next; }
    object->lastSection = section;
    Symbol **symbol = &object->symbols;
    while (*symbol) { if (!(*symbol)->isLocal || ((*symbol)->section && (*symbol)->section->isNeeded)) symbol = &(*symbol)->next; else *symbol = (*symbol)->next; }
    object->lastSymbol = symbol;
}

// MARK: - ELF

typedef struct { uint8_t mark[16]; uint16_t type, machine; uint32_t version; uint64_t entry, segments, sections; uint32_t flags; uint16_t size, segmentSize, segmentCount, sectionSize, sectionCount, names; } FileHead;
typedef struct { uint32_t name, type; uint64_t flags, address, offset, size; uint32_t link, information; uint64_t alignment, entrySize; } SectionHead;
typedef struct { uint32_t name; uint8_t information, other; uint16_t section; uint64_t value, size; } SymbolEntry;
typedef struct { uint64_t offset, information; int64_t addend; } RelocationEntry;
typedef struct { uint32_t type, flags; uint64_t offset, address, physical, fileSize, memorySize, alignment; } Segment;
_Static_assert(sizeof(FileHead) == 64 && sizeof(SectionHead) == 64 && sizeof(SymbolEntry) == 24 && sizeof(Segment) == 56, "as in the files");

enum { FileObject = 1, FileProgram = 2, MachineArm64 = 183 };
enum { HeadBytes = 1, HeadSymbols = 2, HeadTexts = 3, HeadRelocations = 4, HeadZero = 8 };
enum { FlagWritten = 1, FlagLoaded = 2, FlagCode = 4, FlagLinksToSection = 0x40 };

static FileHead fileHead(uint16_t type) {
    FileHead head = { .mark = { 0x7F, 'E', 'L', 'F', 2, 1, 1 }, .type = type, .machine = MachineArm64, .version = 1, .size = sizeof(FileHead) };
    return head;
}

typedef struct { uint8_t *bytes; uint32_t size, capacity; } Buffer;

static uint32_t append(Buffer *buffer, const void *bytes, uint32_t count) {
    uint32_t start = buffer->size;
    if (start + count > buffer->capacity) {
        uint32_t capacity = buffer->capacity * 2 > start + count ? buffer->capacity * 2 : start + count + 4096;
        uint8_t *larger = make(capacity);
        if (start) memcpy(larger, buffer->bytes, start);
        buffer->bytes = larger;
        buffer->capacity = capacity;
    }
    if (bytes) memcpy(buffer->bytes + start, bytes, count);
    buffer->size += count;
    return start;
}
static void align(Buffer *buffer, uint32_t alignment) { while (buffer->size % alignment) append(buffer, "", 1); }

static void writeWholeFile(const char *path, const Buffer *buffer, int permissions) {
    unlink(path);       // it may be running
    int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, permissions);
    if (file < 0) fail(NULL, "%s cannot be written", path);
    for (uint32_t written = 0; written < buffer->size;) {
        ssize_t count = write(file, buffer->bytes + written, buffer->size - written);
        if (count <= 0) { close(file); unlink(path); fail(NULL, "%s cannot be written: there may be no room", path); }
        written += (uint32_t)count;
    }
    close(file);
}

void writeObject(const ObjectFile *object, const char *path) {
    Buffer file = { 0 }, symbols = { 0 }, texts = { 0 }, heads = { 0 };
    FileHead head = fileHead(FileObject);
    append(&file, &head, sizeof head);
    append(&texts, "", 1);
    append(&symbols, NULL, sizeof(SymbolEntry));
    append(&heads, NULL, sizeof(SectionHead));
    memset(symbols.bytes, 0, sizeof(SymbolEntry));
    memset(heads.bytes, 0, sizeof(SectionHead));
    uint32_t sectionCount = 1, symbolCount = 1, localCount = 1;
    for (Section *section = object->sections; section; section = section->next) section->number = sectionCount++;
    for (int isLocal = 1; isLocal >= 0; isLocal--) {
        for (Symbol *symbol = object->symbols; symbol; symbol = symbol->next) {
            if (symbol->isLocal != isLocal) continue;
            symbol->number = symbolCount++;
            SymbolEntry entry = { append(&texts, symbol->name, (uint32_t)strlen(symbol->name) + 1), (uint8_t)((isLocal ? 0 : 0x10) | (symbol->section ? (symbol->isFunction ? 2 : 1) : 0)), 0,
                                  (uint16_t)(symbol->section ? symbol->section->number : 0), symbol->value, symbol->size };
            append(&symbols, &entry, sizeof entry);
        }
        if (isLocal) localCount = symbolCount;
    }
    for (const Section *section = object->sections; section; section = section->next) {
        if (section->kind != SectionZero) align(&file, section->alignment);
        SectionHead entry = { .name = append(&texts, section->name, (uint32_t)strlen(section->name) + 1), .type = section->kind == SectionZero ? HeadZero : HeadBytes,
                              .flags = (uint64_t)(FlagLoaded | (section->kind == SectionCode ? FlagCode : section->kind == SectionConstant ? 0 : FlagWritten)),
                              .offset = file.size, .size = section->size, .alignment = section->alignment };
        if (section->kind != SectionZero && section->size) append(&file, section->bytes, section->size);
        append(&heads, &entry, sizeof entry);
    }
    uint32_t symbolSection = sectionCount;
    for (const Section *section = object->sections; section; section = section->next) if (section->relocationCount) symbolSection++;
    for (const Section *section = object->sections; section; section = section->next) {
        if (!section->relocationCount) continue;
        align(&file, 8);
        uint32_t start = file.size;
        for (uint32_t index = 0; index < section->relocationCount; index++) {
            const Relocation *relocation = &section->relocations[index];
            if (!relocation->kind) continue;
            RelocationEntry entry = { relocation->offset, (uint64_t)relocation->symbol->number << 32 | relocation->kind, relocation->addend };
            append(&file, &entry, sizeof entry);
        }
        uint32_t name = append(&texts, ".rela", 5);
        append(&texts, section->name, (uint32_t)strlen(section->name) + 1);
        SectionHead entry = { .name = name, .type = HeadRelocations, .flags = FlagLinksToSection, .offset = start, .size = file.size - start, .link = symbolSection,
                              .information = section->number, .alignment = 8, .entrySize = sizeof(RelocationEntry) };
        append(&heads, &entry, sizeof entry);
        sectionCount++;
    }
    align(&file, 8);
    uint32_t symbolNames = append(&texts, ".symtab", 8), textNames = append(&texts, ".strtab", 8);
    SectionHead symbolHead = { .name = symbolNames, .type = HeadSymbols, .offset = append(&file, symbols.bytes, symbols.size), .size = symbols.size, .link = sectionCount + 1,
                               .information = localCount, .alignment = 8, .entrySize = sizeof(SymbolEntry) };
    SectionHead textHead = { .name = textNames, .type = HeadTexts, .offset = append(&file, texts.bytes, texts.size), .size = texts.size, .alignment = 1 };
    append(&heads, &symbolHead, sizeof symbolHead);
    append(&heads, &textHead, sizeof textHead);
    align(&file, 8);
    head.sections = append(&file, heads.bytes, heads.size);
    head.sectionSize = sizeof(SectionHead);
    head.sectionCount = (uint16_t)(sectionCount + 2);
    head.names = (uint16_t)(sectionCount + 1);
    memcpy(file.bytes, &head, sizeof head);
    writeWholeFile(path, &file, 0644);
}

ObjectFile *readObject(const char *path) {
    size_t size;
    uint8_t *bytes = readWholeFile(path, &size);
    if (!bytes) fail(NULL, "%s cannot be read", path);
    const FileHead *head = (const FileHead *)bytes;
    if (size < sizeof *head || memcmp(head->mark, "\177ELF\2\1", 6) != 0 || head->type != FileObject || head->machine != MachineArm64 || head->sections + (uint64_t)head->sectionCount * sizeof(SectionHead) > size) {
        fail(NULL, "%s is not an object file for this processor", path);
    }
    const SectionHead *heads = (const SectionHead *)(bytes + head->sections);
    ObjectFile *object = makeObject(path);
    Section **sections = make(head->sectionCount * sizeof *sections);
    const char *names = (const char *)bytes + heads[head->names].offset;
    for (uint32_t index = 0; index < head->sectionCount; index++) {
        const SectionHead *entry = &heads[index];
        if (entry->type != HeadZero && entry->offset + entry->size > size) fail(NULL, "%s is damaged", path);
        if ((entry->type != HeadBytes && entry->type != HeadZero) || !(entry->flags & FlagLoaded)) continue;
        SectionKind kind = entry->type == HeadZero ? SectionZero : entry->flags & FlagCode ? SectionCode : entry->flags & FlagWritten ? SectionData : SectionConstant;
        Section *section = sections[index] = addSection(object, names + entry->name, kind, (uint32_t)entry->alignment);
        section->size = section->capacity = (uint32_t)entry->size;
        section->bytes = kind == SectionZero ? NULL : bytes + entry->offset;
    }
    Symbol **symbols = NULL;
    for (uint32_t index = 0; index < head->sectionCount; index++) {
        if (heads[index].type != HeadSymbols) continue;
        const SymbolEntry *entries = (const SymbolEntry *)(bytes + heads[index].offset);
        const char *texts = (const char *)bytes + heads[heads[index].link].offset;
        uint32_t count = (uint32_t)(heads[index].size / sizeof *entries);
        symbols = make(count * sizeof *symbols);
        for (uint32_t number = 0; number < count; number++) {
            const SymbolEntry *entry = &entries[number];
            Symbol *symbol = symbols[number] = addSymbol(object, texts + entry->name);
            symbol->value = entry->value;
            symbol->size = entry->size;
            symbol->isLocal = entry->information >> 4 == 0;
            symbol->isFunction = (entry->information & 15) == 2;
            symbol->section = entry->section && entry->section < head->sectionCount ? sections[entry->section] : NULL;
        }
    }
    for (uint32_t index = 0; index < head->sectionCount; index++) {
        if (heads[index].type != HeadRelocations || !sections[heads[index].information] || !symbols) continue;
        const RelocationEntry *entries = (const RelocationEntry *)(bytes + heads[index].offset);
        for (uint32_t number = 0; number < heads[index].size / sizeof *entries; number++) {
            addRelocation(sections[heads[index].information], (uint32_t)entries[number].offset, (uint32_t)entries[number].information, symbols[entries[number].information >> 32], entries[number].addend);
        }
    }
    return object;
}

// MARK: - Joining

#define PROGRAM_START 0x10000000u       // Library/Program.ld has the same
#define PAGE 4096u

static uint32_t read32(const uint8_t *bytes) { return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24; }
static void write32(uint8_t *bytes, uint32_t value) { for (int index = 0; index < 4; index++) bytes[index] = (uint8_t)(value >> 8 * index); }

static void relocate(const Section *section, const Relocation *relocation) {
    uint8_t *at = section->bytes + relocation->offset;
    const Symbol *meant = relocation->symbol->meant;
    uint64_t target = (meant->section ? meant->section->address : 0) + meant->value + (uint64_t)relocation->addend, place = section->address + relocation->offset;
    int64_t distance = (int64_t)(target - place);
    uint32_t instruction = read32(at), low = (uint32_t)target & 4095;
    switch (relocation->kind) {
    case RelocationWord64: write32(at, (uint32_t)target); write32(at + 4, (uint32_t)(target >> 32)); return;
    case RelocationWord32: write32(at, (uint32_t)target); return;
    case RelocationPage: {
        uint32_t pages = (uint32_t)((int64_t)((target & ~(uint64_t)4095) - (place & ~(uint64_t)4095)) >> 12);
        write32(at, instruction | (pages & 3) << 29 | (pages >> 2 & 0x7FFFF) << 5);
        return;
    }
    case RelocationPageOffset: case RelocationLoad8: write32(at, instruction | low << 10); return;
    case RelocationLoad16: write32(at, instruction | low >> 1 << 10); return;
    case RelocationLoad32: write32(at, instruction | low >> 2 << 10); return;
    case RelocationLoad64: write32(at, instruction | low >> 3 << 10); return;
    case RelocationLoad128: write32(at, instruction | low >> 4 << 10); return;
    case RelocationConditional: write32(at, instruction | ((uint32_t)(distance >> 2) & 0x7FFFF) << 5); return;
    case RelocationJump: case RelocationCall:
        if (distance < -(1 << 27) || distance >= 1 << 27) fail(NULL, "the program is too large");
        write32(at, instruction | ((uint32_t)(distance >> 2) & 0x3FFFFFF));
        return;
    default: fail(NULL, "%s needs something cc does not know (%u)", section->name, relocation->kind);
    }
}

static void collectDefinitions(ObjectFile *objects) {
    for (ObjectFile *object = objects; object; object = object->next) {
        for (Section *section = object->sections; section; section = section->next) section->isNeeded = 0;
        for (Symbol *symbol = object->symbols; symbol; symbol = symbol->next) {
            if (symbol->isLocal || !symbol->section) continue;
            Name *name = nameFor(symbol->name, (uint32_t)strlen(symbol->name));
            if (name->definition) fail(NULL, "%s is defined twice, the second time in %s", symbol->name, object->name);
            name->definition = symbol;
        }
    }
    waiting = NULL;
}

static Symbol *definitionNamed(const char *name) { return nameFor(name, (uint32_t)strlen(name))->definition; }

// Finds all that is needed by what is needed already.
static void findNeeds(ObjectFile *objects) {
    uint32_t missing = 0;
    followNeeds(1);
    for (ObjectFile *object = objects; object; object = object->next) {
        for (const Section *section = object->sections; section; section = section->next) {
            for (uint32_t index = 0; section->isNeeded && index < section->relocationCount; index++) {
                Symbol *symbol = section->relocations[index].symbol;
                if (!section->relocations[index].kind || symbol->meant || symbol->number == 0xFFFFFFFF) continue;
                symbol->number = 0xFFFFFFFF;    // said once
                fprintf(stderr, "cc: %s is used in %s but defined nowhere\n", symbol->name, object->name);
                missing++;
            }
        }
    }
    if (missing) exit(1);
}

// Gives the needed sections of one kind their addresses; where the next can begin.
static uint64_t placeSections(ObjectFile *objects, SectionKind kind, uint64_t address) {
    for (ObjectFile *object = objects; object; object = object->next) {
        for (Section *section = object->sections; section; section = section->next) {
            if (!section->isNeeded || section->kind != kind) continue;
            address = (address + section->alignment - 1) / section->alignment * section->alignment;
            section->address = address;
            address += section->size;
        }
    }
    return address;
}

// Puts what the sections contain into `bytes`, which begin at the address `start`.
static void fillImage(ObjectFile *objects, uint8_t *bytes, uint64_t start) {
    for (ObjectFile *object = objects; object; object = object->next) {
        for (const Section *section = object->sections; section; section = section->next) {
            if (!section->isNeeded || section->kind == SectionZero) continue;
            for (uint32_t index = 0; index < section->relocationCount; index++) if (section->relocations[index].kind) relocate(section, &section->relocations[index]);
            if (section->size) memcpy(bytes + (section->address - start), section->bytes, section->size);
        }
    }
}

void linkProgram(ObjectFile *objects, const char *path) {
    collectDefinitions(objects);
    Symbol *start = definitionNamed("programStart");
    if (!start) fail(NULL, "the library is missing");
    need(start->section);
    findNeeds(objects);
    uint64_t codeEnd = placeSections(objects, SectionConstant, placeSections(objects, SectionCode, PROGRAM_START));
    uint64_t dataStart = (codeEnd + PAGE - 1) & ~(uint64_t)(PAGE - 1), dataEnd = placeSections(objects, SectionData, dataStart), address = placeSections(objects, SectionZero, dataEnd);
    Buffer file = { 0 };
    uint32_t fileSize = PAGE + (uint32_t)(dataEnd - PROGRAM_START);
    append(&file, NULL, fileSize);
    memset(file.bytes, 0, fileSize);
    fillImage(objects, file.bytes + PAGE, PROGRAM_START);
    FileHead head = fileHead(FileProgram);
    head.entry = start->section->address + start->value;
    head.segments = sizeof head;
    head.segmentSize = sizeof(Segment);
    head.segmentCount = address > dataStart ? 2 : 1;
    Segment segments[2] = {
        { 1, 5, PAGE, PROGRAM_START, PROGRAM_START, codeEnd - PROGRAM_START, codeEnd - PROGRAM_START, PAGE },
        { 1, 6, PAGE + (dataStart - PROGRAM_START), dataStart, dataStart, dataEnd - dataStart, address - dataStart, PAGE }
    };
    memcpy(file.bytes, &head, sizeof head);
    memcpy(file.bytes + sizeof head, segments, sizeof segments);
    writeWholeFile(path, &file, 0755);
}

void linkDriver(ObjectFile *objects, const char *path) {
    // The one thing nobody writes: where the kernel puts the address of its functions.
    ObjectFile *own = makeObject("the driver");
    Symbol *kernel = addSymbol(own, "driverKernel");
    kernel->section = addSection(own, ".bss.driverKernel", SectionZero, 8);
    kernel->section->size = 8;
    own->next = objects;
    objects = own;

    collectDefinitions(objects);
    const Symbol *start = definitionNamed("startDriver"), *stop = definitionNamed("stopDriver");
    if (!start) fail(NULL, "a driver needs a function startDriver");
    need(start->section);
    if (stop) need(stop->section);
    need(kernel->section);
    findNeeds(objects);
    // stopDriver is never at 0, which means that there is none: something is always before it.
    Buffer file = { 0 };
    struct X51DriverFile head = { .mark = X51_DRIVER_MARK, .version = X51_DRIVER_VERSION };
    uint64_t end = placeSections(objects, SectionData, placeSections(objects, SectionConstant, placeSections(objects, SectionCode, 8)));
    end = (end + 7) & ~(uint64_t)7;
    head.fileBytes = (uint32_t)end;
    head.memoryBytes = (uint32_t)placeSections(objects, SectionZero, end);
    if (head.memoryBytes > X51_LARGEST_DRIVER) fail(NULL, "a driver can have at most %u bytes, not %u", X51_LARGEST_DRIVER, head.memoryBytes);
    append(&file, NULL, (uint32_t)sizeof head + head.fileBytes);
    memset(file.bytes, 0, file.size);
    fillImage(objects, file.bytes + sizeof head, 0);
    for (const ObjectFile *object = objects; object; object = object->next) {
        for (const Section *section = object->sections; section; section = section->next) {
            for (uint32_t index = 0; section->isNeeded && index < section->relocationCount; index++) {
                const Relocation *relocation = &section->relocations[index];
                if (relocation->kind == RelocationWord32) fail(NULL, "%s has an address in 32 bits, which a driver cannot", section->name);
                if (relocation->kind != RelocationWord64) continue;
                uint32_t place = (uint32_t)section->address + relocation->offset;
                append(&file, &place, sizeof place);
                head.fixupCount++;
            }
        }
    }
    head.start = (uint32_t)(start->section->address + start->value);
    head.stop = stop ? (uint32_t)(stop->section->address + stop->value) : 0;
    head.kernelPlace = (uint32_t)kernel->section->address;
    memcpy(file.bytes, &head, sizeof head);
    writeWholeFile(path, &file, 0644);
}
