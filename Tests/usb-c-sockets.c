// What Sockets.c asks a Mac mini's USB-C chips and makes of their answers, on the Mac, with a made-up bus:
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi -IX51/Shared Tests/usb-c-sockets.c -o /tmp/usb-c-sockets && /tmp/usb-c-sockets
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define X51_PERIPHERALS_H       // the kernel's own headers stay out
typedef uint64_t PhysicalAddress;
#include "DriverKernel.h"
#define formatText snprintf
#define kernelPrint printf
static uint32_t readDevice(PhysicalAddress address);
static void writeDevice(PhysicalAddress address, uint32_t value);
static uint32_t slept;
static void sleepMilliseconds(uint32_t milliseconds) { slept += milliseconds; }
int volumeIsMounted(void);
int volumeIsMounted(void) { return 1; }
int publishOwnDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context);
int publishOwnDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context) { (void)name; (void)permissions; (void)calls; (void)context; return 0; }
static _Noreturn void endKernelProcess(void) { __builtin_trap(); }
static void startKernelProcess(const char *name, void (*body)(void)) { (void)name; (void)body; }
void startSockets(void);
static int wiresAre;            // 0 taken back, 1 given, 2 given and turned
static uint32_t givenCount;
static const char *giveWiresToThunderbolt(int isTurned) { givenCount++; wiresAre = 1 + isTurned; return NULL; }
static uint32_t cableGiven;
static void takeWiresBack(void) { assert(!cableGiven); wiresAre = 0; }
#define CABLE_IS_THERE 1u
#define CABLE_IS_TURNED 2u
#define CABLE_IS_ACTIVE 4u
#define CABLE_LISTENS_BOTH_WAYS 8u
#define CABLE_IS_FAST 16u
#define CABLE_IS_THUNDERBOLT 1024u

static const char *controllerTrouble, *deviceName;
static const char *startThunderbolt(uint32_t cable) { assert(wiresAre && !cableGiven); cableGiven = cable; return controllerTrouble; }
static const char *tendThunderbolt(void) { return cableGiven ? controllerTrouble : NULL; }
static int hurryPicture(void) { return 0; }
static int isScreenless;
static int deviceMayHaveScreen(void) { return !isScreenless; }
int socketMayHaveScreen(void);
static void stopThunderbolt(void) { cableGiven = 0; }
static const char *thunderboltName(void) { return deviceName; }
#include "../X51/Kernel/AppleSilicon/Sockets.c"

// The bus with two chips. What they answer at first is what a real mini's did on 2026-12-31: nothing left, another Mac right.
typedef struct { uint8_t place, length; uint32_t state, agreed; } Chip;
static Chip chips[2] = { { 0x38, 4, 0x10000000, 0 }, { 0x3F, 4, 0x1000B21D, 0x12C00093 } };
static uint32_t busState, sent[8], sentCount, came[8], cameCount, taken;
static int isStuck;

static void writeDevice(PhysicalAddress address, uint32_t value) {
    if (address == BUS_CONTROL && value & CONTROL_FORGETS) sentCount = cameCount = taken = 0;
    if (address == BUS_STATE) busState &= ~value;
    if (address != BUS_SEND) return;
    assert(sentCount < 8);
    sent[sentCount++] = value;
    if (!(value & SEND_ENDS) || isStuck) return;
    assert(sentCount == 4 && value == (SEND_READS | SEND_ENDS | 5) && sent[0] >> 8 == 1 && !(sent[0] & 1) && sent[2] == (sent[0] | 1));
    busState |= STATE_IS_OVER;
    for (int index = 0; index < 2; index++) if (chips[index].place == (sent[0] & 0xFF) >> 1) {
        assert(sent[1] == 0x1A || sent[1] == 0x5F);
        uint32_t word = sent[1] == 0x1A ? chips[index].state : chips[index].agreed;
        came[0] = chips[index].length;
        for (int byte = 0; byte < 4; byte++) came[1 + byte] = word >> 8 * byte & 0xFF;
        cameCount = 5;
        return;
    }
    busState |= STATE_REFUSED;
}
static uint32_t readDevice(PhysicalAddress address) {
    if (address == BUS_STATE) return busState;
    if (address == BUS_RECEIVED) return taken < cameCount ? came[taken++] : RECEIVED_NOTHING;
    return 0;
}

