// Settings: how the desktop looks and behaves. Every change is kept and takes effect at once.
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "Toolkit.h"

#define MARGIN 20
#define WINDOW_WIDTH 840        // room for all ten tabs, also on the smallest screen
#define WINDOW_HEIGHT 414
#define COLUMN_WIDTH 258        // three columns with a gap between fill the window
#define COLUMN_SPACING 271
#define HEADING_TOP 58
#define NOTE_TOP 80
#define SWATCH_HEIGHT 72
#define SWATCH_TOP 88
#define SWATCH_SPACING 104
#define CHOICES_LEFT 190
#define CHOICE_SPACING 104
#define GRID_TOP 112
#define SECOND_TOP 394          // below the sizes, where the window is higher if there is a second display
#define SECOND_HEIGHT 72
#define BRIGHTNESS_TOP (SECOND_TOP + 72)        // and higher still if that can be told how bright to be
#define BRIGHTNESS_HEIGHT 36
#define BRIGHTNESS_STEP 5
#define APP_LIMIT 12
#define REMEMBER_TOP 280
#define VOLUME_TOP 60
#define SLIDER_WIDTH 240
#define EDGE_TOP 284
#define FILE_EDGE_TOP 318
#define OPACITY_TOP 352
#define OPACITY_STEP 5
#define BEEP_TOP 132
#define SOUNDS_TOP 238
#define PLACE_SPACING 131
#define OUTPUT_TOP 374          // below them, where the computer says what there is

enum { PageLook = 1, PageWindows, PageSound, PageScreen, PageNetwork, PageRadio, PageBluetooth, PageTime, PageStartup, PageAbout };
static const char *const pageNames[] = { "Look", "Windows", "Sound", "Screen", "Network", "Wi-Fi", "Bluetooth", "Time", "Startup", "About" };
static int hasRadio, hasBluetooth, hasOwnClock;     // without them there are no pages for them, and those after are further left

static Window *window;
static Surface swatches[BACKDROP_COUNT];
static Button *snapButtons[3], *orderButtons[3], *edgeButtons[4], *fileEdgeButtons[4], *nameButtons[4], *widthButtons[4], *largeText, *movement, *remembering, *startSwitches[APP_LIMIT], *beepButtons[BEEP_COUNT];
static int shownVolume, isSettingVolume, isSettingOpacity, isSettingBrightness;
static int shownBrightness = -1;        // of the Thunderbolt display; below 0: there is none that can be told
// Which sounds there are: the name of the setting, its label, and what it is now.
static const struct { const char *name, *label; const int *isOn; } soundKinds[] = {
    { "hasBeeps", "Beeps", &systemSettings.hasBeeps },
    { "hasLinkSounds", "Linking and unlinking windows", &systemSettings.hasLinkSounds },
    { "hasMinimizeSounds", "Minimizing and expanding", &systemSettings.hasMinimizeSounds },
    { "hasShadeSounds", "Window shade, up and down", &systemSettings.hasShadeSounds }
};
#define SOUND_KIND_COUNT 4
static Button *soundSwitches[SOUND_KIND_COUNT];
static const struct { const char *label; int output; } soundPlaces[] = { { "HDMI", SoundAtHdmi }, { "Thunderbolt", SoundAtThunderbolt }, { "Computer", SoundAtComputer } };
static Button *placeButtons[SOUND_OUTPUT_COUNT];
static unsigned soundOutputs;           // those there are, a bit for each
static const int snapReaches[] = { 0, 14, 32 };
static int startCount;

#define TRIAL_MILLISECONDS 15000
static struct X51DisplaySizes sizes;
static const char *const displayNames[2] = { "HDMI", "Thunderbolt" };
static Button *sizeButtons[X51_DISPLAY_SIZE_LIMIT], *secondButtons[3], *mainButtons[2], *displayButtons[2];
static int hasSecond, lookedAt;         // lookedAt: the display whose sizes are in sight, if each has its own
static DisplaySize shownSizes[2], sizeBefore, triedSize;
static int triedDisplay;
static DisplaySize listedSize(int index) { return (DisplaySize){ (int)sizes.sizes[index].width, (int)sizes.sizes[index].height, (int)sizes.sizes[index].scale }; }
static int hasFineSizes(void) { for (uint32_t index = 0; index < sizes.count; index++) if (sizes.sizes[index].scale == 2) return 1; return 0; }
static int isSameSize(DisplaySize left, DisplaySize right) { return left.width == right.width && left.height == right.height && left.scale == right.scale; }
static enum { TrialNone, TrialRequested, TrialAsking } trialState;
static uint32_t trialEnd;
static struct X51SystemInformation machine;
static Surface emblem;
static struct X51VolumeInformation volume;
static struct X51NetworkInformation network;

static int hasPage(int page) { return (page != PageRadio || hasRadio) && (page != PageBluetooth || hasBluetooth) && (page != PageTime || hasOwnClock); }
static int tabOf(int page) {
    int tab = page;
    for (int before = PageLook; before < page; before++) tab -= !hasPage(before);
    return tab;
}
static int pageInSight(void) {
    int page = PageLook;
    while (!hasPage(page) || tabOf(page) != window->page) page++;
    return page;
}

static void changeNumber(const char *name, int number) {
    char text[16];
    snprintf(text, sizeof text, "%d", number);
    changeSystemSetting(name, text);
}

static void drawHeading(int y, const char *text) { drawText(&boldFont, &window->surface, MARGIN, y, text, COLOR_INK); }
static void drawNote(int y, const char *text) { drawText(&smallFont, &window->surface, MARGIN, y, text, COLOR_INK_QUIET); }

// MARK: - The Wi-Fi
//
// The program `wifi` does what takes time, and keeps the last network for the next start; what goes wrong it tells in a pipe.

#define NETWORKS_TOP 112
#define NETWORK_HEIGHT 30
#define NETWORK_ROWS 8
#define PASSWORD_TOP 368
#define PASSWORD_LEFT 104

enum RadioTask { TaskNone, TaskLook, TaskJoin, TaskLeave };
static struct X51Radio radio;
static struct X51RadioFound found[X51_RADIO_FOUND_LIMIT];       // the one that is joined, then the strongest first
static int foundCount, firstFound;
static char chosenName[X51_LONGEST_RADIO_NAME + 4], joiningName[X51_LONGEST_RADIO_NAME + 4];
static char radioTrouble[160];          // what went wrong the last time
static TextField password;
static Button *lookButton, *leaveButton, *joinButton, *showButton;

static Rectangle passwordFrame(void) { return (Rectangle){ PASSWORD_LEFT, PASSWORD_TOP, showButton->frame.x - PASSWORD_LEFT - 14, 28 }; }
// As it is to be seen: in stars, unless that is switched off.
static TextField shownPassword(void) {
    TextField shown = password;
    if (!showButton->isOn) memset(shown.text, '*', strlen(shown.text));
    return shown;
}
static enum RadioTask runningTask, nextTask;
static int radioProcess, radioOutput, hasLooked;
static char radioSaid[256];
static int radioSaidLength;

static const struct X51RadioFound *chosenNetwork(void) {
    for (int index = 0; index < foundCount; index++) if (strcmp(found[index].name, chosenName) == 0) return &found[index];
    return NULL;
}
static int isJoined(const char *name) { return radio.state == X51RadioJoined && strcmp(radio.name, name) == 0; }
static int needsPassword(const struct X51RadioFound *chosen) { return chosen && chosen->isSecret && !isJoined(chosen->name); }

static int compareNetworks(const void *left, const void *right) {
    const struct X51RadioFound *one = left, *other = right;
    int joined = isJoined(other->name) - isJoined(one->name);
    return joined ? joined : one->signal != other->signal ? other->signal - one->signal : strcmp(one->name, other->name);
}

static void scrollNetworksTo(int first) {
    int last = foundCount > NETWORK_ROWS ? foundCount - NETWORK_ROWS : 0;
    firstFound = first < 0 ? 0 : first > last ? last : first;
}

// Takes over what the kernel knows. While X51 looks again, the list stays until it is no longer than the new one.
static void updateRadio(void) {
    x51ControlNetwork(X51NetworkGetRadio, (uintptr_t)&radio);
    if (runningTask != TaskLook || (int)radio.foundCount >= foundCount) {
        foundCount = (int)radio.foundCount;
        memcpy(found, radio.found, sizeof found);
    }
    if (foundCount) qsort(found, (size_t)foundCount, sizeof found[0], compareNetworks);
    scrollNetworksTo(firstFound);
    const struct X51RadioFound *chosen = chosenNetwork();
    enum { Nowhere = -1 };
    joinButton->page = chosen && !isJoined(chosen->name) ? tabOf(PageRadio) : Nowhere;
    showButton->page = needsPassword(chosen) ? tabOf(PageRadio) : Nowhere;
    leaveButton->page = radio.name[0] ? tabOf(PageRadio) : Nowhere;
    redrawWindow(window);
}

static void startNextTask(void);

