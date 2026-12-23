// keys: shows what a terminal can: its signs and colours, and every key, click and paste as a
// program hears of it. What was heard is printed at the end. Also an example for X51Screen.h.
#include <stdio.h>
#include <string.h>
#include "X51Screen.h"

#define KEPT 64
static char heard[KEPT][96];
static int heardCount;

static const char *nameOf(uint32_t key) {
    static const char *const names[] = { "Enter", "Tab", "Backspace", "Escape", "Up", "Down", "Right", "Left", "Home", "End", "Page Up", "Page Down", "Insert", "Delete" };
    static char text[8];
    if (key >= X51KeyF1) snprintf(text, sizeof text, "F%u", (unsigned)(key - X51KeyF1 + 1));
    else if (key >= X51KeyEnter) return names[key - X51KeyEnter];
    else if (key == ' ') return "Space";
    else x51WriteLetter(key, text);
    return text;
}

static void note(const X51ScreenEvent *event) {
    static const char *const actions[] = { "press", "release", "drag", "wheel up", "wheel down" };
    char *line = heard[heardCount++ % KEPT], held[32];
    snprintf(held, sizeof held, "%s%s%s", event->modifiers & X51_MODIFIER_CONTROL ? "Control-" : "", event->modifiers & X51_MODIFIER_OPTION ? "Option-" : "", event->modifiers & X51_MODIFIER_SHIFT ? "Shift-" : "");
    switch (event->kind) {
    case X51EventKey: snprintf(line, sizeof heard[0], "key %s%s", held, nameOf(event->key)); break;
    case X51EventMouse: snprintf(line, sizeof heard[0], "mouse %s%s, button %d, row %d, column %d", held, actions[event->key], event->button, event->row, event->column); break;
    case X51EventPaste: snprintf(line, sizeof heard[0], "paste %u bytes: %.60s", (unsigned)strlen(event->text), event->text); break;
    case X51EventResized: snprintf(line, sizeof heard[0], "size %d x %d", x51ScreenColumns(), x51ScreenRows()); break;
    default: break;
    }
}

static void show(void) {
    static const char *const signs[] = {
        "┌─┬─┐ ┏━┳━┓ ╔═╦═╗ ╭───╮  ▁▂▃▄▅▆▇█ ▏▎▍▌▋▊▉█ ░▒▓█",
        "├─┼─┤ ┣━╋━┫ ╠═╬═╣ │ ╱ │  ⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏ ■□▪ ▲▼▶◀ ◆◇ ●○•·",
        "└─┴─┘ ┗━┻━┛ ╚═╩═╝ ╰───╯  ←↑→↓ ✓✔✗✘ ★☆ … — “so” ‹› «» ❯ ⏺ ⎿",
        "ÄÖÜ äöüß éèêë áàâãåæ ç íîï ñ óôõø úùû čřšž ąęł €£¥ °±×÷ 中"
    };
    const X51ScreenStyle usual = { 0, 0, 0 }, quiet = { X51_PALETTE(8), 0, 0 }, title = { X51_COLOR(0x101820), X51_PALETTE(4), X51_MARK_BOLD };
    int columns = x51ScreenColumns(), rows = x51ScreenRows();
    x51ClearScreen();
    x51FillScreen(0, 0, 1, columns, ' ', title);
    x51PutText(0, 1, columns - 2, "Keys, clicks and pastes. Control-C ends.", title);
    for (int index = 0; index < 4; index++) x51PutText(2 + index, 2, columns - 3, signs[index], usual);
    for (int index = 0; index < 16; index++) x51FillScreen(7, 2 + index * 2, 1, 2, ' ', (X51ScreenStyle){ 0, X51_PALETTE(index), 0 });
    for (int index = 0; index < 32; index++) x51FillScreen(8, 2 + index, 1, 1, ' ', (X51ScreenStyle){ 0, X51_COLOR((unsigned)(index * 8) << 16 | (unsigned)(255 - index * 8)), 0 });
    int column = 36;
    for (unsigned marks = 1; marks <= 8; marks *= 2) {
        static const char *const names[] = { "bold", "dim", "underlined", "reversed" };
        column += 1 + x51PutText(7, column, columns - column, names[marks == 1 ? 0 : marks == 2 ? 1 : marks == 4 ? 2 : 3], (X51ScreenStyle){ 0, 0, marks });
    }
    x51PutFrame(10, 0, rows - 10, columns, quiet);
    for (int row = rows - 2, index = heardCount - 1; row > 10 && index >= 0 && index > heardCount - KEPT; row--, index--) x51PutText(row, 2, columns - 4, heard[index % KEPT], usual);
    x51ShowScreen();
}

int main(void) {
    if (x51OpenScreen(X51_SCREEN_MOUSE) < 0) { fprintf(stderr, "keys: this is not a terminal that shows a whole screen\n"); return 1; }
    for (X51ScreenEvent event;;) {
        show();
        if (!x51ReadScreenEvent(&event, -1)) continue;
        if (event.kind == X51EventEnd || (event.kind == X51EventKey && event.key == 'c' && event.modifiers == X51_MODIFIER_CONTROL)) break;
        note(&event);
    }
    x51CloseScreen();
    for (int index = heardCount > KEPT ? heardCount - KEPT : 0; index < heardCount; index++) puts(heard[index % KEPT]);
    return 0;
}
