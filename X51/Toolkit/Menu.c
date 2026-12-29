// Menus. Each menu in sight is a window of its own: the main menu, one hanging from an item,
// or one torn off. The window server moves them; what they hold and do is decided here.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"

#define ROW_HEIGHT 24
#define TEXT_START 13
#define MARK_SPACE 14       // for the dot before an item that is on
#define END_SPACE 34        // for a key or an arrow
#define OPTION_SPACE 20     // for the Option key before it

// What one menu window shows.
typedef struct { Menu *menu; MenuItem *underPointer; } Panel;

static Menu *mainMenu;
static char programName[WINDOW_LONGEST_TITLE + 1];
static int buttonIsHeld;            // pressed in a menu
static MenuItem *openWhenPressed;   // an item pressed while its menu was open: letting go closes it

// MARK: - Settings

static int settingsPath(char path[128], const char *owner, int makes) {
    const char *home = getenv("HOME");
    if (!home || strlen(home) + strlen(owner) > 100) return 0;
    snprintf(path, 128, "%s/.desktop", home);
    if (makes) mkdir(path, 0755);
    snprintf(path, 128, "%s/.desktop/%s", home, owner);
    if (makes) {
        int descriptor = open(path, O_WRONLY | O_CREAT, 0644);
        if (descriptor < 0) return 0;
        close(descriptor);
    }
    return 1;
}

int loadSetting(const char *owner, const char *name, char *value, int capacity) {
    char path[128];
    if (!settingsPath(path, owner, 0)) return -X51ErrorNotFound;
    int length = x51GetAttribute(path, name, value, (size_t)capacity - 1);
    value[length < 0 ? 0 : length < capacity ? length : capacity - 1] = 0;
    return length;
}

void saveSetting(const char *owner, const char *name, const char *value) {
    char path[128];
    int status = settingsPath(path, owner, 1) ? x51SetAttribute(path, name, value, strlen(value)) : -X51ErrorNotFound;
    if (status < 0) fprintf(stderr, "%s: setting %s not kept: %s\n", owner, name, strerror(-status));
}

void forgetSetting(const char *owner, const char *name) {
    char path[128];
    if (settingsPath(path, owner, 0)) x51RemoveAttribute(path, name);
}

// MARK: - What is in them

static Menu *createMenu(const char *title, Menu *parent) {
    Menu *menu = calloc(1, sizeof *menu);
    if (!menu) { fprintf(stderr, "menu: %s\n", strerror(X51ErrorOutOfMemory)); exit(1); }
    strlcpy(menu->title, title, sizeof menu->title);
    menu->parent = parent;
    return menu;
}

MenuItem *addMenuItem(Menu *menu, const char *title, char key, void (*action)(MenuItem *item)) {
    MenuItem *item = calloc(1, sizeof *item), **link = &menu->items;
    if (!item) { fprintf(stderr, "menu: %s\n", strerror(X51ErrorOutOfMemory)); exit(1); }
    strlcpy(item->title, title, sizeof item->title);
    item->key = key;
    item->action = action;
    item->menu = menu;
    while (*link) link = &(*link)->next;
    *link = item;
    return item;
}

Menu *addSubmenu(Menu *menu, const char *title) {
    MenuItem *item = addMenuItem(menu, title, 0, NULL);
    item->submenu = createMenu(title, menu);
    return item->submenu;
}

void redrawMenu(Menu *menu) {
    if (menu->attached) redrawWindow(menu->attached);
    if (menu->standing) redrawWindow(menu->standing);
}

// MARK: - Their windows

static void drawKey(const Surface *surface, int x, int y) {
    fill(surface, x, y, 18, 17, COLOR_EDGE)->cornerRadius = 4;
    drawGradient(surface, x + 1, y, 16, 15, 0xFF5A6A84, 0xFF46546B)->cornerRadius = 3;
}

