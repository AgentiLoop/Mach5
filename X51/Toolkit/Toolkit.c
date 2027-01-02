#include "Toolkit.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

Font textFont, smallFont, boldFont;
const char *applicationName;

static int server = -1;
static Window *allWindows;
static uint32_t nextWindowNumber = 1;

#define WATCH_LIMIT 8
static struct { int descriptor; void (*ready)(int descriptor); } watches[WATCH_LIMIT];
static int watchCount;
#define TIMER_LIMIT 8
static struct { uint32_t period, dueTime; void (*action)(void); } timers[TIMER_LIMIT];
static int timerCount;

static void stopWith(const char *what, int status) {
    fprintf(stderr, "%s: %s\n", what, strerror(-status));
    exit(1);
}

static void sendMessage(const struct WindowMessage *message);

void startApplication(const char *programName) {
    applicationName = programName;
    signal(SIGPIPE, SIG_IGN);
    // The server may only just be starting.
    for (int attempt = 0; (server = x51ConnectPort(WINDOW_PORT)) < 0; attempt++) {
        if (attempt == 50) stopWith("window server", server);
        x51Sleep(100);
    }
    readDisplay();
    int status = loadFont(&textFont, "/System/Fonts/Meridian");
    if (status == 0) status = loadFont(&smallFont, "/System/Fonts/MeridianSmall");
    if (status == 0) status = loadFont(&boldFont, "/System/Fonts/MeridianBold");
    if (status < 0) stopWith("fonts", status);
    loadSystemSettings();
    if (programName) tellServer(WindowIntroduce, programName);
}

static void sendMessage(const struct WindowMessage *message) {
    if (write(server, message, sizeof *message) != sizeof *message) exit(0); // the desktop has gone
}

void tellServer(enum WindowMessageKind kind, const char *text) {
    struct WindowMessage message = { .kind = kind };
    strlcpy(message.text, text, sizeof message.text);
    sendMessage(&message);
}

void beep(void) { sendMessage(&(struct WindowMessage){ .kind = WindowBeep }); }
void tryBeep(void) { sendMessage(&(struct WindowMessage){ .kind = WindowBeep, .value = 1 }); }

void restoreWindow(uint32_t serial) { sendMessage(&(struct WindowMessage){ .kind = WindowRestore, .value = serial }); }

void settlePanel(const Window *window, int edge, int depth, Rectangle kept) {
    sendMessage(&(struct WindowMessage){ .kind = WindowSettlePanel, .window = window->number, .value = (uint32_t)edge, .detail = (uint32_t)depth, .x = kept.x, .y = kept.y, .width = kept.width, .height = kept.height });
}

static void (*programsHeard)(const struct WindowMessage *message);

void watchPrograms(void (*heard)(const struct WindowMessage *message)) {
    programsHeard = heard;
    tellServer(WindowWatchPrograms, "");
}

// MARK: - Windows

// What a message cannot hold ends in "..." too.
static void takeTitle(Window *window, const char *title) {
    if (strlcpy(window->title, title, sizeof window->title) >= sizeof window->title) strcpy(window->title + sizeof window->title - 4, "...");
}

Window *createWindow(const char *title, int width, int height, unsigned style) {
    Window *window = calloc(1, sizeof *window), **link = &allWindows;
    if (!window) stopWith("window", -X51ErrorOutOfMemory);
    window->number = nextWindowNumber++;
    takeTitle(window, title);
    window->style = style;
    window->x = window->y = WINDOW_ANYWHERE;
    window->width = width;
    window->height = height;
    window->smallestWidth = window->smallestHeight = WINDOW_SMALLEST;
    window->isStale = 1;
    while (*link) link = &(*link)->next;
    *link = window;
    return window;
}

void closeWindow(Window *window) {
    if (window->isOpen) sendMessage(&(struct WindowMessage){ .kind = WindowClose, .window = window->number });
    for (Window **link = &allWindows; *link; link = &(*link)->next) if (*link == window) { *link = window->next; break; }
    while (window->buttons) { Button *button = window->buttons; window->buttons = button->next; free(button); }
    releaseSurface(&window->surface);
    free(window->argument);
    free(window);
}

