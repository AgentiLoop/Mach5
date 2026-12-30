// Browser: web pages in a window. The page itself is /dev/web, which the computer underneath
// draws; this is the window around it. StrataSphere.c makes another app of it, whose pages come
// from a program of X51's own that is talked to in the same way (X51/Web).
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"

#ifndef APP_NAME
#define APP_NAME "Browser"
#define IS_OWN_ENGINE 0
#endif

#define TOOLBAR_HEIGHT 44
#define FIELD_LEFT 124
#define GRIP_SIZE 17                    // the marks in the corners that resize the window
#define DOUBLE_CLICK_MILLISECONDS 400
#define COLOR_PROGRESS 0xFF7B68EEu      // a bright slate blue
#define PROGRESS_STEP 16                // milliseconds between two places of the bar
#define PROGRESS_GLIDE 100              // and about how long it takes for most of the way
#define PICTURE_PATIENCE 250            // milliseconds a new size waits for the page to be drawn in it

static Window *window;
static int page = -1;                   // /dev/web, or the port of X51's own program
static const char *trouble = "No more pages can be opened on this computer.";     // why there is no page
static struct X51WebMessage incoming;

static void tellPage(struct X51WebMessage message) {
    if (page >= 0) write(page, &message, sizeof message);
}
static void tellPageText(enum X51WebMessageKind kind, const char *text, size_t length) {
    struct X51WebMessage message = { .kind = kind };
    if (length > sizeof message.text) length = sizeof message.text;
    memcpy(message.text, text, length);
    message.textLength = (uint32_t)length;
    tellPage(message);
}

// MARK: - The address

static TextField field;
static char address[X51_LONGEST_PATH];  // of the page in sight
static int fieldIsActive, replacesAll;  // the next letter takes the place of the whole address
static int progress = 100;
static double shownProgress = 100;      // where the bar is: it glides to `progress`, and is gone at 100

static int isPictureOnly;               // nothing but `arrived` is to be drawn
static void redrawBar(Window *shown);

static Rectangle fieldFrame(const Window *shown) { return (Rectangle){ FIELD_LEFT, 8, shown->width - FIELD_LEFT - 10, 28 }; }
static void leaveField(void) { fieldIsActive = replacesAll = 0; setField(&field, address); redrawBar(window); }
static void enterField(void) { fieldIsActive = replacesAll = 1; setField(&field, address); redrawBar(window); }

static void goToField(void) {
    tellPageText(X51WebGo, field.text, strlen(field.text));
    fieldIsActive = replacesAll = 0;
    redrawBar(window);
}

static void typeInField(uint32_t usage, uint32_t modifiers) {
    char typed[8];
    if (usage == 0x28 || usage == 0x58) { goToField(); return; }
    if (usage == 0x29 || usage == 0x2B) { leaveField(); return; }
    if (replacesAll && (usage == 0x2A || usage == 0x4C || (textForKey(usage, modifiers, typed) == 1 && typed[0] >= ' '))) setField(&field, "");
    replacesAll = 0;
    editField(&field, usage, modifiers);
    redrawBar(window);
}

// MARK: - Showing it

static Rectangle arrived;               // the part of the page that is new in the window
static int hasPicture;                  // the page has been seen; until then it is black

// A page that a GPU draws all of, as a game, gets the window's picture in turns with three others, and the display shows them itself:
// nothing is copied then. One is on the screen, one will be next, one is on its way there, and the oldest, the first here, is drawn.
#define SPARES 3
static Surface spares[SPARES];
static int swapPause;                   // pictures until it is tried again
static int isPictureReady;              // but the one before has to be shown first
static unsigned barNumber = 1;          // of what is in the toolbar now,
static struct { uint32_t share; unsigned number; } bars[SPARES + 1];     // and which one a surface has

