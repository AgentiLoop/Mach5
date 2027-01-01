// A Mac mini's two USB-C sockets: what is in them, and what was agreed with it. Each has a chip of its own (CD3217) that talks
// with the other end about power, and about what the cable's fast wires are for: USB, a monitor (DisplayPort) or Thunderbolt.
// Both chips are on one I2C bus. This asks them, and gives the back left socket's wires to
// Thunderbolt if that was agreed (Wires.c). Thunderbolt.c then starts the controller behind them.
//
// The bus's and the chips' registers are as in m1n1 (src/i2c.c, tps6598x.c; MIT licence, The Asahi Linux Contributors).
#include "Peripherals.h"
#include "DriverKernel.h"

int publishOwnDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context);      // Drivers.c
int volumeIsMounted(void);                                                                                 // Files.c

#define BUS_POWER               0x23B7001F0
#define BUS                     0x235010000
#define BUS_SEND                (BUS + 0x00)
#define BUS_RECEIVED            (BUS + 0x04)
#define BUS_STATE               (BUS + 0x14)
#define BUS_CONTROL             (BUS + 0x1C)
#define SEND_READS              0x400u          // so many bytes, in place of sending one
#define SEND_ENDS               0x200u
#define SEND_BEGINS             0x100u
#define RECEIVED_NOTHING        0x100u
#define STATE_IS_OVER           (1u << 27)
#define STATE_REFUSED           (1u << 21)
#define CONTROL_ON              0x800u
#define CONTROL_FORGETS         0x600u          // what is still to be sent, and what came
#define CONTROL_SPEED           4u
#define PATIENCE_MILLISECONDS   50u

#define CHIP_STATE              0x1Au
#define CHIP_AGREED             0x5Fu
#define CHIP_OTHER_END          0x48u           // who that says it is: maker at byte 1, product at byte 11
#define OTHER_END_BYTES         14u
#define STATE_PLUG              0x01u
#define AGREED_CONNECTION       (1u << 0)
#define AGREED_TURNED           (1u << 1)       // the plug is the other way round
#define AGREED_ACTIVE_CABLE     (1u << 2)
#define AGREED_USB2             (1u << 4)
#define AGREED_USB3             (1u << 5)
#define AGREED_MONITOR          (1u << 8)
#define AGREED_MONITOR_IS_ON    (1u << 15)
#define AGREED_THUNDERBOLT      (1u << 16)
#define AGREED_LINK_TRAINING    (1u << 20)      // an active cable's
#define AGREED_USB4             (1u << 23)
#define AGREED_SPEED(agreed)    ((agreed) >> 25 & 7)
#define SPEED_FAST              3u

typedef struct { const char *name; uint8_t place; int isKnown; uint32_t state, agreed; } Socket;
static Socket sockets[] = { { .name = "back left", .place = 0x38 }, { .name = "back right", .place = 0x3F } };
#define SOCKET_COUNT            (sizeof sockets / sizeof *sockets)

static int receiveByte(uint8_t *byte) {
    for (uint32_t waited = 0; waited < PATIENCE_MILLISECONDS; waited++) {
        uint32_t received = readDevice(BUS_RECEIVED);
        if (!(received & RECEIVED_NOTHING)) { *byte = (uint8_t)received; return 1; }
        if (readDevice(BUS_STATE) & STATE_REFUSED) return 0;
        sleepMilliseconds(1);
    }
    return 0;
}