void redrawWindow(Window *window) { window->isStale = 1; }

int rowsScrolled(int *offset, int points, int rowHeight) {
    int place = *offset + points, rows = place / rowHeight - (place % rowHeight < 0);
    *offset = place - rows * rowHeight;
    return rows;
}

void raiseWindow(Window *window) { if (window->isOpen) sendMessage(&(struct WindowMessage){ .kind = WindowRaise, .window = window->number }); }

void retitleWindow(Window *window, const char *title) {
    if (strcmp(window->title, title) == 0) return;
    takeTitle(window, title);
    if (!window->isOpen) return;
    struct WindowMessage message = { .kind = WindowRetitle, .window = window->number };
    strlcpy(message.text, window->title, sizeof message.text);
    sendMessage(&message);
}

static void sendArgument(const Window *window) {
    size_t length = strlen(window->argument), sent = 0;
    do {
        struct WindowMessage message = { .kind = WindowRemember, .window = window->number, .value = (uint32_t)sent, .detail = (uint32_t)length };
        strlcpy(message.text, window->argument + sent, WINDOW_ARGUMENT_PART + 1);
        sendMessage(&message);
        sent += WINDOW_ARGUMENT_PART;
    } while (sent < length);
}

void rememberWindow(Window *window, const char *argument) {
    if (window->argument && strcmp(window->argument, argument) == 0) return;
    free(window->argument);
    window->argument = strdup(argument);
    if (!window->argument) stopWith("window", -X51ErrorOutOfMemory);
    window->style |= WindowStyleRemembered;
    if (window->isOpen) sendArgument(window);
}

int buttonWidth(const char *label) { return textWidth(&boldFont, label) + 24; }

Button *addButton(Window *window, int x, int y, int width, int height, const char *label, void (*action)(Window *window, Button *button)) {
    Button *button = calloc(1, sizeof *button);
    if (!button) stopWith("button", -X51ErrorOutOfMemory);
    button->frame = (Rectangle){ x, y, width, height };
    strlcpy(button->label, label, sizeof button->label);
    button->action = action;
    button->next = window->buttons;
    window->buttons = button;
    redrawWindow(window);
    return button;
}

#define TAB_MARGIN 12
#define TAB_ROOM 44             // around the name of the tab in front
#define TAB_TUCK 14             // how far the others reach under the next one

// The tab in front has all the room it wants; the others are folded behind it and share the rest.
static void foldTabs(Window *window) {
    int x = TAB_MARGIN, spare = window->width - 2 * TAB_MARGIN - TAB_ROOM, folded = window->pageCount - 1;
    for (Button *tab = window->buttons; tab; tab = tab->next) if (tab->kind == ButtonTab) spare -= textWidth(&boldFont, tab->label);
    for (int page = 1; page <= window->pageCount; page++) {
        for (Button *tab = window->buttons; tab; tab = tab->next) {
            if (tab->kind != ButtonTab || tab->tag != page) continue;
            tab->frame.x = x;
            tab->frame.width = textWidth(&boldFont, tab->label) + (page == window->page ? TAB_ROOM : spare / folded);
            x += tab->frame.width;
        }
    }
}

void showPage(Window *window, int page) {
    if (page < 1 || page > window->pageCount || page == window->page) return;
    window->page = page;
    foldTabs(window);
    redrawWindow(window);
}

static void pressTab(Window *window, Button *button) { showPage(window, button->tag); }

void addTabs(Window *window, const char *const *labels, int count) {
    for (int index = 0; index < count; index++) {
        Button *tab = addButton(window, 0, 6, 0, TAB_STRIP_HEIGHT - 6, labels[index], pressTab);
        tab->kind = ButtonTab;
        tab->tag = index + 1;
    }
    window->pageCount = count;
    window->page = 1;
    foldTabs(window);
}