static int canUse(const Surface *spare) { return spare->memory && spare->width == window->width && spare->height == window->height && spare->scale == window->surface.scale; }
static void stopSwapping(int pause) {
    for (int index = 0; index < SPARES; index++) releaseSurface(&spares[index]);
    window->isDirect = 0;
    swapPause = pause;
}
static void startSwapping(void) {
    for (int index = 0; index < SPARES; index++) {
        spares[index] = createSurfaceAt(window->width, window->height, 4, window->surface.scale);
        if (!spares[index].memory) { stopSwapping(600); return; }
    }
}
static unsigned *barOf(uint32_t share) {
    static int oldest;
    for (int index = 0; index <= SPARES; index++) if (bars[index].share == share) return &bars[index].number;
    oldest = (oldest + 1) % (SPARES + 1);
    bars[oldest].share = share;
    bars[oldest].number = 0;
    return &bars[oldest].number;
}

static void takePicture(int isWhole) {
    if (spares[0].memory && !canUse(&spares[0])) stopSwapping(0);
    const Surface *surface = spares[0].memory && !isWhole ? &spares[0] : &window->surface;
    int scale = surface->scale;
    tellPage((struct X51WebMessage){ .kind = X51WebTakePicture, .value = (uint32_t)(isWhole || surface != &window->surface), .width = window->width * scale, .height = (window->height - TOOLBAR_HEIGHT) * scale,
                                     .share = surface->share, .byteOffset = (uint32_t)(TOOLBAR_HEIGHT * scale) * surface->bytesPerRow, .bytesPerRow = surface->bytesPerRow });
}

// The page has drawn in that one. 0: the window has another size by now.
static int adoptPicture(const struct X51WebMessage *message) {
    int isOther = message->share && message->share != window->surface.share, isFull = message->value != 0;
    if (isOther) {
        if (!spares[0].memory || message->share != spares[0].share || !canUse(&spares[0])) return 0;
        Surface before = window->surface;
        window->surface = spares[0];
        memmove(spares, spares + 1, (SPARES - 1) * sizeof spares[0]);
        spares[SPARES - 1] = before;
    }
    window->isDirect = isOther && isFull;
    if (spares[0].memory && !isFull) stopSwapping(60);
    else if (!spares[0].memory && isFull && window->canBeDirect && --swapPause <= 0) startSwapping();
    return 1;
}
static void takeNext(Window *shown) { if (isPictureReady && (spares[0].memory || (!shown->needsEverything && isEmpty(arrived)))) { isPictureReady = 0; takePicture(0); } }

static void hearPage(const struct X51WebMessage *message);

// Until the whole page is in the window. The desktop shows the window as it was meanwhile.
static void awaitPicture(void) {
    uint32_t start = x51Milliseconds();
    int left, scale = window->surface.scale;
    while ((left = PICTURE_PATIENCE - (int)(x51Milliseconds() - start)) > 0) {
        struct X51PollEntry entry = { page, X51_POLL_READ, 0 };
        if (x51Poll(&entry, 1, left) <= 0 || read(page, &incoming, sizeof incoming) != sizeof incoming) return;  // readPage finds out that it has ended
        hearPage(&incoming);
        if (incoming.kind == X51WebPictureTaken && incoming.width == window->width * scale && incoming.height == (window->height - TOOLBAR_HEIGHT) * scale) return;
    }
}

