// The production load parser and request lifetime, driven by local framed bytes only.
#include <assert.h>
extern char **environ;
#define main webpageMain
#include "../X51/Web/Main.c"
#undef main

static int phases[5], cancelAt = -1, pullAt = -1, cookiesTaken;
static size_t received, largest;
static unsigned nextByte;
static const char responseHeaders[] = "Content-Type: application/octet-stream\r\n";

int x51SystemInformation(struct X51SystemInformation *info) { memset(info, 0, sizeof *info); info->freeMemoryBytes = 1u << 30; return 0; }
void takeCookies(char *text) { assert(strcmp(text, "cookie") == 0); cookiesTaken++; }
void streamAnswerScripts(Scripts *owner, int number, enum ScriptFetchPhase phase, int status, const char *address, const char *headers, const char *bytes, size_t length) {
    (void)owner;
    assert(number == 17);
    phases[phase]++;
    if (phase == ScriptFetchHeaders) { assert(status == 200); assert(strcmp(headers, responseHeaders) == 0); assert(!length); }
    if (phase == ScriptFetchPart || phase == ScriptFetchWhole) {
        if (phase == ScriptFetchPart) assert(length > 0 && length <= 16384);
        if (length > largest) largest = length;
        for (size_t index = 0; index < length; index++) assert((unsigned char)bytes[index] == (unsigned char)nextByte++);
        received += length;
    }
    if (phase == ScriptFetchEnd || phase == ScriptFetchError) assert(!requests && !loads[0].pipe);
    if (phase == ScriptFetchError) assert(status < 0);
    if ((int)phase == cancelAt) stopRequest(number);
    if ((int)phase == pullAt) pullRequest(number);
    // Callback arguments must survive synchronous cancellation.
    if (phase == ScriptFetchHeaders) assert(strcmp(headers, responseHeaders) == 0);
    if (phase == ScriptFetchPart) assert((unsigned char)bytes[length - 1] == (unsigned char)(nextByte - 1));
    if (phase != ScriptFetchError) assert(strcmp(address, "https://example.test/movie") == 0);
}
void answerScripts(Scripts *owner, int number, int status, const char *address, const char *headers, const char *bytes, size_t length) {
    streamAnswerScripts(owner, number, ScriptFetchWhole, status, address, headers, bytes, length);
}

