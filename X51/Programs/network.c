// network: this computer's place in the network. `network wait` waits until there is one, and
// `network renew`, for user 0, asks for an address anew.
#include <stdio.h>
#include <string.h>
#include "X51.h"

static void show(const char *label, uint32_t address) {
    char text[X51_ADDRESS_TEXT];
    printf("%-12s %s\n", label, address ? x51AddressText(address, text) : "none");
}

static int fail(int status) {
    fprintf(stderr, "network: %s\n", strerror(-status));
    return 1;
}

int main(int count, char **arguments) {
    struct X51NetworkInformation network;
    int renews = count == 2 && strcmp(arguments[1], "renew") == 0, waits = renews || (count == 2 && strcmp(arguments[1], "wait") == 0), status;
    if (count > 2 || (count == 2 && !waits)) { fprintf(stderr, "usage: network [wait | renew]\n"); return 2; }
    if (renews && (status = x51ControlNetwork(X51NetworkRenew, 0)) < 0) return fail(status);
    if (waits && (status = x51ControlNetwork(X51NetworkWait, 15000)) < 0) return fail(status);
    if ((status = x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network)) < 0) return fail(status);
    if (!network.isPresent) { puts("There is no network cable."); return 1; }
    const uint8_t *hardware = network.hardwareAddress;
    printf("%-12s %02x:%02x:%02x:%02x:%02x:%02x\n", network.isRadio ? "Wi-Fi" : "Ethernet", hardware[0], hardware[1], hardware[2], hardware[3], hardware[4], hardware[5]);
    if (network.isUnplugged) puts("No cable is plugged in.");
    if (network.state != X51NetworkReady) { if (!network.isUnplugged) puts("Asking for an address."); return 1; }
    show("Address", network.address);
    show("Mask", network.mask);
    show("Router", network.router);
    show("Names", network.nameServer);
    show("Given by", network.server);
    if (network.leaseSeconds) printf("%-12s %u:%02u hours\n", "Good for", network.leaseSeconds / 3600, network.leaseSeconds / 60 % 60);
    printf("%-12s %u received, %u sent\n", "Frames", network.framesReceived, network.framesSent);
    return 0;
}