static void drawBrowser(Window *shown) {
    Rectangle frame = fieldFrame(shown);
    if (shown->needsEverything) {
        const Surface *before = &shown->before;
        int keepsPicture = IS_OWN_ENGINE && page >= 0 && before->memory && before->scale == shown->surface.scale;
        uint32_t paper = page < 0 || hasPicture ? 0xFFF6F8FB : 0xFF000000;
        if (keepsPicture) paper = bigEndian(((const uint32_t *)before->memory)[(uint32_t)(TOOLBAR_HEIGHT * before->scale) * (before->bytesPerRow / 4)]) | 0xFF000000;  // as the page's corner
        fill(&shown->surface, 0, TOOLBAR_HEIGHT, shown->width, shown->height - TOOLBAR_HEIGHT, paper);
        if (keepsPicture) placeSurface(X51DrawCopy, before, &shown->surface, 0, 0);     // for a page that takes longer
        if (page < 0) drawText(&textFont, &shown->surface, 24, TOOLBAR_HEIGHT + 24, trouble, COLOR_EDGE);
        finishDrawing();        // the picture comes at once, over this
        takePicture(1);
        if (keepsPicture) awaitPicture();
    } else if (isPictureOnly) {
        shown->changed = arrived;
        arrived = (Rectangle){ 0, 0, 0, 0 };
        isPictureOnly = 0;
        if (*barOf(shown->surface.share) == barNumber) return;
        shown->changed = unionOf((Rectangle){ 0, 0, shown->width, TOOLBAR_HEIGHT }, shown->changed);
    } else {
        shown->changed = unionOf((Rectangle){ 0, 0, shown->width, TOOLBAR_HEIGHT }, arrived);
    }
    arrived = (Rectangle){ 0, 0, 0, 0 };
    isPictureOnly = 0;
    *barOf(shown->surface.share) = barNumber;
    drawGradient(&shown->surface, 0, 0, shown->width, TOOLBAR_HEIGHT, COLOR_PAPER_RAISED, COLOR_PAPER);
    fill(&shown->surface, 0, TOOLBAR_HEIGHT - 1, shown->width, 1, COLOR_EDGE);
    drawField(&shown->surface, frame, &field, fieldIsActive && shown->isFocused, replacesAll);
    if (shownProgress < 100) fill(&shown->surface, 0, TOOLBAR_HEIGHT - 3, (int)(shown->width * shownProgress / 100), 2, COLOR_PROGRESS);
}

static void redrawBar(Window *shown) { isPictureOnly = 0; barNumber++; redrawWindow(shown); }

static struct WindowMessage sight;      // the last WindowSight

// The computer underneath shows the page itself wherever nothing is in front of it.
static void tellPlace(void) {
    int scale = window->surface.scale, height = window->height - TOOLBAR_HEIGHT, count = 0;
    struct WindowCover covers[WINDOW_COVER_LIMIT];
    struct X51WebCover parts[WINDOW_COVER_LIMIT + 2];
    memcpy(covers, sight.text, sizeof covers);
    for (uint32_t index = 0; index < sight.detail; index++) {
        Rectangle part = intersection((Rectangle){ covers[index].x, covers[index].y - TOOLBAR_HEIGHT, covers[index].width, covers[index].height }, (Rectangle){ 0, 0, window->width, height });
        if (!isEmpty(part)) parts[count++] = (struct X51WebCover){ (int16_t)(part.x * scale), (int16_t)(part.y * scale), (int16_t)(part.width * scale), (int16_t)(part.height * scale) };
    }
    struct X51WebMessage message = { .kind = X51WebPlace, .value = (uint32_t)(sight.height * scale), .x = sight.x * scale, .y = (sight.y + TOOLBAR_HEIGHT) * scale,
                                     .width = (int32_t)sight.value, .height = count > 0 };
    parts[count++] = (struct X51WebCover){ (int16_t)((window->width - GRIP_SIZE) * scale), (int16_t)((height - GRIP_SIZE) * scale), (int16_t)(GRIP_SIZE * scale), (int16_t)(GRIP_SIZE * scale) };
    parts[count++] = (struct X51WebCover){ 0, (int16_t)((height - GRIP_SIZE) * scale), (int16_t)(GRIP_SIZE * scale), (int16_t)(GRIP_SIZE * scale) };
    message.textLength = (uint32_t)count * sizeof parts[0];
    memcpy(message.text, parts, message.textLength);
    tellPage(message);
}

static void takeSight(Window *shown, const struct WindowMessage *message) { sight = *message; tellPlace(); }