static void hearRadio(int descriptor) {
    int status = 0, count = (int)read(descriptor, radioSaid + radioSaidLength, sizeof radioSaid - 1 - (size_t)radioSaidLength);
    if (count > 0) { radioSaidLength += count; return; }
    watchDescriptor(descriptor, NULL);
    close(descriptor);
    waitpid(radioProcess, &status, 0);
    radioSaid[radioSaidLength] = 0;
    const char *trouble = strstr(radioSaid, "wifi: ");
    if (trouble && nextTask == TaskNone) {
        trouble += 6;
        snprintf(radioTrouble, sizeof radioTrouble, "%s%s%.*s", runningTask == TaskJoin ? joiningName : "", runningTask == TaskJoin ? ": " : "", (int)strcspn(trouble, "\n"), trouble);
    }
    if (runningTask == TaskJoin && status == 0) { setField(&password, ""); showButton->isOn = 0; }
    runningTask = TaskNone;
    startNextTask();
    updateRadio();
}

static void startNextTask(void) {
    static const char *const operations[] = { NULL, "scan", "join", "leave" };
    char typed[X51_LONGEST_RADIO_PASSWORD + 4];
    int input[2], output[2];
    enum RadioTask task = nextTask;
    nextTask = TaskNone;
    if (task == TaskNone) return;
    if (pipe(input) < 0) return;
    if (pipe(output) < 0) { close(input[0]); close(input[1]); return; }
    radioProcess = fork();
    if (radioProcess == 0) {
        dup2(input[0], 0);
        dup2(output[1], 1);
        dup2(output[1], 2);
        close(input[0]); close(input[1]); close(output[0]); close(output[1]);
        setpgid(0, 0);
        signal(SIGPIPE, SIG_DFL);
        execve("/System/Programs/wifi", (char *[]){ "wifi", (char *)operations[task], task == TaskJoin ? joiningName : NULL, NULL }, environ);
        _exit(1);
    }
    close(input[0]);
    close(output[1]);
    if (radioProcess > 0 && task == TaskJoin) {
        int length = snprintf(typed, sizeof typed, "%s\n", needsPassword(chosenNetwork()) ? password.text : "");
        write(input[1], typed, (size_t)length);
        memset(typed, 0, sizeof typed);
    }
    close(input[1]);
    if (radioProcess < 0) { close(output[0]); strcpy(radioTrouble, "There is not enough memory."); return; }
    radioTrouble[0] = 0;
    radioSaidLength = 0;
    runningTask = task;
    radioOutput = output[0];
    watchDescriptor(radioOutput, hearRadio);
}

// One at a time: looking is waited for, but who tries to join may think again.
static void doWithRadio(enum RadioTask task) {
    nextTask = task;
    if (runningTask == TaskNone) startNextTask();
    else if (runningTask == TaskJoin) kill(radioProcess, SIGTERM);
    updateRadio();
}

static void lookAgain(Window *shown, Button *button) { if (runningTask == TaskNone) doWithRadio(TaskLook); }
static void leaveNetwork(Window *shown, Button *button) { doWithRadio(TaskLeave); }
static void showPassword(Window *shown, Button *button) { button->isOn = !button->isOn; }

static void joinNetwork(Window *shown, Button *button) {
    const struct X51RadioFound *chosen = chosenNetwork();
    size_t length = strlen(password.text);
    if (!chosen || isJoined(chosen->name)) return;
    if (needsPassword(chosen) && (length < 8 || length > X51_LONGEST_RADIO_PASSWORD)) { strcpy(radioTrouble, "A password has 8 to 63 letters."); redrawWindow(window); return; }
    strlcpy(joiningName, chosen->name, sizeof joiningName);
    doWithRadio(TaskJoin);
}

static void choose(int index) {
    if (index < 0 || index >= foundCount) return;
    if (strcmp(chosenName, found[index].name) != 0) { setField(&password, ""); showButton->isOn = 0; radioTrouble[0] = 0; }
    strlcpy(chosenName, found[index].name, sizeof chosenName);
    if (index < firstFound) scrollNetworksTo(index);
    if (index >= firstFound + NETWORK_ROWS) scrollNetworksTo(index - NETWORK_ROWS + 1);
    updateRadio();
}

static void chooseNetwork(int x, int y) {
    if (x < MARGIN || x >= WINDOW_WIDTH - MARGIN || y < NETWORKS_TOP || y >= NETWORKS_TOP + NETWORK_ROWS * NETWORK_HEIGHT) return;
    choose(firstFound + (y - NETWORKS_TOP) / NETWORK_HEIGHT);
}

// Whether the key was for this page: the arrows go through the list, and what is typed is the password.
static int useRadioKey(uint32_t usage, uint32_t modifiers) {
    const struct X51RadioFound *chosen = chosenNetwork();
    if (usage == 0x51 || usage == 0x52) { choose(!chosen ? 0 : (int)(chosen - found) + (usage == 0x51 ? 1 : -1)); return 1; }
    if (usage == 0x28 || usage == 0x58) { joinNetwork(window, joinButton); return 1; }
    if (!needsPassword(chosen) || ((usage == 0x4F || usage == 0x50) && !password.text[0])) return 0;
    if (!editField(&password, usage, modifiers)) return 0;
    radioTrouble[0] = 0;
    redrawWindow(window);
    return 1;
}

// The first time the page is seen X51 looks around, unless it is just joining a network.
static void tendRadio(void) {
    if (pageInSight() != PageRadio) return;
    updateRadio();
    if (hasLooked || runningTask != TaskNone || radio.state == X51RadioStarting || (radio.state == X51RadioJoining && !radio.error)) return;
    hasLooked = 1;
    doWithRadio(TaskLook);
}

static void drawSignal(const Surface *surface, int x, int y, int signal) {
    int strength = signal >= -55 ? 4 : signal >= -67 ? 3 : signal >= -78 ? 2 : 1;
    for (int bar = 0; bar < 4; bar++) fill(surface, x + bar * 6, y + 12 - bar * 4, 4, 4 + bar * 4, bar < strength ? COLOR_INK : 0xFF3A4A62)->cornerRadius = 1;
}

static void drawLock(const Surface *surface, int x, int y) {
    drawArc(surface, x + 6, y + 6, 3.5, 3.14159265, 6.2831853, 1.8, COLOR_INK_QUIET);
    fill(surface, x, y + 6, 12, 9, COLOR_INK_QUIET)->cornerRadius = 2;
}

static void drawRadioState(void) {
    char title[96], note[200] = "", text[X51_ADDRESS_TEXT];
    if (runningTask == TaskJoin || nextTask == TaskJoin) {
        snprintf(title, sizeof title, "Joining %s", joiningName);
        strcpy(note, "This can take some seconds.");
    } else switch (radio.state) {
    case X51RadioJoined:
        snprintf(title, sizeof title, "Connected to %s", radio.name);
        if (radio.isRemembered) strcpy(note, "X51 shares this Mac's connection.");
        else if (!network.isRadio) strcpy(note, "The cable is used as long as it is plugged in.");
        else if (network.address) {
            int length = snprintf(note, sizeof note, "Address %s", x51AddressText(network.address, text));
            if (radio.channel) snprintf(note + length, sizeof note - (size_t)length, ", %s GHz, %u Mbit/s", radio.gigahertz == 2 ? "2.4" : "5", (unsigned)radio.megabits);
        }
        else strcpy(note, "Asking for an address");
        break;
    case X51RadioJoining:
        snprintf(title, sizeof title, "Joining %s", radio.name);
        if (radio.error) snprintf(note, sizeof note, "%s. It is tried again.", radio.error == X51ErrorNotFound ? "It is not in reach" : radio.error == X51ErrorAccessDenied ? "The password is not right" : strerror((int)radio.error));
        break;
    case X51RadioFailed:
        strcpy(title, "The Wi-Fi does not work");
        snprintf(note, sizeof note, "%s", strerror((int)radio.error));
        break;
    case X51RadioStarting: strcpy(title, "The Wi-Fi is starting"); break;
    default: strcpy(title, "Not connected");
    }
    if (runningTask == TaskLook && radio.state != X51RadioFailed) strcpy(note, "Looking for networks");
    int room = (leaveButton->page > 0 ? leaveButton : lookButton)->frame.x - MARGIN - 12;
    drawText(&boldFont, &window->surface, MARGIN, 58, fittedText(&boldFont, title, room), COLOR_INK);
    drawText(&smallFont, &window->surface, MARGIN, 82, fittedText(&smallFont, radioTrouble[0] ? radioTrouble : note, room), radioTrouble[0] ? COLOR_ACCENT_WARM : COLOR_INK_QUIET);
}

