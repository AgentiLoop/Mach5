// A Mac mini's own loudspeaker. Samples go from memory through Apple's audio DMA (ADMAC) to the first of six parts that make
// a serial stream of them (MCA), whose clock an oscillator (NCO) makes, and from there to the amplifier, a TAS5770L. That is
// told on an I2C bus of its own how to listen and how loud to be. /dev/sound has 22050 samples a second; here they are
// twice as many. It all rests when nothing was heard for a while.
//
// The registers, and what the amplifier is told, are as in m1n1 (proxyclient/experiments/speaker_amp.py, m1n1/hw/admac.py,
// mca.py, nco.py and src/clk.c; MIT licence, The Asahi Linux Contributors).
#include "Peripherals.h"

#define POWER_OF(offset)        (0x23B700000 + (offset))
#define POWER_BUS               POWER_OF(0x1F8)
#define POWER_TRANSLATION       POWER_OF(0x1D0)
#define POWER_AUDIO             POWER_OF(0x228)
#define POWER_DMA               POWER_OF(0x230)
#define POWER_STREAM            POWER_OF(0x2B8)
#define POWER_KEPT              0xEFFFFCF0u
#define POWER_CUT_OFF           (1u << 10)      // from the bus, while it is reset
#define POWER_RESET             (1u << 31)

#define BUS                     0x235014000     // as in Sockets.c, which has another one
#define BUS_SEND                (BUS + 0x00)
#define BUS_STATE               (BUS + 0x14)
#define BUS_CONTROL             (BUS + 0x1C)
#define SEND_ENDS               0x200u
#define SEND_BEGINS             0x100u
#define STATE_IS_OVER           (1u << 27)
#define STATE_REFUSED           (1u << 21)
#define CONTROL_ON              0x800u
#define CONTROL_FORGETS         0x600u
#define CONTROL_SPEED           4u
#define PATIENCE_MILLISECONDS   50u

#define SPEAKER                 "arm-io/i2c1/audio-tas5770L-speaker"
#define SPEAKER_PLACE           0x31u
#define SPEAKER_PIN             0x23C1002D4     // 181: low holds the amplifier in reset
#define PIN_IS_LOW              0x76A02u
#define PIN_IS_HIGH             0x76A03u
#define SPEAKER_MODE            0x02u
#define MODE_PLAYS              0x0Cu           // and measures neither current nor voltage
#define MODE_IS_MUTE            0x0Du
#define MODE_RESTS              0x0Eu
#define SPEAKER_GAIN            0x03u
#define GAIN                    14u             // half decibels above the lowest; macOS has 18 (amp_gain in the device tree)

#define OSCILLATOR              0x23B044000
#define OSCILLATOR_RUNS         (1u << 31)
#define CLOCK_CHOICE            0x23B0400D4     // which one the first stream part has
#define CHOICE_BITS             (15u << 24)
#define CHOICE_OSCILLATOR       (5u << 24)
// 900 MHz become 256 * 44100. The first is the whole part of twice their quotient, 159: its lowest two bits, and above them which
// state of a shift register the rest is. The others say how often one more is counted.
#define OSCILLATOR_DIVISOR      0xAE7u
#define OSCILLATOR_MORE         0x4B9600u
#define OSCILLATOR_LESS         0xFF9F5200u

#define STREAM                  0x238400000
#define STREAM_CLOCK            (STREAM + 0x000)
#define STREAM_FRAMES           (STREAM + 0x100)    // where each sample begins
#define FRAMES_CLOCK            (STREAM + 0x104)
#define FRAMES_HIGH             (STREAM + 0x108)    // clocks but one
#define FRAMES_LOW              (STREAM + 0x10C)
#define STREAM_BITS             (STREAM + 0x300)
#define BITS_SHAPE              (STREAM + 0x304)
#define SHAPE                   0x17500u            // 32 bits, one place, by the first clock, nothing said in between
#define BITS_DELAY              (STREAM + 0x308)
#define BITS_LEFT_OUT           (STREAM + 0x30C)    // of 32 places in a frame, two words
#define STREAM_WIRES            (STREAM + 0x600)
#define WIRES_CLOCK             (STREAM + 0x604)
#define WIRES_BITS              (STREAM + 0x608)
#define PART_RUNS               1u
#define PART_RESET              2u
#define FROM_DMA                0x238300000
#define ONE_OF_24_BITS          0x102048u

