// Runs on the Mac at build time: makes X51's own sounds from a few tones each and writes one
// file for each, for /System/Sounds: '.snd', then where the samples begin, how many bytes they
// are, 3 (16 bits), the rate and 1 channel, all big-endian words, and the samples.
//
//   buildsounds DIRECTORY
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#define RATE 22050
#define HEADER_BYTES 28
#define LONGEST (RATE * 7 / 10)
#define TONE_LIMIT 6

// Begins at `start` and dies away by `decay`; its pitch goes from one to the other within `glide`.
typedef struct { double start, from, to, glide, decay, level; } Tone;   // seconds and hertz
typedef struct { const char *name; double length, peak; Tone tones[TONE_LIMIT]; } Sound;

static const Sound sounds[] = {
    { "BeepBell", 0.7, 0.7, { { 0, 880, 880, 0, 0.22, 1 }, { 0, 1760, 1760, 0, 0.14, 0.5 }, { 0, 2429, 2429, 0, 0.09, 0.35 }, { 0, 4752, 4752, 0, 0.03, 0.2 } } },
    { "BeepDrop", 0.3, 0.7, { { 0, 420, 1250, 0.09, 0.06, 1 }, { 0.11, 560, 1500, 0.07, 0.04, 0.5 } } },
    { "BeepChirp", 0.28, 0.6, { { 0, 1500, 2600, 0.06, 0.03, 1 }, { 0.09, 1700, 3000, 0.06, 0.04, 1 } } },
    { "BeepKnock", 0.32, 0.8, { { 0, 260, 170, 0.03, 0.03, 1 }, { 0, 720, 610, 0.02, 0.012, 0.6 }, { 0.13, 240, 160, 0.03, 0.035, 1 }, { 0.13, 680, 590, 0.02, 0.012, 0.6 } } },
    { "BeepChime", 0.7, 0.65, { { 0, 659.3, 659.3, 0, 0.16, 1 }, { 0, 1318.5, 1318.5, 0, 0.08, 0.3 }, { 0.14, 987.8, 987.8, 0, 0.2, 1 }, { 0.14, 1975.5, 1975.5, 0, 0.1, 0.3 } } },
    { "BeepHorn", 0.35, 0.6, { { 0, 233, 233, 0, 0.5, 1 }, { 0, 466, 466, 0, 0.5, 0.7 }, { 0, 699, 699, 0, 0.45, 0.5 }, { 0, 932, 932, 0, 0.4, 0.3 }, { 0, 294, 294, 0, 0.5, 0.8 } } },
    // Two links click into each other, and out again.
    { "Link", 0.16, 0.6, { { 0, 900, 820, 0.02, 0.01, 0.7 }, { 0.055, 1350, 1300, 0.02, 0.022, 1 }, { 0.055, 2700, 2600, 0.02, 0.01, 0.4 } } },
    { "Unlink", 0.16, 0.6, { { 0, 1350, 1300, 0.02, 0.012, 0.8 }, { 0, 2700, 2600, 0.02, 0.006, 0.4 }, { 0.055, 820, 640, 0.03, 0.026, 1 } } },
    // Down into the dock, and up out of it.
    { "Minimize", 0.24, 0.5, { { 0, 1050, 330, 0.2, 0.12, 1 }, { 0, 2100, 660, 0.2, 0.06, 0.25 } } },
    { "Restore", 0.24, 0.5, { { 0, 330, 1050, 0.17, 0.14, 1 }, { 0, 660, 2100, 0.17, 0.08, 0.25 } } }
};

static void writeWord(FILE *file, uint32_t word) { for (int shift = 24; shift >= 0; shift -= 8) putc((int)(word >> shift & 255), file); }

static int writeSound(const char *directory, const Sound *sound) {
    static double samples[LONGEST];
    char path[1024];
    int count = (int)(sound->length * RATE);
    double loudest = 0;
    for (int index = 0; index < count; index++) samples[index] = 0;
    for (const Tone *tone = sound->tones; tone < sound->tones + TONE_LIMIT && tone->level > 0; tone++) {
        double turn = 0;
        for (int index = (int)(tone->start * RATE); index < count; index++) {
            double time = (double)index / RATE - tone->start, progress = tone->glide > 0 ? fmin(time / tone->glide, 1) : 1;
            turn += tone->from * pow(tone->to / tone->from, progress) / RATE;
            samples[index] += tone->level * sin(2 * M_PI * turn) * exp(-time / tone->decay) * fmin(time / 0.002, 1);
        }
    }
    for (int index = 0; index < count; index++) {
        samples[index] *= fmin((count - 1 - index) / (0.02 * RATE), 1);     // ends in silence, without a click
        loudest = fmax(loudest, fabs(samples[index]));
    }
    snprintf(path, sizeof path, "%s/%s.snd", directory, sound->name);
    FILE *file = fopen(path, "wb");
    if (!file) { perror(path); return 1; }
    fputs(".snd", file);
    const uint32_t header[] = { HEADER_BYTES, (uint32_t)count * 2, 3, RATE, 1, 0 };
    for (int index = 0; index < 6; index++) writeWord(file, header[index]);
    for (int index = 0; index < count; index++) {
        int sample = (int)lround(samples[index] / loudest * sound->peak * 32767);
        putc(sample >> 8 & 255, file);
        putc(sample & 255, file);
    }
    return fclose(file) != 0;
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: buildsounds DIRECTORY\n"); return 2; }
    for (unsigned index = 0; index < sizeof sounds / sizeof sounds[0]; index++) if (writeSound(argv[1], &sounds[index])) return 1;
    return 0;
}