static void drawMenu(Window *window) {
    const Panel *panel = window->context;
    const Surface *surface = &window->surface;
    int y = 0;
    for (MenuItem *item = panel->menu->items; item; item = item->next, y += ROW_HEIGHT) {
        int isLit = item == panel->underPointer || (item->submenu && item->submenu->attached && item->submenu->attached->hangsFrom == window->number);
        uint32_t ink = item->isDisabled ? 0xFF6B7789 : isLit ? 0xFFFFFFFF : COLOR_INK;
        if (isLit) drawGradient(surface, 0, y, window->width, ROW_HEIGHT, 0xFF5590D0, 0xFF32639C);
        else drawGradient(surface, 0, y, window->width, ROW_HEIGHT, 0xFF34425A, 0xFF2B374B);
        fill(surface, 0, y, window->width, 1, isLit ? 0xFF6BA2DC : 0xFF45556F);
        fill(surface, 0, y + ROW_HEIGHT - 1, window->width, 1, COLOR_EDGE);
        if (item->isChecked) fill(surface, 9, y + ROW_HEIGHT / 2 - 4, 8, 8, COLOR_ACCENT_WARM)->cornerRadius = 4;
        drawText(&smallFont, surface, TEXT_START + MARK_SPACE, y + (ROW_HEIGHT - smallFont.cellHeight) / 2, item->title, ink);
        int right = window->width - 11;
        if (item->submenu) {
            drawLine(surface, right - 5, y + 7, right, y + 11.5, 1.8, ink);
            drawLine(surface, right, y + 11.5, right - 5, y + 16, 1.8, ink);
        } else if (item->key) { // a little key with its letter
            char letter[2] = { (char)(item->key - 'a' + 'A'), 0 };
            drawKey(surface, right - 14, y + 3);
            drawText(&smallFont, surface, right - 5 - textWidth(&smallFont, letter) / 2 + 1, y + 1, letter, COLOR_INK);
            if (item->needsOption) { // the sign on that key: a line that steps down, and a short one
                int left = right - 14 - OPTION_SPACE;
                drawKey(surface, left, y + 3);
                drawLine(surface, left + 4, y + 7.5, left + 7, y + 7.5, 1.3, COLOR_INK);
                drawLine(surface, left + 7, y + 7.5, left + 11, y + 13.5, 1.3, COLOR_INK);
                drawLine(surface, left + 11, y + 13.5, left + 14, y + 13.5, 1.3, COLOR_INK);
                drawLine(surface, left + 10, y + 7.5, left + 14, y + 7.5, 1.3, COLOR_INK);
            }
        }
    }
}

static int widthOf(const Menu *menu) {
    int width = textWidth(&boldFont, menu->title) + 44;
    for (const MenuItem *item = menu->items; item; item = item->next) {
        int needed = TEXT_START + MARK_SPACE + textWidth(&smallFont, item->title) + 12 + (item->submenu || item->key ? END_SPACE : 0) + (item->needsOption ? OPTION_SPACE : 0);
        if (needed > width) width = needed;
    }
    return width;
}

static void closeAttached(Menu *menu);

static void closePanel(Window *window) {
    Panel *panel = window->context;
    Menu *menu = panel->menu;
    // Whatever hangs from this window goes with it.
    for (MenuItem *item = menu->items; item; item = item->next) {
        if (item->submenu && item->submenu->attached && item->submenu->attached->hangsFrom == window->number) closeAttached(item->submenu);
    }
    if (menu->attached == window) menu->attached = NULL;
    if (menu->standing == window) menu->standing = NULL;
    free(panel);
    closeWindow(window);
    if (menu->parent) redrawMenu(menu->parent);
}

static void closeAttached(Menu *menu) { if (menu->attached) closePanel(menu->attached); }

static void closeAllAttached(Menu *menu) {
    for (MenuItem *item = menu->items; item; item = item->next) if (item->submenu) { closeAllAttached(item->submenu); closeAttached(item->submenu); }
}

static void placeName(const Menu *menu, char name[48]) { snprintf(name, 48, "menu.%s", menu->title); }

static void putAway(Window *window) {
    Panel *panel = window->context;
    if (panel->menu->standing == window) { char name[48]; placeName(panel->menu, name); forgetSetting(programName, name); }
    closePanel(window);
}

static void rememberPlace(Window *window, int x, int y) {
    Panel *panel = window->context;
    if (panel->menu == mainMenu || panel->menu->standing != window) return; // the server knows the main menu's
    char name[48], place[32];
    placeName(panel->menu, name);
    snprintf(place, sizeof place, "%d %d", x, y);
    saveSetting(programName, name, place);
}

static void standAlone(Window *window) {
    Panel *panel = window->context;
    Menu *menu = panel->menu;
    if (menu->standing) closePanel(menu->standing); // this one takes its place
    menu->attached = NULL;
    menu->standing = window;
    window->hangsFrom = 0;
    if (menu->parent) redrawMenu(menu->parent);
}

static void followPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button);