static void drawRadio(const Surface *surface) {
    int width = WINDOW_WIDTH - 2 * MARGIN, height = NETWORK_ROWS * NETWORK_HEIGHT;
    drawRadioState();
    fill(surface, MARGIN - 1, NETWORKS_TOP - 1, width + 2, height + 2, COLOR_EDGE)->cornerRadius = 7;
    fill(surface, MARGIN, NETWORKS_TOP, width, height, 0xFF121A26)->cornerRadius = 6;
    for (int row = 0; row < NETWORK_ROWS && firstFound + row < foundCount; row++) {
        const struct X51RadioFound *shown = &found[firstFound + row];
        int top = NETWORKS_TOP + row * NETWORK_HEIGHT, middle = top + (NETWORK_HEIGHT - smallFont.cellHeight) / 2, right = MARGIN + width;
        if (strcmp(shown->name, chosenName) == 0) fill(surface, MARGIN + 2, top + 2, width - 4, NETWORK_HEIGHT - 4, 0xFF2F5F96)->cornerRadius = 5;
        if (isJoined(shown->name)) {
            drawLine(surface, MARGIN + 12, top + 15, MARGIN + 16, top + 19, 2, COLOR_ACCENT_WARM);
            drawLine(surface, MARGIN + 16, top + 19, MARGIN + 24, top + 10, 2, COLOR_ACCENT_WARM);
        }
        drawText(&smallFont, surface, MARGIN + 34, middle, fittedText(&smallFont, shown->name, width - 130), COLOR_INK);
        if (shown->isSecret) drawLock(surface, right - 74, top + 7);
        drawSignal(surface, right - 44, top + 7, shown->signal);
    }
    if (!foundCount) drawText(&smallFont, surface, MARGIN + 34, NETWORKS_TOP + 7, runningTask == TaskLook || !hasLooked ? "Looking for networks" : "No network is in reach.", COLOR_INK_QUIET);
    if (foundCount > NETWORK_ROWS) {
        int length = height * NETWORK_ROWS / foundCount;
        fill(surface, MARGIN + width - 7, NETWORKS_TOP + 3 + (height - 6 - length) * firstFound / (foundCount - NETWORK_ROWS), 4, length, 0xFF53647F)->cornerRadius = 2;
    }

    const struct X51RadioFound *chosen = chosenNetwork();
    if (needsPassword(chosen)) {
        TextField field = shownPassword();
        drawHeading(PASSWORD_TOP + 5, "Password");
        drawField(surface, passwordFrame(), &field, window->isFocused, 0);
    } else drawNote(PASSWORD_TOP + 5, !chosen ? "Choose a network to join it." : isJoined(chosen->name) ? "This is the network X51 is in." : "An open network: others can listen in.");
}

// MARK: - Bluetooth
//
// The program `bluetooth` does what takes time, and keeps the keys of what is paired; what goes wrong it tells in a pipe.

enum BluetoothTask { BluetoothRests, BluetoothLooks, BluetoothPairs, BluetoothForgets };
static struct X51Bluetooth bluetooth;
static struct X51BluetoothDevice devices[X51_BLUETOOTH_LIMIT];  // those that are connected, then the others that are paired, then new ones
static int deviceCount, firstDevice, hasChosenDevice, hasLookedForDevices;
static uint8_t chosenDevice[6];
static struct X51BluetoothDevice taskDevice;                    // which is paired with or forgotten
static enum BluetoothTask runningBluetoothTask, nextBluetoothTask;
static int bluetoothProcess, bluetoothSaidLength;
static char bluetoothSaid[256], bluetoothTrouble[160];          // trouble: what went wrong the last time
static Button *lookForDevicesButton, *pairButton, *forgetButton, *stopButton;

static const struct X51BluetoothDevice *findChosenDevice(void) {
    for (int index = 0; hasChosenDevice && index < deviceCount; index++) if (memcmp(devices[index].address, chosenDevice, 6) == 0) return &devices[index];
    return NULL;
}
static int isPairing(void) { return bluetooth.isPairing || runningBluetoothTask == BluetoothPairs || nextBluetoothTask == BluetoothPairs; }

static int compareDevices(const void *left, const void *right) {
    const struct X51BluetoothDevice *one = left, *other = right;
    int rank = (other->isConnected ? 2 : other->isPaired) - (one->isConnected ? 2 : one->isPaired), order = strcmp(one->name, other->name);
    return rank ? rank : order ? order : memcmp(one->address, other->address, 6);
}

static void scrollDevicesTo(int first) {
    int last = deviceCount > NETWORK_ROWS ? deviceCount - NETWORK_ROWS : 0;
    firstDevice = first < 0 ? 0 : first > last ? last : first;
}

// As with the networks, the list stays while X51 looks again, until it is no longer than the new one.
static void updateBluetooth(void) {
    x51ControlNetwork(X51BluetoothGet, (uintptr_t)&bluetooth);
    if (runningBluetoothTask != BluetoothLooks || (int)bluetooth.deviceCount >= deviceCount) {
        deviceCount = (int)bluetooth.deviceCount;
        memcpy(devices, bluetooth.devices, sizeof devices);
    }
    if (deviceCount) qsort(devices, (size_t)deviceCount, sizeof devices[0], compareDevices);
    scrollDevicesTo(firstDevice);
    const struct X51BluetoothDevice *chosen = findChosenDevice();
    enum { Nowhere = -1 };
    int page = tabOf(PageBluetooth), isBusy = isPairing();
    pairButton->page = !isBusy && chosen && !chosen->isPaired ? page : Nowhere;
    forgetButton->page = !isBusy && chosen && chosen->isPaired ? page : Nowhere;
    stopButton->page = runningBluetoothTask == BluetoothPairs || nextBluetoothTask == BluetoothPairs ? page : Nowhere;
    redrawWindow(window);
}

static void startNextBluetoothTask(void);

static void hearBluetooth(int descriptor) {
    char part[128];
    int status = 0, count = (int)read(descriptor, part, sizeof part), room = (int)sizeof bluetoothSaid - 1 - bluetoothSaidLength;
    if (count > 0) {            // a long list is no trouble, and need not be kept
        if (count > room) count = room;
        memcpy(bluetoothSaid + bluetoothSaidLength, part, (size_t)count);
        bluetoothSaidLength += count;
        return;
    }
    watchDescriptor(descriptor, NULL);
    close(descriptor);
    waitpid(bluetoothProcess, &status, 0);
    bluetoothSaid[bluetoothSaidLength] = 0;
    const char *trouble = strstr(bluetoothSaid, "bluetooth: ");
    if (trouble && nextBluetoothTask == BluetoothRests) {
        int isAboutDevice = runningBluetoothTask != BluetoothLooks;
        trouble += 11;
        snprintf(bluetoothTrouble, sizeof bluetoothTrouble, "%s%s%.*s", isAboutDevice ? taskDevice.name : "", isAboutDevice ? ": " : "", (int)strcspn(trouble, "\n"), trouble);
    }
    runningBluetoothTask = BluetoothRests;
    startNextBluetoothTask();
    updateBluetooth();
}

static void startNextBluetoothTask(void) {
    static const char *const operations[] = { NULL, "scan", "pair", "forget" };
    char address[18];
    int output[2];
    enum BluetoothTask task = nextBluetoothTask;
    nextBluetoothTask = BluetoothRests;
    if (task == BluetoothRests || pipe(output) < 0) return;
    snprintf(address, sizeof address, "%02x:%02x:%02x:%02x:%02x:%02x", taskDevice.address[0], taskDevice.address[1], taskDevice.address[2], taskDevice.address[3], taskDevice.address[4], taskDevice.address[5]);
    bluetoothProcess = fork();
    if (bluetoothProcess == 0) {
        dup2(output[1], 1);
        dup2(output[1], 2);
        close(output[0]); close(output[1]);
        setpgid(0, 0);
        signal(SIGPIPE, SIG_DFL);
        execve("/System/Programs/bluetooth", (char *[]){ "bluetooth", (char *)operations[task], task == BluetoothLooks ? NULL : address, NULL }, environ);
        _exit(1);
    }
    close(output[1]);
    if (bluetoothProcess < 0) { close(output[0]); strcpy(bluetoothTrouble, "There is not enough memory."); return; }
    bluetoothTrouble[0] = 0;
    bluetoothSaidLength = 0;
    runningBluetoothTask = task;
    watchDescriptor(output[0], hearBluetooth);
}

// One at a time. What is asked for while X51 looks around is done after that.
static void doWithBluetooth(enum BluetoothTask task) {
    nextBluetoothTask = task;
    if (runningBluetoothTask == BluetoothRests) startNextBluetoothTask();
    updateBluetooth();
}

static void lookForDevices(Window *shown, Button *button) { if (runningBluetoothTask == BluetoothRests && !isPairing()) doWithBluetooth(BluetoothLooks); }
static void pairDevice(Window *shown, Button *button) {
    const struct X51BluetoothDevice *chosen = findChosenDevice();
    if (!chosen || chosen->isPaired || isPairing() || runningBluetoothTask == BluetoothForgets) return;
    taskDevice = *chosen;
    doWithBluetooth(BluetoothPairs);
}
static void forgetDevice(Window *shown, Button *button) {
    const struct X51BluetoothDevice *chosen = findChosenDevice();
    if (!chosen || !chosen->isPaired || isPairing() || runningBluetoothTask == BluetoothForgets) return;
    taskDevice = *chosen;
    doWithBluetooth(BluetoothForgets);
}
// The program only waits for the pairing. To forget the device ends it.
static void stopPairing(Window *shown, Button *button) {
    if (runningBluetoothTask == BluetoothPairs) {
        nextBluetoothTask = BluetoothForgets;
        kill(bluetoothProcess, SIGTERM);
    } else if (nextBluetoothTask == BluetoothPairs) nextBluetoothTask = BluetoothRests;
    updateBluetooth();
}

static void chooseDevice(int index) {
    if (index < 0 || index >= deviceCount) return;
    hasChosenDevice = 1;
    memcpy(chosenDevice, devices[index].address, 6);
    if (!isPairing()) bluetoothTrouble[0] = 0;
    if (index < firstDevice) scrollDevicesTo(index);
    if (index >= firstDevice + NETWORK_ROWS) scrollDevicesTo(index - NETWORK_ROWS + 1);
    updateBluetooth();
}

