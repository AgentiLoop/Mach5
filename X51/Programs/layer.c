// layer: the volume's layers, each the whole volume as it was at one moment, under /Layers.
// layer lists them; layer keep name makes one of now; layer drop name lets one go.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "X51.h"

int main(int count, char **arguments) {
    if (count == 1) {
        struct X51LayerInformation layer;
        for (uint32_t index = 0; x51LayerAt(index, &layer) == 1; index++) {
            char text[64];
            time_t created = (time_t)layer.createdTime;
            strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S", localtime(&created));
            printf("%-32s %s  generation %u\n", layer.name, text, layer.generation);
        }
        return 0;
    }
    int result;
    if (count == 3 && strcmp(arguments[1], "keep") == 0) result = x51CreateLayer(arguments[2]);
    else if (count == 3 && strcmp(arguments[1], "drop") == 0) result = x51DeleteLayer(arguments[2]);
    else { fprintf(stderr, "usage: layer [keep name | drop name]\n"); return 2; }
    if (result < 0) { fprintf(stderr, "layer: %s: %s\n", arguments[2], strerror(-result)); return 1; }
    return 0;
}
