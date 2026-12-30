// A memory card of 8 MB in the first slot: 16384 pages of 512 bytes, each with 16 beside them for sums that find and mend wrong bits.
#include "Ps2.h"

#define PAGE 528u
#define PAGES (PS2_CARD / PAGE)
#define BLOCK 16u                       // pages that are erased together

// MARK: - A new one

// Of 128 bytes: which columns of bits, and which lines, have an odd number of ones.
static void sumOf(const uint8_t *bytes, uint8_t sums[3]) {
    static const uint8_t masks[7] = { 0x55, 0x33, 0x0F, 0, 0xAA, 0xCC, 0xF0 };
    uint32_t columns = 0x77, lines = 0x7F, others = 0x7F;
    for (uint32_t at = 0; at < 128; at++) {
        for (int bit = 0; bit < 7; bit++) columns ^= (uint32_t)__builtin_parity(bytes[at] & masks[bit]) << bit;
        if (__builtin_parity(bytes[at])) { lines ^= ~at; others ^= at; }
    }
    sums[0] = (uint8_t)columns; sums[1] = lines & 0x7F; sums[2] = (uint8_t)others;
}
static void setPage(uint8_t *card, uint32_t page, const uint8_t bytes[512]) {
    uint8_t *to = card + page * PAGE;
    memcpy(to, bytes, 512); memset(to + 512, 0, 16);
    for (uint32_t part = 0; part < 4; part++) sumOf(bytes + part * 128, to + 512 + part * 3);
}
static void put(uint8_t *to, uint32_t value, int count) { for (int index = 0; index < count; index++) to[index] = (uint8_t)(value >> index * 8); }

// With the PlayStation's own list of files, and none in it. Two pages are a cluster; it says of each which one comes behind it.
enum { ListOfLists = 8, List = 9, FirstFree = 41, EndFree = 8135 };
void ps2CardFormat(uint8_t *card) {
    static const uint8_t born[8] = { 0, 0, 0, 0, 1, 1, 0xD0, 0x07 };       // the first of January 2000
    uint8_t page[512] = { 0 };
    memset(card, 0xFF, PS2_CARD);
    memcpy(page, "Sony PS2 Memory Card Format 1.2.0.0", 35);
    put(page + 0x28, 512, 2); put(page + 0x2A, 2, 2); put(page + 0x2C, BLOCK, 2); put(page + 0x2E, 0xFF00, 2);
    put(page + 0x30, PAGES / 2, 4); put(page + 0x34, FirstFree, 4); put(page + 0x38, EndFree, 4);
    put(page + 0x40, 1023, 4); put(page + 0x44, 1022, 4); put(page + 0x50, ListOfLists, 4);
    memset(page + 0xD0, 0xFF, 128);         // no block is bad
    page[0x150] = 2; page[0x151] = 0x2B;
    setPage(card, 0, page);
    for (uint32_t half = 0; half < 2; half++) {
        memset(page, 0xFF, sizeof page);
        for (uint32_t index = 0; index < 128 && half * 128 + index < 32; index++) put(page + index * 4, List + half * 128 + index, 4);
        setPage(card, ListOfLists * 2 + half, page);
    }
    for (uint32_t number = 0; number < 64; number++) {
        for (uint32_t index = 0; index < 128; index++) put(page + index * 4, number * 128 + index < EndFree ? 0x7FFFFFFF : 0xFFFFFFFF, 4);
        if (!number) put(page, 0xFFFFFFFF, 4);
        setPage(card, List * 2 + number, page);
    }
    for (uint32_t number = 0; number < 2; number++) { // the folder itself, and the one around it
        memset(page, 0, sizeof page);
        put(page, number ? 0xA426 : 0x8427, 2); put(page + 4, number ? 0 : 2, 4);
        memcpy(page + 8, born, 8); memcpy(page + 0x18, born, 8);
        memcpy(page + 0x40, "..", number + 1);
        setPage(card, FirstFree * 2 + number, page);
    }
}

// MARK: - What it is told

// Each order's last two bytes are the card's: that it has understood, and the byte that it was told to end with.
void cardAnswer(Ps2 *machine, const uint8_t *in, uint32_t size, uint8_t *out) {
    memset(out, 0xFF, size);
    if (size < 4 || in[1] == 0x52) return;         // it is no card of a PlayStation 1
    uint8_t *data = machine->card + machine->cardState.at, sum = 0;
    uint32_t count = in[2], room = PS2_CARD - machine->cardState.at;
    out[size - 2] = 0x2B; out[size - 1] = machine->cardState.ending;
    switch (in[1]) {
    case 0x21: case 0x22: case 0x23:
        machine->cardState.at = (in[2] | (uint32_t)in[3] << 8 | (uint32_t)in[4] << 16 | (uint32_t)in[5] << 24) % PAGES * PAGE;
        break;
    case 0x26: {
        static const uint8_t shape[8] = { 0, 2, BLOCK, 0, 0, PAGES >> 8, 0, 0 };
        if (size < 13) break;
        out[2] = 0x2B; memcpy(out + 3, shape, 8);
        for (int index = 0; index < 8; index++) sum ^= shape[index];
        out[11] = sum;
        break;
    }
    case 0x27: machine->cardState.ending = in[2]; out[size - 1] = in[2]; break;
    case 0x28: out[2] = 0x2B; out[3] = machine->cardState.ending; break;
    case 0x42:
        if (count + 6 > size || count > room) break;
        memcpy(data, in + 3, count);
        machine->cardState.at += count; machine->cardChanges++;
        break;
    case 0x43:
        if (count + 6 > size || count > room) break;
        out[3] = 0x2B; memcpy(out + 4, data, count);
        for (uint32_t index = 0; index < count; index++) sum ^= data[index];
        out[4 + count] = sum;
        machine->cardState.at += count;
        break;
    case 0x82: {
        uint32_t start = machine->cardState.at / PAGE / BLOCK * BLOCK * PAGE;
        memset(machine->card + start, 0xFF, BLOCK * PAGE);
        machine->cardChanges++;
        break;
    }
    case 0xF0: // it shows that it is a real one; nobody here asks how
        if (size < 14 || !(1u << (in[2] & 31) & 0x000A8016u)) break;
        out[3] = 0x2B; memset(out + 4, 0, 9);
        break;
    }
}
