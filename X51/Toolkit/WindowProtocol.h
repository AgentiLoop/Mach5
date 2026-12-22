// What programs and the window server say to each other over the port "windows". Every
// message is 64 bytes, which divides a pipe's size, so a message is written whole or not at
// all. A window's contents are a share both sides map: the program draws, says what changed,
// and draws again once the server has answered WindowShown.
#ifndef WINDOW_PROTOCOL_H
#define WINDOW_PROTOCOL_H

#include <stdint.h>

#define WINDOW_PORT "windows"
#define WINDOW_LONGEST_TITLE 31

enum WindowMessageKind {
    // From a program. `window` is a number of the program's own choosing.
    WindowOpen = 1,         // value: share; detail: style; x, y (WINDOW_ANYWHERE); width, height; text: title
    WindowClose,
    WindowRetitle,          // text
    WindowContents,         // value: a new share; width, height
    WindowChanged,          // x, y, width, height
    WindowList,             // answered with a WindowListed for each window and one with window 0
    // From the server.
    WindowKeyDown = 100,    // value: USB HID usage; detail: modifiers
    WindowPointerMoved,     // x, y
    WindowPointerLeft,
    WindowButtonDown,       // value: button; x, y
    WindowButtonUp,
    WindowScrolled,         // value: lines
    WindowFocusChanged,     // value: 1 when keys come here
    WindowCloseWanted,
    WindowSizeWanted,       // width, height; answered with WindowContents of any size
    WindowShown,
    WindowListed            // window: its serial number; value: its group; detail: focused; x, y, width, height; text
};

enum WindowStyle { WindowStyleResizable = 1, WindowStyleStays = 2 /* has no close button */ };

#define WINDOW_ANYWHERE (-32768)
#define WINDOW_SMALLEST 48
#define WINDOW_LARGEST 2048

struct WindowMessage {
    uint32_t kind, window, value, detail;
    int32_t x, y, width, height;
    char text[WINDOW_LONGEST_TITLE + 1];
};
_Static_assert(sizeof(struct WindowMessage) == 64, "message size");

#endif
