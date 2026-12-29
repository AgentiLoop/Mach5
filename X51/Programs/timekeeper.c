// timekeeper: sets the clock by a time server (SNTP, RFC 4330), and to the time zone that was chosen. init runs `timekeeper start`,
// which goes on doing that: X51's clock shows the zone's time, so it is also changed where summer begins and ends.
// In the Mach5 the clock is the Mac's, and there is nothing to do.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "X51.h"

#define DESKTOP_USER 100        // as in init.c
#define SERVER_PORT 123
#define ANSWER_MILLISECONDS 2000
#define SECONDS_TO_1970 2208988800u     // from 1900, where servers count from; they begin again in 2036, and so does this sum
#define EARLIEST 1767225600u    // 2026: no server is that late
#define AGAIN_SECONDS 3600      // after an answer
#define SOON_SECONDS 5          // without one, the first few times
#define LATER_SECONDS 60

static const char *const servers[] = { "time.cloudflare.com", "time.google.com", "time.apple.com" };

static uint32_t readWord(const uint8_t *bytes) { return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3]; }

static int64_t uptime(void) {   // in microseconds
    struct X51Clock clock;
    x51ReadUptime(&clock);
    return (int64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds;
}

static int32_t offsetNow(void) {
    struct X51NetworkInformation network;
    return x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network) < 0 ? 0 : network.clockOffset;
}
static uint32_t universalNow(void) { return (uint32_t)time(NULL) - (uint32_t)offsetNow(); }

static int canSetClock(void) { return x51SetClock(0, 0, offsetNow()) >= 0; }

static int32_t zoneOffset(uint32_t universalSeconds) {
    char name[X51_LONGEST_TIME_ZONE], rule[96];
    x51ReadTimeZone(name, sizeof name);
    return x51TimeZoneRule(name, rule, sizeof rule) < 0 ? 0 : x51ZoneOffset(rule, universalSeconds);
}

// The clock that goes on without X51, if there is one, shows the same.
static void setOtherClock(void) {
    char text[32];
    time_t now = time(NULL);
    int device = open("/dev/clock", O_WRONLY | O_CLOEXEC);
    if (device < 0) return;
    size_t length = strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S\n", localtime(&now));
    write(device, text, length);
    close(device);
}

static void followZone(void) {
    int32_t offset = zoneOffset(universalNow());
    if (offset == offsetNow()) return;
    x51SetClock(0, 0, offset);
    setOtherClock();
}

// The time in microseconds since 1970 when this returns, or an error.
static int64_t askServer(const char *place) {
    char name[256];
    uint32_t address, port = SERVER_PORT;
    uint8_t question[48] = { 0x23 }, answer[X51_LONGEST_DATAGRAM];    // version 4, from a client
    strlcpy(name, place, sizeof name);
    char *colon = strchr(name, ':');
    if (colon) { *colon = 0; port = (uint32_t)atoi(colon + 1); }
    int status = x51LookUpName(name, &address, 1);
    if (status < 0) return status;
    int connection = x51OpenConnection(X51ConnectionDatagrams, address, port, X51_OPEN_NONBLOCKING);
    if (connection < 0) return connection;
    // What is sent as the own time comes back in the answer: a number nobody else knows.
    int64_t sent = uptime(), result = -X51ErrorTimedOut;
    if (x51Random(question + 40, 8) < 0) memcpy(question + 40, &sent, 8);
    if (write(connection, question, sizeof question) < 0) { close(connection); return -X51ErrorUnreachable; }
    for (int remaining; result == -X51ErrorTimedOut && (remaining = ANSWER_MILLISECONDS - (int)((uptime() - sent) / 1000)) > 0;) {
        struct X51PollEntry entry = { connection, X51_POLL_READ, 0 };
        if (x51Poll(&entry, 1, remaining) <= 0) break;
        int length = (int)read(connection, answer, sizeof answer);
        int64_t way = uptime() - sent;
        if (length < 0) { result = -X51ErrorUnreachable; break; }
        if (length < 48 || (answer[0] & 7) != 4 || memcmp(answer + 24, question + 40, 8) != 0) continue;     // not the answer to this
        uint32_t seconds = readWord(answer + 40) - SECONDS_TO_1970;
        if (answer[0] >> 6 == 3 || answer[1] < 1 || answer[1] > 15 || seconds < EARLIEST) { result = -X51ErrorDevice; break; }   // it does not know the time itself
        int64_t left = (int64_t)seconds * 1000000 + (int64_t)(((uint64_t)readWord(answer + 44) * 1000000) >> 32);
        int64_t came = (int64_t)(readWord(answer + 32) - SECONDS_TO_1970) * 1000000 + (int64_t)(((uint64_t)readWord(answer + 36) * 1000000) >> 32);
        way -= left - came;     // what the server took for itself
        result = left + (way > 0 ? way / 2 : 0);
    }
    close(connection);
    return result;
}