static void clickDevice(int x, int y) {
    if (x < MARGIN || x >= WINDOW_WIDTH - MARGIN || y < NETWORKS_TOP || y >= NETWORKS_TOP + NETWORK_ROWS * NETWORK_HEIGHT) return;
    chooseDevice(firstDevice + (y - NETWORKS_TOP) / NETWORK_HEIGHT);
}

// Whether the key was for this page.
static int useBluetoothKey(uint32_t usage) {
    const struct X51BluetoothDevice *chosen = findChosenDevice();
    if (usage == 0x51 || usage == 0x52) { chooseDevice(!chosen ? 0 : (int)(chosen - devices) + (usage == 0x51 ? 1 : -1)); return 1; }
    if (usage == 0x28 || usage == 0x58) { pairDevice(window, pairButton); return 1; }
    return 0;
}

// The first time the page is seen X51 looks around.
static void tendBluetooth(void) {
    if (pageInSight() != PageBluetooth) return;
    updateBluetooth();
    if (hasLookedForDevices || runningBluetoothTask != BluetoothRests || isPairing()) return;
    hasLookedForDevices = 1;
    doWithBluetooth(BluetoothLooks);
}

static void drawBluetoothState(void) {
    char title[128], note[200] = "";
    int connected = 0, isOwn = runningBluetoothTask == BluetoothPairs || nextBluetoothTask == BluetoothPairs;
    for (int index = 0; index < deviceCount; index++) connected += devices[index].isConnected != 0;
    if (bluetooth.isPairing && bluetooth.codeDigits) {
        snprintf(title, sizeof title, "Type %0*u on %s", (int)bluetooth.codeDigits, (unsigned)bluetooth.code, isOwn ? taskDevice.name : "the keyboard");
        strcpy(note, "And then Return, on that keyboard.");
    } else if (isPairing()) {
        snprintf(title, sizeof title, "Pairing with %s", isOwn ? taskDevice.name : "a device");
        strcpy(note, nextBluetoothTask == BluetoothPairs ? "As soon as X51 has looked around." : "This can take some seconds.");
    } else if (bluetooth.state == X51RadioFailed) {
        strcpy(title, "Bluetooth does not work");
        snprintf(note, sizeof note, "%s", strerror((int)bluetooth.error));
    } else {
        if (bluetooth.state == X51RadioStarting) strcpy(title, "Bluetooth is starting");
        else if (connected) snprintf(title, sizeof title, "%d connected", connected);
        else strcpy(title, "Nothing is connected");
        strcpy(note, runningBluetoothTask == BluetoothLooks ? "Looking for keyboards and mice" : "Something new is found after it is switched off and on again.");
    }
    int room = lookForDevicesButton->frame.x - MARGIN - 12;
    drawText(&boldFont, &window->surface, MARGIN, 58, fittedText(&boldFont, title, room), COLOR_INK);
    drawText(&smallFont, &window->surface, MARGIN, 82, fittedText(&smallFont, bluetoothTrouble[0] ? bluetoothTrouble : note, room), bluetoothTrouble[0] ? COLOR_ACCENT_WARM : COLOR_INK_QUIET);
}

static void drawBluetooth(const Surface *surface) {
    int width = WINDOW_WIDTH - 2 * MARGIN, height = NETWORK_ROWS * NETWORK_HEIGHT;
    drawBluetoothState();
    fill(surface, MARGIN - 1, NETWORKS_TOP - 1, width + 2, height + 2, COLOR_EDGE)->cornerRadius = 7;
    fill(surface, MARGIN, NETWORKS_TOP, width, height, 0xFF121A26)->cornerRadius = 6;
    for (int row = 0; row < NETWORK_ROWS && firstDevice + row < deviceCount; row++) {
        const struct X51BluetoothDevice *shown = &devices[firstDevice + row];
        const char *state = shown->isConnected ? "Connected" : shown->isPaired ? "Not connected" : "New";
        int top = NETWORKS_TOP + row * NETWORK_HEIGHT, middle = top + (NETWORK_HEIGHT - smallFont.cellHeight) / 2;
        if (hasChosenDevice && memcmp(shown->address, chosenDevice, 6) == 0) fill(surface, MARGIN + 2, top + 2, width - 4, NETWORK_HEIGHT - 4, 0xFF2F5F96)->cornerRadius = 5;
        if (shown->isConnected) {
            drawLine(surface, MARGIN + 12, top + 15, MARGIN + 16, top + 19, 2, COLOR_ACCENT_WARM);
            drawLine(surface, MARGIN + 16, top + 19, MARGIN + 24, top + 10, 2, COLOR_ACCENT_WARM);
        }
        drawText(&smallFont, surface, MARGIN + 34, middle, fittedText(&smallFont, shown->name, width - 290), COLOR_INK);
        drawText(&smallFont, surface, MARGIN + width - 236, middle, shown->kind == X51BluetoothKeyboard ? "Keyboard" : "Mouse", COLOR_INK_QUIET);
        drawText(&smallFont, surface, MARGIN + width - 20 - textWidth(&smallFont, state), middle, state, COLOR_INK_QUIET);
    }
    if (!deviceCount) drawText(&smallFont, surface, MARGIN + 34, NETWORKS_TOP + 7, runningBluetoothTask == BluetoothLooks || !hasLookedForDevices ? "Looking for keyboards and mice" : "No keyboard or mouse is in reach.", COLOR_INK_QUIET);
    if (deviceCount > NETWORK_ROWS) {
        int length = height * NETWORK_ROWS / deviceCount;
        fill(surface, MARGIN + width - 7, NETWORKS_TOP + 3 + (height - 6 - length) * firstDevice / (deviceCount - NETWORK_ROWS), 4, length, 0xFF53647F)->cornerRadius = 2;
    }
    const struct X51BluetoothDevice *chosen = findChosenDevice();
    drawNote(PASSWORD_TOP + 5, isPairing() ? "Keep it near until it is paired." : !chosen ? "Choose a keyboard or a mouse to pair with it." : chosen->isPaired ? "It connects by itself when it is used." : "New: it has to be paired once.");
}

// MARK: - The time. The program timekeeper sets the clock by a time server, and to the zone that is chosen here.

#define SEARCH_LEFT 92

static char *zoneText;                  // /System/TimeZones, cut into names and rules
static struct { const char *name, *rule; } *zones;
static int *foundZones;                 // those with what was typed in their names
static int zoneCount, foundZoneCount, firstZone;
static char chosenZone[X51_LONGEST_TIME_ZONE], zoneTrouble[96];
static TextField search;

static Rectangle searchFrame(void) { return (Rectangle){ SEARCH_LEFT, PASSWORD_TOP, WINDOW_WIDTH - MARGIN - SEARCH_LEFT, 28 }; }

// As people write it: New York for New_York.
static const char *shownZone(const char *name) {
    static char text[X51_LONGEST_TIME_ZONE];
    strlcpy(text, name, sizeof text);
    for (char *letter = text; *letter; letter++) if (*letter == '_') *letter = ' ';
    return text;
}

static void readZones(void) {
    struct X51FileInformation information;
    if (x51FileInformation("/System/TimeZones", &information, 1) < 0) return;
    FILE *file = fopen("/System/TimeZones", "r");
    if (!file) return;
    zoneText = malloc(information.size + 1);
    size_t length = zoneText ? fread(zoneText, 1, information.size, file) : 0;
    fclose(file);
    if (!length) return;
    zoneText[length] = 0;
    int lines = 0;
    for (const char *letter = zoneText; *letter; letter++) lines += *letter == '\n';
    zones = malloc((size_t)lines * sizeof *zones);
    foundZones = malloc((size_t)lines * sizeof *foundZones);
    if (!zones || !foundZones) return;
    for (char *line = zoneText, *end; zoneCount < lines && (end = strchr(line, '\n')); line = end + 1) {
        *end = 0;
        char *space = strchr(line, ' ');
        if (!space) continue;
        *space = 0;
        zones[zoneCount].name = line;
        zones[zoneCount++].rule = space + 1;
    }
}

static void scrollZonesTo(int first) {
    int last = foundZoneCount > NETWORK_ROWS ? foundZoneCount - NETWORK_ROWS : 0;
    firstZone = first < 0 ? 0 : first > last ? last : first;
}

// How well the name fits what was typed: 2 if a word in it begins so, 1 if it is anywhere else.
static int fitOf(const char *name) {
    size_t length = strlen(search.text);
    int fit = 0;
    for (const char *letter = name; *letter; letter++) {
        if (strncasecmp(letter, search.text, length) != 0) continue;
        if (letter == name || letter[-1] == '/' || letter[-1] == ' ') return 2;
        fit = 1;
    }
    return fit;
}

static void findZones(void) {
    foundZoneCount = 0;
    for (int fit = 2; fit; fit--) for (int index = 0; index < zoneCount; index++) if (fitOf(shownZone(zones[index].name)) == fit) foundZones[foundZoneCount++] = index;
    scrollZonesTo(0);
}

static void showChosenZone(void) {
    for (int row = 0; row < foundZoneCount; row++) if (strcmp(zones[foundZones[row]].name, chosenZone) == 0) scrollZonesTo(row - NETWORK_ROWS / 2 + 1);
}

static void chooseZone(int row) {
    if (row < 0 || row >= foundZoneCount) return;
    const char *name = zones[foundZones[row]].name;
    int status = 1, process = fork();
    if (process == 0) {
        execve("/System/Programs/timekeeper", (char *[]){ "timekeeper", "zone", (char *)name, NULL }, environ);
        _exit(1);
    }
    if (process > 0) waitpid(process, &status, 0);
    strcpy(zoneTrouble, status ? "The time zone could not be changed." : "");
    x51ReadTimeZone(chosenZone, sizeof chosenZone);
    redrawWindow(window);
}