static void drawSwitch(const Surface *surface, const Button *button) {
    int left = button->frame.x, top = button->frame.y + (button->frame.height - 20) / 2;
    fill(surface, left, top, 38, 20, COLOR_EDGE)->cornerRadius = 10;
    if (button->isOn) drawGradient(surface, left + 1, top + 1, 36, 18, 0xFFC07F2A, 0xFFF2B95A)->cornerRadius = 9;
    else drawGradient(surface, left + 1, top + 1, 36, 18, 0xFF1F2A3B, 0xFF3A4A62)->cornerRadius = 9;
    int knob = left + (button->isOn ? 20 : 2);
    drawGradient(surface, knob, top + 2, 16, 16, 0xFFFFFFFF, button->isUnderPointer ? 0xFFFFFFFF : 0xFFC3CEDC)->cornerRadius = 8;
    drawText(&smallFont, surface, left + 48, button->frame.y + (button->frame.height - smallFont.cellHeight) / 2, button->label, COLOR_INK);
}

static int isInSight(const Window *window, const Button *button) { return button->page == 0 || button->page == window->page; }

// The tab of the page in sight is open towards the page. Those behind it reach under the next one
// on its side; their frames are only what is seen of them.
static void drawTab(const Window *window, const Button *button) {
    const Surface *surface = &window->surface;
    Rectangle frame = button->frame;
    int isOpen = button->tag == window->page;
    setClip((Rectangle){ 0, 0, window->width, isOpen ? TAB_STRIP_HEIGHT : TAB_STRIP_HEIGHT - 1 });
    if (isOpen) {
        fill(surface, frame.x, frame.y, frame.width, frame.height + 20, COLOR_EDGE)->cornerRadius = 9;
        fill(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height + 20, COLOR_PAPER)->cornerRadius = 8;
        drawGradient(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 1, 0xFF3A4A64, COLOR_PAPER)->cornerRadius = 8;
    } else {
        int left = frame.x - (button->tag > window->page ? TAB_TUCK : 0), width = frame.width + TAB_TUCK, top = frame.y + 4;
        fill(surface, left, top, width, frame.height + 20, COLOR_EDGE)->cornerRadius = 9;
        fill(surface, left + 1, top + 1, width - 2, frame.height + 20, 0xFF3A4A62)->cornerRadius = 8;
        fill(surface, left + 2, top + 2, width - 4, frame.height + 20, button->isUnderPointer ? 0xFF2C3A51 : 0xFF1D2737)->cornerRadius = 7;
    }
    drawText(&boldFont, surface, frame.x + (frame.width - textWidth(&boldFont, button->label)) / 2, frame.y + (frame.height - boldFont.cellHeight) / 2 + (isOpen ? 0 : 2), button->label,
             isOpen || button->isUnderPointer ? COLOR_INK : COLOR_INK_QUIET);
    clearClip();
}

static void drawButton(const Window *window, const Button *button) {
    if (button->kind == ButtonSwitch) { drawSwitch(&window->surface, button); return; }
    Rectangle frame = button->frame;
    int sunk = (button->isPressed && button->isUnderPointer) || (button->kind == ButtonChoice && button->isOn);
    uint32_t top = sunk ? 0xFF2A5E99 : button->isUnderPointer ? 0xFF4A5C78 : 0xFF3D4D67, bottom = sunk ? 0xFF3A78BC : button->isUnderPointer ? 0xFF33425A : 0xFF2A374C;
    fill(&window->surface, frame.x, frame.y, frame.width, frame.height, COLOR_EDGE)->cornerRadius = 7;
    drawGradient(&window->surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 2, top, bottom)->cornerRadius = 6;
    if (!sunk) fill(&window->surface, frame.x + 6, frame.y + 1, frame.width - 12, 1, button->isUnderPointer ? 0xFF61738F : 0xFF53647F);
    if (button->drawSign) { button->drawSign(&window->surface, button, frame.x + frame.width / 2.0, frame.y + frame.height / 2.0 + sunk); return; }
    const char *label = fittedText(&boldFont, button->label, frame.width - 8);      // it never runs into the next button, nor is a letter cut
    drawText(&boldFont, &window->surface, frame.x + (frame.width - textWidth(&boldFont, label)) / 2, frame.y + (frame.height - boldFont.cellHeight) / 2 + sunk, label, COLOR_INK);
}