#define DMA                     0x238200000
#define DMA_INTERRUPT           626u
#define DMA_START               (DMA + 0x00)
#define DMA_STOP                (DMA + 0x04)
#define DMA_CONTROL             (DMA + 0x8000)      // all from here on of its first channel
#define CONTROL_EMPTIES         3u
#define DMA_CAUSES              (DMA + 0x8014)      // for the one of its four lines that is an interrupt
#define DMA_WANTED              (DMA + 0x8024)
#define CAUSE_PIECE             (1u << 0)
#define CAUSE_TROUBLE           (1u << 6)
#define DMA_WIDTH               (DMA + 0x8040)
#define WIDTH_32_BITS           2u
#define DMA_BURST               (DMA + 0x8054)
#define BURST                   0xC00060u
#define DMA_PIECES              (DMA + 0x8070)      // to play
#define DMA_REPORTS             (DMA + 0x8074)      // of those played
#define QUEUE_EMPTY             (1u << 8)
#define QUEUE_FULL              (1u << 9)
#define QUEUE_TROUBLE           (1u << 10)
#define DMA_ADD_PIECE           (DMA + 0x10000)     // four words, one after the other
#define DMA_TAKE_REPORT         (DMA + 0x10100)
#define PIECE_INTERRUPTS        (1u << 16)
#define FIRST_CHANNEL           1u

#define TRANSLATION             0x235004000
#define DMA_STREAM              2u
#define TRANSLATE_COMMAND       (TRANSLATION + 0x20)
#define TRANSLATE_WHICH         (TRANSLATION + 0x34)
#define TRANSLATE_STREAMS       (TRANSLATION + 0xFC)
#define TRANSLATE_CONTROL       (TRANSLATION + 0x100 + 4 * DMA_STREAM)
#define TRANSLATE_TABLES        (TRANSLATION + 0x200 + 16 * DMA_STREAM)
#define COMMAND_FORGET          (1u << 20)
#define COMMAND_IS_BUSY         4u
#define CONTROL_TRANSLATES      0x80u
#define TABLE_IS_THERE          (1u << 31)
#define DEVICE_PAGE             0x4000u
#define DEVICE_ENTRIES          (DEVICE_PAGE / 8)
#define ENTRY_IS_THERE          1ull
#define ENTRY_WHOLE_PAGE        (0xFFFull << 40 | 2)
#define SAMPLES_SEEN_AT         0x10000000u

static void change(PhysicalAddress address, uint32_t cleared, uint32_t set) { writeDevice(address, (readDevice(address) & ~cleared) | set); }
static int becomes(PhysicalAddress address, uint32_t bits, uint32_t wanted) {
    for (uint32_t waited = 0; (readDevice(address) & bits) != wanted; waited++) {
        if (waited == PATIENCE_MILLISECONDS) return 0;
        sleepMilliseconds(1);
    }
    return 1;
}
static int switchOn(PhysicalAddress address) {
    writeDevice(address, (readDevice(address) & POWER_KEPT) | 0xF);
    return becomes(address, 0xF0, 0xF0);
}

// MARK: - What is to be heard: one sound by itself, and beside it one that goes on as long as somebody adds to it

#define PIECE_SAMPLES           256u            // of 22050 a second: 12 ms
#define PIECE_COUNT             8u              // twice as many as the DMA has waiting
#define GOING_CAPACITY          16384u
#define GOING_CUSHION           (6 * PIECE_SAMPLES)     // waits before it is begun, as whoever adds to it is not quite on time
#define GOING_MOST              6615u           // more would be heard far too late
#define QUIET_PIECES            130u            // a second and a half; then all of it rests
#define FILTER_HALF             8u

static int16_t single[X51_LONGEST_SOUND / 2], going[GOING_CAPACITY];
static uint32_t singleCount, singlePlace, goingStart, goingCount, goingWaited;
static int goingIsHeard;
static uint32_t quietPieces;
static int32_t samples[PIECE_COUNT][2 * PIECE_SAMPLES] __attribute__((aligned(DEVICE_PAGE)));
_Static_assert(sizeof samples == DEVICE_PAGE, "one page for the DMA");
static uint32_t nextPiece;
static int isThere, isWanted, isAwake;          // isWanted is what the process "sound" sleeps on; isAwake: the amplifier is

