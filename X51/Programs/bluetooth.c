// bluetooth: Apple's keyboards and mice without a wire. Those that are paired are kept with their keys in
// /Home/.desktop/Bluetooth, sealed as the Wi-Fi's password is (wifi.c), and can connect again when X51 has started
// (init runs `bluetooth start`).
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "X51.h"
#include "../Library/Cryptography.h"

#define KEPT "/Home/.desktop/Bluetooth"
#define PATIENCE_SECONDS 70
#define DESKTOP_USER 100        // as in init.c

static int fail(int status) {
    if (status == -X51ErrorNotSupported) fprintf(stderr, "bluetooth: this computer has none that X51 knows\n");
    else if (status == -X51ErrorNotFound) fprintf(stderr, "bluetooth: there is no such device, or the chip's files are missing\n");
    else if (status == -X51ErrorAccessDenied) fprintf(stderr, "bluetooth: the code was not right, or the device refused\n");
    else fprintf(stderr, "bluetooth: %s\n", strerror(-status));
    return 1;
}

static int readState(struct X51Bluetooth *state) { return x51ControlNetwork(X51BluetoothGet, (uintptr_t)state); }

static void writeAddress(const uint8_t address[6], char text[18]) {
    snprintf(text, 18, "%02x:%02x:%02x:%02x:%02x:%02x", address[0], address[1], address[2], address[3], address[4], address[5]);
}

static int showDevices(int newOnly) {
    struct X51Bluetooth state;
    int status = readState(&state), count = 0;
    if (status < 0) return fail(status);
    if (state.state == X51RadioFailed) return fail(-(int)state.error);
    for (uint32_t index = 0; index < state.deviceCount; index++) {
        const struct X51BluetoothDevice *device = &state.devices[index];
        char address[18];
        if (newOnly && device->isPaired) continue;
        writeAddress(device->address, address);
        printf("%s  %-8s  %-13s  %s\n", address, device->kind == X51BluetoothKeyboard ? "keyboard" : "mouse", device->isConnected ? "connected" : device->isPaired ? "not connected" : "not paired", device->name);
        count++;
    }
    if (!count) puts(newOnly ? "Nothing new is there. Switch the keyboard or mouse off and on again, and keep it near." : "Nothing is paired. `bluetooth scan` looks for keyboards and mice.");
    return 0;
}

static int scan(void) {
    int status = x51ControlNetwork(X51BluetoothScan, 0);
    return status < 0 ? fail(status) : showDevices(1);
}

// By its name or its address. 0 or an error.
static int findDevice(const char *wanted, struct X51BluetoothDevice *found) {
    struct X51Bluetooth state;
    int status = readState(&state), count = 0;
    if (status < 0) return status;
    for (uint32_t index = 0; index < state.deviceCount; index++) {
        char address[18];
        writeAddress(state.devices[index].address, address);
        if (strcasecmp(wanted, address) == 0) { *found = state.devices[index]; return 0; }
        if (strcasecmp(wanted, state.devices[index].name) == 0) { *found = state.devices[index]; count++; }
    }
    if (count > 1) fprintf(stderr, "bluetooth: several have that name; say the address\n");
    return count == 1 ? 0 : -X51ErrorNotFound;
}

// What is in the file: a mark, a number that is used once, the sealed keys, and the seal's tag.
typedef struct { uint8_t mark[4], nonce[12]; struct X51BluetoothKeys keys; uint8_t tag[16]; } Kept;
static const uint8_t keptMark[4] = { 1, 'B', 'l', '1' };

static void makeKey(uint8_t key[32]) {
    struct X51SystemInformation system;
    memset(&system, 0, sizeof system);
    x51SystemInformation(&system);
    authenticate(Hash256, (const uint8_t *)system.serialNumber, sizeof system.serialNumber, "X51 Bluetooth", 13, key);
}

static int keep(const struct X51BluetoothKeys *keys) {
    Kept kept;
    uint8_t key[32];
    char temporary[96];
    memset(&kept, 0, sizeof kept);
    kept.keys = *keys;
    if (mkdir("/Home/.desktop", 0755) == 0 && getuid() == 0) chown("/Home/.desktop", DESKTOP_USER, DESKTOP_USER);
    memcpy(kept.mark, keptMark, sizeof kept.mark);
    int status = x51Random(kept.nonce, sizeof kept.nonce);
    if (status < 0) { memset(&kept, 0, sizeof kept); return status; }
    makeKey(key);
    seal(key, kept.nonce, kept.mark, sizeof kept.mark, (uint8_t *)&kept.keys, sizeof kept.keys, kept.tag);
    memset(key, 0, sizeof key);
    snprintf(temporary, sizeof temporary, KEPT ".%d.new", (int)getpid());
    int file = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (file < 0) { memset(&kept, 0, sizeof kept); return -X51ErrorAccessDenied; }
    int isWritten = write(file, &kept, sizeof kept) == (int)sizeof kept;
    if (close(file) < 0) isWritten = 0;
    memset(&kept, 0, sizeof kept);
    if (isWritten && rename(temporary, KEPT) == 0) return 0;
    unlink(temporary);
    return -X51ErrorNoSpace;
}
static int keepOrSay(void) {
    struct X51BluetoothKeys keys;
    int status = x51ControlNetwork(X51BluetoothGetKeys, (uintptr_t)&keys);
    if (status == 0) status = keep(&keys);
    memset(&keys, 0, sizeof keys);
    if (status < 0) fprintf(stderr, "bluetooth: it could not be kept for the next start: %s\n", strerror(-status));
    return status < 0;
}