static void drawWindow(Window *window) {
    window->changed = (Rectangle){ 0, 0, window->width, window->height };
    if (window->draw) window->draw(window);
    if (window->page) {
        fill(&window->surface, 0, 0, window->width, TAB_STRIP_HEIGHT, 0xFF131B27);
        fill(&window->surface, 0, TAB_STRIP_HEIGHT - 1, window->width, 1, COLOR_EDGE);
    }
    for (int distance = window->pageCount - 1; distance >= 0; distance--) {     // the tab in front last
        for (Button *button = window->buttons; button; button = button->next) if (button->kind == ButtonTab && abs(button->tag - window->page) == distance) drawTab(window, button);
    }
    for (Button *button = window->buttons; button; button = button->next) if (button->kind != ButtonTab && isInSight(window, button)) drawButton(window, button);
    int status = finishDrawing();
    if (status < 0) stopWith("drawing", status);
    releaseSurface(&window->before);
    window->isStale = window->isAnimating;
    window->needsEverything = 0;
}

static void replaceSurface(Window *window) {
    Surface surface = createSurface(window->width, window->height, 4);
    if (!surface.memory) stopWith("window", -X51ErrorOutOfMemory);
    window->before = window->surface;
    window->surface = surface;
    window->needsEverything = 1;
    if (window->resized) window->resized(window);
}

static void showWindow(Window *window) {
    struct WindowMessage message = { .window = window->number };
    if (!window->isOpen) {
        replaceSurface(window);
        drawWindow(window);
        if (window->argument) sendArgument(window);
        message.kind = WindowOpen;
        message.value = window->sentShare = window->surface.share;
        message.detail = window->style | window->hangsFrom << 16;
        message.x = window->x; message.y = window->y; message.width = window->width; message.height = heightWithScale(window->height, window->surface.scale);
        strlcpy(message.text, window->title, sizeof message.text);
        window->isOpen = 1;
    } else {
        drawWindow(window);
        if (isEmpty(window->changed)) return;
        message.kind = WindowChanged;
        if (window->sentShare != window->surface.share) message.value = window->sentShare = window->surface.share;
        message.detail = (uint32_t)window->isDirect;
        message.x = window->changed.x; message.y = window->changed.y; message.width = window->changed.width; message.height = window->changed.height;
        window->awaitsShown = 1;
    }
    sendMessage(&message);
    if (message.kind == WindowOpen && window->sightChanged) sendMessage(&(struct WindowMessage){ .kind = WindowWatchSight, .window = window->number });
}

static void sendContents(Window *window) {
    window->sentShare = window->surface.share;
    sendMessage(&(struct WindowMessage){ .kind = WindowContents, .window = window->number, .value = window->surface.share, .width = window->width,
                                         .height = heightWithScale(window->height, window->surface.scale) });
}

// Windows that still have as many pixels as the display had before are drawn again.
static void takeScale(int scale) {
    displayScale = scale;
    for (Window *window = allWindows; window; window = window->next) {
        if (!window->isOpen || window->surface.scale == scale) continue;
        replaceSurface(window);
        drawWindow(window);
        sendContents(window);
    }
}

static void takeSize(Window *window, int width, int height) {
    if (width < window->smallestWidth) width = window->smallestWidth;
    if (height < window->smallestHeight) height = window->smallestHeight;
    if (window->fitSize) window->fitSize(window, &width, &height);
    if (width != window->width || height != window->height) {
        window->width = width;
        window->height = height;
        replaceSurface(window);
        drawWindow(window);
    }
    sendContents(window);
}

void resizeWindow(Window *window, int width, int height) {
    if (window->isOpen) takeSize(window, width, height); else { window->width = width; window->height = height; }
}

// MARK: - Events

static int contains(Rectangle rectangle, int x, int y) {
    return x >= rectangle.x && x < rectangle.x + rectangle.width && y >= rectangle.y && y < rectangle.y + rectangle.height;
}

