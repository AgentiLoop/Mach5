// What programs and the window server say to each other over the port "windows". Every
// message is 256 bytes, which divides a pipe's size, so a message is written whole or not at
// all. A window's contents are a share both sides map: the program draws, says what changed,
// and draws again once the server has answered WindowShown.
#ifndef WINDOW_PROTOCOL_H
#define WINDOW_PROTOCOL_H

#include <stdint.h>

#define WINDOW_PORT "windows"
#define WINDOW_LONGEST_TITLE 223

// Places and sizes are in points. A picture has 1 or 2 pixels to a point each way, its scale;
// where a message names a picture's share, the high half of `height` is the scale.
static inline int32_t heightWithScale(int height, int scale) { return height | scale << 16; }

enum WindowMessageKind {
    // From a program. `window` is a number of the program's own choosing.
    WindowOpen = 1,         // value: share; detail: style; x, y (WINDOW_ANYWHERE); width, height; text: title
                            // attached menus: the menu they hang from in the high half of detail; y: how far down it
    WindowClose,
    WindowRetitle,          // text
    WindowContents,         // value: a new share; width, height
    WindowChanged,          // x, y, width, height. value: 0, or the share the contents are in from now on, of the same size as before; detail: 1 if they are
                            // solid, and nobody draws in that share until WindowShown has come for the second one after it: then the display may show it itself
    WindowList,             // value: 1 for the menus in sight instead of the windows; answered with a
                            // WindowListed for each and one with window 0
    WindowIntroduce,        // text: the program's name
    WindowWatchPrograms,    // from the dock: be told about programs from now on, first about those there are
    WindowActivate,         // text: a program; brings its windows forward, or the next of them if it is in front
    WindowCarry,            // while the button is held in `window`: a picture goes with the pointer and can be dropped on
                            // any window. value: the picture's share; width, height; x, y: the pointer's place in it;
                            // detail: a share of WINDOW_PAYLOAD_BYTES saying what is carried
    WindowRaise,            // brings the window to the front
    WindowSettingsChanged,  // from the program that changed the system's settings, and then from the server to all
    WindowSetDisplay,       // x: 0, or 1 for the second display; width, height: its size from now on, in pixels, or 0 to only be told; detail: its scale; value: milliseconds after which the
                            // old one comes back unless the new one is set again with 0, which also keeps it
    WindowDisplayChanged,   // from the server to all, and always in answer to WindowSetDisplay: width, height of the main one; value: the scale of what is drawn
    WindowWatchSight,       // be told with WindowSight where the window's contents are in sight, now and after every change
    WindowRemember,         // for a WindowStyleRemembered window, before it opens and whenever it changes: the argument its
                            // program is started with to get it back. text: up to WINDOW_ARGUMENT_PART bytes of it;
                            // value: how many came before them; detail: how many there are in all
    WindowRestore,          // from the dock: value: the serial number of a minimized window, which comes back
    WindowBeep,             // plays the beep the settings name; value: 1 even if beeps are off, to hear what it is like
    WindowHide,             // takes the windows of the program off the screen until it is activated or raises one
    WindowHideOthers,       // the same for the windows of every other program
    WindowPointerVisibility, // text: "hidden" or "visible"; only while this program has the focus
    WindowSettlePanel,      // value: the edge of the screen a panel stands at, as systemSettings.dockEdge; detail: how far it reaches from there; x, y, width, height:
                            // the part of it in which the pointer is its own, however clear that is
    // From the server.
    WindowKeyDown = 100,    // value: USB HID usage; detail: modifiers
    WindowPointerMoved,     // x, y
    WindowPointerLeft,
    WindowButtonDown,       // value: button; x, y
    WindowButtonUp,
    WindowScrolled,         // value: lines, maybe none yet; detail: points, or 0 if only lines are known
    WindowFocusChanged,     // value: 1 when keys come here
    WindowCloseWanted,      // to a panel: something else was clicked, so a menu it shows should close
    WindowSizeWanted,       // width, height; answered with WindowContents of any size
    WindowShown,            // value: 1 if the display can show a share of a program's itself. detail: when the screen last began a picture, the lowest 32 bits of the uptime's microseconds; 0: not known
    WindowTornOff,          // an attached menu was pulled away and now stands by itself
    WindowMoved,            // a menu was put down at x, y
    WindowProgram,          // text: a name; value: how many programs have it; detail: 1 when keys go to one
    WindowProgramUsed,      // text: a name; keys or buttons went to it in the last two seconds
    WindowCarriedOver,      // value: the payload's share; x, y
    WindowCarriedAway,
    WindowDropped,          // value: the payload's share; x, y
    WindowCarryEnded,       // to the window it began in, after the drop
    WindowReopenWanted,     // to a desktop: the dock was clicked and the program has no other window
    WindowSight,            // value: 1 when the contents stand still on the screen; x, y: where; height: how round their lower
                            // corners are; detail: how many WindowCovers are in `text`, places in the contents where
                            // something else is or throws its shadow
    WindowListed,           // window: its serial number; value: its group; detail: focused; x, y, width, height; text
    WindowMinimized,        // to the dock: value: a window's serial number; detail: 1 when it is minimized, 0 when no longer;
                            // text: its program
    WindowMinimizedTitle,   // to the dock, after that and when it changes: value: the serial number; text: the title
    WindowKeyUp,            // value: USB HID usage, of a key let go
    WindowFillWanted,       // to a window that is WindowStyleFillsItself: its green button was clicked, without Option
    WindowDisplaySize       // before each WindowDisplayChanged, for both displays: value: which; width, height: its size in pixels; detail: its scale
};

enum WindowStyle {
    WindowStyleResizable = 1,
    WindowStyleStays = 2,       // has no close button
    WindowStyleMenu = 4,        // floats above the windows while its program has the focus, and never takes it
    WindowStyleAttached = 8,    // a menu hanging from another one until it is torn off
    WindowStylePanel = 16,      // bare contents above the windows, never with the focus; what is clear in them
                                // (alpha under WINDOW_SOLID) lets the pointer through
    WindowStyleDesktop = 32,    // bare contents over the whole screen, below every window; can have the focus
    WindowStyleWhole = 64,      // bare contents over the whole screen, above everything, menus and dock too; has the
                                // focus for as long as it is there
    WindowStyleRemembered = 128, // comes back with the desktop the next time, where and as large as it was
    WindowStyleFillsItself = 256 // its green button does not make it as large as the screen, but tells the program; with Option it does
};
// A program's main menu is WindowStyleMenu | WindowStyleStays. All main menus share one place.

#define WINDOW_ANYWHERE (-32768)
#define WINDOW_SOLID 128
// A payload is text ended by a zero byte, a line for each file: how far right and down of the
// pointer its picture's corner is, and its path ("-20 -31 /Home/note").
#define WINDOW_PAYLOAD_BYTES 65536
#define WINDOW_USE_MILLISECONDS 2000
#define WINDOW_ARGUMENT_PART WINDOW_LONGEST_TITLE
#define WINDOW_SMALLEST 48     // for a window that can be resized
#define WINDOW_LEAST 16
#define WINDOW_LARGEST 5120

struct WindowMessage {
    uint32_t kind, window, value, detail;
    int32_t x, y, width, height;
    char text[WINDOW_LONGEST_TITLE + 1];
};
_Static_assert(sizeof(struct WindowMessage) == 256, "message size");

struct WindowCover { int16_t x, y, width, height; };
#define WINDOW_COVER_LIMIT 4    // the last one spans all there are beyond that

#endif
