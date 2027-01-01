// The network: Ethernet (RFC 894), who has which address (ARP, RFC 826), IP (RFC 791) with ICMP
// (RFC 792) and UDP (RFC 768), and the address this computer is given (DHCP, RFC 2131 and 2132).
//
// TCP is in Transmission.c. One kernel process does all that nobody asked for: it takes the frames that arrive, repeats
// questions and keeps the address. Programs send from their own calls. Packets in several
// pieces are neither sent nor taken.
#include "Network.h"

#define FRAME_BUFFER_BYTES  2048u
#define DATAGRAM_HEADER     8u
#define TYPE_INTERNET       0x0800u
#define TYPE_RESOLUTION     0x0806u
#define ANYWHERE            0xFFFFFFFFu     // the address of everyone on this network

struct X51NetworkInformation network;
static const uint8_t everyone[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static uint8_t incoming[FRAME_BUFFER_BYTES], outgoing[FRAME_BUFFER_BYTES];
static const char networkChannel;           // the network's own process sleeps on this
static int framesAreWaiting;
static uint64_t networkWakeTime;            // when it wakes by itself; 0: not

// The ones' complement sum of all but the last step, which can go on over further parts of even length.
static uint32_t addToSum(uint32_t sum, const uint8_t *bytes, uint32_t count) {
    for (; count > 1; bytes += 2, count -= 2) sum += read16(bytes);
    if (count) sum += (uint32_t)bytes[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return sum;
}
static uint32_t checksum(const uint8_t *bytes, uint32_t count) { return ~addToSum(0, bytes, count) & 0xFFFF; }

// UDP's and TCP's also cover the addresses, the protocol and the length.
uint32_t transportChecksum(uint32_t source, uint32_t destination, uint32_t protocol, const uint8_t *bytes, uint32_t count) {
    uint8_t header[12];
    write32(header, source);
    write32(header + 4, destination);
    write16(header + 8, protocol);
    write16(header + 10, count);
    return ~addToSum(addToSum(0, header, sizeof header), bytes, count) & 0xFFFF;
}

void wakeNetworkAt(uint64_t time) { if (!networkWakeTime || time < networkWakeTime) wakeSleepers(&networkChannel); }

// MARK: - Ethernet

static void sendOnCable(uint8_t *frame, const uint8_t destination[6], uint32_t type, uint32_t payloadLength) {
    uint32_t length = FRAME_HEADER + payloadLength;
    memcpy(frame, destination, 6);
    memcpy(frame + 6, network.hardwareAddress, 6);
    write16(frame + 12, type);
    if (length < 60) { memset(frame + length, 0, 60 - length); length = 60; }
    sendFrame(frame, length);
    network.framesSent++;
}

// MARK: - Who has which address (ARP)

#define NEIGHBOR_LIMIT      16
#define QUESTION_LIMIT      3
#define NEIGHBOR_SECONDS    300     // then it is asked for again

typedef struct {
    uint32_t address;               // 0: free
    uint8_t hardwareAddress[6];
    uint8_t isKnown, questionCount;
    uint64_t nextStep;              // ask again, give up, or forget it
    uint32_t waitingLength;         // of the packet that goes out once it is known
    uint8_t waiting[LONGEST_FRAME];
} Neighbor;
static Neighbor neighbors[NEIGHBOR_LIMIT];

static void sendResolution(uint32_t operation, const uint8_t destination[6], const uint8_t targetHardware[6], uint32_t target) {
    uint8_t frame[60];
    uint8_t *message = frame + FRAME_HEADER;
    write16(message, 1);
    write16(message + 2, TYPE_INTERNET);
    message[4] = 6;
    message[5] = 4;
    write16(message + 6, operation);
    memcpy(message + 8, network.hardwareAddress, 6);
    write32(message + 14, network.address);
    memcpy(message + 18, targetHardware, 6);
    write32(message + 24, target);
    sendOnCable(frame, destination, TYPE_RESOLUTION, 28);
}

static void askForNeighbor(Neighbor *neighbor) {
    static const uint8_t nobody[6];
    neighbor->questionCount++;
    neighbor->nextStep = readTimeBase() + ticksFromSeconds(1);
    sendResolution(1, everyone, nobody, neighbor->address);
    wakeNetworkAt(neighbor->nextStep);
}

static Neighbor *findNeighbor(uint32_t address) {
    for (int index = 0; index < NEIGHBOR_LIMIT; index++) if (neighbors[index].address == address) return &neighbors[index];
    return NULL;
}

// Sends the packet in `outgoing` to a computer on this cable, or keeps it until that is found.
static void sendToNeighbor(uint32_t address, uint32_t packetLength) {
    Neighbor *neighbor = findNeighbor(address);
    if (neighbor && neighbor->isKnown) { sendOnCable(outgoing, neighbor->hardwareAddress, TYPE_INTERNET, packetLength); return; }
    if (!neighbor) {
        neighbor = &neighbors[0];       // a free one, or the one that goes first
        for (int index = 0; index < NEIGHBOR_LIMIT && neighbor->address; index++) {
            if (!neighbors[index].address || neighbors[index].nextStep < neighbor->nextStep) neighbor = &neighbors[index];
        }
        neighbor->address = address;
        neighbor->isKnown = neighbor->questionCount = 0;
        askForNeighbor(neighbor);
    }
    memcpy(neighbor->waiting, outgoing, FRAME_HEADER + packetLength);
    neighbor->waitingLength = packetLength;
}

static void receiveResolution(const uint8_t *message, uint32_t length) {
    if (length < 28 || read16(message) != 1 || read16(message + 2) != TYPE_INTERNET || message[4] != 6 || message[5] != 4) return;
    uint32_t operation = read16(message + 6), sender = read32(message + 14), target = read32(message + 24);
    Neighbor *neighbor = sender ? findNeighbor(sender) : NULL;
    if (neighbor) {
        memcpy(neighbor->hardwareAddress, message + 8, 6);
        neighbor->isKnown = 1;
        neighbor->nextStep = readTimeBase() + ticksFromSeconds(NEIGHBOR_SECONDS);
        if (neighbor->waitingLength) sendOnCable(neighbor->waiting, neighbor->hardwareAddress, TYPE_INTERNET, neighbor->waitingLength);
        neighbor->waitingLength = 0;
    }
    if (operation == 1 && network.address && target == network.address) sendResolution(2, message + 8, message + 8, sender);
}

// Repeats questions, and forgets. The time of the next step, 0 if there is none.
static uint64_t tendNeighbors(uint64_t now) {
    uint64_t next = 0;
    for (int index = 0; index < NEIGHBOR_LIMIT; index++) {
        Neighbor *neighbor = &neighbors[index];
        if (!neighbor->address) continue;
        if (neighbor->nextStep <= now) {
            if (neighbor->isKnown || neighbor->questionCount == QUESTION_LIMIT) { neighbor->address = neighbor->waitingLength = 0; continue; }
            askForNeighbor(neighbor);
        }
        if (!next || neighbor->nextStep < next) next = neighbor->nextStep;
    }
    return next;
}

// MARK: - IP

uint8_t *outgoingPayload(void) { return outgoing + FRAME_HEADER + PACKET_HEADER; }

int sendPacket(uint32_t destination, uint32_t protocol, uint32_t payloadLength) {
    static uint32_t identification;
    uint8_t *packet = outgoing + FRAME_HEADER;
    uint32_t nextStop = destination;
    int isForEveryone = destination == ANYWHERE || (network.mask && destination == (network.address | ~network.mask));
    if (!isForEveryone && (destination ^ network.address) & network.mask) nextStop = network.router;
    if (!nextStop) return -X51ErrorUnreachable;
    write16(packet, 0x4500);
    write16(packet + 2, PACKET_HEADER + payloadLength);
    write16(packet + 4, ++identification);
    write16(packet + 6, 0);
    packet[8] = 64;
    packet[9] = (uint8_t)protocol;
    write16(packet + 10, 0);
    write32(packet + 12, network.address);
    write32(packet + 16, destination);
    write16(packet + 10, checksum(packet, PACKET_HEADER));
    if (isForEveryone) sendOnCable(outgoing, everyone, TYPE_INTERNET, PACKET_HEADER + payloadLength);
    else sendToNeighbor(nextStop, PACKET_HEADER + payloadLength);
    return 0;
}

static int sendDatagram(uint32_t destination, uint32_t sourcePort, uint32_t destinationPort, uint32_t length) {
    uint8_t *datagram = outgoingPayload();      // the contents are behind the header already
    write16(datagram, sourcePort);
    write16(datagram + 2, destinationPort);
    write16(datagram + 4, DATAGRAM_HEADER + length);
    write16(datagram + 6, 0);
    uint32_t sum = transportChecksum(network.address, destination, PROTOCOL_DATAGRAM, datagram, DATAGRAM_HEADER + length);
    write16(datagram + 6, sum ? sum : 0xFFFF);  // 0 would say that there is none
    return sendPacket(destination, PROTOCOL_DATAGRAM, DATAGRAM_HEADER + length);
}

// MARK: - Connections of programs

#define MESSAGE_LIMIT       32      // waiting to be read; more are lost
#define FIRST_OWN_PORT      49152u
#define OWN_PORT_COUNT      16384u

Connection *allConnections;

static Connection *findConnection(enum X51ConnectionKind kind, uint32_t ownPort) {
    for (Connection *connection = allConnections; connection; connection = connection->next) if (connection->kind == kind && connection->ownPort == ownPort) return connection;
    return NULL;
}

int openConnection(uint32_t kind, uint32_t address, uint32_t port, int isNonblocking, Connection **result) {
    if (!network.address) return -X51ErrorNoNetwork;
    int isWaiting = kind == X51ConnectionWaiting;
    if (isWaiting) {
        if (currentProcess->user != 0) return -X51ErrorNotPermitted;
        kind = X51ConnectionStream;
        address = 0;
    }
    if (kind != X51ConnectionDatagrams && kind != X51ConnectionEcho && kind != X51ConnectionStream) return -X51ErrorNotSupported;
    if (kind != X51ConnectionEcho && (port == 0 || port > 0xFFFF)) return -X51ErrorInvalid;
    uint32_t firstByte = address >> 24;
    if (!isWaiting && (firstByte == 0 || firstByte == 127 || firstByte >= 224 || address == network.address)) return -X51ErrorUnreachable;
    uint32_t ownPort = FIRST_OWN_PORT + nextRandomNumber() % OWN_PORT_COUNT, tried = 0;
    if (isWaiting) {      // several may, and each gets another
        ownPort = port;
        port = 0;
    } else while (findConnection(kind, ownPort)) {
        if (++tried == OWN_PORT_COUNT) return -X51ErrorTooManyFiles;
        ownPort = FIRST_OWN_PORT + (ownPort + 1) % OWN_PORT_COUNT;
    }
    Connection *connection = kernelAllocate(sizeof *connection);
    if (!connection) return -X51ErrorOutOfMemory;
    connection->kind = kind;
    connection->remoteAddress = address;
    connection->remotePort = port;
    connection->ownPort = ownPort;
    connection->next = allConnections;
    allConnections = connection;
    int status = kind == X51ConnectionStream ? openTransmission(connection, isNonblocking, isWaiting) : 0;
    if (status < 0) { discardConnection(connection); return status; }
    *result = connection;
    return 0;
}

static void dropFirstMessage(Connection *connection) {
    Message *message = connection->first;
    connection->first = message->next;
    connection->messageCount--;
    kernelRelease(message, sizeof *message + message->length);
}

void discardConnection(Connection *connection) {
    Connection **link = &allConnections;
    while (*link != connection) link = &(*link)->next;
    *link = connection->next;
    while (connection->first) dropFirstMessage(connection);
    kernelRelease(connection, sizeof *connection);
}

void closeConnection(Connection *connection) { if (connection->transmission) closeTransmission(connection); else discardConnection(connection); }

int connectionReadiness(const Connection *connection) {
    if (connection->transmission) return transmissionReadiness(connection);
    return (connection->first || connection->error ? X51_POLL_READ : 0) | X51_POLL_WRITE;
}

static int takeError(Connection *connection) {
    int error = connection->error;
    connection->error = 0;
    return error;
}

// One message, as it was sent; what there is no room for is lost.
int readConnection(Connection *connection, uint8_t *bytes, uint32_t capacity, int isNonblocking) {
    if (connection->transmission) return readTransmission(connection, bytes, capacity, isNonblocking);
    while (!connection->first) {
        if (connection->error) return takeError(connection);
        if (isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(connection, 1, 0);
        if (status < 0) return status;
    }
    uint32_t count = connection->first->length < capacity ? connection->first->length : capacity;
    memcpy(bytes, connection->first->bytes, count);
    dropFirstMessage(connection);
    return (int)count;
}

int writeConnection(Connection *connection, const uint8_t *bytes, uint32_t count, int isNonblocking) {
    if (connection->transmission) return writeTransmission(connection, bytes, count, isNonblocking);
    if (!network.address) return -X51ErrorNoNetwork;
    if (connection->error) return takeError(connection);
    if (count > X51_LONGEST_DATAGRAM) return -X51ErrorMessageTooLong;
    uint8_t *payload = outgoingPayload();
    memcpy(payload + DATAGRAM_HEADER, bytes, count);
    int status;
    if (connection->kind == X51ConnectionDatagrams) {
        status = sendDatagram(connection->remoteAddress, connection->ownPort, connection->remotePort, count);
    } else {
        write32(payload, 0x08000000);       // an echo is asked for
        write16(payload + 4, connection->ownPort);
        write16(payload + 6, ++connection->number);
        write16(payload + 2, checksum(payload, DATAGRAM_HEADER + count));
        status = sendPacket(connection->remoteAddress, PROTOCOL_CONTROL, DATAGRAM_HEADER + count);
    }
    return status < 0 ? status : (int)count;
}

static void deliver(Connection *connection, const uint8_t *bytes, uint32_t length) {
    Message *message = connection->messageCount < MESSAGE_LIMIT ? kernelAllocate(sizeof *message + length) : NULL;
    if (!message) return;
    message->length = length;
    memcpy(message->bytes, bytes, length);
    if (connection->first) connection->last->next = message; else connection->first = message;
    connection->last = message;
    connection->messageCount++;
    notifyStream(connection);
}

// MARK: - The address this computer is given (DHCP)

#define SERVER_PORT         67u
#define CLIENT_PORT         68u
#define FIXED_PART          236u
#define ADDRESS_MAGIC       0x63825363u
#define LONGEST_WAIT        64u             // seconds, between two tries
#define NEVER_ENDS          0xFFFFFFFFu     // a lease

enum AddressMessage { MessageDiscover = 1, MessageOffer = 2, MessageRequest = 3, MessageAccept = 5, MessageRefuse = 6 };
enum AddressOption {
    OptionPad = 0, OptionMask = 1, OptionRouter = 3, OptionNameServer = 6, OptionHostName = 12, OptionWantedAddress = 50,
    OptionLease = 51, OptionMessage = 53, OptionServer = 54, OptionWantedOptions = 55, OptionRenewal = 58, OptionRebinding = 59, OptionEnd = 255
};

static uint32_t transaction, offeredAddress, server;
static uint32_t secondsToWait;                      // until the question is repeated, doubled each time
static uint64_t nextQuestion;                       // 0: none; there is an address for good
static uint64_t rebindingTime, leaseEnd;            // 0: never

static uint8_t *addOption(uint8_t *place, enum AddressOption option, const void *bytes, uint32_t count) {
    *place++ = (uint8_t)option;
    *place++ = (uint8_t)count;
    memcpy(place, bytes, count);
    return place + count;
}

static uint8_t *addAddressOption(uint8_t *place, enum AddressOption option, uint32_t address) {
    uint8_t bytes[4];
    write32(bytes, address);
    return addOption(place, option, bytes, sizeof bytes);
}

static void sendAddressMessage(enum AddressMessage kind) {
    static const uint8_t wantedOptions[] = { OptionMask, OptionRouter, OptionNameServer, OptionLease, OptionRenewal, OptionRebinding };
    uint8_t *message = outgoingPayload() + DATAGRAM_HEADER, kindByte = (uint8_t)kind;
    memset(message, 0, 300);
    write32(message, 0x01010600);           // a request, over Ethernet with its addresses of 6 bytes
    write32(message + 4, transaction);
    if (network.address) write32(message + 12, network.address); else write16(message + 10, 0x8000);    // answer everyone: it hears nothing else
    memcpy(message + 28, network.hardwareAddress, 6);
    write32(message + FIXED_PART, ADDRESS_MAGIC);
    uint8_t *place = addOption(message + FIXED_PART + 4, OptionMessage, &kindByte, 1);
    if (kind == MessageRequest && !network.address) {
        place = addAddressOption(place, OptionWantedAddress, offeredAddress);
        place = addAddressOption(place, OptionServer, server);
    }
    place = addOption(place, OptionHostName, boardHostName, (uint32_t)strlen(boardHostName));
    place = addOption(place, OptionWantedOptions, wantedOptions, sizeof wantedOptions);
    *place++ = OptionEnd;
    // Its own server first, and later any.
    int asksItsServer = network.address && (!rebindingTime || readTimeBase() < rebindingTime);
    sendDatagram(asksItsServer ? server : ANYWHERE, CLIENT_PORT, SERVER_PORT, (uint32_t)(place - message) < 300 ? 300 : (uint32_t)(place - message));
}

static void loseAddress(void) {
    network.address = network.mask = network.router = network.nameServer = 0;
    network.state = X51NetworkSearching;
    leaseEnd = rebindingTime = 0;
    memset(neighbors, 0, sizeof neighbors);
    for (Connection *connection = allConnections; connection; connection = connection->next) {
        if (connection->transmission) { breakTransmission(connection, -X51ErrorNoNetwork); continue; }
        connection->error = -X51ErrorNoNetwork;
        notifyStream(connection);
    }
}

static void searchForAddress(void) {
    offeredAddress = 0;
    transaction = nextRandomNumber();
    secondsToWait = 1;
    nextQuestion = readTimeBase();
}

static int isUsable(uint32_t address) { uint32_t firstByte = address >> 24; return firstByte != 0 && firstByte != 127 && firstByte < 224; }

static void takeAddress(uint32_t address, const uint32_t *options) {
    uint64_t now = readTimeBase();
    uint32_t lease = options[OptionLease];
    int isNew = network.address != address;
    if (network.address && isNew) loseAddress();
    network.address = address;
    // Without a mask the address itself says how large its network is, the old way.
    network.mask = options[OptionMask] ? options[OptionMask] : address >> 31 == 0 ? 0xFF000000 : address >> 30 == 2 ? 0xFFFF0000 : 0xFFFFFF00;
    network.router = options[OptionRouter];
    network.nameServer = options[OptionNameServer];
    network.server = server;
    network.state = X51NetworkReady;
    leaseEnd = rebindingTime = nextQuestion = 0;
    if (lease && lease != NEVER_ENDS) {
        uint32_t renewal = options[OptionRenewal] ? options[OptionRenewal] : lease / 2, rebinding = options[OptionRebinding] ? options[OptionRebinding] : lease - lease / 8;
        if (rebinding > lease) rebinding = lease;
        if (renewal > rebinding) renewal = rebinding;
        nextQuestion = now + ticksFromSeconds(renewal);
        rebindingTime = now + ticksFromSeconds(rebinding);
        leaseEnd = now + ticksFromSeconds(lease);
    }
    secondsToWait = 0;
    if (isNew) {
        sendResolution(1, everyone, everyone, address);     // who still knows another computer by it learns of this one
        kernelPrint("network: this computer is %u.%u.%u.%u\n", (unsigned)(address >> 24), (unsigned)(address >> 16 & 255), (unsigned)(address >> 8 & 255), (unsigned)(address & 255));
    }
    notifyStream(&network);
}

static void receiveAddressMessage(const uint8_t *message, uint32_t length) {
    uint32_t options[256];
    uint32_t kind = 0;
    if (length < FIXED_PART + 4 || message[0] != 2 || read32(message + 4) != transaction || memcmp(message + 28, network.hardwareAddress, 6) != 0 || read32(message + FIXED_PART) != ADDRESS_MAGIC) return;
    if (!secondsToWait) return;             // nothing was asked
    memset(options, 0, sizeof options);     // the first four bytes of each: more than one router is not used
    for (uint32_t place = FIXED_PART + 4; place < length && message[place] != OptionEnd;) {
        if (message[place] == OptionPad) { place++; continue; }
        if (place + 1 >= length || place + 2 + message[place + 1] > length) return;
        if (message[place] == OptionMessage && message[place + 1]) kind = message[place + 2];
        else if (message[place + 1] >= 4) options[message[place]] = read32(message + place + 2);
        place += 2u + message[place + 1];
    }
    uint32_t address = read32(message + 16);
    if (kind == MessageOffer && !network.address && !offeredAddress && isUsable(address) && options[OptionServer]) {
        offeredAddress = address;
        server = options[OptionServer];
        secondsToWait = 1;
        nextQuestion = readTimeBase();
    } else if (kind == MessageAccept && isUsable(address) && (network.address || address == offeredAddress)) {
        if (options[OptionServer]) server = options[OptionServer];
        takeAddress(address, options);
    } else if (kind == MessageRefuse && (network.address || offeredAddress)) {
        if (network.address) loseAddress();
        searchForAddress();
    }
}

// Asks for an address, or to keep it, when it is time. When to come back; 0: not at all.
static uint64_t tendAddress(uint64_t now) {
    if (leaseEnd && now >= leaseEnd) { loseAddress(); searchForAddress(); }
    if (nextQuestion && now >= nextQuestion) {
        if (!secondsToWait) { transaction = nextRandomNumber(); secondsToWait = 1; }    // a renewal begins
        if (offeredAddress && !network.address && secondsToWait > 8) searchForAddress();    // the server has gone silent
        sendAddressMessage(network.address || offeredAddress ? MessageRequest : MessageDiscover);
        nextQuestion = now + ticksFromSeconds(secondsToWait);
        if (secondsToWait < LONGEST_WAIT) secondsToWait *= 2;
    }
    return leaseEnd && (!nextQuestion || leaseEnd < nextQuestion) ? leaseEnd : nextQuestion;
}

// MARK: - What arrives

static void receiveControlMessage(uint32_t source, const uint8_t *message, uint32_t length) {
    if (length < 8 || addToSum(0, message, length) != 0xFFFF) return;
    if (message[0] == 8) {                  // someone asks for an echo
        uint8_t *reply = outgoingPayload();
        memcpy(reply, message, length);
        reply[0] = 0;
        write16(reply + 2, 0);
        write16(reply + 2, checksum(reply, length));
        sendPacket(source, PROTOCOL_CONTROL, length);
    } else if (message[0] == 0) {
        Connection *connection = findConnection(X51ConnectionEcho, read16(message + 4));
        if (connection && connection->remoteAddress == source) deliver(connection, message + 8, length - 8);
    } else if (message[0] == 3 && length >= 8 + PACKET_HEADER + 8) {    // it did not get there; the packet's beginning follows
        const uint8_t *packet = message + 8;
        uint32_t headerLength = (packet[0] & 15u) * 4;
        if (headerLength < PACKET_HEADER || length < 8 + headerLength + 8) return;
        const uint8_t *payload = packet + headerLength;
        Connection *connection = packet[9] == PROTOCOL_DATAGRAM ? findConnection(X51ConnectionDatagrams, read16(payload))
            : packet[9] == PROTOCOL_CONTROL ? findConnection(X51ConnectionEcho, read16(payload + 4)) : NULL;
        if (!connection || connection->remoteAddress != read32(packet + 16)) return;
        connection->error = message[1] == 3 ? -X51ErrorRefused : -X51ErrorUnreachable;
        notifyStream(connection);
    }
}

static void receiveDatagram(uint32_t source, uint32_t destination, const uint8_t *datagram, uint32_t length) {
    if (length < DATAGRAM_HEADER || read16(datagram + 4) < DATAGRAM_HEADER || read16(datagram + 4) > length) return;
    length = read16(datagram + 4);
    if (read16(datagram + 6) && transportChecksum(source, destination, PROTOCOL_DATAGRAM, datagram, length)) return;
    if (read16(datagram + 2) == CLIENT_PORT) {
        if (read16(datagram) == SERVER_PORT) receiveAddressMessage(datagram + DATAGRAM_HEADER, length - DATAGRAM_HEADER);
        return;
    }
    Connection *connection = findConnection(X51ConnectionDatagrams, read16(datagram + 2));
    if (connection && connection->remoteAddress == source && connection->remotePort == read16(datagram)) deliver(connection, datagram + DATAGRAM_HEADER, length - DATAGRAM_HEADER);
}

static void receivePacket(const uint8_t *packet, uint32_t length) {
    if (length < PACKET_HEADER || packet[0] >> 4 != 4) return;
    uint32_t headerLength = (packet[0] & 15u) * 4, packetLength = read16(packet + 2);
    if (headerLength < PACKET_HEADER || packetLength < headerLength || packetLength > length || addToSum(0, packet, headerLength) != 0xFFFF) return;
    if (read16(packet + 6) & 0x3FFF) return;        // only a piece
    uint32_t source = read32(packet + 12), destination = read32(packet + 16);
    const uint8_t *payload = packet + headerLength;
    length = packetLength - headerLength;
    // An offered address may already be used by the answer that gives it.
    int isForThis = network.address ? destination == network.address : packet[9] == PROTOCOL_DATAGRAM;
    if (!isForThis && destination != ANYWHERE) return;
    if (packet[9] == PROTOCOL_CONTROL && isForThis && length <= LONGEST_PAYLOAD) receiveControlMessage(source, payload, length);
    if (packet[9] == PROTOCOL_STREAM && isForThis) receiveSegment(source, destination, payload, length);
    if (packet[9] == PROTOCOL_DATAGRAM) receiveDatagram(source, destination, payload, length);
}

void framesHaveArrived(void) {
    framesAreWaiting = 1;
    wakeSleepers(&networkChannel);
}

void cableHasChanged(int isPluggedIn, int isRadio) {
    uint8_t before[6];
    memcpy(before, network.hardwareAddress, 6);
    network.isUnplugged = !isPluggedIn;
    network.isRadio = (uint8_t)isRadio;
    readEthernetAddress(network.hardwareAddress);
    if (network.address && memcmp(before, network.hardwareAddress, 6) != 0) loseAddress();     // it was given to the other
    if (isPluggedIn) {
        if (network.address) {      // this may be another network: anyone there may say whether the address is still right
            secondsToWait = 0;
            nextQuestion = rebindingTime = readTimeBase();
        } else searchForAddress();
        wakeSleepers(&networkChannel);
    }
    notifyStream(&network);
}

static void runNetwork(void) {
    searchForAddress();
    for (;;) {
        framesAreWaiting = 0;
        for (uint32_t length; (length = receiveFrame(incoming));) {
            network.framesReceived++;
            if (length < FRAME_HEADER) continue;
            if (read16(incoming + 12) == TYPE_RESOLUTION) receiveResolution(incoming + FRAME_HEADER, length - FRAME_HEADER);
            else if (read16(incoming + 12) == TYPE_INTERNET) receivePacket(incoming + FRAME_HEADER, length - FRAME_HEADER);
        }
        listenForFrames();
        networkWakeTime = 1;        // awake: whatever comes up now is seen below
        uint64_t now = readTimeBase(), times[] = { tendAddress(now), tendTransmissions(now), tendNeighbors(now) }, next = 0;
        for (int index = 0; index < 3; index++) if (times[index] && (!next || times[index] < next)) next = times[index];
        if (framesAreWaiting) continue;
        networkWakeTime = next;
        sleepOn(&networkChannel, 0, next);
    }
}

// MARK: - For programs, and the start

int controlNetwork(uint32_t operation, UserAddress address) {
    if (operation == X51NetworkGetInformation) {
        uint64_t remaining = leaseEnd ? leaseEnd - readTimeBase() : 0;
        network.leaseSeconds = leaseEnd ? (uint32_t)(remaining / timeBaseHertz) : 0;
        network.clockOffset = clockOffset();
        return copyToUser(address, &network, sizeof network);
    }
    if (operation >= X51NetworkGetRadio && operation <= X51NetworkLeaveRadio) return controlRadio(operation, address);
#ifdef APPLE_SILICON
    if (operation >= X51BluetoothGet && operation <= X51BluetoothSetKeys) return controlBluetooth(operation, address);
#else
    if (operation >= X51BluetoothGet && operation <= X51BluetoothSetKeys) return -X51ErrorNotSupported;
#endif
    if (!network.isPresent) return -X51ErrorNoNetwork;
    if (operation == X51NetworkWait) {      // for an address, so many milliseconds
        uint64_t wakeTime = readTimeBase() + ticksFromMilliseconds((uint32_t)address);
        while (!network.address) {
            int status = sleepOn(&network, 1, wakeTime);
            if (status < 0) return status;
            if (status == 1) return -X51ErrorTimedOut;
        }
        return 0;
    }
    if (operation == X51NetworkRenew) {
        if (currentProcess->user != 0) return -X51ErrorNotPermitted;    // it cuts everyone's connections
        loseAddress();
        searchForAddress();
        wakeSleepers(&networkChannel);
        return 0;
    }
    return -X51ErrorInvalid;
}

void startNetwork(void) {
    network.isPresent = (uint32_t)readEthernetAddress(network.hardwareAddress);
    if (!network.isPresent) return;
    network.state = X51NetworkSearching;
    startKernelProcess("network", runNetwork);
}