static int32_t limited(int32_t value, int32_t most) { return value > most ? most : value < -most ? -most : value; }

static void takeSamples(int16_t *taken) {
    if (goingCount >= GOING_CUSHION || (goingCount && ++goingWaited >= GOING_CUSHION / PIECE_SAMPLES)) goingIsHeard = 1;
    for (uint32_t index = 0; index < PIECE_SAMPLES; index++) {
        int32_t sum = singlePlace < singleCount ? single[singlePlace++] : 0;
        if (goingIsHeard && goingCount) {
            sum += going[goingStart];
            goingStart = (goingStart + 1) % GOING_CAPACITY;
            goingCount--;
        }
        taken[index] = (int16_t)limited(sum, 32767);
    }
    if (!goingCount) goingIsHeard = goingWaited = 0;
}

// Between each two samples comes one made of the eight on both sides, so that nothing is heard that was not there.
static void fillPiece(int32_t *piece) {
    static const int16_t filter[FILTER_HALF] = { 20600, -6200, 3019, -1556, 762, -330, 115, -26 };     // 32768 together, taken twice
    static int16_t near[2 * FILTER_HALF - 1 + PIECE_SAMPLES];       // begins with the last of the piece before
    int isQuiet = singlePlace == singleCount && !goingCount;
    quietPieces = isQuiet ? quietPieces + 1 : 0;
    memmove(near, near + PIECE_SAMPLES, (2 * FILTER_HALF - 1) * sizeof *near);
    if (isAwake) takeSamples(near + 2 * FILTER_HALF - 1);
    else memset(near + 2 * FILTER_HALF - 1, 0, PIECE_SAMPLES * sizeof *near);
    for (uint32_t index = 0; index < PIECE_SAMPLES; index++) {
        const int16_t *middle = near + index + FILTER_HALF - 1;
        int64_t between = 0;
        for (uint32_t step = 0; step < FILTER_HALF; step++) between += (int64_t)filter[step] * (middle[-(int)step] + middle[1 + step]);
        *piece++ = *middle * 256;
        *piece++ = limited((int32_t)(between >> 7), 0x7FFFFF);
    }
}

int playSound(UserAddress address, uint32_t byteCount, int goesOn) {
    const uint8_t *bytes = (const uint8_t *)address;
    uint32_t count = byteCount / 2;
    if (!isThere) return -X51ErrorDevice;
    if (byteCount > X51_LONGEST_SOUND || byteCount % 2) return -X51ErrorInvalid;
    if (goesOn) {
        if (count > GOING_MOST) { bytes += (count - GOING_MOST) * 2; count = GOING_MOST; }
        for (uint32_t index = 0; index < count; index++) going[(goingStart + goingCount + index) % GOING_CAPACITY] = (int16_t)(bytes[2 * index] << 8 | bytes[2 * index + 1]);
        goingCount += count;
        if (goingCount > GOING_MOST) { goingStart = (goingStart + goingCount - GOING_CUSHION) % GOING_CAPACITY; goingCount = GOING_CUSHION; }
    } else {
        for (uint32_t index = 0; index < count; index++) single[index] = (int16_t)(bytes[2 * index] << 8 | bytes[2 * index + 1]);
        singleCount = count;
        singlePlace = 0;
    }
    if (count) { quietPieces = 0; isWanted = 1; wakeSleepers(&isWanted); }
    return (int)byteCount;
}

// MARK: - The DMA

