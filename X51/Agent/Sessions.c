// Conversations that are kept: ~/.agentiloop/sessions/ID.json, as AgentiLoopGo and AgentiLoopCLI have them.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "Agent.h"
#include "X51Screen.h"

#define LARGEST_SESSION (64u << 20)
#define MOST_LISTED 20
#define LONGEST_RESULT 2000     // letters of a tool's result in an export
Session session;
static int isKept;             // there is a file of it

void beginSession(void) {
    static int count;
    isKept = 0;
    session.created = session.updated = (uint32_t)time(NULL);
    snprintf(session.identifier, sizeof session.identifier, "%u-%d%s", (unsigned)session.created, (int)getpid(), count++ ? "b" : "");
}

static const char *sessionFolder(char path[X51_LONGEST_PATH]) { return agentPath("sessions", path); }

static void addBlockJson(X51Text *text, const Block *block) {
    static const char *const kinds[] = { "text", "tool_use", "tool_result", "image" };
    x51AddFormat(text, "{\"type\":\"%s\"", kinds[block->kind]);
    switch (block->kind) {
    case BlockText: x51AddText(text, ",\"text\":"); x51AddJsonText(text, block->text); break;
    case BlockCall:
        x51AddText(text, ",\"id\":"); x51AddJsonText(text, block->identifier);
        x51AddText(text, ",\"name\":"); x51AddJsonText(text, block->name);
        x51AddText(text, ",\"input\":"); x51AddText(text, block->text);
        break;
    case BlockResult:
        x51AddText(text, ",\"tool_use_id\":"); x51AddJsonText(text, block->identifier);
        x51AddText(text, ",\"content\":"); x51AddJsonText(text, block->text);
        if (block->isError) x51AddText(text, ",\"is_error\":true");
        break;
    case BlockImage:
        x51AddText(text, ",\"source\":{\"type\":\"base64\",\"media_type\":"); x51AddJsonText(text, block->name);
        x51AddText(text, ",\"data\":"); x51AddJsonText(text, block->text);
        x51AddText(text, "}");
        break;
    }
    x51AddText(text, "}");
}

void saveSession(X51Text *problem) {
    char folder[X51_LONGEST_PATH], path[X51_LONGEST_PATH];
    X51Text text = { 0 };
    if (!messageCount && !isKept) return;
    session.updated = (uint32_t)time(NULL);
    if (!getcwd(session.folder, sizeof session.folder)) return;
    x51AddText(&text, "{\"id\":"); x51AddJsonText(&text, session.identifier);
    x51AddFormat(&text, ",\"created\":%u,\"updated\":%u,\"cwd\":", (unsigned)session.created, (unsigned)session.updated); x51AddJsonText(&text, session.folder);
    x51AddText(&text, ",\"provider\":"); x51AddJsonText(&text, session.provider);
    x51AddText(&text, ",\"model\":"); x51AddJsonText(&text, session.model);
    x51AddText(&text, ",\"history\":[");
    for (int index = 0; index < messageCount; index++) {
        x51AddFormat(&text, "%s{\"role\":\"%s\",\"content\":[", index ? "," : "", history[index].isAssistant ? "assistant" : "user");
        for (const Block *block = history[index].blocks; block; block = block->next) { addBlockJson(&text, block); if (block->next) x51AddText(&text, ","); }
        x51AddText(&text, "]}");
    }
    x51AddText(&text, "]}");
    mkdir(agentPath("", folder), 0700);
    mkdir(sessionFolder(folder), 0700);
    int status = text.hasFailed ? X51ErrorOutOfMemory : (size_t)snprintf(path, sizeof path, "%s/%s.json", folder, session.identifier) >= sizeof path ? X51ErrorNameTooLong : writeWholeFile(path, text.bytes, text.length);
    isKept |= !status;
    if (status) x51AddFormat(problem, "warning: could not save session: %s", strerror(status));
    x51FreeText(&text);
}

