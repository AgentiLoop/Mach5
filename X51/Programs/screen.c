// screen: runs the display, the pointer and the keyboard, with a shell in a window that can
// be moved by its title. Everything is composed out of sight and shown in one copy.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

static void stopWith(const char *what, int error) {
    fprintf(stderr, "screen: %s: %s\n", what, strerror(error < 0 ? -error : error));
    exit(1);
}

// MARK: - Surfaces and drawing

typedef struct { uint32_t share, bytesPerRow; int width, height; void *memory; } Surface;

static struct X51DisplayInformation display;
static Surface glass, composed, backdrop, window;
static struct X51DrawCommand commands[X51_LONGEST_DRAW_LIST];
static uint32_t commandCount;

static Surface createSurface(int width, int height, int pixelBytes) {
    Surface surface = { 0, (uint32_t)(width * pixelBytes), width, height, NULL };
    surface.memory = x51CreateShare(surface.bytesPerRow * (uint32_t)height, &surface.share);
    if (!surface.memory) stopWith("surface", X51ErrorOutOfMemory);
    return surface;
}

static void finishDrawing(void) {
    int status = x51Draw(commands, commandCount);
    if (status < 0) stopWith("drawing", status);
    commandCount = 0;
}

static struct X51DrawCommand *addCommand(enum X51DrawOperation operation, const Surface *target, int x, int y, int width, int height) {
    if (commandCount == X51_LONGEST_DRAW_LIST) finishDrawing();
    struct X51DrawCommand *command = &commands[commandCount++];
    memset(command, 0, sizeof *command);
    command->operation = operation;
    command->destinationShare = target->share;
    command->destinationBytesPerRow = target->bytesPerRow;
    command->destinationX = (int16_t)x; command->destinationY = (int16_t)y;
    command->destinationWidth = (int16_t)width; command->destinationHeight = (int16_t)height;
    command->clipWidth = (int16_t)target->width; command->clipHeight = (int16_t)target->height;
    command->opacity = 255;
    return command;
}

static void fill(const Surface *target, int x, int y, int width, int height, uint32_t color) {
    addCommand(X51DrawFill, target, x, y, width, height)->firstColor = color;
}

static void drawGradient(const Surface *target, int x, int y, int width, int height, uint32_t top, uint32_t bottom) {
    struct X51DrawCommand *command = addCommand(X51DrawGradient, target, x, y, width, height);
    command->firstColor = top;
    command->secondColor = bottom;
}

static struct X51DrawCommand *place(enum X51DrawOperation operation, const Surface *source, const Surface *target, int x, int y) {
    struct X51DrawCommand *command = addCommand(operation, target, x, y, source->width, source->height);
    command->sourceShare = source->share;
    command->sourceBytesPerRow = source->bytesPerRow;
    return command;
}

// MARK: - The typeface (X51/Tools/buildfont.c)

struct FontHeader { uint32_t identifier, cellWidth, cellHeight, firstCharacter, characterCount; };
static struct FontHeader font;
static Surface glyphs;

static void loadFont(const char *path) {
    int descriptor = open(path, O_RDONLY);
    if (descriptor < 0) stopWith(path, errno);
    if (read(descriptor, &font, sizeof font) != sizeof font || font.identifier != 0x464F4E54) stopWith(path, X51ErrorInvalid);
    glyphs = createSurface((int)font.cellWidth, (int)(font.cellHeight * font.characterCount), 1);
    int byteCount = glyphs.width * glyphs.height;
    if (read(descriptor, glyphs.memory, (size_t)byteCount) != byteCount) stopWith(path, X51ErrorInvalid);
    close(descriptor);
}

static void drawCharacter(const Surface *target, int x, int y, unsigned character, uint32_t color) {
    unsigned index = character - font.firstCharacter;
    if (character == ' ' || index >= font.characterCount) return;
    struct X51DrawCommand *command = addCommand(X51DrawTintCoverage, target, x, y, (int)font.cellWidth, (int)font.cellHeight);
    command->sourceShare = glyphs.share;
    command->sourceBytesPerRow = glyphs.bytesPerRow;
    command->sourceY = (int16_t)(index * font.cellHeight);
    command->firstColor = color;
}

static void drawText(const Surface *target, int x, int y, const char *text, uint32_t color) {
    for (; *text; text++, x += (int)font.cellWidth) drawCharacter(target, x, y, (unsigned char)*text, color);
}

// MARK: - The terminal's text

