// Questions in a small window, a line to type in, and the clipboard.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"

// MARK: - The clipboard: that of the computer underneath, or else a file, so that it outlives the program

#define CLIPBOARD_DEVICE "/dev/clipboard"
#define CLIPBOARD_LIMIT X51_LONGEST_CLIPBOARD

static void clipboardPath(char path[128]) {
    const char *home = getenv("HOME");
    snprintf(path, 128, "%.90s/.desktop", home ? home : "/Home");
    mkdir(path, 0755);
    strlcat(path, "/Clipboard", 128);
}

int copyToClipboard(const char *text, int length) {
    char path[128];
    int device = length ? open(CLIPBOARD_DEVICE, O_WRONLY) : -1;
    if (device >= 0) { write(device, text, (size_t)length); close(device); }     // an error: there is only the file
    clipboardPath(path);
    int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) return -X51ErrorAccessDenied;
    int written = length ? (int)write(descriptor, text, (size_t)length) : 0;
    close(descriptor);
    return written == length ? 0 : -X51ErrorNoSpace;
}

// Whether there is such a clipboard; it may have no text.
static int readSharedClipboard(char **text, int *length) {
    int device = open(CLIPBOARD_DEVICE, O_RDONLY), capacity = 0;
    ssize_t count = -1;
    *text = NULL;
    *length = 0;
    if (device < 0) return 0;
    for (;;) {
        if (*length == capacity) {
            char *longer = realloc(*text, (size_t)(capacity = capacity ? capacity * 2 : 16384));
            if (!longer) { *length = 0; break; }
            *text = longer;
        }
        count = read(device, *text + *length, (size_t)(capacity - *length));
        if (count <= 0) break;
        *length += (int)count;
    }
    close(device);
    if (!*length) { free(*text); *text = NULL; }
    return count >= 0;
}

char *readClipboard(int *length) {
    char path[128], *text;
    if (readSharedClipboard(&text, length)) return text;
    struct X51FileInformation information;
    clipboardPath(path);
    int descriptor = open(path, O_RDONLY);
    if (descriptor < 0) return NULL;
    if (x51DescriptorInformation(descriptor, &information) == 0 && information.size && information.size <= CLIPBOARD_LIMIT) text = malloc(information.size);
    *length = text ? (int)read(descriptor, text, information.size) : 0;
    close(descriptor);
    if (*length <= 0) { free(text); return NULL; }
    return text;
}

// MARK: - A line to type in

void setField(TextField *field, const char *text) {
    strlcpy(field->text, text, sizeof field->text);
    field->caret = (int)strlen(field->text);
    field->shift = 0;
}

int editField(TextField *field, uint32_t usage, uint32_t modifiers) {
    char typed[8], *text = field->text;
    int length = (int)strlen(text);
    switch (usage) {
    case 0x2A: if (!field->caret) return 1; memmove(text + field->caret - 1, text + field->caret, (size_t)(length - field->caret + 1)); field->caret--; return 1;
    case 0x4C: if (field->caret < length) memmove(text + field->caret, text + field->caret + 1, (size_t)(length - field->caret)); return 1;
    case 0x50: if (field->caret) field->caret--; return 1;
    case 0x4F: if (field->caret < length) field->caret++; return 1;
    case 0x4A: case 0x52: field->caret = 0; return 1;
    case 0x4D: case 0x51: field->caret = length; return 1;
    default: break;
    }
    if (textForKey(usage, modifiers, typed) != 1 || typed[0] < ' ' || length + 1 >= (int)sizeof field->text) return 0;
    memmove(text + field->caret + 1, text + field->caret, (size_t)(length - field->caret + 1));
    text[field->caret++] = typed[0];
    return 1;
}

// How far the text is moved to the left, so that the caret is in sight. A click does not move it.
static int shiftOf(const TextField *field, int room, int *caretX) {
    static char before[X51_LONGEST_PATH];
    strlcpy(before, field->text, sizeof before);
    before[field->caret] = 0;
    *caretX = textWidth(&smallFont, before);
    int shift = field->shift < *caretX ? field->shift : *caretX;
    return *caretX - room > shift ? *caretX - room : shift;
}

void clickField(TextField *field, Rectangle frame, int x) {
    int caretX, shift = shiftOf(field, frame.width - 20, &caretX), letter = 0;
    for (int left = frame.x + 9 - shift; field->text[letter]; letter++) {
        int width = textWidth(&smallFont, (char[]){ field->text[letter], 0 });
        if (x < left + width / 2) break;
        left += width;
    }
    field->caret = letter;
    field->shift = shift;
}

void drawField(const Surface *surface, Rectangle frame, const TextField *field, int isActive, int isSelected) {
    fill(surface, frame.x, frame.y, frame.width, frame.height, isActive ? COLOR_ACCENT : COLOR_EDGE)->cornerRadius = 6;
    fill(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 2, 0xFF121A26)->cornerRadius = 5;
    int caretX, offset = shiftOf(field, frame.width - 20, &caretX);
    int top = frame.y + (frame.height - smallFont.cellHeight) / 2;
    setClip((Rectangle){ frame.x + 6, frame.y, frame.width - 12, frame.height });
    if (isSelected && field->text[0]) fill(surface, frame.x + 7 - offset, top, textWidth(&smallFont, field->text) + 4, smallFont.cellHeight, 0xFF2F5F96)->cornerRadius = 3;
    drawText(&smallFont, surface, frame.x + 9 - offset, top, field->text, COLOR_INK);
    if (isActive) fill(surface, frame.x + 8 + caretX - offset, top + 1, 2, smallFont.cellHeight - 2, COLOR_ACCENT_WARM);
    clearClip();
}