static X51Json *readSession(const char *identifier) {
    char folder[X51_LONGEST_PATH], path[X51_LONGEST_PATH];
    X51Text text = { 0 };
    X51Json *value = NULL;
    if (strchr(identifier, '/') || (size_t)snprintf(path, sizeof path, "%s/%s.json", sessionFolder(folder), identifier) >= sizeof path) return NULL;
    if (readFileUpTo(path, &text, LARGEST_SESSION) == 0) value = x51ReadJson(x51TextOf(&text), text.length);
    x51FreeText(&text);
    if (value && !x51JsonTextOf(value, "id")) { x51FreeJson(value); value = NULL; }
    return value;
}

typedef struct { Session session; int messages; char title[256]; } Listed;

static void addTitle(const X51Json *value, char title[256]) {
    const X51Json *list = x51JsonMember(value, "history");
    const char *text = NULL;
    for (const X51Json *message = list ? list->first : NULL; message && !text; message = message->next) {
        const char *role = x51JsonTextOf(message, "role");
        const X51Json *blocks = x51JsonMember(message, "content");
        if (role && strcmp(role, "user") == 0) for (const X51Json *block = blocks ? blocks->first : NULL; block && !text; block = block->next) text = x51JsonTextOf(block, "text");
    }
    const char *place = text ? text : "";
    int count = 0;
    while (*place && *place != '\n' && count < 60) { x51ReadLetter(&place); count++; }
    snprintf(title, 256, "%.*s%s", (int)(text ? place - text : 0), text ? text : "", count == 60 && *place && *place != '\n' ? "…" : "");
}

// The first line of the first request of the conversation that is here now, at most 60 letters of it.
void addSessionTitle(X51Text *text) {
    const char *first = NULL;
    for (int index = 0; index < messageCount && !first; index++) {
        if (history[index].isAssistant) continue;
        for (const Block *block = history[index].blocks; block && !first; block = block->next) if (block->kind == BlockText) first = block->text;
    }
    if (!first) return;
    first += strspn(first, " \t\r");
    const char *end = first + strcspn(first, "\n"), *place = first;
    while (end > first && strchr(" \t\r", end[-1])) end--;
    for (int count = 0; place < end && count < 60; count++) x51ReadLetter(&place);
    x51AddBytes(text, first, (size_t)(place - first));
    if (place < end) x51AddText(text, "…");
}

static int compareSessions(const void *left, const void *right) {
    const Session *first = &((const Listed *)left)->session, *second = &((const Listed *)right)->session;
    if (first->updated != second->updated) return first->updated < second->updated ? 1 : -1;
    return strcmp(second->identifier, first->identifier);
}

// The last one first. The caller frees it.
static Listed *readSessions(int *count) {
    char path[X51_LONGEST_PATH];
    DIR *folder = opendir(sessionFolder(path));
    struct dirent *entry;
    Listed *list = NULL;
    *count = 0;
    while (folder && (entry = readdir(folder))) {
        size_t length = strlen(entry->d_name);
        if (length < 6 || entry->d_name[0] == '.' || strcmp(entry->d_name + length - 5, ".json") != 0) continue;
        entry->d_name[length - 5] = 0;
        X51Json *value = readSession(entry->d_name);
        const X51Json *messages = x51JsonMember(value, "history");
        if (!value) continue;
        if (*count % 16 == 0) list = mustHave(realloc(list, (size_t)(*count + 16) * sizeof *list));
        Listed *listed = &list[(*count)++];
        memset(listed, 0, sizeof *listed);
        strlcpy(listed->session.identifier, entry->d_name, sizeof listed->session.identifier);
        strlcpy(listed->session.folder, x51JsonTextOf(value, "cwd") ? x51JsonTextOf(value, "cwd") : "", sizeof listed->session.folder);
        strlcpy(listed->session.model, x51JsonTextOf(value, "model") ? x51JsonTextOf(value, "model") : "", sizeof listed->session.model);
        listed->session.updated = (uint32_t)x51JsonNumberOf(value, "updated", 0);
        for (const X51Json *message = messages ? messages->first : NULL; message; message = message->next) listed->messages++;
        addTitle(value, listed->title);
        x51FreeJson(value);
    }
    if (folder) closedir(folder);
    if (*count) qsort(list, (size_t)*count, sizeof *list, compareSessions);
    return list;
}

