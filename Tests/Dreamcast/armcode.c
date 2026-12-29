// Compiled for the ARM7 and for this Mac: both have to come to the same. No library, no 64 bits, no division.
typedef unsigned int u32; typedef signed char s8; typedef unsigned char u8;
u32 work(u32 seed, u32 *room, u32 count) {
    u32 sum = seed;
    u8 *bytes = (u8 *)room;
    for (u32 index = 0; index < count; index++) { seed = seed * 1664525 + 1013904223; room[index] = seed; }
    for (u32 index = 1; index < count; index++) { // in order
        u32 one = room[index], at = index;
        while (at && room[at - 1] > one) { room[at] = room[at - 1]; at--; }
        room[at] = one;
    }
    for (u32 index = 0; index < count * 4; index++) { bytes[index] ^= (u8)(sum >> (index & 24)); sum = (sum << 5 | sum >> 27) + (u32)(s8)bytes[index] - (index & 7 ? bytes[index - 1] : 3u); }
    for (u32 index = 0; index < count; index++) {
        int value = (int)room[index];
        switch (value & 7) {
        case 0: sum += (u32)(value >> (sum & 31)); break;
        case 1: sum ^= (u32)value >> (value >> 3 & 31); break;
        case 2: sum -= (u32)value << (sum >> 27); break;
        case 3: sum = value < 0 ? sum & ~(u32)value : sum | (u32)value; break;
        case 4: sum += value > (int)sum ? 11 : 7; break;
        case 5: sum = sum * (u32)value + (sum > (u32)value); break;
        case 6: { u32 low = sum + (u32)value; sum = low + (low < sum) * 3; break; }
        default: sum = sum >> 1 | sum << 31;
        }
    }
    return sum;
}