static void takeNewSize(Window *shown) {
    tellPage((struct X51WebMessage){ .kind = X51WebSetSize, .value = (uint32_t)shown->surface.scale, .width = shown->width, .height = shown->height - TOOLBAR_HEIGHT });
    tellPlace();
}

// MARK: - The pointer and the keys

static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static uint32_t lastPress;
    static int isHeld, clickCount, pressX, pressY;
    struct X51WebMessage message = { .x = x, .y = y - TOOLBAR_HEIGHT };
    if (kind == WindowPointerLeft && IS_OWN_ENGINE && !isHeld) { tellPage((struct X51WebMessage){ .kind = X51WebPointerMoved, .x = -1, .y = -1 }); return; }
    if (kind == WindowPointerMoved && (isHeld || y >= TOOLBAR_HEIGHT)) {
        message.kind = X51WebPointerMoved;
        message.value = (uint32_t)isHeld;
    } else if (kind == WindowButtonDown && button == 0) {
        uint32_t now = x51Milliseconds();
        int isRepeated = now - lastPress < DOUBLE_CLICK_MILLISECONDS && abs(x - pressX) < 5 && abs(y - pressY) < 5;
        lastPress = now; pressX = x; pressY = y;
        if (y < TOOLBAR_HEIGHT) {       // one click more puts the caret there, a double click takes the whole address
            if (x < FIELD_LEFT) return;
            if (fieldIsActive) {
                replacesAll = isRepeated;
                if (!isRepeated) clickField(&field, fieldFrame(shown), x);
                redrawBar(shown);
            } else enterField();
            return;
        }
        if (fieldIsActive) leaveField();
        clickCount = isRepeated ? clickCount + 1 : 1;
        isHeld = 1;
        message.kind = X51WebButtonDown;
        message.value = (uint32_t)clickCount;
    } else if (kind == WindowButtonUp && button == 0 && isHeld) {
        isHeld = 0;
        message.kind = X51WebButtonUp;
        message.value = (uint32_t)clickCount;
    } else return;
    tellPage(message);
}

static void pressKey(Window *shown, uint32_t usage, uint32_t modifiers) {
    struct X51WebMessage message = { .kind = X51WebKey, .value = usage, .x = (int32_t)modifiers };
    if (modifiers & X51_MODIFIER_COMMAND) return;
    if (fieldIsActive) { typeInField(usage, modifiers); return; }
    int length = textForKey(usage, modifiers, message.text);
    if (length == 1) message.textLength = 1;    // the others are keys to the page, not text
    tellPage(message);
}

static void releaseKey(Window *shown, uint32_t usage) { tellPage((struct X51WebMessage){ .kind = X51WebKeyUp, .value = usage }); }
static void changeFocus(Window *shown) { if (IS_OWN_ENGINE && !shown->isFocused) releaseKey(shown, 0); redrawBar(shown); }

static void scrollFinely(Window *shown, int lines, int points) { tellPage((struct X51WebMessage){ .kind = X51WebScroll, .value = (uint32_t)lines, .x = points }); }
static void scrollPage(Window *shown, int lines) { tellPage((struct X51WebMessage){ .kind = X51WebScroll, .value = (uint32_t)lines }); }

// MARK: - Files from the web, into Downloads

static char downloadPath[X51_LONGEST_PATH], downloadName[96];
static int download = -1;