void listSessions(X51Text *output) {
    int count;
    Listed *list = readSessions(&count);
    if (!count) x51AddText(output, "no saved sessions\n");
    for (int index = 0; index < count && index < MOST_LISTED; index++) {
        const Listed *listed = &list[index];
        x51AddFormat(output, "%s %2d. %-20s %3d msgs  %s  %s\n", strcmp(listed->session.identifier, session.identifier) == 0 ? "*" : " ", index + 1, listed->session.identifier, listed->messages, listed->session.model, listed->title);
    }
    free(list);
}

// Puts what was kept in place of the conversation. Whether it could be read.
static int useSession(const char *identifier) {
    X51Json *value = readSession(identifier);
    const X51Json *list = x51JsonMember(value, "history");
    if (!value) return 0;
    forgetFrom(0);
    historyEpoch++;
    for (const X51Json *message = list ? list->first : NULL; message; message = message->next) {
        const char *role = x51JsonTextOf(message, "role");
        const X51Json *blocks = x51JsonMember(message, "content");
        Message *added = addMessage(role && strcmp(role, "assistant") == 0);
        for (const X51Json *block = blocks ? blocks->first : NULL; block; block = block->next) {
            const char *kind = x51JsonTextOf(block, "type");
            if (!kind) continue;
            if (strcmp(kind, "text") == 0) addBlock(added, BlockText, x51JsonTextOf(block, "text"), NULL, NULL, 0);
            else if (strcmp(kind, "tool_result") == 0) addBlock(added, BlockResult, x51JsonTextOf(block, "content"), x51JsonTextOf(block, "tool_use_id"), NULL, x51JsonIsTrue(block, "is_error"));
            else if (strcmp(kind, "image") == 0) addBlock(added, BlockImage, x51JsonTextOf(x51JsonMember(block, "source"), "data"), NULL, x51JsonTextOf(x51JsonMember(block, "source"), "media_type"), 0);
            else if (strcmp(kind, "tool_use") == 0) {
                X51Text input = { 0 };
                const X51Json *member = x51JsonMember(block, "input");
                if (member && member->kind == X51JsonObject) x51AddJson(&input, member); else x51AddText(&input, "{}");
                addBlock(added, BlockCall, x51TextOf(&input), x51JsonTextOf(block, "id"), x51JsonTextOf(block, "name"), 0);
                x51FreeText(&input);
            }
        }
        if (!added->blocks) messageCount--;
    }
    strlcpy(session.identifier, identifier, sizeof session.identifier);
    isKept = 1;
    session.created = (uint32_t)x51JsonNumberOf(value, "created", 0);
    session.updated = (uint32_t)x51JsonNumberOf(value, "updated", 0);
    strlcpy(session.provider, x51JsonTextOf(value, "provider") ? x51JsonTextOf(value, "provider") : "", sizeof session.provider);
    strlcpy(session.model, x51JsonTextOf(value, "model") ? x51JsonTextOf(value, "model") : "", sizeof session.model);
    x51FreeJson(value);
    return 1;
}

int resumeSession(const char *which, X51Text *output) {
    char identifier[sizeof session.identifier];
    strlcpy(identifier, which, sizeof identifier);
    if (!which[strspn(which, "0123456789")] && strlen(which) < 6) {
        int count, number = atoi(which);
        Listed *list = readSessions(&count);
        if (number >= 1 && number <= count) strlcpy(identifier, list[number - 1].session.identifier, sizeof identifier);
        free(list);
        if (number < 1 || number > count) { x51AddFormat(output, "no session #%d\n", number); return 0; }
    }
    if (!useSession(identifier)) { x51AddFormat(output, "there is no session %s that can be read\n", identifier); return 0; }
    x51AddFormat(output, "resumed session %s (%d messages, model %s): ", session.identifier, messageCount, session.model);
    addSessionTitle(output);
    x51AddText(output, "\n");
    return 1;
}