// MARK: - Questions

static Window *dialog;
static char dialogTitle[320], dialogDetail[128];
static void (*questionAnswered)(int choice);
static void (*textAnswered)(const char *text);
static TextField dialogField;
static int hasField, noChoice;

static Rectangle dialogFieldFrame(const Window *window) { return (Rectangle){ 18, 68, window->width - 36, 28 }; }

static void clickDialog(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    Rectangle frame = dialogFieldFrame(window);
    if (!hasField || kind != WindowButtonDown || button || isEmpty(intersection(frame, (Rectangle){ x, y, 1, 1 }))) return;
    clickField(&dialogField, frame, x);
    redrawWindow(window);
}

static void drawDialog(Window *window) {
    fill(&window->surface, 0, 0, window->width, window->height, COLOR_PAPER);
    drawText(&boldFont, &window->surface, 18, 18, fittedText(&boldFont, dialogTitle, window->width - 36), COLOR_INK);
    drawText(&smallFont, &window->surface, 18, 42, dialogDetail, COLOR_INK_QUIET);
    if (hasField) drawField(&window->surface, dialogFieldFrame(window), &dialogField, window->isFocused, 0);
}

static void closeDialog(Window *window) { dialog = NULL; closeWindow(window); }

static void declineDialog(Window *window) {
    void (*answered)(int choice) = hasField ? NULL : questionAnswered;
    closeDialog(window);
    if (answered) answered(noChoice);
}

static void answerDialog(Window *window, Button *button) {
    int choice = button->tag;
    void (*answered)(int choice) = questionAnswered;
    void (*named)(const char *text) = textAnswered;
    closeDialog(window);
    if (hasField) { if (choice == 0 && named) named(dialogField.text); }
    else if (answered) answered(choice);
}

static void pressDialogKey(Window *window, uint32_t usage, uint32_t modifiers) {
    if (usage == 0x29) { declineDialog(window); return; }
    if (!hasField) return;
    if (usage == 0x28 || usage == 0x58) {
        void (*named)(const char *text) = textAnswered;
        closeDialog(window);
        if (named) named(dialogField.text);
    } else if (editField(&dialogField, usage, modifiers)) redrawWindow(window);
}

static void openDialog(const char *title, const char *detail, const char *const *labels, int labelCount, int width) {
    extern const char *applicationName;
    if (dialog) closeDialog(dialog);
    strlcpy(dialogTitle, title, sizeof dialogTitle);
    strlcpy(dialogDetail, detail, sizeof dialogDetail);
    int each = 100;     // all as wide as the widest needs
    for (int index = 0; index < labelCount; index++) if (buttonWidth(labels[index]) > each) each = buttonWidth(labels[index]);
    int titleWidth = 36 + textWidth(&boldFont, dialogTitle), detailWidth = 36 + textWidth(&smallFont, dialogDetail), buttonsWidth = 26 + labelCount * (each + 10);
    if (titleWidth > width) width = titleWidth;
    if (detailWidth > width) width = detailWidth;
    if (buttonsWidth > width) width = buttonsWidth;
    int height = hasField ? 152 : 116;
    struct X51DisplayInformation display = readDisplay();
    if (width > (int)display.width - 40) width = (int)display.width - 40;
    dialog = createWindow(applicationName ? applicationName : "X51", width, height, 0);
    dialog->isAuxiliary = 1;
    dialog->x = ((int)display.width - width) / 2;
    dialog->y = 250;
    dialog->draw = drawDialog;
    dialog->closeWanted = declineDialog;
    noChoice = labelCount - 1;
    dialog->keyPressed = pressDialogKey;
    dialog->pointerEvent = clickDialog;
    dialog->focusChanged = redrawWindow;
    for (int index = 0; index < labelCount; index++) {
        addButton(dialog, width - 18 - (labelCount - index) * (each + 10) + 10, height - 44, each, 30, labels[index], answerDialog)->tag = index;
    }
}

void askQuestion(const char *title, const char *detail, const char *const *labels, int labelCount, void (*answered)(int choice)) {
    hasField = 0;
    questionAnswered = answered;
    openDialog(title, detail, labels, labelCount, 0);
}

void askForText(const char *title, const char *detail, const char *text, const char *label, void (*answered)(const char *text)) {
    const char *const labels[] = { label, "Cancel" };
    hasField = 1;
    setField(&dialogField, text);
    textAnswered = answered;
    openDialog(title, detail, labels, 2, 440);
}

void updateQuestion(const char *detail) {
    if (!dialog || strcmp(dialogDetail, detail) == 0) return;
    strlcpy(dialogDetail, detail, sizeof dialogDetail);
    redrawWindow(dialog);
}

void closeQuestion(void) { if (dialog) closeDialog(dialog); }

void showNotice(const char *title, const char *detail) {
    static const char *const labels[] = { "OK" };
    askQuestion(title, detail, labels, 1, NULL);
    beep();
}
