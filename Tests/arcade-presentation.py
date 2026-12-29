#!/usr/bin/env python3
"""Exercise Arcade's actual renderer with synthetic pixels, without game ROMs."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "X51/Apps/Arcade.c").read_text()
start = source.index("static void drawGame(")
renderer = source[start:source.index("\n}", start) + 2]
preamble = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
typedef struct { int x, y, width, height; } Rectangle;
typedef struct { int scale, bytesPerRow; void *memory; } Surface;
typedef struct { Surface surface; int width, height, needsEverything; Rectangle changed; } Window;
typedef struct { int width, height; } Kind;
typedef struct { const Kind *kind; uint32_t *picture; } Board;
typedef struct { int width, height; } Game;
static Window ordinary, *home = &ordinary;
static Game fixture, *game = &fixture;
static Kind kind;
static Board fixtureBoard = { .kind = &kind }, *board = &fixtureBoard;
static uint32_t *pictures[3];
static int soundVolume, isNewScene, isPaused, isPictureNew;
static struct { int isChecked; } soundOption, *soundItem = &soundOption;
static struct { int volume; } systemSettings;
static struct { int cellHeight; } boldFont;
static pthread_mutex_t pictureLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pictureCame = PTHREAD_COND_INITIALIZER;
static uint32_t bigEndian(uint32_t value) { return __builtin_bswap32(value); }
static void sizeOnMonitor(Game *one, int *width, int *height) { *width = one->width; *height = one->height; }
static void readMonitorRow(const Board *seen, Game *one, int y, uint32_t *row) { memcpy(row, seen->picture + y * one->width, (size_t)one->width * 4); }
static void swapPictures(int one, int other) { uint32_t *p = pictures[one]; pictures[one] = pictures[other]; pictures[other] = p; }
static void finishDrawing(void) {}
static struct { int cornerRadius; } command;
static void *fill(const Surface *surface, int x, int y, int width, int height, uint32_t color) {
    for (int row = y * surface->scale; row < (y + height) * surface->scale; row++)
        for (int column = x * surface->scale; column < (x + width) * surface->scale; column++)
            ((uint32_t *)((char *)surface->memory + row * surface->bytesPerRow))[column] = bigEndian(color);
    return &command;
}
#define fill(...) ((typeof(command) *)fill(__VA_ARGS__))
static int textWidth(const void *font, const char *text) { return 0; }
static void drawText(const void *font, const Surface *surface, int x, int y, const char *text, uint32_t color) {}
#define COLOR_PAPER_RAISED 0
#define COLOR_INK 0
'''
tests = r'''
static uint32_t color(int x, int y) { return 0xFF000000u | (uint32_t)(1 + y * 512 + x); }
static void check(int width, int height, int scale, int sourceWidth, int sourceHeight, int full) {
    Window screen = {0}, *shown = full ? &screen : home;
    *shown = (Window){ .width = width, .height = height, .needsEverything = 1 };
    int pw = width * scale, ph = height * scale;
    shown->surface = (Surface){ scale, (pw + 7) * 4, calloc((size_t)(pw + 7) * ph, 4) };
    assert(shown->surface.memory);
    fixture = (Game){ sourceWidth, sourceHeight };
    kind = (Kind){ sourceWidth, sourceHeight };
    pictures[2] = malloc((size_t)sourceWidth * sourceHeight * 4);
    for (int y = 0; y < sourceHeight; y++) for (int x = 0; x < sourceWidth; x++) pictures[2][y * sourceWidth + x] = color(x, y);
    int dw, dh;
    if (full) {
        if (pw * sourceHeight <= ph * sourceWidth) { dw = pw; dh = pw * sourceHeight / sourceWidth; }
        else { dh = ph; dw = ph * sourceWidth / sourceHeight; }
    } else {
        int factor = pw / sourceWidth < ph / sourceHeight ? pw / sourceWidth : ph / sourceHeight;
        dw = sourceWidth * factor; dh = sourceHeight * factor;
    }
    int left = (pw - dw) / 2 / scale * scale, top = (ph - dh) / 2 / scale * scale;
    for (int pass = 0; pass < 3; pass++) {
        int changedRow = pass == 1 ? 0 : sourceHeight - 1;
        if (pass) for (int x = 0; x < sourceWidth; x++) pictures[2][changedRow * sourceWidth + x] ^= 0x00FFFFFF;
        // Supply an unchanged next frame buffer; the real swap is exercised too.
        pictures[1] = pictures[2]; isPictureNew = 1;
        drawGame(shown);
        for (int y = 0; y < ph; y++) for (int x = 0; x < pw + 7; x++) {
            uint32_t expected = x >= pw ? 0 : bigEndian(0xFF000000);
            if (x >= left && x < left + dw && y >= top && y < top + dh)
                expected = bigEndian(pictures[2][(y - top) * sourceHeight / dh * sourceWidth + (x - left) * sourceWidth / dw]);
            uint32_t actual = ((uint32_t *)shown->surface.memory)[y * (pw + 7) + x];
            if (actual != expected) { fprintf(stderr, "FAIL %dx%d @%dx source %dx%d full=%d pass=%d pixel %d,%d\n", width, height, scale, sourceWidth, sourceHeight, full, pass, x, y); exit(1); }
        }
        if (pass) {
            int first = top + (changedRow * dh + sourceHeight - 1) / sourceHeight;
            int end = top + ((changedRow + 1) * dh + sourceHeight - 1) / sourceHeight;
            assert(shown->changed.y * scale <= first);
            assert((shown->changed.y + shown->changed.height) * scale >= end);
            assert(shown->changed.x * scale <= left);
            assert((shown->changed.x + shown->changed.width) * scale >= left + dw);
        }
        shown->needsEverything = 0;
    }
    free(pictures[2]); free(shown->surface.memory);
    printf("PASS %dx%d @%dx source %dx%d %s\n", width, height, scale, sourceWidth, sourceHeight, full ? "fullscreen" : "windowed");
}
int main(void) {
    check(1920, 1080, 1, 224, 288, 1);
    check(1280, 800, 1, 224, 288, 1);
    check(1920, 1080, 2, 224, 288, 1);
    check(2560, 1440, 2, 224, 288, 1);
    check(800, 1280, 1, 288, 224, 1);
    check(1919, 1081, 2, 256, 224, 1);
    check(160, 100, 1, 224, 288, 1);
    check(720, 600, 1, 224, 288, 0);
    check(720, 600, 2, 224, 288, 0);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="arcade-presentation-") as directory:
    test = Path(directory) / "test.c"
    executable = Path(directory) / "test"
    test.write_text(preamble + renderer + tests)
    subprocess.run(["clang", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-fsanitize=address,undefined", str(test),
                    "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