static void clickZone(int x, int y) {
    Rectangle frame = searchFrame();
    if (!isEmpty(intersection(frame, (Rectangle){ x, y, 1, 1 }))) { clickField(&search, frame, x); redrawWindow(window); return; }
    if (x < MARGIN || x >= WINDOW_WIDTH - MARGIN || y < NETWORKS_TOP || y >= NETWORKS_TOP + NETWORK_ROWS * NETWORK_HEIGHT) return;
    chooseZone(firstZone + (y - NETWORKS_TOP) / NETWORK_HEIGHT);
}

// Whether the key was for this page: the arrows go through the list, what is typed is looked for, and Return takes the first of what was found.
static int useTimeKey(uint32_t usage, uint32_t modifiers) {
    if (usage == 0x51 || usage == 0x52) { scrollZonesTo(firstZone + (usage == 0x51 ? 1 : -1)); redrawWindow(window); return 1; }
    if (usage == 0x28 || usage == 0x58) { if (search.text[0]) chooseZone(0); return 1; }
    if ((usage == 0x4F || usage == 0x50) && !search.text[0]) return 0;
    if (!editField(&search, usage, modifiers)) return 0;
    findZones();
    if (!search.text[0]) showChosenZone();
    redrawWindow(window);
    return 1;
}

static void tendTime(void) { if (pageInSight() == PageTime) redrawWindow(window); }

static void drawTime(const Surface *surface) {
    char text[200] = "No time server has answered yet.", server[160];
    int width = WINDOW_WIDTH - 2 * MARGIN, height = NETWORK_ROWS * NETWORK_HEIGHT;
    time_t now = time(NULL);
    uint32_t universal = (uint32_t)now - (uint32_t)network.clockOffset;
    FILE *file = fopen(X51_TIME_SERVER_FILE, "r");
    char *space = file && fgets(server, sizeof server, file) ? strchr(server, ' ') : NULL;
    if (file) fclose(file);
    if (space) {
        time_t moment = (time_t)strtoul(space + 1, NULL, 10);
        char time[8], rule[96];
        if (x51TimeZoneRule(chosenZone, rule, sizeof rule) == 0) moment += x51ZoneOffset(rule, (uint32_t)moment);
        *space = 0;
        strftime(time, sizeof time, "%H:%M", localtime(&moment));
        snprintf(text, sizeof text, "Set by %s at %s.", server, time);
    }
    drawText(&smallFont, surface, MARGIN, 82, fittedText(&smallFont, zoneTrouble[0] ? zoneTrouble : text, width), zoneTrouble[0] ? COLOR_ACCENT_WARM : COLOR_INK_QUIET);
    strftime(text, sizeof text, "%A, %B %d, %Y  %H:%M:%S", localtime(&now));
    drawText(&boldFont, surface, MARGIN, 58, text, COLOR_INK);

    fill(surface, MARGIN - 1, NETWORKS_TOP - 1, width + 2, height + 2, COLOR_EDGE)->cornerRadius = 7;
    fill(surface, MARGIN, NETWORKS_TOP, width, height, 0xFF121A26)->cornerRadius = 6;
    for (int row = 0; row < NETWORK_ROWS && firstZone + row < foundZoneCount; row++) {
        int zone = foundZones[firstZone + row], top = NETWORKS_TOP + row * NETWORK_HEIGHT, middle = top + (NETWORK_HEIGHT - smallFont.cellHeight) / 2;
        int minutes = x51ZoneOffset(zones[zone].rule, universal) / 60, distance = minutes < 0 ? -minutes : minutes;
        if (strcmp(zones[zone].name, chosenZone) == 0) fill(surface, MARGIN + 2, top + 2, width - 4, NETWORK_HEIGHT - 4, 0xFF2F5F96)->cornerRadius = 5;
        drawText(&smallFont, surface, MARGIN + 14, middle, fittedText(&smallFont, shownZone(zones[zone].name), width - 130), COLOR_INK);
        snprintf(text, sizeof text, "UTC%c%02d:%02d", minutes < 0 ? '-' : '+', distance / 60, distance % 60);
        drawText(&smallFont, surface, MARGIN + width - 20 - textWidth(&smallFont, text), middle, text, COLOR_INK_QUIET);
    }
    if (!foundZoneCount) drawText(&smallFont, surface, MARGIN + 14, NETWORKS_TOP + 7, "No time zone has that in its name.", COLOR_INK_QUIET);
    if (foundZoneCount > NETWORK_ROWS) {
        int length = height * NETWORK_ROWS / foundZoneCount;
        if (length < 20) length = 20;
        fill(surface, MARGIN + width - 7, NETWORKS_TOP + 3 + (height - 6 - length) * firstZone / (foundZoneCount - NETWORK_ROWS), 4, length, 0xFF53647F)->cornerRadius = 2;
    }
    drawHeading(PASSWORD_TOP + 5, "Search");
    drawField(surface, searchFrame(), &search, window->isFocused, 0);
}

// MARK: - Showing what is set

static int isStarted(const char *name) {
    const char *names = systemSettings.startPrograms;
    size_t length = strlen(name);
    for (; *names; names += strcspn(names, " "), names += strspn(names, " ")) if (strncmp(names, name, length) == 0 && (names[length] == ' ' || !names[length])) return 1;
    return 0;
}

// The setting says at which side the Thunderbolt display is. Here the second one is whichever is not the main one: if that is
// the HDMI display, it is at the other side. The same both ways.
static int sideOfSecond(int displays) {
    if (!systemSettings.mainDisplay || displays == DisplaysMirrored) return displays;
    return displays == DisplaysSecondAtLeft ? DisplaysSecondAtRight : DisplaysSecondAtLeft;
}

static int hasOwnSizes(void) { return hasSecond && systemSettings.displays != DisplaysMirrored; }
static int displayInSight(void) { return hasOwnSizes() ? lookedAt : 0; }

static void showSettings(void) {
    for (int index = 0; index < 3; index++) snapButtons[index]->isOn = systemSettings.snapReach == snapReaches[index];
    for (int index = 0; index < 3; index++) orderButtons[index]->isOn = systemSettings.dockOrder == index;
    for (int index = 0; index < 4; index++) edgeButtons[index]->isOn = systemSettings.dockEdge == index;
    for (int index = 0; index < 4; index++) fileEdgeButtons[index]->isOn = systemSettings.fileDockEdge == index;
    for (int index = 0; index < 4; index++) nameButtons[index]->isOn = systemSettings.iconTextSize == nameButtons[index]->tag;
    for (int index = 0; index < 4; index++) widthButtons[index]->isOn = systemSettings.iconNameWidth == index;
    largeText->isOn = systemSettings.hasLargeText;
    movement->isOn = systemSettings.hasMovement;
    remembering->isOn = systemSettings.remembersDesktop;
    for (int index = 0; index < BEEP_COUNT; index++) beepButtons[index]->isOn = systemSettings.beep == index;
    for (int index = 0; index < SOUND_KIND_COUNT; index++) soundSwitches[index]->isOn = *soundKinds[index].isOn;
    int output = soundOutputs >> systemSettings.soundOutput & 1 ? systemSettings.soundOutput : SoundAtComputer;     // one that is gone has the computer in its place
    for (int index = 0; index < SOUND_OUTPUT_COUNT; index++) placeButtons[index]->isOn = output == soundPlaces[index].output;
    if (!isSettingVolume) shownVolume = systemSettings.volume;
    for (uint32_t index = 0; index < sizes.count; index++) sizeButtons[index]->isOn = isSameSize(listedSize((int)index), shownSizes[displayInSight()]);
    for (int index = 0; index < 2; index++) { displayButtons[index]->isOn = index == lookedAt; displayButtons[index]->page = hasOwnSizes() ? tabOf(PageScreen) : -1; }
    for (int index = 0; index < 3; index++) secondButtons[index]->isOn = sideOfSecond(systemSettings.displays) == secondButtons[index]->tag;
    for (int index = 0; index < 2; index++) mainButtons[index]->isOn = systemSettings.mainDisplay == index;
    for (int index = 0; index < startCount; index++) startSwitches[index]->isOn = isStarted(startSwitches[index]->label);
    redrawWindow(window);
}

static Rectangle swatchFrame(int index) {
    return (Rectangle){ MARGIN + index % 3 * COLUMN_SPACING, SWATCH_TOP + index / 3 * SWATCH_SPACING, COLUMN_WIDTH, SWATCH_HEIGHT };
}

static void drawLook(const Surface *surface) {
    drawHeading(HEADING_TOP, "Backdrop");
    drawHeading(343, "File names");
    drawHeading(377, "Their width");
    for (int index = 0; index < BACKDROP_COUNT; index++) {
        Rectangle frame = swatchFrame(index);
        int isChosen = index == systemSettings.backdrop;
        fill(surface, frame.x - 3, frame.y - 3, frame.width + 6, frame.height + 6, isChosen ? COLOR_ACCENT_WARM : COLOR_EDGE)->cornerRadius = 11;
        placeSurface(X51DrawBlend, &swatches[index], surface, frame.x, frame.y)->cornerRadius = 8;
        const char *name = backdropName(index);
        drawText(&smallFont, surface, frame.x + (frame.width - textWidth(&smallFont, name)) / 2, frame.y + frame.height + 6, name, isChosen ? COLOR_INK : COLOR_INK_QUIET);
    }
}