// The first bytes of one of a chip's registers. Before them it says how many the register has.
static int readChipBytes(uint8_t place, uint8_t number, uint8_t *bytes, uint32_t count) {
    int isRight = 1;
    writeDevice(BUS_CONTROL, CONTROL_ON | CONTROL_FORGETS | CONTROL_SPEED);
    writeDevice(BUS_STATE, ~0u);
    writeDevice(BUS_SEND, SEND_BEGINS | (uint32_t)place << 1);
    writeDevice(BUS_SEND, number);
    writeDevice(BUS_SEND, SEND_BEGINS | (uint32_t)place << 1 | 1);
    writeDevice(BUS_SEND, SEND_READS | SEND_ENDS | count);
    for (uint32_t index = 0; index < count && isRight; index++) isRight = receiveByte(&bytes[index]);
    for (uint32_t waited = 0; isRight && !(readDevice(BUS_STATE) & STATE_IS_OVER); waited++) {
        if (waited == PATIENCE_MILLISECONDS) isRight = 0; else sleepMilliseconds(1);
    }
    writeDevice(BUS_CONTROL, CONTROL_SPEED);
    return isRight && bytes[0] >= count - 1;
}
static int readChip(uint8_t place, uint8_t number, uint32_t *value) {
    uint8_t bytes[5];
    if (!readChipBytes(place, number, bytes, sizeof bytes)) return 0;
    *value = bytes[1] | (uint32_t)bytes[2] << 8 | (uint32_t)bytes[3] << 16 | (uint32_t)bytes[4] << 24;
    return 1;
}

static const char *useOf(uint32_t agreed) {
    if (!(agreed & AGREED_CONNECTION)) return "nothing agreed";
    if (agreed & AGREED_THUNDERBOLT) return "Thunderbolt";
    if (agreed & AGREED_USB4) return "USB4";
    if (agreed & AGREED_MONITOR) return agreed & AGREED_USB3 ? "a monitor and USB 3" : "a monitor";
    if (agreed & AGREED_USB3) return "USB 3";
    return agreed & AGREED_USB2 ? "USB 2" : "power";
}
static int describe(const Socket *socket, char *text, uint32_t capacity) {
    if (!socket->isKnown) return formatText(text, capacity, "%s: its chip does not answer\n", socket->name);
    if (!(socket->state & STATE_PLUG)) return formatText(text, capacity, "%s: empty\n", socket->name);
    return formatText(text, capacity, "%s: %s%s%s%s (%08x %08x)\n", socket->name, useOf(socket->agreed), socket->agreed & AGREED_TURNED ? ", plug turned" : "",
                      socket->agreed & AGREED_ACTIVE_CABLE ? ", active cable" : "", socket->agreed & AGREED_MONITOR && socket->agreed & AGREED_MONITOR_IS_ON ? ", monitor on" : "",
                      (unsigned)socket->state, (unsigned)socket->agreed);
}

static int look(Socket *socket) {               // 1: something is different
    Socket now = *socket;
    now.isKnown = readChip(now.place, CHIP_STATE, &now.state) && readChip(now.place, CHIP_AGREED, &now.agreed);
    if (!now.isKnown) now.state = now.agreed = 0;
    int isNew = now.isKnown != socket->isKnown || now.state != socket->state || now.agreed != socket->agreed;
    *socket = now;
    return isNew;
}

// /dev/sockets: a line for each
static int readSockets(void *context, DeviceRequest *request) {
    char text[320];
    uint32_t length = 0;
    const char *name = thunderboltName();
    (void)context;
    for (uint32_t index = 0; index < SOCKET_COUNT; index++) length += (uint32_t)describe(&sockets[index], text + length, sizeof text - length);
    if (name) length += (uint32_t)formatText(text + length, sizeof text - length, "Thunderbolt: %s\n", name);
    if (*request->position >= length) return 0;
    uint32_t count = length - *request->position;
    if (count > request->byteCount) count = request->byteCount;
    memcpy(request->bytes, text + *request->position, count);
    *request->position += count;
    return (int)count;
}