static void says(int index, const char *wanted) {
    char text[128];
    int length = describe(&sockets[index], text, sizeof text);
    if (strcmp(text, wanted)) { printf("%sin place of\n%s", text, wanted); assert(0); }
    assert(length == (int)strlen(text));
}
static void agrees(uint32_t agreed, const char *use) {
    char wanted[128];
    chips[0].state = 1; chips[0].agreed = agreed;
    look(&sockets[0]);
    snprintf(wanted, sizeof wanted, "back left: %s (00000001 %08x)\n", use, agreed);
    says(0, wanted);
}

int main(void) {
    assert(look(&sockets[0]) && look(&sockets[1]) && !look(&sockets[0]) && !look(&sockets[1]));
    says(0, "back left: empty\n");
    says(1, "back right: USB4, plug turned (1000b21d 12c00093)\n");

    char bytes[256];        // in small pieces, as a program may read it
    uint32_t position = 0, length = 0;
    for (int count; (count = readSockets(NULL, &(DeviceRequest){ (uint8_t *)bytes + length, 7, &position, 0 }));) length += (uint32_t)count;
    bytes[length] = 0;
    assert(!strcmp(bytes, "back left: empty\nback right: USB4, plug turned (1000b21d 12c00093)\n"));

    agrees(0x00010001, "Thunderbolt");
    agrees(0x00010007, "Thunderbolt, plug turned, active cable");
    agrees(0x00000101, "a monitor");
    agrees(0x00008121, "a monitor and USB 3, monitor on");
    agrees(0x00000031, "USB 3");
    agrees(0x00000011, "USB 2");
    agrees(0x00000001, "power");
    agrees(0x00000000, "nothing agreed");

    chips[0].length = 2; assert(look(&sockets[0])); says(0, "back left: its chip does not answer\n"); chips[0].length = 4;
    assert(look(&sockets[0]));
    chips[0].place = 0; assert(look(&sockets[0]) && !sockets[0].isKnown && !look(&sockets[0])); chips[0].place = 0x38;     // refused
    slept = 0; isStuck = 1; assert(look(&sockets[1]) && !sockets[1].isKnown && slept <= PATIENCE_MILLISECONDS); isStuck = 0;
    assert(look(&sockets[1]) && sockets[1].isKnown);

    chips[0].state = 0x10000000; chips[0].agreed = 0; look(&sockets[0]); setWires(); assert(!givenCount);     // the right one has USB4: never its wires
    chips[0].state = 1; chips[0].agreed = 0x31; look(&sockets[0]); setWires(); assert(!givenCount);           // USB 3
    chips[0].agreed = 0x00010003; look(&sockets[0]); setWires(); setWires(); assert(givenCount == 1 && wiresAre == 2);
    chips[0].agreed = 0x00018003; look(&sockets[0]); setWires(); assert(givenCount == 1);      // the monitor in it woke: nothing about the wires
    chips[0].agreed = 0x00800001; look(&sockets[0]); setWires(); assert(givenCount == 2 && wiresAre == 1);
    chips[0].state = 0; look(&sockets[0]); setWires(); assert(givenCount == 2 && !wiresAre);

    assert(cableOf(0x06010083) == 0x413);       // what the real mini's back left socket said on 2026-12-31
    assert(cableOf(0x06010087) == 0x41F && cableOf(0x06110087) == 0x417 && cableOf(0x02010001) == 0x401 && cableOf(0x06800003) == 0x13);
    chips[0].state = 1; chips[0].agreed = 0x06010083; look(&sockets[0]); assert(!socketMayHaveScreen()); setWires(); assert(cableGiven == 0x413 && wiresAre == 2);
    assert(socketMayHaveScreen()); isScreenless = 1; assert(!socketMayHaveScreen()); isScreenless = 0;
    controllerTrouble = "no link"; setWires(); assert(!socketMayHaveScreen() && !cableGiven && wiresAre == 2); setWires(); assert(!cableGiven && givenCount == 3);
    controllerTrouble = NULL; chips[0].state = 0; look(&sockets[0]); setWires(); assert(!wiresAre);
    deviceName = "UltraFine 5K"; position = 0;
    int all = readSockets(NULL, &(DeviceRequest){ (uint8_t *)bytes, 255, &position, 0 });
    bytes[all] = 0; assert(strstr(bytes, "Thunderbolt: UltraFine 5K\n"));
    puts("right");
}
