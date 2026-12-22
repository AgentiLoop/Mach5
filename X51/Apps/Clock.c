// Clock: the time on a dial.
#include <math.h>
#include <time.h>
#include "Toolkit.h"

static Window *window;
static MenuItem *seconds, *date;

static void drawHand(const Surface *surface, double centerX, double centerY, double turn, double inner, double outer, double width, uint32_t color) {
    double x = sin(turn * 2 * M_PI), y = -cos(turn * 2 * M_PI);
    drawLine(surface, centerX + x * inner, centerY + y * inner, centerX + x * outer, centerY + y * outer, width, color);
}

static void drawClock(Window *shown) {
    const Surface *surface = &shown->surface;
    int dateHeight = date->isChecked ? 30 : 0, size = (shown->width < shown->height - dateHeight ? shown->width : shown->height - dateHeight) - 20;
    double centerX = shown->width / 2.0, centerY = (shown->height - dateHeight) / 2.0 + (dateHeight ? 4 : 0), radius = size / 2.0;
    int left = (int)(centerX - radius), top = (int)(centerY - radius);
    time_t now = time(NULL);
    struct tm *moment = localtime(&now);
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    fill(surface, left - 2, top - 2, size + 4, size + 4, COLOR_EDGE)->cornerRadius = (uint32_t)size / 2 + 2;
    drawGradient(surface, left, top, size, size, 0xFF34455F, 0xFF1D2838)->cornerRadius = (uint32_t)size / 2;
    for (int hour = 0; hour < 12; hour++) drawHand(surface, centerX, centerY, hour / 12.0, radius * (hour % 3 ? 0.86 : 0.78), radius * 0.92, hour % 3 ? 2 : 3.5, hour % 3 ? COLOR_INK_QUIET : COLOR_INK);
    double minutes = moment->tm_min + moment->tm_sec / 60.0;
    drawHand(surface, centerX, centerY, (moment->tm_hour % 12 + minutes / 60) / 12, -radius * 0.08, radius * 0.5, 6, COLOR_INK);
    drawHand(surface, centerX, centerY, minutes / 60, -radius * 0.1, radius * 0.74, 4, COLOR_INK);
    if (seconds->isChecked) drawHand(surface, centerX, centerY, moment->tm_sec / 60.0, -radius * 0.16, radius * 0.82, 1.6, COLOR_ACCENT_WARM);
    drawLine(surface, centerX, centerY, centerX, centerY, 9, COLOR_ACCENT_WARM);
    if (!date->isChecked) return;
    char text[48];
    strftime(text, sizeof text, "%A %e %B", moment);
    drawText(&smallFont, surface, (shown->width - textWidth(&smallFont, text)) / 2, shown->height - 26, text, COLOR_INK_QUIET);
}

static void tick(void) { redrawWindow(window); }

static void switchItem(MenuItem *item) {
    item->isChecked = !item->isChecked;
    redrawMenu(item->menu);
    redrawWindow(window);
    saveSetting("Clock", item->title, item->isChecked ? "yes" : "no");
}

static MenuItem *addSwitch(Menu *menu, const char *title, char key) {
    char setting[8];
    MenuItem *item = addMenuItem(menu, title, key, switchItem);
    item->isChecked = loadSetting("Clock", title, setting, sizeof setting) < 0 || setting[0] == 'y';
    return item;
}

int main(void) {
    struct X51DisplayInformation display;
    startApplication("Clock");
    x51ControlDisplay(X51DisplayGetInformation, (uint32_t)&display);
    window = createWindow("Clock", 230, 250, WindowStyleResizable);
    window->smallestWidth = 160;
    window->smallestHeight = 180;
    window->x = (int)display.width - 380;
    window->y = 40;
    window->draw = drawClock;
    Menu *menu = createMainMenu("Clock", "The time on a dial."), *view = addSubmenu(menu, "View");
    seconds = addSwitch(view, "Seconds", 's');
    date = addSwitch(view, "Date", 'd');
    addMenuItem(menu, "Quit", 0, quitProgram);
    showMainMenu(menu);
    repeatEvery(1000, tick);
    runApplication();
    return 0;
}