static void drawFact(int row, const char *label, const char *value) {
    int y = HEADING_TOP + 6 + row * 34;
    if (row) fill(&window->surface, MARGIN, y - 9, WINDOW_WIDTH - 2 * MARGIN - (row == 1 && pageInSight() == PageAbout ? 76 : 0), 1, COLOR_PAPER_RAISED);
    drawText(&boldFont, &window->surface, MARGIN, y, label, COLOR_INK);
    drawText(&smallFont, &window->surface, 150, y, value, COLOR_INK_QUIET);
}

static void drawAbout(void) {
    char text[96];
    uint32_t blocksPerMegabyte = volume.blockSize ? 1048576 / volume.blockSize : 1;
    snprintf(text, sizeof text, "%s %s", machine.systemName, machine.release);
    drawFact(0, "System", text);
    if (emblem.memory) placeSurface(X51DrawBlend, &emblem, &window->surface, WINDOW_WIDTH - MARGIN - 64, HEADING_TOP - 3);     // beside the first two
    drawFact(1, "Computer", machine.machine);
    if (machine.processorMegahertz >= 1000) snprintf(text, sizeof text, "%u.%02u GHz", machine.processorMegahertz / 1000, machine.processorMegahertz % 1000 / 10);
    else if (machine.processorMegahertz) snprintf(text, sizeof text, "%u MHz", machine.processorMegahertz);
    else strcpy(text, "Not known");
    drawFact(2, "Speed", text);
    snprintf(text, sizeof text, "%d", x51ProcessorCount());       // those that run programs
    drawFact(3, "Cores", text);
    snprintf(text, sizeof text, "%u of %u MB free", (unsigned)(machine.freeMemoryBytes >> 20), (unsigned)(machine.memoryBytes >> 20));
    drawFact(4, "Memory", text);
    int row = 5;
    if (machine.videoBytes) {      // pictures have a memory of their own
        snprintf(text, sizeof text, "%u of %u MB free", machine.freeVideoBytes >> 20, machine.videoBytes >> 20);
        drawFact(row++, "Video", text);
    }
    drawFact(row++, "Volume", volume.volumeName);
    snprintf(text, sizeof text, "%u of %u MB free", volume.freeBlockCount / blocksPerMegabyte, volume.blockCount / blocksPerMegabyte);
    drawFact(row++, "Space", text);
    snprintf(text, sizeof text, "%u of 10 kept", volume.layerCount);
    drawFact(row, "Layers", text);
}

static void drawAddress(int row, const char *label, uint32_t address) {
    char text[X51_ADDRESS_TEXT];
    drawFact(row, label, address ? x51AddressText(address, text) : "None");
}

static void drawNetwork(void) {
    char text[96];
    const uint8_t *hardware = network.hardwareAddress;
    if (!network.isPresent) { drawFact(0, "Ethernet", "There is no network cable."); return; }
    drawFact(0, network.isRadio ? "Wi-Fi" : "Ethernet", network.isUnplugged ? "No cable is plugged in" : network.state == X51NetworkReady ? "Connected" : "Asking for an address");
    drawAddress(1, "Address", network.address);
    drawAddress(2, "Mask", network.mask);
    drawAddress(3, "Router", network.router);
    drawAddress(4, "Name server", network.nameServer);
    if (network.leaseSeconds) snprintf(text, sizeof text, "By DHCP, good for %u:%02u hours", network.leaseSeconds / 3600, network.leaseSeconds / 60 % 60);
    else strcpy(text, network.address ? "By DHCP" : "None");
    drawFact(5, "Given", text);
    snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", hardware[0], hardware[1], hardware[2], hardware[3], hardware[4], hardware[5]);
    drawFact(6, "Hardware", text);
    snprintf(text, sizeof text, "%u received, %u sent", network.framesReceived, network.framesSent);
    drawFact(7, "Frames", text);
}

// From 0 to 100.
static void drawSlider(const Surface *surface, int top, int value, int isHeld, const char *none) {
    char text[16];
    int middle = top + 14, knob = CHOICES_LEFT + value * SLIDER_WIDTH / 100;
    fill(surface, CHOICES_LEFT - 4, middle - 4, SLIDER_WIDTH + 8, 8, COLOR_EDGE)->cornerRadius = 4;
    fill(surface, CHOICES_LEFT - 3, middle - 3, knob - CHOICES_LEFT + 6, 6, COLOR_SLATE_BLUE)->cornerRadius = 3;
    fill(surface, knob - 10, middle - 10, 20, 20, COLOR_EDGE)->cornerRadius = 10;
    drawGradient(surface, knob - 9, middle - 9, 18, 18, 0xFFFFFFFF, isHeld ? 0xFFFFFFFF : 0xFFC3CEDC)->cornerRadius = 9;
    if (value) snprintf(text, sizeof text, "%d%%", value); else strlcpy(text, none, sizeof text);
    drawText(&smallFont, surface, CHOICES_LEFT + SLIDER_WIDTH + 22, middle - smallFont.cellHeight / 2, text, COLOR_INK_QUIET);
}
static int isOnSlider(int top, int x, int y) { return y >= top && y < top + 28 && x >= CHOICES_LEFT - 12 && x <= CHOICES_LEFT + SLIDER_WIDTH + 12; }
static int sliderValue(int x) {
    int value = ((x - CHOICES_LEFT) * 100 + SLIDER_WIDTH / 2) / SLIDER_WIDTH;
    return x < CHOICES_LEFT ? 0 : value > 100 ? 100 : value;
}

static void drawSound(const Surface *surface) {
    drawHeading(66, "Volume");
    drawSlider(surface, VOLUME_TOP, shownVolume, isSettingVolume, "Off");
    drawHeading(BEEP_TOP - 26, "Beep");
    drawHeading(SOUNDS_TOP - 26, "Sounds");
    if (soundOutputs) drawHeading(OUTPUT_TOP + 6, "Play through");
}

static void drawSettings(Window *shown) {
    static const char *const orderNotes[] = { "What you use most comes first.", "From A to Z.", "Drag the icons in the dock to where you want them." };
    fill(&shown->surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    switch (pageInSight()) {
    case PageLook: drawLook(&shown->surface); break;
    case PageWindows:
        drawHeading(66, "Windows snap");
        drawNote(94, "From how far a window jumps to an edge.");
        drawHeading(146, "Dock order by");
        drawNote(174, orderNotes[systemSettings.dockOrder]);
        drawNote(254, "Off, everything is in its place at once.");
        drawHeading(EDGE_TOP + 6, "Dock at the");
        drawHeading(FILE_EDGE_TOP + 6, "File dock at the");
        drawHeading(OPACITY_TOP + 6, "Dock opacity");
        drawSlider(&shown->surface, OPACITY_TOP, systemSettings.dockOpacity, isSettingOpacity, "Clear");
        drawNote(OPACITY_TOP + 32, "Their icons always stay solid.");
        break;
    case PageSound: drawSound(&shown->surface); break;
    case PageScreen:
        drawHeading(HEADING_TOP, !hasOwnSizes() ? "Screen size" : lookedAt ? "Screen size of the Thunderbolt display" : "Screen size of the HDMI display");
        drawNote(NOTE_TOP, hasFineSizes() ? "HiDPI has the same room, and draws everything with twice the detail." : "You are asked to keep it, or it goes back.");
        if (!hasSecond) break;
        drawHeading(SECOND_TOP + 6, "Second display");
        drawHeading(SECOND_TOP + 42, "Main display");
        if (shownBrightness < 0) break;
        drawHeading(BRIGHTNESS_TOP + 6, "Brightness");
        drawSlider(&shown->surface, BRIGHTNESS_TOP, shownBrightness, isSettingBrightness, "Darkest");
        break;
    case PageNetwork: drawNetwork(); break;
    case PageRadio: drawRadio(&shown->surface); break;
    case PageBluetooth: drawBluetooth(&shown->surface); break;
    case PageTime: drawTime(&shown->surface); break;
    case PageStartup:
        drawHeading(HEADING_TOP, "Start with the desktop");
        drawNote(NOTE_TOP, "These open by themselves when X51 starts.");
        drawNote(REMEMBER_TOP + 34, "The windows you left open come back as they were,");
        drawNote(REMEMBER_TOP + 52, "instead of the programs above.");
        break;
    default: drawAbout();
    }
}

// MARK: - Changing it

static void scrollLists(Window *shown, int lines) {
    if (pageInSight() == PageRadio) scrollNetworksTo(firstFound + lines);
    else if (pageInSight() == PageBluetooth) scrollDevicesTo(firstDevice + lines);
    else if (pageInSight() == PageTime) scrollZonesTo(firstZone + lines);
    else return;
    redrawWindow(shown);
}

static void chooseBackdrop(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    if (kind != WindowButtonDown || button != 0 || pageInSight() != PageLook) return;
    for (int index = 0; index < BACKDROP_COUNT; index++) {
        if (!isEmpty(intersection(swatchFrame(index), (Rectangle){ x, y, 1, 1 }))) changeNumber("backdrop", index);
    }
}

// The volume follows the held pointer, and is set and heard when that lets go.
static void followPointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    chooseBackdrop(shown, kind, x, y, button);
    if (kind == WindowButtonDown && button == 0 && pageInSight() == PageRadio) {
        Rectangle frame = passwordFrame();
        if (needsPassword(chosenNetwork()) && !isEmpty(intersection(frame, (Rectangle){ x, y, 1, 1 }))) {
            TextField field = shownPassword();
            clickField(&field, frame, x);
            password.caret = field.caret;
            password.shift = field.shift;
            redrawWindow(shown);
        } else chooseNetwork(x, y);
    }
    if (kind == WindowButtonDown && button == 0 && pageInSight() == PageBluetooth) clickDevice(x, y);
    if (kind == WindowButtonDown && button == 0 && pageInSight() == PageTime) clickZone(x, y);
    if (kind == WindowButtonDown && button == 0 && pageInSight() == PageSound && isOnSlider(VOLUME_TOP, x, y)) isSettingVolume = 1;
    if (kind == WindowButtonDown && button == 0 && pageInSight() == PageWindows && isOnSlider(OPACITY_TOP, x, y)) isSettingOpacity = 1;
    if (kind == WindowButtonDown && button == 0 && pageInSight() == PageScreen && hasSecond && shownBrightness >= 0 && isOnSlider(BRIGHTNESS_TOP, x, y)) isSettingBrightness = 1;
    if (isSettingBrightness && kind != WindowPointerLeft) { // the display follows at once, in steps
        int brightness = (sliderValue(x) + BRIGHTNESS_STEP / 2) / BRIGHTNESS_STEP * BRIGHTNESS_STEP;
        if (kind == WindowButtonUp && button == 0) isSettingBrightness = 0;
        if (brightness != shownBrightness) { shownBrightness = brightness; changeNumber("brightness", brightness); }
        redrawWindow(shown);
    }
    if (isSettingOpacity && kind != WindowPointerLeft) { // the dock follows at once, in steps
        int opacity = (sliderValue(x) + OPACITY_STEP / 2) / OPACITY_STEP * OPACITY_STEP;
        if (kind == WindowButtonUp && button == 0) isSettingOpacity = 0;
        if (opacity != systemSettings.dockOpacity) { systemSettings.dockOpacity = opacity; changeNumber("dockOpacity", opacity); }
        redrawWindow(shown);
    }
    if (!isSettingVolume || kind == WindowPointerLeft) return;
    shownVolume = sliderValue(x);
    redrawWindow(shown);
    if (kind != WindowButtonUp || button != 0) return;
    isSettingVolume = 0;
    changeNumber("volume", shownVolume);
    tryBeep();
}