static void addPieces(void) {
    while (!(readDevice(DMA_PIECES) & QUEUE_FULL)) {
        fillPiece(samples[nextPiece]);
        writeDevice(DMA_ADD_PIECE, SAMPLES_SEEN_AT + nextPiece * (uint32_t)sizeof *samples);
        writeDevice(DMA_ADD_PIECE, 0);
        writeDevice(DMA_ADD_PIECE, sizeof *samples);
        writeDevice(DMA_ADD_PIECE, PIECE_INTERRUPTS | nextPiece);
        nextPiece = (nextPiece + 1) % PIECE_COUNT;
    }
}
static void hearDma(void) {
    uint32_t causes = readDevice(DMA_CAUSES);
    if (causes & CAUSE_TROUBLE) { writeDevice(DMA_PIECES, QUEUE_TROUBLE); writeDevice(DMA_REPORTS, QUEUE_TROUBLE); }
    writeDevice(DMA_CAUSES, causes);
    while (!(readDevice(DMA_REPORTS) & QUEUE_EMPTY)) for (int word = 0; word < 4; word++) readDevice(DMA_TAKE_REPORT);
    addPieces();
    if (quietPieces > QUIET_PIECES && isWanted) { isWanted = 0; wakeSleepers(&isWanted); }
}

static int letDmaReadSamples(void) {
    static uint64_t tables[2][DEVICE_ENTRIES] __attribute__((aligned(DEVICE_PAGE)));
    tables[1][SAMPLES_SEEN_AT / DEVICE_PAGE % DEVICE_ENTRIES] = physicalAddress(samples) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    tables[0][SAMPLES_SEEN_AT / DEVICE_PAGE / DEVICE_ENTRIES] = physicalAddress(tables[1]) | ENTRY_IS_THERE;
    change(TRANSLATE_STREAMS, 0, 1u << DMA_STREAM);
    writeDevice(TRANSLATE_TABLES, (uint32_t)(physicalAddress(tables[0]) >> 12) | TABLE_IS_THERE);
    for (uint32_t other = 1; other < 4; other++) writeDevice(TRANSLATE_TABLES + other * 4, 0);
    writeDevice(TRANSLATE_CONTROL, CONTROL_TRANSLATES);
    writeDevice(TRANSLATE_WHICH, 1u << DMA_STREAM);
    writeDevice(TRANSLATE_COMMAND, COMMAND_FORGET);
    return becomes(TRANSLATE_COMMAND, COMMAND_IS_BUSY, 0);
}

// MARK: - The amplifier

static int tell(uint32_t number, const uint8_t *bytes, uint32_t count) {       // its registers from that one on
    writeDevice(BUS_CONTROL, CONTROL_ON | CONTROL_FORGETS | CONTROL_SPEED);
    writeDevice(BUS_STATE, ~0u);
    writeDevice(BUS_SEND, SEND_BEGINS | SPEAKER_PLACE << 1);
    writeDevice(BUS_SEND, number);
    for (uint32_t index = 0; index < count; index++) writeDevice(BUS_SEND, bytes[index] | (index + 1 == count ? SEND_ENDS : 0));
    int isRight = becomes(BUS_STATE, STATE_IS_OVER, STATE_IS_OVER) && !(readDevice(BUS_STATE) & STATE_REFUSED);
    writeDevice(BUS_CONTROL, CONTROL_SPEED);
    return isRight;
}
static int setMode(uint8_t mode) { return tell(SPEAKER_MODE, &mode, 1); }

static int setUpAmplifier(void) {
    static const struct { uint8_t number, count, bytes[3]; } settings[] = {
        { 0x08, 1, { 0x40 } },
        { 0x0A, 3, { 0x26, 0x00, 0x1A } },      // 44100 a second, a frame begins high, 24 bits in 32
        { 0x1B, 3, { 0x01, 0x82, 0x06 } },      // less loud when the supply sags, as bop-config in the device tree
        { 0x16, 2, { 0x50, 0x04 } },
        { 0x0D, 1, { 0x00 } },                  // its sample is the first of a frame
        { SPEAKER_GAIN, 1, { GAIN } },
    };
    writeDevice(SPEAKER_PIN, PIN_IS_LOW);
    sleepMilliseconds(1);
    writeDevice(SPEAKER_PIN, PIN_IS_HIGH);
    sleepMilliseconds(2);
    for (uint32_t index = 0; index < sizeof settings / sizeof *settings; index++) if (!tell(settings[index].number, settings[index].bytes, settings[index].count)) return 0;
    return 1;
}

// MARK: - Together

