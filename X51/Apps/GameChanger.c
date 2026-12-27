// Game Changer's supplied catalog and presentation, on X51's native desktop.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "Toolkit.h"
#include "GameChangerCatalog.h"

#define COUNT(array) ((int)(sizeof(array) / sizeof((array)[0])))
typedef struct { char name[64]; Surface surface; } Artwork;
typedef struct {
    Rectangle viewport, cards[4], icons[4], dots[16], games[2];
    const LauncherSizing *sizing;
    double scale;
    int titleY, labelY, dotCount;
} Layout;
static Artwork artwork[256];
static int artworkCount;
static Window *window;
static Surface backdrop;
static Layout layout;
static int section, selected, pointerMode, hovered = -1, letterbox, grid;
static int gridSelected = -1, gridScroll;
static int oldSection, oldPage, slideDirection, fading, pendingSection;
static uint32_t transitionTime, lastMovement, lastClick, startupTime;
static double startupDelay[4], startupHeight[4];
static int pointerX = -1, dragX, dragging, motion;
static int confirmsPower;
static char notice[256];
static MenuItem *letterboxItem;

static int rounded(double value) { return (int)floor(value + 0.5); }
static uint32_t milliseconds(void) { return x51Milliseconds(); }
static int page(void) { return selected / 4; }
static int pages(void) { return (launcherSections[section].count + 3) / 4; }
static Surface *picture(const char *name) {
    for (int index = 0; index < artworkCount; index++) if (!strcmp(artwork[index].name, name)) return &artwork[index].surface;
    return NULL;
}
static Surface blueLabels[COUNT(launcherItems)];
static void *artworkMemory;
static int readArtwork(void) {
    FILE *file = fopen("/System/GameChanger/Artwork", "rb");
    uint32_t header[2];
    if (!file) return 0;
    if (fread(header, sizeof header, 1, file) != 1 || bigEndian(header[0]) != 0x4743494d || bigEndian(header[1]) > COUNT(artwork)) { fclose(file); return 0; }
    int count = (int)bigEndian(header[1]);
    fseek(file, 0, SEEK_END);
    long bytes = ftell(file);
    fseek(file, 8, SEEK_SET);
    uint32_t labelBytes = 0;
    for (int index = 0; index < count; index++) {
        char name[64];
        if (fread(name, sizeof name, 1, file) != 1 || fread(header, sizeof header, 1, file) != 1) { fclose(file); return 0; }
        uint32_t width = bigEndian(header[0]), height = bigEndian(header[1]);
        if (!width || width > 4096 || !height || height > 4096) { fclose(file); return 0; }
        uint32_t size = width * height * 4;
        if (!strncmp(name, "label", 5)) labelBytes += size;
        fseek(file, size, SEEK_CUR);
    }
    fseek(file, 8, SEEK_SET);
    uint32_t share, offset = 0;
    artworkMemory = x51CreateShare((uint32_t)bytes + labelBytes, X51ShareVideo, &share);
    if (!artworkMemory) { fclose(file); return 0; }
    for (int index = 0; index < count; index++) {
        Artwork *one = &artwork[index];
        if (fread(one->name, sizeof one->name, 1, file) != 1 || !memchr(one->name, 0, sizeof one->name) || fread(header, sizeof header, 1, file) != 1) break;
        int width = (int)bigEndian(header[0]), height = (int)bigEndian(header[1]);
        if (width < 1 || width > 4096 || height < 1 || height > 4096 || (uint32_t)width * height * 4 > (uint32_t)bytes - offset) break;
        one->surface = (Surface){share, (uint32_t)width * 4, width, height, 1, (char *)artworkMemory + offset, NULL};
        if (fread(one->surface.memory, (size_t)width * height * 4, 1, file) != 1) break;
        offset += (uint32_t)width * height * 4;
        artworkCount++;
    }
    fclose(file);
    if (artworkCount != count) return 0;
    for (int index = 0; index < COUNT(launcherItems); index++) {
        char key[24]; snprintf(key, sizeof key, "label%d", index);
        Surface *label = picture(key);
        if (!label) return 0;
        uint32_t size = label->bytesPerRow * label->height;
        if (size > (uint32_t)bytes + labelBytes - offset) return 0;
        blueLabels[index] = *label;
        blueLabels[index].memory = (char *)artworkMemory + offset;
        const unsigned char *white = label->memory;
        unsigned char *blue = blueLabels[index].memory;
        for (uint32_t pixel = 0; pixel < size; pixel += 4) {
            blue[pixel] = white[pixel];
            blue[pixel + 1] = 0;
            blue[pixel + 2] = (white[pixel] * 158 + 127) / 255;
            blue[pixel + 3] = white[pixel];
        }
        offset += size;
    }
    return 1;
}

