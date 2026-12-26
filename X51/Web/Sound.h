#ifndef SOUND_H
#define SOUND_H
#include <stddef.h>
#include <stdint.h>

#define SOUND_FILE_RATE 24000       // samples a second: more than X51 plays, and half of what Opus could give
#define SOUND_CHANNELS 2
typedef struct Sound { float *samples[SOUND_CHANNELS]; int channels; size_t length; } Sound;

int isOggOpus(const uint8_t *bytes, size_t length);
int beginSound(const uint8_t *bytes, size_t length);    // its number, or -1: it is of another kind
int takeSound(int number, Sound *sound);                // 0: not ready; -1: it could not be read. Its samples are to be freed
void endSounds(void);                                   // nobody wants those that have begun
#endif
