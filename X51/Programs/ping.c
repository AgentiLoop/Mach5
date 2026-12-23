// ping: whether a computer answers, and how soon. Four times, or as often as -c says.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"

#define ANSWER_MILLISECONDS 2000

typedef struct { uint32_t number; struct X51Clock sent; uint8_t filling[40]; } Echo;

static uint32_t microsecondsSince(const struct X51Clock *start) {
    struct X51Clock now;
    x51ReadClock(&now);
    return (now.uptimeSeconds - start->uptimeSeconds) * 1000000 + now.uptimeMicroseconds - start->uptimeMicroseconds;
}

int main(int count, char **arguments) {
    uint32_t address, answered = 0, tries = 4;
    char text[X51_ADDRESS_TEXT];
    if (count == 4 && strcmp(arguments[1], "-c") == 0 && atoi(arguments[2]) > 0) { tries = (uint32_t)atoi(arguments[2]); arguments += 2; count -= 2; }
    if (count != 2) { fprintf(stderr, "usage: ping [-c count] computer\n"); return 2; }
    int status = x51LookUpName(arguments[1], &address, 1);
    if (status < 0) { fprintf(stderr, "ping: %s: %s\n", arguments[1], status == -X51ErrorNotFound ? "There is no such name" : strerror(-status)); return 1; }
    int connection = x51OpenConnection(X51ConnectionEcho, address, 0, X51_OPEN_NONBLOCKING);
    x51AddressText(address, text);
    if (connection < 0) { fprintf(stderr, "ping: %s: %s\n", text, strerror(-connection)); return 1; }
    for (uint32_t number = 1; number <= tries; number++) {
        Echo echo = { .number = number }, answer;
        int isAnswered = 0;
        x51ReadClock(&echo.sent);
        for (size_t index = 0; index < sizeof echo.filling; index++) echo.filling[index] = (uint8_t)(index + number);
        if (write(connection, &echo, sizeof echo) < 0) { perror("ping"); return 1; }
        for (uint32_t waited; !isAnswered && (waited = microsecondsSince(&echo.sent) / 1000) < ANSWER_MILLISECONDS;) {
            struct X51PollEntry entry = { connection, X51_POLL_READ, 0 };
            if (x51Poll(&entry, 1, (int)(ANSWER_MILLISECONDS - waited)) <= 0) break;
            ssize_t length = read(connection, &answer, sizeof answer);
            if (length < 0) { perror("ping"); break; }
            isAnswered = length == sizeof answer && memcmp(&answer, &echo, sizeof echo) == 0;   // not a late one
        }
        uint32_t time = microsecondsSince(&echo.sent);
        if (isAnswered) printf("%s answered %u in %u.%02u ms\n", text, number, time / 1000, time / 10 % 100);
        else printf("%s did not answer %u\n", text, number);
        answered += (uint32_t)isAnswered;
        if (number < tries && time < 1000000) x51Sleep(1000 - time / 1000);
    }
    printf("%u of %u answered\n", answered, tries);
    return answered == 0;
}