static int start(void) {
    Kept kept;
    struct X51Bluetooth state;
    struct X51BluetoothKeys saved = { 0 }, keys;
    uint8_t key[32];
    if (readState(&state) < 0) return 0;
    int file = open(KEPT, O_RDONLY), length = file < 0 ? -1 : (int)read(file, &kept, sizeof kept);
    if (file >= 0) close(file);
    if (length >= 0) {
        makeKey(key);
        int valid = length == (int)sizeof kept && memcmp(kept.mark, keptMark, sizeof kept.mark) == 0
            && unseal(key, kept.nonce, kept.mark, sizeof kept.mark, (uint8_t *)&kept.keys, sizeof kept.keys, kept.tag);
        memset(key, 0, sizeof key);
        if (valid && kept.keys.count <= X51_BLUETOOTH_KEY_LIMIT) {
            if (kept.keys.count && x51ControlNetwork(X51BluetoothSetKeys, (uintptr_t)&kept.keys) < 0) {
                memset(&kept, 0, sizeof kept);
                return 1;
            }
            saved = kept.keys;
        } else fprintf(stderr, "bluetooth: what was kept is another computer's; pair again\n");
    }
    memset(&kept, 0, sizeof kept);
    // init starts this in its own process. Cable pairing has no waiting command to save its key.
    int lastError = 0;
    for (;;) {
        x51Sleep(1000);
        if (readState(&state) < 0) return 1;
        if (state.isPairing || state.state == X51RadioStarting || state.state == X51RadioFailed) continue;
        int status = x51ControlNetwork(X51BluetoothGetKeys, (uintptr_t)&keys);
        if (status == 0 && memcmp(&keys, &saved, sizeof keys)) {
            status = keep(&keys);
            if (status == 0) saved = keys;
        }
        memset(&keys, 0, sizeof keys);
        if (status < 0 && status != -X51ErrorBusy && status != lastError) fprintf(stderr, "bluetooth: it could not be kept for the next start: %s\n", strerror(-status));
        lastError = status;
    }
}

static int pair(const char *wanted) {
    struct X51BluetoothDevice device;
    struct X51Bluetooth state;
    uint32_t shownCode = 0, shownDigits = 0;
    int status = findDevice(wanted, &device);
    if (status < 0) {
        status = x51ControlNetwork(X51BluetoothScan, 0);
        if (status == 0) status = findDevice(wanted, &device);
    }
    if (status == 0) status = x51ControlNetwork(X51BluetoothPair, (uintptr_t)device.address);
    if (status < 0) return fail(status);
    for (int waited = 0; waited < PATIENCE_SECONDS * 5; waited++) {
        if ((status = readState(&state)) < 0) return fail(status);
        if (state.codeDigits && (state.code != shownCode || state.codeDigits != shownDigits)) {
            printf("Type %0*u on %s, and then Return.\n", (int)state.codeDigits, (unsigned)state.code, device.name);
            fflush(stdout);
            shownCode = state.code;
            shownDigits = state.codeDigits;
        }
        if (!state.isPairing) {
            if (state.error) return fail(-(int)state.error);
            printf("%s is paired.\n", device.name);
            return keepOrSay();
        }
        usleep(200000);
    }
    return fail(-X51ErrorTimedOut);
}

static int forget(const char *wanted) {
    struct X51BluetoothDevice device;
    int status = findDevice(wanted, &device);
    if (status == 0) status = x51ControlNetwork(X51BluetoothForget, (uintptr_t)device.address);
    return status < 0 ? fail(status) : keepOrSay();
}

int main(int count, char **arguments) {
    if (count == 1) return showDevices(0);
    if (count == 2 && strcmp(arguments[1], "scan") == 0) return scan();
    if (count == 2 && strcmp(arguments[1], "start") == 0) return start();
    if (count == 3 && strcmp(arguments[1], "pair") == 0) return pair(arguments[2]);
    if (count == 3 && strcmp(arguments[1], "forget") == 0) return forget(arguments[2]);
    fprintf(stderr, "usage: bluetooth [scan | pair NAME | forget NAME]     an address is as good as a name\n");
    return 2;
}