static void beginDownload(const char *name) {
    const char *home = getenv("HOME");
    char directory[256], shortName[80];
    snprintf(directory, sizeof directory, "%.200s/Downloads", home ? home : "/Home");
    mkdir(directory, 0755);
    while (*name == '.') name++;
    strlcpy(shortName, *name ? name : "download", sizeof shortName);
    const char *dot = strrchr(shortName, '.');
    int stem = dot && dot != shortName ? (int)(dot - shortName) : (int)strlen(shortName);
    for (int number = 1; number < 1000; number++) {
        if (number == 1) strlcpy(downloadName, shortName, sizeof downloadName);
        else snprintf(downloadName, sizeof downloadName, "%.*s %d%s", stem, shortName, number, shortName + stem);
        snprintf(downloadPath, sizeof downloadPath, "%s/%s", directory, downloadName);
        download = open(downloadPath, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (download >= 0 || errno != EEXIST) break;
    }
    if (download < 0) showNotice("The file could not be saved", strerror(errno));
}

static void continueDownload(const struct X51WebMessage *message) {
    char text[160];
    if (download < 0) return;
    int isWritten = write(download, message->text, message->textLength) == (ssize_t)message->textLength;
    if (isWritten && message->value) return;
    close(download);
    download = -1;
    if (isWritten) snprintf(text, sizeof text, "%s is in Downloads.", downloadName);
    else { unlink(downloadPath); snprintf(text, sizeof text, "There is no room for %s.", downloadName); }
    showNotice(isWritten ? "Downloaded" : "The file could not be saved", text);
}

// MARK: - What the page says

static MenuItem *back, *forward, *scripts;

static void keepCopiedText(const struct X51WebMessage *message) {
    static char *text;
    static size_t length;
    char *longer = realloc(text, length + message->textLength);
    if (longer) { text = longer; memcpy(text + length, message->text, message->textLength); length += message->textLength; }
    if (message->value) return;
    if (length) copyToClipboard(text, (int)length);
    free(text);
    text = NULL;
    length = 0;
}

static void answerPage(int choice) { tellPage((struct X51WebMessage){ .kind = X51WebAnswer, .value = choice == 0 }); }

static uint32_t lastGlide;
static int isGliding;

static void glideProgress(void) {
    uint32_t now = x51Milliseconds();
    double elapsed = now - lastGlide;
    lastGlide = now;
    shownProgress += (progress - shownProgress) * elapsed / (elapsed + PROGRESS_GLIDE);
    if (progress - shownProgress < 0.3) {
        shownProgress = progress;
        isGliding = 0;
        stopRepeating(glideProgress);
    }
    redrawBar(window);
}

static void setProgress(int percent) {
    progress = percent;
    if (progress < shownProgress) shownProgress = 0;    // another page
    if (progress > shownProgress && !isGliding) {
        isGliding = 1;
        lastGlide = x51Milliseconds();
        repeatEvery(PROGRESS_STEP, glideProgress);
    }
    redrawBar(window);
}

static void hearPage(const struct X51WebMessage *message) {
    static const char *const labels[] = { "OK", "Cancel" };
    char text[X51_LONGEST_PATH];
    snprintf(text, sizeof text, "%.*s", (int)message->textLength, message->text);
    switch (message->kind) {
    case X51WebTitle: retitleWindow(window, text[0] ? text : APP_NAME); break;
    case X51WebAddress:
        strlcpy(address, strcmp(text, "about:blank") ? text : "", sizeof address);
        if (address[0]) rememberWindow(window, address);
        if (!fieldIsActive) setField(&field, address);
        redrawBar(window);
        break;
    case X51WebProgress: setProgress((int)message->value); break;
    case X51WebHistory:
        back->isDisabled = !(message->value & 1);
        forward->isDisabled = !(message->value & 2);
        redrawMenu(back->menu);
        break;
    case X51WebPictureReady:
        // Without a spare, the window server still reads this share until WindowShown.
        if (spares[0].memory ? window->awaitsShown && window->isStale : window->awaitsShown || window->needsEverything || !isEmpty(arrived)) isPictureReady = 1;
        else if (window->isOpen) takePicture(0);
        break;
    case X51WebPictureTaken:
        if (message->width && adoptPicture(message)) {
            hasPicture = 1;
            int scale = window->surface.scale, left = message->x / scale, top = message->y / scale;
            int right = (message->x + message->width + scale - 1) / scale, bottom = (message->y + message->height + scale - 1) / scale;
            arrived = unionOf(arrived, (Rectangle){ left, top + TOOLBAR_HEIGHT, right - left, bottom - top });
            if (!window->isStale) isPictureOnly = 1;
            redrawWindow(window);
        }
        break;
    case X51WebDownload: beginDownload(text); break;
    case X51WebDownloadData: continueDownload(message); break;
    case X51WebCopiedText: keepCopiedText(message); break;
    case X51WebQuestion: askQuestion(message->value ? "The page asks" : "The page says", text, labels, message->value ? 2 : 1, answerPage); break;
    default: break;
    }
}

static void readPage(int descriptor) {
    for (int count = 0; count < 64; count++) {
        struct X51PollEntry entry = { descriptor, X51_POLL_READ, 0 };   // reading X51's own program would wait
        if (x51Poll(&entry, 1, 0) <= 0) return;
        if (read(descriptor, &incoming, sizeof incoming) == sizeof incoming) { hearPage(&incoming); continue; }
        if (!IS_OWN_ENGINE) return;
        watchDescriptor(page, NULL);
        close(page);
        page = -1;
        trouble = "This page was too much for the browser. Reload tries it again.";
        setProgress(100);
        window->needsEverything = 1;
        return;
    }
}

// MARK: - Who draws the page

// Starts X51's own program and waits until it has come to its port.
static int startOwnEngine(void) {
    char port[24];
    snprintf(port, sizeof port, "webpage%d", (int)getpid());
    int published = x51PublishPort(port), connected = -1;
    if (published < 0) return -1;
    struct X51PollEntry entry = { published, X51_POLL_READ, 0 };
    if (launchProgramWith("/System/Programs/webpage", port) >= 0 && x51Poll(&entry, 1, 5000) > 0) connected = x51AcceptPort(published, 0);
    close(published);
    return connected;
}

static int openEngine(void) { return IS_OWN_ENGINE ? startOwnEngine() : open("/dev/web", O_RDWR | O_NONBLOCK | O_CLOEXEC); }

static void beginPage(const char *wanted) {
    hasPicture = IS_OWN_ENGINE;
    if (page < 0) return;
    takeNewSize(window);
    tellPageText(X51WebGo, wanted, strlen(wanted));
    watchDescriptor(page, readPage);
}

static void openPage(const char *wanted) {
    if (page >= 0) { watchDescriptor(page, NULL); close(page); }
    page = openEngine();
    beginPage(wanted);
}

// MARK: - The menu and the buttons

static void goBack(MenuItem *item) { tellPage((struct X51WebMessage){ .kind = X51WebGoBack }); }
static void goForward(MenuItem *item) { tellPage((struct X51WebMessage){ .kind = X51WebGoForward }); }
static void loadAgain(MenuItem *item) {
    if (page >= 0) { tellPage((struct X51WebMessage){ .kind = X51WebReload }); return; }
    openPage(address);
    window->needsEverything = 1;
    redrawBar(window);
}
static void stopLoading(MenuItem *item) { tellPage((struct X51WebMessage){ .kind = X51WebStop }); }
static void pressBack(Window *shown, Button *button) { goBack(NULL); }
static void pressForward(Window *shown, Button *button) { goForward(NULL); }
static void pressReload(Window *shown, Button *button) { if (progress < 100) stopLoading(NULL); else loadAgain(NULL); }

#define SIGN_WIDTH 2

static void drawBackSign(const Surface *surface, const Button *button, double x, double y) {
    drawLine(surface, x + 2.5, y - 5, x - 2.5, y, SIGN_WIDTH, COLOR_INK);
    drawLine(surface, x - 2.5, y, x + 2.5, y + 5, SIGN_WIDTH, COLOR_INK);
}

static void drawForwardSign(const Surface *surface, const Button *button, double x, double y) {
    drawLine(surface, x - 2.5, y - 5, x + 2.5, y, SIGN_WIDTH, COLOR_INK);
    drawLine(surface, x + 2.5, y, x - 2.5, y + 5, SIGN_WIDTH, COLOR_INK);
}

// An arrow in a circle, or a cross while the page loads and the button stops that.
static void drawReloadSign(const Surface *surface, const Button *button, double x, double y) {
    if (progress < 100) {
        drawLine(surface, x - 4, y - 4, x + 4, y + 4, SIGN_WIDTH, COLOR_INK);
        drawLine(surface, x - 4, y + 4, x + 4, y - 4, SIGN_WIDTH, COLOR_INK);
        return;
    }
    x -= 0.5;
    drawArc(surface, x, y, 6, M_PI * 0.1, M_PI * 1.75, SIGN_WIDTH, COLOR_INK);
    drawLine(surface, x + 4.24, y - 4.24, x + 7, y - 1.5, SIGN_WIDTH, COLOR_INK);
    drawLine(surface, x + 7, y - 6, x + 7, y - 1.5, SIGN_WIDTH, COLOR_INK);
    drawLine(surface, x + 7, y - 1.5, x + 2.5, y - 1.5, SIGN_WIDTH, COLOR_INK);
}

static void openAnother(MenuItem *item) { launchProgram("/Apps/" APP_NAME); }
static void chooseAddress(MenuItem *item) { enterField(); }
static void closeBrowser(MenuItem *item) { closeWindow(window); }

// Whether pages run theirs.
static void changeScripts(MenuItem *item) {
    if (item->isChecked) saveSetting(APP_NAME, "scripts", "off"); else forgetSetting(APP_NAME, "scripts");
    item->isChecked = !item->isChecked;
    openPage(address);
    back->isDisabled = forward->isDisabled = 1;
    redrawMenu(item->menu);
    window->needsEverything = 1;
    redrawBar(window);
}

// And what else sites keep. What WebKit has is the Mac's.
static void clearCookies(MenuItem *item) {
    char path[256], file[600];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%.200s/.desktop/Cookies", home ? home : "/Home");
    unlink(path);
    snprintf(path, sizeof path, "%.200s/.desktop/Sites", home ? home : "/Home");
    for (int count = 1; count;) { // a folder that changes while it is read is read again
        DIR *folder = opendir(path);
        count = 0;
        for (struct dirent *entry; folder && (entry = readdir(folder));) {
            snprintf(file, sizeof file, "%s/%s", path, entry->d_name);
            if (entry->d_name[0] != '.' && unlink(file) == 0) count++;
        }
        if (folder) closedir(folder);
    }
}

static void edit(MenuItem *item) {
    if (!fieldIsActive) { tellPage((struct X51WebMessage){ .kind = X51WebEdit, .value = (uint32_t)item->tag }); return; }
    if (item->tag == X51WebCopy || item->tag == X51WebCut) copyToClipboard(field.text, (int)strlen(field.text));
    if (item->tag == X51WebCut) setField(&field, "");
    if (item->tag == X51WebUndo) setField(&field, address);
    replacesAll = item->tag == X51WebSelectAll || item->tag == X51WebCopy;
    redrawBar(window);
}

static void paste(MenuItem *item) {
    int length;
    char *text = readClipboard(&length);
    if (!text) return;
    if (fieldIsActive) {
        char pasted[X51_LONGEST_PATH];
        snprintf(pasted, sizeof pasted, "%.*s", (int)strcspn(text, "\n") < length ? (int)strcspn(text, "\n") : length, text);
        if (replacesAll) setField(&field, pasted);
        else for (const char *from = pasted; *from; from++) {
            int end = (int)strlen(field.text);
            if (end + 1 >= (int)sizeof field.text) break;
            memmove(field.text + field.caret + 1, field.text + field.caret, (size_t)(end - field.caret + 1));
            field.text[field.caret++] = *from;
        }
        replacesAll = 0;
        redrawBar(window);
    } else for (int start = 0; start < length;) {
        int part = length - start;
        if (part > (int)sizeof incoming.text) {
            part = (int)sizeof incoming.text;
            while (part > 1 && (text[start + part] & 0xC0) == 0x80) part--;    // a letter stays whole
        }
        tellPageText(X51WebInsertText, text + start, (size_t)part);
        start += part;
    }
    free(text);
}

static void prepareMenu(void) {
    static const struct { const char *title; char key; enum X51WebEditAction action; } edits[] = {
        { "Undo", 'z', X51WebUndo }, { "Cut", 'x', X51WebCut }, { "Copy", 'c', X51WebCopy }, { "Select All", 'a', X51WebSelectAll }
    };
    Menu *menu = createMainMenu(APP_NAME, IS_OWN_ENGINE ? "Pages of the web, drawn by X51." : "Pages of the web."), *pages = addSubmenu(menu, "Page"), *editing = addSubmenu(menu, "Edit");
    if (IS_OWN_ENGINE) {
        addAboutLink("Play Crazy Taxi, the video game", "https://ct.gokart.games/");
        addAboutLink("SH-4 engine: checked against Francesc Montserrat's simulator", "https://github.com/fmontserrat");
    }
    addMenuItem(pages, "New Window", 'n', openAnother);
    addMenuItem(pages, "Address", 'l', chooseAddress);
    back = addMenuItem(pages, "Back", '[', goBack);
    forward = addMenuItem(pages, "Forward", ']', goForward);
    back->isDisabled = forward->isDisabled = 1;
    addMenuItem(pages, "Reload", 'r', loadAgain);
    addMenuItem(pages, "Stop", '.', stopLoading);
    addMenuItem(pages, "Close", 'w', closeBrowser);
    if (IS_OWN_ENGINE) {
        char setting[16] = "";
        loadSetting(APP_NAME, "scripts", setting, sizeof setting);
        scripts = addMenuItem(pages, "Run Scripts", 0, changeScripts);
        scripts->isChecked = strcmp(setting, "off") != 0;
        addMenuItem(pages, "Clear Cookies", 0, clearCookies);
    }
    for (int index = 0; index < 4; index++) addMenuItem(editing, edits[index].title, edits[index].key, edit)->tag = (int)edits[index].action;
    addMenuItem(editing, "Paste", 'v', paste);
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
}

int main(int count, char **arguments) {
    page = openEngine();
    // Where nothing underneath draws pages the other app shows them.
    if (!IS_OWN_ENGINE && page < 0 && errno == EIO) return launchProgramWith("/Apps/StrataSphere", count > 1 ? arguments[1] : NULL) < 0;
    startApplication(APP_NAME);
    struct X51DisplayInformation display = readDisplay();
    int width = (int)display.width * 3 / 4, height = (int)display.height * 3 / 4;
    window = createWindow(APP_NAME, width < 1600 ? width : 1600, height < 1100 ? height : 1100, WindowStyleResizable);
    rememberWindow(window, count > 1 ? arguments[1] : "");
    window->smallestWidth = 360;
    window->smallestHeight = 240;
    window->draw = drawBrowser;
    window->resized = takeNewSize;
    window->pointerEvent = usePointer;
    window->keyPressed = pressKey;
    if (IS_OWN_ENGINE) window->keyReleased = releaseKey;
    if (IS_OWN_ENGINE) window->scrolledFinely = scrollFinely; else window->scrolled = scrollPage;
    window->focusChanged = changeFocus;
    window->sightChanged = takeSight;
    window->shown = takeNext;
    addButton(window, 10, 8, 32, 28, "Back", pressBack)->drawSign = drawBackSign;
    addButton(window, 46, 8, 32, 28, "Forward", pressForward)->drawSign = drawForwardSign;
    addButton(window, 82, 8, 32, 28, "Reload", pressReload)->drawSign = drawReloadSign;
    prepareMenu();
    beginPage(count > 1 ? arguments[1] : "");
    runApplication();
    return 0;
}
