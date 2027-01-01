// Runs on the Mac at build time: makes X51's own sounds and writes one file for each, for /System/Sounds: '.snd', then where the samples begin, how many bytes they
// are, 3 (16 bits), the rate and 1 channel, all big-endian words, and the samples.
//
// What is done to windows sounds of a few tones each. The beeps are after the kinds of sound NeXTSTEP, OPENSTEP and Rhapsody
// beeped with, and have their names, but nothing in them is from those: each is worked out here from what would make it.
//
//   buildsounds DIRECTORY
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#define RATE 22050
#define HEADER_BYTES 28
#define LONGEST (RATE * 7 / 5)           // with the header the window server has room for no more than 65536 bytes
#define TONE_LIMIT 6

// Begins at `start` and dies away by `decay`; its pitch goes from one to the other within `glide`.
typedef struct { double start, from, to, glide, decay, level; } Tone;   // seconds and hertz
typedef struct { const char *name; double length, peak; Tone tones[TONE_LIMIT]; } Sound;

static const Sound sounds[] = {
    // Two links click into each other, and out again.
    { "Link", 0.16, 0.6, { { 0, 900, 820, 0.02, 0.01, 0.7 }, { 0.055, 1350, 1300, 0.02, 0.022, 1 }, { 0.055, 2700, 2600, 0.02, 0.01, 0.4 } } },
    { "Unlink", 0.16, 0.6, { { 0, 1350, 1300, 0.02, 0.012, 0.8 }, { 0, 2700, 2600, 0.02, 0.006, 0.4 }, { 0.055, 820, 640, 0.03, 0.026, 1 } } },
    // Down into the dock, and up out of it.
    { "Minimize", 0.24, 0.5, { { 0, 1050, 330, 0.2, 0.12, 1 }, { 0, 2100, 660, 0.2, 0.06, 0.25 } } },
    { "Restore", 0.24, 0.5, { { 0, 330, 1050, 0.17, 0.14, 1 }, { 0, 660, 2100, 0.17, 0.08, 0.25 } } }
};

static void writeWord(FILE *file, uint32_t word) { for (int shift = 24; shift >= 0; shift -= 8) putc((int)(word >> shift & 255), file); }

static int writeSamples(const char *directory, const char *name, double *samples, int count, double peak) {
    char path[1024];
    double loudest = 0;
    for (int index = 0; index < count; index++) {
        samples[index] *= fmin((count - 1 - index) / (0.02 * RATE), 1);     // ends in silence, without a click
        loudest = fmax(loudest, fabs(samples[index]));
    }
    snprintf(path, sizeof path, "%s/%s.snd", directory, name);
    FILE *file = fopen(path, "wb");
    if (!file) { perror(path); return 1; }
    fputs(".snd", file);
    const uint32_t header[] = { HEADER_BYTES, (uint32_t)count * 2, 3, RATE, 1, 0 };
    for (int index = 0; index < 6; index++) writeWord(file, header[index]);
    for (int index = 0; index < count; index++) {
        int sample = (int)lround(samples[index] / loudest * peak * 32767);
        putc(sample >> 8 & 255, file);
        putc(sample & 255, file);
    }
    return fclose(file) != 0;
}

static int writeSound(const char *directory, const Sound *sound) {
    static double samples[LONGEST];
    int count = (int)(sound->length * RATE);
    for (int index = 0; index < count; index++) samples[index] = 0;
    for (const Tone *tone = sound->tones; tone < sound->tones + TONE_LIMIT && tone->level > 0; tone++) {
        double turn = 0;
        for (int index = (int)(tone->start * RATE); index < count; index++) {
            double time = (double)index / RATE - tone->start, progress = tone->glide > 0 ? fmin(time / tone->glide, 1) : 1;
            turn += tone->from * pow(tone->to / tone->from, progress) / RATE;
            samples[index] += tone->level * sin(2 * M_PI * turn) * exp(-time / tone->decay) * fmin(time / 0.002, 1);
        }
    }
    return writeSamples(directory, sound->name, samples, count, sound->peak);
}

// MARK: - Beeps

static double noise(void) {             // -1 to 1, the same at every build
    static uint32_t state = 1;
    state = state * 1664525 + 1013904223;
    return (double)(state >> 8) / (1 << 23) - 1;
}

// What rings at one pitch when something excites it, and lets the rest through hardly at all.
typedef struct { double near, far, gain, one, two; } Ringer;
static Ringer ringer(double hertz, double width) {
    double radius = exp(-M_PI * width / RATE);
    return (Ringer){ 2 * radius * cos(2 * M_PI * hertz / RATE), -radius * radius, 1 - radius, 0, 0 };
}
static double ring(Ringer *ringer, double level) {
    double now = ringer->gain * level + ringer->near * ringer->one + ringer->far * ringer->two;
    ringer->two = ringer->one;
    ringer->one = now;
    return now;
}

