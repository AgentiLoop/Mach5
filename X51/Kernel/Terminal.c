// Terminals: a line being typed, erased and sent; output to the serial console, or to the
// program that shows the terminal in a window.
#include "Kernel.h"

Terminal consoleTerminal;

static int prepareTerminal(Terminal *terminal) {
    terminal->settings = (struct X51TerminalSettings){ X51_TERMINAL_LINES | X51_TERMINAL_ECHO | X51_TERMINAL_SIGNALS, 80, 24, 0 };
    terminal->holdCount = 1;
    return initializeQueue(&terminal->input);
}

void initializeTerminals(void) {
    if (prepareTerminal(&consoleTerminal) < 0) panic("no memory for the console");
}

// A terminal whose screen is another program: that program reads what is written to it from
// the output pipe. Held once, by the side programs run on.
int createTerminal(Terminal **result) {
    Terminal *terminal = kernelAllocate(sizeof *terminal);
    if (!terminal) return -X51ErrorOutOfMemory;
    int status = prepareTerminal(terminal);
    if (status == 0) status = createPipe(&terminal->output);
    if (status < 0) { destroyQueue(&terminal->input); kernelRelease(terminal, sizeof *terminal); return status; }
    *result = terminal;
    return 0;
}

void releaseTerminal(Terminal *terminal) {
    terminal->holdCount--;
    if (terminal == &consoleTerminal) return;
    if (terminal->holdCount) { notifyStream(terminal->output); return; } // the last program may have left
    if (terminal->output) closePipeEnd(terminal->output, 1);
    destroyQueue(&terminal->input);
    kernelRelease(terminal, sizeof *terminal);
}

void hangUpTerminal(Terminal *terminal) {
    terminal->isHungUp = 1;
    signalProcessGroup(terminal->settings.foregroundGroup, X51SignalHangUp);
    notifyStream(terminal);
}

// Characters the terminal itself shows; dropped when nobody makes room for them.
static void echo(Terminal *terminal, const char *text, uint32_t count) {
    if (!terminal->output) {
        while (count--) printByte((uint8_t)*text++);
        return;
    }
    putInQueue(&terminal->output->queue, (const uint8_t *)text, count);
    notifyStream(terminal->output);
}

static void eraseCharacter(Terminal *terminal) {
    // A character of UTF-8 is erased whole.
    while (terminal->lineLength && (terminal->line[terminal->lineLength - 1] & 0xC0) == 0x80) terminal->lineLength--;
    if (terminal->lineLength) terminal->lineLength--;
    if (terminal->settings.flags & X51_TERMINAL_ECHO) echo(terminal, "\b \b", 3);
}

static void sendLine(Terminal *terminal) {
    putInQueue(&terminal->input, terminal->line, terminal->lineLength);
    terminal->lineLength = 0;
    notifyStream(terminal);
}

void typeAtTerminal(Terminal *terminal, const uint8_t *bytes, uint32_t count) {
    uint32_t flags = terminal->settings.flags;
    for (; count; bytes++, count--) {
        uint8_t byte = *bytes;
        if (flags & X51_TERMINAL_SIGNALS && (byte == 3 || byte == 28)) {
            if (flags & X51_TERMINAL_ECHO) echo(terminal, byte == 3 ? "^C\n" : "^\\\n", 3);
            terminal->lineLength = 0;
            signalProcessGroup(terminal->settings.foregroundGroup, byte == 3 ? X51SignalInterrupt : X51SignalQuit);
            continue;
        }
        if (!(flags & X51_TERMINAL_LINES)) {
            putInQueue(&terminal->input, &byte, 1);
            if (flags & X51_TERMINAL_ECHO) echo(terminal, (const char *)&byte, 1);
            notifyStream(terminal);
            continue;
        }
        if (byte == '\r') byte = '\n';
        if (byte == 8 || byte == 127) {
            if (terminal->lineLength) eraseCharacter(terminal);
        } else if (byte == 21) {            // control-U: the whole line
            while (terminal->lineLength) eraseCharacter(terminal);
        } else if (byte == 4) {             // control-D: what there is, or the end
            if (terminal->lineLength == 0) terminal->endOfFileCount++;
            sendLine(terminal);
        } else if (byte == '\n') {
            if (terminal->lineLength < sizeof terminal->line) terminal->line[terminal->lineLength++] = byte;
            if (flags & X51_TERMINAL_ECHO) echo(terminal, "\n", 1);
            sendLine(terminal);
        } else if ((byte >= 32 || byte == '\t') && terminal->lineLength < sizeof terminal->line - 1) {
            terminal->line[terminal->lineLength++] = byte;
            if (flags & X51_TERMINAL_ECHO) echo(terminal, (const char *)&byte, 1);
        }
    }
}