int continueSession(void) {
    char here[X51_LONGEST_PATH];
    int count, isDone = 0;
    if (!getcwd(here, sizeof here)) return 0;
    Listed *list = readSessions(&count);
    for (int index = 0; index < count && !isDone; index++) if (strcmp(list[index].session.folder, here) == 0) isDone = useSession(list[index].session.identifier);
    free(list);
    return isDone;
}

// MARK: - The conversation as Markdown

static void addFenced(X51Text *text, const char *language, const char *body) {      // a fence longer than any in it
    int longest = 2, run = 0;
    for (const char *place = body; *place; place++) { run = *place == '`' ? run + 1 : 0; if (run > longest) longest = run; }
    for (int end = 0; end < 2; end++) {
        for (int index = 0; index <= longest; index++) x51AddText(text, "`");
        if (!end) x51AddFormat(text, "%s\n%s\n", language, body);
    }
    x51AddText(text, "\n");
}

void exportConversation(const char *path, X51Text *output) {
    char name[96];
    X51Text text = { 0 };
    int section = -1;
    if (!messageCount) { x51AddText(output, "nothing to export yet\n"); return; }
    snprintf(name, sizeof name, "agentiloop-%s.md", session.identifier);
    if (!path || !*path) path = name;
    x51AddText(&text, "# ");
    addSessionTitle(&text);
    if (text.length == 2) x51AddText(&text, "AgentiLoop session");
    x51AddFormat(&text, "\n\n- Session: %s\n- Provider: %s · Model: %s\n- Directory: %s\n", session.identifier, session.provider, session.model, session.folder);
    for (int index = 0; index < messageCount; index++) for (const Block *block = history[index].blocks; block; block = block->next) {
        if (block->kind == BlockText) {
            if (section != history[index].isAssistant) x51AddText(&text, history[index].isAssistant ? "\n## AgentiLoop\n" : "\n## You\n");
            section = history[index].isAssistant;
            size_t length = strlen(block->text);
            while (length && strchr(" \t\r\n", block->text[length - 1])) length--;
            x51AddFormat(&text, "\n%.*s\n", (int)length, block->text);
        } else if (block->kind == BlockCall) { x51AddFormat(&text, "\n**Tool: `%s`**\n\n", block->name); addFenced(&text, "json", block->text); }
        else if (block->kind == BlockImage) x51AddFormat(&text, "\n*[image %s]*\n", block->name);
        else {
            const char *place = block->text;
            for (int count = 0; *place && count < LONGEST_RESULT; count++) x51ReadLetter(&place);
            X51Text body = { 0 };
            x51AddBytes(&body, block->text, (size_t)(place - block->text));
            if (*place) x51AddText(&body, "\n…[truncated]");
            x51AddFormat(&text, "\n**%s**\n\n", block->isError ? "Error" : "Result");
            addFenced(&text, "", x51TextOf(&body));
            x51FreeText(&body);
        }
    }
    int status = text.hasFailed ? X51ErrorOutOfMemory : writeWholeFile(path, text.bytes, text.length);
    if (status) x51AddFormat(output, "could not write %s: %s\n", path, strerror(status)); else x51AddFormat(output, "exported the conversation to %s\n", path);
    x51FreeText(&text);
}

const char *replyFromEnd(int number, X51Text *text) {
    for (int index = messageCount - 1; index >= 0; index--) {
        if (!history[index].isAssistant) continue;
        x51ClearText(text);
        for (const Block *block = history[index].blocks; block; block = block->next) if (block->kind == BlockText) x51AddText(text, block->text);
        const char *words = x51TextOf(text);
        if (words[strspn(words, " \t\r\n")] && --number == 0) return words;
    }
    return NULL;
}