static void handlePointer(Window *window, const struct WindowMessage *message) {
    int x = message->x, y = message->y;
    Button *pressed = window->trackedButton;
    for (Button *button = window->buttons; button; button = button->next) {
        int isUnder = message->kind != WindowPointerLeft && isInSight(window, button) && contains(button->frame, x, y) && (!pressed || pressed == button);
        if (isUnder != button->isUnderPointer) { button->isUnderPointer = isUnder; redrawWindow(window); }
        if (isUnder && message->kind == WindowButtonDown && message->value == 0) {
            button->isPressed = 1;
            window->trackedButton = pressed = button;
            redrawWindow(window);
        }
    }
    if (!pressed) { if (window->pointerEvent) window->pointerEvent(window, message->kind, x, y, message->value); return; }
    if (message->kind != WindowButtonUp || message->value != 0) return;
    window->trackedButton = NULL;
    pressed->isPressed = 0;
    redrawWindow(window);
    if (pressed->isUnderPointer && pressed->action) pressed->action(window, pressed);
}

static Surface carriedPicture, carriedPayload;     // kept until the next: those they are dropped on may still read them

int beginCarry(Window *window, Surface picture, int x, int y, const char *payload) {
    releaseSurface(&carriedPicture);
    releaseSurface(&carriedPayload);
    carriedPicture = picture;
    if (strlen(payload) >= WINDOW_PAYLOAD_BYTES) return -X51ErrorArgumentsTooLong;
    carriedPayload.memory = x51CreateShare(WINDOW_PAYLOAD_BYTES, X51ShareMain, &carriedPayload.share);
    if (!carriedPayload.memory) return -X51ErrorOutOfMemory;
    strcpy(carriedPayload.memory, payload);
    sendMessage(&(struct WindowMessage){ .kind = WindowCarry, .window = window->number, .value = picture.share, .detail = carriedPayload.share,
                                         .x = x, .y = y, .width = picture.width, .height = heightWithScale(picture.height, picture.scale) });
    return 0;
}

const char *nextCarried(const char *payload, int *x, int *y, char path[X51_LONGEST_PATH]) {
    char *end;
    if (!*payload) return NULL;
    *x = (int)strtol(payload, &end, 10);
    *y = (int)strtol(end, &end, 10);
    if (*end == ' ') end++;
    size_t length = strcspn(end, "\n");
    strlcpy(path, end, length < X51_LONGEST_PATH ? length + 1 : X51_LONGEST_PATH);
    return end + length + (end[length] == '\n');
}

static void passCarried(Window *window, const struct WindowMessage *message, void (*receive)(Window *window, int x, int y, const char *payload)) {
    if (!receive) return;
    char *payload = x51MapShare(message->value);
    if (!payload) return;
    if (!payload[WINDOW_PAYLOAD_BYTES - 1]) receive(window, message->x, message->y, payload);
    x51UnmapShare(payload);
}

static void (*settingsHeard)(void);
void watchSystemSettings(void (*changed)(void)) { settingsHeard = changed; }

static void (*displayHeard)(int width, int height);
void watchDisplay(void (*changed)(int width, int height)) { displayHeard = changed; }
DisplaySize displaySizes[2];
void askDisplaySizes(void) { sendMessage(&(struct WindowMessage){ .kind = WindowSetDisplay }); }
void requestDisplaySize(int display, DisplaySize size, int trialMilliseconds) {
    sendMessage(&(struct WindowMessage){ .kind = WindowSetDisplay, .value = (uint32_t)trialMilliseconds, .detail = (uint32_t)size.scale, .x = display, .width = size.width, .height = size.height });
}