// Something hard that is struck. Each way it bends has its own pitch, and is two of them a little apart, as nothing is quite
// round: that is the shimmer. The high ones are gone first.
typedef struct { double ratio, level, decay, apart; } Bend;
static void strike(double *samples, int count, double start, double hertz, double level, const Bend *bends, int bendCount) {
    for (int bend = 0; bend < bendCount; bend++) for (int half = 0; half < 2; half++) {
        double pitch = hertz * bends[bend].ratio + (half ? bends[bend].apart : 0);
        for (int index = (int)(start * RATE); index < count; index++) {
            double time = (double)index / RATE - start;
            samples[index] += level * bends[bend].level * (half ? 0.2 : 0.8) * sin(2 * M_PI * pitch * time + half) * exp(-time / bends[bend].decay) * fmin(time / 0.0008, 1);
        }
    }
}
static void click(double *samples, int count, double start, double hertz, double width, double decay, double level) {
    Ringer body = ringer(hertz, width);
    for (int index = (int)(start * RATE); index < count; index++) samples[index] += level * ring(&body, noise() * exp(-((double)index / RATE - start) / decay));
}

// A sonar's ping: a long bright tone, with the metal it came from.
static void makePing(double *samples, int count) {
    static const Bend bends[] = { { 1, 1, 0.36, 1.7 }, { 2.003, 0.32, 0.2, 2.9 }, { 2.76, 0.24, 0.13, 4.1 }, { 5.404, 0.14, 0.05, 7 }, { 8.1, 0.05, 0.02, 9 } };
    strike(samples, count, 0, 1174.7, 1, bends, 5);
    click(samples, count, 0, 3600, 2400, 0.002, 1.2);
}
// A fingernail on a thin glass.
static void makeTink(double *samples, int count) {
    static const Bend bends[] = { { 1, 1, 0.085, 6 }, { 2.32, 0.55, 0.045, 11 }, { 3.35, 0.2, 0.02, 0 }, { 0.5, 0.12, 0.05, 0 } };
    strike(samples, count, 0, 2637, 1, bends, 4);
    click(samples, count, 0, 6000, 3500, 0.0012, 1.5);
}
// A cork: the air in the neck rings higher the further it is out, and the bottle answers.
static void makePop(double *samples, int count) {
    double turn = 0;
    Ringer bottle = ringer(310, 45);
    for (int index = 0; index < count; index++) {
        double time = (double)index / RATE, pitch = 340 + 620 * (1 - exp(-time / 0.016));
        turn += pitch / RATE;
        double neck = sin(2 * M_PI * turn) * exp(-time / 0.021) * fmin(time / 0.0015, 1);
        samples[index] += neck + 5 * ring(&bottle, neck);
    }
    click(samples, count, 0, 1900, 1800, 0.003, 1.6);
}
// A frog says two things, the second higher: little bursts of its voice, each of which makes its throat and its cheeks ring.
static void makeFrog(double *samples, int count) {
    static const struct { double start, length, slow, fast, throat; } words[] = { { 0, 0.15, 48, 74, 1 }, { 0.2, 0.17, 66, 104, 1.22 } };
    for (int word = 0; word < 2; word++) {
        Ringer throat = ringer(520 * words[word].throat, 70), cheeks = ringer(1180 * words[word].throat, 110), lips = ringer(2450, 260);
        double turn = 1;
        for (int index = (int)(words[word].start * RATE); index < count; index++) {
            double time = (double)index / RATE - words[word].start, part = time / words[word].length, push = 0;
            if (part < 1) {
                turn += (words[word].slow + (words[word].fast - words[word].slow) * part) / RATE;
                if (turn >= 1) { turn -= 1; push = 40 * (0.35 + 0.65 * sin(M_PI * fmin(part * 0.8 + 0.1, 1))); }
                push += 0.5 * noise() * exp(-turn / 0.12) * (1 - part);
            }
            samples[index] += ring(&throat, push) + 1.1 * ring(&cheeks, push) + 0.9 * ring(&lips, push);
        }
    }
}
// A string of a bass: a loop as long as the string, which gets duller each time around.
static void pluck(double *samples, int count, double start, double length, double hertz, double dull, double level) {
    static double string[RATE / 30];
    double around = RATE / hertz - 0.5, last = 0, before = 0;
    int whole = (int)around, place = 0;
    double part = (1 - (around - whole)) / (1 + (around - whole));      // of a sample, or it would be out of tune
    double in = 0, out = 0;
    for (int index = 0; index < whole; index++) { last += 0.55 * (noise() - last); string[index] = last + (index < whole / 5 ? 0.9 : -0.22); }
    last = 0;
    for (int index = (int)(start * RATE); index < count; index++) {
        double time = (double)index / RATE - start, now = string[place];
        double damped = time < length ? dull : 0.93;    // the hand is on it again
        double mean = damped * (now + before) / 2;
        before = now;
        out = part * (mean - out) + in;
        in = mean;
        string[place] = out;
        if (++place == whole) place = 0;
        samples[index] += level * now;
    }
}
// Two notes of it, an octave apart, through a filter that opens and closes like a mouth.
static void makeFunk(double *samples, int count) {
    static double dry[LONGEST];
    for (int index = 0; index < count; index++) dry[index] = 0;
    pluck(dry, count, 0, 0.11, 98, 0.992, 1);
    pluck(dry, count, 0.16, 0.3, 196, 0.99, 0.9);
    double low = 0, band = 0;
    for (int index = 0; index < count; index++) {
        double time = (double)index / RATE, since = time < 0.16 ? time : time - 0.16;
        double pitch = 320 + 1900 * (since / 0.035) * exp(1 - since / 0.035), speed = 2 * sin(M_PI * pitch / RATE);
        low += speed * band;
        band += speed * (dry[index] - low - 0.42 * band);
        samples[index] += 0.75 * low + 0.7 * band + 0.25 * dry[index];
    }
    click(samples, count, 0, 2300, 1500, 0.003, 1.5);
    click(samples, count, 0.16, 3000, 1500, 0.003, 1.5);
}
// Low brass that is not pleased: three players not quite together, brighter the harder they blow, and lower at the end.
static void makeBasso(double *samples, int count) {
    static const double players[] = { 1, 1.006, 0.5015 };
    double length = (double)count / RATE;
    for (int player = 0; player < 3; player++) {
        double turn = player * 0.3;
        for (int index = 0; index < count; index++) {
            double time = (double)index / RATE, blown = fmin(time / 0.035, 1) * pow(fmax(1 - time / length, 0), 0.7);
            double pitch = 116.5 * players[player] * (1 - 0.06 * exp(-time / 0.02)) * (1 - 0.11 * pow(time / length, 3)) * (1 + 0.004 * sin(2 * M_PI * 5.5 * time));
            turn += pitch / RATE;
            double value = 0;
            for (int part = 1; part * pitch < 5000; part++) value += sin(2 * M_PI * part * turn) / part * exp(-(part - 1) / (1.5 + 9 * blown * blown));
            samples[index] += value * blown * (player == 2 ? 0.7 : 1);
        }
    }
}