static void chooseBeep(Window *shown, Button *button) { changeNumber("beep", button->tag); tryBeep(); }
static void choosePlace(Window *shown, Button *button) { changeNumber("soundOutput", button->tag); tryBeep(); }
static void switchSound(Window *shown, Button *button) { changeNumber(soundKinds[button->tag].name, !button->isOn); }

static void turnPage(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (pageInSight() == PageRadio && useRadioKey(usage, modifiers)) return;
    if (pageInSight() == PageBluetooth && useBluetoothKey(usage)) return;
    if (pageInSight() == PageTime && useTimeKey(usage, modifiers)) return;
    if (usage == 0x4F) showPage(shown, shown->page + 1);
    if (usage == 0x50) showPage(shown, shown->page - 1);
}

static void chooseSnap(Window *shown, Button *button) { changeNumber("snapReach", snapReaches[button->tag]); }
static void chooseOrder(Window *shown, Button *button) { changeNumber("dockOrder", button->tag); }
static void chooseEdge(Window *shown, Button *button) { changeNumber("dockEdge", button->tag); }
static void chooseFileEdge(Window *shown, Button *button) { changeNumber("fileDockEdge", button->tag); }
static void lookAt(Window *shown, Button *button) { lookedAt = button->tag; showSettings(); }
static void chooseSecond(Window *shown, Button *button) { changeNumber("displays", sideOfSecond(button->tag)); }
static void chooseMain(Window *shown, Button *button) { changeNumber("mainDisplay", button->tag); }
static void chooseNameSize(Window *shown, Button *button) { changeNumber("iconTextSize", button->tag); }
static void chooseNameWidth(Window *shown, Button *button) { changeNumber("iconNameWidth", button->tag); }
static void switchLargeText(Window *shown, Button *button) { changeNumber("hasLargeText", !button->isOn); }
static void switchMovement(Window *shown, Button *button) { changeNumber("hasMovement", !button->isOn); }

static void switchRemembering(Window *shown, Button *button) { changeNumber("remembersDesktop", !button->isOn); }

static void switchStart(Window *shown, Button *button) {
    char names[128] = "";
    button->isOn = !button->isOn;
    for (int index = 0; index < startCount; index++) {
        if (!startSwitches[index]->isOn) continue;
        if (names[0]) strlcat(names, " ", sizeof names);
        strlcat(names, startSwitches[index]->label, sizeof names);
    }
    changeSystemSetting("startPrograms", names);
}

// MARK: - The size of the screen. One that cannot be used comes back by itself.

// By the room there is, in points: with HiDPI each is two pixels each way.
static const char *nameOfSize(DisplaySize size) {
    static char name[32];
    snprintf(name, sizeof name, "%d x %d%s", size.width / size.scale, size.height / size.scale, size.scale == 2 ? " HiDPI" : "");
    return name;
}

static void chooseSize(Window *shown, Button *button) {
    DisplaySize chosen = listedSize(button->tag);
    int display = displayInSight();
    if (isSameSize(chosen, shownSizes[display])) return;
    if (trialState == TrialNone || triedDisplay != display) sizeBefore = shownSizes[display];      // that of the other one comes back at once
    closeQuestion();
    triedSize = chosen;
    triedDisplay = display;
    trialState = isSameSize(chosen, sizeBefore) ? TrialNone : TrialRequested;
    requestDisplaySize(display, chosen, trialState == TrialNone ? 0 : TRIAL_MILLISECONDS);
}

static void answerSize(int choice) {
    DisplaySize wanted = choice == 0 ? triedSize : sizeBefore;
    trialState = TrialNone;
    requestDisplaySize(triedDisplay, wanted, 0);
}

static void countDown(void) {
    char text[96];
    if (trialState != TrialAsking) return;
    int remaining = (int)(trialEnd - x51Milliseconds() + 999) / 1000;
    snprintf(text, sizeof text, "%s comes back in %d second%s.", nameOfSize(sizeBefore), remaining > 0 ? remaining : 0, remaining == 1 ? "" : "s");
    updateQuestion(text);
}

static void takeDisplay(int width, int height) {
    static const char *const labels[] = { "Keep", "Go Back" };
    char text[96];
    memcpy(shownSizes, displaySizes, sizeof shownSizes);
    showSettings();
    if (trialState == TrialNone) return;
    if (isSameSize(shownSizes[triedDisplay], triedSize)) {
        trialState = TrialAsking;
        trialEnd = x51Milliseconds() + TRIAL_MILLISECONDS;
        snprintf(text, sizeof text, "%s comes back in %d seconds.", nameOfSize(sizeBefore), TRIAL_MILLISECONDS / 1000);
        askQuestion("Keep this screen size?", text, labels, 2, answerSize);
        return;
    }
    closeQuestion();
    if (trialState == TrialRequested) showNotice("The screen keeps its size", "There is not enough memory for the other one.");
    trialState = TrialNone;
}

static void readMachine(void) {
    x51SystemInformation(&machine);
    x51VolumeInformation(&volume);
    x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network);
}
// It comes and goes while this runs. Its buttons are on no page while there is none.
static void lookForSecond(void) {
    int isThere = x51ControlDisplay(X51DisplayHasSecond, 0) > 0;
    for (int index = 0; index < 3; index++) secondButtons[index]->page = isThere ? tabOf(PageScreen) : -1;
    for (int index = 0; index < 2; index++) mainButtons[index]->page = isThere ? tabOf(PageScreen) : -1;
    int brightness = x51ControlDisplay(X51DisplayGetBrightness, 0), couldBeTold = shownBrightness >= 0;
    if (!isSettingBrightness || brightness < 0) shownBrightness = brightness;
    if (brightness < 0) isSettingBrightness = 0;
    if (isThere == hasSecond && couldBeTold == (brightness >= 0)) return;
    hasSecond = isThere;
    resizeWindow(window, WINDOW_WIDTH, WINDOW_HEIGHT + (!hasSecond ? 0 : SECOND_HEIGHT + (brightness >= 0 ? BRIGHTNESS_HEIGHT : 0)));
}
// Only those that are there have a button, beside each other from the left.
static void lookForOutputs(void) {
    soundOutputs = readSoundOutputs();
    for (int index = 0, place = 0; index < SOUND_OUTPUT_COUNT; index++) {
        int isThere = soundOutputs >> soundPlaces[index].output & 1;
        placeButtons[index]->page = isThere ? tabOf(PageSound) : -1;
        if (isThere) placeButtons[index]->frame.x = CHOICES_LEFT + place++ * PLACE_SPACING;
    }
}
static void readMachineAgain(void) { readMachine(); lookForSecond(); lookForOutputs(); showSettings(); }

// MARK: - Start

static int compareNames(const void *left, const void *right) { return strcmp(left, right); }