static void writeBytes(FILE *file, const void *bytes, size_t length) { assert(fwrite(bytes, 1, length, file) == length); }
static void frame(FILE *file, const void *bytes, uint32_t length) { writeBytes(file, &length, 4); writeBytes(file, bytes, length); }
static FILE *prepare(int streaming, size_t length, int ending, int split) {
    assert(!requests && !loads[0].pipe);
    memset(phases, 0, sizeof phases);
    received = largest = nextByte = cookiesTaken = 0;
    cancelAt = pullAt = -1;
    ScriptRequest asked = { .number = 17, .method = "GET", .address = "https://example.test/movie", .headers = "", .isStreaming = streaming };
    addRequest(&asked);
    FILE *file = tmpfile();
    assert(file);
    Answer answer = { .status = 200, .size = streaming ? 1u << 30 : (uint32_t)length, .cookieBytes = 6, .headerBytes = sizeof responseHeaders - 1 };
    strcpy(answer.address, asked.address);
    Buffer whole = { 0 };
    addToBuffer(&whole, (const char *)&answer, sizeof answer);
    addToBuffer(&whole, "cookie", 6);
    addToBuffer(&whole, responseHeaders, sizeof responseHeaders - 1);
    for (size_t index = 0; index < length; index++) { char byte = (char)index; addToBuffer(&whole, &byte, 1); }
    if (split) for (size_t index = 0; index < whole.length; index++) frame(file, whole.bytes + index, 1);
    else frame(file, whole.bytes, (uint32_t)whole.length);
    if (ending) frame(file, "", 0);
    freeBuffer(&whole);
    assert(fflush(file) == 0);
    rewind(file);
    loads[0] = (Load){ .pipe = fileno(file), .request = requests };
    requests->isStarted = 1;
    return file;
}
static void step(void) {
    assert(loads[0].pipe && wantsLoad(&loads[0]));
    if (continueLoad(&loads[0])) finishRequest(&loads[0]);
    else if (isStreamingLoad(&loads[0])) streamRequest(&loads[0]);
}
static void headers(void) {
    for (int turn = 0; !phases[ScriptFetchHeaders] && turn < 20000; turn++) step();
    assert(phases[ScriptFetchHeaders] == 1 && received == 0 && cookiesTaken == 1);
}
static void drain(void) {
    for (int turn = 0; requests && turn < 100000; turn++) { pullRequest(17); step(); }
    assert(!requests);
}
int main(void) {
    FILE *file = prepare(1, 50000, 1, 0);
    headers();
    assert(!wantsLoad(&loads[0]) && loads[0].bytes.length == 0);
    off_t before = lseek(fileno(file), 0, SEEK_CUR);
    assert(!continueLoad(&loads[0]) && lseek(fileno(file), 0, SEEK_CUR) == before);
    pullRequest(999); assert(!wantsLoad(&loads[0]));
    pullRequest(17); pullRequest(17); step();
    assert(received == 16384 && !wantsLoad(&loads[0]));
    pullAt = ScriptFetchPart;
    pullRequest(17);
    for (int turn = 0; requests && turn < 20; turn++) step();
    assert(!requests && received == 50000 && largest == 16384 && phases[ScriptFetchEnd] == 1);
    fclose(file);

    file = prepare(1, 17, 1, 1); headers(); drain(); assert(received == 17 && phases[ScriptFetchEnd] == 1); fclose(file);
    file = prepare(1, 0, 1, 0); headers(); drain(); assert(received == 0 && phases[ScriptFetchEnd] == 1); fclose(file);
    file = prepare(1, 3, 0, 0); headers(); drain(); assert(received == 3 && phases[ScriptFetchError] == 1); fclose(file);
    file = prepare(1, 3, 1, 0); cancelAt = ScriptFetchHeaders; headers(); assert(!requests && !loads[0].pipe); fclose(file);
    file = prepare(1, 3, 1, 0); headers(); cancelAt = ScriptFetchPart; drain(); assert(received == 3 && !phases[ScriptFetchEnd]); fclose(file);
    file = prepare(1, 3, 1, 0); pullAt = ScriptFetchHeaders; headers(); assert(wantsLoad(&loads[0])); endRequests(); assert(!requests && !loads[0].pipe); fclose(file);
    file = prepare(0, 50000, 1, 0); drain(); assert(received == 50000 && phases[ScriptFetchWhole] == 1 && !phases[ScriptFetchHeaders]); fclose(file);
    file = prepare(1, 0, 1, 0);
    int failedStatus = -X51ErrorConnectionLost;
    assert(fseek(file, 4 + offsetof(Answer, status), SEEK_SET) == 0);
    writeBytes(file, &failedStatus, sizeof failedStatus);
    assert(fflush(file) == 0); rewind(file);
    for (int turn = 0; requests && turn < 20; turn++) step();
    assert(!requests && phases[ScriptFetchError] == 1 && !phases[ScriptFetchHeaders] && !phases[ScriptFetchEnd] && !received);
    fclose(file);
    file = prepare(1, 0, 1, 0);
    assert(ftruncate(fileno(file), 5) == 0);
    for (int turn = 0; requests && turn < 20; turn++) step();
    assert(!requests && phases[ScriptFetchError] == 1 && !phases[ScriptFetchHeaders]);
    fclose(file);
    puts("fetch load: header-first, 16KiB demand, no eager allocation, split framing, EOF/error, immediate transport failure, truncated headers, cancellation/reentry, teardown and whole-response fallback passed");
    return 0;
}
