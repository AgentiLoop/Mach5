// The X51 toolkit: windows, buttons and the loop that keeps a program's windows alive.
#ifndef TOOLKIT_H
#define TOOLKIT_H

#include "Drawing.h"
#include "WindowProtocol.h"

#define COLOR_PAPER         0xFF1B2433u
#define COLOR_PAPER_RAISED  0xFF263246u
#define COLOR_EDGE          0xFF0B111Au
#define COLOR_INK           0xFFE8EDF4u
#define COLOR_INK_QUIET     0xFF93A1B5u
#define COLOR_ACCENT        0xFF4F9BE8u
#define COLOR_ACCENT_WARM   0xFFF2B04Au

extern Font textFont, smallFont, boldFont;

typedef struct Window Window;

typedef struct Button {
    Rectangle frame;
    char label[32];
    void (*action)(Window *window, struct Button *button);
    int tag;                            // for the program's own use
    int isPressed, isUnderPointer;
    struct Button *next;
} Button;

// Every function a window has may be NULL.
struct Window {
    uint32_t number;
    char title[WINDOW_LONGEST_TITLE + 1];
    unsigned style;
    int x, y;                           // where to open; WINDOW_ANYWHERE leaves it to the server
    int width, height;
    int smallestWidth, smallestHeight;
    Surface surface;
    int isFocused;
    int isAuxiliary;                    // does not keep the program running
    uint32_t hangsFrom;                 // attached menus: the number of the other menu
    int needsEverything;                // draw must draw it all: the surface is new
    void *context;

    // Draws into `surface`. It may set `changed` to less than the whole window.
    void (*draw)(Window *window);
    Rectangle changed;
    void (*keyPressed)(Window *window, uint32_t usage, uint32_t modifiers);
    void (*pointerEvent)(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button);
    void (*scrolled)(Window *window, int lines);
    void (*fitSize)(Window *window, int *width, int *height);   // may change a wanted size
    void (*resized)(Window *window);    // before the first drawing at a new size
    void (*focusChanged)(Window *window);
    void (*closeWanted)(Window *window);    // NULL: it closes
    void (*tornOff)(Window *window);
    void (*moved)(Window *window, int x, int y);
    void (*carriedOver)(Window *window, int x, int y, const char *payload);
    void (*carriedAway)(Window *window);
    void (*dropped)(Window *window, int x, int y, const char *payload);
    void (*carryEnded)(Window *window);
    void (*reopenWanted)(Window *window);

    Button *buttons, *trackedButton;
    int isAnimating;                    // draw is called again for the next frame
    int isOpen, isStale, awaitsShown;
    Window *next;
};

// Connects to the window server under the program's name in /Apps (NULL: it stays unnamed)
// and loads the typefaces. Ends the program if it cannot.
void startApplication(const char *programName);
// Opens once the loop runs, so that the functions can be set first.
Window *createWindow(const char *title, int width, int height, unsigned style);
void closeWindow(Window *window);
void redrawWindow(Window *window);
void retitleWindow(Window *window, const char *title);
Button *addButton(Window *window, int x, int y, int width, int height, const char *label, void (*action)(Window *window, Button *button));

// Calls `ready` when there is something to read; a NULL one stops that.
void watchDescriptor(int descriptor, void (*ready)(int descriptor));
// Calls `action` every so many milliseconds.
void repeatEvery(uint32_t milliseconds, void (*action)(void));
// Until the last window that is not auxiliary has closed.
void runApplication(void);

// MARK: Menus (Menu.c)
//
// A program has one main menu; its items lead to further menus, which can be torn off and
// left anywhere. They come back there when the program is started again.

typedef struct Menu Menu;
typedef struct MenuItem {
    char title[32];
    char key;                           // with Command; 0: none
    void (*action)(struct MenuItem *item);
    Menu *menu, *submenu;               // the menu it is in; the one it leads to
    int isChecked, isDisabled;
    int tag;                            // for the program's own use
    struct MenuItem *next;
} MenuItem;
struct Menu {
    char title[WINDOW_LONGEST_TITLE + 1];
    MenuItem *items;
    Menu *parent;
    Window *attached, *standing;        // hanging from its parent; the main menu, or torn off
};

// The main menu, with an Info menu in it that tells about the program.
Menu *createMainMenu(const char *programName, const char *description);
Menu *addSubmenu(Menu *menu, const char *title);
MenuItem *addMenuItem(Menu *menu, const char *title, char key, void (*action)(MenuItem *item));
void redrawMenu(Menu *menu);            // after changing an item
// Once every item is there: shows the menu, and those that were torn off last time.
void showMainMenu(Menu *menu);
void quitProgram(MenuItem *item);       // for a Quit item
// Performs the item with that key, if there is one. The toolkit's loop calls this.
int performMenuKey(uint32_t usage);

// MARK: Settings: attributes of the file .desktop/OWNER in the user's home

// The value's length, or a negated X51Error. The text ends with a zero byte.
int loadSetting(const char *owner, const char *name, char *value, int capacity);
void saveSetting(const char *owner, const char *name, const char *value);
void forgetSetting(const char *owner, const char *name);

// The bytes a key sends to a program on a terminal; how many, up to 7.
int textForKey(uint32_t usage, uint32_t modifiers, char text[8]);
// Tells the window server something that is about no window.
void tellServer(enum WindowMessageKind kind, const char *text);
// Calls `heard` with each WindowProgram and WindowProgramUsed, once WindowWatchPrograms has been told.
void watchPrograms(void (*heard)(const struct WindowMessage *message));
// Starts a program on its own; its process or a negated X51Error.
int launchProgram(const char *path);

// MARK: Carrying files from window to window

// Hands what the pointer has hold of to the server: the picture, which is given up, the
// pointer's place in it, and a payload as WindowProtocol.h describes. 0 or a negated X51Error.
int beginCarry(Window *window, Surface picture, int x, int y, const char *payload);
// Reads one line of a payload; where the next begins, or NULL when there is none left.
const char *nextCarried(const char *payload, int *x, int *y, char path[X51_LONGEST_PATH]);

// MARK: Files and directories (FileTree.c). 0, or a negated X51Error.

// With everything inside, attributes and times. `to` must not exist.
int copyTree(const char *from, const char *to);
int removeTree(const char *path);

#endif
