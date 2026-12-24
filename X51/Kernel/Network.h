// What the parts of the network share: Network.c, and Transmission.c, which has TCP.
#ifndef X51_NETWORK_H
#define X51_NETWORK_H

#include "Kernel.h"

#define LONGEST_FRAME       1514u
#define FRAME_HEADER        14u
#define PACKET_HEADER       20u
#define LONGEST_PAYLOAD     (LONGEST_FRAME - FRAME_HEADER - PACKET_HEADER)
#define PROTOCOL_CONTROL    1u
#define PROTOCOL_STREAM     6u
#define PROTOCOL_DATAGRAM   17u

// Numbers in packets are big-endian and may lie anywhere.
static inline uint32_t read16(const uint8_t *bytes) { return (uint32_t)bytes[0] << 8 | bytes[1]; }
static inline uint32_t read32(const uint8_t *bytes) { return read16(bytes) << 16 | read16(bytes + 2); }
static inline void write16(uint8_t *bytes, uint32_t value) { bytes[0] = (uint8_t)(value >> 8); bytes[1] = (uint8_t)value; }
static inline void write32(uint8_t *bytes, uint32_t value) { write16(bytes, value >> 16); write16(bytes + 2, value); }

static inline uint64_t ticksFromSeconds(uint32_t seconds) { return (uint64_t)seconds * timeBaseHertz; }

extern struct X51NetworkInformation network;

uint32_t transportChecksum(uint32_t source, uint32_t destination, uint32_t protocol, const uint8_t *bytes, uint32_t count);
uint8_t *outgoingPayload(void);     // room for LONGEST_PAYLOAD bytes; nobody else uses it until the next sleep
int sendPacket(uint32_t destination, uint32_t protocol, uint32_t payloadLength);    // what is there. 0 or an error
// The network's process has something to do then, at the latest.
void wakeNetworkAt(uint64_t time);

typedef struct Message { struct Message *next; uint32_t length; uint8_t bytes[]; } Message;
struct Connection {
    enum X51ConnectionKind kind;
    uint32_t remoteAddress, remotePort;
    uint32_t ownPort;               // the identifier, for an echo
    uint32_t number;                // of the last echo sent
    Message *first, *last;
    uint32_t messageCount;
    int error;                      // what became of something sent; told once, but by a stream always
    struct Transmission *transmission;      // of a stream
    Connection *next;
};
extern Connection *allConnections;
void discardConnection(Connection *connection);

// MARK: Transmission.c

int openTransmission(Connection *connection, int isNonblocking, int isWaiting);     // isWaiting: another computer opens it. On an error the connection is still the caller's
void closeTransmission(Connection *connection);     // the program is done with it; what it wrote is still sent
int readTransmission(Connection *connection, uint8_t *bytes, uint32_t capacity, int isNonblocking);
int writeTransmission(Connection *connection, const uint8_t *bytes, uint32_t count, int isNonblocking);
int transmissionReadiness(const Connection *connection);
void breakTransmission(Connection *connection, int error);
void receiveSegment(uint32_t source, uint32_t destination, const uint8_t *segment, uint32_t length);
// Sends what is owed and repeats what was lost. The time of the next step, 0 if there is none.
uint64_t tendTransmissions(uint64_t now);

#endif