// The walls of a small room, heard a moment later and softer, so that a beep does not end like a switch.
static void addRoom(double *samples, int count, double level) {
    static const int walls[] = { 251, 397, 563, 701, 887, 1049 };
    static double wet[LONGEST];
    for (int index = 0; index < count; index++) wet[index] = 0;
    for (int wall = 0; wall < 6; wall++) {
        double memory[1049] = { 0 }, dull = 0;
        for (int index = 0; index < count; index++) {
            double *place = &memory[index % walls[wall]];
            dull += 0.45 * (*place - dull);
            wet[index] += (wall & 1 ? -1 : 1) * *place / 6;
            *place = samples[index] + 0.72 * dull;
        }
    }
    for (int index = 0; index < count; index++) samples[index] += level * wet[index];
}

static const struct { const char *name; double length, peak, room; void (*make)(double *samples, int count); } beeps[] = {
    { "BeepPing", 1.38, 0.6, 0.3, makePing }, { "BeepPop", 0.3, 0.8, 0.2, makePop }, { "BeepFrog", 0.5, 0.8, 0.2, makeFrog },
    { "BeepFunk", 0.62, 0.8, 0.12, makeFunk }, { "BeepTink", 0.5, 0.6, 0.3, makeTink }, { "BeepBasso", 0.62, 0.7, 0.2, makeBasso }
};
static int writeBeep(const char *directory, unsigned number) {
    static double samples[LONGEST];
    int count = (int)(beeps[number].length * RATE);
    for (int index = 0; index < count; index++) samples[index] = 0;
    beeps[number].make(samples, count);
    addRoom(samples, count, beeps[number].room);
    double before = 0, steady = 0;      // nothing below what a loudspeaker can do
    for (int index = 0; index < count; index++) { double now = samples[index]; steady = 0.99 * (steady + now - before); before = now; samples[index] = steady; }
    return writeSamples(directory, beeps[number].name, samples, count, beeps[number].peak);
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: buildsounds DIRECTORY\n"); return 2; }
    for (unsigned index = 0; index < sizeof sounds / sizeof sounds[0]; index++) if (writeSound(argv[1], &sounds[index])) return 1;
    for (unsigned number = 0; number < sizeof beeps / sizeof beeps[0]; number++) if (writeBeep(argv[1], number)) return 1;
    return 0;
}