static void handleMessage(const struct WindowMessage *message) {
    if (message->kind == WindowDisplaySize) { displaySizes[message->value & 1] = (DisplaySize){ message->width, message->height, (int)message->detail }; return; }
    if (message->kind == WindowDisplayChanged) {
        displayScale = (int)message->value;
        if (displayHeard) displayHeard(message->width, message->height);
        takeScale(displayScale);
        return;
    }
    if (message->kind == WindowSettingsChanged) { loadSystemSettings(); if (settingsHeard) settingsHeard(); return; }
    if (message->kind == WindowProgram || message->kind == WindowProgramUsed || message->kind == WindowMinimized || message->kind == WindowMinimizedTitle) { if (programsHeard) programsHeard(message); return; }
    Window *window = allWindows;
    while (window && window->number != message->window) window = window->next;
    if (!window) return;
    switch (message->kind) {
    case WindowKeyDown:
        if (message->detail & X51_MODIFIER_COMMAND && performMenuKey(message->value, message->detail)) break;
        if (window->keyPressed) window->keyPressed(window, message->value, message->detail); break;
    case WindowKeyUp: if (window->keyReleased) window->keyReleased(window, message->value); break;
    case WindowPointerMoved: case WindowPointerLeft: case WindowButtonDown: case WindowButtonUp: handlePointer(window, message); break;
    case WindowScrolled:
        if (window->scrolledFinely) window->scrolledFinely(window, (int)message->value, (int)message->detail);
        else if (window->scrolled && message->value) window->scrolled(window, (int)message->value);
        break;
    case WindowFocusChanged:
        window->isFocused = message->value != 0;
        if (window->focusChanged) window->focusChanged(window);
        break;
    case WindowFillWanted: if (window->fillWanted) window->fillWanted(window); break;
    case WindowCloseWanted: if (window->closeWanted) window->closeWanted(window); else closeWindow(window); break;
    case WindowSizeWanted: takeSize(window, message->width, message->height); break;
    case WindowShown:
        window->awaitsShown = 0;
        window->canBeDirect = (int)message->value;
        window->screenTime = message->detail;
        if (window->shown) window->shown(window);
        break;
    case WindowCarriedOver: passCarried(window, message, window->carriedOver); break;
    case WindowCarriedAway: if (window->carriedAway) window->carriedAway(window); break;
    case WindowDropped: passCarried(window, message, window->dropped); break;
    case WindowCarryEnded: if (window->carryEnded) window->carryEnded(window); break;
    case WindowReopenWanted: if (window->reopenWanted) window->reopenWanted(window); break;
    case WindowSight: if (window->sightChanged) window->sightChanged(window, message); break;
    case WindowTornOff: if (window->tornOff) window->tornOff(window); break;
    case WindowMoved: if (window->moved) window->moved(window, message->x, message->y); break;
    default: break;
    }
}

static void readServer(void) {
    struct WindowMessage messages[64];
    ssize_t byteCount = read(server, messages, sizeof messages);
    if (byteCount <= 0 && errno != EINTR) exit(0);
    int count = (int)(byteCount / (ssize_t)sizeof messages[0]);
    for (int index = 0; index < count; index++) {
        // Of several moves in a row only the last matters.
        if ((messages[index].kind == WindowPointerMoved || messages[index].kind == WindowCarriedOver) && index + 1 < count && messages[index + 1].kind == messages[index].kind
            && messages[index + 1].window == messages[index].window) continue;
        handleMessage(&messages[index]);
    }
}

void watchDescriptor(int descriptor, void (*ready)(int descriptor)) {
    int index = 0;
    while (index < watchCount && watches[index].descriptor != descriptor) index++;
    if (!ready) { if (index < watchCount) watches[index] = watches[--watchCount]; return; }
    if (index == WATCH_LIMIT) stopWith("watch", -X51ErrorTooManyFiles);
    if (index == watchCount) watchCount++;
    watches[index].descriptor = descriptor;
    watches[index].ready = ready;
}

void repeatEvery(uint32_t milliseconds, void (*action)(void)) {
    if (timerCount == TIMER_LIMIT) stopWith("timer", -X51ErrorTooManyFiles);
    timers[timerCount].period = milliseconds;
    timers[timerCount].dueTime = x51Milliseconds() + milliseconds;
    timers[timerCount++].action = action;
}

void stopRepeating(void (*action)(void)) {
    for (int index = 0; index < timerCount; index++) if (timers[index].action == action) { timers[index] = timers[--timerCount]; return; }
}