// For Settings, and for `timekeeper` alone: who has set the clock, and when.
static void noteServer(const char *place, uint32_t seconds) {
    char text[300];
    unlink(X51_TIME_SERVER_FILE);
    int file = open(X51_TIME_SERVER_FILE, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (file < 0) return;
    int length = snprintf(text, sizeof text, "%s %u\n", place, (unsigned)seconds);
    write(file, text, (size_t)length);
    close(file);
}

static int setBy(const char *place) {
    int64_t now = askServer(place);
    if (now < 0) return (int)now;
    uint32_t seconds = (uint32_t)(now / 1000000);
    int status = x51SetClock(seconds, (uint32_t)(now % 1000000 / 1000), zoneOffset(seconds));
    if (status < 0) return status;
    setOtherClock();
    noteServer(place, seconds);
    return 0;
}

static int setByAny(void) {
    int status = 0;
    for (size_t index = 0; index < sizeof servers / sizeof servers[0]; index++) if ((status = setBy(servers[index])) == 0) break;
    return status;
}

static int keepTime(void) {
    int failures = 0;
    int64_t due = 0;
    unlink(X51_TIME_SERVER_FILE);
    if (!canSetClock()) return 0;
    // What the clock shows now was the zone's time when it was kept, so only the kernel has to learn which zone that is.
    uint32_t shown = (uint32_t)time(NULL);
    int32_t offset = zoneOffset(shown);
    offset = zoneOffset(shown - (uint32_t)offset);
    x51SetClock(shown - (uint32_t)offset, 0, offset);
    for (;;) {
        struct X51NetworkInformation network;
        followZone();
        if (uptime() >= due && x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network) >= 0 && network.address) {
            int isSet = setByAny() == 0;
            failures = isSet ? 0 : failures + 1;
            due = uptime() + (int64_t)(isSet ? AGAIN_SECONDS : failures < 12 ? SOON_SECONDS : LATER_SECONDS) * 1000000;
        }
        x51Sleep(due > uptime() + 30000000 ? 30000 : 1000);
    }
}

static int fail(int status) {
    fprintf(stderr, "timekeeper: %s\n", status == -X51ErrorNotSupported ? "this computer's clock is set from outside" : strerror(-status));
    return 1;
}

static int chooseZone(const char *name) {
    char rule[96];
    if (!canSetClock()) return fail(-X51ErrorNotSupported);
    if (strlen(name) >= X51_LONGEST_TIME_ZONE || x51TimeZoneRule(name, rule, sizeof rule) < 0) {
        fprintf(stderr, "timekeeper: there is no zone %s; /System/TimeZones has all of them\n", name);
        return 1;
    }
    if (mkdir("/Home/.desktop", 0755) == 0 && getuid() == 0) chown("/Home/.desktop", DESKTOP_USER, DESKTOP_USER);     // before the first desktop
    FILE *file = fopen(X51_TIME_ZONE_FILE ".new", "w");
    if (!file) { perror("timekeeper"); return 1; }
    int isWritten = fprintf(file, "%s\n", name) > 0;
    if (fclose(file) != 0 || !isWritten || rename(X51_TIME_ZONE_FILE ".new", X51_TIME_ZONE_FILE) < 0) { perror("timekeeper"); return 1; }
    if (getuid() == 0) chown(X51_TIME_ZONE_FILE, DESKTOP_USER, DESKTOP_USER);
    followZone();
    return 0;
}

static int showState(void) {
    char name[X51_LONGEST_TIME_ZONE], text[300];
    int32_t offset = offsetNow(), minutes = (offset < 0 ? -offset : offset) / 60;
    if (!canSetClock()) return fail(-X51ErrorNotSupported);
    x51ReadTimeZone(name, sizeof name);
    printf("Zone    %s, UTC%c%02d:%02d\n", name, offset < 0 ? '-' : '+', minutes / 60, minutes % 60);
    FILE *file = fopen(X51_TIME_SERVER_FILE, "r");
    char *space = file && fgets(text, sizeof text, file) ? strchr(text, ' ') : NULL;
    if (file) fclose(file);
    if (!space) { puts("Server  none has answered since X51 started"); return 0; }
    *space = 0;
    time_t moment = (time_t)strtoul(space + 1, NULL, 10);
    moment += zoneOffset((uint32_t)moment);
    char date[40];
    strftime(date, sizeof date, "%Y-%m-%d %H:%M:%S", localtime(&moment));
    printf("Server  %s, asked at %s\n", text, date);
    return 0;
}

int main(int count, char **arguments) {
    if (count == 1) return showState();
    if (count == 2 && strcmp(arguments[1], "start") == 0) return keepTime();
    if (count == 3 && strcmp(arguments[1], "zone") == 0) return chooseZone(arguments[2]);
    if ((count == 2 || count == 3) && strcmp(arguments[1], "sync") == 0) {
        int status = canSetClock() ? count == 3 ? setBy(arguments[2]) : setByAny() : -X51ErrorNotSupported;
        return status < 0 ? fail(status) : showState();
    }
    fprintf(stderr, "usage: timekeeper [sync [SERVER[:PORT]] | zone NAME]\n");
    return 2;
}