int readTerminal(Terminal *terminal, uint8_t *bytes, uint32_t capacity, int isNonblocking) {
    while (terminal->input.count == 0) {
        if (terminal->endOfFileCount) { terminal->endOfFileCount--; return 0; }
        if (terminal->isHungUp) return 0;
        if (isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(terminal, 1, 0);
        if (status < 0) return status;
    }
    if (!(terminal->settings.flags & X51_TERMINAL_LINES)) return (int)takeFromQueue(&terminal->input, bytes, capacity);
    uint32_t count = 0; // one line at a time
    while (count < capacity && takeFromQueue(&terminal->input, bytes + count, 1)) if (bytes[count++] == '\n') break;
    return (int)count;
}

int writeTerminal(Terminal *terminal, const uint8_t *bytes, uint32_t count, int isNonblocking) {
    if (terminal->isHungUp) return -X51ErrorDevice;
    if (terminal->output) return writePipe(terminal->output, bytes, count, isNonblocking);
    for (uint32_t index = 0; index < count; index++) printByte(bytes[index]);
    return (int)count;
}

int controlTerminal(Terminal *terminal, uint32_t operation, UserAddress argument) {
    struct X51TerminalSettings settings;
    int status;
    switch (operation) {
    case X51TerminalGetSettings: return copyToUser(argument, &terminal->settings, sizeof terminal->settings);
    case X51TerminalSetSettings:
        status = copyFromUser(&settings, argument, sizeof settings);
        if (status < 0) return status;
        if (!(settings.flags & X51_TERMINAL_LINES) && terminal->lineLength) sendLine(terminal);
        terminal->settings.flags = settings.flags;
        terminal->settings.foregroundGroup = settings.foregroundGroup;
        return 0;
    case X51TerminalSetSize:
        status = copyFromUser(&settings, argument, sizeof settings);
        if (status < 0) return status;
        if (settings.columns == terminal->settings.columns && settings.rows == terminal->settings.rows) return 0;
        terminal->settings.columns = settings.columns;
        terminal->settings.rows = settings.rows;
        signalProcessGroup(terminal->settings.foregroundGroup, X51SignalWindowChanged);
        return 0;
    case X51TerminalTakeControl:
        terminal->holdCount++;
        if (currentProcess->terminal) releaseTerminal(currentProcess->terminal);
        currentProcess->terminal = terminal;
        terminal->settings.foregroundGroup = currentProcess->processGroup;
        return 0;
    default: return -X51ErrorInvalid;
    }
}

// MARK: - The keyboard, where the console is on the display

int consoleHasKeyboard;

// What a key of a US keyboard types, as terminals send it. (Toolkit.c has the same for programs with windows.)
void typeKeyAtConsole(uint32_t usage, uint32_t modifiers) {
    static const char digits[] = "1234567890", shiftedDigits[] = "!@#$%^&*()";
    static const char marks[] = "-=[]\\\\;'`,./", shiftedMarks[] = "_+{}||:\"~<>?"; // usages 2d ... 38
    static const char keypad[] = "/*-+\r1234567890.";                            // usages 54 ... 63
    int isShifted = (modifiers & X51_MODIFIER_SHIFT) != 0;
    const char *sequence = NULL;
    char letter = 0;
    if (modifiers & X51_MODIFIER_COMMAND) {
        if (usage != 0x16) return;
        letter = 0x13;                  // Cmd-S is control-S, which a serial console can send too: init waits for it
    }
    else if (usage >= 0x04 && usage <= 0x1D) {
        letter = (char)('a' + usage - 0x04);
        if (modifiers & X51_MODIFIER_CONTROL) letter -= 'a' - 1;
        else if (isShifted != ((modifiers & X51_MODIFIER_CAPS_LOCK) != 0)) letter -= 'a' - 'A';
    }
    else if (usage >= 0x1E && usage <= 0x27) letter = (isShifted ? shiftedDigits : digits)[usage - 0x1E];
    else if (usage >= 0x2D && usage <= 0x38) letter = (isShifted ? shiftedMarks : marks)[usage - 0x2D];
    else if (usage >= 0x54 && usage <= 0x63) letter = keypad[usage - 0x54];
    else switch (usage) {
    case 0x28: letter = '\r'; break;
    case 0x29: letter = 0x1B; break;
    case 0x2A: letter = 0x7F; break;
    case 0x2B: letter = '\t'; break;
    case 0x2C: letter = ' '; break;
    case 0x4A: sequence = "\x1b[H"; break;
    case 0x4C: sequence = "\x1b[3~"; break;
    case 0x4D: sequence = "\x1b[F"; break;
    case 0x4F: sequence = "\x1b[C"; break;
    case 0x50: sequence = "\x1b[D"; break;
    case 0x51: sequence = "\x1b[B"; break;
    case 0x52: sequence = "\x1b[A"; break;
    default: return;
    }
    if (sequence) typeAtTerminal(&consoleTerminal, (const uint8_t *)sequence, (uint32_t)strlen(sequence));
    else typeAtTerminal(&consoleTerminal, (const uint8_t *)&letter, 1);
}