#define COLUMNS 80
#define ROWS 25
#define KEPT_LINES 1024     // the screen and what has scrolled off it
#define CELL_COLOR_SHIFT 8  // a cell is a character, its colour, and whether it is reversed
#define CELL_REVERSED 0x8000u

static uint16_t lines[KEPT_LINES][COLUMNS];
static uint16_t shownCells[ROWS][COLUMNS];
static int firstLine, cursorColumn, cursorRow, wrapsNext;
static int scrolledBack;                // lines
static unsigned style = 7u << CELL_COLOR_SHIFT;
static int escapeState, escapeValues[8], escapeCount;

static const uint32_t palette[8] = { 0xFF5C6370, 0xFFFF7B72, 0xFF7EE0A1, 0xFFF2CC60, 0xFF79B8FF, 0xFFD2A8FF, 0xFF76E3EA, 0xFFE8EDF4 };
#define PAPER 0xFF121A26u

static uint16_t *lineAt(int row) { return lines[(firstLine + row) % KEPT_LINES]; }

static void eraseCells(int row, int from, int to) { for (uint16_t *line = lineAt(row); from < to; from++) line[from] = 7u << CELL_COLOR_SHIFT | ' '; }

static void startNextLine(void) {
    wrapsNext = 0;
    if (cursorRow < ROWS - 1) { cursorRow++; return; }
    firstLine++;
    eraseCells(ROWS - 1, 0, COLUMNS);
    if (scrolledBack && scrolledBack < KEPT_LINES - ROWS) scrolledBack++; // stay on what is being read
}

static int limited(int value, int most) { return value < 0 ? 0 : value > most ? most : value; }

static void finishEscape(char final) {
    int first = escapeValues[0], amount = first ? first : 1;
    wrapsNext = 0;
    switch (final) {
    case 'A': cursorRow = limited(cursorRow - amount, ROWS - 1); break;
    case 'B': cursorRow = limited(cursorRow + amount, ROWS - 1); break;
    case 'C': cursorColumn = limited(cursorColumn + amount, COLUMNS - 1); break;
    case 'D': cursorColumn = limited(cursorColumn - amount, COLUMNS - 1); break;
    case 'H': cursorRow = limited(amount - 1, ROWS - 1); cursorColumn = limited(escapeCount > 0 ? escapeValues[1] - 1 : 0, COLUMNS - 1); break;
    case 'J':
        if (first == 0) eraseCells(cursorRow, cursorColumn, COLUMNS);
        for (int row = first == 0 ? cursorRow + 1 : 0; row < ROWS; row++) eraseCells(row, 0, COLUMNS);
        break;
    case 'K': eraseCells(cursorRow, first ? 0 : cursorColumn, first == 1 ? cursorColumn + 1 : COLUMNS); break;
    case 'm':
        for (int index = 0; index <= escapeCount; index++) {
            int value = escapeValues[index];
            if (value == 0) style = 7u << CELL_COLOR_SHIFT;
            else if (value == 7) style |= CELL_REVERSED;
            else if (value >= 30 && value <= 37) style = (style & CELL_REVERSED) | (unsigned)(value - 30) << CELL_COLOR_SHIFT;
        }
        break;
    default: break;
    }
}

static void printByte(unsigned char byte) {
    if (escapeState == 1) {
        escapeState = byte == '[' ? 2 : 0;
        escapeCount = 0;
        memset(escapeValues, 0, sizeof escapeValues);
        return;
    }
    if (escapeState == 2) {
        if (byte >= '0' && byte <= '9') { if (escapeValues[escapeCount] < 1000) escapeValues[escapeCount] = escapeValues[escapeCount] * 10 + byte - '0'; return; }
        if (byte == ';') { if (escapeCount < 7) escapeCount++; return; }
        if (byte < 0x40) return;
        escapeState = 0;
        finishEscape((char)byte);
        return;
    }
    switch (byte) {
    case 27: escapeState = 1; return;
    case '\n': cursorColumn = 0; startNextLine(); return;
    case '\r': cursorColumn = 0; wrapsNext = 0; return;
    case '\b': if (cursorColumn) cursorColumn--; wrapsNext = 0; return;
    case '\t': cursorColumn = limited((cursorColumn | 7) + 1, COLUMNS - 1); return;
    default: break;
    }
    if (byte < 32 || byte == 127 || (byte & 0xC0) == 0x80) return;
    if (byte > 127) byte = '?';         // Meridian has no letters beyond ASCII yet
    if (wrapsNext) { cursorColumn = 0; startNextLine(); }
    lineAt(cursorRow)[cursorColumn] = (uint16_t)(style | byte);
    if (cursorColumn == COLUMNS - 1) wrapsNext = 1; else cursorColumn++;
}

