// A picture in memory to draw in with ANGLE, for Tests/angle.sh.
#include <stdio.h>
#include <stdlib.h>
typedef void *Handle;
Handle eglGetPlatformDisplayEXT(unsigned platform, void *native, const int *attributes);
unsigned eglInitialize(Handle display, int *major, int *minor), eglBindAPI(unsigned api), eglChooseConfig(Handle display, const int *attributes, Handle *configs, int most, int *count), eglMakeCurrent(Handle display, Handle draw, Handle read, Handle context);
int eglGetError(void);
Handle eglCreateContext(Handle display, Handle config, Handle shared, const int *attributes), eglCreatePbufferSurface(Handle display, Handle config, const int *attributes);

// isLatest: OpenGL ES 3.1, which it does not have on Metal; so its own processor version of Vulkan draws then.
void openAngle(int width, int height, int isLatest) {
    const int metal[] = { 0x3203, 0x3489, 0x3038 }, vulkan[] = { 0x3203, 0x3450, 0x3209, 0x3487, 0x3038 }, wanted[] = { 0x3033, 1, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025, 24, 0x3026, 8, 0x3038 }, version[] = { 0x3098, 3, 0x30FB, isLatest, 0x3038 }, size[] = { 0x3057, width, 0x3056, height, 0x3038 };
    Handle display = eglGetPlatformDisplayEXT(0x3202, NULL, isLatest ? vulkan : metal), config, context, surface;
    int count = 0;
    if (!display || !eglInitialize(display, NULL, NULL) || !eglBindAPI(0x30A0) || !eglChooseConfig(display, wanted, &config, 1, &count) || !count) { printf("DIFF there is no ANGLE here: 0x%x\n", eglGetError()); exit(1); }
    context = eglCreateContext(display, config, NULL, version);
    surface = eglCreatePbufferSurface(display, config, size);
    if (!eglMakeCurrent(display, surface, surface, context)) { printf("DIFF ANGLE cannot draw: 0x%x\n", eglGetError()); exit(1); }
}
