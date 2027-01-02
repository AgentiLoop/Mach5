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
#define COLOR_SLATE_BLUE    0xFF9FB3EAu

extern Font textFont, smallFont, boldFont;

typedef struct Window Window;

// A push button, an on-off switch with its label beside it, one of several choices, or a tab.
enum ButtonKind { ButtonPush, ButtonSwitch, ButtonChoice, ButtonTab };

typedef struct Button {
    Rectangle frame;
    enum ButtonKind kind;
    int page;                           // the page of the window it is on; 0: every one
    int isOn;                           // switches and choices; the action changes it
    char label[32];
    void (*action)(Window *window, struct Button *button);
    int tag;                            // for the program's own use
    // Draws a push button's sign around its middle, in place of the label; NULL: the label.
    void (*drawSign)(const Surface *surface, const struct Button *button, double centerX, double centerY);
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
    Surface before;                     // what it was at its last size, while that is first drawn anew; memory is NULL otherwise
    int isFocused;
    int isAuxiliary;                    // does not keep the program running
    uint32_t hangsFrom;                 // attached menus: the number of the other menu
    int needsEverything;                // draw must draw it all: the surface is new
    void *context;

    // Draws into `surface`. It may set `changed` to less than the whole window.
    void (*draw)(Window *window);
    Rectangle changed;
    void (*keyPressed)(Window *window, uint32_t usage, uint32_t modifiers);
    void (*keyReleased)(Window *window, uint32_t usage);    // not of one let go while the keys went elsewhere
    void (*pointerEvent)(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button);
    void (*scrolled)(Window *window, int lines);
    void (*scrolledFinely)(Window *window, int lines, int points);  // instead, for a program that can; points: 0 if only lines are known
    void (*fitSize)(Window *window, int *width, int *height);   // may change a wanted size
    void (*resized)(Window *window);    // before the first drawing at a new size
    void (*focusChanged)(Window *window);
    void (*fillWanted)(Window *window);     // the green button of a WindowStyleFillsItself window
    void (*closeWanted)(Window *window);    // NULL: it closes
    void (*tornOff)(Window *window);
    void (*moved)(Window *window, int x, int y);
    void (*carriedOver)(Window *window, int x, int y, const char *payload);
    void (*carriedAway)(Window *window);
    void (*dropped)(Window *window, int x, int y, const char *payload);
    void (*carryEnded)(Window *window);
    void (*reopenWanted)(Window *window);
    void (*shown)(Window *window);      // what was drawn last is on the screen, or will be next
    void (*sightChanged)(Window *window, const struct WindowMessage *sight);    // a WindowSight

    int page, pageCount;                // the page in sight, from 1; 0: a window without tabs
    Button *buttons, *trackedButton;
    int isAnimating;                    // draw is called again for the next frame
    int isOpen, isStale, awaitsShown;
    uint32_t sentShare;                 // the server has the window's picture from
    uint32_t screenTime;                // of WindowShown: its detail
    int isDirect, canBeDirect;          // of WindowChanged and WindowShown: for a program that gives `surface` another share each time
    char *argument;                     // as rememberWindow was given it
    Window *next;
};

// Connects to the window server under the program's name in /Apps (NULL: it stays unnamed)
// and loads the typefaces. Ends the program if it cannot.
void startApplication(const char *programName);
// Opens once the loop runs, so that the functions can be set first.
Window *createWindow(const char *title, int width, int height, unsigned style);
void closeWindow(Window *window);
void redrawWindow(Window *window);
// For scrolledFinely where there are rows: `offset` is how much of the first one is out of sight, and is changed.
// How many rows it goes on.
int rowsScrolled(int *offset, int points, int rowHeight);
void raiseWindow(Window *window);
void resizeWindow(Window *window, int width, int height);
void retitleWindow(Window *window, const char *title);
// Has the window come back with the desktop the next time, by starting the program with this
// argument (empty: none). First before it opens; again when what it shows is another thing.
void rememberWindow(Window *window, const char *argument);
int buttonWidth(const char *label);      // that a push button needs for its label, with room at both sides
Button *addButton(Window *window, int x, int y, int width, int height, const char *label, void (*action)(Window *window, Button *button));

