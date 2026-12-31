// Apple's device tree, which iBoot hands over: what it has measured of this one Mac, and settings for its parts. A node is
// two counts, its properties, and then the nodes in it; a property is a name of 32 bytes, a length, and so many bytes.
#include "Peripherals.h"

#define NAME_BYTES      32u
#define LENGTH_BITS     0x7FFFFFFFu

typedef struct { uint32_t propertyCount, childCount; } Node;
typedef struct { char name[NAME_BYTES]; uint32_t length; uint8_t bytes[]; } Property;

static const uint8_t *tree, *treeEnd;

static const uint8_t *afterProperty(const uint8_t *place) {
    if (!place || place + sizeof(Property) > treeEnd) return NULL;
    uint32_t length = ((const Property *)place)->length & LENGTH_BITS;
    if (length > (size_t)(treeEnd - place) - sizeof(Property)) return NULL;
    return place + sizeof(Property) + ((length + 3) & ~3u);
}

static const Property *findProperty(const Node *node, const char *name) {
    const uint8_t *place = (const uint8_t *)(node + 1);
    for (uint32_t count = node->propertyCount; count && place; count--) {
        const uint8_t *next = afterProperty(place);
        if (next && strcmp(((const Property *)place)->name, name) == 0) return (const Property *)place;
        place = next;
    }
    return NULL;
}

static const Node *firstChild(const Node *node) {
    const uint8_t *place = (const uint8_t *)(node + 1);
    for (uint32_t count = node->propertyCount; count && place; count--) place = afterProperty(place);
    return place && place + sizeof(Node) <= treeEnd ? (const Node *)place : NULL;
}

static const Node *afterNode(const Node *node) {        // and all that is in it
    const Node *place = firstChild(node);
    for (uint32_t count = node->childCount; count && place; count--) place = afterNode(place);
    return place;
}

int openDeviceTree(void) {
    if (!bootArguments.deviceTree || !bootArguments.deviceTreeBytes) return 0;
    PhysicalAddress start = bootArguments.deviceTree - bootArguments.virtualBase + bootArguments.memoryBase, end = start + bootArguments.deviceTreeBytes;
    if (start < bootArguments.memoryBase || end > MEMORY_START || end <= start) return 0;
    mapBesideMemory(start, end);
    tree = kernelAddress(start);
    treeEnd = tree + bootArguments.deviceTreeBytes;
    return 1;
}

const void *readDeviceTree(const char *path, const char *name, uint32_t *length) {
    const Node *node = (const Node *)tree;
    while (node && *path) {
        uint32_t letters = 0;
        while (path[letters] && path[letters] != '/') letters++;
        const Node *child = firstChild(node);
        for (uint32_t count = node->childCount;; count--, child = afterNode(child)) {
            if (!count || !child) return NULL;
            const Property *own = findProperty(child, "name");
            if (own && (own->length & LENGTH_BITS) > letters && memcmp(own->bytes, path, letters) == 0 && own->bytes[letters] == 0) break;
        }
        node = child;
        path += letters + (path[letters] == '/');
    }
    const Property *property = node ? findProperty(node, name) : NULL;
    if (!property) return NULL;
    *length = property->length & LENGTH_BITS;
    return property->bytes;
}
