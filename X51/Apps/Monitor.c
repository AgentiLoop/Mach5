// Monitor: how busy the processors are, how full memory and the volume are, and who is at work.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Toolkit.h"

#define HISTORY_LENGTH 90
#define MARGIN 14
#define PROCESS_LIMIT 128
#define MOST_PROCESSORS 8
#define GRAPH_GAP 6

static Window *window;
static int sortsByMemory;
static int history[MOST_PROCESSORS][HISTORY_LENGTH];    // percent of each processor, newest last
static uint32_t busyBefore[MOST_PROCESSORS];            // milliseconds, at the last sample
static int graphCount = 1, percentOfAll;
static struct { int32_t process; uint32_t milliseconds; } before[PROCESS_LIMIT];
static int beforeCount;
static struct { char name[32]; int percent; uint32_t kilobytes; } busiest[PROCESS_LIMIT];
static int busiestCount;
static uint32_t pictureKilobytes;       // of programs, where those are in the same memory
static uint32_t systemKilobytes;        // what no program has: the kernel, the volume's cache, tables
static uint32_t lastSampleTime;
static struct X51SystemInformation machine;
static struct X51VolumeInformation volume;

static int compareMemory(const void *left, const void *right) {
    uint32_t leftSize = *(const uint32_t *)((const char *)left + 36), rightSize = *(const uint32_t *)((const char *)right + 36);
    return leftSize < rightSize ? 1 : leftSize > rightSize ? -1 : 0;
}
static int comparePercent(const void *left, const void *right) { return *(const int *)((const char *)right + 32) - *(const int *)((const char *)left + 32); }

static void takeSample(void) {
    static struct X51ProcessInformation processes[PROCESS_LIMIT];
    int count = x51ListProcesses(processes, PROCESS_LIMIT), total = 0;
    uint32_t now = x51Milliseconds(), elapsed = now - lastSampleTime ? now - lastSampleTime : 1;
    lastSampleTime = now;
    busiestCount = 0;
    uint32_t programKilobytes = 0;
    x51SystemInformation(&machine);
    pictureKilobytes = 0;
    for (int index = 0; index < count; index++) {
        uint32_t earlier = processes[index].processorMilliseconds;
        for (int old = 0; old < beforeCount; old++) if (before[old].process == processes[index].process) earlier = before[old].milliseconds;
        int used = (int)(processes[index].processorMilliseconds - earlier);
        total += used;
        if (processes[index].state == X51ProcessFinished) continue;
        strlcpy(busiest[busiestCount].name, processes[index].name, sizeof busiest[0].name);
        busiest[busiestCount].percent = (int)((uint32_t)used * 100 / elapsed);
        busiest[busiestCount].kilobytes = (processes[index].memoryPages + processes[index].sharePages) * 4;
        if (!machine.videoBytes) { busiest[busiestCount].kilobytes += processes[index].videoPages * 4; pictureKilobytes += processes[index].videoPages * 4; }
        programKilobytes += busiest[busiestCount++].kilobytes;
    }
    beforeCount = count > 0 ? count : 0;
    for (int index = 0; index < beforeCount; index++) { before[index].process = processes[index].process; before[index].milliseconds = processes[index].processorMilliseconds; }
    if (busiestCount) qsort(busiest, (size_t)busiestCount, sizeof busiest[0], sortsByMemory ? compareMemory : comparePercent);
    percentOfAll = (int)((uint32_t)total * 100 / elapsed / (uint32_t)x51ProcessorCount());
    if (percentOfAll > 100) percentOfAll = 100;
    uint32_t busy[MOST_PROCESSORS];
    int listed = x51ListProcessors(busy, MOST_PROCESSORS);
    graphCount = listed > 0 ? listed : 1;       // an older kernel does not say: one graph for them all
    for (int processor = 0; processor < graphCount; processor++) {
        int percent = listed > 0 ? (int)((busy[processor] - busyBefore[processor]) * 100 / elapsed) : percentOfAll;
        if (listed > 0) busyBefore[processor] = busy[processor];
        memmove(history[processor], history[processor] + 1, sizeof history[0] - sizeof history[0][0]);
        history[processor][HISTORY_LENGTH - 1] = percent > 100 ? 100 : percent;
    }
    uint32_t usedKilobytes = (uint32_t)((machine.memoryBytes - machine.freeMemoryBytes) >> 10);
    systemKilobytes = usedKilobytes > programKilobytes ? usedKilobytes - programKilobytes : 0;
    x51VolumeInformation(&volume);
    if (window) redrawWindow(window);
}

static void drawBar(const Surface *surface, int y, const char *label, uint32_t used, uint32_t total, const char *unit, uint32_t color) {
    char text[48];
    int width = surface->width - 2 * MARGIN, filled = total ? (int)((uint64_t)used * (uint32_t)(width - 2) / total) : 0;
    snprintf(text, sizeof text, "%u of %u %s", used, total, unit);
    drawText(&boldFont, surface, MARGIN, y, label, COLOR_INK);
    drawText(&smallFont, surface, surface->width - MARGIN - textWidth(&smallFont, text), y, text, COLOR_INK_QUIET);
    fill(surface, MARGIN, y + 20, width, 10, COLOR_EDGE)->cornerRadius = 5;
    if (filled > 0) fill(surface, MARGIN + 1, y + 21, filled < 8 ? 8 : filled, 8, color)->cornerRadius = 4;
}