// Puts tabs along the top of the window, one for each page, and shows the first. The chosen one
// comes to the front, the others are folded behind it. Contents
// begin below TAB_STRIP_HEIGHT; the strip is drawn over whatever `draw` puts there.
#define TAB_STRIP_HEIGHT 42
void addTabs(Window *window, const char *const *labels, int count);
void showPage(Window *window, int page);

// Calls `ready` when there is something to read; a NULL one stops that.
void watchDescriptor(int descriptor, void (*ready)(int descriptor));
// Calls `action` every so many milliseconds.
void repeatEvery(uint32_t milliseconds, void (*action)(void));
void stopRepeating(void (*action)(void));
// For lists and menus, often: what game controllers press comes to the window as keys. Up, down, left and right are the arrows, and
// again when held; the lowest button and Start are Return, the one to the right of it is `back`, such as Escape. Not while a game is played.
void takeControllerKeys(Window *window, uint32_t back);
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
    int needsOption;                    // the key is with Command and Option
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

// The main menu, with an Info menu in it that tells about the program and hides the others.
Menu *createMainMenu(const char *programName, const char *description);
void addAboutLink(const char *text, const char *address);    // a line in the About window; a click on its address opens that
Menu *addSubmenu(Menu *menu, const char *title);
MenuItem *addMenuItem(Menu *menu, const char *title, char key, void (*action)(MenuItem *item));
void redrawMenu(Menu *menu);            // after changing an item
// Once every item is there: shows the menu, and those that were torn off last time.
void showMainMenu(Menu *menu);          // adds Hide to it
void quitProgram(MenuItem *item);       // for a Quit item
// Performs the item with that key, if there is one. The toolkit's loop calls this.
int performMenuKey(uint32_t usage, uint32_t modifiers);

// MARK: Settings: attributes of the file .desktop/OWNER in the user's home

// The value's length, or a negated X51Error. The text ends with a zero byte.
int loadSetting(const char *owner, const char *name, char *value, int capacity);
void saveSetting(const char *owner, const char *name, const char *value);
void forgetSetting(const char *owner, const char *name);

// MARK: What an emulator shows in Game Changer (Launcher.c)

// What somebody chose, or else `isUsual`. `emulator` is the program's name, and always the same in one program.
int isInGameChanger(const char *emulator, const char *game, int isUsual);
// Takes games out or puts them back, and keeps that. 0: it could not be written down.
int showInGameChanger(const char *emulator, const char *const *games, int count, int isShown);

// A folder or archive with games is a section there, whose card and games have a picture: the one chosen for it, or
// `usual`, a name in Game Changer's artwork. `name` is what readLauncherPicture knows it by; 1: it was chosen.
int folderPicture(const char *emulator, const char *folder, const char *usual, char name[X51_LONGEST_PATH]);
Surface readLauncherPicture(const char *name);      // memory is NULL if there is none
// Any file with a picture; `changed` is called when it has been read, or could not be.
void takeFolderPicture(const char *emulator, const char *folder, const char *file, void (*changed)(void));
#define FOLDER_PICTURE_HEIGHT 112
// The picture with what changes it. The second does what is under the pointer when the button is let go there.
void drawFolderPicture(const Surface *surface, Rectangle place, const char *emulator, const char *folder, const char *usual);
void pressFolderPicture(Rectangle place, enum WindowMessageKind kind, int x, int y, const char *emulator, const char *folder, void (*changed)(void));