// MARK: - The window

#define TITLE_HEIGHT 34
#define TEXT_MARGIN 12
#define CORNER_RADIUS 12
#define SHADOW_REACH 28

static int windowX, windowY, isDragging, grabX, grabY, pointerX, pointerY;
static int caretIsOn = 1, titleIsStale = 1;

static void drawTitle(void) {
    static const char title[] = "X51 Shell";
    drawGradient(&window, 0, 0, window.width, TITLE_HEIGHT, isDragging ? 0xFF4F8FD8 : 0xFF3A4A63, isDragging ? 0xFF2F62A8 : 0xFF253347);
    fill(&window, 0, TITLE_HEIGHT - 1, window.width, 1, 0xFF0B111A);
    drawText(&window, (window.width - (int)(sizeof title - 1) * (int)font.cellWidth) / 2, (TITLE_HEIGHT - (int)font.cellHeight) / 2, title, 0xFFF4F7FB);
    titleIsStale = 0;
}

static void drawChangedCells(void) {
    for (int row = 0; row < ROWS; row++) {
        const uint16_t *line = lineAt(row - scrolledBack);
        for (int column = 0; column < COLUMNS; column++) {
            unsigned cell = line[column];
            if (caretIsOn && !scrolledBack && row == cursorRow && column == cursorColumn) cell ^= CELL_REVERSED;
            if (cell == shownCells[row][column]) continue;
            shownCells[row][column] = (uint16_t)cell;
            uint32_t ink = palette[cell >> CELL_COLOR_SHIFT & 7], paper = PAPER;
            if (cell & CELL_REVERSED) { paper = ink; ink = PAPER; }
            int x = TEXT_MARGIN + column * (int)font.cellWidth, y = TITLE_HEIGHT + TEXT_MARGIN + row * (int)font.cellHeight;
            fill(&window, x, y, (int)font.cellWidth, (int)font.cellHeight, paper);
            drawCharacter(&window, x, y, cell & 0xFF, ink);
        }
    }
}

static void showEverything(void) {
    if (titleIsStale) drawTitle();
    drawChangedCells();
    place(X51DrawCopy, &backdrop, &composed, 0, 0);
    struct X51DrawCommand *shadow = addCommand(X51DrawShadow, &composed, windowX - SHADOW_REACH, windowY - SHADOW_REACH + 10,
                                               window.width + 2 * SHADOW_REACH, window.height + 2 * SHADOW_REACH);
    shadow->firstColor = 0xFF000000;
    shadow->opacity = 150;
    shadow->cornerRadius = 2 * SHADOW_REACH;
    place(X51DrawBlend, &window, &composed, windowX, windowY)->cornerRadius = CORNER_RADIUS;
    place(X51DrawCopy, &composed, &glass, 0, 0);
    finishDrawing();
}

static void drawBackdrop(void) {
    int width = backdrop.width, height = backdrop.height;
    drawGradient(&backdrop, 0, 0, width, height, 0xFF1C5D78, 0xFF2B2350);
    // Rings of light rising from below the edge.
    for (int size = 1500; size >= 500; size -= 200) {
        struct X51DrawCommand *disc = addCommand(X51DrawFill, &backdrop, width - size * 2 / 3, height - size / 2, size, size);
        disc->firstColor = 0xFFFFFFFF;
        disc->opacity = 9;
        disc->cornerRadius = (uint32_t)size / 2;
    }
    drawText(&backdrop, 24, height - 40, "Mach5  PowerPC 750", 0xFFFFFFFF);
}