static const char *prepare(void) {              // NULL, or what went wrong
    if (!switchOn(POWER_BUS) || !switchOn(POWER_TRANSLATION) || !switchOn(POWER_AUDIO) || !switchOn(POWER_DMA) || !switchOn(POWER_STREAM)) return "no power";
    change(POWER_AUDIO, 0, POWER_CUT_OFF);      // iBoot may have played its own sound
    change(POWER_AUDIO, 0, POWER_RESET);
    change(POWER_AUDIO, POWER_RESET, 0);
    change(POWER_AUDIO, POWER_CUT_OFF, 0);
    writeDevice(DMA_STOP, FIRST_CHANNEL);
    if (!letDmaReadSamples()) return "the DMA cannot reach memory";

    writeDevice(OSCILLATOR, 0);
    writeDevice(OSCILLATOR + 4, OSCILLATOR_DIVISOR);
    writeDevice(OSCILLATOR + 8, OSCILLATOR_MORE);
    writeDevice(OSCILLATOR + 12, OSCILLATOR_LESS);
    change(CLOCK_CHOICE, CHOICE_BITS, CHOICE_OSCILLATOR);

    change(STREAM_FRAMES, PART_RUNS, PART_RESET);
    change(STREAM_FRAMES, PART_RESET, 0);
    writeDevice(FRAMES_CLOCK, 1);
    writeDevice(FRAMES_HIGH, 0);
    writeDevice(FRAMES_LOW, 254);               // 256 clocks together
    change(STREAM_BITS, PART_RUNS, 0);
    writeDevice(BITS_SHAPE, SHAPE);
    writeDevice(BITS_DELAY, 0);
    writeDevice(BITS_LEFT_OUT, ~1u);
    writeDevice(BITS_LEFT_OUT + 4, ~1u);
    writeDevice(STREAM_WIRES, 0xE);             // both clocks and the bits
    writeDevice(WIRES_CLOCK, 1u << 8);
    writeDevice(WIRES_BITS, 1);
    writeDevice(FROM_DMA, ONE_OF_24_BITS);
    handleInterrupt(DMA_INTERRUPT, hearDma);
    return setUpAmplifier() && setMode(MODE_RESTS) ? NULL : "the amplifier does not answer";
}

// The amplifier must have a clock for as long as it plays.
static int start(void) {
    change(OSCILLATOR, 0, OSCILLATOR_RUNS);
    change(STREAM_CLOCK, 0, PART_RUNS);
    change(STREAM_FRAMES, 0, PART_RUNS);
    writeDevice(DMA_CONTROL, CONTROL_EMPTIES);
    writeDevice(DMA_CONTROL, 0);
    writeDevice(DMA_WIDTH, WIDTH_32_BITS);
    writeDevice(DMA_BURST, BURST);
    writeDevice(DMA_CAUSES, ~0u);
    writeDevice(DMA_WANTED, CAUSE_PIECE | CAUSE_TROUBLE);
    nextPiece = 0;
    addPieces();
    writeDevice(DMA_START, FIRST_CHANNEL);
    change(STREAM_BITS, 0, PART_RUNS);
    isAwake = setMode(MODE_PLAYS);
    return isAwake;
}
static void rest(void) {
    isAwake = 0;
    setMode(MODE_IS_MUTE);
    sleepMilliseconds(10);
    setMode(MODE_RESTS);
    writeDevice(DMA_WANTED, 0);
    writeDevice(DMA_STOP, FIRST_CHANNEL);
    change(STREAM_BITS, PART_RUNS, 0);
    change(STREAM_FRAMES, PART_RUNS, 0);
    change(STREAM_CLOCK, PART_RUNS, 0);
    change(OSCILLATOR, OSCILLATOR_RUNS, 0);
}

static void runSound(void) {
    uint32_t length;
    if (!readDeviceTree(SPEAKER, "name", &length)) { kernelPrint("Sound: this Mac has no loudspeaker X51 knows\n"); endKernelProcess(); }
    const char *trouble = prepare();
    kernelPrint("Sound: %s\n", trouble ? trouble : "the loudspeaker is ready");
    isThere = !trouble;
    while (isThere) {
        while (!isWanted) sleepOn(&isWanted, 0, 0);
        isThere = start();
        if (!isThere) kernelPrint("Sound: the amplifier no longer answers\n");
        while (isThere && isWanted) sleepOn(&isWanted, 0, 0);
        rest();
    }
    endKernelProcess();
}
void startSound(void) { startKernelProcess("sound", runSound); }