static void drawRow(const Surface *surface, int y, const char *name, uint32_t kilobytes, int percent) {
    char text[24];
    drawText(&smallFont, surface, MARGIN, y, name, COLOR_INK);
    if (kilobytes >= 1024) snprintf(text, sizeof text, "%u.%u MB", kilobytes / 1024, kilobytes % 1024 * 10 / 1024);
    else snprintf(text, sizeof text, "%u KB", kilobytes);
    drawText(&smallFont, surface, surface->width - MARGIN - 50 - textWidth(&smallFont, text), y, text, COLOR_INK_QUIET);
    if (percent < 0) return;
    snprintf(text, sizeof text, "%d%%", percent);
    drawText(&smallFont, surface, surface->width - MARGIN - textWidth(&smallFont, text), y, text, COLOR_INK);
}

static void drawMonitor(Window *shown) {
    const Surface *surface = &shown->surface;
    char text[48];
    int graphWidth = shown->width - 2 * MARGIN, graphHeight = 70, graphTop = 32;
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    snprintf(text, sizeof text, "%d%%", percentOfAll);
    drawText(&boldFont, surface, MARGIN, 10, graphCount > 1 ? "Processors" : "Processor", COLOR_INK);
    drawText(&smallFont, surface, shown->width - MARGIN - textWidth(&smallFont, text), 10, text, COLOR_INK_QUIET);
    // The graph's place is split among the processors, side by side; each shows as much of the newest time as has room there.
    int samplesShown = HISTORY_LENGTH / graphCount;
    for (int processor = 0; processor < graphCount; processor++) {
        int graphLeft = MARGIN + processor * (graphWidth + GRAPH_GAP) / graphCount;
        int ownWidth = MARGIN + (processor + 1) * (graphWidth + GRAPH_GAP) / graphCount - GRAPH_GAP - graphLeft;
        fill(surface, graphLeft, graphTop, ownWidth, graphHeight, COLOR_EDGE)->cornerRadius = 6;
        for (int index = 0; index < samplesShown; index++) {
            int left = graphLeft + 3 + index * (ownWidth - 6) / samplesShown, right = graphLeft + 3 + (index + 1) * (ownWidth - 6) / samplesShown;
            int height = 1 + history[processor][HISTORY_LENGTH - samplesShown + index] * (graphHeight - 8) / 100;
            drawGradient(surface, left, graphTop + graphHeight - 3 - height, right - left - 1 > 0 ? right - left - 1 : 1, height, 0xFF7CC0FF, COLOR_ACCENT);
        }
    }
    drawBar(surface, 112, "Memory", (uint32_t)((machine.memoryBytes - machine.freeMemoryBytes) >> 20), (uint32_t)(machine.memoryBytes >> 20), "MB", COLOR_ACCENT);
    if (!machine.videoBytes) drawBar(surface, 152, "Pictures in it", pictureKilobytes >> 10, (uint32_t)(machine.memoryBytes >> 20), "MB", COLOR_ACCENT);
    else drawBar(surface, 152, "Video memory", (machine.videoBytes - machine.freeVideoBytes) >> 20, machine.videoBytes >> 20, "MB", COLOR_ACCENT);
    uint32_t blocksPerMegabyte = volume.blockSize ? 1048576 / volume.blockSize : 1;
    drawBar(surface, 192, "Volume", (volume.blockCount - volume.freeBlockCount) / blocksPerMegabyte, volume.blockCount / blocksPerMegabyte, "MB", COLOR_ACCENT_WARM);
    int y = 234;
    fill(surface, MARGIN, y, graphWidth, 1, COLOR_EDGE);
    drawRow(surface, y + 6, "X51, disk cache", systemKilobytes, -1);
    for (int index = 0; index < busiestCount && y + 46 < shown->height; index++) {
        y += 20;
        drawRow(surface, y + 6, busiest[index].name, busiest[index].kilobytes, busiest[index].percent);
    }
}

static void switchOrder(MenuItem *item) {
    item->isChecked = sortsByMemory = !sortsByMemory;
    redrawMenu(item->menu);
    takeSample();
}

int main(void) {
    startApplication("Monitor");
    struct X51DisplayInformation display = readDisplay();
    window = createWindow("Monitor", 300, 340, WindowStyleResizable);
    rememberWindow(window, "");
    window->smallestWidth = 240;
    window->smallestHeight = 200;
    window->x = (int)display.width - 380;
    window->y = 360;
    window->draw = drawMonitor;
    Menu *menu = createMainMenu("Monitor", "What the machine is doing."), *view = addSubmenu(menu, "View");
    addMenuItem(view, "Largest First", 'l', switchOrder);
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    takeSample();
    repeatEvery(1000, takeSample);
    runApplication();
    return 0;
}