// A dart with its point at the hot spot, dark with a light edge.
static int isInsideDart(int x, int y) { // eighths of a pixel from the point
    // Two triangles, mirrored about the diagonal; test the lower one.
    if (x > y) { int swapped = x; x = y; y = swapped; }
    return 17 * x - 5 * y >= 0 && 3 * (y - 64) <= -9 * (x - 64);
}
static int dartCoverage(int column, int row) {
    int inside = 0;
    for (int sample = 0; sample < 16; sample++) inside += isInsideDart((column - 2) * 8 + sample % 4 * 2 + 1, (row - 2) * 8 + sample / 4 * 2 + 1);
    return inside * 255 / 16;
}
static void setPointerImage(void) {
    static struct X51PointerImage image;
    image.hotSpotX = image.hotSpotY = 2;
    for (int row = 0; row < 32; row++) for (int column = 0; column < 32; column++) {
        int inside = dartCoverage(column, row), edge = inside;
        for (int near = 0; near < 9; near++) { int coverage = dartCoverage(column + near % 3 - 1, row + near / 3 - 1); if (coverage > edge) edge = coverage; }
        int light = edge * (255 - inside) / 255, alpha = light + inside;
        int shade = light + inside * 24 / 255;
        image.pixels[row * 32 + column] = (uint32_t)alpha << 24 | (uint32_t)shade << 16 | (uint32_t)shade << 8 | (uint32_t)shade;
    }
    int status = x51ControlDisplay(X51DisplaySetPointerImage, (uint32_t)&image);
    if (status < 0) stopWith("pointer", status);
}

// MARK: - The shell behind the window

static int controller = -1, shellProcess;

static void startShell(void) {
    int descriptors[2], status = x51OpenTerminalPair(descriptors);
    if (status < 0) stopWith("terminal", status);
    controller = descriptors[0];
    struct X51TerminalSettings settings;
    x51GetTerminalSettings(controller, &settings);
    settings.columns = COLUMNS;
    settings.rows = ROWS;
    x51SetTerminalSettings(controller, &settings);
    shellProcess = fork();
    if (shellProcess == 0) {
        setpgid(0, 0);
        x51TakeTerminal(descriptors[1]);
        for (int descriptor = 0; descriptor < 3; descriptor++) dup2(descriptors[1], descriptor);
        close(descriptors[1]);
        execve("/System/Programs/sh", (char *[]){ "sh", NULL }, environ);
        perror("/System/Programs/sh");
        _exit(1);
    }
    if (shellProcess < 0) stopWith("shell", errno);
    close(descriptors[1]);
}

// Shows what the shell has written; whether there was anything.
static int readShell(void) {
    char bytes[8192];
    ssize_t count = read(controller, bytes, sizeof bytes);
    if (count > 0) {
        for (ssize_t index = 0; index < count; index++) printByte((unsigned char)bytes[index]);
        return 1;
    }
    if (count == 0) { // the shell has ended, and everything it started
        close(controller);
        waitpid(shellProcess, NULL, 0);
        x51Sleep(200);
        startShell();
    }
    return 0;
}

// MARK: - Keys and the pointer

static void sendToShell(const char *text, size_t count) {
    scrolledBack = 0;
    write(controller, text, count);
}

static void pressKey(uint32_t usage, uint32_t modifiers) {
    static const char digits[] = "1234567890", shiftedDigits[] = "!@#$%^&*()";
    static const char marks[] = "-=[]\\\\;'`,./", shiftedMarks[] = "_+{}||:\"~<>?"; // usages 2d ... 38
    static const char keypad[] = "/*-+\r1234567890.";                            // usages 54 ... 63
    int isShifted = (modifiers & X51_MODIFIER_SHIFT) != 0;
    char character = 0;
    const char *sequence = NULL;
    if (usage >= 0x04 && usage <= 0x1D) {
        character = (char)('a' + usage - 0x04);
        if (modifiers & X51_MODIFIER_CONTROL) character -= 'a' - 1;
        else if (isShifted != ((modifiers & X51_MODIFIER_CAPS_LOCK) != 0)) character -= 'a' - 'A';
    } else if (usage >= 0x1E && usage <= 0x27) character = (isShifted ? shiftedDigits : digits)[usage - 0x1E];
    else if (usage >= 0x2D && usage <= 0x38) character = (isShifted ? shiftedMarks : marks)[usage - 0x2D];
    else if (usage >= 0x54 && usage <= 0x63) character = keypad[usage - 0x54];
    else switch (usage) {
    case 0x28: character = '\r'; break;
    case 0x29: character = 27; break;
    case 0x2A: character = 127; break;
    case 0x2B: character = '\t'; break;
    case 0x2C: character = ' '; break;
    case 0x4A: sequence = "\x1b[H"; break;
    case 0x4C: sequence = "\x1b[3~"; break;
    case 0x4D: sequence = "\x1b[F"; break;
    case 0x4F: sequence = "\x1b[C"; break;
    case 0x50: sequence = "\x1b[D"; break;
    case 0x51: sequence = "\x1b[B"; break;
    case 0x52: sequence = "\x1b[A"; break;
    default: return;
    }
    if (sequence) sendToShell(sequence, strlen(sequence)); else sendToShell(&character, 1);
}