static Window *openPanel(Menu *menu, unsigned style) {
    int count = 0;
    for (MenuItem *item = menu->items; item; item = item->next) count++;
    Window *window = createWindow(menu->title, widthOf(menu), count * ROW_HEIGHT, WindowStyleMenu | style);
    Panel *panel = calloc(1, sizeof *panel);
    if (!panel) { fprintf(stderr, "menu: %s\n", strerror(X51ErrorOutOfMemory)); exit(1); }
    panel->menu = menu;
    window->context = panel;
    window->isAuxiliary = 1;
    window->draw = drawMenu;
    window->pointerEvent = followPointer;
    window->closeWanted = putAway;
    window->tornOff = standAlone;
    window->moved = rememberPlace;
    return window;
}

// MARK: - Choosing

static MenuItem *itemAt(const Window *window, int x, int y, int *row) {
    const Panel *panel = window->context;
    if (x < 0 || x >= window->width || y < 0) return NULL;
    MenuItem *item = panel->menu->items;
    for (*row = 0; item && *row < y / ROW_HEIGHT; (*row)++) item = item->next;
    return item && !item->isDisabled ? item : NULL;
}

static void lightUp(Window *window, MenuItem *item) {
    Panel *panel = window->context;
    if (panel->underPointer == item) return;
    panel->underPointer = item;
    redrawWindow(window);
}

// The held pointer is on `item`: its menu opens, and what hung from the others closes.
static void enterItem(Window *window, MenuItem *item, int row) {
    const Panel *panel = window->context;
    if (!item) return;
    for (MenuItem *other = panel->menu->items; other; other = other->next) {
        if (other->submenu && other->submenu->attached && (other != item || other->submenu->attached->hangsFrom != window->number)) closeAttached(other->submenu);
    }
    if (!item->submenu || item->submenu->attached) return;
    Window *attached = openPanel(item->submenu, WindowStyleStays | WindowStyleAttached);
    attached->hangsFrom = window->number;
    attached->y = row * ROW_HEIGHT;
    item->submenu->attached = attached;
    redrawWindow(window);
}

static void followPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    int row = 0;
    MenuItem *item = kind == WindowPointerLeft ? NULL : itemAt(window, x, y, &row);
    lightUp(window, item);
    if (kind == WindowButtonDown && button == 0) {
        buttonIsHeld = 1;
        openWhenPressed = item && item->submenu && item->submenu->attached && item->submenu->attached->hangsFrom == window->number ? item : NULL;
        enterItem(window, item, row);
    } else if (kind == WindowPointerMoved && buttonIsHeld) {
        if (item != openWhenPressed) openWhenPressed = NULL;
        enterItem(window, item, row);
    } else if (kind == WindowButtonUp && button == 0 && buttonIsHeld) {
        buttonIsHeld = 0;
        if (item && item->submenu) {
            if (item == openWhenPressed) closeAttached(item->submenu);
            return; // it stays, for a click or to be torn off
        }
        closeAllAttached(mainMenu); // `window` may be gone now
        if (item && item->action) item->action(item);
    }
}

static MenuItem *findKey(const Menu *menu, char key, int hasOption) {
    for (MenuItem *item = menu->items; item; item = item->next) {
        MenuItem *found = item->submenu ? findKey(item->submenu, key, hasOption) : item->key == key && item->needsOption == hasOption && !item->isDisabled ? item : NULL;
        if (found) return found;
    }
    return NULL;
}

int performMenuKey(uint32_t usage, uint32_t modifiers) {
    char text[8];
    if (!mainMenu || textForKey(usage, 0, text) != 1) return 0;
    MenuItem *item = modifiers & X51_MODIFIER_OPTION ? findKey(mainMenu, text[0], 1) : NULL;
    if (!item) item = findKey(mainMenu, text[0], 0);
    if (!item || !item->action) return 0;
    closeAllAttached(mainMenu);
    item->action(item);
    return 1;
}

// MARK: - The main menu

static const char *programDescription;
static Window *aboutWindow;
static Surface programIcon;         // from when it is first shown
static struct { const char *text, *address; } aboutLinks[4];
static int aboutLinkCount;

#define ABOUT_LEFT 104
#define ABOUT_HEIGHT 108
#define ABOUT_LINK_HEIGHT 44        // the text, and the address under it

void addAboutLink(const char *text, const char *address) {
    if (aboutLinkCount == sizeof aboutLinks / sizeof aboutLinks[0]) return;
    aboutLinks[aboutLinkCount].text = text;
    aboutLinks[aboutLinkCount++].address = address;
}