// Runs what is due; milliseconds until the next, or -1.
static int runTimers(void) {
    int shortest = -1;
    for (int index = 0; index < timerCount; index++) {
        int remaining = (int)(timers[index].dueTime - x51Milliseconds());
        if (remaining <= 0) {
            timers[index].dueTime += timers[index].period;
            if ((int)(timers[index].dueTime - x51Milliseconds()) <= 0) timers[index].dueTime = x51Milliseconds() + timers[index].period; // far behind: start over
            timers[index].action();
            remaining = (int)(timers[index].dueTime - x51Milliseconds());
            if (remaining < 1) remaining = 1;
        }
        if (shortest < 0 || remaining < shortest) shortest = remaining;
    }
    return shortest;
}

static int hasWindowsOfItsOwn(void) {
    for (Window *window = allWindows; window; window = window->next) if (!window->isAuxiliary) return 1;
    return 0;
}

void takeControllerKeys(Window *window, uint32_t back) {
    static struct { uint32_t number, held, again, seen; } before[X51_CONTROLLER_LIMIT];
    const struct { uint32_t button, usage; } keys[] = { { X51ButtonUp, 0x52 }, { X51ButtonDown, 0x51 }, { X51ButtonLeft, 0x50 }, { X51ButtonRight, 0x4F }, { X51ButtonSouth, 0x28 }, { X51ButtonStart, 0x28 }, { X51ButtonEast, back } };
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    int count = x51ReadControllers(controllers, X51_CONTROLLER_LIMIT);
    uint32_t now = x51Milliseconds(), pressed = 0;
    for (int place = 0; place < count; place++) {
        const struct X51Controller *one = &controllers[place];
        uint32_t held = one->buttons | x51ControllerDirections(one), arrows = held & 15u << X51ButtonUp;
        if (!one->kind || one->kind == X51ControllerPointer) { before[place].number = 0; continue; }
        // What was held when it came, or when nobody asked, is not pressed now.
        int isKnown = before[place].number == one->number && now - before[place].seen < 500;
        if (isKnown) pressed |= held & ~before[place].held;
        if (!isKnown || held != before[place].held) before[place].again = now + 400;
        else if (arrows && (int32_t)(now - before[place].again) >= 0) { pressed |= arrows; before[place].again = now + 90; }
        before[place].number = one->number;
        before[place].held = held;
        before[place].seen = now;
    }
    if (!window->isFocused || !window->keyPressed) return;
    for (size_t index = 0; index < sizeof keys / sizeof keys[0]; index++) if (pressed >> keys[index].button & 1) { window->keyPressed(window, keys[index].usage, 0); return; }      // one at a time: the window may be gone after it
}

void runApplication(void) {
    while (hasWindowsOfItsOwn()) {
        int timeout = runTimers();
        for (Window *window = allWindows; window; window = window->next) if (window->isStale && !window->awaitsShown) showWindow(window);
        struct X51PollEntry entries[1 + WATCH_LIMIT] = { { server, X51_POLL_READ, 0 } };
        int count = 1;
        for (; count <= watchCount; count++) entries[count] = (struct X51PollEntry){ watches[count - 1].descriptor, X51_POLL_READ, 0 };
        int readyCount = x51Poll(entries, (uint32_t)count, timeout);
        if (readyCount < 0 && readyCount != -X51ErrorInterrupted) stopWith("waiting", readyCount);
        if (readyCount <= 0) continue;
        if (entries[0].ready) readServer();
        for (int entry = 1; entry < count; entry++) {
            if (!entries[entry].ready) continue;
            for (int index = 0; index < watchCount; index++) if (watches[index].descriptor == entries[entry].descriptor) { watches[index].ready(entries[entry].descriptor); break; }
        }
    }
}