static void scrollBy(int lineCount) {
    int available = firstLine < KEPT_LINES - ROWS ? firstLine : KEPT_LINES - ROWS;
    scrolledBack = limited(scrolledBack - lineCount, available);
}

static void movePointer(uint32_t position) {
    pointerX = (int)(position >> 16);
    pointerY = (int)(position & 0xFFFF);
    x51ControlDisplay(X51DisplayMovePointer, position);
    if (!isDragging) return;
    windowX = pointerX - grabX;
    windowY = pointerY - grabY;
    if (windowY < 0) windowY = 0;
}

// Whether the picture has to be drawn again.
static int handleEvent(const struct X51InputEvent *event) {
    switch (event->kind) {
    case X51InputKeyDown:
        if (event->code == 0x4B || event->code == 0x4E) scrollBy(event->code == 0x4B ? -(ROWS - 1) : ROWS - 1);
        else pressKey(event->code, event->value);
        return 1;
    case X51InputPointerMoved: movePointer(event->value); return isDragging;
    case X51InputButtonDown:
        movePointer(event->value);
        if (event->code != 0 || pointerX < windowX || pointerX >= windowX + window.width || pointerY < windowY || pointerY >= windowY + TITLE_HEIGHT) return 0;
        isDragging = titleIsStale = 1;
        grabX = pointerX - windowX;
        grabY = pointerY - windowY;
        return 1;
    case X51InputButtonUp:
        movePointer(event->value);
        if (event->code != 0 || !isDragging) return 0;
        isDragging = 0;
        titleIsStale = 1;
        return 1;
    case X51InputScrolled: scrollBy((int)event->value); return 1;
    default: return 0;
    }
}

int main(void) {
    int input = open("/dev/input", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (input < 0) stopWith("/dev/input", errno);
    int status = x51ControlDisplay(X51DisplayClaim, 0);
    if (status == 0) status = x51ControlDisplay(X51DisplayGetInformation, (uint32_t)&display);
    if (status < 0) stopWith("display", status);
    loadFont("/System/Fonts/Meridian");
    glass = createSurface((int)display.width, (int)display.height, 4);
    composed = createSurface((int)display.width, (int)display.height, 4);
    backdrop = createSurface((int)display.width, (int)display.height, 4);
    window = createSurface(COLUMNS * (int)font.cellWidth + 2 * TEXT_MARGIN, ROWS * (int)font.cellHeight + 2 * TEXT_MARGIN + TITLE_HEIGHT, 4);
    windowX = (glass.width - window.width) / 2;
    windowY = (glass.height - window.height) / 2;
    for (int row = 0; row < ROWS; row++) eraseCells(row, 0, COLUMNS);
    drawBackdrop();
    fill(&window, 0, 0, window.width, window.height, PAPER);
    startShell();
    showEverything();
    struct X51DisplaySurface surface = { glass.share, 0, glass.bytesPerRow };
    status = x51ControlDisplay(X51DisplayShow, (uint32_t)&surface);
    if (status < 0) stopWith("display", status);
    x51ControlDisplay(X51DisplayMovePointer, display.width / 2 << 16 | display.height / 2);
    setPointerImage();

    for (;;) {
        struct X51PollEntry waiting[2] = { { input, X51_POLL_READ, 0 }, { controller, X51_POLL_READ, 0 } };
        int readyCount = x51Poll(waiting, 2, 500), isStale = 0;
        if (readyCount < 0 && readyCount != -X51ErrorInterrupted) stopWith("waiting", readyCount);
        if (readyCount == 0) { caretIsOn = !caretIsOn; isStale = 1; }
        if (readyCount > 0 && waiting[0].ready) {
            struct X51InputEvent events[64];
            ssize_t byteCount = read(input, events, sizeof events);
            for (ssize_t index = 0; index < byteCount / (ssize_t)sizeof events[0]; index++) isStale |= handleEvent(&events[index]);
        }
        if (readyCount > 0 && waiting[1].ready && readShell()) { caretIsOn = 1; isStale = 1; }
        if (!isStale) continue;
        showEverything();
        x51ControlDisplay(X51DisplayWaitForFrame, 0); // no more often than the glass is refreshed
    }
}