static void drawAbout(Window *window) {
    const Surface *surface = &window->surface;
    fill(surface, 0, 0, window->width, window->height, COLOR_PAPER);
    if (programIcon.memory) placeSurface(X51DrawBlend, &programIcon, surface, 22, 22);
    drawText(&textFont, surface, 104, 20, programName, COLOR_INK);
    drawText(&smallFont, surface, 104, 46, programDescription, COLOR_INK);
    drawText(&smallFont, surface, 104, 68, "X51 1.0", COLOR_INK_QUIET);
    for (int index = 0; index < aboutLinkCount; index++) {
        int y = ABOUT_HEIGHT - 8 + index * ABOUT_LINK_HEIGHT;
        drawText(&smallFont, surface, ABOUT_LEFT, y, aboutLinks[index].text, COLOR_INK);
        drawText(&smallFont, surface, ABOUT_LEFT, y + 18, aboutLinks[index].address, COLOR_ACCENT);
        fill(surface, ABOUT_LEFT, y + 18 + smallFont.cellHeight - 2, textWidth(&smallFont, aboutLinks[index].address), 1, COLOR_ACCENT);
    }
}

static void clickAbout(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    if (kind != WindowButtonUp || button != 0) return;
    for (int index = 0; index < aboutLinkCount; index++) {
        int top = ABOUT_HEIGHT - 8 + index * ABOUT_LINK_HEIGHT + 18;
        if (y >= top && y < top + smallFont.cellHeight && x >= ABOUT_LEFT && x < ABOUT_LEFT + textWidth(&smallFont, aboutLinks[index].address)) launchProgramWith("/Apps/StrataSphere", aboutLinks[index].address);
    }
}

static void closeAbout(Window *window) { aboutWindow = NULL; closeWindow(window); }

static void showAbout(MenuItem *item) {
    char title[WINDOW_LONGEST_TITLE + 1];
    if (aboutWindow) closeAbout(aboutWindow);
    if (!programIcon.memory) programIcon = loadIcon(programName);
    snprintf(title, sizeof title, "About %s", programName);
    int widest = textWidth(&smallFont, programDescription);
    for (int index = 0; index < aboutLinkCount; index++) {
        int text = textWidth(&smallFont, aboutLinks[index].text), address = textWidth(&smallFont, aboutLinks[index].address);
        if (text > widest) widest = text;
        if (address > widest) widest = address;
    }
    aboutWindow = createWindow(title, ABOUT_LEFT + 20 + widest, ABOUT_HEIGHT + aboutLinkCount * ABOUT_LINK_HEIGHT, 0);
    aboutWindow->isAuxiliary = 1;
    aboutWindow->draw = drawAbout;
    aboutWindow->pointerEvent = clickAbout;
    aboutWindow->closeWanted = closeAbout;
}

static void hideOthers(MenuItem *item) { tellServer(WindowHideOthers, ""); }

Menu *createMainMenu(const char *name, const char *description) {
    strlcpy(programName, name, sizeof programName);
    programDescription = description;
    mainMenu = createMenu(name, NULL);
    Menu *info = addSubmenu(mainMenu, "Info");
    addMenuItem(info, "About", 0, showAbout);
    addMenuItem(info, "Hide Others", 'h', hideOthers)->needsOption = 1; // here, as it would make the main menu too wide
    return mainMenu;
}

static void restoreTornOff(Menu *menu) {
    for (MenuItem *item = menu->items; item; item = item->next) {
        char name[48], place[32], *end;
        if (!item->submenu) continue;
        placeName(item->submenu, name);
        if (loadSetting(programName, name, place, sizeof place) > 0) {
            Window *window = item->submenu->standing = openPanel(item->submenu, 0);
            window->x = (int)strtol(place, &end, 10);
            window->y = (int)strtol(end, NULL, 10);
        }
        restoreTornOff(item->submenu);
    }
}

static void hideProgram(MenuItem *item) { tellServer(WindowHide, ""); }

// Every program has it, before Quit or at the end.
static void addHide(Menu *menu) {
    MenuItem *hide = addMenuItem(menu, "Hide", 'h', hideProgram), **link = &menu->items, *last;
    while (*link != hide && strcmp((*link)->title, "Quit") != 0) link = &(*link)->next;
    if (*link == hide) return;
    for (last = *link; last->next != hide; last = last->next) {}
    last->next = NULL;
    hide->next = *link;
    *link = hide;
}

void showMainMenu(Menu *menu) {
    addHide(menu);
    menu->standing = openPanel(menu, WindowStyleStays);
    restoreTornOff(menu);
}

void quitProgram(MenuItem *item) { exit(0); }