static uint32_t thunderboltOf(const Socket *socket) {       // 0: not that. Else what the wires must know
    if (!(socket->state & STATE_PLUG) || !(socket->agreed & AGREED_CONNECTION) || !(socket->agreed & (AGREED_THUNDERBOLT | AGREED_USB4))) return 0;
    return socket->agreed & (AGREED_CONNECTION | AGREED_TURNED);
}
static uint32_t cableOf(uint32_t agreed) {
    uint32_t cable = CABLE_IS_THERE | (agreed & AGREED_TURNED ? CABLE_IS_TURNED : 0) | (AGREED_SPEED(agreed) >= SPEED_FAST ? CABLE_IS_FAST : 0);
    if (agreed & AGREED_ACTIVE_CABLE) cable |= CABLE_IS_ACTIVE;
    if (!(agreed & AGREED_THUNDERBOLT)) return cable;
    if (agreed & AGREED_ACTIVE_CABLE && !(agreed & AGREED_LINK_TRAINING)) cable |= CABLE_LISTENS_BOTH_WAYS;
    return cable | CABLE_IS_THUNDERBOLT;
}
static int isLooking, isThunderboltUsed;      // looking: what is in the sockets is not known yet
int socketMayHaveScreen(void) { return isLooking || (isThunderboltUsed && deviceMayHaveScreen()); }

static void endThunderbolt(const char *trouble) {
    if (!trouble) return;
    isThunderboltUsed = 0;
    kernelPrint("Thunderbolt: %s\n", trouble);
    stopThunderbolt();
}
static void setWires(void) {            // as the back left socket is now
    static uint32_t given;
    uint32_t wanted = thunderboltOf(&sockets[0]);
    if (wanted == given) { endThunderbolt(tendThunderbolt()); return; }
    given = wanted;
    isThunderboltUsed = wanted != 0;
    stopThunderbolt();
    takeWiresBack();
    if (!wanted) return;
    const char *trouble = giveWiresToThunderbolt((wanted & AGREED_TURNED) != 0);
    if (trouble) { isThunderboltUsed = 0; takeWiresBack(); }
    kernelPrint("USB-C: back left: %s%s\n", trouble ? "its wires are not Thunderbolt's: " : "its wires are Thunderbolt's", trouble ? trouble : "");
    if (!trouble) endThunderbolt(startThunderbolt(cableOf(sockets[0].agreed)));
}

static void watchSockets(void) {
    static const DeviceCalls calls = { .read = readSockets };
    char text[128];
    writeDevice(BUS_POWER, (readDevice(BUS_POWER) & 0xEFFFFCF0u) | 0xF);
    for (uint32_t waited = 0; (readDevice(BUS_POWER) & 0xF0) != 0xF0; waited++) {
        if (waited == PATIENCE_MILLISECONDS) { kernelPrint("USB-C: no power for its bus\n"); isLooking = 0; endKernelProcess(); }
        sleepMilliseconds(1);
    }
    for (int isFirst = 1, isPublished = 0;; isFirst = 0) {
        for (uint32_t index = 0; index < SOCKET_COUNT; index++) if (look(&sockets[index]) || isFirst) {
            describe(&sockets[index], text, sizeof text);
            kernelPrint("USB-C: %s", text);
            uint8_t other[OTHER_END_BYTES];
            if (sockets[index].state & STATE_PLUG && readChipBytes(sockets[index].place, CHIP_OTHER_END, other, sizeof other) && other[1])
                kernelPrint("USB-C: %s: maker %02x%02x, product %02x%02x\n", sockets[index].name, other[3], other[2], other[13], other[12]);
        }
        isLooking = 0;
        setWires();
        if (!isPublished && volumeIsMounted()) {
            isPublished = 1;
            int status = publishOwnDevice("sockets", 0444, &calls, NULL);
            if (status < 0) kernelPrint("USB-C: no /dev/sockets: error %d\n", -status);
        }
        for (uint32_t waited = 0; waited < 500;) {
            uint32_t step = hurryPicture() ? 20 : 500 - waited;
            sleepMilliseconds(step);
            waited += step;
        }
    }
}

void startSockets(void) { isLooking = 1; startKernelProcess("USB-C", watchSockets); }