static Button *addControl(int page, enum ButtonKind kind, int x, int y, int width, const char *label, int tag, void (*action)(Window *shown, Button *button)) {
    Button *button = addButton(window, x, y, width, 28, label, action);
    button->page = tabOf(page);
    button->kind = kind;
    button->tag = tag;
    return button;
}

int main(void) {
    static const char *const snapLabels[] = { "Never", "Near", "Far" }, *const orderLabels[] = { "Use", "Name", "You" }, *const edgeLabels[] = { "Bottom", "Left", "Right", "Top" }, *const nameLabels[] = { "Tiny", "Small", "Medium", "Large" }, *const widthLabels[] = { "Narrow", "Wide", "Widest", "Tile" };
    char names[APP_LIMIT][32];
    startApplication("Settings");
    DIR *directory = opendir("/Apps");
    struct dirent *entry;
    while (directory && startCount < APP_LIMIT && (entry = readdir(directory))) { // Files is the desktop itself and always there
        if (entry->d_type == X51KindFile && strcmp(entry->d_name, "Files") != 0 && strlen(entry->d_name) < sizeof names[0]) strlcpy(names[startCount++], entry->d_name, sizeof names[0]);
    }
    if (directory) closedir(directory);
    hasRadio = x51ControlNetwork(X51NetworkGetRadio, (uintptr_t)&radio) == 0;
    x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network);
    hasOwnClock = x51SetClock(0, 0, network.clockOffset) == 0;
    hasBluetooth = x51ControlNetwork(X51BluetoothGet, (uintptr_t)&bluetooth) == 0;
    if (startCount) qsort(names, (size_t)startCount, sizeof names[0], compareNames);
    for (int index = 0; index < BACKDROP_COUNT; index++) {
        swatches[index] = createSurface(COLUMN_WIDTH, SWATCH_HEIGHT, 4);
        if (!swatches[index].memory) { fprintf(stderr, "Settings: out of memory\n"); return 1; }
        drawBackdrop(&swatches[index], index);
    }
    finishDrawing();
    emblem = loadIcon("X51");
    window = createWindow("Settings", WINDOW_WIDTH, WINDOW_HEIGHT, 0);
    rememberWindow(window, "");
    window->x = 180;
    window->y = 90;
    window->draw = drawSettings;
    window->pointerEvent = followPointer;
    window->keyPressed = turnPage;
    window->scrolled = scrollLists;
    window->focusChanged = redrawWindow;
    const char *tabs[PageAbout];
    for (int page = PageLook; page <= PageAbout; page++) if (hasPage(page)) tabs[tabOf(page) - 1] = pageNames[page - 1];
    addTabs(window, tabs, tabOf(PageAbout));
    largeText = addControl(PageLook, ButtonSwitch, MARGIN, 298, 400, "Large text in Editor and Terminal", 0, switchLargeText);
    for (int index = 0; index < 4; index++) nameButtons[index] = addControl(PageLook, ButtonChoice, CHOICES_LEFT + index * 98, 338, 92, nameLabels[index], index - 1, chooseNameSize);
    for (int index = 0; index < 4; index++) widthButtons[index] = addControl(PageLook, ButtonChoice, CHOICES_LEFT + index * 98, 372, 92, widthLabels[index], index, chooseNameWidth);
    for (int index = 0; index < 3; index++) snapButtons[index] = addControl(PageWindows, ButtonChoice, CHOICES_LEFT + index * CHOICE_SPACING, 60, 98, snapLabels[index], index, chooseSnap);
    for (int index = 0; index < 3; index++) orderButtons[index] = addControl(PageWindows, ButtonChoice, CHOICES_LEFT + index * CHOICE_SPACING, 140, 98, orderLabels[index], index, chooseOrder);
    for (int index = 0; index < 4; index++) edgeButtons[index] = addControl(PageWindows, ButtonChoice, CHOICES_LEFT + index * 98, EDGE_TOP, 92, edgeLabels[index], index, chooseEdge);
    for (int index = 0; index < 4; index++) fileEdgeButtons[index] = addControl(PageWindows, ButtonChoice, CHOICES_LEFT + index * 98, FILE_EDGE_TOP, 92, edgeLabels[index], index, chooseFileEdge);
    movement = addControl(PageWindows, ButtonSwitch, MARGIN, 222, 300, "Things glide into place", 0, switchMovement);
    for (int index = 0; index < BEEP_COUNT; index++) beepButtons[index] = addControl(PageSound, ButtonChoice, MARGIN + index % 3 * COLUMN_SPACING, BEEP_TOP + index / 3 * 36, COLUMN_WIDTH, beepName(index), index, chooseBeep);
    for (int index = 0; index < SOUND_KIND_COUNT; index++) soundSwitches[index] = addControl(PageSound, ButtonSwitch, MARGIN, SOUNDS_TOP + index * 33, 400, soundKinds[index].label, index, switchSound);
    for (int index = 0; index < SOUND_OUTPUT_COUNT; index++) placeButtons[index] = addControl(PageSound, ButtonChoice, CHOICES_LEFT + index * PLACE_SPACING, OUTPUT_TOP, PLACE_SPACING - 3, soundPlaces[index].label, soundPlaces[index].output, choosePlace);
    remembering = addControl(PageStartup, ButtonSwitch, MARGIN, REMEMBER_TOP, 400, "Remember the desktop", 0, switchRemembering);
    for (int index = 0; index < startCount; index++) {
        startSwitches[index] = addControl(PageStartup, ButtonSwitch, MARGIN + index % 3 * COLUMN_SPACING, GRID_TOP + index / 3 * 38, COLUMN_WIDTH, names[index], index, switchStart);
    }
    if (hasRadio) {
        lookButton = addControl(PageRadio, ButtonPush, WINDOW_WIDTH - MARGIN - 110, 58, 110, "Look Again", 0, lookAgain);
        leaveButton = addControl(PageRadio, ButtonPush, WINDOW_WIDTH - MARGIN - 206, 58, 90, "Leave", 0, leaveNetwork);
        joinButton = addControl(PageRadio, ButtonPush, WINDOW_WIDTH - MARGIN - 100, PASSWORD_TOP, 100, "Join", 0, joinNetwork);
        showButton = addControl(PageRadio, ButtonSwitch, WINDOW_WIDTH - MARGIN - 212, PASSWORD_TOP, 100, "Show", 0, showPassword);
        updateRadio();
        repeatEvery(500, tendRadio);
    }
    if (hasBluetooth) {
        lookForDevicesButton = addControl(PageBluetooth, ButtonPush, WINDOW_WIDTH - MARGIN - 110, 58, 110, "Look Again", 0, lookForDevices);
        pairButton = addControl(PageBluetooth, ButtonPush, WINDOW_WIDTH - MARGIN - 100, PASSWORD_TOP, 100, "Pair", 0, pairDevice);
        forgetButton = addControl(PageBluetooth, ButtonPush, WINDOW_WIDTH - MARGIN - 100, PASSWORD_TOP, 100, "Forget", 0, forgetDevice);
        stopButton = addControl(PageBluetooth, ButtonPush, WINDOW_WIDTH - MARGIN - 100, PASSWORD_TOP, 100, "Stop", 0, stopPairing);
        updateBluetooth();
        repeatEvery(500, tendBluetooth);
    }
    if (hasOwnClock) {
        readZones();
        x51ReadTimeZone(chosenZone, sizeof chosenZone);
        findZones();
        showChosenZone();
        repeatEvery(1000, tendTime);
    }
    x51ControlDisplay(X51DisplayGetSizes, (uintptr_t)&sizes);
    struct X51DisplayInformation display = readDisplay();
    shownSizes[0] = shownSizes[1] = (DisplaySize){ (int)(display.width * display.scale), (int)(display.height * display.scale), (int)display.scale };
    for (uint32_t index = 0; index < sizes.count; index++) {
        sizeButtons[index] = addControl(PageScreen, ButtonChoice, MARGIN + (int)index % 3 * COLUMN_SPACING, GRID_TOP + (int)index / 3 * 38, COLUMN_WIDTH, nameOfSize(listedSize((int)index)), (int)index, chooseSize);
    }
    static const struct { const char *label; int displays; } seconds[] = { { "Same picture", DisplaysMirrored }, { "At the left", DisplaysSecondAtLeft }, { "At the right", DisplaysSecondAtRight } };
    for (int index = 0; index < 3; index++) secondButtons[index] = addControl(PageScreen, ButtonChoice, CHOICES_LEFT + index * 124, SECOND_TOP, 118, seconds[index].label, seconds[index].displays, chooseSecond);
    for (int index = 0; index < 2; index++) mainButtons[index] = addControl(PageScreen, ButtonChoice, CHOICES_LEFT + index * 134, SECOND_TOP + 36, 128, displayNames[index], index, chooseMain);
    for (int index = 0; index < 2; index++) displayButtons[index] = addControl(PageScreen, ButtonChoice, WINDOW_WIDTH - MARGIN - 262 + index * 134, 54, 128, displayNames[index], index, lookAt);
    lookedAt = systemSettings.mainDisplay;
    lookForSecond();
    lookForOutputs();
    watchDisplay(takeDisplay);
    askDisplaySizes();
    readMachine();
    showSettings();
    watchSystemSettings(showSettings);
    Menu *menu = createMainMenu("Settings", "How the desktop looks and behaves.");
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    repeatEvery(3000, readMachineAgain);
    repeatEvery(250, countDown);
    runApplication();
    return 0;
}