// Sizes come from the original JSON. Width AND height determine the design size, so a
// short ultrawide display cannot select a tall layout whose controls fall off its edges.
static Layout makeLayout(int width, int height, int boxed, int numberOfPages) {
    Layout made = {0};
    made.viewport = (Rectangle){0, 0, width, height};
    if (boxed) {
        if ((int64_t)width * 9 > (int64_t)height * 16) made.viewport.width = height * 16 / 9;
        else made.viewport.height = width * 9 / 16;
        made.viewport.x = (width - made.viewport.width) / 2;
        made.viewport.y = (height - made.viewport.height) / 2;
    }
    int available = made.viewport.width;
    if (available > made.viewport.height * 16 / 9) available = made.viewport.height * 16 / 9;
    made.sizing = &launcherSizes[0];
    for (int index = 0; index < COUNT(launcherSizes); index++) {
        const LauncherSizing *one = &launcherSizes[index];
        if (one->width <= available && one->height <= made.viewport.height) made.sizing = one;
    }
    const LauncherSizing *s = made.sizing;
    made.scale = fmin((double)made.viewport.width / s->width, (double)made.viewport.height / s->height);
    double scale = made.scale, gap = s->gap * scale, cell = (made.viewport.width - 5 * gap) / 4;
    int icon = rounded(s->icon * 2 * scale), selection = rounded((s->icon * 2 + s->selection) * scale);
    int cardHeight = rounded((s->icon * 2 + s->selection + 40) * scale);
    int top = made.viewport.y + (made.viewport.height - cardHeight) / 2;
    for (int index = 0; index < 4; index++) {
        int center = made.viewport.x + rounded(gap + cell / 2 + index * (cell + gap));
        made.cards[index] = (Rectangle){center - selection / 2, top, selection, cardHeight};
        made.icons[index] = (Rectangle){center - icon / 2, top + (selection - icon) / 2, icon, icon};
    }
    made.labelY = top + selection;
    made.titleY = made.viewport.y + rounded(s->titleTop * scale);
    made.dotCount = numberOfPages > 16 ? 16 : numberOfPages;
    for (int index = 0; index < made.dotCount; index++) {
        int row = index / 12, inRow = made.dotCount - row * 12;
        if (inRow > 12) inRow = 12;
        int diameter = rounded(14 * scale), stride = rounded(42 * scale);
        int total = (inRow - 1) * stride + diameter;
        made.dots[index] = (Rectangle){made.viewport.x + (made.viewport.width - total) / 2 + index % 12 * stride,
            made.viewport.y + made.viewport.height - rounded((54 + row * 28) * scale), diameter, diameter};
    }
    double buttonScale = scale * s->icon / 84;
    for (int index = 0; index < 2; index++) made.games[index] = (Rectangle){
        made.viewport.x + made.viewport.width - rounded((322 - index * 152) * buttonScale),
        made.viewport.y + made.viewport.height - rounded(74 * buttonScale),
        rounded(140 * buttonScale), rounded(44 * buttonScale)};
    return made;
}
static int contains(Rectangle r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height; }
static void stretch(const Surface *source, const Surface *target, Rectangle destination, int opacity, int radius) {
    if (!source || !source->memory || destination.width <= 0 || destination.height <= 0) return;
    struct X51DrawCommand *command = placeSurface(X51DrawScaleBlend, source, target, destination.x, destination.y);
    command->destinationWidth = (int16_t)destination.width;
    command->destinationHeight = (int16_t)destination.height;
    command->opacity = (uint32_t)opacity;
    command->sourceByteOffset = (uint32_t)((char *)source->memory - (char *)artworkMemory);
    command->cornerRadius = (uint32_t)radius;
}
static void image(const Surface *target, const char *name, int center, int top, double scale, int opacity) {
    Surface *source = picture(name);
    if (!source) return;
    int width = rounded(source->width * scale), height = rounded(source->height * scale);
    stretch(source, target, (Rectangle){center - width / 2, top, width, height}, opacity, 0);
}
static double stringWidth(const char *text, double size) {
    double width = 0;
    for (; *text; text++) { char key[24]; snprintf(key, sizeof key, "glyph%d", (unsigned char)*text); Surface *glyph = picture(key); if (glyph) width += (glyph->width - 2) * size / 56; }
    return width;
}
static void string(const Surface *target, const char *text, double x, int y, double size, int opacity) {
    for (; *text; text++) {
        char key[24]; snprintf(key, sizeof key, "glyph%d", (unsigned char)*text);
        Surface *glyph = picture(key);
        if (!glyph) continue;
        stretch(glyph, target, (Rectangle){rounded(x), y, rounded(glyph->width * size / 56), rounded(glyph->height * size / 56)}, opacity, 0);
        x += (glyph->width - 2) * size / 56;
    }
}
static void changedSize(Window *shown) {
    layout = makeLayout(shown->width, shown->height, letterbox, pages());
    finishDrawing();
    releaseSurface(&backdrop);
    backdrop = createSurface(shown->width, shown->height, 4);
    if (!backdrop.memory) return;
    fill(&backdrop, 0, 0, shown->width, shown->height, 0xff000000);
    Rectangle v = layout.viewport;
    Surface *background = picture("background");
    if (background) {
        double scale = fmax((double)v.width / background->width, (double)v.height / background->height);
        int width = rounded(background->width * scale), height = rounded(background->height * scale);
        setClip(v);
        stretch(background, &backdrop, (Rectangle){v.x + (v.width - width) / 2, v.y + (v.height - height) / 2, width, height}, 255, 0);
        // Premultiplied black overlay: the original's 70% to 50% gradient.
        drawGradient(&backdrop, v.x, v.y, v.width, v.height, 0xb3000000, 0x80000000);
        clearClip();
    }
    finishDrawing();
}
static void drawItems(const Surface *target, int whichSection, int whichPage, int offset, int opacity, int highlight) {
    const LauncherSection *items = &launcherSections[whichSection];
    for (int index = 0; index < 4 && whichPage * 4 + index < items->count; index++) {
        int number = items->first + whichPage * 4 + index;
        Rectangle card = layout.cards[index], icon = layout.icons[index];
        card.x += offset; icon.x += offset;
        double elapsed = (milliseconds() - startupTime) / 1000.0 - startupDelay[index];
        int bounce = 0;
        if (elapsed >= 0 && elapsed < 4) {
            // The original startup spring: response 1.75 seconds, damping fraction 0.5.
            double frequency = 2 * M_PI / 1.75, damped = frequency * sqrt(0.75);
            bounce = rounded(-startupHeight[index] * layout.scale * exp(-frequency * 0.5 * elapsed)
                * (cos(damped * elapsed) + frequency * 0.5 / damped * sin(damped * elapsed)));
        }
        card.y += bounce; icon.y += bounce;
        int chosen = highlight && selected % 4 == index;
        uint32_t highlightColor = (uint32_t)(opacity / 5) * 0x01010101u;
        if (chosen) drawGradient(target, card.x, card.y, card.width, card.width, highlightColor, highlightColor)->cornerRadius = rounded(layout.sizing->corner * 1.334 * layout.scale);
        stretch(picture(launcherItems[number].icon), target, icon, opacity, rounded(layout.sizing->corner * layout.scale));
        char key[24]; snprintf(key, sizeof key, "label%d", number);
        Surface *label = chosen ? picture(key) : &blueLabels[number];
        if (label) {
            double scale = layout.sizing->label / 54 * layout.scale;
            int width = rounded(label->width * scale), height = rounded(label->height * scale);
            if (width > card.width + rounded(layout.sizing->gap * layout.scale)) { double fit = (card.width + layout.sizing->gap * layout.scale) / width; width = rounded(width * fit); height = rounded(height * fit); }
            stretch(label, target, (Rectangle){card.x + (card.width - width) / 2, layout.labelY + bounce, width, height}, rounded(opacity * (chosen ? 0.85 : 0.8)), 0);
        }
    }
}
static double gridScale(void) { return fmin(1, layout.viewport.width / 968.0); }
static int gridScrollLimit(void) {
    int limit = rounded(880 * gridScale()) - layout.viewport.height;
    return limit > 0 ? limit : 0;
}
static Rectangle gridCell(int index) {
    double scale = gridScale();
    int left = layout.viewport.x + (layout.viewport.width - rounded(904 * scale)) / 2;
    int height = rounded(880 * scale);
    int top = layout.viewport.y + (layout.viewport.height > height ? (layout.viewport.height - height) / 2 : 0) + rounded(32 * scale);
    if (gridScroll > gridScrollLimit()) gridScroll = gridScrollLimit();
    top -= gridScroll;
    return (Rectangle){left + rounded((index % 5) * 186 * scale), top + rounded((index / 5) * 208 * scale), rounded(160 * scale), rounded(192 * scale)};
}
static void drawGrid(const Surface *target) {
    for (int index = 0; index < 20; index++) {
        Rectangle cell = gridCell(index);
        double scale = gridScale();
        int size = rounded(144 * scale), icon = rounded(112 * scale), gap = rounded(7 * scale);
        char key[24]; snprintf(key, sizeof key, "gridLabel%d", index);
        Surface *label = picture(key);
        int labelHeight = label ? rounded(label->height * scale / 2) : 0;
        int top = cell.y + rounded((cell.height - size - gap - labelHeight) / 2.0);
        fill(target, cell.x + (cell.width - size) / 2, top, size, size, gridSelected == index ? 0x4d4d4d4d : 0x1a1a1a1a)->cornerRadius = rounded(12 * scale);
        stretch(picture(launcherItems[index].icon), target, (Rectangle){cell.x + (cell.width - icon) / 2, top + (size - icon) / 2, icon, icon}, 255, 0);
        image(target, key, cell.x + cell.width / 2, top + size + gap, scale / 2, 255);
    }
}
static double slideProgress(double elapsed) {
    double low = 0, high = 1, t = 0;
    for (int step = 0; step < 16; step++) {
        t = (low + high) / 2;
        double x = 3 * (1 - t) * (1 - t) * t * 0.33 + 3 * (1 - t) * t * t * 0.1 + t * t * t;
        if (x < elapsed) low = t; else high = t;
    }
    return 3 * (1 - t) * t * t + t * t * t;
}
static void draw(Window *shown) {
    const Surface *target = &shown->surface;
    if (!backdrop.memory || backdrop.scale != displayScale) changedSize(shown);
    if (!grid && backdrop.memory) placeSurface(X51DrawCopy, &backdrop, target, 0, 0);
    else fill(target, 0, 0, shown->width, shown->height, 0xff000000);
    setClip(layout.viewport);
    const LauncherSizing *s = layout.sizing;
    Rectangle v = layout.viewport;
    double scale = layout.scale, elapsed = (milliseconds() - transitionTime) / 1000.0;
    int opacity = 255;
    if (fading) {
        if (elapsed < 0.375) opacity = rounded(255 * (1 - elapsed / 0.375));
        else {
            if (section != pendingSection) { section = pendingSection; selected = 0; hovered = -1; layout = makeLayout(shown->width, shown->height, letterbox, pages()); }
            opacity = rounded(255 * fmin(1, (elapsed - 0.375) / 0.375));
            if (elapsed >= 0.75) fading = 0;
        }
    }
    if (grid) drawGrid(target);
    else {
        char title[24]; snprintf(title, sizeof title, "title%d", section);
        image(target, title, v.x + v.width / 2, layout.titleY, s->title / 72 * scale, opacity);
        if (slideDirection && elapsed < 0.6) {
            double eased = slideProgress(elapsed / 0.6);
            int offset = rounded(slideDirection * v.width * (1 - eased));
            drawItems(target, oldSection, oldPage, offset - slideDirection * v.width, opacity, 0);
            drawItems(target, section, page(), offset, opacity, 1);
        } else { slideDirection = 0; drawItems(target, section, page(), 0, opacity, 1); }
    }
    Surface *logo = picture("logo");
    if (logo) {
        int width = rounded(s->title * 6.8 * scale);
        stretch(logo, target, (Rectangle){v.x + rounded(30 * scale), v.y + rounded(30 * scale), width, rounded((double)width * logo->height / logo->width)}, 255, 0);
    }
    time_t now = time(NULL); struct tm *date = localtime(&now);
    char clock[80];
    strftime(clock, sizeof clock, "%I:%M %p", date);
    if (clock[0] == '0') memmove(clock, clock + 1, strlen(clock));
    double right = v.x + v.width - s->clockRight * scale;
    string(target, clock, right - stringWidth(clock, s->clock * scale), v.y + rounded(s->clockTop * scale), s->clock * scale, 255);
    strftime(clock, sizeof clock, "%A, %b %e", date);
    string(target, clock, right - stringWidth(clock, s->date * scale), v.y + rounded((s->clockTop + s->clock * 1.36 + s->clockGap) * scale), s->date * scale, 179);
    if (!grid && pages() > 1) for (int index = 0; index < layout.dotCount; index++) {
        Rectangle dot = layout.dots[index];
        fill(target, dot.x, dot.y, dot.width, dot.height, index == page() ? 0xffffffff : 0x4d4d4d4d)->cornerRadius = dot.width / 2;
    }
    Surface *hint = picture(pointerMode ? "hideMouse" : "showMouse"), *escape = picture("escape");
    int hintX = v.x + rounded(38 * scale), hintY = v.y + v.height - rounded((38 + s->hintTitle * 1.4 + s->hintSubtitle * 1.4) * scale);
    if (hint) stretch(hint, target, (Rectangle){hintX, hintY, rounded(hint->width * s->hintTitle / 24 * scale), rounded(hint->height * s->hintTitle / 24 * scale)}, 255, 0);
    if (escape) stretch(escape, target, (Rectangle){hintX, hintY + rounded(s->hintTitle * 1.4 * scale), rounded(escape->width * s->hintSubtitle / 20 * scale), rounded(escape->height * s->hintSubtitle / 20 * scale)}, 128, 0);
    if (!pointerMode && motion && milliseconds() - lastMovement < 5000) {
        double x = v.x + v.width / 2.0, y = v.y + v.height * 0.72, radius = 32 * scale;
        drawArc(target, x, y, radius, 0, 2 * M_PI, 3 * scale, 0x33191919);
        drawArc(target, x, y, radius, -M_PI / 2, -M_PI / 2 + 2 * M_PI * fmin(1, abs(motion) / 175.0), 3 * scale, 0xcc00cc00);
        double direction = motion > 0 ? 1 : -1;
        drawLine(target, x - direction * 5 * scale, y - 8 * scale, x + direction * 5 * scale, y, 3 * scale, 0xcc00cc00);
        drawLine(target, x + direction * 5 * scale, y, x - direction * 5 * scale, y + 8 * scale, 3 * scale, 0xcc00cc00);
    }
    for (int index = 0; index < 2; index++) {
        Rectangle button = layout.games[index];
        double buttonScale = scale * s->icon / 84;
        const char *title = index ? "Arcade" : "VCS", *shortcut = index ? "Cmd-A" : "Cmd-V";
        fill(target, button.x, button.y, button.width, button.height, 0xff1b2433)->cornerRadius = rounded(8 * buttonScale);
        string(target, title, button.x + (button.width - stringWidth(title, 18 * buttonScale)) / 2,
            button.y + rounded(2 * buttonScale), 18 * buttonScale, 255);
        string(target, shortcut, button.x + (button.width - stringWidth(shortcut, 11 * buttonScale)) / 2,
            button.y + rounded(26 * buttonScale), 11 * buttonScale, 179);
    }
    if (notice[0]) {
        int width = v.width - 40, y = v.y + v.height - 112;
        fill(target, v.x + 20, y, width, 52, 0xf01b2433)->cornerRadius = 8;
        drawText(&textFont, target, v.x + 32, y + 15, fittedText(&textFont, notice, width - 24), COLOR_INK);
    }
    clearClip();
    uint32_t startupElapsed = milliseconds() - startupTime;
    if (startupElapsed < 500) {
        uint32_t black = (uint32_t)rounded(255 * (1 - startupElapsed / 500.0)) << 24;
        drawGradient(target, 0, 0, shown->width, shown->height, black, black);
    }
    shown->isAnimating = fading || slideDirection || startupElapsed < 4200;
}
static void say(const char *message) { strlcpy(notice, message, sizeof notice); redrawWindow(window); }
static void changeSection(int next) {
    if (fading || next == section) return;
    slideDirection = 0; pendingSection = next; fading = 1; transitionTime = milliseconds();
    confirmsPower = 0; notice[0] = 0; redrawWindow(window);
}
static void moveSelection(int direction) {
    if (fading || grid) return;
    oldSection = section; oldPage = page();
    int count = launcherSections[section].count;
    selected = (selected + direction + count) % count;
    if (page() != oldPage) { slideDirection = direction; transitionTime = milliseconds(); }
    hovered = -1; notice[0] = 0; confirmsPower = 0; redrawWindow(window);
}
static void finished(int status, const char *said) {
    raiseWindow(window);
    if (status) say(said[0] ? said : "The application did not start.");
    else redrawWindow(window);
}
static void launch(const char *path, const char *argument) {
    char *arguments[] = {(char *)path, (char *)argument, NULL};
    int result = runProgram(path, arguments, finished);
    if (result < 0) { say(strerror(-result)); return; }
    tellServer(WindowHide, "");
}
static void launchVCS(MenuItem *item) { launch("/Apps/VCS", NULL); }
static void launchArcade(MenuItem *item) { launch("/Apps/Arcade", NULL); }
static void activateItem(int number) {
    if (fading || slideDirection || number < 0 || number >= COUNT(launcherItems)) return;
    const LauncherItem *item = &launcherItems[number];
    if (!grid) for (int index = 0; index < COUNT(launcherSections); index++) if (!strcmp(item->name, launcherSections[index].name)) { changeSection(index); return; }
    if (grid && !item->action[0]) return;
    if (!strcmp(item->action, "quit")) { exit(0); }
    if (!strcmp(item->name, "Pac Man")) { launch("/Apps/Arcade", "puckman"); return; }
    if (!strcmp(item->name, "Arcade64")) { launch("/Apps/Arcade", NULL); return; }
    if (!strcmp(item->name, "Safari")) { launch("/Apps/Browser", NULL); return; }
    if (!strcmp(item->action, "restart") || !strcmp(item->action, "logout")) {
        if (confirmsPower != number + 1) { confirmsPower = number + 1; say("Select again to confirm; Up cancels."); return; }
        int result = x51SwitchPower(!strcmp(item->action, "restart") ? X51PowerRestart : X51PowerOff);
        say(strerror(-result)); return;
    }
    if (!strcmp(item->action, "sleep")) { say("Sleep is not available on X51. Q returns to the desktop."); return; }
    if (!strcmp(item->action, "wine")) { say("BigPEmu needs Wine, which is not available on X51."); return; }
    say("This category has no games configured in the supplied Game Changer catalog.");
}
static void selectItem(void) { activateItem(launcherSections[section].first + selected); }
static void back(void) { confirmsPower = 0; notice[0] = 0; if (grid) { grid = 0; hovered = -1; } else changeSection(0); redrawWindow(window); }
static void toggleLetterbox(MenuItem *item) {
    letterbox = !letterbox; letterboxItem->isChecked = letterbox;
    saveSetting("GameChanger", "Letterbox", letterbox ? "yes" : "no");
    redrawMenu(letterboxItem->menu); changedSize(window); redrawWindow(window);
}
static void pressKey(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (usage == 0x14) exit(0);                       // Q
    if (usage == 0x29) { pointerMode = !pointerMode; tellServer(WindowPointerVisibility, pointerMode ? "visible" : "hidden"); hovered = -1; motion = 0; pointerX = -1; }
    else if (usage == 0x0a) { grid = !grid; hovered = -1; gridSelected = -1; gridScroll = 0; }
    else if (usage == 0x0f) { toggleLetterbox(NULL); return; }
    else if (usage == 0x50) moveSelection(-1);
    else if (usage == 0x4f) moveSelection(1);
    else if (usage == 0x52 || usage == 0x2a) back();
    else if (usage == 0x51 || usage == 0x28 || usage == 0x2c) {
        if (grid) { if (hovered >= 0) { gridSelected = hovered; activateItem(hovered); } }
        else selectItem();
    }
    redrawWindow(shown);
}
static void pointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    if (kind == WindowPointerLeft) { hovered = -1; pointerX = -1; redrawWindow(shown); return; }
    if (kind == WindowPointerMoved) {
        if (pointerMode) {
            hovered = -1;
            int count = grid ? 20 : launcherSections[section].count - page() * 4;
            if (!grid && count > 4) count = 4;
            for (int index = 0; index < count; index++) if (contains(grid ? gridCell(index) : layout.cards[index], x, y)) hovered = index;
            if (!grid && hovered >= 0) selected = page() * 4 + hovered;
        } else if (pointerX >= 0 && contains(layout.viewport, x, y)) {
            int difference = x - pointerX;
            if (difference && (difference < 0) != (motion < 0)) motion = 0;
            motion += difference;
            if (difference) lastMovement = milliseconds();
            if (abs(motion) >= 175) { moveSelection(motion > 0 ? 1 : -1); motion = 0; }
        }
        pointerX = x; redrawWindow(shown); return;
    }
    if (kind == WindowButtonDown) {
        if (button == 1) { back(); return; }
        if (button == 2) { selectItem(); return; }
        if (button != 0 || !contains(layout.viewport, x, y)) return;
        dragX = x; dragging = 1;
    }
    if (kind != WindowButtonUp || button != 0 || !dragging) return;
    dragging = 0;
    if (!contains(layout.viewport, x, y)) return;
    if (!pointerMode) { selectItem(); return; }
    if (abs(x - dragX) > rounded(50 * layout.scale)) { moveSelection(x < dragX ? 1 : -1); return; }
    for (int index = 0; index < 2; index++) if (contains(layout.games[index], x, y)) {
        if (index) launchArcade(NULL); else launchVCS(NULL);
        return;
    }
    if (grid) {
        for (int index = 0; index < 20; index++) if (contains(gridCell(index), x, y)) { gridSelected = index; redrawWindow(shown); activateItem(index); return; }
    } else {
        int count = launcherSections[section].count - page() * 4;
        for (int index = 0; index < count && index < 4; index++) if (contains(layout.cards[index], x, y)) { selected = page() * 4 + index; selectItem(); return; }
        if (pages() > 1) for (int index = 0; index < layout.dotCount; index++) if (contains(layout.dots[index], x, y)) { selected = index * 4; redrawWindow(shown); return; }
    }
    uint32_t now = milliseconds();
    if (lastClick && now - lastClick < 400) { back(); lastClick = 0; } else lastClick = now;
}
static void scroll(Window *shown, int lines) {
    if (grid) {
        gridScroll += lines * rounded(32 * gridScale());
        if (gridScroll < 0) gridScroll = 0;
        if (gridScroll > gridScrollLimit()) gridScroll = gridScrollLimit();
        hovered = -1;
        redrawWindow(shown);
    } else if (lines) moveSelection(lines > 0 ? 1 : -1);
}
static void tick(void) { if (motion && milliseconds() - lastMovement >= 5000) motion = 0; redrawWindow(window); }
static void displayChanged(int width, int height) { resizeWindow(window, width, height); }
static int checkLayouts(void) {
    const int sizes[][2] = {{640,480},{800,600},{1024,768},{1280,720},{1280,800},{1366,768},{1366,1024},{1440,810},{1600,900},{1920,1080},{1920,1200},{2048,1152},{2560,1080},{2560,1440},{2880,1620},{3440,1440},{3840,2160},{5120,1440},{5120,2880}};
    for (int index = 0; index < COUNT(sizes); index++) for (int boxed = 0; boxed < 2; boxed++) {
        Layout one = makeLayout(sizes[index][0], sizes[index][1], boxed, 4);
        Rectangle v = one.viewport;
        for (int card = 0; card < 4; card++) {
            Rectangle r = one.cards[card], icon = one.icons[card];
            if (!contains(v, r.x, r.y) || !contains(v, r.x + r.width - 1, r.y + r.height - 1) || icon.width != icon.height || !contains(r, icon.x, icon.y)) return 1;
            if (card && one.cards[card - 1].x + one.cards[card - 1].width > r.x) return 2;
        }
        for (int dot = 0; dot < one.dotCount; dot++) if (!contains(v, one.dots[dot].x, one.dots[dot].y)) return 3;
        for (int index = 0; index < 2; index++) {
            Rectangle button = one.games[index];
            if (!contains(v, button.x, button.y) || !contains(v, button.x + button.width - 1, button.y + button.height - 1)) return 5;
        }
        if (boxed && abs(v.width * 9 - v.height * 16) > 16) return 4;
        printf("%dx%d %s: %d,%d %dx%d, square icons %d\n", sizes[index][0], sizes[index][1], boxed ? "letterbox" : "widescreen", v.x, v.y, v.width, v.height, one.icons[0].width);
    }
    puts("GameChanger: all 38 layouts passed");
    return 0;
}
int main(int count, char **arguments) {
    if (count > 1 && !strcmp(arguments[1], "--check-layout")) return checkLayouts();
    startApplication("GameChanger");
    if (!readArtwork()) { fprintf(stderr, "GameChanger: cannot read /System/GameChanger/Artwork\n"); return 1; }
    char setting[8];
    letterbox = loadSetting("GameChanger", "Letterbox", setting, sizeof setting) > 0 && setting[0] == 'y';
    if (count > 1 && !strcmp(arguments[1], "--letterbox")) letterbox = 1;
    if (count > 1 && !strcmp(arguments[1], "--widescreen")) letterbox = 0;
    struct X51DisplayInformation display = readDisplay();
    window = createWindow("Game Changer", display.width, display.height, WindowStyleWhole);
    window->x = window->y = 0;
    window->draw = draw; window->resized = changedSize; window->pointerEvent = pointer;
    window->keyPressed = pressKey; window->scrolled = scroll;
    Menu *menu = createMainMenu("GameChanger", "Game Changer, with its original artwork and catalog, for X51.");
    addMenuItem(menu, "VCS", 'v', launchVCS);
    addMenuItem(menu, "Arcade", 'a', launchArcade);
    letterboxItem = addMenuItem(menu, "Letterbox 16:9", 'l', toggleLetterbox);
    letterboxItem->isChecked = letterbox;
    addMenuItem(menu, "Quit", 'q', quitProgram); showMainMenu(menu);
    tellServer(WindowPointerVisibility, "hidden");
    startupTime = milliseconds();
    srand(startupTime);
    for (int index = 0; index < 4; index++) {
        startupDelay[index] = 0.1 + (rand() % 101) / 1000.0;
        startupHeight[index] = 25 + rand() % 51;
    }
    watchDisplay(displayChanged); repeatEvery(1000, tick);
    runApplication();
    return 0;
}