// The bytes a key sends to a program on a terminal; how many, up to 7.
int textForKey(uint32_t usage, uint32_t modifiers, char text[8]);
// Tells the window server something that is about no window.
void tellServer(enum WindowMessageKind kind, const char *text);
// The beep chosen in Settings, unless beeps are off there; the other plays it all the same.
void beep(void);
void tryBeep(void);
// Brings back a minimized window, by the number WindowMinimized gave.
void restoreWindow(uint32_t serial);
// Puts an open panel at that edge of the screen. In `kept`, which may be empty, the pointer is its own however clear it is.
void settlePanel(const Window *window, int edge, int depth, Rectangle kept);      // depth: how far it reaches from there
// Calls `heard` with each WindowProgram, WindowProgramUsed, WindowMinimized and WindowMinimizedTitle, once WindowWatchPrograms has been told.
void watchPrograms(void (*heard)(const struct WindowMessage *message));
// Starts a program on its own; its process or a negated X51Error.
int launchProgram(const char *path);
int launchProgramWith(const char *path, const char *argument);     // NULL: none
// Runs one that works for this program, while its windows go on; one at a time. `ended` gets its result, 0 if all went
// well, and the end of what it said. 0, or a negated X51Error: X51ErrorBusy while there is one already.
int runProgram(const char *path, char *const arguments[], void (*ended)(int result, const char *said));

// MARK: Carrying files from window to window

// Hands what the pointer has hold of to the server: the picture, which is given up, the
// pointer's place in it, and a payload as WindowProtocol.h describes. 0 or a negated X51Error.
int beginCarry(Window *window, Surface picture, int x, int y, const char *payload);
// Reads one line of a payload; where the next begins, or NULL when there is none left.
const char *nextCarried(const char *payload, int *x, int *y, char path[X51_LONGEST_PATH]);

// MARK: Files and directories (FileTree.c). 0, or a negated X51Error.

// With everything inside, attributes and times. `to` must not exist.
int copyTree(const char *from, const char *to);
void copyFileAttributes(const char *from, const char *to);
int removeTree(const char *path);
// Puts what a version holds in the file's place, in one step; its folder is made if it is gone.
// What the file held until now becomes a version itself.
int bringVersionBack(const char *version, const char *path);

// MARK: What was cut or copied, for every program (Dialog.c)

int copyToClipboard(const char *text, int length);  // 0, or a negated X51Error
char *readClipboard(int *length);                   // to be freed; NULL when there is nothing

// MARK: A line of text to type in (Dialog.c)

typedef struct { char text[X51_LONGEST_PATH]; int caret, shift; } TextField;     // shift: points of it left of the frame since the last click
void setField(TextField *field, const char *text);
int editField(TextField *field, uint32_t usage, uint32_t modifiers);    // whether the key did something
void drawField(const Surface *surface, Rectangle frame, const TextField *field, int isActive, int isSelected);
void clickField(TextField *field, Rectangle frame, int x);     // puts the caret between the letters nearest to x

// MARK: Questions (Dialog.c). One at a time; a new one takes the place of the old.

// Buttons from the left; the last of them, Escape and closing the window mean no.
void askQuestion(const char *title, const char *detail, const char *const *labels, int labelCount, void (*answered)(int choice));
void askForText(const char *title, const char *detail, const char *text, const char *label, void (*answered)(const char *text));
void showNotice(const char *title, const char *detail);
void updateQuestion(const char *detail);    // the one that is open, if there is one
void closeQuestion(void);                   // without an answer

// MARK: Settings of the whole system (System.c), changed in the program Settings

