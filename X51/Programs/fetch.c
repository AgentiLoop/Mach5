// fetch: gets a file from a web server and prints it, or keeps it with -o. -i shows what the
// server said about it, and -d sends something there.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "X51Http.h"
#include "X51Secure.h"

#define MOVE_LIMIT 5

static FILE *output;
static int showsHeaders;
static char movedTo[2300];

static void takeHeader(void *context, const char *name, const char *value) {
    if (showsHeaders) fprintf(stderr, "%s: %s\n", name, value);
    if (strlen(name) == 8 && tolower((unsigned char)name[0]) == 'l' && strcmp(name + 1, "ocation") == 0) strlcpy(movedTo, value, sizeof movedTo);
}

static int takeBody(void *context, const char *bytes, size_t count) { return movedTo[0] ? 0 : fwrite(bytes, 1, count, output) != count; }

int main(int count, char **arguments) {
    const char *file = NULL, *address = NULL;
    char here[2400];
    X51HttpRequest request = { .headerReceived = takeHeader, .bodyReceived = takeBody };
    for (int index = 1; index < count; index++) {
        if (strcmp(arguments[index], "-o") == 0 && index + 1 < count) file = arguments[++index];
        else if (strcmp(arguments[index], "-d") == 0 && index + 1 < count) { request.body = arguments[++index]; request.bodyLength = strlen(request.body); }
        else if (strcmp(arguments[index], "-i") == 0) showsHeaders = 1;
        else if (arguments[index][0] != '-' && !address) address = arguments[index];
        else { address = NULL; break; }
    }
    if (!address) { fprintf(stderr, "usage: fetch [-i] [-o file] [-d text] address\n"); return 2; }
    output = file ? fopen(file, "w") : stdout;
    if (!output) { perror(file); return 1; }
    strlcpy(here, address, sizeof here);
    for (int moves = 0;; moves++) {
        movedTo[0] = 0;
        request.address = here;
        int status = x51RequestHttp(&request);
        if (status < 0) { fprintf(stderr, "fetch: %s: %s\n", here, status == -X51ErrorNotFound ? "There is no such computer" : status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status)); break; }
        if (status >= 300 && status < 400 && movedTo[0] && !request.body && moves < MOVE_LIMIT) {
            X51HttpAddress place;
            if (movedTo[0] == '/' && x51ReadHttpAddress(here, &place) == 0) snprintf(here, sizeof here, "http%s://%s:%d%s", place.isSecure ? "s" : "", place.host, place.port, movedTo);
            else {
                int wasSecure = x51ReadHttpAddress(here, &place) == 0 && place.isSecure;
                if (wasSecure && x51ReadHttpAddress(movedTo, &place) == 0 && !place.isSecure) { fprintf(stderr, "fetch: %s: the server sends us on to %s, which is not secure\n", here, movedTo); break; }
                strlcpy(here, movedTo, sizeof here);
            }
            continue;
        }
        if (fflush(output) != 0) { perror(file ? file : "fetch"); break; }
        if (status >= 300) { fprintf(stderr, "fetch: %s: the server said %d\n", here, status); break; }
        return 0;
    }
    if (file) { fclose(output); unlink(file); }
    return 1;
}