int textForKey(uint32_t usage, uint32_t modifiers, char text[8]) {
    static const char digits[] = "1234567890", shiftedDigits[] = "!@#$%^&*()";
    static const char marks[] = "-=[]\\\\;'`,./", shiftedMarks[] = "_+{}||:\"~<>?"; // usages 2d ... 38
    static const char keypad[] = "/*-+\r1234567890.";                            // usages 54 ... 63
    int isShifted = (modifiers & X51_MODIFIER_SHIFT) != 0;
    const char *sequence = NULL;
    if (modifiers & X51_MODIFIER_COMMAND) return 0;
    if (usage >= 0x04 && usage <= 0x1D) {
        text[0] = (char)('a' + usage - 0x04);
        if (modifiers & X51_MODIFIER_CONTROL) text[0] -= 'a' - 1;
        else if (isShifted != ((modifiers & X51_MODIFIER_CAPS_LOCK) != 0)) text[0] -= 'a' - 'A';
        return 1;
    }
    if (usage >= 0x1E && usage <= 0x27) { text[0] = (isShifted ? shiftedDigits : digits)[usage - 0x1E]; return 1; }
    if (usage >= 0x2D && usage <= 0x38) { text[0] = (isShifted ? shiftedMarks : marks)[usage - 0x2D]; return 1; }
    if (usage >= 0x54 && usage <= 0x63) { text[0] = keypad[usage - 0x54]; return 1; }
    switch (usage) {
    case 0x28: sequence = "\r"; break;
    case 0x29: sequence = "\x1b"; break;
    case 0x2A: sequence = "\x7f"; break;
    case 0x2B: sequence = "\t"; break;
    case 0x2C: sequence = " "; break;
    case 0x4A: sequence = "\x1b[H"; break;
    case 0x4C: sequence = "\x1b[3~"; break;
    case 0x4D: sequence = "\x1b[F"; break;
    case 0x4F: sequence = "\x1b[C"; break;
    case 0x50: sequence = "\x1b[D"; break;
    case 0x51: sequence = "\x1b[B"; break;
    case 0x52: sequence = "\x1b[A"; break;
    default: return 0;
    }
    return (int)strlcpy(text, sequence, 8);
}

int launchProgram(const char *path) { return launchProgramWith(path, NULL); }

static struct { int process, output, length; char said[1024]; void (*ended)(int result, const char *said); } worker;

static void hearWorker(int descriptor) {
    char part[256];
    ssize_t count = read(descriptor, part, sizeof part);
    if (count > 0) { // of much only the end is kept
        int over = worker.length + (int)count - (int)sizeof worker.said + 1;
        if (over > 0) { memmove(worker.said, worker.said + over, (size_t)(worker.length - over)); worker.length -= over; }
        memcpy(worker.said + worker.length, part, (size_t)count);
        worker.length += (int)count;
        return;
    }
    int status = 0;
    watchDescriptor(descriptor, NULL);
    close(descriptor);
    waitpid(worker.process, &status, 0);
    while (worker.length && worker.said[worker.length - 1] == '\n') worker.length--;
    worker.said[worker.length] = 0;
    worker.process = 0;             // it may start the next
    worker.ended(WIFEXITED(status) ? WEXITSTATUS(status) : -1, worker.said);
}

int runProgram(const char *path, char *const arguments[], void (*ended)(int result, const char *said)) {
    int output[2];
    if (worker.process) return -X51ErrorBusy;
    if (pipe(output) < 0) return -errno;
    int process = fork();
    if (process == 0) {
        dup2(output[1], 1);
        dup2(output[1], 2);
        close(output[0]);
        close(output[1]);
        setpgid(0, 0);
        signal(SIGPIPE, SIG_DFL);
        execve(path, arguments, environ);
        perror(path);
        _exit(127);
    }
    close(output[1]);
    if (process < 0) { close(output[0]); return -errno; }
    worker.process = process;
    worker.length = 0;
    worker.ended = ended;
    watchDescriptor(output[0], hearWorker);
    return 0;
}

int launchProgramWith(const char *path, const char *argument) {
    const char *slash = strrchr(path, '/');
    int process = fork();
    if (process == 0) {
        // Its parent ends at once, so the first process takes it in when it ends.
        if (fork() != 0) _exit(0);
        setpgid(0, 0);
        signal(SIGPIPE, SIG_DFL);
        execve(path, (char *[]){ (char *)(slash ? slash + 1 : path), (char *)argument, NULL }, environ);
        perror(path);
        _exit(1);
    }
    if (process < 0) return -errno;
    waitpid(process, NULL, 0);
    return process;
}