typedef struct {
    int backdrop;               // a number below BACKDROP_COUNT
    int snapReach;              // pixels from which windows snap; 0: not at all
    int hasLargeText;           // in documents and terminals
    int iconTextSize;           // of the names of files: -1 tiny, 0 small, 1 medium, 2 large
    int iconNameWidth;          // of the lines under icons: 0 narrow, 1 wide, 2 widest; 3: tiles as in the dock for files, in a grid
    int hasMovement;            // whether things glide to their places
    int dockOrder;              // DockByUse, DockByName or DockByYou
    int dockIconSize;           // DOCK_SMALLEST_ICON to DOCK_LARGEST_ICON
    int dockHides;              // under the screen's edge, until the pointer goes there
    int dockEdge;               // of the screen, where it stands: DockAtBottom, ...
    int dockOpacity;            // of its shelf, 0 to 100; the icons are always solid
    int fileDockEdge;           // of the dock for files, which ends in the corner at the right or at the bottom; the rest is as the other dock has it
    int dockStart, dockEnd;     // the part of its edge the dock for programs takes; it says so, and Files has no tiles there
    int fileDockLength;         // that it takes of its edge; Files says so, and the other dock leaves it free
    int displays;               // what a second display shows: DisplaysMirrored, ...
    int mainDisplay;            // which has the dock and the menus if that is something else: 0 the first, 1 the second
    int brightness;             // of a Thunderbolt display, 0 to 100; -1: as it has it itself
    int remembersDesktop;       // whether the windows of the last time come back
    int volume;                 // of every sound, 0 to 100
    int soundOutput;            // where sound comes out, if that is there: SoundAtComputer, ...
    int beep;                   // a number below BEEP_COUNT
    int hasBeeps;               // which sounds there are at all
    int hasLinkSounds, hasMinimizeSounds, hasShadeSounds;
    char startPrograms[128];    // names in /Apps with spaces between, for a fresh desktop
} SystemSettings;
enum { DockByUse, DockByName, DockByYou };     // by you: as the icons were dragged
enum { DockAtBottom, DockAtLeft, DockAtRight, DockAtTop };
enum { SoundAtComputer, SoundAtHdmi, SoundAtThunderbolt, SOUND_OUTPUT_COUNT };
enum { DisplaysMirrored, DisplaysSecondAtRight, DisplaysSecondAtLeft };
#define DOCK_SMALLEST_ICON 24
#define DOCK_USUAL_ICON 56
#define DOCK_LARGEST_ICON 96
#define DOCK_DEPTH(iconSize) (((iconSize) * 84 + DOCK_USUAL_ICON / 2) / DOCK_USUAL_ICON)    // from the edge
#define FILE_DOCK_DEPTH(iconSize) ((iconSize) + 48)                                          // with room for names
extern SystemSettings systemSettings;

void loadSystemSettings(void);
// Keeps a setting under its name in SystemSettings and tells every program.
void changeSystemSetting(const char *name, const char *value);
void watchSystemSettings(void (*changed)(void));

// MARK: What both docks are drawn with (System.c)

// A shelf with `dockOpacity` and round corners; the shadow is in `around`.
void drawDockShelf(const Surface *surface, Rectangle frame, Rectangle around, int corner);
#define DOCK_MENU_ROW 28
int dockMenuWidth(const char *const *titles, int count);
void drawDockMenu(const Surface *surface, Rectangle frame, const char *const *titles, int count, int litRow);   // -1: none

// MARK: The display's size

// In pixels, with `scale` of them to a point, for `trialMilliseconds` unless it is asked for again with 0, which keeps it for good.
// display: 0, or 1 for the second one, if that shows something else.
typedef struct { int width, height, scale; } DisplaySize;
void requestDisplaySize(int display, DisplaySize size, int trialMilliseconds);
void askDisplaySizes(void);         // the answer is as if they had changed
extern DisplaySize displaySizes[2]; // as they are when watchDisplay's function is called
void watchDisplay(void (*changed)(int width, int height));     // in points; displayScale is new too

// Those there are now, a bit for each. 0: there is nothing to choose.
unsigned readSoundOutputs(void);
void takeSoundOutput(void);         // as in systemSettings; the window server does it

#define BEEP_COUNT 6
const char *beepName(int beep);     // its file is /System/Sounds/BeepNAME.snd

#define BACKDROP_COUNT 6
const char *backdropName(int backdrop);
void drawBackdrop(const Surface *surface, int backdrop);    // over all of it, at any size

#endif
