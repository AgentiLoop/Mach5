// wifi: the networks in the air, and which of them X51 is in. The one that was joined last is kept, with its
// password, in /Home/.desktop/Wireless, and joined again when X51 starts (init runs `wifi start`). In the Mach5
// it is the Mac's Wi-Fi, and the Mac remembers its networks itself.
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "X51.h"

#define KEPT "/Home/.desktop/Wireless"
#define PATIENCE_SECONDS 45
#define DESKTOP_USER 100        // as in init.c

static int fail(int status) {
    if (status == -X51ErrorNotSupported) fprintf(stderr, "wifi: this computer has no Wi-Fi\n");
    else if (status == -X51ErrorNotFound) fprintf(stderr, "wifi: there is no such network, or the chip's files are missing\n");
    else if (status == -X51ErrorAccessDenied) fprintf(stderr, "wifi: the password is not right\n");
    else if (status == -X51ErrorNotPermitted) fprintf(stderr, "wifi: allow Mach5 in macOS: Privacy & Security, Location Services\n");
    else if (status == -X51ErrorNoNetwork) fprintf(stderr, "wifi: this Mac's Wi-Fi is switched off\n");
    else if (status == -X51ErrorInvalid) fprintf(stderr, "wifi: a password has 8 to 63 letters\n");
    else fprintf(stderr, "wifi: %s\n", strerror(-status));
    return 1;
}

static int readRadio(struct X51Radio *radio) { return x51ControlNetwork(X51NetworkGetRadio, (uintptr_t)radio); }

static int showState(void) {
    struct X51Radio radio;
    int status = readRadio(&radio);
    if (status < 0) return fail(status);
    switch (radio.state) {
    case X51RadioOff: puts("The Wi-Fi is off. `wifi scan` shows what is in the air."); break;
    case X51RadioStarting: puts("The Wi-Fi is starting."); break;
    case X51RadioIdle: puts("In no network."); break;
    case X51RadioJoining: printf("Joining %s.%s%s\n", radio.name, radio.error ? " The last time: " : "", radio.error ? strerror((int)radio.error) : ""); break;
    case X51RadioJoined: printf("In the network %s.\n", radio.name); break;
    default: printf("The Wi-Fi does not work: %s\n", strerror((int)radio.error)); return 1;
    }
    return 0;
}

static int scan(void) {
    struct X51Radio radio;
    int status = x51ControlNetwork(X51NetworkScanRadio, 0);
    if (status == 0) status = readRadio(&radio);
    if (status < 0) return fail(status);
    if (!radio.foundCount) puts("Nothing is in the air.");
    for (int strongest; ; ) {
        strongest = -1;
        for (int index = 0; index < (int)radio.foundCount; index++) if (radio.found[index].name[0] && (strongest < 0 || radio.found[index].signal > radio.found[strongest].signal)) strongest = index;
        if (strongest < 0) return 0;
        struct X51RadioFound *found = &radio.found[strongest];
        printf("%4d dBm  channel %3u  %-8s  %s\n", (int)found->signal, (unsigned)found->channel, found->isSecret ? "password" : "open", found->name);
        found->name[0] = 0;
    }
}

static void readLine(const char *question, char *line, int capacity) {
    struct X51TerminalSettings usual, silent;
    int isTerminal = x51GetTerminalSettings(0, &usual) == 0, length = 0;
    if (isTerminal) {
        silent = usual;
        silent.flags &= ~(uint32_t)X51_TERMINAL_ECHO;
        x51SetTerminalSettings(0, &silent);
        write(2, question, strlen(question));
    }
    for (char letter; read(0, &letter, 1) == 1 && letter != '\n';) if (length < capacity - 1) line[length++] = letter;
    line[length] = 0;
    if (isTerminal) { x51SetTerminalSettings(0, &usual); write(2, "\n", 1); }
}

static int keep(const struct X51RadioNetwork *network) {
    if (mkdir("/Home/.desktop", 0755) == 0 && getuid() == 0) chown("/Home/.desktop", DESKTOP_USER, DESKTOP_USER);     // before the first desktop
    char text[sizeof *network + 4];
    int length = snprintf(text, sizeof text, "%s\n%s\n", network->name, network->password), file = open(KEPT ".new", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (file < 0) return -1;
    int isWritten = write(file, text, (size_t)length) == length;
    close(file);
    return isWritten && rename(KEPT ".new", KEPT) == 0 ? 0 : -1;
}

// Joins the one that was kept, and does not wait for it.
static int start(void) {
    struct X51RadioNetwork network;
    struct X51Radio radio;
    if (readRadio(&radio) < 0 || radio.isRemembered) return 0;
    char text[sizeof network + 4];
    int file = open(KEPT, O_RDONLY), length = file < 0 ? -1 : (int)read(file, text, sizeof text - 1);
    if (file >= 0) close(file);
    if (length <= 0) return 0;
    text[length] = 0;
    memset(&network, 0, sizeof network);
    char *end = strchr(text, '\n');
    if (!end) return 1;
    *end = 0;
    char *password = end + 1;
    password[strcspn(password, "\n")] = 0;
    strlcpy(network.name, text, sizeof network.name);
    strlcpy(network.password, password, sizeof network.password);
    return x51ControlNetwork(X51NetworkJoinRadio, (uintptr_t)&network) < 0;
}

static int join(struct X51RadioNetwork *network) {
    struct X51Radio radio;
    memset(&radio, 0, sizeof radio);
    int status = x51ControlNetwork(X51NetworkJoinRadio, (uintptr_t)network);
    for (int waited = 0; status == 0 && waited < PATIENCE_SECONDS * 5; waited++) {
        status = readRadio(&radio);
        if (status < 0) break;
        if (radio.error) status = -(int)radio.error;
        else if (radio.state == X51RadioJoined) break;
        else usleep(200000);
    }
    if (status == 0 && radio.state != X51RadioJoined) status = -X51ErrorTimedOut;
    if (status < 0 && radio.isRemembered) return fail(status);
    if (status < 0) {               // back to the one before, if there is one
        x51ControlNetwork(X51NetworkLeaveRadio, 0);
        start();
        return fail(status);
    }
    printf("In the network %s.\n", network->name);
    if (!radio.isRemembered && keep(network) < 0) fprintf(stderr, "wifi: it could not be kept for the next start\n");
    return 0;
}

int main(int count, char **arguments) {
    struct X51RadioNetwork network;
    if (count == 1) return showState();
    if (count == 2 && strcmp(arguments[1], "scan") == 0) return scan();
    if (count == 2 && strcmp(arguments[1], "start") == 0) return start();
    if (count == 2 && strcmp(arguments[1], "leave") == 0) {
        unlink(KEPT);
        int status = x51ControlNetwork(X51NetworkLeaveRadio, 0);
        return status < 0 ? fail(status) : 0;
    }
    if (count == 3 && strcmp(arguments[1], "join") == 0) {
        memset(&network, 0, sizeof network);
        if (strlcpy(network.name, arguments[2], sizeof network.name) >= sizeof network.name) return fail(-X51ErrorNameTooLong);
        readLine("Password (nothing if it is open): ", network.password, sizeof network.password);
        return join(&network);
    }
    fprintf(stderr, "usage: wifi [scan | join NAME | leave]\n");
    return 2;
}
